"""python3 -m unittest discover tools/sitl: a plan that differs in the vehicle must be found"""
import copy
import json
import pathlib
import unittest

from pymavlink.dialects.v20 import ardupilotmega as mavlink

import plan
from proxy import Loss, key_of
from run import MOST_SENDS, check_sent

SCENARIO = pathlib.Path(__file__).parent / 'scenarios' / 'mission-clean.json'
STEP = json.loads(SCENARIO.read_text())['steps'][1]
ALL = ['mission', 'fence', 'rally']


def item(part, seq, command, frame=3, params=(0, 0, 0, 0), lat=0, lon=0, alt=0, to=240):
    return mavlink.MAVLink_mission_item_int_message(to, 0, seq, frame, command, 0, 1, *params, round(lat * 1e7),
                                                    round(lon * 1e7), alt, plan.PARTS[part])


def vehicle():
    """What a vehicle holds that took STEP"""
    mission = [item('mission', i, w['command'], w['frame'], w['params'], w.get('lat', 0), w.get('lon', 0), w.get('alt', 0))
               for i, w in enumerate(plan.command(STEP)['mission'], 1)]
    fence = [(plan.VERTEX[p['inclusion']], len(p['points']), point) for p in STEP['fence']['polygons'] for point in p['points']]
    fence += [(plan.CIRCLE[c['inclusion']], c['radius'], c['center']) for c in STEP['fence']['circles']]
    return {'mission': mission,
            'fence': [item('fence', i, c, 0, (p, 0, 0, 0), *point) for i, (c, p, point) in enumerate(fence)],
            'rally': [item('rally', i, mavlink.MAV_CMD_NAV_RALLY_POINT, 3, (0, 0, 0, 0), *p) for i, p in enumerate(STEP['rally'])]}


def answer(missing=(), message=''):
    return {'ok': not missing, 'uploaded': [p for p in ALL if p not in missing], 'not_uploaded': list(missing), 'message': message}


class PlanTest(unittest.TestCase):
    def setUp(self):
        self.has = vehicle()

    def check(self, said=None, **step):
        return plan.check_upload({**STEP, **step}, said or answer(), self.has)

    def assertWrong(self, text, problems):
        self.assertTrue(any(text in p for p in problems), problems)

    def test_right(self):
        self.assertEqual(self.check(), [])

    def test_the_order_of_the_shapes_does_not_matter(self):
        self.has['fence'] = self.has['fence'][-1:] + self.has['fence'][:-1]
        self.assertEqual(self.check(), [])

    def test_every_difference_in_the_mission(self):
        for index, name, value in ((1, 'x', 5), (1, 'y', 5), (1, 'z', 1), (1, 'frame', 0), (1, 'param1', 1),
                                   (2, 'param2', 0.1), (13, 'param1', 1), (3, 'command', 1)):
            with self.subTest(name):
                self.has = vehicle()
                changed = self.has['mission'][index]
                setattr(changed, name, value if name == 'frame' else getattr(changed, name) + value)
                self.assertWrong('mission: reported as uploaded', self.check())

    def test_missing_and_left_over_items(self):
        for part in ALL:
            with self.subTest(part):
                self.has = vehicle()
                last = self.has[part].pop()
                self.assertWrong(f'{part}: reported as uploaded', self.check())
                self.has[part] += [last, copy.copy(last)]
                self.assertWrong(f'{part}: reported as uploaded', self.check())

    def test_every_difference_in_the_fence_and_the_rally_points(self):
        for part, index, name, value in (('fence', 1, 'x', 5), ('fence', -1, 'param1', 1), ('fence', 0, 'command', 1),
                                         ('rally', 0, 'y', 5), ('rally', 1, 'z', 1)):
            with self.subTest(f'{part} {name}'):
                self.has = vehicle()
                setattr(self.has[part][index], name, getattr(self.has[part][index], name) + value)
                self.assertWrong(f'{part}: reported as uploaded', self.check())

    def test_a_part_that_did_not_arrive(self):
        self.has['fence'] = []
        said = answer(['fence'], 'fence: no answer')
        self.assertEqual(self.check(said, not_uploaded=['fence']), [])
        self.assertWrong('not uploaded', self.check(said))
        self.assertWrong('should be reported', self.check(answer(), not_uploaded=['fence']))
        self.assertWrong('the user is not told why', self.check(answer(['fence']), not_uploaded=['fence']))
        self.assertWrong('not told that this part', self.check(answer(['fence'], 'rally: no answer'), not_uploaded=['fence']))

    def test_the_number_of_the_refused_item(self):
        self.has['mission'] = []
        step = {'not_uploaded': ['mission'], 'says': '#3 '}
        self.assertEqual(self.check(answer(['mission'], 'mission: Item #3 Command'), **step), [])
        self.assertWrong("should read '#3 '", self.check(answer(['mission'], 'mission: Item #2 Command'), **step))

    def test_a_false_alarm(self):
        self.assertWrong('but the vehicle has it', self.check(answer(['fence'], 'lost'), not_uploaded=['fence']))

    def test_answers_that_contradict_themselves(self):
        self.assertWrong('ok is', self.check({**answer(['rally'], 'x'), 'ok': True}))
        self.assertWrong('each part once', self.check({**answer(), 'uploaded': ['mission']}))
        self.assertWrong('refused', self.check({'ok': False, 'error': 'busy'}))


class MessagesTest(unittest.TestCase):
    def test_keys(self):
        self.assertEqual(key_of(item('fence', 3, 5001, to=1)), 'MISSION_ITEM_INT:fence:3')
        self.assertEqual(key_of(item('fence', 3, 5001, to=255)), 'MISSION_ITEM_INT:fence:3:to app')
        self.assertEqual(key_of(mavlink.MAVLink_mission_request_message(255, 190, 2, 0)), 'MISSION_REQUEST_INT:mission:2:to app')
        self.assertEqual(key_of(mavlink.MAVLink_mission_count_message(1, 1, 2, 2)), 'MISSION_COUNT:rally')

    def test_a_plan_that_nobody_asked_for(self):
        loss = Loss()
        loss.loses(mavlink.MAVLink_mission_count_message(255, 190, 2, 0))       # the app reads the plan
        self.assertEqual(check_sent({'do': 'connect'}, loss), [])
        loss.loses(mavlink.MAVLink_mission_count_message(1, 1, 2, 0))
        self.assertEqual(len(check_sent({'do': 'connect'}, loss)), 1)
        self.assertEqual(check_sent({'do': 'upload_mission'}, loss), [])

    def test_a_flood(self):
        loss = Loss()
        for _ in range(MOST_SENDS + 1):
            loss.loses(item('mission', 1, 16, to=1))
        self.assertEqual(len(check_sent({'do': 'upload_mission'}, loss)), 1)


if __name__ == '__main__':
    unittest.main()
