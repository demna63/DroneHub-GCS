"""python3 -m unittest discover tools/sitl: a plan that differs in the vehicle must be found"""
import copy
import json
import pathlib
import unittest

from pymavlink.dialects.v20 import ardupilotmega as mavlink

import plan
from proxy import Loss, key_of
from run import MOST_SENDS, check_kept, check_plan_warning, check_resumed, check_sent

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
    return {'ok': not missing, 'uploaded': [p for p in ALL if p not in missing], 'not_uploaded': list(missing), 'message': message,
            'warning': 'incomplete' if missing else ''}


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

    def test_another_part_has_failed_too(self):
        self.has['mission'] = self.has['rally'] = []
        said = answer(['mission', 'rally'], 'mission: no answer; rally: no answer')
        self.assertWrong("not uploaded: ['rally']", self.check(said, not_uploaded=['mission']))
        self.assertEqual(self.check(said, not_uploaded=['mission', 'rally']), [])

    def test_an_incomplete_plan_stays_on_the_screen(self):
        self.has['rally'] = []
        said = answer(['rally'], 'rally: no answer')
        self.assertWrong('the Fly view shows', self.check({**said, 'warning': ''}, not_uploaded=['rally']))
        self.has = vehicle()
        self.assertWrong('the Fly view shows', self.check({**answer(), 'warning': 'incomplete'}))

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


class DownloadTest(unittest.TestCase):
    """What the app has read"""

    def setUp(self):
        self.loss, self.app = Loss(), {}
        for part, items in vehicle().items():
            self.app[part] = [{'seq': i, 'command': m.command, 'frame': m.frame, 'params': [
                m.param1, m.param2, m.param3, m.param4, *((m.x, m.y) if m.frame == 2 else (m.x / 1e7, m.y / 1e7)), m.z]}
                for i, m in enumerate(items)]
            self.loss.seen.update(f'MISSION_ITEM_INT:{part}:{i}:to app' for i in range(len(items) + 1))

    def check(self, home=False, **said):
        return plan.check_download(STEP, {'ok': True, 'message': '', **self.app, **said}, self.loss, home)

    def assertWrong(self, text, problems):
        self.assertTrue(any(text in p for p in problems), problems)

    def test_right(self):
        self.assertEqual(self.check(), [])

    def test_home_is_item_0(self):
        home = {'seq': 0, 'command': 16, 'frame': 0, 'params': [0] * 7}
        self.app['mission'] = [home] + [{**item, 'seq': item['seq'] + 1} for item in self.app['mission']]
        self.assertEqual(self.check(home=True), [])
        self.assertWrong('items instead of', self.check())

    def test_an_item_twice(self):
        items = self.app['mission']
        self.assertWrong('have the numbers', self.check(mission=items[:3] + items[2:]))
        self.assertWrong('items instead of', self.check(mission=items[:3] + items[2:]))

    def test_an_item_is_missing(self):
        self.assertWrong('have the numbers', self.check(mission=self.app['mission'][:2] + self.app['mission'][3:]))
        self.assertWrong('points instead of', self.check(rally=self.app['rally'][:-1]))
        self.assertWrong('not in the vehicle', self.check(fence=self.app['fence'][:-1]))

    def test_two_items_have_changed_places(self):
        items = self.app['mission']
        self.assertWrong('have the numbers', self.check(mission=[items[0], items[2], items[1], *items[3:]]))
        swapped = [{**items[i], 'seq': n} for n, i in enumerate([0, 2, 1, *range(3, len(items))])]
        self.assertWrong('something else', self.check(mission=swapped))

    def test_the_app_has_not_asked_the_vehicle(self):
        self.loss.seen.clear()
        self.assertWrong('never came from the vehicle', self.check())

    def test_nothing_was_uploaded_before(self):
        self.assertWrong('no upload_mission before', plan.check_download(None, {'ok': True, 'message': '', **self.app}, self.loss, False))

    def test_the_app_says_that_it_has_failed(self):
        self.assertWrong('the app says: mission: x', self.check(ok=False, message='mission: x'))


class ResumeAndWarningTest(unittest.TestCase):
    def test_what_must_be_there_after_a_resume(self):
        self.assertEqual(check_resumed(STEP, {'ok': True}, vehicle()), [])

    def test_each_part_that_is_lost_by_a_resume_is_named(self):
        for part in ALL:
            problems = check_resumed(STEP, {'ok': True}, {**vehicle(), part: []})
            self.assertTrue(problems and all(p.startswith(f'{part}: ') for p in problems), problems)

    def test_a_resume_that_the_app_refuses_or_fails(self):
        for wrong in ({'error': 'x'}, {'ok': False}):
            self.assertIn('not resumed', check_resumed(STEP, wrong, vehicle())[0])

    def test_whether_the_mission_from_before_is_still_there(self):
        half = {**vehicle(), 'mission': vehicle()['mission'][:2]}
        for keeps in (True, False):
            self.assertEqual(check_kept({'keeps': keeps}, STEP, vehicle()) == [], keeps)
            self.assertEqual(check_kept({'keeps': keeps}, STEP, half) == [], not keeps)

    def test_the_warning_about_the_plan(self):
        for expected in (True, False):
            for shown in ('incomplete', ''):
                problems = check_plan_warning({'expected': expected}, {'ok': True, 'warning': shown})
                self.assertEqual(problems == [], bool(shown) == expected)
        self.assertIn('refused', check_plan_warning({'expected': False}, {'error': 'x'})[0])


if __name__ == '__main__':
    unittest.main()
