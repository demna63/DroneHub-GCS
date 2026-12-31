#!/usr/bin/env python3
"""Tests of delivery/lua/dh_energy_guard.lua without an autopilot: the script runs in Lua 5.4 (lupa) against a small imitation of
what ArduPilot gives a script. They check what the script decides, not that ArduPilot does it: that is for the simulator.

  python3 -m pip install lupa
  python3 delivery/test/test_energy_guard.py
"""
import unittest
from pathlib import Path

from lupa import lua54

SCRIPT = Path(__file__).resolve().parent.parent / 'lua' / 'dh_energy_guard.lua'

# What ArduPilot gives a script, as far as this one uses it. Distances in metres north and east of home
WORLD = r'''
sim = {
    now = 0, texts = {}, orders = {},
    params = {DHEG_MORE = 0, WP_SPD = 10, WP_SPD_UP = 2.5, WP_SPD_DN = 1.5, RTL_SPEED_MS = 0, RTL_ALT_M = 30, LAND_SPD_MS = 0.5, LAND_ALT_LOW_M = 10},
    armed = true, flying = true, mode = 3, takes_mode = true,
    capacity = 10000, consumed = 0, amps = 20,
    north = 3000, east = 0, height = 50, has_location = true, rally = {}, wind = nil, over_ground = {0, 0},
}
local function place(north, east, above_home)
    local l = {north = north, east = east, above_home = above_home or 0}
    function l:copy() return place(self.north, self.east, self.above_home) end
    function l:offset(north, east) self.north = self.north + north; self.east = self.east + east end
    function l:change_alt_frame(frame) return frame == 1 end
    function l:alt() return self.above_home * 100 end
    function l:get_distance(other) return math.sqrt((other.north - self.north) ^ 2 + (other.east - self.east) ^ 2) end
    function l:get_bearing(other) return math.atan(other.east - self.east, other.north - self.north) end
    return l
end
param = {}
function param:add_table(key, prefix, count) sim.table = {key, prefix, count}; return true end
function param:add_param(key, index, name, default)
    if sim.params["DHEG_" .. name] == nil then sim.params["DHEG_" .. name] = default end
    return true
end
function Parameter(name)
    local p = {name = name}
    function p:init(other) if sim.params[other] == nil then return false end; self.name = other; return true end
    function p:get() return sim.params[self.name] end
    if name then assert(sim.params[name] ~= nil, "no parameter " .. name) end
    return p
end
function millis() local t = {}; function t:tofloat() return sim.now end; return t end
gcs = {}
function gcs:send_text(severity, text) sim.texts[#sim.texts + 1] = severity .. " " .. text end
ahrs = {}
function ahrs:get_home() return place(0, 0) end
function ahrs:home_is_set() return true end
function ahrs:get_location() if sim.has_location then return place(sim.north, sim.east) end end
function ahrs:get_relative_position_D_home() return -sim.height end
function ahrs:groundspeed_vector()
    local v = {}
    function v:x() return sim.over_ground[1] end
    function v:y() return sim.over_ground[2] end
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
rally = {}
function rally:get_rally_location(index) local r = sim.rally[index + 1]; if r then return place(r[1], r[2], r[3]) end end
battery = {}
function battery:pack_capacity_mah(instance) return sim.capacity end
function battery:consumed_mah(instance) return sim.consumed end
function battery:current_amps(instance) return sim.amps end
arming = {}
function arming:is_armed() return sim.armed end
vehicle = {}
function vehicle:get_likely_flying() return sim.flying end
function vehicle:get_mode() return sim.mode end
function vehicle:set_mode(mode)
    sim.orders[#sim.orders + 1] = mode
    if sim.takes_mode then sim.mode = mode end
    return sim.takes_mode
end
'''

AUTO, GUIDED, LOITER, RTL = 3, 4, 5, 6
# At 3000 m and 50 m up, with the speeds above: 300 s + 26.7 s down to 10 m + 20 s to the ground = 346.7 s, at 20 A 1926 mAh.
# The reserve is 2500 mAh, so RTL is ordered when less than 4426 mAh are left, and the warning begins below 5426
ENOUGH, WARNS, SHORT = 4000, 4700, 5700     # consumed


class Flight:
    def __init__(self, enable=1, params=None, **changed):
        self.lua = lua54.LuaRuntime(unpack_returned_tuples=True)
        self.lua.execute(WORLD)
        self.sim = self.lua.globals().sim
        self.sim.params['DHEG_ENABLE'] = enable
        for name, value in (params or {}).items():      # of the vehicle, before the script looks for them. None: it has none
            self.sim.params[name] = value
        for name, value in changed.items():
            self.set(name, value)
        self.step, self.period = self.lua.execute(SCRIPT.read_text(encoding='utf-8'))

    def set(self, name, value):
        if isinstance(value, (list, tuple)):
            value = self.lua.table_from([self.lua.table_from(v) if isinstance(v, (list, tuple)) else v for v in value])
        self.sim[name] = value

    def seconds(self, count):
        for _ in range(count):
            self.sim.now += 1000
            self.step, self.period = self.step()
            assert self.period == 1000, self.period
            for text in self.texts:
                # A STATUSTEXT has 50 characters: the vehicle cuts what is longer, and the numbers at its end were lost in SITL
                assert len(text) - 2 <= 50 or 'error:' in text, text

    @property
    def texts(self):
        return [self.sim.texts[i] for i in range(1, len(self.sim.texts) + 1)]

    @property
    def orders(self):
        return [self.sim.orders[i] for i in range(1, len(self.sim.orders) + 1)]

    def said(self, words):
        return [text for text in self.texts if words in text]


class EnergyGuardTest(unittest.TestCase):
    def test_enough_for_the_way_back_and_the_reserve_orders_nothing(self):
        flight = Flight(consumed=ENOUGH)
        flight.seconds(120)
        self.assertEqual(flight.orders, [])
        self.assertEqual(flight.texts, ['6 DHEG: loaded', '4 DHEG: no wind estimate, the headwind counts as 0'])

    def test_it_warns_before_it_orders_and_not_every_second(self):
        flight = Flight(consumed=WARNS)
        flight.seconds(65)
        self.assertEqual(flight.orders, [])
        self.assertEqual(len(flight.said('soon back')), 3)          # at once, after 30 s and after 60 s
        self.assertIn('back 3000 m, 347 s, 1926 mAh', flight.said('soon back')[0])
        self.assertEqual(len(flight.said('left 5300, reserve 2500 mAh, headwind 0.0')), 3)

    def test_rtl_when_the_way_back_and_the_reserve_are_no_longer_covered_after_three_checks(self):
        flight = Flight(consumed=SHORT)
        flight.seconds(2)
        self.assertEqual(flight.orders, [])
        flight.seconds(1)
        self.assertEqual(flight.orders, [RTL])
        self.assertEqual(len(flight.said('2 DHEG: RTL: back 3000 m')), 1)
        flight.seconds(60)
        self.assertEqual(flight.orders, [RTL])                      # once

    def test_one_bad_reading_orders_nothing(self):
        flight = Flight(consumed=ENOUGH)
        flight.seconds(5)
        flight.set('consumed', SHORT)
        flight.seconds(2)
        flight.set('consumed', ENOUGH)
        flight.seconds(5)
        self.assertEqual(flight.orders, [])

    def test_a_headwind_on_the_way_back_takes_more(self):
        # Home is to the south. Wind that goes north is against the way back: 5 m/s at 10 m/s make it half as much again
        flight = Flight(consumed=WARNS, wind=[5, 0])
        flight.seconds(5)
        self.assertEqual(flight.orders, [RTL])
        self.assertIn('2889 mAh', flight.said('RTL:')[0])
        self.assertEqual(len(flight.said('headwind 5.0')), 1)
        for wind in ([-5, 0], [0, 5], None):                        # in the back, from the side, not known: as without wind
            with self.subTest(wind=wind):
                other = Flight(consumed=WARNS, wind=wind)
                other.seconds(5)
                self.assertEqual(other.orders, [])
                self.assertIn('1926 mAh', other.said('soon back')[0])

    def test_the_way_back_is_where_rtl_goes_home_or_a_rally_point_within_its_limit(self):
        # Found in SITL by the review of #281: the script counted 720 m to a rally point, RTL went home, 1727 m, and 0.6 % were left
        near, far = [[9000, 0], [3000, 400]], [[9000, 0]]
        for rally, params, orders, why in (
                (near, {'RALLY_LIMIT_KM': 0.5}, [], '400 m to the second one, within the limit'),
                (near, {'RALLY_LIMIT_KM': 0}, [], 'no limit'),
                (near, {'RALLY_LIMIT_KM': 0.3}, [RTL], '400 m is farther than the limit: RTL goes home, 3000 m'),
                (near, {}, [RTL], 'the limit of a copter is 0.3 km unless it is set'),
                (far, {'RALLY_LIMIT_KM': 0}, [RTL], 'home is nearer than the rally point'),
        ):
            with self.subTest(why=why):
                flight = Flight(consumed=SHORT, rally=rally, params=params)
                flight.seconds(10)
                self.assertEqual(flight.orders, orders)

    def test_without_home_as_a_place_to_land_rtl_goes_to_the_rally_point_also_when_home_is_nearer(self):
        # Home is 300 m away, the only rally point 3000 m: with RALLY_INCL_HOME 0 the way back is the long one
        for incl_home, orders in ((1, []), (0, [RTL])):
            with self.subTest(incl_home=incl_home):
                flight = Flight(consumed=SHORT, north=300, rally=[[3300, 0]], params={'RALLY_LIMIT_KM': 0, 'RALLY_INCL_HOME': incl_home})
                flight.seconds(10)
                self.assertEqual(flight.orders, orders)

    def test_the_height_of_a_rally_point_and_the_ground_below_it_count(self):
        # 400 m to a rally point, the vehicle 50 m up. As home it would be 40 s + 26.7 s + 20 s = 86.7 s, 481 mAh
        flat = Flight(consumed=WARNS + 1500, rally=[[3000, 400]], params={'RALLY_LIMIT_KM': 0})
        flat.seconds(1)
        self.assertIn('back 400 m, 87 s, 481 mAh', flat.said('soon back')[0])
        # The point is flown to at 200 m above home: 150 m up at 2.5 m/s are 60 s, and 100 s more down at 1.5 m/s
        high = Flight(consumed=WARNS + 800, rally=[[3000, 400, 200]], params={'RALLY_LIMIT_KM': 0})
        high.seconds(1)
        self.assertIn('back 400 m, 247 s, 1370 mAh', high.said('soon back')[0])
        # The ground there is 300 m below home: 200 s more down
        low = Flight(consumed=WARNS + 400, rally=[[3000, 400]], params={'RALLY_LIMIT_KM': 0, 'DHEG_RALLY_DN': 300})
        low.seconds(1)
        self.assertIn('back 400 m, 287 s, 1593 mAh', low.said('soon back')[0])

    def test_a_refused_rtl_is_said_at_once_also_just_after_a_warning(self):
        flight = Flight(consumed=WARNS, takes_mode=False)
        flight.seconds(2)
        self.assertEqual(len(flight.said('soon back')), 1)
        flight.set('consumed', SHORT)
        flight.seconds(5)
        self.assertEqual(len(flight.said('RTL refused')), 1)

    def test_a_current_that_is_not_a_number_does_not_stay_in_the_average(self):
        flight = Flight(consumed=SHORT)
        flight.set('amps', float('nan'))
        flight.seconds(3)
        self.assertEqual(flight.orders, [])
        flight.set('amps', 20)
        flight.seconds(3)
        self.assertEqual(flight.orders, [RTL])
        self.assertIn('1926 mAh', flight.said('RTL:')[0])

    def test_only_when_the_vehicle_flies_by_itself(self):
        for mode, orders in ((AUTO, [RTL]), (GUIDED, [RTL]), (LOITER, []), (RTL, [])):
            with self.subTest(mode=mode):
                flight = Flight(consumed=SHORT, mode=mode)
                flight.seconds(10)
                self.assertEqual(flight.orders, orders)

    def test_when_the_pilot_takes_another_mode_after_its_rtl_it_does_nothing_more(self):
        flight = Flight(consumed=SHORT)
        flight.seconds(5)
        self.assertEqual(flight.orders, [RTL])
        flight.set('mode', AUTO)                                    # the pilot goes on with the mission
        flight.seconds(60)
        self.assertEqual(flight.orders, [RTL])
        self.assertEqual(len(flight.said('mode changed after its RTL')), 1)
        flight.set('armed', False)                                  # the next flight is a new one
        flight.seconds(2)
        flight.set('armed', True)
        flight.seconds(40)
        self.assertEqual(flight.orders, [RTL, RTL])

    def test_a_refused_rtl_is_said_and_ordered_again(self):
        flight = Flight(consumed=SHORT, takes_mode=False)
        flight.seconds(40)
        self.assertGreater(len(flight.orders), 30)
        self.assertEqual(len(flight.said('RTL refused')), 2)
        self.assertEqual(flight.said('RTL:'), [])

    def test_not_near_the_ground_not_on_it_and_not_disarmed(self):
        for change in ({'height': 3}, {'flying': False}, {'armed': False}, {'has_location': False}):
            with self.subTest(change=change):
                flight = Flight(consumed=SHORT, **change)
                flight.seconds(10)
                self.assertEqual(flight.orders, [])

    def test_without_a_capacity_or_a_current_it_says_that_it_does_not_watch(self):
        for change in ({'capacity': 0}, {'amps': None}, {'consumed': None}):
            with self.subTest(change=change):
                flight = Flight(consumed=SHORT, **change) if 'consumed' not in change else Flight(**change)
                flight.seconds(40)
                self.assertEqual(flight.orders, [])
                self.assertEqual(len(flight.said('not watching')), 1)

    def test_switched_off_it_does_nothing(self):
        flight = Flight(enable=0, consumed=SHORT)
        flight.seconds(30)
        self.assertEqual(flight.orders, [])
        self.assertEqual(flight.texts, ['6 DHEG: loaded'])

    def test_older_firmware_has_the_same_values_in_centimetres(self):
        flight = Flight(consumed=WARNS)
        params = flight.sim.params
        for new, old in (('WP_SPD', 'WPNAV_SPEED'), ('WP_SPD_UP', 'WPNAV_SPEED_UP'), ('WP_SPD_DN', 'WPNAV_SPEED_DN'), ('RTL_SPEED_MS', 'RTL_SPEED'),
                         ('RTL_ALT_M', 'RTL_ALT'), ('LAND_SPD_MS', 'LAND_SPEED'), ('LAND_ALT_LOW_M', 'LAND_ALT_LOW')):
            params[old] = params[new] * 100
            params[new] = None
        flight.step, flight.period = flight.lua.execute(SCRIPT.read_text(encoding='utf-8'))
        flight.seconds(3)
        self.assertIn('back 3000 m, 347 s, 1926 mAh', flight.said('soon back')[0])

    def test_the_speed_of_rtl_counts_when_it_is_set_and_the_one_of_the_script_before_both(self):
        flight = Flight(consumed=WARNS)
        flight.sim.params['RTL_SPEED_MS'] = 5
        flight.seconds(3)
        self.assertEqual(flight.orders, [RTL])                      # 600 s for the 3000 m
        flight = Flight(consumed=WARNS)
        flight.sim.params['RTL_SPEED_MS'] = 5
        flight.sim.params['DHEG_SPEED'] = 10
        flight.seconds(3)
        self.assertEqual(flight.orders, [])

    def test_an_error_in_the_script_is_said_and_it_goes_on(self):
        flight = Flight(consumed=SHORT)
        flight.lua.execute('function battery:current_amps() error("no battery") end')
        flight.sim.now += 1000
        flight.step, period = flight.step()
        self.assertEqual(period, 5000)
        self.assertEqual(len(flight.said('2 DHEG: error:')), 1)
        flight.lua.execute('function battery:current_amps() return sim.amps end')
        flight.seconds(5)
        self.assertEqual(flight.orders, [RTL])


    def test_stopping_turning_and_the_wait_above_home_count_and_so_does_what_is_not_counted(self):
        # Measured in ArduCopter SITL: without these the way back took 116 s where 94 s were counted, and 10 % were left of 25
        # 2 * 10 / 2.5 = 8 s, and 5 s
        flight = Flight(consumed=WARNS, params={'WP_ACC': 2.5, 'RTL_LOIT_TIME': 5000, 'DHEG_MORE': 15})
        flight.seconds(1)
        # 346.7 + 8 + 5 = 359.7 s, at 20 A 1998 mAh, and 15 % more: 2298
        self.assertIn('back 3000 m, 360 s, 2298 mAh', flight.said('soon back')[0])

    def test_what_is_not_counted_is_15_percent_unless_it_is_set(self):
        flight = Flight(consumed=WARNS, params={'DHEG_MORE': None})
        self.assertEqual(flight.lua.eval('sim.table[3]'), 9)
        self.assertEqual(flight.sim.params['DHEG_MORE'], 15)
        flight.seconds(1)
        self.assertIn('back 3000 m, 347 s, 2215 mAh', flight.said('soon back')[0])     # 1926 * 1.15


    def test_what_it_flies_on_while_it_waits_for_three_checks_is_taken_off_before(self):
        # The way back takes 1925.9 mAh and the reserve is 2500. Three checks of flying on, out and back: 2 * 3 s * 20 A = 33.3 mAh
        for consumed, orders in ((5534, []), (5544, [RTL])):       # left: 4466 and 4456
            with self.subTest(consumed=consumed):
                flight = Flight(consumed=consumed)
                flight.seconds(5)
                self.assertEqual(flight.orders, orders)


    def test_before_it_leaves_the_circle_of_a_rally_point_the_way_home_has_to_be_covered(self):
        # Found in SITL: 300 m from the rally point RTL goes home again, and the way back was 1900 mAh instead of 400 from one
        # second to the next. The point is 1000 m north of home, its limit 300 m; at 20 A the way home from 1260 m takes about 960 mAh
        for north, consumed, orders, why in (
                (1260, 7000, [RTL], '40 m before the edge, 4 s at 10 m/s, and home is not covered: the last chance for the point'),
                (1260, 5000, [], 'home is covered: it may go on'),
                (1100, 7000, [], '200 m before the edge: the point is enough for now'),
        ):
            with self.subTest(why=why):
                flight = Flight(consumed=consumed, north=north, rally=[[1000, 0]], params={'RALLY_LIMIT_KM': 0.3})
                flight.seconds(5)
                self.assertEqual(flight.orders, orders)
                self.assertEqual(len(flight.said('beyond this rally point home is too far')), len(orders))


    def flies_north(self, flight, speed, seconds):
        """Returns how far north of home the vehicle was when RTL was ordered, or None"""
        flight.set('over_ground', [speed, 0])
        for _ in range(seconds):
            flight.set('north', flight.sim.north + speed)
            flight.seconds(1)
            if flight.orders:
                return flight.sim.north
        return None

    def test_it_turns_back_before_the_edge_also_when_it_flies_faster_than_rtl_and_without_home_as_a_place(self):
        # Found in SITL by the review of #281, with a rally point 1000 m north of home and its limit of 300 m: the guard acted
        # beyond the edge, RTL went home, and 0.4 % (RTL at 5 m/s, the flight at 10) and 22.3 % (RALLY_INCL_HOME 0) were left
        # `consumed`: so that the way to the point is covered up to its edge, and the way home from there is not
        for params, consumed, why in (
                ({}, 7000, 'as a copter is unless it is set'),
                ({'RTL_SPEED_MS': 5}, 6000, 'RTL is slower than the flight'),
                ({'RALLY_INCL_HOME': 0}, 7000, 'home is no place to land, but beyond the limit RTL goes there all the same'),
                ({'WP_SPD': 5, 'RTL_SPEED_MS': 5}, 6000, 'Guided flies faster than any speed that is set'),
        ):
            with self.subTest(why=why):
                flight = Flight(consumed=consumed, north=1100, rally=[[1000, 0]], params={'RALLY_LIMIT_KM': 0.3, **params})
                at = self.flies_north(flight, 10, 40)
                self.assertIsNotNone(at)
                self.assertLess(at, 1300)
                self.assertEqual(len(flight.said('beyond this rally point home is too far')), 1)

    def test_where_the_circle_of_the_next_rally_point_begins_before_this_one_ends_it_flies_on(self):
        # Found by the review of #281: with the points 540 to 590 m apart the circles (300 m each) still overlap, but the guard
        # turned back at the edge of the first one, 1273 to 1280 m from home
        for apart in (400, 500, 560, 590):
            with self.subTest(apart=apart):
                flight = Flight(consumed=7000, north=1100, rally=[[1000, 0], [1000 + apart, 0]], params={'RALLY_LIMIT_KM': 0.3})
                at = self.flies_north(flight, 10, 120)
                self.assertGreater(at, 1000 + apart + 200)      # only before the edge of the second one
                self.assertLess(at, 1000 + apart + 300)

    def test_where_there_is_a_gap_between_the_circles_it_turns_back_at_the_edge_of_the_first(self):
        # 700 m apart: between 1300 and 1400 m only home counts, and the way home is not covered
        flight = Flight(consumed=7000, north=1100, rally=[[1000, 0], [1700, 0]], params={'RALLY_LIMIT_KM': 0.3})
        at = self.flies_north(flight, 10, 120)
        self.assertGreater(at, 1200)
        self.assertLess(at, 1300)

    def test_along_the_edge_of_the_circle_and_not_out_of_it_it_flies_on(self):
        # 280 m north of the point, flying east: in 5 s it is 284 m from it, still inside
        flight = Flight(consumed=7000, north=1280, rally=[[1000, 0]], params={'RALLY_LIMIT_KM': 0.3})
        flight.set('over_ground', [0, 10])
        flight.seconds(5)                           # more than the three checks after which it acts
        self.assertEqual(flight.orders, [])
        # Out of it, to the north, from the same place: the last chance
        flight.set('over_ground', [10, 0])
        flight.seconds(3)
        self.assertEqual(flight.orders, [RTL])

    def test_a_turn_out_of_the_circle_near_its_edge_is_answered_at_the_first_check_after_it(self):
        # Found by the review of #296: along the edge, 280 to 290 m from the point, and then out of it. The three checks began
        # only after the turn, RTL was ordered 310 to 320 m from the point, and it went home
        for north in (1270, 1280, 1285):
            with self.subTest(north=north):
                flight = Flight(consumed=7000, north=north, rally=[[1000, 0]], params={'RALLY_LIMIT_KM': 0.3})
                flight.set('over_ground', [0, 10])
                flight.seconds(5)
                self.assertEqual(flight.orders, [])     # along the edge it flies on
                at = self.flies_north(flight, 10, 10)
                self.assertIsNotNone(at)
                self.assertLess(at, 1300)
                self.assertEqual(len(flight.said('beyond this rally point home is too far')), 1)

    def test_near_the_edge_for_one_check_only_and_then_out_of_it_still_takes_three_checks(self):
        # One reading orders nothing: 200 m before the edge nothing is counted, so a flight straight out is as before
        flight = Flight(consumed=7000, north=1100, rally=[[1000, 0]], params={'RALLY_LIMIT_KM': 0.3})
        flight.set('over_ground', [10, 0])
        flight.set('north', 1260)
        flight.seconds(2)
        self.assertEqual(flight.orders, [])
        flight.seconds(1)
        self.assertEqual(flight.orders, [RTL])

    def test_a_current_that_is_never_a_number_is_said(self):
        flight = Flight(consumed=SHORT)
        flight.set('amps', float('nan'))
        flight.seconds(60)
        self.assertEqual(len(flight.said('not watching')), 1)
        self.assertEqual(flight.orders, [])


if __name__ == '__main__':
    unittest.main()
