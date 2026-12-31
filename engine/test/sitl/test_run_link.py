"""python -m unittest discover engine/test/sitl"""
import socket
import unittest
from types import SimpleNamespace

from pymavlink.dialects.v20 import ardupilotmega as mavlink

from run_link import COMPONENT, GCS, TO_APP, TO_VEHICLE, Copier, Seen, check_heartbeats, sender_of


def beats(times, system=GCS, component=COMPONENT):
    return [Seen(time, 'HEARTBEAT', system, component, False) for time in times]


class HeartbeatTest(unittest.TestCase):
    def test_once_a_second_is_right(self):
        self.assertEqual(check_heartbeats(beats([0, 1.05, 2, 3.1]), 3, 5), [])

    def test_wrong_ids_a_pause_a_burst_and_none_at_all(self):
        self.assertIn('heartbeat from 254/190', check_heartbeats(beats([0, 1, 2], system=254), 3, 3))
        self.assertIn('heartbeat from 255/1', check_heartbeats(beats([0, 1, 2], component=1), 3, 3))
        self.assertIn('1.00 to 3.00 s between two heartbeats', check_heartbeats(beats([0, 1, 4]), 3, 3))
        self.assertIn('0.10 to 1.00 s between two heartbeats', check_heartbeats(beats([0, 1, 1.1]), 3, 3))
        self.assertIn('0 heartbeats, expected 3 to 3', check_heartbeats([], 3, 3))


class SenderTest(unittest.TestCase):
    def test_also_of_a_message_that_pymavlink_does_not_know(self):
        parser = mavlink.MAVLink(None)
        parser.robust_parsing = True
        unknown = bytes([0xfd, 1, 0, 0, 9, 3, 7, 0xff, 0xff, 0x7f, 5, 0, 0])
        known = mavlink.MAVLink_ping_message(1, 2, 3, 4).pack(mavlink.MAVLink(None, srcSystem=5, srcComponent=6))
        messages = parser.parse_buffer(unknown + known)
        self.assertEqual([sender_of(m) for m in messages], [(3, 7), (5, 6)])
        self.assertTrue(messages[0].get_type().startswith('UNKNOWN'))


class CopierTest(unittest.TestCase):
    def test_every_byte_of_the_vehicle_twice_and_back_only_once(self):
        def udp():
            made = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self.addCleanup(made.close)
            made.bind(('127.0.0.1', 0))
            made.settimeout(5)
            return made
        vehicle, second, taken = udp(), udp(), []
        proxy = SimpleNamespace(_take=lambda *what: taken.append(what), vehicle_side=udp(), vehicle=vehicle.getsockname())
        copier = Copier(proxy, second.getsockname()[1])
        self.addCleanup(copier.close)
        proxy._take(TO_APP, b'from the vehicle')
        proxy._take(TO_VEHICLE, b'to the vehicle, first way')
        data, way = second.recvfrom(100)
        self.assertEqual(data, b'from the vehicle')
        second.settimeout(0.2)
        self.assertRaises(TimeoutError, second.recv, 100)
        self.assertEqual(taken, [(TO_APP, b'from the vehicle'), (TO_VEHICLE, b'to the vehicle, first way')])
        second.sendto(b'to the vehicle, second way', way)
        self.assertEqual(vehicle.recv(100), b'to the vehicle, second way')


if __name__ == '__main__':
    unittest.main()
