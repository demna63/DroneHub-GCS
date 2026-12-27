"""python3 -m unittest discover tools/sitl"""
import socket
import time
import unittest

from pymavlink.dialects.v20 import ardupilotmega as mavlink

from proxy import Loss, Proxy

NAMES = [f'P_{i}' for i in range(200)]


def param_set(name, value=1.0):
    return mavlink.MAVLink_param_set_message(1, 1, name.encode(), value, 9)


def lost(names, seed=1, rate=0.3, noise=0):
    loss = Loss(seed, rate, ['PARAM_SET'])
    result = []
    for name in names:
        for _ in range(noise):
            loss.loses(mavlink.MAVLink_heartbeat_message(6, 8, 0, 0, 4, 3))
        if loss.loses(param_set(name)):
            result.append(name)
    return result


class LossTest(unittest.TestCase):
    def test_order_and_other_traffic_change_nothing(self):
        first = lost(NAMES)
        self.assertTrue(40 < len(first) < 80, len(first))
        self.assertEqual(sorted(first), sorted(lost(NAMES[::-1], noise=3)))

    def test_the_seed_chooses(self):
        self.assertNotEqual(lost(NAMES, seed=1), lost(NAMES, seed=2))

    def test_the_second_transmission_arrives(self):
        loss = Loss(1, 1.0, ['PARAM_SET'])
        self.assertEqual([loss.loses(param_set('A')) for _ in range(3)], [True, False, False])

    def test_always(self):
        loss = Loss(always=['PARAM_SET:A'])
        self.assertEqual([loss.loses(param_set(n)) for n in 'ABA'], [True, False, True])


class ProxyTest(unittest.TestCase):
    def setUp(self):
        self.app = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.app.bind(('127.0.0.1', 0))
        self.vehicle = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.vehicle.bind(('127.0.0.1', 0))
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as free:
            free.bind(('127.0.0.1', 0))
            self.port = free.getsockname()[1]
        self.proxy = Proxy(self.port, self.app.getsockname()[1])
        for side in (self.app, self.vehicle):
            side.settimeout(2)

    def tearDown(self):
        self.proxy.close()
        self.app.close()
        self.vehicle.close()
        self.assertIsNone(self.proxy.error)

    def test_bytes_are_unchanged_both_ways_also_when_a_message_is_cut(self):
        mav = mavlink.MAVLink(None, srcSystem=1, srcComponent=1)
        sent = param_set('WP_ACC', 2.6).pack(mav)
        self.vehicle.sendto(sent[:7], ('127.0.0.1', self.port))
        time.sleep(0.05)
        self.vehicle.sendto(sent[7:], ('127.0.0.1', self.port))
        got, proxy_address = self.app.recvfrom(1000)
        self.assertEqual(got, sent)
        self.app.sendto(sent, proxy_address)
        self.assertEqual(self.vehicle.recv(1000), sent)

    def test_only_the_chosen_message_is_missing(self):
        self.proxy.use(Loss(always=['PARAM_SET:B']))
        mav = mavlink.MAVLink(None, srcSystem=1, srcComponent=1)
        packed = {name: param_set(name).pack(mav) for name in 'ABC'}
        self.vehicle.sendto(b''.join(packed.values()), ('127.0.0.1', self.port))
        self.assertEqual([self.app.recv(1000), self.app.recv(1000)], [packed['A'], packed['C']])


if __name__ == '__main__':
    unittest.main()
