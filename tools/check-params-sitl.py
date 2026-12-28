#!/usr/bin/env python3
"""Are the parameters in the autopilot the ones that the app wanted to write?

  tools/check-params-sitl.py read  tcp:127.0.0.1:5762 before.json     # everything the autopilot has
  ...run DroneHubGCS --unittest:StagedParametersTest with DRONEHUB_TEST_UDP set...
  tools/check-params-sitl.py check tcp:127.0.0.1:5762 before.json /tmp/dh-wanted.json

Reads with pymavlink on a link of its own, so nothing of the app takes part in the comparison.
"""
import json
import struct
import sys
import time

from pymavlink import mavutil

VEHICLE, AUTOPILOT = 1, 1    # sysid, compid
MAV_TYPE_GCS = 6


def from_autopilot(message):
    return (message.get_srcSystem(), message.get_srcComponent()) == (VEHICLE, AUTOPILOT)


def read(address):
    link = mavutil.mavlink_connection(address, source_system=240, dialect='ardupilotmega')
    # ArduPilot passes the heartbeat of the app on to this link, and it can be the first one here
    heartbeat, end = None, time.time() + 20
    while heartbeat is None and time.time() < end:
        link.mav.heartbeat_send(MAV_TYPE_GCS, 8, 0, 0, 0)
        message = link.recv_match(type='HEARTBEAT', blocking=True, timeout=1)
        if message and from_autopilot(message) and message.type != MAV_TYPE_GCS:
            heartbeat = message
    if heartbeat is None:
        sys.exit(f'no heartbeat from vehicle {VEHICLE}')
    px4 = heartbeat.autopilot == 12
    values, count, idle = {}, None, 0
    link.mav.param_request_list_send(VEHICLE, AUTOPILOT)
    while idle < 8 and (count is None or len(values) < count):
        message = link.recv_match(type='PARAM_VALUE', blocking=True, timeout=1)
        if message is None:
            idle += 1
            if count is not None:
                have = {index for index, _ in values.values()}
                for index in [i for i in range(count) if i not in have][:40]:
                    link.mav.param_request_read_send(VEHICLE, AUTOPILOT, b'', index)
            continue
        if not from_autopilot(message):         # a camera or a gimbal has parameters too
            continue
        idle = 0
        if message.param_index == 65535:
            continue
        count = message.param_count
        value = message.param_value
        if px4 and message.param_type != 9:     # PX4 sends the bytes of an integer in the float
            value = struct.unpack('<i', struct.pack('<f', value))[0]
        values[message.param_id] = (message.param_index, value)
    if count is None or len(values) < count:
        sys.exit(f'read {len(values)} of {count} parameters')
    return {name: value for name, (_, value) in values.items()}


def same(a, b):
    if isinstance(a, int) and isinstance(b, int):       # PX4: no float in between, so nothing may be rounded
        return a == b
    return a == b or abs(a - b) <= 4e-7 * max(abs(a), abs(b))


def main():
    mode, address, before_path = sys.argv[1:4]
    if mode == 'read':
        values = read(address)
        json.dump(values, open(before_path, 'w'))
        print(f'{len(values)} parameters')
        return
    before, wanted, after = json.load(open(before_path)), json.load(open(sys.argv[4])), read(address)
    wrong = [(n, before.get(n), v, after.get(n)) for n, v in wanted.items() if n not in after or not same(after[n], v)]
    others = [(n, v, after[n]) for n, v in before.items() if n in after and n not in wanted and not same(after[n], v)]
    print(f'wanted {len(wanted)}, right {len(wanted) - len(wrong)}, wrong {len(wrong)}; changed without being asked {len(others)}')
    for name, old, value, now in wrong:
        print(f'  WRONG {name}: was {old}, wanted {value}, has {now}')
    for name, old, now in others:
        print(f'  CHANGED {name}: was {old}, has {now}')
    sys.exit(1 if wrong else 0)


if __name__ == '__main__':
    main()
