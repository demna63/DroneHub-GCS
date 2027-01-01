#!/usr/bin/env python3
"""The commands of dh-engine about parameters and the plan, with a vehicle that is made here (engine/test/sitl/README.md lists them).

  engine/test/test_commands.py engine/build/dh-engine
"""
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest

os.environ['MAVLINK20'] = '1'
from pymavlink.dialects.v20 import ardupilotmega as mavlink     # noqa: E402

PROGRAM = sys.argv.pop() if __name__ == '__main__' else None


class Vehicle(threading.Thread):
    """An ArduPilot with three parameters, that notes the order in which they are written"""

    def __init__(self, port):
        super().__init__(daemon=True)
        self.values = {'A': 1.0, 'B': 2.0, 'C': 3.0}
        self.sets = []
        self.refuses = set()
        self.plan = {0: [(16, 0, 0, 0, 1750.0), (16, 3, 426611234, 446400987, 30.5), (177, 2, 0, 0, 0.0)], 1: [], 2: [(5100, 3, 426600000, 446400000, 40.0)]}
        self.silent = set()             # parts for which it does not answer
        self.mute = set()               # parameters for which it does not answer
        self.lists = []                 # MISSION_REQUEST_LIST: the part
        self.uploads = []               # MISSION_COUNT: (part, how many)
        self.items = []                 # MISSION_ITEM_INT: (part, number, frame, y)
        self.stops_at = None            # (part, number): it does not ask any further
        self.armed = False
        self.mode, self.state = 0, mavlink.MAV_STATE_STANDBY
        self.orders = []                # COMMAND_LONG but questions: (command, param1, param2, param7)
        self.result = mavlink.MAV_RESULT_ACCEPTED
        self.missing = set()            # parameters that do not come
        self.going = True
        self.link = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.link.connect(('127.0.0.1', port))
        self.link.settimeout(0.2)
        self.mav = mavlink.MAVLink(self, srcSystem=1, srcComponent=1)
        self.mav.robust_parsing = True

    def write(self, data):
        try:
            self.link.send(data)
        except ConnectionError:         # the program has not opened its port yet. Windows names it in another way
            pass

    def value(self, name, index=65535):
        if name in self.missing:
            return
        self.mav.param_value_send(name.encode(), self.values[name], mavlink.MAV_PARAM_TYPE_REAL32, len(self.values), index)

    def run(self):
        while self.going:
            self.mav.heartbeat_send(mavlink.MAV_TYPE_QUADROTOR, mavlink.MAV_AUTOPILOT_ARDUPILOTMEGA,
                                    1 | (128 if self.armed else 0), self.mode, self.state)
            try:
                data = self.link.recv(65535)
            except (TimeoutError, ConnectionError):
                continue
            for message in self.mav.parse_buffer(data) or []:
                self.answer(message)
        self.link.close()

    def answer(self, message):
        kind = message.get_type()
        if kind == 'PARAM_REQUEST_LIST':
            for index, name in enumerate(self.values):
                self.value(name, index)
        elif kind == 'PARAM_REQUEST_READ' and message.param_id in self.values and message.param_id not in self.mute:
            self.value(message.param_id)
        elif kind == 'TIMESYNC' and message.tc1 == 0:
            self.mav.timesync_send(1, message.ts1)
        elif kind == 'MISSION_REQUEST_LIST' and message.mission_type not in self.silent:
            self.lists.append(message.mission_type)
            self.mav.mission_count_send(255, 190, len(self.plan[message.mission_type]), message.mission_type)
        elif kind == 'MISSION_REQUEST_INT':
            command, frame, x, y, z, *params = self.plan[message.mission_type][message.seq]
            params = params[0] if params else (1 if command == 177 else 0, 0, 0, float('nan'))
            self.mav.mission_item_int_send(255, 190, message.seq, frame, command, 0, 1, *params, x, y, z, message.mission_type)
        elif kind == 'MISSION_COUNT':
            self.uploads.append((message.mission_type, message.count))
            self.size = message.count
            if message.count:
                self.mav.mission_request_send(255, 190, 0, message.mission_type)
            else:
                self.plan[message.mission_type] = []
                self.mav.mission_ack_send(255, 190, 0, message.mission_type)
        elif kind == 'MISSION_ITEM_INT':
            part, seq = message.mission_type, message.seq
            self.items.append((part, seq, message.frame, message.y))
            params = message.param1, message.param2, message.param3, message.param4
            self.plan[part][seq:seq + 1] = [(message.command, message.frame, message.x, message.y, message.z, params)]
            if self.stops_at == (part, seq):
                return
            if seq + 1 < self.size:
                self.mav.mission_request_send(255, 190, seq + 1, part)
            else:
                del self.plan[part][seq + 1:]
                self.mav.mission_ack_send(255, 190, 0, part)
        elif kind == 'COMMAND_LONG' and message.command == 512 and message.param1 == 148:
            self.mav.autopilot_version_send(0, 0, 0, 0, 0, [0] * 8, [0] * 8, [0] * 8, 0, 0, 4711)
        elif kind == 'COMMAND_LONG' and message.command in (400, 176, 22):
            self.orders.append((message.command, message.param1, message.param2, message.param7))
            if self.result is None:
                return
            if self.result != mavlink.MAV_RESULT_ACCEPTED:
                self.mav.statustext_send(mavlink.MAV_SEVERITY_CRITICAL, b'Arm: Battery 1 below minimum arming voltage')
            elif message.command == 400:
                self.armed = message.param1 == 1
            elif message.command == 176:
                self.mode = int(message.param2)
            else:
                self.state = mavlink.MAV_STATE_ACTIVE
            self.mav.command_ack_send(message.command, self.result, 0, 0, 255, 190)
        elif kind == 'PARAM_SET':
            self.sets.append(message.param_id)
            if message.param_id in self.refuses:
                self.mav.param_error_send(255, 190, message.param_id.encode(), -1, mavlink.MAV_PARAM_ERROR_READ_ONLY)
            else:
                self.values[message.param_id] = message.param_value
                self.value(message.param_id)


class Program(unittest.TestCase):
    def setUp(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as free:
            free.bind(('127.0.0.1', 0))
            port = self.port = free.getsockname()[1]
        self.start()
        self.vehicle = Vehicle(port)
        self.vehicle.start()

    def start(self, *arguments):
        self.program = subprocess.Popen([PROGRAM, *arguments], text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.assertIn('ready', self.answer())

    def tearDown(self):
        self.vehicle.going = False
        self.vehicle.join()
        self.end()

    def end(self):
        self.ask('quit')
        self.program.stdin.close()
        self.program.stdout.close()
        self.assertEqual(self.program.wait(10), 0)

    def answer(self):
        for line in self.program.stdout:
            if line.startswith('DRIVER '):
                return json.loads(line[len('DRIVER '):])
        self.fail('the program has ended')

    def ask(self, command, **arguments):
        self.program.stdin.write(json.dumps({'cmd': command, **arguments}) + '\n')
        self.program.stdin.flush()
        return self.answer()


class Params(Program):
    def setUp(self):
        super().setUp()
        self.assertEqual(self.ask('connect_params', udp_port=self.port), {'ok': True, 'params': 3})

    def test_set_params_in_the_order_given(self):
        answer = self.ask('set_params', system=1, values={'C': 7.5, 'A': 8.5, 'B': 9.5})
        self.assertTrue(answer['ok'], answer)
        self.assertEqual(self.vehicle.sets, ['C', 'A', 'B'])
        self.assertEqual(answer['written'], ['C', 'A', 'B'])

    def test_set_params_stops_in_the_order_given(self):
        self.vehicle.refuses.add('A')
        answer = self.ask('set_params', system=1, values={'C': 7.5, 'A': 8.5, 'B': 9.5})
        self.assertEqual((answer['written'], answer['not_written'], answer['not_sent']), (['C'], ['A'], ['B']))
        self.assertEqual(self.vehicle.sets, ['C', 'A'])

    def test_set_params_needs_the_system(self):
        answer = self.ask('set_params', values={'A': 8.5})
        self.assertFalse(answer['ok'], answer)
        self.assertIn('system', answer.get('error', ''))
        self.assertEqual(self.vehicle.sets, [])


class Starting(Program):
    def test_params_warns_as_connect_params_does(self):
        self.vehicle.state = mavlink.MAV_STATE_BOOT
        connected = self.ask('connect_params', udp_port=self.port)     # after 10 s: it waits for the vehicle to start
        self.assertTrue(connected['ok'], connected)
        self.assertIn('starting', connected['warning'])
        answer = self.ask('params')
        self.assertEqual(answer, {'ok': True, 'values': {'A': 1.0, 'B': 2.0, 'C': 3.0}, 'warning': connected['warning']})

    def test_params_has_no_warning_when_it_has_started(self):
        self.assertEqual(self.ask('connect_params', udp_port=self.port), {'ok': True, 'params': 3})
        self.assertEqual(self.ask('params'), {'ok': True, 'values': {'A': 1.0, 'B': 2.0, 'C': 3.0}})


class Part(Program):
    def test_the_state_says_whether_the_list_is_whole(self):
        self.vehicle.missing.add('B')
        self.assertFalse(self.ask('connect_params', udp_port=self.port)['ok'])
        state = self.ask('params_state', system=1)
        self.assertEqual((state['state'], state['known'], state['whole']), ('incomplete', 2, False))
        self.vehicle.missing.clear()
        self.assertEqual(self.ask('refresh_params', system=1), {'ok': True, 'params': 3})
        self.assertIs(self.ask('params_state', system=1)['whole'], True)
        self.vehicle.missing.add('B')
        answer = self.ask('refresh_params', system=1)           # read again, and not all come: the whole one stays
        self.assertFalse(answer['ok'], answer)
        state = self.ask('params_state', system=1)
        self.assertEqual((state['state'], state['known'], state['whole']), ('incomplete', 3, True))
        self.assertEqual(self.ask('params')['values'], {'A': 1.0, 'B': 2.0, 'C': 3.0})


class Plan(Program):
    def test_connect_and_download(self):
        self.assertEqual(self.ask('connect', udp_port=self.port, units='metric'), {'ok': True, 'params': 3})
        states = self.ask('mission_state', system=1)
        self.assertEqual([(states[part]['state'], states[part]['count'], states[part]['requests']) for part in ('mission', 'fence', 'rally')],
                         [('complete', 2, {'list': 1, 'item': 3}), ('complete', 0, {'list': 1, 'item': 0}), ('complete', 1, {'list': 1, 'item': 1})])
        self.assertEqual([(one['kind'], one['part']) for one in states['warnings']], [('unverified', 'mission'), ('unverified', 'rally')])
        answer = self.ask('download_mission')
        self.assertTrue(answer['ok'], answer)
        self.assertEqual(answer['message'], '')
        self.assertEqual([item['seq'] for item in answer['mission']], [0, 1, 2])
        waypoint = answer['mission'][1]
        self.assertEqual((waypoint['command'], waypoint['frame'], waypoint['autocontinue']), (16, 3, 1))
        self.assertEqual(waypoint['params'], [0, 0, 0, None, 42.6611234, 44.6400987, 30.5])        # JSON has no NaN
        self.assertEqual((answer['fence'], len(answer['rally'])), ([], 1))

    def test_download_of_a_local_frame(self):
        self.vehicle.plan[0].append((16, 1, 125000, -30000, -20.0))         # MAV_FRAME_LOCAL_NED: metres * 1e4
        self.assertTrue(self.ask('connect', udp_port=self.port, units='metric')['ok'])
        self.assertEqual(self.ask('download_mission')['mission'][3]['params'][4:], [12.5, -3, -20])

    def test_the_vehicle_is_lost(self):
        self.assertTrue(self.ask('connect', udp_port=self.port, units='metric')['ok'])
        self.vehicle.going = False
        self.vehicle.join()
        until = time.monotonic() + 10
        while (state := self.ask('mission_state', system=1)['mission']['state']) == 'complete' and time.monotonic() < until:
            time.sleep(0.2)
        self.assertEqual(state, 'outdated')
        self.assertIn('MissionOutdated', [event['kind'] for event in self.ask('state')['events']])

    def test_connect_promises_the_plan(self):
        self.vehicle.silent = {1}
        answer = self.ask('connect', udp_port=self.port, units='metric')
        self.assertFalse(answer['ok'])
        self.assertIn('fence', answer['error'])
        self.assertEqual(answer['params'], 3)
        states = self.ask('mission_state', system=1)
        self.assertEqual([states[part]['state'] for part in ('mission', 'fence', 'rally')], ['complete', 'incomplete', 'complete'])
        self.assertEqual([states[part]['cause'] for part in ('mission', 'fence', 'rally')],
                         [None, {'reason': 'no-answer', 'item': None, 'result': None}, None])

    def test_foreign_items_are_a_warning(self):
        self.vehicle.plan[2][0] = self.vehicle.plan[0][1]
        self.assertTrue(self.ask('connect', udp_port=self.port, units='metric')['ok'])
        warnings = self.ask('mission_state', system=1)['warnings']
        self.assertEqual([(one['kind'], one['part']) for one in warnings if one['kind'] != 'unverified'], [('foreign-items', 'rally')])

    def test_no_vehicle_that_could_have_a_plan(self):
        self.assertFalse(self.ask('download_mission')['ok'])


PLAN = {'home': [42.66, 44.64, 1750],
        'mission': [{'command': 22, 'frame': 3, 'params': [0, 0, 0, None], 'lat': 42.66, 'lon': 44.64, 'alt': 20},
                    {'command': 177, 'frame': 0, 'params': [1, 2, 0, 0]},
                    {'command': 16, 'frame': 3, 'params': [0, 0, 0, 0], 'lat': 42.6611234, 'lon': 44.6400987, 'alt': 30.5}],
        'fence': {'polygons': [{'inclusion': True, 'points': [[42.65, 44.63], [42.67, 44.63], [42.67, 44.65]]}],
                  'circles': [{'inclusion': False, 'radius': 25, 'center': [42.663, 44.643]}]},
        'rally': [[42.6601, 44.6402, 40]]}


class Upload(Program):
    """With --state: what is known about a plan outlives the program"""

    def start(self, *arguments):
        if not arguments:
            folder = tempfile.TemporaryDirectory()
            self.addCleanup(folder.cleanup)
            self.state = folder.name
        super().start('--state', self.state)

    def setUp(self):
        super().setUp()
        self.vehicle.values['FENCE_ALT_MAX'] = 100.0            # one of those that are asked for before arming

    def connect(self):
        self.assertTrue(self.ask('connect', udp_port=self.port, units='metric')['ok'])

    def wait(self, so):
        end = time.monotonic() + 10
        while not so():
            self.assertLess(time.monotonic(), end, 'not in 10 s')
            time.sleep(0.02)

    def warnings(self):
        return [(one['kind'], one['part']) for one in self.ask('mission_state', system=1)['warnings']]

    def test_upload(self):
        self.connect()
        answer = self.ask('upload_mission', **PLAN)
        self.assertEqual((answer['ok'], answer['uploaded'], answer['not_uploaded'], answer['message'], answer['warning']),
                         (True, ['mission', 'fence', 'rally'], [], '', ''), answer)
        self.assertEqual(answer['has'], {'mission': 'new', 'fence': 'new', 'rally': 'new'})
        self.assertEqual(answer['changed'], [])
        self.assertEqual(self.vehicle.uploads, [(0, 4), (1, 4), (2, 1)])
        self.assertEqual([one[0] for one in self.vehicle.plan[1]], [5001, 5001, 5001, 5004])
        self.assertEqual(self.vehicle.plan[0][0][2:5], (426600000, 446400000, 1750))
        self.assertEqual(self.vehicle.plan[0][3][2:5], (426611234, 446400987, 30.5))
        self.assertEqual(self.vehicle.items[2][2], 2)           # the frame of DO_JUMP
        self.assertEqual(self.warnings(), [])
        self.assertIn('MissionUploaded', [event['kind'] for event in self.ask('state')['events']])
        answer = self.ask('check_before_arm', system=1)
        self.assertEqual((answer['ok'], answer['message'], answer['confirm'], answer['warnings']), (True, '', False, []), answer)
        self.assertTrue(self.ask('mission_state', system=1)['mission']['trusted'])

    def test_one_part_alone(self):
        self.connect()
        self.assertTrue(self.ask('upload_mission', **PLAN)['ok'])
        fence, rally = self.vehicle.plan[1], self.vehicle.plan[2]
        self.vehicle.uploads.clear()
        self.vehicle.lists.clear()
        empty = {'fence': {'polygons': [], 'circles': []}, 'rally': []}
        answer = self.ask('upload_mission', **{**PLAN, **empty, 'mission': PLAN['mission'][:1]}, parts=['mission'])
        self.assertEqual((answer['ok'], answer['uploaded'], answer['has']), (True, ['mission'], {'mission': 'new'}), answer)
        self.assertEqual((self.vehicle.uploads, self.vehicle.lists), ([(0, 2)], [0]))
        self.assertEqual((self.vehicle.plan[1], self.vehicle.plan[2]), (fence, rally))
        self.assertEqual(self.warnings(), [])
        self.assertEqual(self.ask('mission_state', system=1)['mission']['progress'], 1)

        answer = self.ask('download_mission', parts=['rally'])
        self.assertEqual((answer['ok'], len(answer['rally'])), (True, 1), answer)
        self.assertNotIn('mission', answer)
        self.assertEqual(self.vehicle.lists, [0, 2])
        for command in ('download_mission', 'upload_mission'):
            answer = self.ask(command, **PLAN, parts=['fences'])
            self.assertEqual((answer['ok'], answer['error']), (False, 'there is no part fences'), answer)
        self.assertEqual(self.vehicle.uploads, [(0, 2)])

    def test_a_fence_that_is_gone(self):
        self.connect()
        self.assertTrue(self.ask('upload_mission', **PLAN)['ok'])
        self.assertFalse(self.ask('confirm_gone', system=1, part='fence')['ok'])
        self.vehicle.plan[1] = []
        answer = self.ask('check_before_arm', system=1)
        self.assertFalse(answer['ok'], answer)
        self.assertIn('fence', answer['message'])
        self.assertEqual([(one['kind'], one['part']) for one in answer['warnings']], [('gone', 'fence')])
        self.assertFalse(self.ask('mission_state', system=1)['fence']['trusted'])
        self.assertEqual(self.ask('confirm_gone', system=1, part='fence'), {'ok': True})
        answer = self.ask('check_before_arm', system=1)
        self.assertEqual((answer['ok'], answer['warnings']), (True, []), answer)
        self.assertFalse(self.ask('confirm_gone', system=1, part='anything')['ok'])

    def test_before_arming_the_parameters_are_checked_too(self):
        self.connect()
        self.assertTrue(self.ask('upload_mission', **PLAN)['ok'])
        self.vehicle.values['FENCE_ALT_MAX'] = 80.0             # and it says nothing
        answer = self.ask('check_before_arm', system=1)
        self.assertEqual((answer['ok'], answer['message'], answer['confirm']), (True, '', True), answer)
        self.assertEqual(answer['params']['changed'], [{'name': 'FENCE_ALT_MAX', 'before': 100, 'value': 80}])
        answer = self.ask('check_before_arm', system=1)
        self.assertEqual((answer['ok'], answer['confirm'], answer['params']['changed']), (True, False, []), answer)

    def test_before_arming_a_parameter_is_not_answered(self):
        self.connect()
        self.assertTrue(self.ask('upload_mission', **PLAN)['ok'])
        self.vehicle.mute.add('FENCE_ALT_MAX')
        read = len(self.vehicle.lists)
        answer = self.ask('check_before_arm', system=1)
        self.assertFalse(answer['ok'], answer)
        self.assertIn('parameters: could not be checked: FENCE_ALT_MAX', answer['message'])
        self.assertEqual(answer['params']['not_checked'], ['FENCE_ALT_MAX'])
        self.assertEqual(self.vehicle.lists[read:], [0, 1, 2])  # the plan is checked all the same, and what is wrong with it is said too

    def test_a_wrong_plan_is_not_sent(self):
        self.connect()
        wrong = dict(PLAN['mission'][2], params=[None, 0, 0, 0])
        answer = self.ask('upload_mission', **{**PLAN, 'mission': PLAN['mission'][:2] + [wrong]})
        self.assertEqual((answer['ok'], answer['uploaded'], answer['not_uploaded']), (False, [], ['mission', 'fence', 'rally']), answer)
        self.assertIn('mission: #3', answer['message'])
        self.assertEqual(answer['causes'], {'mission': {'reason': 'wrong-plan', 'item': 3, 'result': None},
                                            **{part: {'reason': 'wrong-plan', 'item': None, 'result': None} for part in ('fence', 'rally')}})
        self.assertTrue(answer['warning'])
        self.assertEqual(self.vehicle.uploads, [])

    def test_a_place_that_is_not_on_the_earth_is_not_sent(self):
        self.connect()
        for place, name in (({'lat': 90.1}, 'latitude'), ({'lat': 1e300}, 'latitude'), ({'lon': -180.1}, 'longitude'),
                            ({'lon': 400}, 'longitude')):       # 4e9 does not fit: it would become -29.5 degrees
            answer = self.ask('upload_mission', **{**PLAN, 'mission': PLAN['mission'][:2] + [dict(PLAN['mission'][2], **place)]})
            self.assertFalse(answer['ok'], answer)
            self.assertIn('mission: #3', answer['message'])
            self.assertIn(name, answer['message'])
        self.assertEqual(self.vehicle.uploads, [])

    def test_an_armed_vehicle_gets_nothing(self):
        self.connect()
        self.vehicle.armed = True
        self.wait(lambda: any(one['base_mode'] & 128 for one in self.ask('state')['vehicles']))
        answer = self.ask('upload_mission', **PLAN)
        self.assertFalse(answer['ok'], answer)
        self.assertIn('armed', answer['message'])
        self.assertEqual(self.vehicle.uploads, [])

    def test_the_program_is_killed_in_the_middle(self):
        self.connect()
        self.vehicle.stops_at = (0, 1)
        self.program.stdin.write(json.dumps({'cmd': 'upload_mission', **PLAN}) + '\n')
        self.program.stdin.flush()
        self.wait(lambda: (0, 1) in [one[:2] for one in self.vehicle.items])
        self.program.kill()
        self.program.wait(10)
        self.program.stdin.close()
        self.program.stdout.close()
        self.start(self.state)                                  # the lock went with it
        self.connect()
        self.assertIn(('untrusted', 'mission'), self.warnings())
        self.assertFalse(self.ask('mission_state', system=1)['mission']['trusted'])
        answer = self.ask('check_before_arm', system=1)
        self.assertFalse(answer['ok'])
        self.assertIn('untrusted', [one['kind'] for one in answer['warnings']])
        self.assertTrue(answer['params']['ok'], answer)
        self.assertIn('mission', answer['message'])
        self.assertNotIn('parameters', answer['message'])
        self.vehicle.stops_at = None
        self.assertTrue(self.ask('upload_mission', **PLAN)['ok'])
        self.assertEqual(self.warnings(), [])

    def test_the_state_belongs_to_one_program(self):
        self.connect()
        first = self.program
        self.start(self.state)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as free:
            free.bind(('127.0.0.1', 0))
            port = free.getsockname()[1]
        other = Vehicle(port)
        other.start()
        try:
            self.assertTrue(self.ask('connect', udp_port=port, units='metric')['ok'])
            answer = self.ask('upload_mission', **PLAN)
            self.assertFalse(answer['ok'], answer)
            self.assertIn('mission: ', answer['message'])
            self.assertEqual(other.uploads, [])
        finally:
            other.going = False
            other.join()
            self.end()
            self.program = first
        self.assertTrue(self.ask('upload_mission', **PLAN)['ok'])


class Commands(Program):
    """What moves the vehicle: only with --allow-commands"""

    def start(self, *arguments):
        super().start('--allow-commands')

    def setUp(self):
        super().setUp()
        self.vehicle.values['FENCE_ALT_MAX'] = 100.0
        self.assertTrue(self.ask('connect', udp_port=self.port, units='metric')['ok'])
        self.assertTrue(self.ask('upload_mission', **PLAN)['ok'])       # one that is not from here is not trusted

    def test_a_plan_that_is_not_from_here(self):
        self.vehicle.plan[0][1] = (16, 3, 426611234, 446400987, 99.0)
        # As many items as were read half a minute ago at most: then it is only counted before arming, and this is not seen (#137)
        time.sleep(31)
        answer = self.ask('arm', system=1)
        self.assertEqual((answer['ok'], answer['how']), (False, 'not_sent'), answer)
        self.assertIn('mission', answer['message'])
        self.assertEqual(self.vehicle.orders, [])

    def test_arm_mode_disarm(self):
        for command, arguments, order in (('arm', {}, (400, 1, 0, 0)), ('set_mode', {'mode': 'loiter'}, (176, 1, 5, 0)), ('disarm', {}, (400, 0, 0, 0))):
            answer = self.ask(command, system=1, **arguments)
            self.assertEqual((answer['ok'], answer['how'], answer['sent']), (True, 'done', 1), answer)
            self.assertEqual(self.vehicle.orders[-1], order)
        self.assertEqual(len(self.vehicle.orders), 3)
        events = [(one['kind'], one['by']) for one in self.ask('state')['events'] if one['kind'] in ('ArmedChanged', 'ModeChanged')]
        self.assertEqual(events, [('ArmedChanged', 'us'), ('ModeChanged', 'us'), ('ArmedChanged', 'us')])

    def test_takeoff(self):
        answer = self.ask('takeoff', system=1, height=10)
        self.assertEqual((answer['ok'], answer['how']), (True, 'done'), answer)
        self.assertEqual(self.vehicle.orders, [(176, 1, 4, 0), (400, 1, 0, 0), (22, 0, 0, 10)])

    def test_the_vehicle_refuses_and_says_why(self):
        self.vehicle.result = mavlink.MAV_RESULT_FAILED
        answer = self.ask('arm', system=1)
        self.assertEqual((answer['ok'], answer['how'], answer['result']), (False, 'refused', 'FAILED'), answer)
        self.assertEqual(answer['reasons'], ['Arm: Battery 1 below minimum arming voltage'])

    def test_the_check_before_arming_stops_it(self):
        self.vehicle.mute.add('FENCE_ALT_MAX')
        answer = self.ask('arm', system=1)
        self.assertEqual((answer['ok'], answer['how'], answer['sent']), (False, 'not_sent', 0), answer)
        self.assertIn('parameters', answer['message'])
        self.assertEqual(self.vehicle.orders, [])

    def test_what_has_changed_is_confirmed_first(self):
        self.vehicle.values['FENCE_ALT_MAX'] = 80.0             # and it says nothing
        for changed in ['FENCE_ALT_MAX'], []:                   # the check finds it only once
            answer = self.ask('arm', system=1)
            self.assertEqual((answer['ok'], answer['how'], answer['sent']), (False, 'not_sent', 0), answer)
            self.assertEqual(answer['changed'], changed)
            self.assertEqual(len(answer['to_confirm']), 1, answer)
            self.assertRegex(answer['to_confirm'][0], r'^FENCE_ALT_MAX: .* -> 80(\.0)?$')
        self.assertEqual(self.vehicle.orders, [])
        answer = self.ask('arm', system=1, agreed=answer['to_confirm'])
        self.assertEqual((answer['ok'], answer['how'], answer['to_confirm']), (True, 'done', []), answer)

    def test_not_waited_for(self):
        self.vehicle.result = None                              # it does not answer
        first = self.ask('set_mode', system=1, mode='rtl', wait=False)
        self.assertTrue(first['ok'])
        self.vehicle.result = mavlink.MAV_RESULT_ACCEPTED
        self.assertEqual(self.ask('set_mode', system=1, mode='brake')['how'], 'done')
        ended = [(one['id'], one['how']) for one in self.ask('state')['events'] if one['kind'] == 'CommandEnded']
        self.assertEqual(ended, [(first['id'], 'replaced')])

    def test_the_modes(self):
        modes = self.ask('modes', system=1)['modes']
        self.assertIn('rtl', modes)
        self.assertNotIn('turtle', modes)
        answer = self.ask('set_mode', system=1, mode='turtle')
        self.assertEqual((answer['ok'], answer['how']), (False, 'not_sent'), answer)
        self.assertEqual(self.vehicle.orders, [])


class NoCommands(Program):
    def test_not_allowed(self):
        self.assertTrue(self.ask('connect', udp_port=self.port, units='metric')['ok'])
        for command, arguments in (('arm', {}), ('disarm', {}), ('set_mode', {'mode': 'rtl'}), ('takeoff', {'height': 10})):
            answer = self.ask(command, system=1, **arguments)
            self.assertFalse(answer['ok'], answer)
            self.assertIn('--allow-commands', answer['error'])
        self.assertEqual(self.vehicle.orders, [])


if __name__ == '__main__':
    unittest.main()
