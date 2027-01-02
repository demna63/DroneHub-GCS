#!/usr/bin/env python3
"""Runs the scenarios of tools/sitl/scenarios with an app and a real autopilot in simulation (README.md).

  tools/sitl/run.py <app built with -DDRONEHUB_TEST_DRIVER=ON> [--vehicle px4] [--work DIR] [scenario ...]

python3 with pymavlink. The autopilots are downloaded for Linux x86_64 (vehicles.py); elsewhere build them from
the same tag and give them with --arducopter or --px4 (README.md). Starts and stops only its own processes.
"""
import argparse
import importlib.util
import json
import os
import pathlib
import queue
import re
import shutil
import subprocess
import sys
import threading
import time

from pymavlink.dialects.v20 import ardupilotmega as mavlink

import flight
import plan
from proxy import TO_APP, TO_VEHICLE, Disorder, Loss, Narrow, Progress, Proxy
from vehicles import ENGINES, VEHICLES, Failed, Ports, scenario_for, scenario_switched, scenario_with, stop

HERE = pathlib.Path(__file__).resolve().parent
SCENARIOS = HERE / 'scenarios'
GROUPS = json.loads((HERE / 'groups.json').read_text())      # of about the same time, for jobs that run beside each other

FENCE_NOTICED = 45                          # seconds for the app to see by itself that the geofence is gone or right again
MOST_SENDS = 10                             # more transmissions of one parameter than this is a flood; for items: vehicles.py
# To the vehicle, only when a step asks for an upload
PLAN_WRITES = {'MISSION_COUNT', 'MISSION_ITEM_INT', 'MISSION_CLEAR_ALL', 'MISSION_WRITE_PARTIAL_LIST'}
# These make it fly or stop: only when a step asks for an action
FLIGHT_COMMANDS = {f'{form}:MAV_CMD_{name}' for form in ('COMMAND_LONG', 'COMMAND_INT') for name in (
    'COMPONENT_ARM_DISARM', 'DO_SET_MODE', 'NAV_TAKEOFF', 'NAV_LAND', 'NAV_RETURN_TO_LAUNCH', 'MISSION_START', 'DO_REPOSITION')} \
    | {'SET_MODE', 'GUIDED_ITEM'}

spec = importlib.util.spec_from_file_location('check_params_sitl', HERE.parent / 'check-params-sitl.py')
params = importlib.util.module_from_spec(spec)
spec.loader.exec_module(params)


def read_vehicle(work, vehicle):
    """All parameters, read without the app. In a process of its own: pymavlink keeps its link open until the
    process ends, and the simulators serve only one client on this link."""
    result = work / 'vehicle.json'
    reader = subprocess.run([sys.executable, params.__file__, 'read', vehicle.address, result],
                            capture_output=True, text=True, timeout=120)
    if reader.returncode:
        raise Failed(f'cannot read the vehicle: {(reader.stderr or reader.stdout).strip()[-300:]}')
    return json.loads(result.read_text())


def wait_for_home(vehicle, timeout=90):
    """Until the vehicle says that it has a home. In the same moment ArduPilot stores home as mission item 0 and
    MIS_TOTAL becomes 1; a comparison before that would depend on how long the step has taken."""
    parser = mavlink.MAVLink(None, srcSystem=240)
    parser.robust_parsing = True
    ask = parser.command_long_encode(1, 1, mavlink.MAV_CMD_REQUEST_MESSAGE, 0,
                                     mavlink.MAVLINK_MSG_ID_HOME_POSITION, 0, 0, 0, 0, 0, 0).pack(parser)
    end, next_ask = time.monotonic() + timeout, 0
    with vehicle.connect() as link:
        link.settimeout(0.5)
        while time.monotonic() < end:
            if time.monotonic() >= next_ask:
                link.sendall(ask)
                next_ask = time.monotonic() + 1
            try:
                data = link.recv(65535)
            except TimeoutError:
                continue
            if not data:
                break
            if any(message.get_type() == 'HOME_POSITION' for message in parser.parse_buffer(data) or []):
                return
    raise Failed(f'the vehicle has no home after {timeout} s')


CUT_OFF = 'the end of the application hangs'      # of custom/src/ExitGuard.h


class App:
    """The engine under test, behind the commands of README.md."""
    # Where the app keeps its settings, in a home of its own: Qt takes the domain for the folder on macOS, else the name. A daily
    # build, as the ones with the test driver are
    SETTINGS = pathlib.Path('.config', 'dronehub.ge' if sys.platform == 'darwin' else 'DroneHub Georgia', 'DroneHubGCS Daily.ini')

    def __init__(self, path, work, arguments=(), engine=False, again=False):
        """engine: the app starts with the engine of DroneHub switched on (EngineHost). again: with all that the one before has left"""
        # A home of its own: no settings and no parameter cache of an earlier run
        home = work / 'home'
        if not again:
            home.mkdir()
        if engine and not again:
            (home / self.SETTINGS).parent.mkdir(parents=True)
            (home / self.SETTINGS).write_text('[DroneHub]\nengine=true\n')
        environment = {k: v for k, v in os.environ.items() if not k.startswith('XDG_')}
        # macOS: Documents follows CFFIXED_USER_HOME, not HOME. TMPDIR: the lock against a second instance is there
        environment.update(HOME=str(home), CFFIXED_USER_HOME=str(home), TMPDIR=str(home),
                           QT_QPA_PLATFORM=os.environ.get('QT_QPA_PLATFORM', 'offscreen'))
        self.log = work / 'app.log'
        self.answers = queue.Queue()
        with open(self.log, 'a') as log:
            self.process = subprocess.Popen([path, *arguments], cwd=work, env=environment, text=True, errors='replace',
                                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log)
        threading.Thread(target=self._read, daemon=True).start()
        try:
            self.engine = self._answer('start', 60).get('ready')
        except Failed:
            self.close()
            raise

    def _read(self):
        for line in self.process.stdout:
            if line.startswith('DRIVER '):
                self.answers.put(json.loads(line[len('DRIVER '):]))
        self.answers.put(None)

    def _answer(self, what, timeout):
        try:
            answer = self.answers.get(timeout=timeout)
        except queue.Empty:
            raise Failed(f'{what}: no answer in {timeout} s') from None
        if answer is None:
            raise Failed(f'{what}: the app ended ({self.process.wait()})')
        return answer

    def ask(self, command, timeout=120, **arguments):
        self.tell(command, **arguments)
        return self._answer(command, timeout)

    def tell(self, command, **arguments):
        """Without waiting for the answer"""
        try:
            self.process.stdin.write(json.dumps({'cmd': command, **arguments}) + '\n')
            self.process.stdin.flush()
        except BrokenPipeError:
            raise Failed(f'{command}: the app ended ({self.process.wait()})') from None

    def kill(self):
        """As when the computer goes off: it can save nothing any more"""
        self.process.kill()
        self.process.wait()

    def close(self):
        """True when it ended by itself, and was not cut off while its end was hanging."""
        clean = False
        try:
            self.ask('quit', 5)
            clean = self.process.wait(15) == 0
        except (Failed, subprocess.TimeoutExpired):
            pass
        stop(self.process)
        return clean and not cut_off(self.log.read_text(errors='replace'))


def cut_off(log):
    """ExitGuard of the app ends it after 3 s with the code of a good end, so only what it says shows that something was hanging"""
    return CUT_OFF in log


def check_sent(step, loss, most_items=MOST_SENDS):
    """In every step: no PARAM_SET but for the values of this step, no plan but in an upload, nothing without end."""
    unasked = sorted(key for key in loss.seen
                     if key.startswith('PARAM_SET:') and key.split(':', 1)[1] not in step.get('values', {}))
    if step['do'] not in ('upload_mission', 'app_killed', 'resume_mission'):
        unasked += sorted(key for key in loss.seen if key.split(':')[0] in PLAN_WRITES and not key.endswith(':to app'))
    if step['do'] != 'act' or not step.get('offered', True):
        unasked += sorted(FLIGHT_COMMANDS & loss.seen.keys())
    problems = [f'sent without being asked: {unasked}'] if unasked else []
    return problems + [f'{key}: sent {count} times' for key, count in sorted(loss.seen.items())
                       if key.split(':')[0] in PLAN_WRITES and not key.endswith(':to app') and count > most_items]


def check_commands(step, loss, log):
    """`sent`: {command: [least, most]}, how often the app has sent it in this step, lost or not, in the order in which they
    must begin. Every other command that makes it fly or stop must not come. log: the lines of link.log to the vehicle"""
    if 'sent' not in step:
        return []
    problems = [f'{key}: sent {loss.seen[key]} times, not {least} to {most}' for key, (least, most) in step['sent'].items()
                if not least <= loss.seen[key] <= most]
    if others := sorted((FLIGHT_COMMANDS & loss.seen.keys()) - step['sent'].keys()):
        problems.append(f'sent besides: {others}')
    first = [log.index(key) for key in step['sent'] if key in log]
    if first != sorted(first):
        problems.append(f'sent in another order than {list(step["sent"])}: {log}')
    return problems


# Two things make the first seconds look faster than one a second: the one more when the app finds the vehicle, and a first one that
# comes late, 0.4 s in CI (6 in 4.6 s are 1.304 a second). With a timer that is 5% early besides, ten come at 9 / (8 * 0.95 - 0.4) =
# 1.25 a second at most
ENOUGH_HEARTBEATS = 10


def who_sent(heartbeats_from):
    """'127.0.0.1:50000 255/190 numbers 3, 4, 60': two in a row from one link of the app, or two links, each with numbers of its own"""
    numbers = {}
    for address, ids, number in heartbeats_from[:20]:
        numbers.setdefault((address, ids), []).append(str(number))
    return '; '.join(f'{address[0]}:{address[1]} {ids} numbers {", ".join(of)}' for (address, ids), of in numbers.items())


def check_engine(on, state, heartbeats, broken=False, heartbeats_from=()):
    """The engine of DroneHub in the app (EngineHost) runs only when it was switched on, and nothing of it reaches the vehicle:
    the heartbeat comes from the app alone, once a second. heartbeats: when each has come.
    broken: the scenario has broken it (break_engine). heartbeats_from: Proxy.heartbeats_from, only for the text.
    The app sends one more at once when it finds the vehicle, at any point of its second: with few of them the rate says nothing"""
    expected = 'Failed' if broken else 'Running' if on else 'Off'
    problems = [] if state == expected else [f'the engine in the app is {state!r}, not {expected!r}']
    if len(heartbeats) < ENOUGH_HEARTBEATS:
        return problems + [f'{len(heartbeats)} heartbeats of the app say nothing about how often they come']
    rate = (len(heartbeats) - 1) / (heartbeats[-1] - heartbeats[0])
    when = [round(beat - heartbeats[0], 2) for beat in heartbeats[:20]]
    who = f', from {who_sent(heartbeats_from)}' if heartbeats_from else ''
    return problems + ([f'{rate:.1f} heartbeats a second from the app, not one: at {when} s{who}'] if rate > 1.3 else [])


def check_plans(on, through_engine):
    """Who sends the plans of this vehicle: `through_engine` lists the parts that the engine transfers (`state` of the app). With the
    engine on it has to be all three, and none without it: a vehicle that was made before the engine took the plans over would send
    them itself, beside the engine"""
    expected = ['mission', 'fence', 'rally'] if on else []
    return [] if through_engine == expected else [f'the plans go through the engine for {through_engine!r}, not for {expected!r}']


def check_one_sender(beside_engine):
    """Parameters, plans, to arm and the mode come from the engine alone when it is on, but for the emergency stop. On the link both look
    the same: the engine numbers what it passes on for QGC, too. So the app says it. beside_engine: of its `state`; without the
    engine nothing passes there"""
    return [] if beside_engine == [] else [f'QGC has sent this beside the engine: {beside_engine!r}']


def sent_beside(log):
    """The same from what the app has written down (EngineLink.cc): an app that was killed cannot be asked any more"""
    return sorted(set(re.findall(r'QGC itself has sent (\w+) beside the engine', log)))


# seconds: what the engine had in hand when it broke is on its way through two sockets
LAST_WORD = 1


def check_silence(broke, app_wrote):
    """After an error of the engine nothing more goes to the vehicle, not even a heartbeat: the vehicle has to notice that nobody
    flies it. broke: when it was broken; app_wrote: when the last bytes came from the app"""
    after = app_wrote - broke
    return [f'the app still wrote to the vehicle {after:.1f} s after its engine broke'] if after > LAST_WORD else []


def check_lost(step, loss):
    """What the step means to lose must have come, or it proves nothing"""
    return [f'{key} was not lost, so the step proves nothing about it' for key in step.get('loss', {}).get('once', []) + [
        k for k in step.get('loss', {}).get('always', []) if k.split(':')[0] in ('COMMAND_ACK', 'COMMAND_LONG', 'COMMAND_INT', 'SET_MODE')]
        if not loss.lost[key]]


def judge(problems, known):
    """(what to print, whether the run is as expected). known: `known_failure` of the scenario, a fault of the app that has an
    issue. Only that fault is expected: each problem must be one of its `problems` (regular expressions), and each of these
    must be there. When the fault is gone the scenario fails until the mark is taken out, so the mark cannot outlive it."""
    if not known:
        return [f'WRONG {problem}' for problem in problems] + ['FAILED' if problems else 'passed'], not problems
    issue = f'issue #{known["issue"]}' if known['issue'] else 'an issue that is not open yet'
    other = [problem for problem in problems if not any(re.fullmatch(p, problem, re.DOTALL) for p in known['problems'])]
    gone = [p for p in known['problems'] if not any(re.fullmatch(p, problem, re.DOTALL) for problem in problems)]
    lines = [f'{"WRONG" if problem in other else "KNOWN"} {problem}' for problem in problems] + \
        [f'WRONG the known failure did not happen: {p!r}. If the app is right now, take out known_failure ({issue})' for p in gone]
    return lines + ['FAILED' if other or gone else f'KNOWN FAILURE, {issue}'], not other and not gone


def check_set_params(step, answer, loss, before, after):
    """What the app says must be what the vehicle has."""
    wanted, problems = step['values'], []
    expected_missing, expected_unsent = sorted(step.get('not_written', [])), sorted(step.get('not_sent', []))
    written, missing, unsent = answer.get('written', []), answer.get('not_written', []), answer.get('not_sent', [])
    if 'error' in answer:
        return [f'refused: {answer["error"]}']
    if sorted(written + missing + unsent) != sorted(wanted):
        problems.append(f'the answer is not about each parameter once: {written}, {missing}, {unsent}')
    if answer['ok'] != (not missing and not unsent):
        problems.append(f'ok is {answer["ok"]} with {len(missing)} not written and {len(unsent)} not sent')
    if sorted(unsent) != expected_unsent:
        problems.append(f'should be reported as not sent: {expected_unsent}, reported: {sorted(unsent)}')
    if unexpected := [name for name in missing if name not in expected_missing]:
        problems.append(f'not written: {unexpected} ({answer.get("message")})')
    if any(name not in missing for name in expected_missing):
        problems.append(f'should be reported as not written: {expected_missing}, reported: {missing}')
    for name, value in wanted.items():
        has = after.get(name)
        if name in written and (has is None or not params.same(has, value)):
            problems.append(f'{name}: reported as written {value}, the vehicle has {has} (before {before.get(name)})')
        sent = loss.seen[f'PARAM_SET:{name}']
        arrived = sent - loss.lost[f'PARAM_SET:{name}']
        if name in missing and not arrived and (has is None or not params.same(has, before[name])):
            problems.append(f'{name}: never arrived, but changed from {before[name]} to {has}')
        if name in unsent and (sent or has is None or not params.same(has, before[name])):
            problems.append(f'{name}: reported as not sent, but sent {sent} times, {before[name]} became {has}')
        if name in missing and not sent:
            problems.append(f'{name}: reported as not written, but it was never sent')
        if name in written and not params.same(before[name], value) and not arrived:
            problems.append(f'{name}: written without a PARAM_SET')
        if sent > MOST_SENDS:
            problems.append(f'{name}: sent {sent} times')
    return problems


def set_by_another(vehicle, values, timeout=10):
    """Another ground station writes these, on the link of run.py. Only real parameters: PX4 would want the bytes of an integer"""
    mav = mavlink.MAVLink(None, srcSystem=240)
    mav.robust_parsing = True
    with vehicle.connect() as link:
        link.settimeout(0.5)
        for name, value in values.items():
            message = mav.param_set_encode(1, 1, name.encode(), value, mavlink.MAV_PARAM_TYPE_REAL32).pack(mav)
            end, next_send, done = time.monotonic() + timeout, 0, False
            while not done:
                if time.monotonic() > end:
                    raise Failed(f'the vehicle did not take {name} from another station')
                if time.monotonic() >= next_send:
                    link.sendall(message)
                    next_send = time.monotonic() + 1
                try:
                    data = link.recv(65535)
                except TimeoutError:
                    continue
                done = any(m.get_type() == 'PARAM_VALUE' and m.param_id == name and params.same(m.param_value, value)
                           for m in mav.parse_buffer(data) or [])


def changed_while_away(app, step, proxy, change, before, clock=time.monotonic, sleep=time.sleep):
    """The link is cut, another station changes parameters, and the link is back. The app has to say that what it has may be old, and may
    say that it is right only with the new values. Its last answer. change(values): what the other station does; before: of the vehicle"""
    def ask():
        answer = app.ask('params')
        if 'error' in answer:
            raise Failed(f'params: {answer["error"]}')
        return answer

    def wait(good, within, what):
        end = clock() + within
        while not good(answer := ask()):
            if clock() > end:
                raise Failed(f'{what} after {within} s')
            sleep(0.2)
        return answer

    def has(answer, values):
        return all(name in answer['values'] and params.same(answer['values'][name], values[name]) for name in step['values'])

    def right(answer):
        new = has(answer, step['values'])
        if answer['ok'] and not new:
            raise Failed('the app says that its parameters are right, but it has the old values')
        return answer['ok'] and new

    proxy.cut = True
    wait(lambda answer: not answer['ok'], step['old_within'], 'the link is cut, and the app still says that its parameters are right')
    change(step['values'])
    answer = ask()
    if answer['ok'] or not has(answer, before):
        raise Failed('the link is cut, but the app has heard of the change, so the step proves nothing')
    proxy.cut = False
    return wait(right, step['right_within'], 'the link is back, and the app has not read the new values')


def second_way(app, port, timeout=30, clock=time.monotonic, sleep=time.sleep):
    """The app opens another link to the same vehicle. The answer when it hears the vehicle there, too"""
    answer = app.ask('second_way', udp_port=port)
    end = clock() + timeout
    while answer['ok'] and len(app.ask('state').get('ways', [])) != 2:
        if clock() > end:
            return {'ok': False, 'error': f'the app does not hear the vehicle on the second way after {timeout} s'}
        sleep(0.2)
    return answer


def close(step, proxy, second):
    """cut_link and restore_link. `way`: 1 or 2, else all. `only`: "to_vehicle", and then the vehicle is still heard"""
    if step.get('only', 'to_vehicle') != 'to_vehicle' or step.get('way', 1) not in (1, 2) or (step.get('way') == 2 and not second):
        raise Failed(f'{step["do"]}: unknown {step.get("only")}, {step.get("way")}')
    cut = step['do'] == 'cut_link'
    for one in {1: [proxy], 2: [second]}.get(step.get('way'), [proxy] + ([second] if second else [])):
        if not cut:
            one.cut = one.unheard = False
        elif 'only' in step:
            one.unheard = True
        else:
            one.cut = True


FENCE_STEPS = {'other_station_clears_fence', 'fence_warning', 'arm_dialog'}


def killed_while_sending(app, step, loss, timeout=60):
    """The app begins to upload the plan of this step and is killed before the end. One item must never arrive, or it would be done first"""
    app.tell('upload_mission', **plan.command(step))
    end = time.monotonic() + timeout
    while not loss.lost:
        if time.monotonic() > end:
            raise Failed('the upload has not come to the item that is lost')
        time.sleep(0.05)
    app.kill()


def fence_warning(app, expected, command='fence_warning'):
    """What the Fly view shows without any action of the user. The app may take its time, but not longer than this."""
    end = time.monotonic() + FENCE_NOTICED
    while True:
        answer = app.ask(command)
        if 'error' in answer or bool(answer['warning']) == expected or time.monotonic() > end:
            return answer
        time.sleep(0.5)


def check_plan_warning(step, answer):
    if 'error' in answer:
        return [f'refused: {answer["error"]}']
    return [] if bool(answer['warning']) == step['expected'] else \
        [f'the user should {"" if step["expected"] else "not "}be warned about the plan, shown is: {answer["warning"]!r}']


def check_kept(step, before, after):
    """`keeps` of app_killed: whether the vehicle still has the mission of the last upload, `before`, whole. The warning depends on it"""
    kept = not plan.WRONG['mission'](before, after['mission'])
    return [] if kept == step['keeps'] else [f'the vehicle has {"kept" if kept else "not kept"} the mission from before']


def check_resumed(step, answer, after):
    """The step has the mission that is to be there afterwards, and the geofence and the rally points that must stay"""
    if not answer.get('ok'):
        return [f'not resumed: {answer}']
    return [f'{part}: {text}' for part, wrong in plan.WRONG.items() for text in wrong(step, after[part])]


def check_fence_warning(step, answer):
    if 'error' in answer:
        return [f'refused: {answer["error"]}']
    expected = step.get('expected', True)
    problems = [] if bool(answer['warning']) == expected else \
        [f'the user should {"" if expected else "not "}be warned about the geofence, shown is: {answer["warning"]!r}']
    if step['do'] == 'arm_dialog' and not answer['can_arm']:
        problems.append('the warning must not keep the vehicle from arming')
    return problems


def disorder_of(scenario, step):
    """({direction: Disorder}, {direction: what the step has to show}) of `link`"""
    names, rules, proofs = {'to_app': TO_APP, 'to_vehicle': TO_VEHICLE}, {}, {}
    for name, values in {**scenario, **step}.get('link', {}).items():
        values = dict(values)
        proofs[names[name]] = values.pop('proves', {})
        rules[names[name]] = Disorder(**values)
    return rules, proofs


def narrow_of(scenario, step):
    """{direction: Narrow} of `narrow`, of the step or of the whole scenario"""
    names = {'to_app': TO_APP, 'to_vehicle': TO_VEHICLE}
    return {names[name]: Narrow(**values) for name, values in {**scenario, **step}.get('narrow', {}).items()}


def check_paced(link):
    """The app knows how much the radio carries (elrs_rate): then the radio has nothing to drop, and the vehicle never thinks the app is gone"""
    return [f'the radio has dropped {dict(link.lost)} of the app'] if link.lost else []


def check_disorder(rules, proofs, log):
    """A scenario whose messages came as always would pass and prove nothing. log: {direction: [line of link.log]}"""
    problems = []
    for direction, rule in rules.items():
        problems += [f'{direction}: no answer {answer!r}, so the step proves nothing about it' for answer in proofs[direction].get('answers', [])
                     if not any(re.fullmatch(answer, line) for line in log[direction])]
        for what in proofs[direction].keys() - {'answers'}:
            problems += [f'{direction}: no {name} was {what}, so the step proves nothing about it'
                         for name in proofs[direction][what] if not any(getattr(rule, what)[n] for n in name.split('|'))]
        if rule.delay and rule.messages and rule.shortest < rule.delay - 1e-6:        # (a + b) - a is not exactly b
            problems.append(f'{direction}: a message came after {rule.shortest * 1000:.0f} ms, the delay is {rule.delay * 1000:.0f} ms')
    return problems


def check_params(scenario, answer, vehicle_has):
    """The app has every parameter once, with the value of the vehicle. The ones that change by themselves can have another
    value, but must be there."""
    if 'error' in answer:
        return [f'refused: {answer["error"]}']
    may_change, may_become = re.compile(scenario['may_change']), scenario.get('may_become', {})
    has, problems = answer['values'], [] if answer['ok'] else ['the app says that parameters are missing']
    new = {name for name, (before, _) in may_become.items() if before is None}      # can have come after the download
    if missing := sorted(vehicle_has.keys() - has.keys() - new):
        problems.append(f'the app has {len(has)} parameters, the vehicle {len(vehicle_has)}, not in the app: {missing[:10]}')
    if extra := sorted(has.keys() - vehicle_has.keys()):
        problems.append(f'the app has {len(has)} parameters, the vehicle {len(vehicle_has)}, not in the vehicle: {extra[:10]}')
    problems += [f'{name}: the app has {has[name]}, the vehicle {vehicle_has[name]}' for name in sorted(has.keys() & vehicle_has.keys())
                 if (has[name] is None or not params.same(has[name], vehicle_has[name]))
                 and not may_change.search(name) and has[name] not in may_become.get(name, [])]
    return problems


def check_written_in_flight(values, after):
    """Nobody can read the parameters while the flight is watched, so what the app has reported as written is compared after it"""
    return [f'{name}: written in flight is {value}, the vehicle has {after.get(name)}' for name, value in values.items()
            if name not in after or not params.same(after[name], value)]


def check_others(scenario, asked, before, after):
    """may_change: names with any new value; may_become: {name: [from, to]}, that one change and no other."""
    may_change, may_become = re.compile(scenario['may_change']), scenario.get('may_become', {})
    problems = []
    for name in sorted((before.keys() | after.keys()) - asked):
        a, b = before.get(name), after.get(name)
        if None not in (a, b) and params.same(a, b) or may_change.search(name) or [a, b] == may_become.get(name):
            continue
        problems.append(f'{name} changed without being asked, {a} -> {b}')
    return problems


def run(scenario, app_path, vehicle, files, work, ports, engine=False):
    simulator = proxy = second = app = watcher = broke = None
    engine = engine or scenario.get('with_engine', False)
    problems, lost, mission, uploaded, in_flight = [], {}, [], None, {}
    units = scenario.get('units', 'metric')
    try:
        two_ways = scenario.get('two_ways', False)
        rate = scenario.get('narrow', {}).get('to_app', {}).get('bytes_per_second')
        simulator = vehicle(files, work, ports, two_ways=two_ways, rate=rate)
        before = read_vehicle(work, simulator)
        proxy = Proxy(ports.vehicle, ports.app)
        second = Proxy(ports.vehicle_2, ports.app_2) if two_ways else None
        app = App(app_path, work, engine=engine)
        scenario = scenario_with(scenario_switched(scenario, vehicle.name, engine), app.engine)
        asked = set()
        for number, step in enumerate(scenario['steps'], 1):
            if step['do'] in flight.STEPS:
                watcher = watcher or flight.Watcher(simulator)
            elif watcher:           # it has the only link on which the parameters can be read
                watcher.close()
                watcher = None
                raise Failed('a flight must be the end of the scenario')
            losing = Loss(**step.get('loss', {}))
            proxy.use(losing)
            rules, proofs = disorder_of(scenario, step)
            proxy.disorder(rules)
            narrow = narrow_of(scenario, step)
            proxy.narrow(narrow)
            progress = Progress(**step['progress']) if 'progress' in step else None
            proxy.in_progress(progress)
            traced = proxy.traced()
            traced_2 = second.traced() if second else None
            if step['do'] == 'connect':
                radio = {'elrs_rate': scenario['elrs_rate']} if 'elrs_rate' in scenario else {}
                answer = app.ask('connect', timeout=step.get('within', 120), udp_port=ports.app, units=units, **radio)
                app.ask('close_messages')       # that the units hold from now on
                if second:
                    answer = second_way(app, ports.app_2)
            elif step['do'] == 'connect_params':
                answer = app.ask('connect_params', udp_port=ports.app)
            elif step['do'] == 'set_params':
                already = [n for n, v in step['values'].items() if n not in before or params.same(before[n], v)]
                if already:
                    raise Failed(f'the scenario changes nothing with {already}')
                # The app writes to the vehicle that it shows; an engine has to be told which one
                which = {'system': 1} if app.engine in ENGINES else {}
                answer = app.ask('set_params', values=step['values'], **which)
                asked |= set(step['values'])
            elif step['do'] == 'upload_mission':
                has = plan.read(simulator)
                already = [part for part, wrong in plan.WRONG.items() if not wrong(step, has[part])]
                if already:
                    raise Failed(f'the scenario changes nothing with {already}')
                answer = app.ask('upload_mission', **plan.command(step))
                asked |= vehicle.totals        # what they count is compared item by item
            elif step['do'] == 'app_killed':
                killed_while_sending(app, step, losing)
                asked |= vehicle.totals
                app = App(app_path, work, engine=engine, again=True)
                answer = app.ask('connect', udp_port=ports.app, units=units)
            elif step['do'] == 'resume_mission':
                answer = app.ask('resume_mission', item=step['item'])
                asked |= vehicle.totals
            elif step['do'] == 'plan_warning':
                answer = fence_warning(app, step['expected'], 'plan_warning')
            elif step['do'] == 'download_mission':
                answer = app.ask('download_mission')
            elif step['do'] == 'compare_params':
                answer = app.ask('params')
            elif step['do'] == 'other_station_sets_params':
                if already := [n for n, v in step['values'].items() if n not in before or params.same(before[n], v)]:
                    raise Failed(f'the scenario changes nothing with {already}')
                answer = changed_while_away(app, step, proxy, lambda values: set_by_another(simulator, values), before)
                asked |= set(step['values'])
            elif step['do'] == 'other_station_clears_fence':
                if not plan.read(simulator)['fence']:
                    raise Failed('there is no geofence to clear')
                plan.clear_fence(simulator)
                asked |= vehicle.totals
                answer = fence_warning(app, True)
            elif step['do'] == 'fence_warning':
                answer = fence_warning(app, step['expected'])
            elif step['do'] == 'arm_dialog':
                answer = app.ask('arm_dialog')
            elif step['do'] in flight.STEPS:
                if step['do'] == 'set_params_in_flight':
                    if already := [n for n, v in step['values'].items() if n not in before or params.same(before[n], v)]:
                        raise Failed(f'the scenario changes nothing with {already}')
                    asked |= set(step['values'])
                    in_flight.update(step['values'])
                if step['do'] in ('cut_link', 'restore_link'):
                    close(step, proxy, second)
                if step['do'] == 'break_engine':
                    broke = time.monotonic()
                    answer = app.ask('break_engine')
                    if not answer['ok']:
                        raise Failed(f'break_engine: {answer}')
                # A broken engine reads nothing either: for the app the link is lost
                answer, wrong = flight.fly(app, step, watcher, vehicle, mission,
                                           proxy.cut and (not second or second.cut) or broke is not None, units)
                problems += [f'{number} {step["do"]}: {p}' for p in wrong]
            else:
                raise Failed(f'unknown step {step["do"]}')
            loss = proxy.use(Loss())
            sent_to_vehicle = proxy.since(traced)[TO_VEHICLE]
            if second:
                other = second.use(Loss())
                loss.seen += other.seen
                sent_to_vehicle += second.since(traced_2)[TO_VEHICLE]
            for one in filter(None, (proxy, second)):
                if one.error:
                    raise Failed(f'proxy: {one.error!r}')
            name = f'{number} {step["do"]}'
            lost[name] = sorted(loss.lost)
            print(f'  {name}: {json.dumps(answer, ensure_ascii=False)[:160]}; lost {sum(loss.lost.values())}')
            for direction, link in narrow.items():
                print(f'    {direction}, narrow: {link.summary()}')
                lost[f'{name}, {direction}, narrow'] = {'messages': dict(link.messages), 'lost': dict(link.lost), 'bytes': link.bytes,
                                                        'longest': round(link.longest, 3), 'most waiting': link.most}
            if 'elrs_rate' in scenario:
                problems += [f'{name}: {p}' for p in check_paced(narrow[TO_VEHICLE])]
            for direction, rule in rules.items():
                print(f'    {direction}: {rule.summary()}')
                lost[f'{name}, {direction}'] = {what: dict(getattr(rule, what)) for what in ('messages', 'twice', 'delayed', 'overtaken')}
            problems += [f'{name}: {p}' for p in check_disorder(rules, proofs, proxy.since(traced))]
            problems += [f'{name}: {p}' for p in check_sent(step, loss, vehicle.most_item_sends)]
            problems += [f'{name}: {p}' for p in check_commands(step, loss, sent_to_vehicle) + check_lost(step, loss)]
            if progress and not progress.answered:
                problems.append(f'{name}: no answer was held back, so the step proves nothing about it')
            for kind in step.get('loss', {}).get('messages', []):
                if not any(key.split(':')[0] == kind for key in loss.lost):
                    problems.append(f'{name}: no {kind} was lost, so the step proves nothing about it')
            if step['do'] in FENCE_STEPS:
                problems += [f'{name}: {p}' for p in check_fence_warning(step, answer)]
            if step['do'] == 'plan_warning':
                problems += [f'{name}: {p}' for p in check_plan_warning(step, answer)]
            if step['do'] == 'app_killed':
                problems += [f'{name}: {p}' for p in check_kept(step, uploaded, plan.read(simulator))]
            if step['do'] in ('connect', 'connect_params', 'app_killed'):
                if not answer['ok']:
                    problems.append(f'{name}: {answer}')
            elif step['do'] in flight.STEPS:
                if problems:        # what follows would fly from another state than the scenario means
                    break
            else:
                wait_for_home(simulator)
                if step['do'] == 'download_mission':
                    problems += [f'{name}: {p}' for p in plan.check_download(uploaded, answer, loss, vehicle.home_is_item_0)]
                if step['do'] == 'resume_mission':
                    problems += [f'{name}: {p}' for p in check_resumed(step, answer, plan.read(simulator))]
                if step['do'] == 'upload_mission':
                    uploaded = step
                    problems += [f'{name}: {p}' for p in plan.check_upload(step, answer, plan.read(simulator))]
                after = read_vehicle(work, simulator)
                if step['do'] in ('compare_params', 'other_station_sets_params'):
                    print(f'    the app has {len(answer.get("values", {}))} parameters, the vehicle {len(after)}')
                    problems += [f'{name}: {p}' for p in check_params(scenario, answer, after)]
                if step['do'] == 'set_params':
                    problems += [f'{name}: {p}' for p in check_set_params(step, answer, loss, before, after)]
                problems += [f'{name}: {p}' for p in check_others(scenario, asked, before, after)]
                before = after
                mission = step.get('mission', mission)
        if app.engine not in ENGINES:       # one of those is the engine itself
            end = time.monotonic() + 10
            while len(proxy.heartbeats) < ENOUGH_HEARTBEATS and time.monotonic() < end:     # a short scenario
                time.sleep(0.1)
            state = app.ask('state')
            problems += check_engine(engine, state.get('engine'), proxy.heartbeats, broke is not None, proxy.heartbeats_from)
            problems += check_plans(engine, state.get('plans_through_engine'))
            problems += check_one_sender(state.get('beside_engine')) or check_one_sender(sent_beside(app.log.read_text(errors='replace')))
        if broke is not None:
            problems += check_silence(broke, proxy.app_wrote)
        if watcher:
            watcher.close()
            watcher = None
            after = read_vehicle(work, simulator)
            problems += [f'after the flight: {p}' for p in check_others(scenario, asked, before, after) + check_written_in_flight(in_flight, after)]
    except (Failed, plan.Unreadable, OSError, subprocess.TimeoutExpired) as error:
        problems.append(str(error))
    finally:
        if watcher:
            watcher.close()
        if app and not app.close():
            problems.append('the app did not end by itself')
        if proxy:
            proxy.close()
            (work / 'link.log').write_text(proxy.log())
        if second:
            second.close()
            (work / 'link-2.log').write_text(second.log())
        if simulator:
            simulator.close()
    (work / 'lost.json').write_text(json.dumps(lost, indent=1))
    return problems


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('app', type=pathlib.Path)
    parser.add_argument('scenarios', nargs='*', help='names, all when none is given')
    parser.add_argument('--from', dest='source', type=pathlib.Path, default=SCENARIOS, metavar='DIR', help='another folder with scenarios')
    parser.add_argument('--group', choices=GROUPS, help='the scenarios of this group (groups.json)')
    parser.add_argument('--work', type=pathlib.Path, default=pathlib.Path('sitl-work'))
    parser.add_argument('--vehicle', choices=VEHICLES, default='arducopter')
    parser.add_argument('--arducopter', type=pathlib.Path, metavar='FILE',
                        help=f'ArduCopter {VEHICLES["arducopter"].version} (SITL) built on this computer')
    parser.add_argument('--px4', type=pathlib.Path, metavar='DIR',
                        help=f'build/px4_sitl_sih of PX4 {VEHICLES["px4"].version} built on this computer')
    parser.add_argument('--instance', type=int, default=0, choices=range(10), metavar='0..9',
                        help='for runs at the same time: its own ports; give each its own --work too')
    parser.add_argument('--engine', action='store_true',
                        help='with the engine of DroneHub in the app switched on. What it does otherwise stands in `engine_on`, and why')
    arguments = parser.parse_args()
    if arguments.group and arguments.scenarios:
        parser.error('names or a group, not both')
    vehicle = VEHICLES[arguments.vehicle]
    scenarios = {name: scenario_for(json.loads((arguments.source / f'{name}.json').read_text()), vehicle.name)
                 for name in arguments.scenarios or GROUPS.get(arguments.group) or sorted(p.stem for p in arguments.source.glob('*.json'))}
    work = arguments.work.resolve()
    (work / 'files').mkdir(parents=True, exist_ok=True)
    vehicle.fetch(work / 'files', getattr(arguments, vehicle.name))
    bad = 0
    for name, scenario in scenarios.items():
        print(name, flush=True)
        folder = work / (f'{name}-engine' if arguments.engine else name)
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir()
        problems = run(scenario, arguments.app.resolve(), vehicle, work / 'files', folder, Ports(arguments.instance), arguments.engine)
        lines, expected = judge(problems, scenario.get('known_failure'))
        print(''.join(f'  {line}\n' for line in lines), end='', flush=True)
        bad += not expected
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
