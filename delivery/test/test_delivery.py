#!/usr/bin/env python3
"""Tests of delivery/lua/dh_delivery.lua without an autopilot: the script runs in Lua 5.4 (lupa) against a small imitation of
what ArduPilot gives a script. They check what the script decides, not that ArduPilot does it: that is for the simulator.

  python3 -m pip install lupa
  python3 delivery/test/test_delivery.py
"""
import unittest
from pathlib import Path

from lupa import lua54

SCRIPT = Path(__file__).resolve().parent.parent / 'lua' / 'dh_delivery.lua'

# What ArduPilot gives a script, as far as this one uses it. Heights in metres above the sea, the place in metres north and east
WORLD = r'''
sim = {
    now = 0, texts = {}, servo = {}, done = {}, targets = {},
    params = {},
    id = nil, cmd = 1, arg1 = 0,
    north = 0, east = 0, height = 1020, ground = 1000, has_location = true,
    has_rangefinder = true, range_most = 40, range_says = true,
    roll = 0, pitch = 0, over_ground = {0, 0}, wind = nil, takes_target = true, target = nil,
    place_north = 0, place_east = 0,
}
local function place(north, east, height)
    local l = {north = north, east = east, height = height}
    function l:copy() return place(self.north, self.east, self.height) end
    function l:alt(cm) if cm then self.height = cm / 100 else return self.height * 100 end end
    function l:get_distance(other) return math.sqrt((other.north - self.north) ^ 2 + (other.east - self.east) ^ 2) end
    return l
end
param = {}
function param:add_table(key, prefix, count) sim.table = {key, prefix, count}; return true end
function param:add_param(key, index, name, default)
    if sim.params["DHDL_" .. name] == nil then sim.params["DHDL_" .. name] = default end
    sim.most_index = math.max(sim.most_index or 0, index)
    return true
end
function Parameter(name)
    local p = {name = name}
    function p:get() return sim.params[self.name] end
    assert(sim.params[name] ~= nil, "no parameter " .. name)
    return p
end
function millis() local t = {}; function t:tofloat() return sim.now end; return t end
gcs = {}
function gcs:send_text(severity, text) sim.texts[#sim.texts + 1] = severity .. " " .. text end
ahrs = {}
function ahrs:get_location() if sim.has_location then return place(sim.north, sim.east, sim.height) end end
function ahrs:get_roll() return math.rad(sim.roll) end
function ahrs:get_pitch() return math.rad(sim.pitch) end
function ahrs:groundspeed_vector()
    local v = {}
    function v:length() return math.sqrt(sim.over_ground[1] ^ 2 + sim.over_ground[2] ^ 2) end
    return v
end
function ahrs:wind_estimate()
    if not sim.wind then return nil end
    local w = {}
    function w:x() return sim.wind[1] end
    function w:y() return sim.wind[2] end
    return w
end
rangefinder = {}
function rangefinder:has_orientation(orientation) return sim.has_rangefinder and orientation == 25 end
function rangefinder:status_orient(orientation)
    if not sim.range_says then return 1 end
    return (sim.height - sim.ground > sim.range_most) and 3 or 4
end
function rangefinder:distance_orient(orientation) return math.min(sim.height - sim.ground, sim.range_most) end
SRV_Channels = {}
function SRV_Channels:set_output_pwm(fn, pwm) sim.servo[#sim.servo + 1] = fn * 10000 + pwm end
vehicle = {}
function vehicle:nav_script_time() if sim.id then return sim.id, sim.cmd, sim.arg1, 0, 0, 0 end end
function vehicle:nav_script_time_done(id) sim.done[#sim.done + 1] = id; if id == sim.id then sim.id = nil end end
function vehicle:set_target_location(target)
    if not sim.takes_target then return false end
    assert(target.north == sim.place_north and target.east == sim.place_east, "the target is not above the place")
    sim.target = target.height
    sim.targets[#sim.targets + 1] = target.height
    return true
end
'''

FN = 94
SHUT, OPEN = FN * 10000 + 1100, FN * 10000 + 1900
TICK = 0.2
DOWN_SPEED, UP_SPEED = 1.5, 2.5


class Flight:
    def __init__(self, enable=1, params=None, **changed):
        self.lua = lua54.LuaRuntime(unpack_returned_tuples=True)
        self.lua.execute(WORLD)
        self.sim = self.lua.globals().sim
        self.sim.params['DHDL_ENABLE'] = enable
        for name, value in (params or {}).items():
            self.sim.params['DHDL_' + name] = value
        for name, value in changed.items():
            self.set(name, value)
        self.step, self.period = self.lua.execute(SCRIPT.read_text(encoding='utf-8'))

    def set(self, name, value):
        if isinstance(value, (list, tuple)):
            value = self.lua.table_from(value)
        self.sim[name] = value

    def command(self, arg1=0, cmd=1, id=7):
        """The mission comes to NAV_SCRIPT_TIME where the vehicle is now"""
        self.sim.id, self.sim.cmd, self.sim.arg1 = id, cmd, arg1
        self.sim.place_north, self.sim.place_east = self.sim.north, self.sim.east
        self.sim.target = None

    def seconds(self, seconds, until=None):
        """The vehicle flies to its target as a copter does, and the script runs 5 times a second.
        With `until`: returns whether it came true in that time"""
        for _ in range(round(seconds / TICK)):
            target = self.sim.target
            if target is not None and self.sim.id is not None:
                away = target - self.sim.height
                most = (UP_SPEED if away > 0 else DOWN_SPEED) * TICK
                self.sim.height += max(-most, min(most, away))
            self.sim.now += TICK * 1000
            self.step, self.period = self.step()
            assert self.period == 200, self.period
            for text in self.texts:
                assert len(text) - 2 <= 50 or 'error:' in text, text     # a STATUSTEXT has 50 characters
            if until and until():
                return True
        return until is None

    def _list(self, name):
        return [self.sim[name][i] for i in range(1, len(self.sim[name]) + 1)]

    texts = property(lambda self: self._list('texts'))
    servo = property(lambda self: self._list('servo'))
    done = property(lambda self: self._list('done'))
    targets = property(lambda self: self._list('targets'))

    def said(self, words):
        return [text for text in self.texts if words in text]

    @property
    def above_ground(self):
        return self.sim.height - self.sim.ground


class DeliveryTest(unittest.TestCase):
    def delivered(self, flight, opens=1, done=1):
        """Runs until the command is done. Returns the height above the ground at which the servo opened last, or None"""
        opened = []

        def watch():
            if flight.servo.count(OPEN) == opens and not opened:
                opened.append(flight.above_ground)
            return len(flight.done) == done
        self.assertTrue(flight.seconds(200, watch), flight.texts)
        return opened[0] if opened else None

    def at_the_height(self, flight, height):
        self.assertTrue(flight.seconds(60, lambda: abs(flight.above_ground - height) <= 0.3), flight.texts)

    def test_down_to_the_height_above_the_ground_release_and_back_up(self):
        flight = Flight()
        flight.seconds(1)
        self.assertEqual(flight.servo, [SHUT])                  # switched on: the servo holds
        flight.command(arg1=4)
        at = self.delivered(flight)
        self.assertAlmostEqual(at, 4, delta=0.31)
        self.assertEqual(flight.servo, [SHUT, OPEN, SHUT])
        self.assertEqual(flight.done, [7])
        self.assertAlmostEqual(flight.above_ground, 20, delta=1)
        self.assertEqual(len(flight.said('down to 4.0 m above the ground')), 1)
        self.assertEqual(len(flight.said('released')), 1)
        self.assertEqual(len(flight.said('back up, the mission goes on')), 1)
        self.assertEqual(flight.said('refused'), [])

    def test_the_servo_opens_only_after_it_has_settled_and_stays_open_for_the_seconds_that_are_set(self):
        flight = Flight(params={'OPEN_S': 3, 'SETTLE_S': 4})
        flight.command(arg1=4)
        self.at_the_height(flight, 4)
        arrived = flight.sim.now
        self.assertTrue(flight.seconds(60, lambda: OPEN in flight.servo))
        opened = flight.sim.now
        self.assertAlmostEqual((opened - arrived) / 1000, 4, delta=0.5)
        self.assertTrue(flight.seconds(60, lambda: flight.servo[-1] == SHUT))
        self.assertAlmostEqual((flight.sim.now - opened) / 1000, 3, delta=0.3)

    def test_without_a_height_in_the_mission_the_one_of_the_parameter_counts(self):
        flight = Flight(params={'ALT': 6})
        flight.command(arg1=0)
        self.assertAlmostEqual(self.delivered(flight), 6, delta=0.31)

    def test_above_the_range_of_the_rangefinder_it_descends_until_it_sees_the_ground(self):
        flight = Flight(range_most=10)                          # 20 m above the ground
        flight.command(arg1=3)
        self.assertAlmostEqual(self.delivered(flight), 3, delta=0.31)

    def test_it_never_descends_more_than_is_set_and_refuses_when_the_ground_is_not_there(self):
        for range_most, why in ((10, 'the ground is never seen'), (100, 'the ground is seen, but too far below')):
            with self.subTest(why=why):
                flight = Flight(params={'MAX_DN': 15}, height=1050, range_most=range_most)      # 50 m above the ground
                flight.command(arg1=3)
                lowest = []
                self.assertTrue(flight.seconds(200, lambda: lowest.append(flight.sim.height) or bool(flight.done)))
                self.assertGreaterEqual(min(lowest), 1050 - 15 - 0.01)
                self.assertGreaterEqual(min(flight.targets), 1050 - 15 - 0.01)     # and it is never sent below that
                self.assertEqual(flight.servo, [SHUT])
                self.assertEqual(len(flight.said('refused: no ground 15 m below')), 1)
                self.assertEqual(len(flight.said('the load is still on board')), 1)
                self.assertAlmostEqual(flight.sim.height, 1050, delta=1)

    def test_what_keeps_it_from_releasing_is_said_and_it_climbs_back_with_the_load(self):
        for change, words in (
                ({'north': 3}, '3.0 m from the place'),
                ({'roll': 14}, 'tilted 14 deg'),
                ({'pitch': -12}, 'tilted 12 deg'),
                ({'over_ground': [0.6, 0.6]}, 'moving 0.8 m/s'),
                ({'wind': [9, 0]}, 'wind 9.0 m/s'),
        ):
            with self.subTest(words=words):
                flight = Flight(params={'WIND': 8})
                flight.command(arg1=4)
                self.at_the_height(flight, 4)
                for name, value in change.items():              # as it arrives: pushed away, tilted, moving, a gust
                    flight.set(name, value)
                began = flight.sim.now
                self.assertTrue(flight.seconds(60, lambda: bool(flight.said('refused'))))
                self.assertAlmostEqual((flight.sim.now - began) / 1000, 10, delta=0.6)      # DHDL_WAIT_S
                self.assertEqual(len(flight.said('refused: ' + words)), 1)
                self.assertTrue(flight.seconds(60, lambda: bool(flight.done)))
                self.assertEqual(flight.servo, [SHUT])
                self.assertAlmostEqual(flight.above_ground, 20, delta=1)

    def test_a_gust_that_passes_only_delays_it(self):
        flight = Flight()
        flight.command(arg1=4)
        self.at_the_height(flight, 4)
        flight.set('roll', 20)
        flight.seconds(5)
        self.assertEqual(flight.servo, [SHUT])
        flight.set('roll', 2)
        flight.seconds(1.4)
        self.assertEqual(flight.servo, [SHUT])                  # 2 s in a row first
        flight.seconds(1)
        self.assertEqual(flight.servo, [SHUT, OPEN])

    def test_the_wind_is_not_checked_unless_a_limit_is_set(self):
        flight = Flight(wind=[20, 0])
        flight.command(arg1=4)
        self.assertIsNotNone(self.delivered(flight))

    def test_without_a_rangefinder_that_looks_down_it_refuses_at_once_and_does_not_descend(self):
        flight = Flight(has_rangefinder=False)
        flight.command(arg1=4)
        flight.seconds(1)
        self.assertEqual(flight.done, [7])
        self.assertEqual(flight.targets, [])
        self.assertEqual(len(flight.said('refused: no rangefinder that looks down')), 1)

    def test_a_rangefinder_that_stops_talking_on_the_way_down_ends_the_descent(self):
        flight = Flight()
        flight.command(arg1=4)
        flight.seconds(5)
        flight.set('range_says', False)
        self.assertTrue(flight.seconds(4, lambda: bool(flight.said('refused: the rangefinder says nothing'))))
        self.assertTrue(flight.seconds(60, lambda: bool(flight.done)))
        self.assertEqual(flight.servo, [SHUT])
        self.assertAlmostEqual(flight.above_ground, 20, delta=1)

    def test_when_the_pilot_or_a_failsafe_takes_over_the_servo_is_shut_and_it_says_whether_it_had_opened(self):
        for after_open, words in ((False, 'interrupted, the servo has not opened'), (True, 'interrupted after the servo had opened')):
            with self.subTest(after_open=after_open):
                flight = Flight(params={'OPEN_S': 5})
                flight.command(arg1=4)
                if after_open:
                    self.assertTrue(flight.seconds(60, lambda: OPEN in flight.servo))
                else:
                    flight.seconds(5)
                flight.set('id', None)                          # RTL, Loiter, or the timeout of the mission item
                targets = len(flight.targets)
                flight.seconds(1)
                self.assertEqual(flight.servo[-1], SHUT)
                self.assertEqual(len(flight.said(words)), 1)
                flight.seconds(20)
                self.assertEqual(len(flight.targets), targets)  # nothing more is ordered
                self.assertEqual(flight.done, [])

    def test_a_command_for_another_script_is_left_alone(self):
        flight = Flight()
        flight.command(arg1=4, cmd=2)
        flight.seconds(10)
        self.assertEqual((flight.targets, flight.done, flight.servo), ([], [], [SHUT]))

    def test_switched_off_it_does_nothing_at_all(self):
        flight = Flight(enable=0)
        flight.command(arg1=4)
        flight.seconds(10)
        self.assertEqual((flight.targets, flight.done, flight.servo), ([], [], []))

    def test_two_deliveries_in_one_mission(self):
        flight = Flight()
        flight.command(arg1=4, id=7)
        self.assertIsNotNone(self.delivered(flight))
        flight.set('ground', 1010)                              # the second place lies higher
        flight.command(arg1=3, id=8)
        self.assertAlmostEqual(self.delivered(flight, opens=2, done=2), 3, delta=0.31)
        self.assertEqual(flight.done, [7, 8])
        self.assertEqual(flight.servo, [SHUT, OPEN, SHUT, OPEN, SHUT])

    def test_a_refused_command_is_not_begun_again(self):
        flight = Flight(has_rangefinder=False)
        flight.lua.execute('function vehicle:nav_script_time_done(id) sim.done[#sim.done + 1] = id end')   # the mission is slow to go on
        flight.command(arg1=4)
        flight.seconds(5)
        self.assertEqual(flight.done, [7])
        self.assertEqual(len(flight.said('refused')), 1)

    def test_all_of_it_has_a_time_and_after_that_it_climbs_back_with_the_load(self):
        flight = Flight(params={'TIME_S': 8})                   # the way down alone takes 11 s
        flight.command(arg1=4)
        self.assertTrue(flight.seconds(60, lambda: bool(flight.done)))
        self.assertEqual(len(flight.said('refused: more than 8 s')), 1)
        self.assertEqual(flight.servo, [SHUT])
        self.assertAlmostEqual(flight.above_ground, 20, delta=1)

    def test_a_vehicle_that_does_not_take_the_target_is_not_waited_for(self):
        flight = Flight(takes_target=False)
        flight.command(arg1=4)
        flight.seconds(2)
        self.assertEqual(flight.done, [7])
        self.assertEqual(flight.servo, [SHUT])
        self.assertEqual(len(flight.said('refused: the descent was not taken')), 1)
        self.assertEqual(len(flight.said('the climb back was not taken')), 1)

    def test_a_climb_back_that_does_not_end_is_given_up_after_a_minute(self):
        flight = Flight(has_rangefinder=True, params={'TIME_S': 3})
        flight.command(arg1=4)
        flight.seconds(4)                                       # refused, climbing
        self.assertEqual(len(flight.said('refused')), 1)
        flight.set('target', None)                              # and the vehicle does not climb
        began = flight.sim.now
        self.assertTrue(flight.seconds(90, lambda: (flight.sim.__setitem__('target', None), bool(flight.done))[1]))
        self.assertAlmostEqual((flight.sim.now - began) / 1000, 60, delta=1)
        self.assertEqual(len(flight.said('not back up after 60 s')), 1)

    def test_without_a_position_it_refuses(self):
        flight = Flight(has_location=False)
        flight.command(arg1=4)
        flight.seconds(1)
        self.assertEqual(flight.done, [7])
        self.assertEqual(len(flight.said('refused: no position')), 1)

    def test_an_error_in_the_script_is_said_the_servo_is_shut_and_it_goes_on(self):
        flight = Flight(params={'OPEN_S': 30})
        flight.command(arg1=4)
        self.assertTrue(flight.seconds(60, lambda: OPEN in flight.servo))
        flight.lua.execute('real = rangefinder.status_orient; rangefinder.status_orient = function() error("broken") end')
        flight.sim.now += 200
        flight.step, period = flight.step()
        self.assertEqual(period, 5000)
        self.assertEqual(flight.servo[-1], SHUT)
        self.assertEqual(len(flight.said('error:')), 1)
        flight.lua.execute('rangefinder.status_orient = real')
        flight.sim.now += 5000
        flight.step, period = flight.step()
        self.assertEqual(period, 200)

    def test_the_table_of_parameters_has_room_for_all_of_them_and_its_own_key(self):
        flight = Flight()
        self.assertEqual(flight.sim.table[3], flight.sim.most_index)
        self.assertEqual(flight.sim.table[1], 92)               # 91 is the energy guard


if __name__ == '__main__':
    unittest.main()
