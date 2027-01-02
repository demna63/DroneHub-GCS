"""python3 -m unittest discover tools/sitl: the checks of a flight must fail when the app or the vehicle is wrong"""
import math
import threading
import unittest
from collections import Counter
from types import SimpleNamespace

from pymavlink.dialects.v20 import ardupilotmega as mavlink

import flight
from proxy import Loss, key_of
from run import check_sent
from vehicles import HOME, ArduCopter, PX4

NOW = {'armed': True, 'landed': False, 'navigates': True, 'mode': ['rtl'], 'altitude': 10.0, 'position': HOME[:2]}
STATE = {'ok': True, 'armed': True, 'mode': ['rtl'], 'altitude': '10.2 m', 'lat': HOME[0], 'lon': HOME[1], 'link_lost': False,
         'status': 'flying', 'messages': []}
MISSION = [{'command': 'MAV_CMD_NAV_TAKEOFF'}, {'command': 'MAV_CMD_NAV_WAYPOINT', 'lat': 42.661, 'lon': 44.64}]


def watcher(reached=(), was_armed=False, texts=(), modes=(), **now):
    return SimpleNamespace(now={**NOW, **now}, reached=list(reached), was_armed=was_armed, armed_at=0, highest=10.0, error=None, texts=list(texts), step_texts=0, modes=list(modes),
                           changed=threading.Condition())


class App:
    def __init__(self, status_menu=(), **state):
        self.answers = {'state': {**STATE, **state}, 'status_menu': {'shown': list(status_menu)}, 'close_messages': {},
                        'act': {'ok': True, 'offered': True, 'message': ''}}

    def ask(self, command, **_):
        return self.answers[command]


class FlightTest(unittest.TestCase):
    def setUp(self):
        self.agrees, flight.APP_AGREES = flight.APP_AGREES, 0

    def tearDown(self):
        flight.APP_AGREES = self.agrees

    def assertWrong(self, text, problems):
        self.assertTrue(any(text in p for p in problems), problems)

    def test_the_user_can_read_it(self):
        step = {'told': 'Mode change to Auto failed'}
        for app, state in ((App(status_menu=['Mode change to Auto failed: x']), STATE), (App(), {**STATE, 'messages': ['Mode change to Auto failed']})):
            self.assertEqual(flight.untold(app, step, state), [])
        self.assertWrong('not told', flight.untold(App(), step, STATE))
        self.assertEqual(flight.untold(App(), {}, STATE), [])

    def test_what_is_said_of_the_links(self):
        state = {**STATE, 'link_warnings': ['deaf'], 'ways': ['a', 'b']}
        self.assertEqual(flight.links_shown(state), [])
        self.assertEqual(flight.links_shown(state, warning='de.f', ways=['a', 'b']), [])
        self.assertEqual(flight.links_shown({**state, 'link_warnings': []}, warning=''), [])
        self.assertWrong("is 'deaf', not ''", flight.links_shown(state, warning=''))
        self.assertWrong('does not say', flight.links_shown(STATE, warning=''))
        self.assertWrong('the ways', flight.links_shown(state, ways=['b', 'a']))
        self.assertWrong('the warning about the link', flight.app_agrees(App(link_warnings=[]), watcher(), warning='deaf')[1])

    def test_an_app_that_did_not_hang_long_enough(self):
        class Hangs(App):
            def ask(self, command, **_):
                return {'ok': True} if command == 'hang' else super().ask(command)
        step = {'do': 'hang_app', 'seconds': 9, 'vehicle': {'mode': 'rtl'}, 'within': 1}
        self.assertEqual(flight.fly(Hangs(), step, watcher(), ArduCopter, [], False)[1], [])
        self.assertWrong('proves nothing', flight.fly(Hangs(), {**step, 'seconds': 0}, watcher(), ArduCopter, [], False)[1])

    def test_the_vehicle(self):
        def missing(wanted, numbering=0, **more):
            return flight.unfulfilled(wanted, watcher(**more), HOME[:2], numbering)
        right = {'armed': True, 'landed': False, 'mode': 'rtl', 'altitude': [9.5, 1], 'home': 1, 'near': [*HOME[:2], 1]}
        self.assertEqual(missing(right), [])
        self.assertWrong('armed is False', missing(right, armed=False))
        self.assertWrong('landed is True', missing(right, landed=True))
        self.assertWrong('not rtl', missing(right, mode=['land']))
        for altitude in (3.05, 32.8, math.nan):
            self.assertWrong('the altitude is', missing({'altitude': [10, 1]}, altitude=altitude))
        self.assertWrong('m from home', missing(right, position=(42.6601, 44.64)))
        self.assertWrong('m from near', missing(right, position=(42.6601, 44.64)))
        reached = [(1, None, 10, 5), (2, None, 10, 9)]
        self.assertEqual(missing({'reached': [0, 1]}, -1, reached=reached), [])
        self.assertWrong('reached are the items', missing({'reached': [0, 1]}, 0, reached=reached))
        self.assertWrong('reached are the items', missing({'reached': [0, 1]}, -1, reached=reached[:1]))

    def test_nothing_is_known_yet(self):
        empty = watcher()
        empty.now = {}
        wanted = {'armed': False, 'mode': 'rtl', 'altitude': [0, 1], 'home': 5}
        self.assertEqual(len(flight.unfulfilled(wanted, empty, HOME[:2], 0)), 4)

    def test_waiting_ends(self):
        self.assertEqual(flight.wait({'vehicle': {'armed': True}, 'within': 1, 'steady': 0.2}, watcher(), HOME[:2]), [])
        self.assertWrong('after 0.2 s armed is True', flight.wait({'vehicle': {'armed': False}, 'within': 0.2}, watcher(), HOME[:2]))
        self.assertWrong('not steady', flight.wait({'vehicle': {'armed': True}, 'within': 0.2, 'steady': 9}, watcher(), HOME[:2]))
        dead = watcher()
        dead.error = OSError('gone')
        self.assertWrong('cannot read', flight.wait({'vehicle': {'armed': True}, 'within': 1}, dead, HOME[:2]))

    def test_who_has_turned_it_around(self):
        """It returns: because the link is gone, or because somebody has told it to?"""
        wanted = {'mode': 'rtl', 'says': '^GCS Failsafe'}
        self.assertEqual(flight.unfulfilled(wanted, watcher(texts=['GCS Failsafe - RTL']), HOME[:2], 0), [])
        self.assertWrong('has not said', flight.unfulfilled(wanted, watcher(texts=['Battery Failsafe']), HOME[:2], 0))
        earlier = watcher(texts=['GCS Failsafe - RTL'])
        earlier.step_texts = 1
        self.assertWrong('has not said', flight.unfulfilled(wanted, earlier, HOME[:2], 0))
        step = {'vehicle': wanted, 'not_before': 4}
        self.assertEqual(flight.too_early(step, watcher(modes=[(['goto'], 90), (['rtl'], 104.2)]), 100), [])
        self.assertWrong('came after', flight.too_early(step, watcher(modes=[(['rtl'], 101.0)]), 100))
        self.assertWrong('came after', flight.too_early(step, watcher(modes=[(['rtl'], 90)]), 100))     # it did already

    def test_the_app_shows_another_state(self):
        self.assertEqual(flight.disagreement(STATE, NOW), [])
        for wrong, text in (({'armed': False}, 'armed is True'), ({'mode': ['land']}, 'mode is'), ({'status': 'armed'}, 'status'),
                            ({'altitude': '12.5 m'}, 'altitude'), ({'altitude': '–'}, 'altitude'), ({'lat': 42.661}, 'position'),
                            ({'link_lost': True}, 'link_lost'), ({'status': 'commLost'}, 'link_lost')):
            self.assertWrong(text, flight.disagreement({**STATE, **wrong}, NOW))
        self.assertWrong('refused', flight.disagreement({'ok': False, 'error': 'gone'}, NOW))

    def test_the_link_is_cut(self):
        lost = {**STATE, 'link_lost': True, 'status': 'commLost', 'mode': ['goto']}
        self.assertEqual(flight.disagreement(lost, NOW, True), [])
        self.assertWrong('link_lost', flight.disagreement(STATE, NOW, True))

    def test_the_unit(self):
        """What the app did: the number in feet, and an m behind it"""
        self.assertEqual(flight.disagreement({**STATE, 'altitude': '32.8 ft'}, NOW, units='imperial'), [])
        for text, units in (('32.8 m', 'metric'), ('32.8 m', 'imperial'), ('32.8 ft', 'metric'), ('10.0 m', 'imperial'), ('32.8', 'imperial')):
            self.assertWrong('altitude', flight.disagreement({**STATE, 'altitude': text}, NOW, units=units))

    def test_refused(self):
        step = {'reason': 'Battery', 'within': 0.3, 'steady': 0}

        def refusal(app, offered=True, **more):
            return flight.refusal(app, step, {'offered': offered}, watcher(**more))
        self.assertEqual(refusal(App(messages=['Arm: Battery 1'])), [])
        self.assertEqual(refusal(App(status_menu=['Battery low']), False), [])
        self.assertWrong('not told', refusal(App(messages=['failed'])))
        self.assertWrong('not told', refusal(App(messages=['Battery']), False))
        self.assertWrong('was armed', refusal(App(messages=['Battery']), was_armed=True))

    def test_a_waypoint_is_reported_too_early(self):
        step = {'reached_within': 3, 'reached_every': 30, 'reached_altitude': [10, 1.5]}

        def places(*reached):
            return flight.places(step, watcher(reached), MISSION, -1)
        there = (42.66101, 44.64)
        self.assertEqual(places((1, HOME[:2], 3, 20), (2, there, 8.6, 45)), [])      # the takeoff is no waypoint
        for altitude in (3, 8.4, 11.6, 15, math.nan):
            self.assertWrong('item 1 was reached at a height', places((2, there, altitude, 20)))
        self.assertWrong('item 1 was reported', places((2, HOME[:2], 10, 20)))
        self.assertWrong('item 0 was reached 31 s', places((1, HOME[:2], 10, 31), (2, there, 10, 45)))
        self.assertWrong('item 1 was reached 40 s', places((1, HOME[:2], 10, 20), (2, there, 10, 60)))

    def test_the_order_of_the_items(self):
        for reached in ([2, 1], [2], [1, 3, 2], [1, 2, 3]):
            found = watcher([(seq, None, 10, seq) for seq in reached])
            self.assertWrong('reached are the items', flight.unfulfilled({'reached': [0, 1]}, found, HOME[:2], -1))

    def test_a_step(self):
        step = {'do': 'act', 'action': 'land', 'vehicle': {'armed': True}, 'within': 0.1}

        def problems(app, **more):
            return flight.fly(app, {**step, **more}, watcher(), PX4, MISSION, False)[1]
        self.assertEqual(problems(App()), [])
        self.assertWrong('the user reads', problems(App(messages=['failed'])))
        self.assertEqual(problems(App(messages=['lost']), message='lost'), [])
        self.assertWrong('the user reads', problems(App(messages=['lost', 'failed']), message='lost'))
        self.assertWrong('does not read', problems(App(), message='lost'))
        self.assertWrong('m high', problems(App(), highest=9))
        self.assertWrong('offered is True', problems(App(), offered=False))
        self.assertWrong('on the slider', problems(App(), altitude=10))
        self.assertWrong('status', problems(App(), status='readyToFly'))

    def test_a_mode_that_no_heartbeat_has_shown(self):
        step = {'changes_mode': 'land'}
        self.assertEqual(flight.not_changed(step, watcher(modes=[(['hold'], 1), (['land'], 5), (['hold'], 9)]), 4), [])
        for modes in ([], [(['land'], 3)], [(['rtl'], 5)]):          # none, from before the step, another one
            self.assertWrong('no heartbeat has said', flight.not_changed(step, watcher(modes=modes), 4))
        self.assertEqual(flight.not_changed({}, watcher(), 4), [])

    def test_the_user_agrees_only_to_what_the_step_names(self):
        step = {'do': 'act', 'action': 'arm', 'vehicle': {'armed': True}, 'within': 0.1, 'agrees': ['A: 1 -> 2']}
        for answer, wrong in (({'ok': True, 'lines': ['A: 1 -> 2']}, None), ({'ok': False, 'error': 'other changes: A: 1 -> 2; B: 1 -> 2'}, 'B: 1 -> 2')):
            app = App()
            app.answers['agree'] = answer
            problems = flight.fly(app, step, watcher(), PX4, MISSION, False)[1]
            self.assertWrong(wrong, problems) if wrong else self.assertEqual(problems, [])

    def test_a_command_that_nobody_asked_for(self):
        loss = Loss()
        command = mavlink.MAVLink_command_long_message(1, 1, mavlink.MAV_CMD_COMPONENT_ARM_DISARM, 0, 1, 0, 0, 0, 0, 0, 0)
        loss.seen = Counter({key_of(command): 1})
        self.assertEqual(check_sent({'do': 'act'}, loss), [])
        for step in ({'do': 'act', 'offered': False}, {'do': 'wait'}, {'do': 'connect'}, {'do': 'restore_link'}):
            self.assertWrong('ARM_DISARM', check_sent(step, loss))

    def test_modes(self):
        self.assertEqual(ArduCopter.mode_of(6), ['rtl'])
        self.assertEqual(ArduCopter.mode_of(0), [])
        self.assertEqual(PX4.mode_of(4 << 16 | 5 << 24), ['rtl'])
        self.assertEqual(PX4.mode_of(3 << 16), [])


if __name__ == '__main__':
    unittest.main()
