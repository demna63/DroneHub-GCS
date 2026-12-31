#!/usr/bin/env python3
"""Checks the link of the engine with a real autopilot in simulation (README.md).

  engine/test/sitl/run_link.py engine/build/dh-engine --arducopter FILE [--instance 7] [--work DIR] [scenario ...]

The simulators, the proxy and the talk with the app are the ones of tools/sitl, unchanged.
"""
import argparse
import contextlib
import itertools
import json
import os
import pathlib
import pty
import select
import shutil
import socket
import subprocess
import sys
import threading
import time
import tty
from collections import namedtuple

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[3] / 'tools' / 'sitl'))

from pymavlink.dialects.v20 import ardupilotmega as mavlink  # noqa: E402

from plan import Unreadable  # noqa: E402
from proxy import TO_APP, TO_VEHICLE, VEHICLE, Disorder, Loss, Proxy  # noqa: E402
from run import App  # noqa: E402
from vehicles import PX4, VEHICLES, Failed, Ports  # noqa: E402

GCS, COMPONENT = 255, mavlink.MAV_COMP_ID_MISSIONPLANNER
LOST_AFTER = 3.5            # seconds without a heartbeat of the vehicle
AUTOPILOTS = {'arducopter': mavlink.MAV_AUTOPILOT_ARDUPILOTMEGA, 'px4': mavlink.MAV_AUTOPILOT_PX4}

Seen = namedtuple('Seen', 'time name system component cut')


def sender_of(message):
    """(system, component), from the bytes: PX4 also sends messages that this pymavlink does not know"""
    data = message.get_msgbuf()
    if message.get_type() == 'BAD_DATA':
        return 0, 0
    return (data[5], data[6]) if data[0] == 0xfd else (data[3], data[4])


class Recorder(Proxy):
    """Also keeps what has come in, before anything is lost, delayed or repeated"""

    def __init__(self, *ports):
        self.seen = {TO_APP: [], TO_VEHICLE: []}
        self.readers = {direction: self._parser() for direction in self.seen}
        self.seen_lock = threading.Lock()
        self.deaf = False           # what the vehicle sends gets lost, what it is sent does not
        self.mute = False           # the other way round
        self.moment = None
        super().__init__(*ports)

    def at(self, name, count, action):
        """Does it when so many messages of this name have come, counted from now, and before that one goes on: whatever
        the timing"""
        with self.seen_lock:
            self.moment = [name, count, action]

    def _take(self, direction, data):
        with self.seen_lock:
            come = [Seen(time.monotonic(), m.get_type(), *sender_of(m), self.cut)
                    for m in self.readers[direction].parse_buffer(data) or []]
            self.seen[direction] += come
            if self.moment:
                self.moment[1] -= sum(seen.name == self.moment[0] for seen in come)
                if self.moment[1] <= 0:
                    action, self.moment = self.moment[2], None
                    action()
        if not (self.deaf and direction == TO_APP or self.mute and direction == TO_VEHICLE):
            super()._take(direction, data)

    def since(self, start, direction=None):
        if direction is None:           # the one of Proxy
            return super().since(start)
        with self.seen_lock:
            return [seen for seen in self.seen[direction] if seen.time >= start]


class Bridge:
    """Between the proxy, which speaks UDP, and an engine on TCP or on a serial port. unplug() and plug(): the other end
    goes away and comes back"""

    def __init__(self, port):
        self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp.bind(('127.0.0.1', port))
        self.proxy = None               # known from its first packet
        self.lock = threading.Lock()
        self.stopping = False
        self.plug()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def close(self):
        self.stopping = True
        self.thread.join(2)
        self.unplug()
        self.udp.close()

    def _run(self):
        while not self.stopping:
            with self.lock:
                sources = [self.udp, *self.sources()]
                for ready in select.select(sources, [], [], 0.02)[0]:
                    if ready is self.udp:
                        with contextlib.suppress(ConnectionError):
                            data, self.proxy = self.udp.recvfrom(65535)
                            self.write(data)
                    elif (data := self.read(ready)) and self.proxy:
                        self.udp.sendto(data, self.proxy)
            time.sleep(0)               # for who wants to unplug


class TcpBridge(Bridge):
    def plug(self):
        with self.lock:
            self.client = None
            self.server = socket.create_server(('127.0.0.1', self.udp.getsockname()[1]))

    def unplug(self):
        with self.lock:
            for one in filter(None, (self.client, self.server)):
                one.close()
            self.client = self.server = None

    def sources(self):
        return [one for one in (self.client, self.server) if one]

    def read(self, ready):
        if ready is self.server:
            self.client = self.server.accept()[0]
            return b''
        data = self.client.recv(65535)
        if not data:
            self.client.close()
            self.client = None
        return data

    def write(self, data):
        if self.client:
            with contextlib.suppress(ConnectionError):
                self.client.sendall(data)


class SerialBridge(Bridge):
    """A pseudo terminal, always under the same name, like the port of a cable that is plugged in again"""

    def __init__(self, port, device):
        self.device, self.master = device, None
        super().__init__(port)

    def plug(self):
        with self.lock:
            self.master, other = pty.openpty()
            tty.setraw(other)
            os.symlink(os.ttyname(other), self.device)
            os.close(other)
            os.set_blocking(self.master, False)

    def unplug(self):
        with self.lock:
            if self.master is not None:
                os.close(self.master)
                self.device.unlink()
            self.master = None

    def sources(self):
        return [] if self.master is None else [self.master]

    def read(self, _):
        try:
            return os.read(self.master, 65535)
        except OSError:                 # nobody has the port open: Linux says so with an error
            time.sleep(0.01)
            return b''

    def write(self, data):
        if self.master is not None:
            with contextlib.suppress(OSError):          # nobody reads: lost, as on a cable
                os.write(self.master, data)


class Run:
    """What a scenario works with. wrong(): it goes on, and has failed."""

    def __init__(self, vehicle, simulator, proxy, app, ports, work):
        self.vehicle, self.simulator, self.proxy, self.app, self.ports, self.work = vehicle, simulator, proxy, app, ports, work
        self.problems = []

    def wrong(self, text):
        self.problems.append(text)

    def check(self, right, text):
        if not right:
            self.wrong(text)

    def state(self):
        """The times of the events in the time of this program"""
        state = self.app.ask('state', 5)
        now = time.monotonic()
        for event in state['events']:
            event['time'] += now - state['time']
        return state

    def wait(self, what, so, timeout):
        """The first state for which `so` holds"""
        end = time.monotonic() + timeout
        while True:
            state = self.state()
            if so(state):
                return state
            if time.monotonic() > end:
                raise Failed(f'{what}: not in {timeout} s. {json.dumps(state["vehicles"])}, {json.dumps(state["events"])[-300:]}')
            time.sleep(0.05)

    def connect(self, **where):
        answer = self.app.ask('connect_link', 10, **(where or {'udp_port': self.ports.app}))
        if not answer['ok']:
            raise Failed(f'connect_link: {answer}')
        return self.wait('the vehicle is found', lambda state: state['vehicles'], 10)

    def answers(self, when):
        """A message to the vehicle and its answer. Returns how long it took"""
        start = time.monotonic()
        answer = self.app.ask('request_message', 10, system=1, message=mavlink.MAVLINK_MSG_ID_AUTOPILOT_VERSION)
        self.check(answer['ok'], f'{when}: {answer.get("error")}')
        return time.monotonic() - start

    def stays(self, seconds):
        """The vehicle is there the whole time, and only once"""
        time.sleep(seconds)
        state = self.state()
        kinds = [event['kind'] for event in state['events']]
        self.check(kinds == ['LinkOpened', 'VehicleFound'], f'the vehicle should be found once and stay: {kinds}')
        return state

    def counts_all(self):
        """Every message of the autopilot once, none as lost. Asked for until it is so: more of them come all the time"""
        found = next(event['time'] for event in self.state()['events'] if event['kind'] == 'VehicleFound')
        sent = [s for s in self.proxy.since(0, TO_APP) if s.component == 1]
        first = [s.time for s in sent if s.name == 'HEARTBEAT' and s.time < found][-1]       # it is not known before

        def right(state):
            vehicle = state['vehicles'][0]
            vehicle['passed'] = sum(s.component == 1 for s in self.proxy.since(first, TO_APP))
            return vehicle['messages_lost'] == 0 and vehicle['messages_received'] == vehicle['passed']
        self.wait('every message is counted once and none as lost', right, 5)
        broken = sum(s.name == 'BAD_DATA' for s in self.proxy.since(first, TO_APP))
        self.check(not broken, f'{broken} pieces from the vehicle that are no message, so the count proves nothing')


def read_heartbeat(simulator):
    """What the vehicle says of itself, on a link that the engine has no part in"""
    parser = mavlink.MAVLink(None)
    parser.robust_parsing = True
    end = time.monotonic() + 30
    with simulator.connect() as link:
        link.settimeout(0.5)
        while time.monotonic() < end:
            try:
                data = link.recv(65535)
            except TimeoutError:
                continue
            for message in parser.parse_buffer(data) or []:
                if message.get_type() == 'HEARTBEAT' and message.get_srcComponent() == 1:
                    return message
    raise Failed('the vehicle sends no heartbeat')


def check_heartbeats(seen, least, most):
    """The heartbeat of the ground station: once a second, from the right ids"""
    problems = [f'heartbeat from {s.system}/{s.component}' for s in seen if (s.system, s.component) != (GCS, COMPONENT)][:1]
    if not least <= len(seen) <= most:
        problems.append(f'{len(seen)} heartbeats, expected {least} to {most}')
    gaps = [b.time - a.time for a, b in itertools.pairwise(seen)]
    if gaps and not (0.8 <= min(gaps) and max(gaps) <= 1.2):
        problems.append(f'{min(gaps):.2f} to {max(gaps):.2f} s between two heartbeats')
    return problems


def heartbeats(run, start, end=float('inf')):
    return [s for s in run.proxy.since(start, TO_VEHICLE) if s.name == 'HEARTBEAT' and s.time < end]


def link_found(run):
    """The vehicle is found, described as it is, and answers"""
    is_so = read_heartbeat(run.simulator)
    start = time.monotonic()
    vehicle = run.connect()['vehicles'][0]
    expected = dict(system=1, component=1, autopilot=AUTOPILOTS[run.vehicle.name], type=is_so.type,
                    base_mode=is_so.base_mode, custom_mode=is_so.custom_mode, lost=False)
    has = {name: vehicle[name] for name in expected}
    run.check(has == expected, f'the engine says {has}, the vehicle {expected}')
    run.answers('request')
    state = run.stays(3)
    run.check(len(state['vehicles']) == 1, f'{len(state["vehicles"])} vehicles')
    run.check(state['vehicles'][0]['messages_lost'] == 0, f'{state["vehicles"][0]["messages_lost"]} messages lost')
    names = sorted({s.name for s in run.proxy.since(start, TO_VEHICLE)})
    run.check(names == ['COMMAND_LONG', 'HEARTBEAT'], f'sent to the vehicle: {names}')


def link_connect(run):
    """`connect` of the app: when it answers, the vehicle is there and its parameters and its plan are read. Until the engine
    could read a plan it had to refuse this, in link-found"""
    answer = run.app.ask('connect', 90, udp_port=run.ports.app, units='metric')
    run.check(answer['ok'] and answer.get('params', 0) > 500, f'connect: {answer}')
    params, plan = run.app.ask('params_state', 5, system=1), run.app.ask('mission_state', 5, system=1)
    states = [params['state'], *(plan[part]['state'] for part in ('mission', 'fence', 'rally'))]
    run.check(states == ['complete'] * 4, f'parameters, mission, fence, rally: {states}')


def link_heartbeat(run):
    """Once a second, and nothing else"""
    run.connect()
    start = time.monotonic()
    run.stays(12)
    run.problems += check_heartbeats(heartbeats(run, start), 11, 13)
    others = sorted({s.name for s in run.proxy.since(start, TO_VEHICLE)} - {'HEARTBEAT'})
    run.check(not others, f'sent without being asked: {others}')


def link_delay(run):
    """300 to 400 ms each way: slow, not lost"""
    rules = {direction: Disorder(seed=1, delay=300, jitter=100) for direction in (TO_APP, TO_VEHICLE)}
    run.proxy.disorder(rules)
    run.connect()
    took = run.answers('request with a delay')
    run.check(took >= 0.6, f'the answer came after {took:.2f} s, so the step proves nothing about the delay')
    start = time.monotonic()
    state = run.stays(12)
    run.check(state['vehicles'][0]['messages_lost'] == 0, f'{state["vehicles"][0]["messages_lost"]} messages lost')
    run.problems += check_heartbeats(heartbeats(run, start), 11, 13)
    for direction, rule in rules.items():
        run.check(rule.messages and rule.shortest >= 0.3 - 1e-6, f'{direction}: {rule.summary()}: no delay, the step proves nothing')


def link_disorder(run):
    """Messages that come twice or behind later ones: counted once, none as lost"""
    run.connect()
    rule = Disorder(seed=2, dup=0.3, reorder=5)
    run.proxy.disorder({TO_APP: rule})
    for number in range(5):
        run.answers(f'request {number + 1}')
    run.stays(12)
    run.proxy.disorder({})
    run.counts_all()
    run.stays(0)
    twice, overtaken = sum(rule.twice.values()), sum(rule.overtaken.values())
    run.check(twice >= 5 and overtaken >= 5, f'{rule.summary()}: too little, the step proves nothing')


def last_heartbeat(run):
    return [s for s in run.proxy.since(0, TO_APP) if s.name == 'HEARTBEAT' and s.component == 1][-1].time


def check_lost(run, name, state, last):
    lost = state['events'][-1]
    run.check(state['vehicles'][0]['lost'] and lost['kind'] == 'VehicleLost', f'{name}: not lost, {state["events"][-2:]}')
    # A heartbeat can have come between the look at the last one and the cut
    run.check(LOST_AFTER - 0.1 <= lost['time'] - last <= LOST_AFTER + 1.3, f'{name}: lost {lost["time"] - last:.1f} s after the last heartbeat')


def check_back(run, name, restored):
    state = run.wait(f'{name}: the vehicle is back', lambda s: s['events'][-1]['kind'] == 'VehicleBack', 5)
    run.check(state['events'][-1]['time'] >= restored - 0.1, f'{name}: back before the link was')
    run.check(len(state['vehicles']) == 1 and not state['vehicles'][0]['lost'], f'{name}: {state["vehicles"]}')
    run.answers(f'request after the {name}')


def link_cut(run):
    """Lost in time and back at once, as the same vehicle. The heartbeat goes on: the vehicle may still hear it"""
    run.connect()
    for seconds in (6, 13):
        name = f'cut of {seconds} s'
        last = last_heartbeat(run)
        run.proxy.cut = True
        cut = time.monotonic()
        time.sleep(seconds)
        check_lost(run, name, run.state(), last)
        restored = time.monotonic()
        run.problems += [f'{name}: {p}' for p in check_heartbeats(heartbeats(run, cut, restored), seconds - 1, seconds + 1)]
        run.proxy.cut = False
        check_back(run, name, restored)
        time.sleep(1.5)         # a heartbeat before the next cut
    kinds = [event['kind'] for event in run.state()['events']]
    run.check(kinds == ['LinkOpened', 'VehicleFound'] + ['VehicleLost', 'VehicleBack'] * 2, f'events: {kinds}')


def link_one_way(run):
    """Only the way from the vehicle breaks, for more than 30 s: it hears the heartbeat all the time, so its failsafe for a
    lost ground station has no reason to act, and it still gets a command"""
    run.connect()
    name, last = 'deaf for 31 s', last_heartbeat(run)
    run.proxy.deaf = True
    start = time.monotonic()
    time.sleep(31)
    check_lost(run, name, run.state(), last)
    run.problems += [f'{name}: {p}' for p in check_heartbeats(heartbeats(run, start, time.monotonic()), 30, 32)]
    asked = time.monotonic()
    answer = run.app.ask('request_message', 10, system=1, message=mavlink.MAVLINK_MSG_ID_AUTOPILOT_VERSION)
    run.check('no answer' in answer.get('error', ''), f'{name}: the answer should get lost: {answer}')
    run.check(any(s.name == 'AUTOPILOT_VERSION' for s in run.proxy.since(asked, TO_APP)), f'{name}: the vehicle did not answer a command')
    restored = time.monotonic()
    run.proxy.deaf = False
    check_back(run, name, restored)


def through(run, bridge, **where):
    """The same vehicle through another kind of link, which breaks once"""
    try:
        start = time.monotonic()
        run.connect(**where)
        run.answers('request')
        state = run.stays(8)
        run.check(state['vehicles'][0]['messages_lost'] == 0, f'{state["vehicles"][0]["messages_lost"]} messages lost')
        beats = [s for s in heartbeats(run, start) if s.time <= time.monotonic()]
        run.problems += check_heartbeats(beats, 7, 11)
        unplugged = time.monotonic()
        bridge.unplug()
        state = run.wait('the link is closed', lambda s: s['events'][-1]['kind'] == 'VehicleLost', 5)
        kinds = [event['kind'] for event in state['events'][-2:]]
        run.check(kinds == ['LinkClosed', 'VehicleLost'], f'after unplugging: {kinds}')
        run.check(state['events'][-1]['time'] - unplugged < 1, 'a closed link must be noticed at once, not when the heartbeat is missing')
        time.sleep(3)
        restored = time.monotonic()
        bridge.plug()
        check_back(run, 'plugged in again', restored)
        kinds = [event['kind'] for event in run.state()['events']]
        run.check(kinds == ['LinkOpened', 'VehicleFound', 'LinkClosed', 'VehicleLost', 'LinkOpened', 'VehicleBack'], f'events: {kinds}')
    finally:
        bridge.close()


def link_tcp(run):
    """Over TCP"""
    through(run, TcpBridge(run.ports.app), tcp_port=run.ports.app)


def link_serial(run):
    """Over a serial port"""
    device = run.work / 'port'
    through(run, SerialBridge(run.ports.app, device), serial=str(device), baud=115200)


@contextlib.contextmanager
def second_channel(run, engine_port):
    """PX4 gets another MAVLink channel, as with a second radio, that leads to this port of the engine. What it gets on one
    channel it sends out on the other (-f), as with MAV_0_FORWARD and MAV_1_FORWARD. Gives the proxy of that channel"""
    local, remote = run.ports.app + 5, run.ports.app + 6        # not taken by Ports
    program = run.work.parent / 'files' / f'px4-{PX4.version}' / 'bin' / 'px4-mavlink'
    proxy = Recorder(remote, engine_port)
    try:
        with subprocess.Popen([program, '--instance', str(run.ports.instance), 'start', '-x', '-u', str(local), '-o', str(remote), '-r', '4000000', '-f'],
                              stdout=subprocess.DEVNULL) as client:
            end = time.monotonic() + 20
            while client.poll() is None:
                if time.monotonic() > end:
                    client.kill()
                    raise Failed('the second channel of PX4 does not start')
                time.sleep(1)
                with contextlib.suppress(OSError), socket.socket(socket.AF_UNIX) as other:       # PX4._still_starting() says why
                    other.connect(f'/tmp/px4-sock-{run.ports.instance}')
        if client.returncode:
            raise Failed(f'the second channel of PX4: exit {client.returncode}')
        yield proxy
    finally:
        proxy.close()
        write_log(proxy, run.work / 'link-second.log')
        if proxy.error:
            run.wrong(f'the second proxy: {proxy.error!r}')


def came_back(proxy, start):
    """Our own heartbeats that the vehicle has sent to us"""
    return sum((s.name, s.system, s.component) == ('HEARTBEAT', GCS, COMPONENT) for s in proxy.since(start, TO_APP))


def of_our_id(state):
    return [event for event in state['events'] if event['kind'] == 'SameIdOnLink' and event['system'] == GCS]


def own_come_back(run, second):
    """For 12 s the own heartbeats come back on both ways, and that is no other ground station. One that is there is still found"""
    ways = {'first': run.proxy, 'second': second}
    end = time.monotonic() + 10
    while not all(came_back(proxy, 0) for proxy in ways.values()):
        if time.monotonic() > end:
            raise Failed('PX4 does not send our heartbeat back on both ways, so this proves nothing')
        time.sleep(0.1)
    start = time.monotonic()
    time.sleep(12)
    state = run.state()
    for name, proxy in ways.items():
        count = came_back(proxy, start)
        run.check(count >= 11, f'the {name} way: only {count} of our heartbeats came back in 12 s, so this proves too little')
    run.check(not of_our_id(state), f'our own heartbeat is taken for another ground station: {of_our_id(state)}')

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as twin:
        sender = mavlink.MAVLink(None, srcSystem=GCS, srcComponent=COMPONENT)
        sender.seq = 200            # we are not there yet: one a second, and no more than a few requests
        beat = mavlink.MAVLink_heartbeat_message(mavlink.MAV_TYPE_GCS, mavlink.MAV_AUTOPILOT_INVALID, 0, 0, mavlink.MAV_STATE_ACTIVE, 3)
        twin.sendto(beat.pack(sender), ('127.0.0.1', run.ports.app))
        run.wait('another ground station with our id is found', of_our_id, 5)
    return state


def link_forwarded(run):
    """PX4 on two channels, a port of the engine for each: our heartbeat comes back on the other one"""
    port = run.ports.app + 7
    with second_channel(run, port) as second:
        run.connect()
        run.connect(udp_port=port)
        state = own_come_back(run, second)
        kinds = sorted(event['kind'] for event in state['events'])
        run.check(kinds == ['LinkOpened', 'LinkOpened', 'VehicleFound'], f'the vehicle should be found once and stay: {kinds}')
        run.answers('request')


link_forwarded.only = 'px4'


def link_forwarded_one_port(run):
    """The same with both channels on one port. That the vehicle itself counts as two there is another matter (#155), and is
    not judged here"""
    with second_channel(run, run.ports.app) as second:
        run.connect()
        own_come_back(run, second)


link_forwarded_one_port.only = 'px4'


class LosesThreeOfTen(Loss):
    """Of what the autopilot sends, by its number. Not the heartbeat: the way itself stays"""
    count = 0

    def loses(self, message):
        lost = sender_of(message) == (VEHICLE, 1) and message.get_type() not in ('HEARTBEAT', 'BAD_DATA') and message.get_seq() % 10 in (3, 5, 8)
        self.count += lost
        return lost


def link_loss_per_way(run):
    """PX4 on two channels, each with numbers of its own, on one port: what each way loses is counted for itself (#155)"""
    def ways(state):
        return sorted(state['vehicles'][0]['ways'], key=lambda way: way['messages_lost'])

    with second_channel(run, run.ports.app) as second:
        run.connect()
        run.wait('both ways are known', lambda state: len(ways(state)) == 2, 5)
        time.sleep(8)
        state = run.state()
        for way in ways(state):
            run.check(way['messages_received'] > 100 and way['messages_lost'] == 0 and way['loss_percent'] == 0, f'nothing is lost: {way}')
        vehicle = state['vehicles'][0]
        run.check(vehicle['messages_lost'] == 0 and vehicle['loss_percent'] == 0, f'nothing is lost: {vehicle}')

        rule = LosesThreeOfTen()
        second.use(rule)
        time.sleep(8)
        whole, bad = ways(run.state())
        run.check(whole['messages_lost'] == 0 and whole['loss_percent'] == 0, f'nothing is lost on this way: {whole}')
        run.check(25 < bad['loss_percent'] < 35, f'3 of 10 are lost on this way: {bad}')
        second.use(Loss())
        run.check(rule.count > 100, f'only {rule.count} messages were lost, so this proves too little')
        # What is lost shows only with the next one
        run.wait(f'{rule.count} lost messages are counted', lambda state: [way['messages_lost'] for way in ways(state)] == [0, rule.count], 5)


link_loss_per_way.only = 'px4'


class TcpToUdp:
    """The first link of ArduPilot, which speaks TCP, for a proxy, which speaks UDP"""

    def __init__(self, simulator, port):
        self.tcp = simulator.connect()
        self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp.connect(('127.0.0.1', port))
        self.stopping = False
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        while not self.stopping:
            for ready in select.select([self.tcp, self.udp], [], [], 0.02)[0]:
                with contextlib.suppress(ConnectionError):
                    data = ready.recv(65535)
                    (self.udp.send if ready is self.tcp else self.tcp.sendall)(data)

    def close(self):
        self.stopping = True
        self.thread.join(2)
        self.tcp.close()
        self.udp.close()


@contextlib.contextmanager
def second_way(run, engine_port):
    """The same vehicle on its other link, the one of read_heartbeat(), and that leads to this port of the engine. Gives its proxy"""
    bridge = None
    if run.vehicle.name == 'px4':
        proxy = Recorder(run.ports.reader_udp, engine_port)
    else:
        proxy = Recorder(run.ports.app + 6, engine_port)            # not taken by Ports
        bridge = TcpToUdp(run.simulator, run.ports.app + 6)
    try:
        yield proxy
    finally:
        if bridge:
            bridge.close()
        proxy.close()
        write_log(proxy, run.work / 'link-other.log')
        if proxy.error:
            run.wrong(f'the other proxy: {proxy.error!r}')


@contextlib.contextmanager
def second_vehicle(run):
    """Another one with the same id, on ports of its own. Gives its proxy and the port of the engine"""
    ports, work = Ports(run.ports.instance + 1), run.work / 'other'
    work.mkdir()
    simulator = run.vehicle(run.work.parent / 'files', work, ports)
    proxy = None
    try:
        proxy = Recorder(ports.vehicle, ports.app)
        read_heartbeat(simulator)
        yield proxy, ports.app
    finally:
        if proxy:
            proxy.close()
            write_log(proxy, run.work / 'link-other.log')
            if proxy.error:
                run.wrong(f'the other proxy: {proxy.error!r}')
        simulator.close()


class Copier:
    """A router that sends what comes from the vehicle on a second way too, byte for byte, and what comes back there to the vehicle"""

    def __init__(self, proxy, port):
        self.proxy = proxy
        self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp.connect(('127.0.0.1', port))
        self.stopping = False
        self.take, proxy._take = proxy._take, self._both
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _both(self, direction, data):
        """Before anything is lost on the first way"""
        if direction == TO_APP:
            with contextlib.suppress(ConnectionError):
                self.udp.send(data)
        self.take(direction, data)

    def _run(self):
        while not self.stopping:
            if select.select([self.udp], [], [], 0.02)[0]:
                with contextlib.suppress(ConnectionError):
                    self.proxy.vehicle_side.sendto(self.udp.recv(65535), self.proxy.vehicle)

    def close(self):
        self.proxy._take = self.take
        self.stopping = True
        self.thread.join(2)
        self.udp.close()


def ask_for_telemetry(run):
    """As the app does. An ArduPilot that nobody has asked sends one message a second besides its heartbeat"""
    if run.vehicle.name == 'arducopter':
        request = mavlink.MAVLink_request_data_stream_message(VEHICLE, 1, mavlink.MAV_DATA_STREAM_ALL, 4, 1)
        run.proxy.vehicle_side.sendto(request.pack(mavlink.MAVLink(None, srcSystem=GCS - 1, srcComponent=COMPONENT)), run.proxy.vehicle)
        time.sleep(3)


@contextlib.contextmanager
def copied_way(run):
    """All that the vehicle sends comes to the same port of the engine from a second address. Gives the proxy of that way"""
    port = run.ports.app + 7                    # not taken by Ports
    proxy = Recorder(port, run.ports.app)
    copier = Copier(run.proxy, port)
    try:
        yield proxy
    finally:
        copier.close()
        proxy.close()
        write_log(proxy, run.work / 'link-other.log')
        if proxy.error:
            run.wrong(f'the other proxy: {proxy.error!r}')


def kinds_of(state):
    return [event['kind'] for event in state['events']]


def link_two_ports(run):
    """One vehicle on two ports: it is one, and stays so. When the way that is used dies in both directions, the other one takes its place"""
    port = run.ports.app + 7                    # not taken by Ports
    with second_way(run, port) as other:
        run.connect()
        run.connect(udp_port=port)
        time.sleep(15)
        for name, proxy in (('first', run.proxy), ('other', other)):
            answers = sum(s.name == 'TIMESYNC' and s.component == 1 for s in proxy.since(0, TO_APP))
            run.check(answers >= 10, f'the {name} way: {answers} answers to TIMESYNC, so this proves too little')
        state = run.state()
        run.check(sorted(kinds_of(state)) == ['LinkOpened', 'LinkOpened', 'VehicleFound'], f'one vehicle should be found once and stay: {kinds_of(state)}')
        run.check(not state['vehicles'][0]['same_id'], 'one vehicle is taken for two')
        run.answers('request on two ways')
        first = state['vehicles'][0]['link']
        run.proxy.cut = True
        state = run.wait('the other link is used', lambda s: s['vehicles'][0]['link'] != first, 6)
        run.check(kinds_of(state)[3:] == ['LinkChanged'], f'events: {kinds_of(state)}')
        run.answers('request on the other way')
        run.proxy.cut = False
        time.sleep(12)
        state = run.state()
        run.check(kinds_of(state)[3:] == ['LinkChanged'], f'when the first way is back nothing should change: {kinds_of(state)}')
        run.answers('request when the first way is back')


def link_not_heard(run):
    """One vehicle on two ports, and only the way to it dies on the one that is used: its heartbeat still comes, and the other way is taken
    (#200). Twice, so that it goes there and back"""
    port = run.ports.app + 7                    # not taken by Ports
    with second_way(run, port) as other:
        run.connect()
        proxies = {run.state()['vehicles'][0]['link']: run.proxy}
        run.connect(udp_port=port)
        time.sleep(8)
        for number in (1, 2):
            used = run.state()['vehicles'][0]['link']
            proxy = proxies.setdefault(used, other)
            proxy.mute = True
            start = time.monotonic()
            state = run.wait(f'{number}: the other link is used', lambda s: s['vehicles'][0]['link'] != used, 6)
            took = time.monotonic() - start
            run.check(took >= 2, f'{number}: changed after {took:.1f} s, at the first answer that was missing')
            run.answers(f'{number}: request on the other way')
            beats = [s for s in proxy.since(start, TO_APP) if s.name == 'HEARTBEAT' and s.component == 1]
            run.check(len(beats) >= 2, f'{number}: {len(beats)} heartbeats on the way that does not reach the vehicle, so this proves nothing')
            proxy.mute = False
            time.sleep(8)
            state = run.state()
            run.check(kinds_of(state)[3:] == ['LinkChanged'] * number, f'{number}: events: {kinds_of(state)}')
            run.answers(f'{number}: request when the way is whole again')


def link_not_heard_after_silence(run):
    """One vehicle on two ports. Both ways are silent for so long that the engine does not know any more who is there; then the one that
    is used is back, but does not reach the vehicle, which cannot say its number there. The other way is taken all the same (#232)"""
    port = run.ports.app + 7                    # not taken by Ports
    with second_way(run, port) as other:
        run.connect()
        used = run.state()['vehicles'][0]['link']
        run.connect(udp_port=port)
        time.sleep(8)
        run.check(run.state()['vehicles'][0]['link'] == used, 'the first link should still be used')
        # The one that is used last, and after one more heartbeat: were both lost at the same moment, it would be chance whether the
        # engine still goes to the other one
        start = time.monotonic()
        other.cut = True
        while not any(s.name == 'HEARTBEAT' and s.component == 1 for s in run.proxy.since(start, TO_APP)):
            if time.monotonic() - start > 5:
                raise Failed('no heartbeat on the link that is used')
            time.sleep(0.02)
        run.proxy.cut = True
        run.wait('the vehicle is lost', lambda s: s['vehicles'][0]['lost'], 6)
        time.sleep(4)
        run.proxy.mute = True
        run.proxy.cut = False
        run.wait('the vehicle is heard again, on the link that does not reach it', lambda s: not s['vehicles'][0]['lost'], 5)
        run.check(run.state()['vehicles'][0]['link'] == used, 'the link that does not reach the vehicle should be the one that is used, or this proves nothing')
        start = time.monotonic()
        other.cut = False
        state = run.wait('the other link is used', lambda s: s['vehicles'][0]['link'] != used, 8)
        run.check(kinds_of(state)[3:] == ['VehicleLost', 'VehicleBack', 'LinkChanged'], f'events: {kinds_of(state)}')
        run.check(not state['vehicles'][0]['deaf'], 'the vehicle hears us on this link')
        beats = [s for s in run.proxy.since(start, TO_APP) if s.name == 'HEARTBEAT' and s.component == 1]
        run.check(len(beats) >= 2, f'{len(beats)} heartbeats on the way that does not reach the vehicle, so this proves nothing')
        run.answers('request on the other way')


def link_two_vehicles(run):
    """Two vehicles with one id, each on a port of its own. In simulation they have the same number of the hardware too, so only
    their clocks tell. Nothing is sent to them, also when the first one is gone: the other one must not get its commands (#199)"""
    def refused(when):
        answer = run.app.ask('request_message', 10, system=1, message=mavlink.MAVLINK_MSG_ID_SYSTEM_TIME)
        run.check(answer.get('error') == 'two vehicles have this id', f'{when}: a command should be refused: {answer}')

    with second_vehicle(run) as (_, port):
        run.connect()
        run.connect(udp_port=port)
        state = run.wait('two vehicles are noticed', lambda s: s['vehicles'][0]['same_id'], 10)
        run.check(kinds_of(state)[-1] == 'SameIdOnLink', f'events: {kinds_of(state)}')
        refused('both are there')
        used = state['vehicles'][0]['link']
        run.proxy.cut = True
        end = time.monotonic() + 12
        while time.monotonic() < end:
            refused('the first one is gone')
            time.sleep(0.5)
        state = run.state()
        run.check(state['vehicles'][0]['link'] == used and state['vehicles'][0]['lost'], f'the other vehicle takes its place: {state["vehicles"]}')
        run.check('LinkChanged' not in kinds_of(state) and 'SameIdEnded' not in kinds_of(state), f'events: {kinds_of(state)}')
        run.proxy.cut = False
        run.wait('the first one is back', lambda s: not s['vehicles'][0]['lost'], 5)
        time.sleep(5)
        refused('both are there again')


def link_two_addresses(run):
    """One vehicle that a router sends on two ways to one port, the second one late and with losses: it is one, commands go to it over
    one of them, and when either way dies the other one is enough (#155)"""
    found = ['LinkOpened', 'VehicleFound']

    def commands(when, count=5):
        for number in range(count):
            start = time.monotonic()
            run.answers(f'{when}, request {number + 1}')
            went = [s.name for proxy in (run.proxy, other) for s in proxy.since(start, TO_VEHICLE)].count('COMMAND_LONG')
            run.check(went == 1, f'{when}: the command went {went} times to the vehicle')

    ask_for_telemetry(run)
    with copied_way(run) as other:
        other.disorder({TO_APP: Disorder(seed=1, delay=100, jitter=200)})
        rule = LosesThreeOfTen()
        other.use(rule)
        run.connect()
        run.wait('both ways are known', lambda state: len(state['vehicles'][0]['ways']) == 2, 5)
        time.sleep(3)
        commands('both ways')
        time.sleep(12)
        state = run.state()
        run.check(kinds_of(state) == found and not state['vehicles'][0]['same_id'], f'one vehicle should be found once and stay: {kinds_of(state)}')
        run.check(rule.count > 100, f'only {rule.count} messages were lost on the second way, so this proves too little')
        for name, proxy in (('first', run.proxy), ('second', other), ('first', run.proxy)):
            other.use(Loss())                   # a request is sent once, and the answer to it must not be lost on the only way
            proxy.cut = True
            time.sleep(6)                       # an address counts as silent after 5 s (Engine.h: silentAfter)
            commands(f'the {name} way is gone')
            proxy.cut = False
            other.use(LosesThreeOfTen())
            time.sleep(8)
            commands(f'the {name} way is back')
            state = run.state()
            run.check(kinds_of(state) == found, f'when the {name} way goes and comes back nothing should be said: {kinds_of(state)}')


def link_two_vehicles_one_port(run):
    """The other side of link-two-addresses: two vehicles with one id on one port, each from its own address. They do not count as one
    on two ways: it is said, and nothing is sent to them as long as both are there, also when both fall silent for longer than the 5 s after
    which an address does not count any more (#304). When only one comes back, that one gets commands again"""
    def refused(seconds, when):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            answer = run.app.ask('request_message', 10, system=1, message=mavlink.MAVLINK_MSG_ID_SYSTEM_TIME)
            run.check(answer.get('error') == 'two vehicles have this id', f'{when}: a command should be refused: {answer}')
            time.sleep(0.5)

    ask_for_telemetry(run)
    with second_vehicle(run) as (other, _):
        other.app = run.proxy.app
        run.connect()
        run.wait('two vehicles are noticed', lambda s: s['vehicles'][0]['same_id'], 10)
        start = time.monotonic()
        refused(30, 'both are there')
        for name, proxy in (('first', run.proxy), ('other', other)):
            sent = [s.name for s in proxy.since(start, TO_VEHICLE) if s.name == 'COMMAND_LONG']
            beats = sum(s.name == 'HEARTBEAT' and s.component == 1 for s in proxy.since(start, TO_APP))
            run.check(not sent, f'the {name} vehicle got {len(sent)} commands')
            run.check(beats >= 20, f'the {name} vehicle: {beats} heartbeats, so this proves too little')
        state = run.state()
        run.check(state['vehicles'][0]['same_id'] and 'SameIdEnded' not in kinds_of(state), f'events: {kinds_of(state)}')

        start = time.monotonic()
        run.proxy.cut = other.cut = True
        refused(8, 'both are silent')
        run.proxy.cut = other.cut = False
        refused(10, 'both are back')
        for name, proxy in (('first', run.proxy), ('other', other)):
            sent = [s.name for s in proxy.since(start, TO_VEHICLE) if s.name == 'COMMAND_LONG']
            run.check(not sent, f'the {name} vehicle got {len(sent)} commands when both were silent, or after that')
        state = run.state()
        run.check(kinds_of(state).count('SameIdOnLink') == 1 and 'SameIdEnded' not in kinds_of(state), f'events after the silence: {kinds_of(state)}')

        run.proxy.cut = other.cut = True
        refused(8, 'both are silent again')
        other.cut = False
        refused(3, 'only one is back, for less than 5 s')
        run.wait('only one is left', lambda s: not s['vehicles'][0]['same_id'], 10)
        start = time.monotonic()
        run.answers('only one is left')
        went = [s.name for s in other.since(start, TO_VEHICLE)].count('COMMAND_LONG')
        run.check(went == 1, f'the command went {went} times to the one that is back')


SCENARIOS = {f.__name__.replace('_', '-'): f for f in (link_found, link_connect, link_heartbeat, link_delay, link_disorder, link_cut,
                                                        link_one_way, link_tcp, link_serial, link_forwarded, link_forwarded_one_port,
                                                        link_loss_per_way, link_two_ports, link_two_vehicles, link_not_heard,
                                                        link_not_heard_after_silence, link_two_addresses, link_two_vehicles_one_port)}


def write_log(proxy, path):
    path.write_text(''.join(f'{s.time:.3f} {d:10} {s.system}/{s.component} {s.name}{" cut" if s.cut else ""}\n'
                            for s, d in sorted((s, d) for d, all_seen in proxy.seen.items() for s in all_seen)))


def run_one(scenario, app_path, vehicle, files, work, ports):
    simulator = proxy = app = run = None
    problems = []
    try:
        simulator = vehicle(files, work, ports)
        proxy = Recorder(ports.vehicle, ports.app)
        read_heartbeat(simulator)           # ArduPilot begins only when somebody has opened its first link
        app = App(app_path, work, getattr(scenario, 'arguments', ()))
        run = Run(vehicle, simulator, proxy, app, ports, work)
        scenario(run)
    except (Failed, Unreadable, OSError, subprocess.TimeoutExpired, KeyError, IndexError) as error:
        problems.append(f'{type(error).__name__}: {error}')
    finally:
        if run:
            problems = run.problems + problems
            app, simulator = run.app, run.simulator         # a scenario may have started them again
        if app and not app.close():
            problems.append('the app did not end by itself')
        if proxy:
            proxy.close()
            if proxy.error:
                problems.append(f'proxy: {proxy.error!r}')
            write_log(proxy, work / 'link.log')
        if simulator:
            simulator.close()
    return problems


def main(scenarios, description):
    parser = argparse.ArgumentParser(description=description, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('app', type=pathlib.Path)
    parser.add_argument('scenarios', nargs='*', choices=[*scenarios, []], help='all when none is given')
    parser.add_argument('--work', type=pathlib.Path, default=pathlib.Path('link-work'))
    parser.add_argument('--vehicle', choices=VEHICLES, default='arducopter')
    parser.add_argument('--arducopter', type=pathlib.Path, metavar='FILE')
    parser.add_argument('--px4', type=pathlib.Path, metavar='DIR')
    parser.add_argument('--instance', type=int, default=0, choices=range(20), metavar='0..19',
                        help='of the ports; link-two-vehicles and link-two-vehicles-one-port also take the next one')
    arguments = parser.parse_args()
    vehicle = VEHICLES[arguments.vehicle]
    work = arguments.work.resolve()
    (work / 'files').mkdir(parents=True, exist_ok=True)
    vehicle.fetch(work / 'files', getattr(arguments, vehicle.name))
    bad = 0
    for name in arguments.scenarios or scenarios:
        only = getattr(scenarios[name], 'only', arguments.vehicle)
        if only != arguments.vehicle:
            print(f'{name}: not run, it is for {only}', flush=True)
            continue
        folder = work / name
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir()
        start = time.monotonic()
        problems = run_one(scenarios[name], arguments.app.resolve(), vehicle, work / 'files', folder, Ports(arguments.instance))
        for problem in problems:
            print(f'  WRONG {problem}')
        print(f'{name}: {"FAILED" if problems else "passed"} in {time.monotonic() - start:.0f} s', flush=True)
        bad += bool(problems)
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main(SCENARIOS, __doc__)
