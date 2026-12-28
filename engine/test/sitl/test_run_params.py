"""python -m unittest discover engine/test/sitl"""
import unittest

from run_params import compare


class CompareTest(unittest.TestCase):
    before = {'A': 1, 'B': 2.5, 'CLOCK': 10}
    after = {'A': 1, 'B': 2.5, 'CLOCK': 40}

    def test_right(self):
        for clock in (10, 25, 40):          # it changes by itself
            self.assertEqual(compare(self.before, {**self.before, 'CLOCK': clock}, self.after), [])
        self.assertEqual(compare(self.before, {'A': 1, 'CLOCK': 10}, self.after, ['B']), [])

    def test_wrong(self):
        self.assertEqual(compare(self.before, {**self.before, 'A': 2}, self.after), ['A: the engine has 2, the vehicle 1'])
        self.assertEqual(compare(self.before, {'A': 1, 'CLOCK': 10}, self.after), ["1 missing: ['B']"])
        self.assertEqual(compare(self.before, {**self.before, 'D': 1}, self.after), ["1 too many: ['D']"])


if __name__ == '__main__':
    unittest.main()
