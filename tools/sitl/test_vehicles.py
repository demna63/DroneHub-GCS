"""python3 -m unittest discover tools/sitl: a vehicle gets the expectations that are written for it, and no other"""
import json
import pathlib
import unittest

from pymavlink.dialects.v20 import ardupilotmega as mavlink

import plan
from vehicles import PX4, VEHICLES, ArduCopter, Failed, scenario_for

SCENARIOS = sorted((pathlib.Path(__file__).parent / 'scenarios').glob('*.json'))


class Link:
    """A vehicle that holds one mission and answers what it is asked"""

    def __init__(self, items):
        self.items, self.answers, self.out = items, [], mavlink.MAVLink(None, srcSystem=1, srcComponent=1)
        self.parser = mavlink.MAVLink(None)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        pass

    def settimeout(self, _):
        pass

    def sendall(self, data):
        for message in self.parser.parse_buffer(data):
            items = self.items if message.mission_type == 0 else []
            if message.get_type() == 'MISSION_REQUEST_LIST':
                self.answers.append(mavlink.MAVLink_mission_count_message(240, 0, len(items), message.mission_type))
            elif message.get_type() == 'MISSION_REQUEST_INT':
                self.answers.append(items[message.seq])

    def recv(self, _):
        return self.answers.pop(0).pack(self.out)


def item(seq, command, param1=0):
    return mavlink.MAVLink_mission_item_int_message(240, 0, seq, 2, command, 0, 1, param1, 0, 0, 0, 0, 0, 0, 0)


class ScenarioTest(unittest.TestCase):
    def test_own_values_take_the_place_of_the_common_ones(self):
        scenario = {'may_change': 'a', 'on': {'px4': {'why': 'x', 'may_change': 'b'}}, 'steps': [
            {'do': 'upload_mission', 'not_uploaded': ['fence'], 'on': {'px4': {'why': 'x', 'not_uploaded': []}},
             'mission': [{'command': 'A', 'lat': 1, 'on': {'px4': {'why': 'x', 'command': 'B'}}}, {'command': 'C'}]}]}
        self.assertEqual(scenario_for(scenario, 'px4'), {'may_change': 'b', 'steps': [
            {'do': 'upload_mission', 'not_uploaded': [], 'mission': [{'command': 'B', 'lat': 1}, {'command': 'C'}]}]})
        self.assertEqual(scenario_for(scenario, 'arducopter'), {'may_change': 'a', 'steps': [
            {'do': 'upload_mission', 'not_uploaded': ['fence'], 'mission': [{'command': 'A', 'lat': 1}, {'command': 'C'}]}]})

    def test_a_reason_and_a_known_vehicle(self):
        for other in ({'px4': {'expected': False}}, {'px5': {'why': 'x'}}):
            with self.assertRaises(Failed):
                scenario_for({'steps': [{'do': 'arm_dialog', 'on': other}]}, 'arducopter')

    def test_every_scenario_is_for_every_vehicle_with_the_same_steps(self):
        for path in SCENARIOS:
            steps = [[step['do'] for step in scenario_for(json.loads(path.read_text()), name)['steps']] for name in VEHICLES]
            self.assertEqual(steps[0], steps[1], path.name)


class ReadTest(unittest.TestCase):
    def test_the_first_item_is_1_for_both(self):
        """The same mission: two items, then a jump to the second"""
        class Holds:
            def __init__(self, vehicle, items):
                self.home_is_item_0, self.connect = vehicle.home_is_item_0, lambda: Link(items)
        items = [(16, 0), (22, 0), (177, 2)]
        copter = [item(0, 16)] + [item(i, *x) for i, x in enumerate(items, 1)]
        px4 = [item(i, command, 1 if command == 177 else 0) for i, (command, _) in enumerate(items)]
        for holds in (Holds(ArduCopter, copter), Holds(PX4, px4)):
            self.assertEqual([(m.command, m.param1) for m in plan.read(holds)['mission']], items)


if __name__ == '__main__':
    unittest.main()
