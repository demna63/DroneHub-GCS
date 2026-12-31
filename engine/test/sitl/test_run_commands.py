"""python -m unittest discover engine/test/sitl"""
import re
import threading
import time
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

from run_commands import ARM, MODE, MODES, SCENARIOS, Failed, Judge, Order, Rule, State, Station, mavlink, mode_all, sent_of, untrue, wrong_orders


def long(command, param1=0.0, system=1, component=1, **other):
    values = {f'param{i}': 0.0 for i in range(1, 8)} | {'param1': param1} | other
    return mavlink.MAVLink_command_long_message(system, component, command, 0, *values.values())


class UntrueTest(unittest.TestCase):
    def test_right(self):
        for how, seen, sent in (('done', [False, True], 1), ('refused', [False, False], 1), ('not_done', [False], 5), ('not_sent', [True], 0),
                                ('unknown', [True], 1), ('unknown', [False], 1), ('replaced', [True], 1)):
            with self.subTest(how):
                self.assertIsNone(untrue(how, seen, sent))

    def test_wrong(self):
        for how, seen, sent in (('done', [False, False], 1), ('done', [], 1), ('refused', [False, True], 1), ('not_done', [True, False], 1),
                                ('not_sent', [False], 1), ('accepted', [True], 1), (None, [True], 1)):
            with self.subTest(how):
                self.assertTrue(untrue(how, seen, sent))


class ReadyToArmTest(unittest.TestCase):
    """mode-all on a PX4 failed once in CI: disarmed a moment ago, its velocity was not stable, and it refused to be armed again"""

    def ready(self, *says, timeout=5):
        """Station.ready_to_arm() of a PX4 that has said "ready" while it was armed, and answers each question for SYS_STATUS with the
        next of `says`, then always with the last one: (how many it was asked for, what it was sent besides)"""
        station = Station.__new__(Station)
        station.changed, station.error, station.now, station.prearms = threading.Condition(), None, {'armed': False}, [True, True, True]
        asked, other, says = [], [], list(says)

        def send(command, *params):
            if (command, *params) != (mavlink.MAV_CMD_REQUEST_MESSAGE, mavlink.MAVLINK_MSG_ID_SYS_STATUS):
                other.append((command, *params))
                return
            asked.append(params)
            if says:
                station.prearms.append(says.pop(0) if len(says) > 1 else says[0])
        station.send = send
        clock = iter(n * 0.1 for n in range(10000))
        with mock.patch('run_commands.time', SimpleNamespace(monotonic=lambda: next(clock), sleep=lambda seconds: None)):
            station.ready_to_arm(timeout)
        return len(asked), other

    def test_waits_for_what_it_says_after_it_was_disarmed(self):
        self.assertEqual(self.ready(True), (3, []))                             # the first one may have been on its way
        self.assertEqual(self.ready(True, False, False, True), (5, []))         # two in a row
        self.assertEqual(self.ready(False, True, False, True), (5, []))

    def test_never_ready_ends_the_scenario_with_a_text(self):
        for says in ((False,), (True, False), ()):                              # (): it says nothing at all
            with self.subTest(says), self.assertRaisesRegex(Failed, r'^PX4 was not ready to be armed in 5 s'):
                self.ready(*says)

    def arms(self, vehicle, ready=lambda timeout: None):
        """What the other station does in mode_all"""
        modes, done = MODES[vehicle], []
        station = SimpleNamespace(now={'armed': False}, set_mode=lambda mode: done.append('mode'), arm=lambda: done.append('arm'),
                                  wait=lambda *_: None, ready_to_arm=lambda timeout: (done.append('ready'), ready(timeout)))
        judge = SimpleNamespace(station=station, modes=modes, ask=lambda command, mode: {'how': 'done'})
        run = SimpleNamespace(vehicle=SimpleNamespace(name=vehicle), check=lambda right, text: None,
                              app=SimpleNamespace(ask=lambda *_, **__: {'modes': list(modes)}))
        try:
            mode_all.__wrapped__(run, judge)
        except Failed:
            done.append('failed')
        return done, len(modes)

    def test_mode_all_arms_once_and_only_when_ready(self):
        done, modes = self.arms('px4')
        self.assertEqual(done, ['mode', 'ready', 'arm'] * modes)
        done, modes = self.arms('arducopter')
        self.assertEqual(done, ['mode', 'arm'] * modes)

        def never(timeout):
            raise Failed('PX4 was not ready')
        self.assertEqual(self.arms('px4', never)[0], ['mode', 'ready', 'failed'])


class RuleTest(unittest.TestCase):
    def test_writes_down_what_is_ordered_also_when_it_is_lost(self):
        orders = []
        rule = Rule(orders, once=['COMMAND_LONG:MAV_CMD_COMPONENT_ARM_DISARM'])
        self.assertEqual([rule.loses(long(ARM, 1)), rule.loses(long(ARM, 0)), rule.loses(long(MODE, 1))], [True, False, False])
        self.assertFalse(rule.loses(long(ARM, 1, system=255)))           # not to the vehicle
        self.assertEqual([(order.command, order.params[0]) for order in orders], [(ARM, 1), (ARM, 0), (MODE, 1)])
        self.assertEqual((len(sent_of(orders, ARM)), len(sent_of(orders, ARM, 1)), len(sent_of(orders, MODE))), (2, 1, 1))

    def test_what_the_vehicle_tells_itself_is_no_order_of_the_engine(self):
        orders = []
        own = long(1001, component=0)
        own.pack(mavlink.MAVLink(None, srcSystem=1))
        self.assertFalse(Rule(orders).loses(own))
        self.assertEqual(orders, [])

    def test_keeps_the_order_to_arm_and_not_the_one_to_disarm(self):
        rule = Rule([])
        arm = long(ARM, 1)
        rule.loses(arm)
        rule.loses(long(ARM, 0))
        self.assertIs(rule.kept, arm)

    def test_does_something_with_the_first_order_only(self):
        done = []
        rule = Rule([], then=lambda: done.append(1))
        rule.loses(long(mavlink.MAV_CMD_REQUEST_MESSAGE))
        self.assertEqual(done, [])
        rule.loses(long(MODE, 1))
        rule.loses(long(ARM, 1))
        self.assertEqual(done, [1])

    def test_loses_its_share_each_time_anew(self):
        rule = Rule([], share=0.25, seed=1)
        lost = [rule.loses(long(MODE, 1)) for _ in range(2000)]
        self.assertTrue(400 < sum(lost) < 600, sum(lost))
        self.assertEqual(sum(rule.lost.values()), sum(lost))
        again = Rule([], share=0.25, seed=1)
        self.assertEqual([again.loses(long(MODE, 1)) for _ in range(2000)], lost)
        self.assertFalse(any(Rule([]).loses(long(MODE, 1)) for _ in range(100)))


class WrongOrdersTest(unittest.TestCase):
    right = Order(0, ARM, (1.0, 0, 0, 0, 0, 0, 0), 1, 0)

    def test_right(self):
        self.assertEqual(wrong_orders([self.right, Order(0, MODE, (1.0, 4.0, 3.0, 0, 0, 0, 0), 1, 0)], 'px4'), [])

    def test_wrong(self):
        force = (1.0, 2989.0, 0, 0, 0, 0, 0)
        for other in ({'component': 190}, {'confirmation': 1}, {'params': force}, {'params': (0.5, 0, 0, 0, 0, 0, 0)},
                      {'params': (float('nan'), 0, 0, 0, 0, 0, 0)}):
            with self.subTest(other):
                self.assertEqual(len(wrong_orders([self.right._replace(**other)], 'px4')), 1)

    def test_nan_is_only_the_place_of_a_takeoff_of_px4(self):
        """There it means: from here. Everywhere else it is wrong, above all as the height"""
        nan = float('nan')
        takeoff = Order(0, mavlink.MAV_CMD_NAV_TAKEOFF, (0, 0, 0, nan, nan, nan, 500.0), 1, 0)
        self.assertEqual(wrong_orders([takeoff], 'px4'), [])
        self.assertEqual(len(wrong_orders([takeoff], 'arducopter')), 1)
        for command in (mavlink.MAV_CMD_NAV_TAKEOFF, ARM, MODE, mavlink.MAV_CMD_NAV_LAND):
            for vehicle in ('px4', 'arducopter'):
                for i in range(7):
                    with self.subTest(command=command, vehicle=vehicle, param=i + 1):
                        params = tuple(nan if k == i else float(k == 0) for k in range(7))
                        right = command == mavlink.MAV_CMD_NAV_TAKEOFF and vehicle == 'px4' and i + 1 in (4, 5, 6)
                        problems = wrong_orders([takeoff._replace(command=command, params=params)], vehicle)
                        self.assertEqual(any('NaN' in text for text in problems), not right)


class JudgeTest(unittest.TestCase):
    """The judge against an engine that is wrong in one way"""

    def problems(self, answer, armed, orders=1, expected=None, command='arm'):
        problems = []
        station = SimpleNamespace(states=[], changed=threading.Condition())
        station.fresh = lambda: station.states.append(State(time.monotonic(), armed, 0))
        run = SimpleNamespace(vehicle=SimpleNamespace(name='px4'), problems=problems, wrong=problems.append,
                              check=lambda right, text: right or problems.append(text), proxy=SimpleNamespace(use=lambda rule: rule))
        judge = Judge(run, station)

        def ask(name, timeout, **arguments):
            for _ in range(orders):
                judge.orders.append(Order(time.monotonic(), ARM, (float(command == 'arm'), 0, 0, 0, 0, 0, 0), 1, 0))
            return answer
        run.app = SimpleNamespace(ask=ask)
        judge.ask(command, expected)
        return problems

    def test_right(self):
        self.assertEqual(self.problems({'ok': True, 'how': 'done', 'sent': 1}, True, expected='done'), [])
        self.assertEqual(self.problems({'ok': False, 'how': 'refused', 'sent': 1}, False), [])
        self.assertEqual(self.problems({'ok': True, 'how': 'done', 'sent': 3}, False, 3, command='disarm'), [])

    def test_with_a_bad_link_refused_is_wrong_when_the_vehicle_has_armed(self):
        refused = {'ok': False, 'how': 'refused', 'sent': 1}
        self.assertEqual(self.problems(refused, False), [])
        self.assertEqual(len(self.problems(refused, True)), 1)

    def test_more_than_30_s_only_because_of_the_parameters(self):
        for took, reading in ((29.9, 0), (30.1, 26), (61, 60), (64, 40)):
            self.assertIsNone(Judge.too_slow(took, reading), (took, reading))
        for took, reading in ((30.1, 0), (31, 2), (40, 20), (64, 33)):
            self.assertIn('only', Judge.too_slow(took, reading), (took, reading))

    def slow(self, *states, most=65, ends=True):
        """Judge.reads() with a clock of its own: 5 s between two questions. The parameters are in these states, one after the other"""
        problems, states, done = [], list(states), {'kind': 'CommandEnded', 'id': 7, 'how': 'done'}
        now = [0.0]

        def ask(name, timeout, **arguments):
            if name == 'arm':
                self.assertEqual(arguments, {'system': 1, 'wait': False, 'agreed': ['A']})
                return {'ok': True, 'id': 7}
            return {'state': states.pop(0)}
        run = SimpleNamespace(vehicle=SimpleNamespace(name='px4'), wrong=problems.append, proxy=SimpleNamespace(use=lambda rule: rule),
                              app=SimpleNamespace(ask=ask), state=lambda: {'events': [{**done, 'id': 6}] + [done] * (ends and not states)})
        clock = SimpleNamespace(monotonic=lambda: now[0], sleep=lambda _: now.append(now.pop() + 5))
        with mock.patch('run_commands.time', clock):
            self.assertEqual(Judge(run, None).reads('arm', most, agreed=['A']), done)
        return problems

    def test_asks_meanwhile_whether_parameters_are_read(self):
        self.assertEqual(self.slow('complete'), [])                                     # 5 s
        self.assertEqual(self.slow(*['complete'] * 6), [])                              # 30 s
        self.assertEqual(self.slow('complete', *['loading'] * 8, 'complete'), [])       # 50 s, 35 s of them
        self.assertEqual(len(self.slow(*['complete'] * 7)), 1)                          # 35 s
        self.assertEqual(len(self.slow('loading', 'loading', *['complete'] * 6)), 1)    # 40 s, 5 s of them
        with self.assertRaisesRegex(Failed, 'no answer in 65 s, 65.0 s of them'):
            self.slow(*['loading'] * 20, ends=False)

    def test_wrong(self):
        done = {'ok': True, 'how': 'done', 'sent': 1}
        for what, arguments in {'untrue': (done, False), 'ok': ({**done, 'ok': False}, True), 'the number': ({**done, 'sent': 2}, True),
                                'armed twice': ({**done, 'sent': 2}, True, 2), 'another answer': (done, True, 1, 'refused'),
                                'disarmed too often': ({**done, 'sent': 6}, False, 6, None, 'disarm')}.items():
            with self.subTest(what):
                self.assertEqual(len(self.problems(*arguments)), 1)

    def armed(self, *answers, own=('A',), expected='done'):
        """Judge.arm() against an engine that gives these answers: (what is wrong, what it was asked)"""
        problems, asked, answers = [], [], list(answers)
        station = SimpleNamespace(states=[], changed=threading.Condition())
        run = SimpleNamespace(vehicle=SimpleNamespace(name='px4'), problems=problems, wrong=problems.append,
                              check=lambda right, text: right or problems.append(text), proxy=SimpleNamespace(use=lambda rule: rule))
        judge = Judge(run, station)
        station.fresh = lambda: station.states.append(State(time.monotonic(), any(order.command == ARM for order in judge.orders), 0))

        def ask(name, timeout, system, **arguments):
            asked.append(arguments)
            answer = answers.pop(0)
            if answer['sent']:
                judge.orders.append(Order(time.monotonic(), ARM, (1.0, 0, 0, 0, 0, 0, 0), 1, 0))
            return answer
        run.app = SimpleNamespace(ask=ask)
        judge.arm(own, expected)
        return problems, asked

    def test_agrees_only_to_what_the_vehicle_changes_by_itself(self):
        done = {'ok': True, 'how': 'done', 'sent': 1}
        waits = {'ok': False, 'how': 'not_sent', 'sent': 0, 'to_confirm': ['A: 1 -> 2']}
        self.assertEqual(self.armed(done), ([], [{}]))                                      # an engine that asks nothing
        self.assertEqual(self.armed({**done, 'to_confirm': []}), ([], [{}]))
        self.assertEqual(self.armed(waits, {**done, 'to_confirm': []}), ([], [{}, {'agreed': ['A: 1 -> 2']}]))
        for what, answers, own, times in (('another parameter', [{**waits, 'to_confirm': ['A: 1 -> 2', 'B: 0 -> 1']}], ('A',), 1),
                                          ('nothing may change', [waits], (), 1),
                                          ('not sent, and no change named', [{**waits, 'to_confirm': []}], ('A',), 1),
                                          ('sent before it is agreed to', [{**done, 'to_confirm': ['A: 1 -> 2']}, done], ('A',), 2),
                                          ('not sent although agreed to', [waits, waits], ('A',), 2)):
            with self.subTest(what):
                problems, asked = self.armed(*answers, own=own)
                self.assertTrue(problems)
                self.assertEqual(len(asked), times)

    def test_with_a_bad_link_it_may_be_unknown_and_nothing_else_is_allowed(self):
        unknown = {'ok': False, 'how': 'unknown', 'sent': 1}
        waits = {'ok': False, 'how': 'not_sent', 'sent': 0, 'to_confirm': ['A: 1 -> 2']}
        self.assertEqual(len(self.armed(unknown)[0]), 1)
        self.assertEqual(self.armed(waits, unknown, expected=None), ([], [{}, {'agreed': ['A: 1 -> 2']}]))
        self.assertTrue(self.armed(waits, own=(), expected=None)[0])
        # The check before arming failed. Without a reason it is wrong
        self.assertEqual(self.armed(waits, {**waits, 'why': 'the vehicle is lost'}, expected=None)[0], [])
        self.assertEqual(self.armed({**waits, 'to_confirm': [], 'why': 'the vehicle is lost'}, expected=None)[0], [])
        self.assertEqual(len(self.armed(waits, waits, expected=None)[0]), 1)
        self.assertEqual(len(self.armed(waits, {**unknown, 'to_confirm': ['A: 1 -> 2']}, expected=None)[0]), 1)
        self.assertTrue(self.armed({**unknown, 'sent': 2}, expected=None)[0])

    def down(self, takes, armed):
        """Judge.down() with a vehicle that takes the order to disarm or not: (what was done, what is wrong)"""
        done, problems = [], []
        station = SimpleNamespace(now={'armed': True, 'landed': True}, disarm=lambda: done.append('disarm') or takes, set_mode=done.append,
                                  fresh=lambda: State(time.monotonic(), armed, 0))
        run = SimpleNamespace(vehicle=SimpleNamespace(name='px4'), check=lambda right, text: right or problems.append(text),
                              proxy=SimpleNamespace(use=lambda rule: rule))
        judge = Judge(run, station)
        judge.on_ground = lambda: done.append('on the ground')
        judge.down()
        return done, len(problems)

    def test_lands_when_the_vehicle_does_not_disarm(self):
        self.assertEqual(self.down(True, False), (['disarm'], 0))
        self.assertEqual(self.down(True, True), (['disarm'], 1))
        self.assertEqual(self.down(False, True), (['disarm', MODES['px4']['land'], 'on the ground'], 0))

    def test_the_reason_has_to_be_the_one_of_the_vehicle(self):
        problems = []
        run = SimpleNamespace(vehicle=SimpleNamespace(name='px4'), check=lambda right, text: right or problems.append(text),
                              proxy=SimpleNamespace(use=lambda rule: rule))
        judge = Judge(run, None)
        judge.refused({'result': 'FAILED', 'reasons': ['Arm: Battery 1 low']}, 'FAILED', 'Battery 1')
        self.assertEqual(problems, [])
        for answer in ({'result': 'DENIED', 'reasons': ['Battery 1']}, {'result': 'FAILED', 'reasons': []}, {'result': 'FAILED', 'reasons': ['no']}):
            problems.clear()
            judge.refused(answer, 'FAILED', *(['Battery 1'] if answer['reasons'] else []))
            self.assertEqual(len(problems), 1, answer)

    def test_the_engine_says_why_when_the_vehicle_does_not(self):
        problems = []
        run = SimpleNamespace(vehicle=SimpleNamespace(name='arducopter'), check=lambda right, text: right or problems.append(text),
                              proxy=SimpleNamespace(use=lambda rule: rule))
        judge = Judge(run, None)
        right = {'result': 'FAILED', 'reasons': [], 'why': 'the vehicle is in the air'}
        judge.refused_without_a_word(right, 'FAILED', 'in the air')
        self.assertEqual(problems, [])
        for wrong in ({'result': 'DENIED'}, {'why': ''}, {'why': None}, {'reasons': ['the vehicle is in the air']}):
            problems.clear()
            judge.refused_without_a_word({**right, **wrong}, 'FAILED', 'in the air')
            self.assertEqual(len(problems), 1, wrong)


class ScenariosTest(unittest.TestCase):
    def test_each_one_allows_commands_and_says_what_it_is(self):
        self.assertEqual(len(SCENARIOS), 15)
        for name, function in SCENARIOS.items():
            with self.subTest(name):
                self.assertEqual(function.arguments, ('--allow-commands',))
                self.assertTrue(function.__doc__)

    def test_ci_runs_each_one_once(self):
        workflow = Path(__file__).parents[3] / '.github/workflows/engine.yml'
        runs = re.findall(r'run_commands\.py \./dh-engine (.*?) --vehicle', workflow.read_text(encoding='utf-8'))
        self.assertEqual(sorted(' '.join(runs).split()), sorted(SCENARIOS))


if __name__ == '__main__':
    unittest.main()
