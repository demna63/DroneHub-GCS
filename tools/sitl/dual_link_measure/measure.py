#!/usr/bin/env python3
"""One vehicle that is heard on two ways (#155). Measures only: no expectation, no verdict (README.md).

  measure.py --vehicle px4 --px4 DIR [--instance 2] [--engine dh-engine] [--work DIR] [experiment ...]

Two ways of the vehicle, a and b, lead to one UDP port of the ground station, each from an address of its own:
  channels    the autopilot has a MAVLink channel for each (two radios on two of its ports)
  copied      it has one channel, and something in between sends every message on both ways and lets both back (a router)
Every experiment starts simulators of its own and prints lines of JSON.
"""
import argparse, collections, heapq, itertools, json, pathlib, random, select, shutil, socket, statistics, struct, subprocess, sys, threading, time, traceback
HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from pymavlink.dialects.v20 import ardupilotmega as mav
from run import App
from vehicles import VEHICLES, ArduCopter, Failed, PX4, Ports

REQUEST, ARM, VERSION = 512, 400, 148
ONES = {'arducopter': 'FS_GCS_TIMEOUT', 'px4': 'COM_DL_LOSS_T'}      # a parameter that both kinds of write and read can use


def out(what, **values):
    print(json.dumps({'what': what, **values}, ensure_ascii=False, default=str), flush=True)


def udp(port=0):
    one = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    one.bind(('127.0.0.1', port))
    return one


def parser():
    one = mav.MAVLink(None)
    one.robust_parsing = True
    return one


def _numbers(data):
    """The sequence numbers of the messages of the autopilot in a datagram"""
    while len(data) > 10 and data[0] == 0xFD:
        if (data[5], data[6]) == (1, 1):
            yield data[4]
        data = data[12 + data[1] + (13 if data[2] & 1 else 0):]


class Way:
    """Between one channel of the vehicle and the ground station. up: to the vehicle, down: from it"""

    def __init__(self, name, port):
        self.name, self.port = name, port
        self.ground = udp()
        self.up = self.down = True
        self.delay = {'up': (0, 0), 'down': (0, 0)}         # ms, and up to so much more
        self.loss = 0.0
        self.log = []                                       # (time, 'up' or 'down', message)
        self.parsers = {'up': parser(), 'down': parser()}


class Net:
    """The ways, and the ports where the autopilot sends to: each of them feeds one way (channels) or both (copied)"""

    def __init__(self, port, copied):
        names = 'ab'
        self.ways = {name: Way(name, port) for name in names}
        self.feeds = [(udp(), list(self.ways.values()))] if copied else [(udp(), [way]) for way in self.ways.values()]
        self.peers = {}
        self.random = random.Random(1)
        self.waiting, self.count, self.stop = [], itertools.count(), False
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    ports = property(lambda self: [feed.getsockname()[1] for feed, _ in self.feeds])

    def _pass(self, way, direction, data, send):
        now = time.monotonic()
        if not getattr(way, direction) or self.random.random() < way.loss:
            return
        least, more = way.delay[direction]
        heapq.heappush(self.waiting, (now + (least + self.random.random() * more) / 1000, next(self.count), way, direction, data, send))

    def _run(self):
        feeds = {feed: ways for feed, ways in self.feeds}
        back = {way.ground: (way, feed) for feed, ways in self.feeds for way in ways}
        while not self.stop:
            for ready in select.select([*feeds, *back], [], [], 0.002)[0]:
                try:
                    data, sender = ready.recvfrom(65535)
                except OSError:
                    continue
                if ready in feeds:
                    self.peers[ready] = sender
                    for way in feeds[ready]:
                        self._pass(way, 'down', data, lambda data, way=way: way.ground.sendto(data, ('127.0.0.1', way.port)))
                else:
                    way, feed = back[ready]
                    if feed in self.peers:
                        self._pass(way, 'up', data, lambda data, feed=feed: feed.sendto(data, self.peers[feed]))
            while self.waiting and self.waiting[0][0] <= time.monotonic():
                _, _, way, direction, data, send = heapq.heappop(self.waiting)
                now = time.monotonic()
                way.log += [(now, direction, m) for m in way.parsers[direction].parse_buffer(data) or []]
                try:
                    send(data)
                except OSError:
                    pass

    def close(self):
        self.stop = True
        self.thread.join(2)
        for one in [feed for feed, _ in self.feeds] + [way.ground for way in self.ways.values()]:
            one.close()


class Station:
    """A ground station that knows on which way a message has come, and sends on the way that it is told"""

    def __init__(self, port, ways, beats='ab'):
        self.socket, self.beats, self.got, self.lock, self.stop = udp(port), beats, [], threading.Condition(), False
        self.numbers = []           # of every message of the autopilot, also of those that this pymavlink does not know
        self.names = {way.ground.getsockname(): name for name, way in ways.items()}
        self.addresses = {name: address for address, name in self.names.items()}
        self.parsers = {name: parser() for name in ways}
        self.senders = {name: mav.MAVLink(None, 255, 190) for name in ways}
        self.threads = [threading.Thread(target=one, daemon=True) for one in (self._read, self._beat)]
        for one in self.threads:
            one.start()

    def _read(self):
        self.socket.settimeout(0.1)
        while not self.stop:
            try:
                data, sender = self.socket.recvfrom(65535)
            except OSError:
                continue
            name, now = self.names.get(sender), time.monotonic()
            if name:
                with self.lock:
                    self.numbers += [(now, name, number) for number in _numbers(data)]
                    self.got += [(now, name, m) for m in self.parsers[name].parse_buffer(data) or []]
                    self.lock.notify_all()

    def _beat(self):
        while not self.stop:
            for name in self.beats:
                self.send(name, mav.MAVLink_heartbeat_message(6, 8, 0, 0, 4, 3))
            time.sleep(1)

    def send(self, way, message):
        self.socket.sendto(message.pack(self.senders[way]), self.addresses[way])

    def command(self, way, command, *p, system=1, component=1):
        self.send(way, mav.MAVLink_command_long_message(system, component, command, 0, *(list(p) + [0.0] * 7)[:7]))

    def since(self, start, *kinds, way=None):
        with self.lock:
            return [(t, w, m) for t, w, m in self.got if t >= start and (not kinds or m.get_type() in kinds) and way in (None, w)]

    def wait(self, start, right, timeout):
        end = time.monotonic() + timeout
        with self.lock:
            position = 0
            while True:
                for one in self.got[position:]:
                    if one[0] >= start and right(one):
                        return one
                position = len(self.got)
                left = end - time.monotonic()
                if left <= 0:
                    return None
                self.lock.wait(left)

    def close(self):
        self.stop = True
        for one in self.threads:
            one.join(2)
        self.socket.close()


class World:
    def __init__(self, options, name, copied=False, station=True, beats='ab', offset=0, port=None, forward=True):
        self.options, self.copied, self.forward = options, copied, forward
        self.name = options.vehicle
        self.ports = Ports(options.instance + offset)
        self.work = options.work / f'{name}-{offset}'
        shutil.rmtree(self.work, ignore_errors=True)
        self.work.mkdir(parents=True)
        self.port = port or self.ports.app
        self.net = Net(self.port, copied)
        self.ways = self.net.ways
        self.simulator = self.gcs = self.first = None
        try:
            self.simulator = self._start()
            if self.name == 'arducopter':
                # It waits for a connection on its first port, and must not wait for who reads there
                self.first = self.simulator.connect()
                threading.Thread(target=self._drain, daemon=True).start()
            self.gcs = Station(self.port, self.ways, beats) if station else None
            for way in 'ab' if station else '':
                if not self.gcs.wait(0, lambda one: one[1] == way and one[2].get_type() == 'HEARTBEAT', 20):
                    raise Failed(f'no heartbeat on way {way}')
        except BaseException:
            self.__exit__()
            raise

    def _drain(self):
        try:
            while self.first.recv(65535):
                pass
        except OSError:
            pass

    def _start(self):
        first, *second = self.net.ports
        files = self.options.work / 'files'
        if self.name == 'arducopter':
            class Two(ArduCopter):
                def _start(self, command, *more):
                    command = command[:-1] + [f'udpclient:127.0.0.1:{first}'] + [part for port in second for part in ('--serial2', f'udpclient:127.0.0.1:{port}')]
                    super()._start(command, *more)
            return Two(files, self.work, self.ports)
        ports = Ports(self.ports.instance)
        ports.vehicle = first
        simulator = self.simulator = PX4(files, self.work, ports)        # at once, so that it is ended also if the next step fails
        for port in second:
            # As the other one of px4-rc.mavlink. With forwarding (-f) like TELEM1 and TELEM2 where MAV_x_FORWARD is on
            try:
                subprocess.run([files / f'px4-{PX4.version}' / 'bin' / 'px4-mavlink', '--instance', str(ports.instance), 'start', '-x', '-u', str(ports.app + 5),
                                '-o', str(port), '-r', '4000000', *(['-f'] if self.forward else [])], check=True, stdout=subprocess.DEVNULL, timeout=10)
            except subprocess.TimeoutExpired:
                # Seen once: the channel was there (sitl.log), only the client did not end. Whether it is there, the heartbeat on b shows
                out('note', px4_mavlink_client='did not end in 10 s')
        return simulator

    def __enter__(self):
        return self

    def __exit__(self, *_):
        if self.gcs:
            self.gcs.close()
        if self.first:
            self.first.close()
        if self.simulator:
            self.simulator.close()
        self.net.close()


KINDS = {'channels': False, 'copied': True}


def _same(gcs, start):
    """Heartbeats on a: how many there are on b with the same number and content, with the same content"""
    of = {way: [(m.get_seq(), bytes(m.get_payload())) for _, _, m in gcs.since(start, 'HEARTBEAT', way=way) if m.get_srcSystem() == 1] for way in 'ab'}
    return {'on_a': len(of['a']), 'same_number_and_content': len(set(of['a']) & set(of['b'])),
            'same_content': sum(content in {c for _, c in of['b']} for _, content in of['a'])}


def numbers(options):
    """Has the same message the same number on both ways?"""
    for kind, copied in KINDS.items():
        with World(options, 'numbers-' + kind, copied) as world:
            gcs = world.gcs
            start = time.monotonic() + 1
            time.sleep(9)
            out('numbers', kind=kind, after='the start', **_same(gcs, start))
            for _ in range(3):
                gcs.command('a', REQUEST, VERSION)
                time.sleep(0.2)
            start = time.monotonic() + 1
            time.sleep(9)
            out('numbers', kind=kind, after='three questions on a', **_same(gcs, start))
            missing = {}
            for name in 'ab':
                own = [number for _, w, number in list(gcs.numbers) if w == name]
                missing[name] = sum((after - before - 1) % 256 for before, after in zip(own, own[1:]))
            out('numbers', kind=kind, missing_in_each_way=missing)


def _version(gcs, way, timeout=3):
    start = time.monotonic()
    gcs.command(way, REQUEST, VERSION)
    one = gcs.wait(start, lambda one: one[1] == way and one[2].get_type() == 'AUTOPILOT_VERSION', timeout)
    return one and (one[2].uid, bytes(one[2].uid2))


def _serials(gcs):
    """Not what they are: ArduPilot in simulation gives the name of the computer"""
    a, b = _version(gcs, 'a'), _version(gcs, 'b')
    return {'serial_number_is_the_same': a == b and a is not None, 'there_is_one': bool(a and (a[0] or any(a[1])))}


def _started(gcs, times=8):
    """How far apart the clocks behind the two ways are at least: the answer to TIMESYNC was written between our question and its arrival.
    Not above 0: it can be one clock. And on which ways the questions and the answers come"""
    bounds, came, apart = {'a': [], 'b': []}, collections.Counter(), []
    for _ in range(times):
        turn = {}
        for way in 'ab':
            mark, start = random.getrandbits(40), time.monotonic()
            gcs.send(way, mav.MAVLink_timesync_message(0, mark))
            gcs.wait(start, lambda one: one[1] == way and one[2].get_type() == 'TIMESYNC' and one[2].ts1 == mark and one[2].tc1, 3)
            time.sleep(0.05)
            for t, w, m in gcs.since(start, 'TIMESYNC'):
                if m.ts1 == mark:
                    came[f'TIMESYNC on {way}: {"its answer" if m.tc1 else "our own question"} on {w}'] += 1
                    if m.tc1 and w == way:
                        turn[way] = start * 1000 - m.tc1 / 1e6, t * 1000 - m.tc1 / 1e6
            start = time.monotonic()
            gcs.command(way, REQUEST, VERSION)
            gcs.wait(start, lambda one: one[1] == way and one[2].get_type() == 'COMMAND_ACK', 3)
            time.sleep(0.05)
            for _, w, m in gcs.since(start, 'COMMAND_ACK'):
                came[f'COMMAND_LONG on {way}: COMMAND_ACK on {w}'] += 1
        if len(turn) == 2:
            a, b = turn['a'], turn['b']
            apart.append(max(a[0], b[0]) - min(a[1], b[1]))
    return {'came': dict(came), 'clocks_apart_at_least_ms': [round(one, 1) for one in apart]}


def identity(options):
    """What tells that it is one vehicle: its serial number, its clock, and an answer that comes on the other way"""
    for kind, copied, forward in (('channels', False, True), ('channels, no forwarding', False, False), ('copied', True, True)):
        if not forward and options.vehicle != 'px4':
            continue
        with World(options, 'identity', copied, forward=forward) as world:
            time.sleep(2)
            out('identity', vehicles=1, kind=kind, **_serials(world.gcs))
            for name, delay in (('equal ways', (0, 0)), ('b 300 to 400 ms each way', (300, 100)), ('b 50 to 550 ms each way', (50, 500))):
                world.ways['b'].delay = {'up': delay, 'down': delay}
                out('identity', vehicles=1, kind=kind, ways=name, **_started(world.gcs, 5))


def two(options):
    """Two vehicles with one id, started one right after the other: the hardest case for the clock"""
    with World(options, 'two', True, station=False) as one, World(options, 'two', True, station=False, offset=1, port=one.port) as other:
        one.ways['b'].down = one.ways['b'].up = other.ways['a'].down = other.ways['a'].up = False
        gcs = Station(one.port, {'a': one.ways['a'], 'b': other.ways['b']})
        try:
            for way in 'ab':
                gcs.wait(0, lambda got: got[1] == way and got[2].get_type() == 'HEARTBEAT', 20)
            start = time.monotonic() + 1
            time.sleep(8)
            out('two', heartbeats=_same(gcs, start), **_serials(gcs))
            for name, delay in (('equal ways', (0, 0)), ('b 300 to 400 ms each way', (300, 100))):
                other.ways['b'].delay = {'up': delay, 'down': delay}
                out('two', ways=name, **_started(gcs, 5))
        finally:
            gcs.close()


def echo(options):
    """Does what we send on one way come back to us on the other?"""
    for beats in ('ab', 'a'):
        with World(options, 'echo-' + beats, beats=beats) as world:
            start = time.monotonic()
            time.sleep(5)
            own = collections.Counter((w, m.get_type()) for _, w, m in world.gcs.since(0) if m.get_srcSystem() == 255)
            out('echo', heartbeat_on=beats, came_back={f'{m} on {w}': n for (w, m), n in own.items()}, seconds=round(time.monotonic() - start))
            for target in ((1, 1), (1, 0), (0, 0)):
                start = time.monotonic()
                world.gcs.command('a', REQUEST, VERSION, system=target[0], component=target[1])
                time.sleep(1.5)
                back = [f'{m.get_type()} on {w}' for _, w, m in world.gcs.since(start, 'COMMAND_LONG') if m.get_srcSystem() == 255]
                acks = collections.Counter(w for _, w, m in world.gcs.since(start, 'COMMAND_ACK') if m.command == REQUEST)
                out('echo', heartbeat_on=beats, sent_on='a', target=target, came_back=back, answers=dict(acks))


def answers(options):
    """On which way does the answer to what was sent on one way come?"""
    with World(options, 'answers') as world:
        gcs = world.gcs
        time.sleep(2)
        name = ONES[options.vehicle]
        for way in 'ab':
            asked = {
                'COMMAND_LONG': (mav.MAVLink_command_long_message(1, 1, REQUEST, 0, VERSION, 0, 0, 0, 0, 0, 0), ('COMMAND_ACK', 'AUTOPILOT_VERSION')),
                'PARAM_REQUEST_READ': (mav.MAVLink_param_request_read_message(1, 1, name.encode(), -1), ('PARAM_VALUE',)),
                'MISSION_REQUEST_LIST': (mav.MAVLink_mission_request_list_message(1, 1), ('MISSION_COUNT',)),
            }
            for what, (message, kinds) in asked.items():
                start = time.monotonic()
                gcs.send(way, message)
                if what == 'MISSION_REQUEST_LIST' and (one := gcs.wait(start, lambda one: one[2].get_type() == 'MISSION_COUNT', 1)):
                    gcs.send(way, mav.MAVLink_mission_ack_message(1, 1, 0, 0))      # or PX4 says it again and again
                time.sleep(1.2)
                got = [(w, m) for _, w, m in gcs.since(start, *kinds)
                       if not (m.get_type() == 'PARAM_VALUE' and m.param_id != name)
                       and not (m.get_type() == 'COMMAND_ACK' and m.command != REQUEST)]
                out('answers', asked=what, on=way, came=dict(collections.Counter(f'{m.get_type()} on {w}' for w, m in got)))
        # A write: is the new value said on both?
        value = [m for _, _, m in gcs.since(0, 'PARAM_VALUE') if m.param_id == name][-1]
        start = time.monotonic()
        gcs.send('a', mav.MAVLink_param_set_message(1, 1, name.encode(), value.param_value, value.param_type))
        time.sleep(1.2)
        out('answers', asked='PARAM_SET, same value', on='a', came=dict(collections.Counter(f'PARAM_VALUE on {w}' for _, w, m in gcs.since(start, 'PARAM_VALUE') if m.param_id == name)))
        new = struct.unpack('<f', struct.pack('<i', struct.unpack('<i', struct.pack('<f', value.param_value))[0] + 1))[0] if value.param_type == 6 else value.param_value + 1
        start = time.monotonic()
        gcs.send('a', mav.MAVLink_param_set_message(1, 1, name.encode(), new, value.param_type))
        time.sleep(1.2)
        out('answers', asked='PARAM_SET, new value', on='a', came=dict(collections.Counter(f'PARAM_VALUE on {w}' for _, w, m in gcs.since(start, 'PARAM_VALUE') if m.param_id == name)))


def _armed(gcs, start=0):
    got = gcs.since(start, 'HEARTBEAT')
    got = [m for _, _, m in got if m.get_srcSystem() == 1 and m.get_srcComponent() == 1]
    return bool(got[-1].base_mode & 128) if got else None


def _do(gcs, way, value, timeout=2):
    start = time.monotonic()
    gcs.command(way, ARM, value)
    one = gcs.wait(start, lambda one: one[2].get_type() == 'COMMAND_ACK' and one[2].command == ARM, timeout)
    return one[2].result if one else None


def _ready(world, timeout=70):
    """Armed once and disarmed: from here on it does what it is told"""
    gcs = world.gcs
    if options_mode := {'arducopter': 4}.get(world.name):
        gcs.command('a', 176, 1, options_mode)
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if _do(gcs, 'a', 1) == 0:
            time.sleep(1.3)
            _do(gcs, 'a', 0)
            time.sleep(1.3)
            if _armed(gcs) is False:
                return
        time.sleep(1)
    raise Failed('it does not arm')


def twice(options):
    """The same command on both ways, and a command that is overtaken by the next one on the other way"""
    with World(options, 'twice') as world:
        gcs = world.gcs
        _ready(world)
        for value in (1, 0):
            start = time.monotonic()
            for way in 'ab':
                gcs.command(way, ARM, value)
            time.sleep(1.5)
            acks = [(w, m.result) for _, w, m in gcs.since(start, 'COMMAND_ACK') if m.command == ARM]
            out('twice', sent=f'{"arm" if value else "disarm"} on both ways', answers=acks, armed=_armed(gcs))
        for late in (100, 1000):
            # arm goes on both ways, b is slow; the user disarms on a in between
            world.ways['b'].delay['up'] = (late, 0)
            start = time.monotonic()
            gcs.command('b', ARM, 1)
            first = _do(gcs, 'a', 1)
            time.sleep(0.02)
            second = _do(gcs, 'a', 0)
            before = time.monotonic() - start
            time.sleep(late / 1000 + 1.6)
            armed = _armed(gcs, time.monotonic() - 1.2)
            out('twice', sent='arm on both, then disarm on a', b_is_late_ms=late, disarmed_after_ms=round(before * 1000), answers=[first, second], armed_at_the_end=armed)
            world.ways['b'].delay['up'] = (0, 0)
            _do(gcs, 'a', 0)
            time.sleep(1.2)


def switch(options):
    """An upload of a mission that begins on a and goes on on b"""
    for silent, limit in ((False, 25), (True, 25), (True, 0.5)):
        with World(options, 'switch') as world:
            gcs = world.gcs
            time.sleep(4)
            count, asked, start = 5, [], time.monotonic()

            def item(n):
                return mav.MAVLink_mission_item_int_message(1, 1, n, 3 if n else 0, 16, 0, 1, 0, 0, 0, 0, 426600000 + n * 1000, 446400000, 30, 0)
            gcs.send('a', mav.MAVLink_mission_count_message(1, 1, count, 0))
            way, position, end, result = 'a', start, time.monotonic() + limit, None
            while time.monotonic() < end and result is None:
                one = gcs.wait(position, lambda one: one[2].get_type() in ('MISSION_REQUEST', 'MISSION_REQUEST_INT', 'MISSION_ACK'), min(1, limit))
                if not one:
                    position = time.monotonic()
                    continue
                position = one[0] + 1e-9
                if one[2].get_type() == 'MISSION_ACK':
                    result = (one[1], one[2].type)
                    break
                asked.append((round((one[0] - start) * 1000), one[1], one[2].seq))
                if one[2].seq == 2 and way == 'a':
                    way = 'b'
                    if silent:
                        world.ways['a'].up = world.ways['a'].down = False
                gcs.send(way, item(one[2].seq))
            texts = [(w, m.text) for _, w, m in gcs.since(start, 'STATUSTEXT')][-3:]
            out('switch', a_is_dead=silent, items_from_2_on='b', asked=asked[:12], asks=len(asked), answer=result, after_ms=round((time.monotonic() - start) * 1000), texts=texts)
            # And from the beginning on b
            start = position = time.monotonic()
            gcs.send('b', mav.MAVLink_mission_count_message(1, 1, count, 0))
            again, refused = None, 0
            while time.monotonic() < start + 15:
                one = gcs.wait(position, lambda one: one[2].get_type() in ('MISSION_REQUEST', 'MISSION_REQUEST_INT', 'MISSION_ACK'), 1)
                if one:
                    position = one[0] + 1e-9
                    if one[2].get_type() == 'MISSION_ACK' and one[2].type:
                        refused += 1                        # it is still busy with the one from a: once more a little later
                        time.sleep(0.25)
                        gcs.send('b', mav.MAVLink_mission_count_message(1, 1, count, 0))
                    elif one[2].get_type() == 'MISSION_ACK':
                        again = (one[1], one[2].type)
                        break
                    else:
                        gcs.send('b', item(one[2].seq))
            out('switch', a_is_dead=silent, then='whole upload again on b', at_once_after_s=limit, refused=refused, answer=again, after_ms=round((time.monotonic() - start) * 1000))


def failsafe(options):
    """Whose heartbeat keeps the vehicle from its failsafe: any way?"""
    with World(options, 'failsafe') as world:
        gcs = world.gcs
        for name, value, kind in ([('FS_GCS_ENABLE', 1.0, 2)] if world.name == 'arducopter' else [('NAV_DLL_ACT', struct.unpack('<f', struct.pack('<i', 2))[0], 6)]):
            gcs.send('a', mav.MAVLink_param_set_message(1, 1, name.encode(), value, kind))
        time.sleep(3)
        _ready(world)
        for beats in ('ab', 'a', 'b', ''):
            gcs.beats = beats
            start = time.monotonic()
            time.sleep(20)          # PX4 waits 10 s (COM_DL_LOSS_T), after some for the heartbeat itself
            texts = [(round(t - start, 1), m.text) for t, w, m in gcs.since(start, 'STATUSTEXT', way='a') if any(word in m.text.lower() for word in ('gcs', 'ground', 'failsafe', 'data link', 'connection'))]
            more = {}
            if world.name == 'px4':         # it says nothing of it while it is disarmed: its own state
                said = subprocess.run([options.work / 'files' / f'px4-{PX4.version}' / 'bin' / 'px4-listener', '--instance', str(world.ports.instance), 'vehicle_status', '-n', '1'],
                                      capture_output=True, text=True, timeout=10).stdout
                more = {'gcs_connection_lost': next((line.split()[-1] for line in said.splitlines() if 'gcs_connection_lost:' in line), None)}
            out('failsafe', heartbeat_on=beats or 'none', texts=texts[:4], seconds=20, **more)


class Engine:
    """dh-engine, asked for an answer of the vehicle again and again"""

    def __init__(self, options, work):
        (work / 'engine').mkdir()
        self.app = App(options.engine, work / 'engine')
        self.start, self.names = time.monotonic(), {}

    def connect(self, port, name):
        self.names[self.app.ask('connect_link', 10, udp_port=port)['link']] = name

    def goes_to(self):
        return self.names[self.state()[0][0]['link']]

    def state(self):
        state = self.app.ask('state', 5)
        shift = time.monotonic() - state['time']
        return state['vehicles'], [(round(e['time'] + shift - self.start, 1), e['kind'], self.names.get(e['link'], e['link']), e['system']) for e in state['events']]

    def ask(self):
        start = time.monotonic()
        answer = self.app.ask('request_message', 10, system=1, message=VERSION)
        return answer.get('error') or f'{round((time.monotonic() - start) * 1000)} ms'

    def at(self):
        return round(time.monotonic() - self.start, 1)

    def until(self, right, timeout):
        """Asks until `right` holds for the answer. (seconds, what was said meanwhile and how often)"""
        start, said = time.monotonic(), collections.Counter()
        while time.monotonic() - start < timeout:
            answer = self.ask()
            if right(answer):
                return round(time.monotonic() - start, 1), dict(said)
            said[answer] += 1
            time.sleep(0.1)
        return None, dict(said)


def works(answer):
    return answer.endswith(' ms')


def engine_one_port(options):
    """Engine as it is now, both ways on one port"""
    for kind, copied in KINDS.items():
        with World(options, 'engine-one-' + kind, copied, station=False) as world:
            engine = Engine(options, world.work)
            engine.connect(world.port, 'a and b')
            time.sleep(6)
            vehicles, events = engine.state()
            own = sum(m.get_srcSystem() == 255 for way in world.ways.values() for _, direction, m in way.log if direction == 'down')
            out('engine-one-port', kind=kind, both_ways=engine.ask(), events=events, lost_percent=vehicles[0]['loss_percent'], own_messages_came_back=own)
            world.ways['b'].loss = 0.3
            time.sleep(7)
            out('engine-one-port', kind=kind, then='b loses 30 %', lost_percent=engine.state()[0][0]['loss_percent'])
            world.ways['b'].loss = 0
            world.ways['a'].up = world.ways['a'].down = False
            cut = engine.at()
            after, said = engine.until(works, 15)
            out('engine-one-port', kind=kind, then='a dies', at=cut, works_again_after_s=after, meanwhile=said)
            world.ways['a'].up = world.ways['a'].down = True
            back = engine.at()
            after, said = engine.until(lambda answer: not works(answer), 8)
            out('engine-one-port', kind=kind, then='a is back', at=back, blocked_again_after_s=after, events=engine.state()[1])
            engine.app.close()


def engine_two_ports(options):
    """Engine as it is now, a port for each way: what is recommended today"""
    with World(options, 'engine-two', station=False) as world:
        world.ways['b'].port = world.port + 6
        engine = Engine(options, world.work)
        for way in world.ways.values():
            engine.connect(way.port, way.name)
        time.sleep(5)
        vehicles, events = engine.state()
        current = engine.goes_to()
        other = 'b' if current == 'a' else 'a'
        out('engine-two-ports', both_ways=engine.ask(), goes_to=current, lost_percent=vehicles[0]['loss_percent'], events=events)
        way = world.ways[current]
        for name, up, down in (('both directions die', False, False), ('only the way to the vehicle dies', False, True)):
            way.up, way.down = up, down
            cut, start = engine.at(), time.monotonic()
            changed = answered = None
            on = []
            while time.monotonic() - start < 16:
                answer = engine.ask()
                on.append(answer)
                if works(answer):
                    answered = round(time.monotonic() - start, 1)
                    break
            vehicles, events = engine.state()
            changed = [round(t - cut, 1) for t, what, *_ in events if what == 'LinkChanged' and t > cut]
            out('engine-two-ports', then=f'{current}: {name}', changed_after_s=changed, answers=on, first_answer_after_s=answered)
            way.up = way.down = True
            time.sleep(4)
            out('engine-two-ports', then=f'{current} is whole again', goes_to=engine.goes_to())
            if engine.goes_to() == other:          # back to where it was, for the next one
                world.ways[other].up = world.ways[other].down = False
                time.sleep(6)
                world.ways[other].up = world.ways[other].down = True
                time.sleep(2)
        world.ways[current].loss = 0.6
        start = time.monotonic()
        on = [engine.ask() for _ in range(8)]
        vehicles, events = engine.state()
        out('engine-two-ports', then=f'{current} loses 60 % in each direction, {other} nothing', goes_to=engine.goes_to(), lost_percent=vehicles[0]['loss_percent'], answered=f'{sum(map(works, on))} of {len(on)}')
        engine.app.close()


def engine_two_vehicles(options):
    """Engine as it is now, two vehicles with one id, each on a port of its own"""
    with World(options, 'vehicles', True, station=False) as one, World(options, 'vehicles', True, station=False, offset=1) as other:
        ways = {'a': one.ways['a'], 'b': other.ways['b']}
        for way in (one.ways['b'], other.ways['a']):
            way.up = way.down = False
        engine = Engine(options, one.work)
        for way in ways.values():
            engine.connect(way.port, way.name)
        time.sleep(5)
        vehicles, events = engine.state()
        current = engine.goes_to()
        out('engine-two-vehicles', known=len(vehicles), same_id=vehicles[0]['same_id'], goes_to=current, answer=engine.ask(), events=events)
        ways[current].up = ways[current].down = False
        time.sleep(5)
        vehicles, events = engine.state()
        out('engine-two-vehicles', then=f'the one on {current} is gone', goes_to=engine.goes_to(), answer=engine.ask(), events=events)
        engine.app.close()


EXPERIMENTS = {one.__name__.replace('_', '-'): one for one in (numbers, identity, two, echo, answers, twice, switch, failsafe, engine_one_port, engine_two_ports, engine_two_vehicles)}


def main():
    options = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    options.add_argument('experiments', nargs='*', help=', '.join(EXPERIMENTS))
    options.add_argument('--vehicle', choices=VEHICLES, default='arducopter')
    options.add_argument('--arducopter', type=pathlib.Path)
    options.add_argument('--px4', type=pathlib.Path)
    options.add_argument('--engine', type=pathlib.Path, help='dh-engine, for the experiments with it')
    options.add_argument('--instance', type=int, default=1)
    options.add_argument('--work', type=pathlib.Path, default=pathlib.Path('dual-link-work'))
    options = options.parse_args()
    if unknown := set(options.experiments) - EXPERIMENTS.keys():
        sys.exit(f'no such experiment: {unknown}')
    options.work = options.work.resolve()
    options.engine = options.engine and options.engine.resolve()
    (options.work / 'files').mkdir(parents=True, exist_ok=True)
    kind = VEHICLES[options.vehicle]
    kind.fetch(options.work / 'files', getattr(options, options.vehicle))
    commit = subprocess.run(['git', '-C', HERE, 'describe', '--always', '--dirty'], capture_output=True, text=True).stdout.strip()
    out('begin', date=time.strftime('%Y-%m-%d %H:%M'), vehicle=options.vehicle, version=kind.version, commit=commit)
    bad = 0
    for name in options.experiments or EXPERIMENTS:
        try:
            EXPERIMENTS[name](options)
        except Exception:
            bad += 1
            out(name, failed=traceback.format_exc()[-900:])
    out('complete' if not bad else 'incomplete')


if __name__ == '__main__':
    main()
