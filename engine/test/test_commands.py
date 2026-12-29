#!/usr/bin/env python3
"""The commands of dh-engine about parameters and the plan, with a vehicle that is made here (engine/test/sitl/README.md lists them).

  engine/test/test_commands.py engine/build/dh-engine
"""
import json
import os
import socket
import subprocess
import sys
import threading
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
        self.state = mavlink.MAV_STATE_STANDBY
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
            self.mav.heartbeat_send(mavlink.MAV_TYPE_QUADROTOR, mavlink.MAV_AUTOPILOT_ARDUPILOTMEGA, 1, 0, self.state)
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
        elif kind == 'PARAM_REQUEST_READ' and message.param_id in self.values:
            self.value(message.param_id)
        elif kind == 'TIMESYNC' and message.tc1 == 0:
            self.mav.timesync_send(1, message.ts1)
        elif kind == 'MISSION_REQUEST_LIST' and message.mission_type not in self.silent:
            self.mav.mission_count_send(255, 190, len(self.plan[message.mission_type]), message.mission_type)
        elif kind == 'MISSION_REQUEST_INT':
            command, frame, x, y, z = self.plan[message.mission_type][message.seq]
            self.mav.mission_item_int_send(255, 190, message.seq, frame, command, 0, 1, 1 if command == 177 else 0, 0, 0, float('nan'),
                                           x, y, z, message.mission_type)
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
        self.program = subprocess.Popen([PROGRAM], text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.assertIn('ready', self.answer())
        self.vehicle = Vehicle(port)
        self.vehicle.start()

    def tearDown(self):
        self.vehicle.going = False
        self.vehicle.join()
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
        self.assertEqual(states['warnings'], [])
        answer = self.ask('download_mission')
        self.assertTrue(answer['ok'], answer)
        self.assertEqual(answer['message'], '')
        self.assertEqual([item['seq'] for item in answer['mission']], [0, 1, 2])
        waypoint = answer['mission'][1]
        self.assertEqual((waypoint['command'], waypoint['frame'], waypoint['autocontinue']), (16, 3, 1))
        self.assertEqual(waypoint['params'], [0, 0, 0, None, 42.6611234, 44.6400987, 30.5])        # JSON has no NaN
        self.assertEqual((answer['fence'], len(answer['rally'])), ([], 1))

    def test_connect_promises_the_plan(self):
        self.vehicle.silent = {1}
        answer = self.ask('connect', udp_port=self.port, units='metric')
        self.assertFalse(answer['ok'])
        self.assertIn('fence', answer['error'])
        self.assertEqual(answer['params'], 3)
        states = self.ask('mission_state', system=1)
        self.assertEqual([states[part]['state'] for part in ('mission', 'fence', 'rally')], ['complete', 'incomplete', 'complete'])

    def test_foreign_items_are_a_warning(self):
        self.vehicle.plan[2][0] = self.vehicle.plan[0][1]
        self.assertTrue(self.ask('connect', udp_port=self.port, units='metric')['ok'])
        warnings = self.ask('mission_state', system=1)['warnings']
        self.assertEqual([(one['kind'], one['part']) for one in warnings], [('foreign-items', 'rally')])

    def test_no_vehicle_that_could_have_a_plan(self):
        self.assertFalse(self.ask('download_mission')['ok'])


if __name__ == '__main__':
    unittest.main()
