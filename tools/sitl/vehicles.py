"""The autopilots that the scenarios run against: where they come from, how they start, and how run.py reads them.

What an autopilot does in another way belongs into a scenario (`on`, README.md), next to the step that it is about.
Here is only what holds for all of them.
"""
import contextlib
import hashlib
import os
import pathlib
import platform
import shutil
import socket
import subprocess
import sys
import time
import urllib.request

HERE = pathlib.Path(__file__).resolve().parent
HOME = (42.66, 44.64, 1750)


class Failed(Exception):
    pass


class Ports:
    """Each instance has its own, so that several runs can go on at the same time."""

    def __init__(self, instance=0):
        self.instance = instance
        self.app, self.vehicle = 14560 + 10 * instance, 14561 + 10 * instance   # proxy -> app, simulator -> proxy
        self.reader = 5760 + 10 * instance                                      # TCP, of ArduPilot
        self.px4_app = 14562 + 10 * instance                                    # UDP, PX4 has a port for each link
        self.px4_reader, self.reader_udp = 14563 + 10 * instance, 14564 + 10 * instance
        # The second way of a scenario with `two_ways`
        self.app_2, self.vehicle_2, self.px4_app_2 = (port + 10 * instance for port in (14565, 14566, 14567))


def stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def tree_digest(folder):
    """One checksum of all that is in the folder: names, content, links, and what is executable."""
    whole = hashlib.sha256()
    for path in sorted(folder.rglob('*'), key=lambda path: path.relative_to(folder).as_posix()):
        if path.is_symlink():
            what = f'link {os.readlink(path)}'
        elif path.is_dir():
            what = 'folder'
        else:
            kind = 'program' if path.stat().st_mode & 0o100 else 'file'
            what = f'{kind} {hashlib.sha256(path.read_bytes()).hexdigest()}'
        whole.update(f'{path.relative_to(folder).as_posix()}\0{what}\0'.encode())
    return whole.hexdigest()


class Simulator:
    """A running autopilot. address and connect(): a link that the app and the proxy have no part in."""

    def _start(self, command, work, started, **more):
        self.log = work / 'sitl.log'
        with open(self.log, 'w') as log:
            self.process = subprocess.Popen(command, cwd=work, stdout=log, stderr=subprocess.STDOUT,
                                            stdin=subprocess.DEVNULL, **more)
        for _ in range(150):
            if started in self.log.read_text(errors='replace'):
                return
            if self.process.poll() is not None:
                break
            self._still_starting()
            time.sleep(0.2)
        self.close()
        raise Failed('the simulator did not start:\n' + self.log.read_text(errors='replace')[-2000:])

    def _still_starting(self):
        pass

    def close(self):
        stop(self.process)


class ArduCopter(Simulator):
    name = 'arducopter'
    by_itself = {}
    # Pinned: a new version must arrive as a change of this file, not as a surprise in an unrelated run.
    version = '4.7.3'
    totals = {'MIS_TOTAL', 'FENCE_TOTAL', 'RALLY_TOTAL'}    # parameters in which it counts the items of the plan
    home_is_item_0 = True
    most_item_sends = 10
    # What a mode is used for, by the same names as in the answers of the app
    modes = {3: ['mission'], 4: ['takeoff', 'goto'], 6: ['rtl'], 9: ['land'], 17: ['hold']}
    files = {
        'arducopter': (f'https://firmware.ardupilot.org/Copter/stable-{version}/SITL_x86_64_linux_gnu/arducopter',
                       '37e8502e9dd7ed19f4e825c37e2992f4128d41f1cc92837c1dc07a172b62cb1e'),
        'copter.parm': (f'https://raw.githubusercontent.com/ArduPilot/ardupilot/Copter-{version}/Tools/autotest/default_params/copter.parm',
                        '5e01345b45d1c6190b28bece5638bbdd4cf1cce35e05bbbf480ab24d2b51aa0e'),
    }

    @classmethod
    def cache(cls):
        """What fetch() puts into its folder, and a key that changes with it: sitl.yml keeps it between the runs"""
        digests = ''.join(digest for _, digest in cls.files.values())
        return list(cls.files), f'arducopter-sitl-{cls.version}-{hashlib.sha256(digests.encode()).hexdigest()[:16]}'

    @classmethod
    def fetch(cls, folder, built=None):
        """built: one made on this computer, of the pinned version."""
        if built:
            if f'ArduCopter V{cls.version} '.encode() not in built.read_bytes():
                sys.exit(f'{built} is not ArduCopter {cls.version}')
        elif (platform.system(), platform.machine()) != ('Linux', 'x86_64'):
            sys.exit('no ArduCopter to download for this system: build it and give it with --arducopter (README.md)')
        for name, (url, digest) in cls.files.items():
            path = folder / name
            if name == 'arducopter' and built:
                shutil.copy(built, path)
                continue
            if not path.exists() or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
                with urllib.request.urlopen(url, timeout=60) as response:
                    data = response.read()
                if hashlib.sha256(data).hexdigest() != digest:
                    raise Failed(f'{url}: wrong checksum')
                path.write_bytes(data)
            path.chmod(0o755)

    def __init__(self, files, work, ports, system=1, two_ways=False, rate=None):       # rate: it goes by RADIO_STATUS alone
        self.ports = ports
        self.address = f'tcp:127.0.0.1:{ports.reader}'
        self._start([files / 'arducopter', f'-I{ports.instance}', '--sysid', str(system), '--model', '+', '--speedup', '1',
                     '--defaults', files / 'copter.parm', '--home', ','.join(map(str, HOME)) + ',0',
                     '--serial1', f'udpclient:127.0.0.1:{ports.vehicle}',
                     *(['--serial2', f'udpclient:127.0.0.1:{ports.vehicle_2}'] if two_ways else [])],
                    work, f'SERIAL0 on TCP port {ports.reader}')

    def connect(self):
        return socket.create_connection(('127.0.0.1', self.ports.reader), 5)

    @classmethod
    def mode_of(cls, custom_mode):
        return cls.modes.get(custom_mode, [])


class PX4(Simulator):
    """With SIH: the simulation of the vehicle is a module of PX4 itself, nothing else runs."""
    name = 'px4'
    version = '1.18.0'
    totals = frozenset()
    home_is_item_0 = False
    most_item_sends = 21        # it asks again for an item every 250 ms, for 5 s
    # What it writes once after every start, at a moment of its own and without telling anybody: {name: [from, to]}, as may_become
    # of a scenario, and for every scenario. EKF2_MAG_DECL: EKF2 keeps the magnetic declination of the place as soon as it knows
    # where it is (EKF2::UpdateMagCalibration, commit_no_notification). The value is the one of HOME: another one is a fault (#264)
    by_itself = {'EKF2_MAG_DECL': [0, 7.502898216247559]}
    modes = {2: ['takeoff'], 3: ['goto', 'hold'], 4: ['mission'], 5: ['rtl'], 6: ['land']}      # sub modes of AUTO
    # The official image of the tag px4io/px4-sitl:v1.18.0. Only its files are used, nothing runs in a container.
    image = 'px4io/px4-sitl@sha256:2d6aedd3dd89f238b08afc64bcbbcba9150e579549f342e405a8279a4a175c13'
    trees = {        # tree_digest() of /opt/px4 in that image, for each kind of computer
        'x86_64': 'd9642d7fae9a7349409dc659d03c0922d3f7aa0751f39072e0e822f580469dfa',
        'aarch64': 'a1d6d37098eab58e303729e7505a511e1fe5ce3b95d540d70b9f0f4721429f39',
    }

    @classmethod
    def cache(cls):
        digests = cls.image + ''.join(cls.trees.values())
        return [f'px4-{cls.version}'], f'px4-sitl-{cls.version}-{hashlib.sha256(digests.encode()).hexdigest()[:16]}'

    @classmethod
    def fetch(cls, folder, built=None):
        """built: build/px4_sitl_sih made on this computer, of the pinned version."""
        target = folder / f'px4-{cls.version}'
        if built:
            if f'v{cls.version}\0'.encode() not in (built / 'bin' / 'px4').read_bytes():
                sys.exit(f'{built} is not PX4 {cls.version}')
            shutil.rmtree(target, ignore_errors=True)
            target.mkdir()
            for part in ('bin', 'etc'):
                shutil.copytree(built / part, target / part, symlinks=True)
        elif platform.system() != 'Linux':
            sys.exit('no PX4 to download for this system: build it and give it with --px4 (README.md)')
        elif platform.machine() not in cls.trees:
            sys.exit(f'no PX4 to download for {platform.machine()}: build it and give it with --px4 (README.md)')
        elif tree_digest(target) != cls.trees[platform.machine()]:
            shutil.rmtree(target, ignore_errors=True)       # docker cp would put the files into it
            container = subprocess.check_output(['docker', 'create', cls.image], text=True).strip()
            try:
                subprocess.check_call(['docker', 'cp', f'{container}:/opt/px4', target])
            finally:
                subprocess.check_call(['docker', 'rm', container], stdout=subprocess.DEVNULL)
            if tree_digest(target) != cls.trees[platform.machine()]:
                raise Failed(f'{cls.image}: wrong checksum of its files')

    def __init__(self, files, work, ports, two_ways=False, rate=None):
        self.ports = ports
        self.address = f'udpin:127.0.0.1:{ports.reader_udp}'
        root = files / f'px4-{self.version}'
        rootfs = work / 'rootfs'
        rootfs.mkdir()
        lat, lon, alt = map(str, HOME)
        environment = {k: v for k, v in os.environ.items() if not k.startswith('PX4_')}
        environment.update(
            PATH=f'{HERE / "px4"}:{environment["PATH"]}',       # px4-rc.mavlink there takes the place of the one of PX4
            HOME=str(work), PX4_SIM_MODEL='sihsim_quadx', PX4_HOME_LAT=lat, PX4_HOME_LON=lon, PX4_HOME_ALT=alt,
            PX4_PARAM_MAV_SYS_ID='1',                           # not the number of the instance
            PX4_PARAM_SDLOG_MODE='-1',                          # no flight log of some 100 MB
            SITL_APP_LOCAL=str(ports.px4_app), SITL_APP=str(ports.vehicle),
            SITL_READER_LOCAL=str(ports.px4_reader), SITL_READER=str(ports.reader_udp),
            # Bytes a second to the app, over a radio: as a pilot sets MAV_x_RATE and MAV_x_MODE
            **({'SITL_APP_RATE': str(rate), 'SITL_APP_MODE': 'low_bandwidth'} if rate else {}),
            **({'SITL_APP_2_LOCAL': str(ports.px4_app_2), 'SITL_APP_2': str(ports.vehicle_2)} if two_ways else {}))
        self._start([root / 'bin' / 'px4', '-d', '-i', str(ports.instance), '-w', rootfs, root / 'etc'],
                    work, 'Startup script returned successfully', env=environment)

    def _still_starting(self):
        """Every line of the startup script is a client of the running PX4, and about once in 40 starts (macOS) PX4 does
        not notice that one has finished: the script waits for ever. Any new connection wakes it up."""
        if self.log.stat().st_mtime < time.time() - 2:
            with contextlib.suppress(OSError), socket.socket(socket.AF_UNIX) as client:
                client.connect(f'/tmp/px4-sock-{self.ports.instance}')

    def connect(self):
        """Like a stream: one datagram holds whole messages"""
        link = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        link.bind(('127.0.0.1', self.ports.reader_udp))
        link.connect(('127.0.0.1', self.ports.px4_reader))
        return link

    @classmethod
    def mode_of(cls, custom_mode):
        main, sub = custom_mode >> 16 & 0xff, custom_mode >> 24
        return cls.modes.get(sub, []) if main == 4 else []


VEHICLES = {vehicle.name: vehicle for vehicle in (ArduCopter, PX4)}


ENGINES = {'dh-engine'}       # what `ready` says of each; the app has no expectation of its own, the common one is its


def scenario_for(scenario, name):
    """The scenario as the vehicle `name` gets it: what stands in `on` for it takes the place of the common values. What the
    vehicle changes by itself in every run (by_itself) may become so in each scenario; what the scenario says of the same
    parameter counts."""
    own = _own(scenario, 'on', name, VEHICLES.keys(), 'vehicle')
    if by_itself := VEHICLES[name].by_itself:
        own['may_become'] = {**by_itself, **own.get('may_become', {})}
    return own


def scenario_switched(scenario, name, switched_on):
    """What stands in `engine_on` for the vehicle `name` counts only while the engine inside the app is switched on: then it takes
    the place of the usual values. After scenario_for."""
    return _own(scenario, 'engine_on', name if switched_on else None, VEHICLES.keys(), 'vehicle')


def scenario_with(scenario, engine):
    """The scenario for what answers the commands: what stands in `with` for it takes the place of the values of the app.
    After scenario_for."""
    return _own(scenario, 'with', engine, ENGINES, 'engine')


def _own(scenario, key, name, known, what):
    def own(part):
        part = dict(part)
        other = part.pop(key, {})
        if unknown := other.keys() - known:
            raise Failed(f'unknown {what} {unknown}')
        for one, values in other.items():
            if not values.get('why'):
                raise Failed(f'{one} is expected to do something else, and no reason is given')
        return {**part, **{k: v for k, v in other.get(name, {}).items() if k != 'why'}}
    result = own(scenario)
    result['steps'] = [own(step) for step in result['steps']]
    for step in result['steps']:
        if 'mission' in step:
            step['mission'] = [own(item) for item in step['mission']]
    return result
