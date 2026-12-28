"""python -m unittest discover engine/test/sitl"""
import unittest

from run_link import COMPONENT, GCS, Seen, check_heartbeats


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


if __name__ == '__main__':
    unittest.main()
