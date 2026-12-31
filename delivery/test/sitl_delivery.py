#!/usr/bin/env python3
"""The delivery in ArduCopter SITL: a mission with a NAV_SCRIPT_TIME for dh_delivery.lua, and what the vehicle and the servo did.

    sitl_delivery.py --arducopter FILE --defaults copter.parm [--expect released|refused|interrupted] [--wind M/S]
                     [--no-rangefinder] [--rtl-during] [--height M] [--release M] [--param NAME=VALUE] [--instance N]

Needs pymavlink. Starts and stops only its own arducopter. Prints one line of JSON with what was measured; exit 0 when what
--expect names has happened: the servo opened at the height and shut, and the mission went on; or it refused, the servo stayed
shut, and the mission went on; or another mode ended it and the servo is shut.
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
LUA = pathlib.Path(__file__).resolve().parent.parent / 'lua' / 'dh_delivery.lua'
SERVO = 9                           # the output that gets the function of the script
SHUT, OPEN = 1100, 1900
AUTO, GUIDED, RTL = 3, 4, 6
PLACE_NORTH = 60                    # m from home
NAV_SCRIPT_TIME = 42702


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--arducopter', type=pathlib.Path, required=True)
    parser.add_argument('--defaults', type=pathlib.Path, required=True)
    parser.add_argument('--expect', choices=('released', 'refused', 'interrupted'), default='released')
    parser.add_argument('--wind', type=float, default=0, help='m/s from the west')
    parser.add_argument('--no-rangefinder', action='store_true')
    parser.add_argument('--rtl-during', action='store_true', help='RTL when the vehicle is halfway down')
    parser.add_argument('--auto-again', action='store_true', help='with --rtl-during: Auto again when it is 25 m from the place')
    parser.add_argument('--auto-at-once', action='store_true', help='with --rtl-during: Auto again at once, still at the place and low')
    parser.add_argument('--auto-after-open', action='store_true', help='RTL when the servo has opened, and Auto again at once')
    parser.add_argument('--lose-range', action='store_true', help='halfway down the rangefinder says "too far" (RNGFND1_MAX 0.1)')
    parser.add_argument('--off-while-open', action='store_true', help='DHDL_ENABLE 0 when the servo has opened')
    parser.add_argument('--height', type=float, default=15, help='m above home of the waypoint above the place')
    parser.add_argument('--release', type=float, default=4, help='m above the ground, arg1 of the command')
    parser.add_argument('--instance', type=int, default=9)
    parser.add_argument('--speedup', type=int, default=5)
    parser.add_argument('--param', action='append', default=[], metavar='NAME=VALUE', help='one more parameter, of the vehicle or of the script')
    arguments = parser.parse_args()

    work = pathlib.Path(tempfile.mkdtemp(prefix='dhdl-sitl-'))
    (work / 'scripts').mkdir()
    shutil.copy(LUA, work / 'scripts')
    extra = work / 'extra.parm'
    lines = ['SCR_ENABLE 1', 'FS_GCS_ENABLE 0', f'SIM_WIND_SPD {arguments.wind}', 'SIM_WIND_DIR 270', f'SERVO{SERVO}_FUNCTION 94']
    if not arguments.no_rangefinder:
        lines += ['RNGFND1_TYPE 100', 'RNGFND1_ORIENT 25', 'RNGFND1_MIN 0.2', 'RNGFND1_MAX 40']
    extra.write_text('\n'.join(lines) + '\n')
    log = open(work / 'arducopter.log', 'w')
    process = subprocess.Popen([str(arguments.arducopter), f'-I{arguments.instance}', '--model', '+', '--speedup', str(arguments.speedup),
                                '--defaults', f'{arguments.defaults},{extra}', '--home', ','.join(map(str, HOME))],
                               cwd=work, stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
    result = {'work': str(work), 'expect': arguments.expect, 'wind': arguments.wind, 'rangefinder': not arguments.no_rangefinder,
              'height': arguments.height, 'release': arguments.release, 'params': arguments.param, 'said': [], 'servo': []}
    try:
        with contextlib.redirect_stdout(sys.stderr):    # pymavlink says "Connection refused sleeping" there while it waits
            link = mavutil.mavlink_connection(f'tcp:127.0.0.1:{5760 + 10 * arguments.instance}', retries=30, source_system=250)
        ok = flown(arguments, result, link)
    finally:
        process.terminate()
        try:
            process.wait(10)
        except subprocess.TimeoutExpired:
            process.kill()
    result['ok'] = ok
    print(json.dumps(result, ensure_ascii=False))
    return 0 if ok else 1


def flown(arguments, result, link):
    link.wait_heartbeat(timeout=60)
    state = {'mode': None, 'armed': False, 'position': None, 'range': None, 'seq': None, 'pwm': None, 'lowest': None, 'watch': False, 'most': -1}

    def from_place():
        lat, lon, _ = state['position']
        north = (lat - HOME[0]) * 111319.5 - PLACE_NORTH
        east = (lon - HOME[1]) * 111319.5 * math.cos(math.radians(HOME[0]))
        return math.hypot(north, east)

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
                if state['watch']:
                    state['lowest'] = min(state['lowest'] or 1e9, message.relative_alt / 1000)
            elif kind == 'RANGEFINDER':
                state['range'] = round(message.distance, 2)
            elif kind == 'DISTANCE_SENSOR' and message.orientation == 25:
                state['range'] = message.current_distance / 100
            elif kind == 'MISSION_CURRENT':
                state['seq'] = message.seq
                if state['mode'] == AUTO:
                    state['most'] = max(state['most'], message.seq)      # after its end the mission is at 0 again
            elif kind == 'SERVO_OUTPUT_RAW':
                pwm = getattr(message, f'servo{SERVO}_raw')
                if pwm != state['pwm']:
                    state['pwm'] = pwm
                    position = state['position']
                    result['servo'].append({'pwm': pwm, 'range': state['range'], 'above_home': position and round(position[2], 2),
                                            'from_place': position and round(from_place(), 2)})
            elif kind == 'STATUSTEXT' and message.text.startswith('DHDL'):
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

    def said(words):
        return [text for text in result['said'] if words in text]

    link.mav.request_data_stream_send(link.target_system, 1, mavutil.mavlink.MAV_DATA_STREAM_ALL, 5, 1)
    real = lambda sim: sim / arguments.speedup + 5          # seconds of this computer for seconds of the vehicle
    wait(lambda: bool(said('loaded')), real(60), '')        # it may have said so before anybody listened: its parameters show that it runs
    result.pop('failed', None)
    for one in arguments.param:
        name, value = one.split('=')
        if not set_param(name, float(value)):
            result['failed'] = f'{name} was not taken'
            return False
    if not set_param('DHDL_ENABLE', 1):
        result['failed'] = 'the parameters of the script are not there: it does not run'
        return False
    if not wait(lambda: state['pwm'] == SHUT, real(20), f'the servo was not put to {SHUT} when the script was switched on: {state["pwm"]}'):
        return False

    north = lambda metres: int((HOME[0] + metres / 111319.5) * 1e7)
    east = int(HOME[1] * 1e7)
    relative = mavutil.mavlink.MAV_FRAME_GLOBAL_RELATIVE_ALT_INT
    items = [
        (mavutil.mavlink.MAV_FRAME_GLOBAL_INT, mavutil.mavlink.MAV_CMD_NAV_WAYPOINT, (0, 0, 0, 0), north(0), east, HOME[2]),
        (relative, mavutil.mavlink.MAV_CMD_NAV_TAKEOFF, (0, 0, 0, 0), 0, 0, arguments.height),
        (relative, mavutil.mavlink.MAV_CMD_NAV_WAYPOINT, (0, 0, 0, 0), north(PLACE_NORTH), east, arguments.height),
        (relative, NAV_SCRIPT_TIME, (1, 0, arguments.release, 0), 0, 0, 0),
        (relative, mavutil.mavlink.MAV_CMD_NAV_WAYPOINT, (0, 0, 0, 0), north(2 * PLACE_NORTH), east, arguments.height),
        (relative, mavutil.mavlink.MAV_CMD_NAV_RETURN_TO_LAUNCH, (0, 0, 0, 0), 0, 0, 0),
    ]
    link.mav.mission_count_send(link.target_system, 1, len(items), mavutil.mavlink.MAV_MISSION_TYPE_MISSION)
    for _ in range(len(items) * 3):
        message = link.recv_match(type=['MISSION_REQUEST_INT', 'MISSION_REQUEST', 'MISSION_ACK'], blocking=True, timeout=10)
        if message is None or message.get_type() == 'MISSION_ACK':
            break
        frame, command, (p1, p2, p3, p4), x, y, z = items[message.seq]
        link.mav.mission_item_int_send(link.target_system, 1, message.seq, frame, command, 0, 1, p1, p2, p3, p4, x, y, z,
                                       mavutil.mavlink.MAV_MISSION_TYPE_MISSION)
    if message is None or message.get_type() != 'MISSION_ACK' or message.type != mavutil.mavlink.MAV_MISSION_ACCEPTED:
        result['failed'] = f'the mission was not taken: {message}'
        return False

    link.set_mode(GUIDED)
    armed = False
    for _ in range(60):
        link.mav.command_long_send(link.target_system, 1, mavutil.mavlink.MAV_CMD_COMPONENT_ARM_DISARM, 0, 1, 0, 0, 0, 0, 0, 0)
        if wait(lambda: state['armed'], real(5), 'not armed'):
            armed = True
            break
        link.set_mode(GUIDED)
    if not armed:
        return False
    result.pop('failed', None)
    link.mav.command_long_send(link.target_system, 1, mavutil.mavlink.MAV_CMD_NAV_TAKEOFF, 0, 0, 0, 0, 0, 0, 0, arguments.height)
    if not wait(lambda: state['position'] and state['position'][2] > arguments.height - 2, real(60), 'did not take off'):
        return False
    link.set_mode(AUTO)
    # A command that is refused at once is over before it is seen here
    if not wait(lambda: state['most'] >= 3, real(120), f'the mission did not come to the command of the script: item {state["seq"]}'):
        return False
    state['watch'] = True
    result['began'] = {'above_home': round(state['position'][2], 2), 'range': state['range'], 'from_place': round(from_place(), 2)}

    if arguments.auto_after_open:
        if not wait(lambda: state['pwm'] == OPEN, real(120), 'the servo did not open'):
            return False
        link.set_mode(RTL)
        if not wait(lambda: bool(said('interrupted after the servo had opened')), real(10), 'the script did not say that it was interrupted'):
            return False
        result['auto_again_above_home'] = round(state['position'][2], 2)
        link.set_mode(AUTO)
        if not wait(lambda: bool(said('the servo has opened here before')), real(20), 'the script did not refuse the item that began anew'):
            return False
        result['refused_above_home'] = round(state['position'][2], 2)
        if not wait(lambda: state['most'] >= 4, real(120), 'the mission did not go on'):
            return False
        result['went_on_above_home'] = round(state['position'][2], 2)
        opened = [one for one in result['servo'] if one['pwm'] == OPEN]
        return (len(opened) == 1 and state['pwm'] == SHUT and result['refused_above_home'] < arguments.height - 3
                and result['went_on_above_home'] > arguments.height - 2 and bool(said('back up')))

    if arguments.rtl_during:
        halfway = (arguments.height + arguments.release) / 2
        if not wait(lambda: state['position'][2] < halfway, real(60), 'did not come halfway down'):
            return False
        link.set_mode(RTL)
        if not wait(lambda: bool(said('interrupted')), real(10), 'the script did not say that it was interrupted'):
            return False
        if arguments.auto_at_once:
            result['auto_again_above_home'] = round(state['position'][2], 2)
            link.set_mode(AUTO)
            if not wait(lambda: bool(said('back up')), real(120), 'the script did not say that it is back up'):
                return False
            pump(real(3))
            result['back_up'] = {'above_home': round(state['position'][2], 2)}
            opened = [one for one in result['servo'] if one['pwm'] == OPEN]
            return (len(opened) == 1 and state['pwm'] == SHUT and opened[0]['from_place'] <= 2.5
                    and state['position'][2] > arguments.height - 2 and bool(said('released')))
        if arguments.auto_again:
            if not wait(lambda: from_place() > 25, real(60), 'did not come 25 m from the place'):
                return False
            result['auto_again_at'] = round(from_place(), 1)
            link.set_mode(AUTO)
            if not wait(lambda: bool(said('refused')), real(20), 'the script did not refuse the command that began anew'):
                return False
            # RTL has climbed by then: when the vehicle is not low, the command ends at once and nothing is said of a climb
            if not wait(lambda: bool(said('back up')) or state['most'] >= 4, real(60), 'the command did not end'):
                return False
            pump(real(3))
            result['lowest_above_home'] = round(state['lowest'], 2)
            result['back_up'] = {'above_home': round(state['position'][2], 2)}
            return (arguments.expect == 'refused' and state['pwm'] == SHUT and bool(said('from its waypoint'))
                    and state['position'][2] > arguments.height - 2
                    and not any(one['pwm'] == OPEN for one in result['servo']))
        pump(real(5))
        result['lowest_above_home'] = round(state['lowest'], 2)
        result['mode'] = state['mode']
        return (arguments.expect == 'interrupted' and state['pwm'] == SHUT and state['mode'] == RTL
                and not any(one['pwm'] == OPEN for one in result['servo']))

    halfway = (arguments.height + arguments.release) / 2
    if arguments.lose_range:
        if not wait(lambda: state['position'][2] < halfway, real(60), 'did not come halfway down'):
            return False
        result['lost_at'] = round(state['position'][2], 2)
        if not set_param('RNGFND1_MAX', 0.1):
            result['failed'] = 'RNGFND1_MAX was not taken'
            return False
    if arguments.off_while_open:
        if not wait(lambda: state['pwm'] == OPEN, real(120), 'the servo did not open'):
            return False
        if not set_param('DHDL_ENABLE', 0):
            result['failed'] = 'DHDL_ENABLE 0 was not taken'
            return False
    if not wait(lambda: state['most'] >= 4, real(300), f'the mission did not go on: item {state["seq"]}'):
        result['lowest_above_home'] = state['lowest'] and round(state['lowest'], 2)
        return False
    state['watch'] = False
    result['lowest_above_home'] = state['lowest'] and round(state['lowest'], 2)
    result['back_up'] = {'above_home': round(state['position'][2], 2)}
    opened = [one for one in result['servo'] if one['pwm'] == OPEN]
    high_again = state['position'][2] > arguments.height - 2
    if arguments.off_while_open:
        return len(opened) == 1 and state['pwm'] == SHUT and bool(said('switched off after the servo had opened'))
    if arguments.expect == 'released':
        return (len(opened) == 1 and state['pwm'] == SHUT and opened[0]['range'] is not None
                and abs(opened[0]['range'] - arguments.release) <= 0.6 and opened[0]['from_place'] <= 2.5
                and result['lowest_above_home'] is not None and result['lowest_above_home'] > arguments.release - 1 and high_again
                and bool(said('released')) and bool(said('back up, the mission goes on')) and not said('refused'))
    if arguments.expect == 'refused':
        if arguments.lose_range and result['lowest_above_home'] < result['lost_at'] - 2.5:
            result['failed'] = 'it went on down without the ground in sight'
            return False
        return not opened and state['pwm'] == SHUT and high_again and len(said('refused')) == 1
    return False


if __name__ == '__main__':
    sys.exit(main())
