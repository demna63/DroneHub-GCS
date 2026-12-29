"""python -m unittest discover engine/test/sitl"""
import unittest
from types import SimpleNamespace

from run_mission import compare


def item(**other):
    return {'seq': 0, 'command': 16, 'frame': 3, 'autocontinue': 1, 'params': [0, 0, 0, 0, 42.6611234, 44.6400987, 30.5], **other}


class CompareTest(unittest.TestCase):
    vehicle = SimpleNamespace(command=16, frame=3, autocontinue=1, param1=0, param2=0, param3=0, param4=0, x=426611234, y=446400987, z=30.5)

    def test_right(self):
        self.assertEqual(compare('mission', [self.vehicle], [item()]), [])
        self.assertEqual(compare('mission', [], []), [])

    def test_wrong(self):
        for other in ({'command': 17}, {'frame': 0}, {'autocontinue': 0}, {'params': [1, 0, 0, 0, 42.6611234, 44.6400987, 30.5]},
                      {'params': [0, 0, 0, 0, 42.6611235, 44.6400987, 30.5]}, {'params': [0, 0, 0, 0, 42.6611234, 44.6400987, 30]}):
            with self.subTest(other):
                self.assertEqual(len(compare('mission', [self.vehicle], [item(**other)])), 1)
        self.assertEqual(len(compare('mission', [self.vehicle], [])), 1)


if __name__ == '__main__':
    unittest.main()
