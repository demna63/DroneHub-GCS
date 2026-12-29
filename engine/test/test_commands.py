#!/usr/bin/env python3
"""The commands of dh-engine about parameters, with a vehicle that is made here (engine/test/sitl/README.md lists them).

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
        self.mav.param_value_send(name.encode(), self.values[name], mavlink.MAV_PARAM_TYPE_REAL32, len(self.values), index)

    def run(self):
        while self.going:
            self.mav.heartbeat_send(mavlink.MAV_TYPE_QUADROTOR, mavlink.MAV_AUTOPILOT_ARDUPILOTMEGA, 1, 0, mavlink.MAV_STATE_STANDBY)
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
        elif kind == 'PARAM_SET':
            self.sets.append(message.param_id)
            if message.param_id in self.refuses:
                self.mav.param_error_send(255, 190, message.param_id.encode(), -1, mavlink.MAV_PARAM_ERROR_READ_ONLY)
            else:
                self.values[message.param_id] = message.param_value
                self.value(message.param_id)


class Commands(unittest.TestCase):
    def setUp(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as free:
            free.bind(('127.0.0.1', 0))
            port = free.getsockname()[1]
        self.program = subprocess.Popen([PROGRAM], text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.assertIn('ready', self.answer())
        self.vehicle = Vehicle(port)
        self.vehicle.start()
        self.assertEqual(self.ask('connect_params', udp_port=port), {'ok': True, 'params': 3})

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


if __name__ == '__main__':
    unittest.main()
