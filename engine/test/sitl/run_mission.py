#!/usr/bin/env python3
"""Checks how the engine reads and uploads the plan of a real autopilot in simulation (README.md).

  engine/test/sitl/run_mission.py engine/build/dh-engine --arducopter FILE [--instance 7] [--work DIR] [scenario ...]
"""
import json
import math
import time

from run_link import Failed, main, mavlink
import plan
from proxy import TO_VEHICLE, Loss
from run import PLAN_WRITES, App, read_vehicle, wait_for_home

STATION = 241               # another ground station
WAYPOINT, FRAME = mavlink.MAV_CMD_NAV_WAYPOINT, mavlink.MAV_FRAME_GLOBAL_RELATIVE_ALT_INT
NO_PLACE = mavlink.MAV_FRAME_MISSION
# What the engine may send while it only reads
READS = {'HEARTBEAT', 'TIMESYNC', 'COMMAND_LONG', 'PARAM_REQUEST_LIST', 'PARAM_REQUEST_READ',
         'MISSION_REQUEST_LIST', 'MISSION_REQUEST_INT', 'MISSION_ACK'}
# command, frame, four params, x, y, z. The target of DO_JUMP as the user counts
MISSION = [
    (mavlink.MAV_CMD_NAV_TAKEOFF, FRAME, (0, 0, 0, 0), 426600000, 446400000, 20),
    (WAYPOINT, FRAME, (3, 0, 0, 0), 426611234, 446400987, 30.5),
    (mavlink.MAV_CMD_DO_CHANGE_SPEED, NO_PLACE, (1, 7.5, -1, 0), 0, 0, 0),
    (WAYPOINT, mavlink.MAV_FRAME_GLOBAL_INT, (0, 0, 0, 0), 426619999, 446411111, 1800.25),
    (mavlink.MAV_CMD_DO_JUMP, NO_PLACE, (2, 3, 0, 0), 0, 0, 0),
    (mavlink.MAV_CMD_NAV_RETURN_TO_LAUNCH, NO_PLACE, (0, 0, 0, 0), 0, 0, 0)]
FENCE = [(mavlink.MAV_CMD_NAV_FENCE_POLYGON_VERTEX_INCLUSION, mavlink.MAV_FRAME_GLOBAL, (5, 0, 0, 0),
          426600000 + round(100000 * math.cos(2 * math.pi * i / 5)), 446400000 + round(100000 * math.sin(2 * math.pi * i / 5)), 0) for i in range(5)]
FENCE += [(mavlink.MAV_CMD_NAV_FENCE_CIRCLE_EXCLUSION, mavlink.MAV_FRAME_GLOBAL, (25, 0, 0, 0), 426630000, 446430000, 0)]
RALLY = [(mavlink.MAV_CMD_NAV_RALLY_POINT, FRAME, (0, 0, 0, 0), 426600000 + 7000 * i, 446400000, 40 + i) for i in range(3)]
SENT = {'mission': MISSION, 'fence': FENCE, 'rally': RALLY}


def upload(simulator, sent, timeout=20):
    """As another ground station does it, on a link that the engine has no part in"""
    mav = mavlink.MAVLink(None, srcSystem=STATION)
    mav.robust_parsing = True
    end = time.monotonic() + timeout
    with simulator.connect() as link:
        link.settimeout(0.5)
        for part, kind in plan.PARTS.items():
            items = list(sent[part])
            if part == 'mission' and simulator.home_is_item_0:
                items.insert(0, (WAYPOINT, mavlink.MAV_FRAME_GLOBAL, (0, 0, 0, 0), 426600000, 446400000, 0))
            elif part == 'mission':             # the vehicle counts from 0
                items = [(i[0], i[1], (i[2][0] - 1, *i[2][1:]), *i[3:]) if i[0] == mavlink.MAV_CMD_DO_JUMP else i for i in items]
            again, done = 0, False
            started = False
            while not done:
                if time.monotonic() > end:
                    raise Failed(f'the other station could not upload the {part} in {timeout} s, the step proves nothing')
                if not started and time.monotonic() > again:
                    link.sendall(mavlink.MAVLink_mission_count_message(1, 1, len(items), kind).pack(mav))
                    again = time.monotonic() + 1
                try:
                    data = link.recv(65535)
                except TimeoutError:
                    continue
                for m in mav.parse_buffer(data) or []:
                    if getattr(m, 'target_system', None) != STATION or getattr(m, 'mission_type', None) != kind:
                        continue
                    if m.get_type() in ('MISSION_REQUEST', 'MISSION_REQUEST_INT'):
                        started = True
                        command, frame, params, x, y, z = items[m.seq]
                        link.sendall(mavlink.MAVLink_mission_item_int_message(1, 1, m.seq, frame, command, int(m.seq == 0), 1, *params, x, y, z,
                                                                             kind).pack(mav))
                    elif m.get_type() == 'MISSION_ACK':
                        if m.type != mavlink.MAV_MISSION_ACCEPTED:
                            raise Failed(f'the other station could not upload the {part}: {m}, the step proves nothing')
                        done = True


def compare(part, wanted, has):
    """What is wrong with the items that the engine has. `wanted`: what another reader finds"""
    if len(wanted) != len(has):
        return [f'{part}: the engine has {len(has)} items, the vehicle {len(wanted)}']
    problems = []
    for index, (want, item) in enumerate(zip(wanted, has), 1):
        scale = 1 if item['frame'] == NO_PLACE else 1e7
        p = item['params']
        values = (item['command'], item['frame'], item['autocontinue'], *p[:4], round(p[4] * scale), round(p[5] * scale), p[6])
        right = (want.command, want.frame, want.autocontinue, want.param1, want.param2, want.param3, want.param4, want.x, want.y, want.z)
        if values != right:
            problems.append(f'{part} #{index}: the engine has {values}, the vehicle {right}')
    return problems


def warnings(run):
    return {(one['kind'], one['part']) for one in run.app.ask('mission_state', 5, system=1)['warnings']}


def shape(d, inclusion=True):
    """A square of `d` degrees around the place where the vehicle starts"""
    return {'inclusion': inclusion, 'points': [[42.66 - d, 44.64 - d], [42.66 + d, 44.64 - d], [42.66 + d, 44.64 + d], [42.66 - d, 44.64 + d]]}


def item(command, *params, east=None, alt=20.0):
    """`east`: metres from the start; None for a command without a position"""
    params = [*params, 0, 0, 0, 0][:4]
    if east is None:
        return {'command': command, 'frame': NO_PLACE, 'params': params}
    return {'command': command, 'frame': mavlink.MAV_FRAME_GLOBAL_RELATIVE_ALT, 'params': params, 'lat': 42.66, 'lon': 44.64 + east / 81850, 'alt': alt}


def new_plan(size, alt=20.0):
    """As upload_mission of dh-engine takes it. Two with another `alt` differ in every part, with as many items"""
    return {'home': [42.66, 44.64, 1750],
            'mission': [item(mavlink.MAV_CMD_NAV_TAKEOFF, east=0, alt=alt)] + [item(WAYPOINT, east=30 * n, alt=alt) for n in range(1, size)],
            'fence': {'polygons': [shape(0.01 + alt / 1e5)], 'circles': [{'inclusion': False, 'radius': 25, 'center': [42.665, 44.645]}]},
            'rally': [[42.6605, 44.6405, alt], [42.6607, 44.6405, alt]]}


def wrong_with(run, wanted, parts=plan.WRONG):
    """What the vehicle has and `wanted` not, or the other way, by the reader that the engine has no part in"""
    named = {**wanted, 'mission': [{**one, 'command': mavlink.enums['MAV_CMD'][one['command']].name,
                                    'frame': mavlink.enums['MAV_FRAME'][one['frame']].name} for one in wanted['mission']]}
    has = plan.read(run.simulator)
    return [f'{part}: {text}' for part in parts for text in plan.WRONG[part](named, has[part])]


def connect(run):
    answer = run.app.ask('connect', 90, udp_port=run.ports.app, units='metric')
    if not answer['ok']:
        raise Failed(f'connect: {answer}')


def uploads(run, wanted, what='upload_mission'):
    """It must say that it is uploaded, and it must be so"""
    answer = run.app.ask('upload_mission', 120, **wanted)
    run.check(answer.get('ok') and answer['has'] == dict.fromkeys(SENT, 'new') and not answer['warning'], f'{what}: {answer}')
    run.problems += [f'{what}: {text}' for text in wrong_with(run, wanted)]
    return answer


def writes(run, start):
    return sorted({seen.name for seen in run.proxy.since(start, TO_VEHICLE)} & PLAN_WRITES)


def is_lost(state):
    return state['vehicles'][0]['lost']


def wait_until(what, so, timeout):
    end = time.monotonic() + timeout
    while not so():
        if time.monotonic() > end:
            raise Failed(f'{what}: not in {timeout} s')
        time.sleep(0.2)


def start_again(run, name, *arguments):
    """Another engine in the place of the one that runs, with a log of its own. The old one is gone without a word"""
    path = run.app.process.args[0]
    run.app.process.kill()
    run.app.process.wait(10)
    run.app.process.stdin.close()
    folder = run.work / name
    folder.mkdir()
    run.app = App(path, folder, arguments)


class Pilot:
    """Another station: the engine has no command that moves a vehicle. Not while the plan is read: only one can have this link"""
    # custom_mode of DO_SET_MODE: the one in which the mission is flown, and one in which the vehicle stays where it is
    MODES = {'arducopter': {'mission': (3,), 'other': (4,)}, 'px4': {'mission': (4, 4), 'other': (4, 3)}}

    def __init__(self, run):
        self.name, self.link = run.vehicle.name, run.simulator.connect()
        self.mav = mavlink.MAVLink(None, srcSystem=STATION)
        self.mav.robust_parsing = True
        self.link.settimeout(0.5)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.link.close()

    def until(self, so, timeout):
        """The first message for which `so` holds"""
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                data = self.link.recv(65535)
            except TimeoutError:
                continue
            for message in self.mav.parse_buffer(data) or []:
                if message.get_srcComponent() == 1 and so(message):
                    return message
        return None

    def command(self, command, *params, timeout=60):
        """Until the vehicle accepts it: it refuses to arm while it is starting"""
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            self.link.sendall(mavlink.MAVLink_command_long_message(1, 1, command, 0, *[*params, *[0] * 7][:7]).pack(self.mav))
            answer = self.until(lambda m: m.get_type() == 'COMMAND_ACK' and m.command == command, 2)
            if answer and answer.result == mavlink.MAV_RESULT_ACCEPTED:
                return
            time.sleep(0.5)
        raise Failed(f'the vehicle does not accept command {command} in {timeout} s, the step proves nothing')

    def mode(self, mode):
        self.command(mavlink.MAV_CMD_DO_SET_MODE, 1, *self.MODES[self.name][mode])

    def flies_the_mission(self):
        if self.name == 'px4':
            self.mode('mission')
            self.command(mavlink.MAV_CMD_COMPONENT_ARM_DISARM, 1)
            return
        self.mode('other')
        self.command(mavlink.MAV_CMD_COMPONENT_ARM_DISARM, 1)
        self.command(mavlink.MAV_CMD_NAV_TAKEOFF, 0, 0, 0, 0, 0, 0, 10)
        self.command(mavlink.MAV_CMD_SET_MESSAGE_INTERVAL, mavlink.MAVLINK_MSG_ID_GLOBAL_POSITION_INT, 500000)
        if not self.until(lambda m: m.get_type() == 'GLOBAL_POSITION_INT' and m.relative_alt > 8000, 60):
            raise Failed('the vehicle does not climb, the step proves nothing')
        self.mode('mission')


def mission_read(run):
    """Another station has uploaded all three parts: the engine reads exactly these, and writes nothing"""
    wait_for_home(run.simulator)            # ArduPilot has no room for a plan while it starts (NO_SPACE)
    upload(run.simulator, SENT)
    time.sleep(1.5)                         # until ArduPilot has taken the fence
    before = plan.read(run.simulator)
    sizes = {part: len(items) for part, items in before.items()}
    run.check(sizes == {part: len(items) for part, items in SENT.items()}, f'the vehicle has {sizes} items, the step proves nothing')
    start = time.monotonic()
    answer = run.app.ask('connect', 90, udp_port=run.ports.app, units='metric')
    if not answer['ok']:
        raise Failed(f'connect: {answer}')

    states = run.app.ask('mission_state', 5, system=1)
    for part, items in before.items():
        state = states[part]
        asked = len(items) + (part == 'mission' and run.simulator.home_is_item_0)
        expected = {'state': 'complete', 'count': len(items), 'why': '', 'requests': {'list': 1, 'item': asked}}
        has = {name: state[name] for name in expected}
        run.check(has == expected, f'mission_state, {part}: {has}, expected {expected}')
        run.check((state['id'] is not None) == (run.vehicle.name == 'px4'), f'{part}: id {state["id"]}')
    # None of it was uploaded from here
    run.check(warnings(run) == {('unverified', part) for part in SENT}, f'warnings: {states["warnings"]}')
    kinds = [event['kind'] for event in run.state()['events']]
    run.check(kinds.count('MissionComplete') == 1, f'events: {kinds}')

    answer = run.app.ask('download_mission', 60)
    run.check(answer['ok'] and not answer['message'], f'download_mission: {answer["ok"]}, {answer["message"]}')
    for part, items in before.items():
        numbers = [item['seq'] for item in answer[part]]
        run.check(numbers == list(range(len(numbers))), f'{part}: the items have the numbers {numbers}')
        home = part == 'mission' and run.simulator.home_is_item_0
        run.problems += compare(part, items, answer[part][int(home):])

    sent = {seen.name for seen in run.proxy.since(start, TO_VEHICLE)}
    run.check('TIMESYNC' in sent and sent <= READS, f'sent to the vehicle: {sorted(sent)}')
    after = plan.read(run.simulator)
    run.check([str(i) for items in before.values() for i in items] == [str(i) for items in after.values() for i in items],
              'the vehicle has another plan than before')


def mission_again(run):
    """What was read is uploaded again as it is. ArduPilot gives a command without a position, like DO_JUMP, back in frame 0"""
    wait_for_home(run.simulator)
    upload(run.simulator, SENT)
    time.sleep(1.5)
    before = plan.read(run.simulator)
    connect(run)
    has = run.app.ask('download_mission', 60)
    first = int(run.simulator.home_is_item_0)
    jump = next(one for one in has['mission'] if one['command'] == mavlink.MAV_CMD_DO_JUMP)
    run.check(jump['frame'] == (0 if first else NO_PLACE), f'DO_JUMP came back in frame {jump["frame"]}: the step proves something else')
    mission = [{'command': one['command'], 'frame': one['frame'], 'params': one['params'][:4],
                **({} if one['command'] in NO_PLACES else dict(zip(('lat', 'lon', 'alt'), one['params'][4:])))} for one in has['mission'][first:]]
    points = [one['params'][4:6] for one in has['fence']]
    answer = run.app.ask('upload_mission', 120, home=[42.66, 44.64, 0], mission=mission, rally=[one['params'][4:] for one in has['rally']],
                         fence={'polygons': [{'inclusion': True, 'points': points[:5]}],
                                'circles': [{'inclusion': False, 'radius': has['fence'][5]['params'][0], 'center': points[5]}]})
    run.check(answer.get('ok') and not answer['changed'], f'upload_mission: {answer}')
    after = plan.read(run.simulator)
    for part in SENT:
        run.check([values_of(one) for one in before[part]] == [values_of(one) for one in after[part]],
                  f'{part}: before {[values_of(one) for one in before[part]]}, after {[values_of(one) for one in after[part]]}')
    run.check(warnings(run) == set(), f'warnings: {warnings(run)}')


NO_PLACES = {mavlink.MAV_CMD_DO_CHANGE_SPEED, mavlink.MAV_CMD_DO_JUMP, mavlink.MAV_CMD_NAV_RETURN_TO_LAUNCH}


def values_of(one):
    # The _INT frames are other names of the same ones, and the engine sends the frame that it was given
    return one.seq, one.command, plan.FRAMES.get(one.frame, one.frame), one.param1, one.param2, one.param3, one.param4, one.x, one.y, one.z


def mission_parts(run):
    """One part alone: the others stay in the vehicle, also when the new plan has none of them. What is asked for and empty is erased"""
    wait_for_home(run.simulator)
    connect(run)
    old, new = new_plan(8), new_plan(5, alt=35.0)
    uploads(run, old)
    empty = {'fence': {'polygons': [], 'circles': []}, 'rally': []}
    answer = run.app.ask('upload_mission', 120, **{**new, **empty}, parts=['mission'])
    run.check(answer.get('ok') and answer['has'] == {'mission': 'new'} and not answer['warning'], f'the mission alone: {answer}')
    time.sleep(1.5)                         # ArduPilot erases a fence later
    run.problems += [f'the mission alone: {text}' for text in wrong_with(run, new, ['mission']) + wrong_with(run, old, ['fence', 'rally'])]
    run.check(warnings(run) == set(), f'warnings: {warnings(run)}')

    before = {part: state['requests']['list'] for part, state in run.app.ask('mission_state', 5, system=1).items() if part in SENT}
    answer = run.app.ask('download_mission', 60, parts=['rally'])
    run.check(answer['ok'] and set(SENT) & set(answer) == {'rally'}, f'download_mission: {answer}')
    run.problems += compare('rally', plan.read(run.simulator)['rally'], answer['rally'])
    states = run.app.ask('mission_state', 5, system=1)
    run.check(all(states[part]['requests']['list'] == before[part] for part in ('mission', 'fence')), f'asked again: {before}, {states}')
    run.check(all(states[part]['progress'] == 1 for part in SENT), f'progress: {states}')

    answer = run.app.ask('upload_mission', 120, **{**new, **empty}, parts=['fence'])
    run.check(answer.get('ok') and answer['uploaded'] == ['fence'], f'no geofence: {answer}')
    time.sleep(1.5)
    has = plan.read(run.simulator)
    run.check(has['fence'] == [], f'the vehicle still has a geofence: {has["fence"]}')
    run.problems += [f'no geofence: {text}' for text in wrong_with(run, new, ['mission']) + wrong_with(run, old, ['rally'])]


def mission_values(run):
    """The vehicle changes values without a word: uploaded, each change is said, and the engine shows what the vehicle has"""
    wait_for_home(run.simulator)
    connect(run)
    wanted = new_plan(4)
    if run.vehicle.name == 'px4':
        wanted['mission'][0]['params'][0] = 15                              # pitch of the takeoff
        expected = {(1, 'param1'): (15, 0)}
    else:
        wanted['mission'][1]['params'] = [1.5, 0, 0, 90]                    # hold, yaw
        wanted['mission'][2] = item(mavlink.MAV_CMD_NAV_LOITER_TURNS, 300, 0, 20, east=60)
        expected = {(2, 'param1'): (1.5, 1), (2, 'param4'): (90, 0), (3, 'param1'): (300, 255)}
    answer = run.app.ask('upload_mission', 120, **wanted)
    changed = {(one['item'], one['field']): (one['sent'], one['has']) for one in answer.get('changed', []) if one['part'] == 'mission'}
    run.check(answer.get('ok') and changed == expected and len(answer['changed']) == len(expected), f'expected {expected}: {answer}')
    run.check(('changed', 'mission') in warnings(run), f'warnings: {warnings(run)}')
    has = run.app.ask('download_mission', 60)
    for part, items in plan.read(run.simulator).items():
        run.problems += compare(part, items, has[part][int(part == 'mission' and run.simulator.home_is_item_0):])


def mission_wrong_part(run):
    """Something cannot be right: nothing at all is sent, and the reason is said"""
    wait_for_home(run.simulator)
    connect(run)
    before = plan.read(run.simulator)
    right = new_plan(4)
    line = {'inclusion': True, 'points': shape(0.01)['points'][:2]}
    wrong = {'fence': {**right, 'fence': {'polygons': [line], 'circles': []}},
             'mission': {**right, 'mission': right['mission'][:2] + [item(WAYPOINT, None, east=60)]}}
    start = time.monotonic()
    for part, one in wrong.items():
        answer = run.app.ask('upload_mission', 30, **one)
        run.check(not answer['ok'] and answer['uploaded'] == [] and f'{part}: #' in answer['message'], f'{part}: {answer}')
    run.check(writes(run, start) == [], f'sent to the vehicle: {writes(run, start)}')
    after = plan.read(run.simulator)
    run.check(str(before) == str(after), 'the vehicle has another plan than before')


def mission_while_flying(run):
    """The vehicle flies its mission: another one is refused, in this mode and in another one, and the mission goes on"""
    wait_for_home(run.simulator)
    connect(run)
    flown = new_plan(12, 15.0)
    uploads(run, flown)
    with Pilot(run) as pilot:
        pilot.flies_the_mission()

    def current():
        return (run.app.ask('mission_state', 5, system=1)['current'] or {}).get('item', 0)
    wait_until('the mission has begun', lambda: current() >= 2, 60)
    start = time.monotonic()
    for mode in ('mission', 'other'):
        before = current()
        if mode == 'other':
            with Pilot(run) as pilot:
                pilot.mode(mode)
            time.sleep(1.5)
        answer = run.app.ask('upload_mission', 30, **new_plan(12, 25.0))
        run.check(not answer['ok'] and answer['uploaded'] == [] and 'armed' in answer['message'], f'{mode}: {answer}')
        if mode == 'mission':
            wait_until('the mission goes on', lambda: current() > before, 40)
    run.check(writes(run, start) == [], f'sent to the vehicle: {writes(run, start)}')
    run.problems += wrong_with(run, flown)
    before = current()
    with Pilot(run) as pilot:
        pilot.mode('mission')
    wait_until('the mission goes on after the other mode', lambda: current() > before, 40)


def cut_at_item(run, number):
    def cut():
        run.proxy.cut = True
    run.proxy.at('MISSION_ITEM_INT', number, cut)


def check_broken_off(run, old, new, start):
    """An upload of `new` has ended after some items, and the vehicle was read since. Only read"""
    px4 = run.vehicle.name == 'px4'
    run.check(writes(run, start) == [], f'sent to the vehicle by itself: {writes(run, start)}')
    # ArduPilot has written the first items over the old ones, and PX4 keeps the old plan until the new one is whole
    old_is_there = not wrong_with(run, old, ['mission'])
    run.check(old_is_there == px4 and wrong_with(run, new, ['mission']), 'the vehicle does not have what it should, the step proves nothing')
    expected = set() if px4 else {('untrusted', 'mission')}
    run.check(warnings(run) == expected, f'warnings: {warnings(run)}, expected {expected}')


def mission_cut(run):
    """The link is gone in the middle of the mission: unknown. Afterwards it is only read, and ArduPilot has a mixture"""
    wait_for_home(run.simulator)
    connect(run)
    old, new = new_plan(10, 15.0), new_plan(10, 25.0)
    uploads(run, old, 'the first plan')
    cut_at_item(run, 6)
    answer = run.app.ask('upload_mission', 60, **new)
    run.check(not answer['ok'] and answer['uploaded'] == [] and answer['has']['mission'] == 'unknown' and 'heartbeat' in answer['message'], f'cut: {answer}')
    run.check(('untrusted', 'mission') in warnings(run), f'while the link is cut: {warnings(run)}')
    time.sleep(12)
    back = time.monotonic()
    run.proxy.cut = False
    run.wait('the vehicle is back', lambda state: not is_lost(state), 10)

    def read():
        # Not until the reading has begun: before that the state is the one of the upload
        states = run.app.ask('mission_state', 5, system=1)
        return all(states[part]['state'] == 'complete' for part in SENT) and any(s.name == 'MISSION_REQUEST_LIST' for s in run.proxy.since(back, TO_VEHICLE))
    wait_until('the plan is read again', read, 40)
    time.sleep(3)
    check_broken_off(run, old, new, back)
    uploads(run, new, 'the second try')
    run.check(warnings(run) == set(), f'after the second try: {warnings(run)}')


def mission_mark_kept(run):
    """The program is killed in the middle of an upload. The next one knows it from the disk; one without that folder cannot, and says
    that the plan is not verified"""
    wait_for_home(run.simulator)
    state = '--state', str(run.work / 'state')
    start_again(run, 'first', *state)
    connect(run)
    old, new = new_plan(10, 15.0), new_plan(10, 25.0)
    uploads(run, old, 'the first plan')
    cut_at_item(run, 6)
    run.app.process.stdin.write(json.dumps({'cmd': 'upload_mission', **new}) + '\n')
    run.app.process.stdin.flush()
    wait_until('the upload is cut', lambda: run.proxy.cut, 20)
    start_again(run, 'second', *state)
    time.sleep(9)                                   # until the vehicle has given the upload up
    run.proxy.cut = False
    back = time.monotonic()
    connect(run)
    time.sleep(2)                                   # until it has said its number
    check_broken_off(run, old, new, back)
    start_again(run, 'third', '--state', str(run.work / 'empty'))
    connect(run)
    time.sleep(2)
    run.check(warnings(run) == {('unverified', part) for part in SENT}, f'without the folder: {warnings(run)}')
    start_again(run, 'fourth', *state)
    connect(run)
    uploads(run, new, 'the second try')
    run.check(warnings(run) == set(), f'after the second try: {warnings(run)}')


def mission_late_count(run):
    """A copy of MISSION_COUNT comes after the end and opens the upload again: the vehicle gets the same items"""
    wait_for_home(run.simulator)
    connect(run)
    wanted = new_plan(8)
    uploads(run, wanted)
    copy = mavlink.MAVLink(None, srcSystem=255, srcComponent=190)
    count = len(wanted['mission']) + int(run.simulator.home_is_item_0)
    start = time.monotonic()
    run.proxy.vehicle_side.sendto(mavlink.MAVLink_mission_count_message(1, 1, count, 0).pack(copy), run.proxy.vehicle)
    time.sleep(3)
    items = [s for s in run.proxy.since(start, TO_VEHICLE) if s.name == 'MISSION_ITEM_INT']
    run.check(len(items) >= count, f'{len(items)} items were sent after the copy: the vehicle did not open it again, the step proves nothing')
    asked = time.monotonic()
    has = run.app.ask('download_mission', 60)
    run.check(has['ok'] and time.monotonic() - asked < 5, f'download_mission: {has["ok"]}, {has["message"]}, {time.monotonic() - asked:.1f} s')
    run.problems += wrong_with(run, wanted)
    run.check(warnings(run) == set(), f'warnings: {warnings(run)}')


def wrong_check(px4, answer, ok, confirm, changed=None):
    """Is an answer of check_before_arm another one than expected? PX4 calibrates its barometer by itself when it has GPS:
    CAL_BARO0_OFF may have another value too, and that one has to be confirmed as any other"""
    has = answer['params']['changed']
    baro = [one for one in has if px4 and one['name'] == 'CAL_BARO0_OFF' and None not in (one['before'], one['value'])]
    return (answer['ok'], answer['confirm']) != (ok, confirm or bool(baro)) \
        or (changed is not None and [one for one in has if one not in baro] != changed)


def mission_before_arm(run):
    """One check before arming for the plan and the parameters: good after an upload; another station changes a parameter and then the
    plan, and the engine hears nothing of the parameter. The first has to be confirmed, the second is not ok"""
    wait_for_home(run.simulator)
    px4 = run.vehicle.name == 'px4'
    if px4:
        # It does that once after its start. Later it would set confirm in the check that is about names only, and hide what is wrong
        # there; and PX4 would send it by itself, with the new number of names, and the engine would read the list before the check
        wait_until('the barometer is calibrated', lambda: read_vehicle(run.work, run.simulator)['CAL_BARO0_OFF'] != 0, 30)
    connect(run)
    uploads(run, new_plan(6))
    name, value = ('MC_ROLL_P', 6.25) if px4 else ('FENCE_ALT_MAX', 80.0)

    def check(what, **expected):
        answer = run.app.ask('check_before_arm', 90, system=1)
        run.check(not wrong_check(px4, answer, **expected), f'{what}: {answer}, expected {expected}')
        return answer
    # PX4 lists a parameter when something in it has looked for it, and its check of the first plan looks for these. That comes some
    # time after the MISSION_ACK. Only the whole list shows it: asked by its name, PX4 answers for one that it does not list too
    new = {'FW_LND_ANG', 'MIS_DIST_1WP', 'MIS_TKO_LAND_REQ'} if px4 else set()
    if new:
        wait_until(f'the vehicle lists {sorted(new)}', lambda: new <= set(read_vehicle(run.work, run.simulator)), 20)
    answer = check('nothing has changed', ok=True, confirm=False)
    run.check(answer['message'] == '' and answer['warnings'] == [], f'nothing has changed: {answer}')
    changed = answer['params']['changed']
    names = {one['name'] for one in changed if one['before'] is None}
    run.check(names == new and not wrong_check(px4, answer, True, False, [one for one in changed if one['name'] in new]),
              f'new names: {changed}, expected {new}')

    before = run.app.ask('params', 10)['values'][name]
    run.proxy.use(Loss(always=[f'PARAM_VALUE:{name}']))
    with run.simulator.connect() as link:
        link.sendall(mavlink.MAVLink_param_set_message(1, 1, name.encode(), value, mavlink.MAV_PARAM_TYPE_REAL32).pack(
            mavlink.MAVLink(None, srcSystem=STATION)))
        time.sleep(2)
    run.check(sum(run.proxy.use(Loss()).lost.values()) >= 1, 'the vehicle has said nothing that could be lost, the step proves nothing')
    run.check(run.app.ask('params', 10)['values'][name] == before != value, f'the engine has {name} = {value} already, the step proves nothing')
    check('a parameter is another one', ok=True, confirm=True, changed=[{'name': name, 'before': before, 'value': value}])
    check('once it was said', ok=True, confirm=False)

    upload(run.simulator, SENT)
    time.sleep(1.5)
    answer = check('the plan is another one', ok=False, confirm=False)
    run.check(answer['params']['ok'] and 'mission' in answer['message'] and ('unverified', 'mission') in warnings(run), f'the plan is another one: {answer}')


SCENARIOS = {f.__name__.replace('_', '-'): f for f in (mission_read, mission_again, mission_parts, mission_values, mission_wrong_part, mission_while_flying,
                                                       mission_cut, mission_mark_kept, mission_late_count, mission_before_arm)}

if __name__ == '__main__':
    main(SCENARIOS, __doc__)
