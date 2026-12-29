#!/usr/bin/env python3
"""Checks how the engine reads the plan of a real autopilot in simulation (README.md).

  engine/test/sitl/run_mission.py engine/build/dh-engine --arducopter FILE [--instance 7] [--work DIR] [scenario ...]
"""
import math
import time

from run_link import Failed, main, mavlink
import plan
from proxy import TO_VEHICLE
from run import wait_for_home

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
    run.check(states['warnings'] == [], f'warnings: {states["warnings"]}')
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


SCENARIOS = {f.__name__.replace('_', '-'): f for f in (mission_read,)}

if __name__ == '__main__':
    main(SCENARIOS, __doc__)
