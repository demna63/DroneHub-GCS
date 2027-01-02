"""python3 -m unittest discover tools/sitl: the checks of run.py must fail when the app or the vehicle is wrong"""
import json
import pathlib
import stat
import sys
import tempfile
import types
import unittest
from collections import Counter

from proxy import TO_APP, TO_VEHICLE, Loss
from run import App, CUT_OFF, GROUPS, MOST_SENDS, SCENARIOS, changed_while_away, check_commands, check_disorder, check_engine, check_fence_warning, check_plans, check_lost, check_one_sender, check_others, \
    check_params, check_sent, check_set_params, check_silence, disorder_of, judge
from vehicles import ENGINES, PX4, VEHICLES, Failed, scenario_for, scenario_switched, scenario_with
from run import check_paced, check_written_in_flight, close, narrow_of, second_way, sent_beside

STEP = {'do': 'set_params', 'values': {'A': 2.0, 'B': 5.0}}
BEFORE = {'A': 1.0, 'B': 4.0, 'C': 0.0}


def answer(written=('A', 'B'), not_written=(), not_sent=()):
    return {'ok': not not_written and not not_sent, 'written': list(written), 'not_written': list(not_written), 'not_sent': list(not_sent)}


def check(answer, after, seen=None, lost=None, **step):
    loss = Loss()
    loss.seen = Counter({f'PARAM_SET:{n}': c for n, c in (seen or {'A': 1, 'B': 1}).items()})
    loss.lost = Counter({f'PARAM_SET:{n}': c for n, c in (lost or {}).items()})
    return check_set_params({**STEP, **step}, answer, loss, BEFORE, {**BEFORE, **after})


class GroupsTest(unittest.TestCase):
    def test_every_scenario_is_in_one_group(self):
        """CI runs only groups: a scenario in none would never run there. The only ones that may be missing are those with a
        fault of the app that is known; when it is corrected and the mark is taken out, they have to be in a group, too"""
        known = {path.stem for path in SCENARIOS.glob('*.json')
                 if any(scenario_for(json.loads(path.read_text()), vehicle).get('known_failure') for vehicle in VEHICLES)}
        self.assertEqual(sorted(name for group in GROUPS.values() for name in group),
                         sorted({path.stem for path in SCENARIOS.glob('*.json')} - known))

    def test_the_workflow_runs_every_group(self):
        workflow = (SCENARIOS.parents[2] / '.github' / 'workflows' / 'sitl.yml').read_text()
        self.assertIn(f'        group: [{", ".join(GROUPS)}] ', workflow)


class EndTest(unittest.TestCase):
    def ends(self, last_words, code=0):
        """What App.close() says about an app that ends at once, with these words on stderr"""
        with tempfile.TemporaryDirectory() as folder:
            app = pathlib.Path(folder, 'app')
            app.write_text(f'#!{sys.executable}\nimport sys\nprint(\'DRIVER {{"ready": "x"}}\', flush=True)\nsys.stdin.readline()\n'
                           f'print(\'DRIVER {{"ok": true}}\', flush=True)\nsys.stderr.write({last_words!r})\nsys.exit({code})\n')
            app.chmod(app.stat().st_mode | stat.S_IXUSR)
            return App(app, pathlib.Path(folder)).close()

    def test_an_end_that_was_cut_off_is_not_a_good_one(self):
        """ExitGuard ends a hanging app with the code of a good end"""
        self.assertTrue(self.ends('WARNING: something else\n'))
        self.assertFalse(self.ends(f'DroneHub: {CUT_OFF}, most likely in a question to the DNS. It is cut off\n'))
        self.assertFalse(self.ends('', code=1))

    def test_the_words_are_those_of_the_app(self):
        self.assertIn(CUT_OFF, (SCENARIOS.parents[2] / 'custom' / 'src' / 'ExitGuard.h').read_text())


class CheckTest(unittest.TestCase):
    def assertWrong(self, text, problems):
        self.assertTrue(any(text in p for p in problems), problems)

    def test_who_sends_the_plans(self):
        every = ['mission', 'fence', 'rally']
        self.assertEqual(check_plans(True, every) + check_plans(False, []), [])
        self.assertWrong("for [], not for ['mission', 'fence', 'rally']", check_plans(True, []))        # the vehicle was there first
        self.assertWrong("for ['mission'], not for", check_plans(True, ['mission']))
        self.assertWrong("not for []", check_plans(False, every))
        self.assertWrong('for None', check_plans(True, None))          # an app that does not say it
        self.assertWrong('for None', check_plans(False, None))

    def test_one_sender(self):
        self.assertEqual(check_one_sender([]), [])
        self.assertWrong("beside the engine: ['PARAM_SET']", check_one_sender(['PARAM_SET']))
        self.assertWrong('None', check_one_sender(None))               # an app that does not say it
        source = (pathlib.Path(__file__).parents[2] / 'custom/src/engine/EngineLink.cc').read_text()
        self.assertIn('"QGC itself has sent" << what << "beside the engine"', source)
        self.assertEqual(sent_beside('x\ntest QGC itself has sent PARAM_SET beside the engine\n' * 2), ['PARAM_SET'])
        self.assertEqual(sent_beside('nothing'), [])

    def test_written_in_flight(self):
        self.assertEqual(check_written_in_flight({'A': 0.2}, {'A': 0.20000000298023224, 'B': 1.0}) + check_written_in_flight({}, {'B': 1.0}), [])
        self.assertWrong('A: written in flight is 0.2, the vehicle has 0.3', check_written_in_flight({'A': 0.2}, {'A': 0.3}))
        self.assertWrong('the vehicle has None', check_written_in_flight({'A': 0.2}, {'B': 1.0}))

    def test_broken_engine(self):
        once = [float(second) for second in range(10)]
        self.assertEqual(check_engine(True, 'Failed', once, True), [])
        self.assertWrong('not \'Failed\'', check_engine(True, 'Running', once, True))
        self.assertWrong('not \'Running\'', check_engine(True, 'Failed', once))
        self.assertEqual(check_silence(100.0, 99.2) + check_silence(100.0, 100.3), [])
        self.assertWrong('still wrote to the vehicle 4.0 s after', check_silence(100.0, 104.0))

    def test_engine_in_the_app(self):
        once, twice = [n * 1.0 for n in range(10)], [n * 0.5 for n in range(20)]
        self.assertEqual(check_engine(False, 'Off', once) + check_engine(True, 'Running', once), [])
        for on, state in ((False, 'Running'), (True, 'Off'), (True, 'Failed'), (True, ''), (False, None)):
            self.assertWrong(f'is {state!r}', check_engine(on, state, once))
        self.assertWrong('2.0 heartbeats a second', check_engine(True, 'Running', twice))
        self.assertWrong('2.0 heartbeats a second', check_engine(True, 'Running', twice[:10]))
        for found in (0.0, 0.5, 0.98):          # the one more when the app finds the vehicle, then once a second, 5% early
            self.assertEqual(check_engine(True, 'Running', [0.0] + [found + 0.95 * n for n in range(9)]), [])
        for few in ([], once[:9]):
            self.assertWrong('say nothing', check_engine(True, 'Running', few))

    def test_a_late_first_heartbeat_is_not_a_fast_app(self):
        """Seen twice in CI, params-clean on a PX4 (PR 275 and 283): the first one came 0.4 s late, and one more when the app found
        the vehicle: 6 in 4.61 and in 4.6 s, 1.302 and 1.304 a second. The last three of each are not from the logs, but go on in
        the same rhythm"""
        for seen in ([0.0, 0.61, 0.91, 1.61, 2.62, 3.61, 4.61], [0.0, 0.6, 0.77, 1.61, 2.61, 3.6, 4.6]):
            self.assertWrong('say nothing', check_engine(True, 'Running', seen))        # too few to judge
            self.assertEqual(check_engine(True, 'Running', seen + [seen[-1] + n for n in (1, 2, 3)]), [])

    def test_who_sent_too_many_heartbeats_is_said(self):
        fast, app = [n / 2 for n in range(10)], ('127.0.0.1', 50000)
        one = [(app, '255/190', number) for number in range(3, 13)]
        two = [(('127.0.0.1', 50000 + n % 2), '255/190', n) for n in range(10)]
        self.assertWrong('127.0.0.1:50000 255/190 numbers 3, 4, 5, 6, 7, 8, 9, 10, 11, 12', check_engine(True, 'Running', fast, heartbeats_from=one))
        self.assertWrong('from 127.0.0.1:50000 255/190 numbers 0, 2, 4, 6, 8; 127.0.0.1:50001 255/190 numbers 1, 3, 5, 7, 9',
                         check_engine(True, 'Running', fast, heartbeats_from=two))
        self.assertEqual(check_engine(True, 'Running', [n * 1.0 for n in range(10)], heartbeats_from=two), [])      # only words, no rule

    def test_an_app_that_is_always_too_fast_is_seen(self):
        for rate in (2.0, 1.35):
            for number in (10, 11, 30):
                self.assertWrong('heartbeats a second from the app, not one', check_engine(True, 'Running', [n / rate for n in range(number)]))

    def test_every_parameter_of_the_app(self):
        scenario = {'may_change': '^GYR$', 'may_become': {'TOTAL': [0, 1], 'NEW': [None, 5]}}
        has = {'A': 1.0, 'INT': 1234567891, 'GYR': 0.25, 'TOTAL': 1}

        def app(ok=True, without=(), **values):
            return check_params(scenario, {'ok': ok, 'values': {n: v for n, v in {**has, **values}.items() if n not in without}}, has)
        self.assertEqual(app() + app(GYR=0.5) + app(TOTAL=0), [])
        self.assertEqual(check_params(scenario, {'ok': True, 'values': has}, {**has, 'NEW': 5}), [])
        self.assertWrong('not in the app', app(without=['A']))
        self.assertWrong('not in the app', app(without=['GYR']))
        self.assertWrong('not in the vehicle', app(B=1.0))
        self.assertWrong('A: the app has 1.001', app(A=1.001))
        self.assertWrong('INT: the app has', app(INT=1234567936))
        self.assertWrong('A: the app has None', app(A=None))        # not a number
        self.assertWrong('TOTAL: the app has 2', app(TOTAL=2))
        self.assertWrong('missing', app(ok=False))

    def test_parameters_changed_while_the_link_was_cut(self):
        old, new = {'A': 1.0}, {'A': 2.0}
        step = {'values': new, 'old_within': 3, 'right_within': 3}

        def run_it(*answers):
            """(ok, values) of each question, the last one again and again. What the vehicle was told, and whether the link was cut then"""
            left, told, now = list(answers), [], [0.]
            link = types.SimpleNamespace(cut=False)
            app = types.SimpleNamespace(ask=lambda _: dict(zip(('ok', 'values'), left.pop(0) if len(left) > 1 else left[0])))
            answer = changed_while_away(app, step, link, lambda values: told.append((values, link.cut)), old,
                                        clock=lambda: now[0], sleep=lambda s: now.__setitem__(0, now[0] + s))
            self.assertFalse(link.cut)
            return answer, told

        answer, told = run_it((True, old), (False, old), (False, old), (False, old), (False, new), (True, new))
        self.assertEqual((answer['values'], told), (new, [(new, True)]))
        for wrong, answers in {
                'still says': [(True, old)],
                'proves nothing': [(False, old), (False, new)],
                'has the old values': [(False, old), (False, old), (True, old)],
                'has not read': [(False, old)]}.items():
            with self.subTest(wrong), self.assertRaisesRegex(Failed, wrong):
                run_it(*answers)

    def test_which_way_is_cut(self):
        def closed(*steps, ways=2):
            links = [types.SimpleNamespace(cut=False, unheard=False) for _ in range(ways)]
            for step in steps:
                close(step, links[0], links[1] if ways == 2 else None)
            return [(link.cut, link.unheard) for link in links]
        cut, open_ = {'do': 'cut_link'}, (False, False)
        self.assertEqual(closed(cut), [(True, False), (True, False)])
        self.assertEqual(closed(cut, ways=1), [(True, False)])
        self.assertEqual(closed({**cut, 'way': 2}), [open_, (True, False)])
        self.assertEqual(closed({**cut, 'way': 1, 'only': 'to_vehicle'}), [(False, True), open_])
        self.assertEqual(closed(cut, {'do': 'restore_link', 'way': 1}), [open_, (True, False)])
        self.assertEqual(closed({**cut, 'only': 'to_vehicle'}, {'do': 'restore_link'}), [open_, open_])
        for wrong in ({**cut, 'only': 'to_app'}, {**cut, 'way': 3}):
            self.assertRaises(Failed, closed, wrong)
        self.assertRaises(Failed, closed, {**cut, 'way': 2}, ways=1)

    def test_a_second_way_on_which_nothing_comes(self):
        now = [0.]
        def opened(ways):
            app = types.SimpleNamespace(ask=lambda command, **_: {'ok': True, 'ways': ways})
            return second_way(app, 1, clock=lambda: now[0], sleep=lambda s: now.__setitem__(0, now[0] + s))
        self.assertTrue(opened(['a', 'b'])['ok'])
        self.assertIn('does not hear', opened(['a'])['error'])

    def test_a_narrow_link_of_the_scenario_or_of_the_step(self):
        scenario = {'narrow': {'to_app': {'bytes_per_second': 590}}}
        link = narrow_of(scenario, {})[TO_APP]
        self.assertEqual((link.rate, link.room), (590, 16))
        self.assertEqual(narrow_of(scenario, {'narrow': {'to_vehicle': {'bytes_per_second': 300, 'queue': 2}}}).keys(), {TO_VEHICLE})
        self.assertEqual(narrow_of(scenario, {'narrow': {}}), {})
        self.assertEqual(narrow_of({}, {}), {})
        self.assertRaises(KeyError, narrow_of, {'narrow': {'both': {'bytes_per_second': 1}}}, {})

    def test_a_radio_that_dropped_something_of_the_app(self):
        link = narrow_of({'narrow': {'to_vehicle': {'bytes_per_second': 240}}}, {})[TO_VEHICLE]
        self.assertEqual(check_paced(link), [])
        link.lost['HEARTBEAT'] += 1
        self.assertWrong('HEARTBEAT', check_paced(link))

    def test_a_link_that_did_nothing(self):
        both = {'to_app': {'dup': 1.0, 'proves': {'twice': ['PARAM_VALUE'], 'answers': [r'MISSION_ACK:\w+ result 1']}}, 'to_vehicle': {'delay': 300}}
        rules, proofs = disorder_of({'link': both}, {})
        log = {TO_APP: ['MISSION_ACK:fence result 1'], TO_VEHICLE: []}
        self.assertWrong('no PARAM_VALUE was twice', check_disorder(rules, proofs, log))
        rules[TO_APP].twice['PARAM_VALUE'] = 1
        self.assertEqual(check_disorder(rules, proofs, log), [])
        rules[TO_VEHICLE].messages['PARAM_SET'], rules[TO_VEHICLE].shortest = 1, 0.299
        self.assertWrong('came after 299 ms', check_disorder(rules, proofs, log))
        rules[TO_VEHICLE].shortest = 0.3 - 1e-12        # the rounding of the clock
        self.assertEqual(check_disorder(rules, proofs, log), [])
        self.assertEqual(check_disorder(rules, {TO_APP: {'twice': ['HEARTBEAT|PARAM_VALUE']}, TO_VEHICLE: {}}, log), [])
        log[TO_APP] = ['MISSION_ACK:fence result 13']
        self.assertWrong('no answer', check_disorder(rules, proofs, log))
        self.assertEqual(disorder_of({'link': both}, {'link': {}}), ({}, {}))       # the step has its own

    def test_an_engine_has_its_own_expectation(self):
        scenario = {'may_change': '', 'steps': [{'do': 'connect', 'loss': 1, 'on': {'px4': {'why': 'x', 'loss': 2}},
                                                'with': {'dh-engine': {'why': 'y', 'loss': 3}}}, {'do': 'params'}]}
        for vehicle, loss in (('arducopter', 1), ('px4', 2)):
            for engine, expected in (('DroneHub', loss), (None, loss), ('dh-engine', 3)):
                steps = scenario_with(scenario_for(scenario, vehicle), engine)['steps']
                self.assertEqual(steps, [{'do': 'connect', 'loss': expected}, {'do': 'params'}])
        for wrong in ({'dh-engine': {'loss': 3}}, {'other': {'why': 'y'}}):
            with self.assertRaises(Failed):
                scenario_with({'steps': [{'do': 'connect', 'with': wrong}]}, 'DroneHub')

    def test_the_engine_in_the_app_has_its_own_expectation_only_when_it_is_on(self):
        scenario = {'steps': [{'do': 'act', 'sent': 1, 'on': {'px4': {'why': 'x', 'sent': 2}}, 'engine_on': {'px4': {'why': 'y', 'sent': 3}}}]}
        for vehicle, off, on in (('arducopter', 1, 1), ('px4', 2, 3)):
            for switched_on, expected in ((False, off), (True, on)):
                steps = scenario_switched(scenario_for(scenario, vehicle), vehicle, switched_on)['steps']
                self.assertEqual(steps, [{'do': 'act', 'sent': expected}])
        for wrong in ({'px4': {'sent': 3}}, {'other': {'why': 'y'}}):
            with self.assertRaises(Failed):
                scenario_switched({'steps': [{'do': 'act', 'engine_on': wrong}]}, 'px4', False)

    def test_before_it_arms_only_one_change_of_px4_is_agreed_to(self):
        """What the user has agreed to: PX4 writes which sensors its estimator has on. Nothing else, and only where it is armed twice (the owner,
        2027-01-02)"""
        agreed = {(path.stem, vehicle): [step['agrees'] for step in scenario_switched(scenario_for(json.loads(path.read_text()), vehicle), vehicle, True)['steps']
                                         if 'agrees' in step]
                  for path in SCENARIOS.glob('*.json') for vehicle in VEHICLES}
        self.assertEqual({key: value for key, value in agreed.items() if value}, {(name, 'px4'): [['EKF2_SENS_EN: 8191 -> 8189']] for name in ('arm-disarm', 'arm-in-progress')})

    def test_the_engine_is_asked_for_the_same_result(self):
        """Its own values are only about the way there: what must be written and compared is the same for both"""
        for path in SCENARIOS.glob('*.json'):
            for vehicle in VEHICLES:
                scenario = scenario_for(json.loads(path.read_text()), vehicle)
                app, *engines = (scenario_with(scenario, engine) for engine in ('DroneHub', *ENGINES))
                for own in engines:
                    self.assertEqual({k: v for k, v in own.items() if k != 'steps'}, {k: v for k, v in app.items() if k != 'steps'})
                    self.assertEqual([s for s in own['steps'] if s['do'] not in ('connect', 'connect_params')],
                                     [s for s in app['steps'] if s['do'] != 'connect'], path.stem)

    def test_a_flight_with_delay_must_be_the_same_flight(self):
        delayed, usual = (json.loads((SCENARIOS / f'{name}.json').read_text()) for name in ('flight-delay', 'rtl'))
        for name in VEHICLES:
            self.assertEqual(scenario_for(delayed, name)['steps'], scenario_for(usual, name)['steps'])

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

    def test_another_one_was_not_written_too(self):
        said = {**answer([], ['A', 'B']), 'message': 'A, B: no answer'}
        self.assertWrong("not written: ['A']", check(said, {}, lost={'A': 1, 'B': 1}, not_written=['B']))
        self.assertEqual(check(said, {}, lost={'A': 1, 'B': 1}, not_written=['A', 'B']), [])

    def test_not_sent_is_not_the_same_as_not_written(self):
        said, sent = answer([], ['A'], ['B']), {'A': 3, 'B': 0}
        right = {'seen': sent, 'lost': {'A': 3}, 'not_written': ['A']}
        self.assertEqual(check(said, {}, **right, not_sent=['B']), [])
        self.assertWrong('should be reported as not sent: []', check(said, {}, **right))
        self.assertWrong("should be reported as not sent: ['B']", check(answer([], ['A', 'B']), {}, **right, not_sent=['B']))
        self.assertWrong('B: reported as not written, but it was never sent', check(answer([], ['A', 'B']), {}, **right, not_sent=['B']))
        self.assertWrong('B: reported as not sent, but', check(said, {'B': 5.0}, **right, not_sent=['B']))
        self.assertWrong('B: reported as not sent, but', check(said, {}, {'A': 3, 'B': 1}, {'A': 3}, not_written=['A'], not_sent=['B']))
        self.assertWrong('ok is', check({**said, 'ok': True}, {}, **right, not_sent=['B']))

    def test_a_flood(self):
        self.assertWrong('sent', check(answer(), {'A': 2.0, 'B': 5.0}, {'A': MOST_SENDS + 1, 'B': 1}))

    def test_another_parameter_is_sent(self):
        loss = Loss()
        loss.seen = Counter({'PARAM_SET:A': 1, 'PARAM_VALUE:C': 1, 'HEARTBEAT': 3})
        self.assertEqual(check_sent(STEP, loss), [])
        self.assertWrong('PARAM_SET:A', check_sent({'do': 'connect'}, loss))
        loss.seen['PARAM_SET:C'] = 1
        self.assertWrong('PARAM_SET:C', check_sent(STEP, loss))

    def test_how_often_a_command_is_sent(self):
        arm, takeoff = 'COMMAND_LONG:MAV_CMD_COMPONENT_ARM_DISARM', 'COMMAND_LONG:MAV_CMD_NAV_TAKEOFF'
        step, loss = {'do': 'act', 'sent': {takeoff: [1, 1], arm: [1, 1]}}, Loss()
        loss.seen = Counter({arm: 1, takeoff: 1, 'COMMAND_LONG:MAV_CMD_REQUEST_MESSAGE': 5})
        self.assertEqual(check_commands(step, loss, [takeoff, arm]), [])
        self.assertEqual(check_commands(step, loss, [arm]), [])         # the other one was lost
        self.assertWrong('another order', check_commands(step, loss, [arm, takeoff]))
        self.assertWrong("besides: ['COMMAND_LONG:MAV_CMD_COMP", check_commands({'sent': {takeoff: [1, 1]}}, loss, []))
        self.assertEqual(check_commands({}, loss, []), [])
        for count in (0, 2):
            loss.seen[arm] = count
            self.assertWrong(f'sent {count} times, not 1 to 1', check_commands(step, loss, []))

    def test_a_loss_that_did_not_happen(self):
        loss, ack = Loss(), 'COMMAND_ACK:MAV_CMD_NAV_TAKEOFF'
        for rule, key in (('always', ack), ('once', 'SET_MODE')):
            self.assertWrong('proves nothing', check_lost({'loss': {rule: [key]}}, loss))
            loss.lost[key] = 1
            self.assertEqual(check_lost({'loss': {rule: [key]}}, loss), [])
        self.assertEqual(check_lost({}, loss), [])

    def test_a_known_failure(self):
        """Only the fault that is known is expected: nothing else, and not that it is gone"""
        known = {'issue': 7, 'problems': ['4 act: silent.*', '4 act: the vehicle says .*']}
        both = ['4 act: silent', '4 act: the vehicle says [], the app {\n}']
        self.assertEqual(judge([], None), (['passed'], True))
        self.assertEqual(judge(['x'], None), (['WRONG x', 'FAILED'], False))
        lines, expected = judge(both, known)
        self.assertTrue(expected)
        self.assertEqual(lines[-1], 'KNOWN FAILURE, issue #7')
        for problems in ([], both[:1], both + ['the app did not end by itself']):
            lines, expected = judge(problems, known)
            self.assertFalse(expected)
            self.assertEqual(lines[-1], 'FAILED')
            self.assertWrong('WRONG', lines)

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

    def test_the_declination_that_px4_keeps_by_itself(self):
        """#264: only this change, and to the value of the place where the simulation is"""
        scenario = scenario_for({'may_change': '^$', 'steps': []}, 'px4')
        kept = PX4.by_itself['EKF2_MAG_DECL'][1]

        def others(a, b):
            return check_others(scenario, set(), {'EKF2_MAG_DECL': a}, {'EKF2_MAG_DECL': b})
        self.assertEqual(others(0.0, kept) + others(kept, kept) + others(0.0, 0.0), [])
        for a, b in ((0.0, 7.5), (0.0, -kept), (kept, 0.0), (1.0, kept)):
            self.assertWrong('EKF2_MAG_DECL changed', others(a, b))
        again = scenario_for({'may_change': '^$', 'steps': []}, 'arducopter')
        self.assertWrong('EKF2_MAG_DECL changed', check_others(again, set(), {'EKF2_MAG_DECL': 0.0}, {'EKF2_MAG_DECL': kept}))


if __name__ == '__main__':
    unittest.main()
