"""python3 -m unittest discover tools/sitl: the checks of run.py must fail when the app or the vehicle is wrong"""
import unittest
from collections import Counter

from proxy import Loss
from run import GROUPS, MOST_SENDS, SCENARIOS, check_fence_warning, check_others, check_sent, check_set_params

STEP = {'do': 'set_params', 'values': {'A': 2.0, 'B': 5.0}}
BEFORE = {'A': 1.0, 'B': 4.0, 'C': 0.0}


def answer(written=('A', 'B'), not_written=()):
    return {'ok': not not_written, 'written': list(written), 'not_written': list(not_written)}


def check(answer, after, seen=None, lost=None, **step):
    loss = Loss()
    loss.seen = Counter({f'PARAM_SET:{n}': c for n, c in (seen or {'A': 1, 'B': 1}).items()})
    loss.lost = Counter({f'PARAM_SET:{n}': c for n, c in (lost or {}).items()})
    return check_set_params({**STEP, **step}, answer, loss, BEFORE, {**BEFORE, **after})


class GroupsTest(unittest.TestCase):
    def test_every_scenario_is_in_one_group(self):
        """CI runs only groups: a scenario in none would never run there"""
        self.assertEqual(sorted(name for group in GROUPS.values() for name in group),
                         sorted(path.stem for path in SCENARIOS.glob('*.json')))

    def test_the_workflow_runs_every_group(self):
        workflow = (SCENARIOS.parents[2] / '.github' / 'workflows' / 'sitl.yml').read_text()
        self.assertIn(f'        group: [{", ".join(GROUPS)}] ', workflow)


class CheckTest(unittest.TestCase):
    def assertWrong(self, text, problems):
        self.assertTrue(any(text in p for p in problems), problems)

    def test_right(self):
        self.assertEqual(check(answer(), {'A': 2.0, 'B': 5.0}), [])
        self.assertEqual(check(answer(), {'A': 2.0, 'B': 5.0}, {'A': 2, 'B': 1}, {'A': 1}), [])

    def test_the_vehicle_has_another_value(self):
        self.assertWrong('A: reported as written', check(answer(), {'A': 1.0, 'B': 5.0}))
        self.assertWrong('A: reported as written', check(answer(), {'A': 2.00001, 'B': 5.0}))

    def test_a_large_integer_is_rounded(self):
        """float32 has only every 128th of these"""
        for has, problems in ((1234567891, 0), (1234567936, 1)):
            self.assertEqual(len(check(answer(), {'A': has, 'B': 5.0}, values={'A': 1234567891, 'B': 5.0})), problems)

    def test_a_loss_is_not_reported(self):
        self.assertWrong('should be reported as not written',
                         check(answer(), {'A': 2.0}, {'A': 1, 'B': 3}, {'B': 3}, not_written=['B']))

    def test_not_written_without_a_reason(self):
        self.assertWrong('not written', check(answer(['A'], ['B']), {'A': 2.0}))

    def test_a_flood(self):
        self.assertWrong('sent', check(answer(), {'A': 2.0, 'B': 5.0}, {'A': MOST_SENDS + 1, 'B': 1}))

    def test_another_parameter_is_sent(self):
        loss = Loss()
        loss.seen = Counter({'PARAM_SET:A': 1, 'PARAM_VALUE:C': 1, 'HEARTBEAT': 3})
        self.assertEqual(check_sent(STEP, loss), [])
        self.assertWrong('PARAM_SET:A', check_sent({'do': 'connect'}, loss))
        loss.seen['PARAM_SET:C'] = 1
        self.assertWrong('PARAM_SET:C', check_sent(STEP, loss))

    def test_the_geofence_warning(self):
        shown, silent = {'ok': True, 'warning': 'gone', 'can_arm': True}, {'ok': True, 'warning': '', 'can_arm': True}
        self.assertEqual(check_fence_warning({'do': 'arm_dialog'}, shown), [])
        self.assertEqual(check_fence_warning({'do': 'fence_warning', 'expected': False}, silent), [])
        self.assertWrong('should be warned', check_fence_warning({'do': 'other_station_clears_fence'}, silent))
        self.assertWrong('should not be warned', check_fence_warning({'do': 'fence_warning', 'expected': False}, shown))
        self.assertWrong('must not keep', check_fence_warning({'do': 'arm_dialog'}, {**shown, 'can_arm': False}))
        self.assertWrong('refused', check_fence_warning({'do': 'arm_dialog'}, {'ok': False, 'error': 'busy'}))

    def test_a_parameter_is_gone(self):
        problems = check_set_params({**STEP, 'not_written': ['B']}, answer(['A'], ['B']), Loss(), BEFORE, {'A': 2.0})
        self.assertWrong('B: never arrived, but changed from 4.0 to None', problems)

    def test_refused(self):
        self.assertWrong('refused', check({'ok': False, 'error': 'busy'}, {}))

    def test_others(self):
        scenario = {'may_change': '^BARO', 'may_become': {'MIS_TOTAL': [0, 1]}}

        def others(a, b):
            return check_others(scenario, {'A'}, a, b)
        self.assertEqual(others({'A': 1.0, 'BARO': 1.0, 'MIS_TOTAL': 0.0}, {'A': 2.0, 'BARO': 9.0, 'MIS_TOTAL': 1.0}), [])
        self.assertEqual(others({'MIS_TOTAL': 1.0}, {'MIS_TOTAL': 1.0}), [])
        for a, b in ((0.0, 2.0), (1.0, 0.0), (1.0, 2.0)):
            self.assertWrong('MIS_TOTAL changed', others({'MIS_TOTAL': a}, {'MIS_TOTAL': b}))
        self.assertWrong('C changed', others({'C': 0.0}, {'C': 1.0}))
        self.assertWrong('C changed', others({'C': 0.0}, {}))


if __name__ == '__main__':
    unittest.main()
