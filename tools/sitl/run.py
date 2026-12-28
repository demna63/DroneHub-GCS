#!/usr/bin/env python3
"""Runs the scenarios of tools/sitl/scenarios with an app and a real ArduCopter in simulation (README.md).

  tools/sitl/run.py <app built with -DDRONEHUB_TEST_DRIVER=ON> [--work DIR] [--arducopter FILE] [scenario ...]

python3 with pymavlink. ArduCopter is downloaded for Linux x86_64; elsewhere build it from the same tag and
give it with --arducopter (README.md). Starts and stops only its own processes.
"""
import argparse
import hashlib
import importlib.util
import json
import os
import pathlib
import platform
import queue
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
import urllib.request

from pymavlink.dialects.v20 import ardupilotmega as mavlink

import plan
from proxy import Loss, Proxy

HERE = pathlib.Path(__file__).resolve().parent
SCENARIOS = HERE / 'scenarios'

# Pinned: a new ArduCopter must arrive as a change of this file, not as a surprise in an unrelated run.
COPTER = '4.7.3'
FILES = {
    'arducopter': (f'https://firmware.ardupilot.org/Copter/stable-{COPTER}/SITL_x86_64_linux_gnu/arducopter',
                   '37e8502e9dd7ed19f4e825c37e2992f4128d41f1cc92837c1dc07a172b62cb1e'),
    'copter.parm': (f'https://raw.githubusercontent.com/ArduPilot/ardupilot/Copter-{COPTER}/Tools/autotest/default_params/copter.parm',
                    '5e01345b45d1c6190b28bece5638bbdd4cf1cce35e05bbbf480ab24d2b51aa0e'),
}
FENCE_NOTICED = 45                          # seconds for the app to see by itself that the geofence is gone or right again
MOST_SENDS = 10                             # more transmissions of one parameter or item than this is a flood
# To the vehicle, only when a step asks for an upload
PLAN_WRITES = {'MISSION_COUNT', 'MISSION_ITEM_INT', 'MISSION_CLEAR_ALL', 'MISSION_WRITE_PARTIAL_LIST'}

spec = importlib.util.spec_from_file_location('check_params_sitl', HERE.parent / 'check-params-sitl.py')
params = importlib.util.module_from_spec(spec)
spec.loader.exec_module(params)


class Failed(Exception):
    pass


class Ports:
    """Each instance has its own, so that several runs can go on at the same time."""

    def __init__(self, instance=0):
        self.instance = instance
        self.reader = 5760 + 10 * instance      # of ArduPilot: a link that the app and the proxy have no part in
        self.app, self.vehicle = 14560 + 10 * instance, 14561 + 10 * instance   # proxy -> app, simulator -> proxy


def fetch(folder, arducopter=None):
    """The files of the simulator; arducopter: one built here, of the pinned version."""
    folder.mkdir(parents=True, exist_ok=True)
    if arducopter:
        if f'ArduCopter V{COPTER} '.encode() not in arducopter.read_bytes():
            sys.exit(f'{arducopter} is not ArduCopter {COPTER}')
    elif (platform.system(), platform.machine()) != ('Linux', 'x86_64'):
        sys.exit('no ArduCopter to download for this system: build it and give it with --arducopter (README.md)')
    for name, (url, digest) in FILES.items():
        path = folder / name
        if name == 'arducopter' and arducopter:
            shutil.copy(arducopter, path)
            continue
        if not path.exists() or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            with urllib.request.urlopen(url, timeout=60) as response:
                data = response.read()
            if hashlib.sha256(data).hexdigest() != digest:
                raise Failed(f'{url}: wrong checksum')
            path.write_bytes(data)
        path.chmod(0o755)


def read_vehicle(work, ports):
    """All parameters, read without the app. In a process of its own: pymavlink keeps its link open until the
    process ends, and the simulator serves only one client on this port."""
    result = work / 'vehicle.json'
    reader = subprocess.run([sys.executable, params.__file__, 'read', f'tcp:127.0.0.1:{ports.reader}', result],
                            capture_output=True, text=True, timeout=120)
    if reader.returncode:
        raise Failed(f'cannot read the vehicle: {(reader.stderr or reader.stdout).strip()[-300:]}')
    return json.loads(result.read_text())


def wait_for_home(ports, timeout=90):
    """Until the vehicle says that it has a home. In the same moment ArduPilot stores home as mission item 0 and
    MIS_TOTAL becomes 1; a comparison before that would depend on how long the step has taken."""
    parser = mavlink.MAVLink(None, srcSystem=240)
    parser.robust_parsing = True
    ask = parser.command_long_encode(1, 1, mavlink.MAV_CMD_REQUEST_MESSAGE, 0,
                                     mavlink.MAVLINK_MSG_ID_HOME_POSITION, 0, 0, 0, 0, 0, 0).pack(parser)
    end, next_ask = time.monotonic() + timeout, 0
    with socket.create_connection(('127.0.0.1', ports.reader), 5) as link:
        link.settimeout(0.5)
        while time.monotonic() < end:
            if time.monotonic() >= next_ask:
                link.sendall(ask)
                next_ask = time.monotonic() + 1
            try:
                data = link.recv(4096)
            except TimeoutError:
                continue
            if not data:
                break
            if any(message.get_type() == 'HOME_POSITION' for message in parser.parse_buffer(data) or []):
                return
    raise Failed(f'the vehicle has no home after {timeout} s')


def stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


class Simulator:
    def __init__(self, files, work, ports):
        self.log = work / 'sitl.log'
        with open(self.log, 'w') as log:
            self.process = subprocess.Popen(
                [files / 'arducopter', f'-I{ports.instance}', '--model', '+', '--speedup', '1', '--defaults', files / 'copter.parm',
                 '--home', '42.66,44.64,1750,0', '--serial1', f'udpclient:127.0.0.1:{ports.vehicle}'],
                cwd=work, stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
        for _ in range(100):
            if f'SERIAL0 on TCP port {ports.reader}' in self.log.read_text(errors='replace'):
                return
            if self.process.poll() is not None:
                break
            time.sleep(0.2)
        self.close()
        raise Failed('the simulator did not start:\n' + self.log.read_text(errors='replace')[-2000:])

    def close(self):
        stop(self.process)


class App:
    """The engine under test, behind the commands of README.md."""

    def __init__(self, path, work):
        # A home of its own: no settings and no parameter cache of an earlier run
        home = work / 'home'
        home.mkdir()
        environment = {k: v for k, v in os.environ.items() if not k.startswith('XDG_')}
        # macOS: Documents follows CFFIXED_USER_HOME, not HOME. TMPDIR: the lock against a second instance is there
        environment.update(HOME=str(home), CFFIXED_USER_HOME=str(home), TMPDIR=str(home),
                           QT_QPA_PLATFORM=os.environ.get('QT_QPA_PLATFORM', 'offscreen'))
        self.log = work / 'app.log'
        self.answers = queue.Queue()
        with open(self.log, 'w') as log:
            self.process = subprocess.Popen([path], cwd=work, env=environment, text=True, errors='replace',
                                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log)
        threading.Thread(target=self._read, daemon=True).start()
        try:
            self._answer('start', 60)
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
        try:
            self.process.stdin.write(json.dumps({'cmd': command, **arguments}) + '\n')
            self.process.stdin.flush()
        except BrokenPipeError:
            raise Failed(f'{command}: the app ended ({self.process.wait()})') from None
        return self._answer(command, timeout)

    def close(self):
        """True when it ended by itself."""
        clean = False
        try:
            self.ask('quit', 5)
            clean = self.process.wait(15) == 0
        except (Failed, subprocess.TimeoutExpired):
            pass
        stop(self.process)
        return clean


def check_sent(step, loss):
    """In every step: no PARAM_SET but for the values of this step, no plan but in an upload, nothing without end."""
    unasked = sorted(key for key in loss.seen
                     if key.startswith('PARAM_SET:') and key.split(':', 1)[1] not in step.get('values', {}))
    if step['do'] != 'upload_mission':
        unasked += sorted(key for key in loss.seen if key.split(':')[0] in PLAN_WRITES and not key.endswith(':to app'))
    problems = [f'sent without being asked: {unasked}'] if unasked else []
    return problems + [f'{key}: sent {count} times' for key, count in sorted(loss.seen.items())
                       if key.split(':')[0] in PLAN_WRITES and not key.endswith(':to app') and count > MOST_SENDS]


def check_set_params(step, answer, loss, before, after):
    """What the app says must be what the vehicle has."""
    wanted, problems = step['values'], []
    expected_missing = sorted(step.get('not_written', []))
    written, missing = answer.get('written', []), answer.get('not_written', [])
    if 'error' in answer:
        return [f'refused: {answer["error"]}']
    if sorted(written + missing) != sorted(wanted):
        problems.append(f'the answer is about other parameters: {sorted(set(written + missing) ^ set(wanted))}')
    if answer['ok'] != (not missing):
        problems.append(f'ok is {answer["ok"]} with {len(missing)} not written')
    if not expected_missing and missing:
        problems.append(f'not written: {missing} ({answer.get("message")})')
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
        if name in written and not params.same(before[name], value) and not arrived:
            problems.append(f'{name}: written without a PARAM_SET')
        if sent > MOST_SENDS:
            problems.append(f'{name}: sent {sent} times')
    return problems


FENCE_STEPS = {'other_station_clears_fence', 'fence_warning', 'arm_dialog'}


def fence_warning(app, expected):
    """What the Fly view shows without any action of the user. The app may take its time, but not longer than this."""
    end = time.monotonic() + FENCE_NOTICED
    while True:
        answer = app.ask('fence_warning')
        if 'error' in answer or bool(answer['warning']) == expected or time.monotonic() > end:
            return answer
        time.sleep(0.5)


def check_fence_warning(step, answer):
    if 'error' in answer:
        return [f'refused: {answer["error"]}']
    expected = step.get('expected', True)
    problems = [] if bool(answer['warning']) == expected else \
        [f'the user should {"" if expected else "not "}be warned about the geofence, shown is: {answer["warning"]!r}']
    if step['do'] == 'arm_dialog' and not answer['can_arm']:
        problems.append('the warning must not keep the vehicle from arming')
    return problems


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


def run(path, app_path, files, work, ports):
    scenario = json.loads(path.read_text())
    simulator = proxy = app = None
    problems, lost = [], {}
    try:
        simulator = Simulator(files, work, ports)
        before = read_vehicle(work, ports)
        proxy = Proxy(ports.vehicle, ports.app)
        app = App(app_path, work)
        asked = set()
        for number, step in enumerate(scenario['steps'], 1):
            proxy.use(Loss(**step.get('loss', {})))
            if step['do'] == 'connect':
                answer = app.ask('connect', udp_port=ports.app)
            elif step['do'] == 'set_params':
                already = [n for n, v in step['values'].items() if n not in before or params.same(before[n], v)]
                if already:
                    raise Failed(f'the scenario changes nothing with {already}')
                answer = app.ask('set_params', values=step['values'])
                asked |= set(step['values'])
            elif step['do'] == 'upload_mission':
                has = plan.read(ports.reader)
                already = [part for part, wrong in plan.WRONG.items() if not wrong(step, has[part])]
                if already:
                    raise Failed(f'the scenario changes nothing with {already}')
                answer = app.ask('upload_mission', **plan.command(step))
                asked |= plan.TOTALS        # what they count is compared item by item
            elif step['do'] == 'other_station_clears_fence':
                if not plan.read(ports.reader)['fence']:
                    raise Failed('there is no geofence to clear')
                plan.clear_fence(ports.reader)
                asked |= plan.TOTALS
                answer = fence_warning(app, True)
            elif step['do'] == 'fence_warning':
                answer = fence_warning(app, step['expected'])
            elif step['do'] == 'arm_dialog':
                answer = app.ask('arm_dialog')
            else:
                raise Failed(f'unknown step {step["do"]}')
            loss = proxy.use(Loss())
            if proxy.error:
                raise Failed(f'proxy: {proxy.error!r}')
            name = f'{number} {step["do"]}'
            lost[name] = sorted(loss.lost)
            print(f'  {name}: {json.dumps(answer, ensure_ascii=False)[:160]}; lost {sum(loss.lost.values())}')
            problems += [f'{name}: {p}' for p in check_sent(step, loss)]
            for kind in step.get('loss', {}).get('messages', []):
                if not any(key.split(':')[0] == kind for key in loss.lost):
                    problems.append(f'{name}: no {kind} was lost, so the step proves nothing about it')
            if step['do'] in FENCE_STEPS:
                problems += [f'{name}: {p}' for p in check_fence_warning(step, answer)]
            if step['do'] == 'connect':
                if not answer['ok']:
                    problems.append(f'{name}: {answer}')
            else:
                wait_for_home(ports)
                if step['do'] == 'upload_mission':
                    problems += [f'{name}: {p}' for p in plan.check_upload(step, answer, plan.read(ports.reader))]
                after = read_vehicle(work, ports)
                if step['do'] == 'set_params':
                    problems += [f'{name}: {p}' for p in check_set_params(step, answer, loss, before, after)]
                problems += [f'{name}: {p}' for p in check_others(scenario, asked, before, after)]
                before = after
    except (Failed, plan.Unreadable, OSError, subprocess.TimeoutExpired) as error:
        problems.append(str(error))
    finally:
        if app and not app.close():
            problems.append('the app did not end by itself')
        if proxy:
            proxy.close()
        if simulator:
            simulator.close()
    (work / 'lost.json').write_text(json.dumps(lost, indent=1))
    return problems


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('app', type=pathlib.Path)
    parser.add_argument('scenarios', nargs='*', help='names, all when none is given')
    parser.add_argument('--work', type=pathlib.Path, default=pathlib.Path('sitl-work'))
    parser.add_argument('--arducopter', type=pathlib.Path, help=f'ArduCopter {COPTER} (SITL) built on this computer')
    parser.add_argument('--instance', type=int, default=0, choices=range(10), metavar='0..9',
                        help='for runs at the same time: its own ports; give each its own --work too')
    arguments = parser.parse_args()
    names = arguments.scenarios or sorted(p.stem for p in SCENARIOS.glob('*.json'))
    work = arguments.work.resolve()
    fetch(work / 'files', arguments.arducopter)
    bad = 0
    for name in names:
        print(name, flush=True)
        folder = work / name
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir()
        problems = run(SCENARIOS / f'{name}.json', arguments.app.resolve(), work / 'files', folder, Ports(arguments.instance))
        for problem in problems:
            print(f'  WRONG {problem}')
        print('  FAILED' if problems else '  passed', flush=True)
        bad += bool(problems)
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
