"""python3 -m unittest discover tools/sitl: a vehicle gets the expectations that are written for it, and no other"""
import hashlib
import json
import pathlib
import shutil
import tempfile
import unittest
from unittest import mock

from pymavlink.dialects.v20 import ardupilotmega as mavlink

import plan
import vehicles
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


class CacheTest(unittest.TestCase):
    """What sitl.yml keeps between the runs"""

    def test_the_folders_are_those_of_fetch(self):
        self.assertEqual(PX4.cache()[0], [f'px4-{PX4.version}'])
        self.assertEqual(ArduCopter.cache()[0], ['arducopter', 'copter.parm'])

    def test_another_version_is_another_cache(self):
        class Other(ArduCopter):
            files = {**ArduCopter.files, 'copter.parm': ('https://x', '0' * 64)}

        class OtherPX4(PX4):
            image = 'px4io/px4-sitl@sha256:' + '0' * 64
        self.assertNotEqual(Other.cache()[1], ArduCopter.cache()[1])
        self.assertNotEqual(OtherPX4.cache()[1], PX4.cache()[1])

    def test_other_files_of_px4_are_another_cache(self):
        """Else fetch() would find the old ones in every run, and never save the new ones"""
        for machine in PX4.trees:
            class Other(PX4):
                trees = {**PX4.trees, machine: '0' * 64}
            with self.subTest(machine):
                self.assertNotEqual(Other.cache()[1], PX4.cache()[1])

    def test_restored_files_need_no_server_and_damaged_ones_are_not_used(self):
        good = b'the program'

        class Small(ArduCopter):
            files = {'arducopter': ('https://x/arducopter', hashlib.sha256(good).hexdigest())}
        with tempfile.TemporaryDirectory() as folder, mock.patch('platform.system', return_value='Linux'), \
                mock.patch('platform.machine', return_value='x86_64'), \
                mock.patch('urllib.request.urlopen', side_effect=OSError('503')) as server:
            path = pathlib.Path(folder) / 'arducopter'
            path.write_bytes(good)
            Small.fetch(pathlib.Path(folder))
            server.assert_not_called()
            path.write_bytes(b'damaged')
            with self.assertRaises(OSError):
                Small.fetch(pathlib.Path(folder))
            server.assert_called_once()


class FetchPX4Test(unittest.TestCase):
    """The folder of PX4 is used only when it is the one of the pinned image (#159)"""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.files, self.image = pathlib.Path(temporary.name, 'files'), pathlib.Path(temporary.name, 'image')
        self.files.mkdir()
        self.fill(self.image)
        self.target = self.files / f'px4-{PX4.version}'
        self.copies = 0
        for change in (mock.patch.object(PX4, 'trees', {'x86_64': vehicles.tree_digest(self.image)}, create=True),
                       mock.patch.object(vehicles.platform, 'system', lambda: 'Linux'),
                       mock.patch.object(vehicles.platform, 'machine', lambda: 'x86_64'),
                       mock.patch.object(vehicles.subprocess, 'check_output', lambda *_, **__: 'container\n'),
                       mock.patch.object(vehicles.subprocess, 'check_call', self.docker)):
            change.start()
            self.addCleanup(change.stop)

    @staticmethod
    def fill(folder):
        (folder / 'bin').mkdir(parents=True)
        (folder / 'etc').mkdir()
        (folder / 'bin' / 'px4').write_bytes(f'v{PX4.version}\0'.encode())
        (folder / 'bin' / 'px4').chmod(0o755)
        (folder / 'bin' / 'px4-param').symlink_to('px4')
        (folder / 'etc' / 'rcS').write_text('param set X 1\n')

    def docker(self, command, **_):
        if command[1] == 'cp':
            self.copies += 1
            self.assertFalse(self.target.exists(), 'docker cp would put the files into the old folder')
            shutil.copytree(self.image, self.target, symlinks=True)

    def test_a_good_folder_needs_no_docker(self):
        self.fill(self.target)
        PX4.fetch(self.files)
        self.assertEqual(self.copies, 0)

    def test_without_a_folder_it_is_copied(self):
        PX4.fetch(self.files)
        self.assertEqual(self.copies, 1)

    def test_a_damaged_or_incomplete_folder_is_not_used(self):
        def link(folder):
            (folder / 'bin' / 'px4-param').unlink()
            (folder / 'bin' / 'px4-param').symlink_to('other')
        damages = {
            'content': lambda folder: (folder / 'etc' / 'rcS').write_text('param set X 2\n'),
            'a file is missing': lambda folder: (folder / 'etc' / 'rcS').unlink(),
            'a file too many': lambda folder: (folder / 'etc' / 'more').write_text(''),
            'another name': lambda folder: (folder / 'etc' / 'rcS').rename(folder / 'etc' / 'rcS2'),
            'not executable': lambda folder: (folder / 'bin' / 'px4').chmod(0o644),
            'a link to something else': link,
        }
        for name, damage in damages.items():
            with self.subTest(name):
                shutil.rmtree(self.target, ignore_errors=True)
                self.fill(self.target)
                damage(self.target)
                self.copies = 0
                PX4.fetch(self.files)
                self.assertEqual(self.copies, 1)
                self.assertEqual(vehicles.tree_digest(self.target), vehicles.tree_digest(self.image))

    def test_a_copy_that_is_not_the_pinned_one_is_an_error(self):
        (self.image / 'etc' / 'rcS').write_text('')
        with self.assertRaises(Failed):
            PX4.fetch(self.files)

    def test_one_made_on_this_computer_is_taken_as_it_is(self):
        (self.image / 'etc' / 'rcS').write_text('')
        PX4.fetch(self.files, self.image)
        self.assertEqual(self.copies, 0)
        self.assertTrue((self.target / 'bin' / 'px4').exists())


class ScenarioTest(unittest.TestCase):
    def test_own_values_take_the_place_of_the_common_ones(self):
        scenario = {'may_change': 'a', 'on': {'px4': {'why': 'x', 'may_change': 'b'}}, 'steps': [
            {'do': 'upload_mission', 'not_uploaded': ['fence'], 'on': {'px4': {'why': 'x', 'not_uploaded': []}},
             'mission': [{'command': 'A', 'lat': 1, 'on': {'px4': {'why': 'x', 'command': 'B'}}}, {'command': 'C'}]}]}
        self.assertEqual(scenario_for(scenario, 'px4'), {'may_change': 'b', 'may_become': PX4.by_itself, 'steps': [
            {'do': 'upload_mission', 'not_uploaded': [], 'mission': [{'command': 'B', 'lat': 1}, {'command': 'C'}]}]})
        self.assertEqual(scenario_for(scenario, 'arducopter'), {'may_change': 'a', 'steps': [
            {'do': 'upload_mission', 'not_uploaded': ['fence'], 'mission': [{'command': 'A', 'lat': 1}, {'command': 'C'}]}]})

    def test_what_a_vehicle_writes_by_itself_may_become_so_in_every_scenario(self):
        """#264: PX4 keeps the declination once after a start, in the middle of any scenario"""
        scenario = {'may_change': '', 'may_become': {'MIS_TOTAL': [0, 1]}, 'steps': []}
        self.assertEqual(scenario_for(scenario, 'px4')['may_become'], {'MIS_TOTAL': [0, 1], **PX4.by_itself})
        self.assertEqual(scenario_for(scenario, 'arducopter')['may_become'], {'MIS_TOTAL': [0, 1]})
        self.assertNotIn('may_become', scenario_for({'may_change': '', 'steps': []}, 'arducopter'))
        # What a scenario says of the same parameter counts
        own = {'may_change': '', 'on': {'px4': {'why': 'x', 'may_become': {'EKF2_MAG_DECL': [0, 1]}}}, 'steps': []}
        self.assertEqual(scenario_for(own, 'px4')['may_become'], {'EKF2_MAG_DECL': [0, 1]})
        for path in SCENARIOS:
            self.assertEqual(scenario_for(json.loads(path.read_text()), 'px4')['may_become']['EKF2_MAG_DECL'],
                             PX4.by_itself['EKF2_MAG_DECL'], path.name)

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
