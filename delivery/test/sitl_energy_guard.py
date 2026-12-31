#!/usr/bin/env python3
"""The energy guard in ArduCopter SITL: fly away in Guided until the script orders RTL, and see what is left after landing.

    sitl_energy_guard.py --arducopter FILE --defaults copter.parm [--wind M/S] [--capacity MAH] [--instance N] [--speedup N]

Needs pymavlink. Starts and stops only its own arducopter. Prints one line of JSON with what was measured; exit 0 when the
script ordered RTL, the vehicle landed at home or at the rally point, and not less than the reserve was left.
"""
import argparse
import contextlib
import json
import math
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

from pymavlink import mavutil

HOME = (-35.363261, 149.165230, 584, 353)
LUA = pathlib.Path(__file__).resolve().parent.parent / 'lua' / 'dh_energy_guard.lua'


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--arducopter', type=pathlib.Path, required=True)
    parser.add_argument('--defaults', type=pathlib.Path, required=True)
    parser.add_argument('--wind', type=float, default=0, help='m/s from the south: in the back on the way out, against on the way back')
    parser.add_argument('--capacity', type=int, default=2000)
    parser.add_argument('--reserve', type=int, default=25)
    parser.add_argument('--instance', type=int, default=7)
    parser.add_argument('--speedup', type=int, default=5)
    parser.add_argument('--drag', type=float, default=0, help='EK3_DRAG_BCOEF_X/Y: with it the EKF of a copter estimates the wind')
    parser.add_argument('--mcoef', type=float, default=0.209, help='EK3_DRAG_MCOEF, with --drag')
    parser.add_argument('--rally', type=float, default=0, help='m north of home, on the way: one rally point there')
    parser.add_argument('--rally-limit', type=float, default=0.3, help='RALLY_LIMIT_KM. 0.3 is what a copter has unless it is set')
    parser.add_argument('--param', action='append', default=[], metavar='NAME=VALUE', help='one more parameter of the vehicle')
    arguments = parser.parse_args()

    work = pathlib.Path(tempfile.mkdtemp(prefix='dheg-sitl-'))
    (work / 'scripts').mkdir()
    shutil.copy(LUA, work / 'scripts')
    extra = work / 'extra.parm'
    lines = ['SCR_ENABLE 1', f'BATT_CAPACITY {arguments.capacity}', f'SIM_BATT_CAP_AH {arguments.capacity / 1000}',
             'BATT_FS_LOW_ACT 0', 'BATT_FS_CRT_ACT 0', 'FS_GCS_ENABLE 0',
             f'SIM_WIND_SPD {arguments.wind}', 'SIM_WIND_DIR 180', f'RALLY_LIMIT_KM {arguments.rally_limit}']
    lines += [one.replace('=', ' ') for one in arguments.param]
    if arguments.drag:
        # 17.209 and 0.209 are what ArduPilot's own tests give the simulated quad
        lines += [f'EK3_DRAG_BCOEF_X {arguments.drag}', f'EK3_DRAG_BCOEF_Y {arguments.drag}', f'EK3_DRAG_MCOEF {arguments.mcoef}']
    extra.write_text('\n'.join(lines) + '\n')
    log = open(work / 'arducopter.log', 'w')
    process = subprocess.Popen([str(arguments.arducopter), f'-I{arguments.instance}', '--model', '+', '--speedup', str(arguments.speedup),
                                '--defaults', f'{arguments.defaults},{extra}', '--home', ','.join(map(str, HOME))],
                               cwd=work, stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
    result = {'work': str(work), 'wind': arguments.wind, 'capacity': arguments.capacity, 'reserve_percent': arguments.reserve,
              'drag': arguments.drag, 'rally_m': arguments.rally, 'rally_limit_km': arguments.rally_limit, 'params': arguments.param, 'said': []}
    try:
        ok = fly(arguments, result)
    finally:
        process.terminate()
        try:
            process.wait(10)
        except subprocess.TimeoutExpired:
            process.kill()
    print(json.dumps(result, ensure_ascii=False))
    return 0 if ok else 1


def fly(arguments, result):
    with contextlib.redirect_stdout(sys.stderr):        # pymavlink says "Connection refused sleeping" there while it waits
        link = connect(arguments)
    return flown(arguments, result, link)


def connect(arguments):
    return mavutil.mavlink_connection(f'tcp:127.0.0.1:{5760 + 10 * arguments.instance}', retries=30, source_system=250)


def flown(arguments, result, link):
    link.wait_heartbeat(timeout=60)
    state = {'mode': None, 'armed': False, 'position': None, 'consumed': None, 'ms': 0, 'amps': None, 'track': []}

    def pump(seconds=0.2):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            message = link.recv_match(blocking=True, timeout=0.1)
            if message is None:
                continue
            kind = message.get_type()
            if kind == 'HEARTBEAT' and message.get_srcComponent() == 1:
                state['mode'] = message.custom_mode
                state['armed'] = bool(message.base_mode & mavutil.mavlink.MAV_MODE_FLAG_SAFETY_ARMED)
            elif kind == 'GLOBAL_POSITION_INT':
                state['position'] = (message.lat / 1e7, message.lon / 1e7, message.relative_alt / 1000)
                state['ms'] = message.time_boot_ms
                if state['mode'] == 6 and state['armed'] and state['ms'] - (state['track'][-1][0] if state['track'] else 0) >= 5000:
                    state['track'].append((state['ms'], round(distance()), round(message.relative_alt / 1000, 1), state['amps'], state['consumed']))
            elif kind == 'BATTERY_STATUS':
                state['consumed'] = message.current_consumed
                state['amps'] = message.current_battery / 100
            elif kind == 'STATUSTEXT' and message.text.startswith('DHEG'):
                result['said'].append(message.text)
                print(message.text, file=sys.stderr, flush=True)

    def wait(condition, seconds, what):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            pump()
            if condition():
                return True
        result['failed'] = what
        return False

    def set_param(name, value):
        for _ in range(5):
            link.mav.param_set_send(link.target_system, 1, name.encode(), value, mavutil.mavlink.MAV_PARAM_TYPE_REAL32)
            message = link.recv_match(type='PARAM_VALUE', blocking=True, timeout=2)
            if message and message.param_id == name and abs(message.param_value - value) < 1e-3:
                return True
        return False

    def distance():
        lat, lon, _ = state['position']
        north = (lat - HOME[0]) * 111319.5
        east = (lon - HOME[1]) * 111319.5 * math.cos(math.radians(HOME[0]))
        return math.hypot(north, east)

    link.mav.request_data_stream_send(link.target_system, 1, mavutil.mavlink.MAV_DATA_STREAM_ALL, 4, 1)
    real = lambda sim: sim / arguments.speedup + 5          # seconds of this computer for seconds of the vehicle
    if not wait(lambda: any('loaded' in text for text in result['said']) or time.monotonic() < 0, real(60), 'the script did not say that it is loaded'):
        # It says so before anybody listens when the vehicle starts fast: its parameters show that it runs
        result.pop('failed')
    if not (set_param('DHEG_ENABLE', 1) and set_param('DHEG_RESERVE', arguments.reserve)):
        result['failed'] = 'the parameters of the script are not there: it does not run'
        return False

    if arguments.rally:
        rally = (HOME[0] + arguments.rally / 111319.5, HOME[1])
        link.mav.mission_count_send(link.target_system, 1, 1, mavutil.mavlink.MAV_MISSION_TYPE_RALLY)
        if not link.recv_match(type=['MISSION_REQUEST_INT', 'MISSION_REQUEST'], blocking=True, timeout=10):
            result['failed'] = 'the vehicle did not ask for the rally point'
            return False
        link.mav.mission_item_int_send(link.target_system, 1, 0, mavutil.mavlink.MAV_FRAME_GLOBAL_RELATIVE_ALT_INT,
                                       mavutil.mavlink.MAV_CMD_NAV_RALLY_POINT, 0, 1, 0, 0, 0, 0,
                                       int(rally[0] * 1e7), int(rally[1] * 1e7), 30, mavutil.mavlink.MAV_MISSION_TYPE_RALLY)
        ack = link.recv_match(type='MISSION_ACK', blocking=True, timeout=10)
        if not ack or ack.type != mavutil.mavlink.MAV_MISSION_ACCEPTED:
            result['failed'] = f'the rally point was not taken: {ack}'
            return False

    link.set_mode(4)
    armed = False
    for _ in range(60):
        link.mav.command_long_send(link.target_system, 1, mavutil.mavlink.MAV_CMD_COMPONENT_ARM_DISARM, 0, 1, 0, 0, 0, 0, 0, 0)
        if wait(lambda: state['armed'], real(5), 'not armed'):
            armed = True
            break
        link.set_mode(4)
    if not armed:
        return False
    result.pop('failed', None)
    link.mav.command_long_send(link.target_system, 1, mavutil.mavlink.MAV_CMD_NAV_TAKEOFF, 0, 0, 0, 0, 0, 0, 0, 30)
    if not wait(lambda: state['position'] and state['position'][2] > 27, real(60), 'did not take off'):
        return False
    # 5 km to the north: farther than the battery allows
    link.mav.set_position_target_global_int_send(0, link.target_system, 1, mavutil.mavlink.MAV_FRAME_GLOBAL_RELATIVE_ALT_INT, 0x0DF8,
                                                 int((HOME[0] + 5000 / 111319.5) * 1e7), int(HOME[1] * 1e7), 30, 0, 0, 0, 0, 0, 0, 0, 0)
    if not wait(lambda: state['mode'] == 6, real(900), 'RTL was not ordered in 900 s'):
        result['distance_at_end'] = round(distance())
        result['consumed_at_end'] = state['consumed']
        return False
    result['rtl_at_m'] = round(distance())
    result['consumed_at_rtl'] = state['consumed']
    at_rtl = state['ms']
    if not wait(lambda: not state['armed'], real(900), 'did not land in 900 s'):
        return False
    result['from_home_m'] = round(distance(), 1)
    landed_at = result['from_home_m'] if not arguments.rally else min(result['from_home_m'], abs(result['from_home_m'] - arguments.rally))
    result['landed'] = 'home' if result['from_home_m'] < 5 else 'rally point' if landed_at < 5 else 'elsewhere'
    result['consumed_at_landing'] = state['consumed']
    result['back_s'] = round((state['ms'] - at_rtl) / 1000)
    result['back_mah'] = state['consumed'] - result['consumed_at_rtl']
    result['track'] = state['track']        # ms, m from home, m high, A, mAh
    left = arguments.capacity - state['consumed']
    result['left_percent'] = round(100 * left / arguments.capacity, 1)
    result['ordered_by_script'] = any(text.startswith('DHEG: RTL:') for text in result['said'])
    return result['ordered_by_script'] and result['landed'] != 'elsewhere' and result['left_percent'] >= arguments.reserve


if __name__ == '__main__':
    sys.exit(main())
