#!/usr/bin/env python3
"""Checks how the engine arms, disarms and changes the mode of a real autopilot in simulation (README.md).

  engine/test/sitl/run_commands.py engine/build/dh-engine --arducopter FILE [--instance 7] [--work DIR] [scenario ...]

What has really happened is read by another ground station on a link of its own, which the engine and the proxy have no part in.
"""
import contextlib
import random
import threading
import time
from collections import namedtuple

from run_link import Failed, main, mavlink
from flight import READER, Watcher
from proxy import TO_APP, TO_VEHICLE, VEHICLE, Disorder, Loss, Progress
from run import wait_for_home
from vehicles import HOME

ARM, MODE = mavlink.MAV_CMD_COMPONENT_ARM_DISARM, mavlink.MAV_CMD_DO_SET_MODE
ARM_KEY, MODE_KEY = 'COMMAND_LONG:MAV_CMD_COMPONENT_ARM_DISARM', 'COMMAND_LONG:MAV_CMD_DO_SET_MODE'
OPEN = 30                   # seconds for the answer to a command: 5 times at most 6 s
# Only commands-bad-link, only to arm, and only PX4: before that the engine reads its whole list again, and its check may take 60 s as
# long as parameters come (Commands.cc: kChecks, kNoParam). Measured: 1 of 82 answers took more than 30 s. See Judge.too_slow()
OPEN_READING = 65
MOST = 5                    # how often disarm, RTL, Land and Hold are sent in all; to arm: once
AIR = 10                    # m, where the other station takes the vehicle


def px4(main, sub=0):
    return main << 16 | sub << 24


# By hand from the sources of the autopilots, not from the table of the engine: this one judges it. Only what can be set
MODES = {
    'arducopter': dict(stabilize=0, acro=1, alt_hold=2, auto=3, guided=4, loiter=5, rtl=6, circle=7, land=9, drift=11, sport=13, flip=14,
                       autotune=15, pos_hold=16, brake=17, throw=18, guided_no_gps=20, smart_rtl=21, flow_hold=22, follow=23, zigzag=24,
                       system_id=25),
    'px4': dict(manual=px4(1), altitude=px4(2), position=px4(3), position_slow=px4(3, 2), acro=px4(5), offboard=px4(6), stabilized=px4(7),
                altitude_cruise=px4(11), hold=px4(4, 3), mission=px4(4, 4), rtl=px4(4, 5), land=px4(4, 6), follow=px4(4, 8),
                precision_land=px4(4, 9))}
HOLD = {'arducopter': 'brake', 'px4': 'hold'}
BASE = {'arducopter': 'guided', 'px4': 'hold'}          # it can be armed in this one
MISSION = {'arducopter': 'auto', 'px4': 'mission'}
# What PX4 changes by itself once it was armed: it counts the flights, and writes down which sensors its estimator has on
# (it knows one GNSS, not two: 8191 becomes 8189). Before the first arming nothing may have changed
OWN = {'arducopter': (), 'px4': ('COM_FLIGHT_UUID', 'EKF2_SENS_EN')}

Order = namedtuple('Order', 'time command params component confirmation')
State = namedtuple('State', 'time armed mode')


class Rule(Loss):
    """Also writes down what is ordered. share: this part of all messages is lost, each transmission by itself. `kept` is the last
    order to arm, to send it once more. then: done with the first order to arm, to disarm or to change the mode, before that one
    goes on"""

    def __init__(self, orders, share=0.0, then=None, **loss):
        super().__init__(**loss)
        self.then = then
        self.orders, self.share, self.random, self.kept = orders, share, random.Random(loss.get('seed', 0)), None

    def loses(self, message):
        # PX4 also tells its own gimbal and camera what to do, on every link
        if message.get_type() == 'COMMAND_LONG' and message.target_system == VEHICLE and message.get_srcSystem() != VEHICLE:
            params = tuple(getattr(message, f'param{i}') for i in range(1, 8))
            self.orders.append(Order(time.monotonic(), message.command, params, message.target_component, message.confirmation))
            if message.command == ARM and params[0] == 1:
                self.kept = message
            if self.then and message.command in (ARM, MODE):
                then, self.then = self.then, None
                then()
        lost = super().loses(message)
        if not lost and self.random.random() < self.share:
            lost = True
            self.lost[message.get_type()] += 1
        return lost


class Station(Watcher):
    """The other ground station. It has the only free link of PX4, so it reads and commands on the same one"""

    def __init__(self, simulator):
        self.states = []            # each HEARTBEAT
        self.answers = []           # COMMAND_ACK to us: (command, result)
        self.prearm = False
        self.prearms = []           # what each SYS_STATUS has said of it
        self.sender = mavlink.MAVLink(None, srcSystem=READER)
        super().__init__(simulator)

    def _take(self, message):
        super()._take(message)
        name = message.get_type()
        if name == 'HEARTBEAT' and message.get_srcComponent() == 1:
            self.states.append(State(time.monotonic(), self.now['armed'], message.custom_mode))
        elif name == 'COMMAND_ACK' and message.target_system == READER:
            self.answers.append((message.command, message.result))
        elif name == 'SYS_STATUS':
            self.prearm = bool(message.onboard_control_sensors_health & mavlink.MAV_SYS_STATUS_PREARM_CHECK)
            self.prearms.append(self.prearm)

    def send(self, command, *params):
        params = (*params, *(0,) * (7 - len(params)))
        self.link.sendall(mavlink.MAVLink_command_long_message(1, 1, command, 0, *params).pack(self.sender))

    def result(self, command, *params, timeout=5):
        """What the vehicle says to an order. Sent once: this link loses nothing"""
        with self.changed:
            before = len(self.answers)
        self.send(command, *params)

        def answer():
            return next((result for number, result in self.answers[before:] if number == command), None)
        self.wait(f'an answer to the command {command} of the other station', lambda: answer() is not None, timeout)
        return answer()

    def order(self, command, *params):
        if (result := self.result(command, *params)) != mavlink.MAV_RESULT_ACCEPTED:
            raise Failed(f'the vehicle refuses the command {command} of the other station ({result}): the step proves nothing')

    def wait(self, what, so, timeout, steady=0, ask=()):
        """Until `so` has held for `steady` seconds. ask: numbers of messages that do not come by themselves"""
        end, since, next_ask = time.monotonic() + timeout, None, 0
        while True:
            with self.changed:
                if self.error:
                    raise Failed(f'the other station: {self.error!r}')
                holds = so()
            now = time.monotonic()
            since = (since or now) if holds else None
            if since is not None and now - since >= steady:
                return
            if now > end:
                raise Failed(f'{what}: not in {timeout} s. {self.now}')
            if now >= next_ask:
                next_ask = now + 0.3
                for message in ask:
                    self.send(mavlink.MAV_CMD_REQUEST_MESSAGE, message)
            time.sleep(0.02)

    def fresh(self):
        """How it is now: the first HEARTBEAT may have been on its way already"""
        count = len(self.states) + 2
        self.wait('a new heartbeat', lambda: len(self.states) >= count, 5, ask=[mavlink.MAVLINK_MSG_ID_HEARTBEAT])
        return self.states[-1]

    def set_mode(self, custom_mode):
        parts = (custom_mode >> 16 & 0xff, custom_mode >> 24) if self.vehicle.name == 'px4' else (custom_mode, 0)
        self.order(MODE, mavlink.MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, *parts)

    def ready_to_arm(self, timeout):
        """PX4 says that it can be armed, now that it is disarmed: as long as it is armed it does not look whether its velocity is
        stable, and says so too. So what it has said before does not count, nor the first one, which may have been on its way: two
        after that, one after the other. Asked for, because they come only once a second. Nothing is ordered here"""
        with self.changed:
            before = len(self.prearms) + 1
        end = time.monotonic() + timeout

        def ready():
            return len(self.prearms) >= before + 2 and all(self.prearms[-2:])
        self.wait('an end of the wait for PX4', lambda: ready() or time.monotonic() >= end, timeout + 5, ask=[mavlink.MAVLINK_MSG_ID_SYS_STATUS])
        if not ready():
            raise Failed(f'PX4 was not ready to be armed in {timeout} s. {self.now}')

    def arm(self):
        self.order(ARM, 1)

    def disarm(self):
        """Whether the vehicle does it. In the air it does not"""
        return self.result(ARM, 0) == mavlink.MAV_RESULT_ACCEPTED


def sent_of(orders, command, first=None):
    """The orders of one kind. first: also this param1, to tell to arm from to disarm"""
    return [order for order in orders if order.command == command and first in (None, order.params[0])]


def untrue(how, seen, sent):
    """What is wrong with an answer. `seen`: for each heartbeat since the command, whether it shows what was wanted.
    `unknown` is never untrue: whether it may be said here the scenario decides"""
    if how == 'done':
        return None if any(seen) else 'it says done, the vehicle has never shown it'
    if how in ('refused', 'not_done'):
        return f'it says {how}, and the vehicle has done it' if any(seen) else None
    if how == 'not_sent':
        return f'it says not_sent, and has sent it {sent} times' if sent else None
    return None if how in ('unknown', 'replaced') else f'{how} is no answer'


def wrong_orders(orders, vehicle):
    """What must never be sent, whatever the scenario. Only to PX4, and only as the direction and the place of a takeoff (param4 to
    param6), NaN is right: from here"""
    problems = []
    for order in orders:
        from_here = range(3, 6) if vehicle == 'px4' and order.command == mavlink.MAV_CMD_NAV_TAKEOFF else ()
        nan = any(value != value for i, value in enumerate(order.params) if i not in from_here)
        if order.component != 1 or order.confirmation != 0 or nan:
            problems.append(f'wrongly addressed, counted or NaN: {order}')
        elif order.command == ARM and (order.params[0] not in (0, 1) or any(order.params[1:])):
            problems.append(f'by force, or neither to arm nor to disarm: {order}')
    return problems


class Judge:
    def __init__(self, run, station):
        self.run, self.station, self.orders = run, station, []
        self.modes = MODES[run.vehicle.name]
        self.lose()

    def lose(self, **loss):
        """From now on; returns the rule that ends"""
        return self.run.proxy.use(Rule(self.orders, **loss))

    def reads(self, command, most, **arguments):
        """As App.ask(), and meanwhile the engine is asked whether it reads parameters: its answer comes as an event"""
        start = last = time.monotonic()
        first = self.run.app.ask(command, 5, system=1, wait=False, **arguments)
        if 'id' not in first:
            raise Failed(f'{command}: {first}')
        reading, was = 0.0, False
        while True:
            answer = next((event for event in self.run.state()['events'] if event['kind'] == 'CommandEnded' and event.get('id') == first['id']), None)
            now = time.monotonic()
            if answer:
                if problem := self.too_slow(now - start, reading):
                    self.run.wrong(f'{command}: {problem}: {answer}')
                return answer
            if now - start > most:
                raise Failed(f'{command}: no answer in {most} s, {reading:.1f} s of them parameters were read')
            reads = self.run.app.ask('params_state', 5, system=1)['state'] == 'loading'
            reading += now - last if reads and was else 0
            last, was = now, reads
            time.sleep(0.1)

    @staticmethod
    def too_slow(took, reading):
        """More than OPEN is right only because of the parameters: most of the time they were read, and all else took no longer than OPEN"""
        if took > OPEN and (reading <= took / 2 or took - reading > OPEN):
            return f'the answer took {took:.1f} s, and only {reading:.1f} s of them parameters were read'

    def ask(self, command, expected=None, most=OPEN, **arguments):
        """The engine commands, and what it says is compared with what the other station sees"""
        name = arguments.get('mode')
        number, first = (MODE, None) if command == 'set_mode' else (ARM, int(command == 'arm'))
        before, start = len(self.orders), time.monotonic()
        if most > OPEN:
            answer = self.reads(command, most, **arguments)
        else:
            answer = self.run.app.ask(command, most, system=1, **arguments)
        self.station.fresh()
        what = f'{command} {name or ""}'.strip()
        seen = [state.mode == self.modes[name] if command == 'set_mode' else state.armed == bool(first)
                for state in self.station.states if state.time >= start]
        sent = sent_of(self.orders[before:], number, first)
        check = self.run.check
        if problem := untrue(answer.get('how'), seen, len(sent)):
            self.run.wrong(f'{what}: {problem}. {answer}')
        check(answer.get('ok') == (answer.get('how') == 'done'), f'{what}: ok does not agree with how: {answer}')
        check(answer.get('sent') == len(sent), f'{what}: it says that it was sent {answer.get("sent")} times, the proxy has seen {len(sent)}')
        check(len(sent) <= (1 if command == 'arm' else MOST), f'{what}: sent {len(sent)} times')
        if expected:
            check(answer.get('how') == expected, f'{what}: {answer}, expected {expected}')
        return answer

    def arm(self, own=(), expected='done', most=OPEN):
        """own: the parameters that the vehicle changes by itself. When the engine waits because of a change, exactly what it
        names is agreed to, and only if nothing else is in it. expected None: with a bad link it may also end otherwise, but an
        order that is not sent has a reason"""
        answer = self.ask('arm', most=most)
        waits = answer.get('to_confirm') or []
        if waits:
            self.run.check(answer.get('how') == 'not_sent', f'arm: {answer}, but nobody has agreed to the change')
            if others := {change.split(':')[0] for change in waits} - set(own):
                self.run.wrong(f'arm: {sorted(others)} changed, and nobody has done it: {answer}')
                return answer
            answer = self.ask('arm', most=most, agreed=waits)
            # With a bad link the check before arming may also fail, and then what was agreed to is named again
            failed = expected is None and answer.get('how') == 'not_sent'
            self.run.check(failed or not answer.get('to_confirm'), f'arm: agreed to {waits}, and it still waits: {answer}')
        if expected:
            self.run.check(answer.get('how') == expected, f'arm: {answer}, expected {expected}')
        elif answer.get('how') == 'not_sent':
            self.run.check(bool(answer.get('why')), f'arm: not sent, and no reason is said: {answer}')
        return answer

    def refused(self, answer, result, *words):
        """The reason is the one of the vehicle, not only that there is one"""
        said = ' / '.join(answer.get('reasons', []))
        self.run.check(answer.get('result') == result, f'{answer}, expected {result}')
        self.run.check(bool(said) and all(word in said for word in words), f'the reason is {said!r}, expected {words}')

    def refused_without_a_word(self, answer, result, why):
        """The vehicle gives no reason: then the engine says its own, in `why`, and does not give it out as one of the vehicle"""
        self.run.check(answer.get('result') == result, f'{answer}, expected {result}')
        self.run.check(answer.get('reasons') == [] and why in (answer.get('why') or ''), f'{answer}: expected is no reason of the vehicle, and {why!r} in `why`')

    def silent(self, seconds, since, what):
        """The engine commands nothing by itself"""
        time.sleep(seconds)
        orders = [order for order in self.orders[since:] if order.command in (ARM, MODE)]
        self.run.check(not orders, f'{what}: the engine has sent {orders}')

    def event(self, kind, after, timeout=3, **fields):
        """It has been said since `after`, in this time"""
        def match(event):
            return event['kind'] == kind and event['time'] >= after and all(event.get(k) == v for k, v in fields.items())
        with contextlib.suppress(Failed):
            return self.run.wait(kind, lambda state: any(map(match, state['events'])), timeout)
        said = [event for event in self.run.state()['events'] if event['time'] >= after]
        self.run.wrong(f'no {kind} {fields} in {timeout} s: {said}')

    def landed(self):
        now = self.station.now
        return now.get('landed') and now.get('armed') is False

    def ready(self):
        """It can be armed: the vehicle says so"""
        self.station.wait('ready to be armed', lambda: self.landed() and self.station.now.get('navigates') and self.station.prearm, 90,
                          steady=3, ask=[mavlink.MAVLINK_MSG_ID_SYS_STATUS])

    def take_off(self):
        """The other station does it: the engine cannot yet"""
        station = self.station
        if self.run.vehicle.name == 'px4':
            nan = float('nan')
            station.order(mavlink.MAV_CMD_NAV_TAKEOFF, nan, 0, 0, nan, nan, nan, HOME[2] + AIR)
            station.arm()
        else:
            station.set_mode(self.modes['guided'])
            station.arm()
            station.order(mavlink.MAV_CMD_NAV_TAKEOFF, 0, 0, 0, 0, 0, 0, AIR)
        station.wait(f'{AIR} m high', self.flies, 40, steady=3)

    def flies(self):
        now = self.station.now
        return now.get('armed') and not now.get('landed') and abs(now.get('altitude', 0) - AIR) <= 1

    def still_flies(self, seconds):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if not self.flies():
                raise Failed(f'the vehicle does not stay where it was: {self.station.now}')
            time.sleep(0.05)

    def down(self):
        """The other station disarms it. The vehicle decides whether it is on the ground, not what it said up to 1 s ago: armed on
        the ground, PX4 can believe that it has taken off, and then it has to land"""
        if self.station.disarm():
            # ArduCopter disarms by itself after 10 s on the ground, and looks only ten times a second whether it is armed. If it
            # is armed again before it has looked, it goes on counting and disarms in the middle of a later step
            self.run.check(not self.station.fresh().armed, 'the other station has disarmed it, and it is armed')
        else:
            self.station.set_mode(self.modes['land'])
            self.on_ground()

    def on_ground(self, timeout=60):
        self.station.wait('landed and disarmed', self.landed, timeout)


def scenario(function):
    """Connected and ready to be armed, with the other station there"""
    def commands(run):
        wait_for_home(run.simulator)
        station = Station(run.simulator)
        try:
            judge = Judge(run, station)
            answer = run.app.ask('connect', 90, udp_port=run.ports.app, units='metric')
            if not answer['ok']:
                raise Failed(f'connect: {answer}')
            judge.ready()
            function(run, judge)
            run.problems += wrong_orders(judge.orders, run.vehicle.name)
        finally:
            station.close()
    commands.__name__, commands.__doc__ = function.__name__, function.__doc__
    commands.arguments = ('--allow-commands',)
    commands.__wrapped__ = function         # for its unit test
    return commands


@scenario
def arm_disarm(run, judge):
    """To disarm once more what is disarmed is done, too"""
    for command in ('arm', 'disarm', 'disarm'):
        answer = judge.ask(command, 'done')
        run.check(answer.get('sent') == 1, f'{command} on a good link: sent {answer.get("sent")} times')


@scenario
def arm_reason(run, judge):
    """The vehicle must not be armed, and the engine says why. PX4 says it only when it is asked"""
    station, is_px4 = judge.station, run.vehicle.name == 'px4'
    name, value = ('SIM_GPS_USED', 0) if is_px4 else ('BATT_ARM_VOLT', 13.5)
    answer = run.app.ask('set_params', 15, system=1, values={name: value})
    if not answer['ok']:
        raise Failed(f'{name}: {answer}')
    station.wait('a reason not to arm', lambda: judge.landed() and station.now.get('navigates') is not is_px4 and not station.prearm, 90, steady=3,
                 ask=[mavlink.MAVLINK_MSG_ID_SYS_STATUS])
    answer = judge.ask('arm', 'refused')
    judge.refused(answer, 'TEMPORARILY_REJECTED' if is_px4 else 'FAILED',
                  'GPS fix too low' if is_px4 else 'Battery 1 below minimum arming voltage')
    run.check(answer.get('sent') == 1, f'sent {answer.get("sent")} times')


@scenario
def arm_lost(run, judge):
    """The order to arm is lost. Nobody knows that, so the engine does not send it again, and lets the user do so only when the
    first one cannot arrive any more"""
    judge.lose(once=[ARM_KEY])
    judge.ask('arm', 'unknown')
    judge.ask('arm', 'not_sent')
    judge.silent(2, len(judge.orders), 'after an unknown answer')
    run.check(not judge.station.was_armed, 'it was armed: the step proves nothing')
    end = time.monotonic() + 15
    while (answer := judge.ask('arm'))['how'] == 'not_sent' and time.monotonic() < end:
        time.sleep(0.5)
    run.check(answer['how'] == 'done', f'the user arms again: {answer}')
    run.check(len(sent_of(judge.orders, ARM, 1)) == 2, 'two orders of the user, and not two on the link')
    judge.ask('disarm', 'done')


@scenario
def arm_ack_lost(run, judge):
    """Only the answers are lost: the heartbeat shows that it is done"""
    judge.lose(always=['COMMAND_ACK:MAV_CMD_COMPONENT_ARM_DISARM'])
    judge.ask('arm', 'done')
    judge.ask('disarm', 'done')
    run.check(sum(judge.lose().lost.values()) >= 2, 'no answer was lost: the step proves nothing')


@scenario
def arm_in_progress(run, judge):
    """The vehicle says first that it has begun, and what it has really said 1 s and 4 s later: it is not asked again"""
    for ms, changed in ((1000, ()), (4000, OWN[run.vehicle.name])):
        rule = Progress('MAV_CMD_COMPONENT_ARM_DISARM', ms)
        run.proxy.in_progress(rule)
        judge.arm(changed)
        time.sleep(ms / 1000 + 0.5)             # the late answer must not count for the next command
        run.proxy.in_progress(None)
        run.check(rule.answered == 1, f'{rule.answered} answers were held back: the step proves nothing')
        judge.ask('disarm', 'done')


@scenario
def arm_late_copy(run, judge):
    """A copy of the order to arm comes after the vehicle is disarmed, and arms it. The engine says so at once, and leaves it to
    the user"""
    judge.ask('arm', 'done')
    judge.ask('disarm', 'done')
    before, start = len(judge.orders), time.monotonic()
    rule = judge.lose()
    with run.proxy.lock:
        run.proxy.lines[TO_VEHICLE].add(rule.kept, time.monotonic())
    judge.station.wait('armed by the copy, else the step proves nothing', lambda: judge.station.now['armed'], 5)
    judge.event('ArmedAgain', start)
    judge.silent(3, before, 'after the copy')
    judge.ask('disarm', 'done')


@scenario
def mode_all(run, judge):
    """Every mode, disarmed and armed on the ground. Which ones the vehicle takes is its own affair; the engine says what is true"""
    station, modes = judge.station, judge.modes
    has = run.app.ask('modes', 5, system=1).get('modes', [])
    run.check(set(has) == set(modes), f'modes: too many {sorted(set(has) - set(modes))}, missing {sorted(set(modes) - set(has))}')

    def change(state, mode):
        answer = judge.ask('set_mode', mode=mode)
        run.check(answer['how'] in ('done', 'refused'), f'{state}, {mode}: {answer}, but the link is good')
        run.check(answer['how'] != 'refused' or answer.get('reasons'), f'{state}, {mode}: refused without a reason')
        return answer['how']

    mission = MISSION[run.vehicle.name]
    refused = [mode for mode in modes if change('disarmed', mode) == 'refused']
    run.check(not {mission, 'rtl', 'land', HOLD[run.vehicle.name], BASE[run.vehicle.name]} & set(refused), f'disarmed, refused: {refused}')
    refused = []
    for mode in modes:
        if station.now['armed']:        # from the one before
            judge.down()
        station.set_mode(modes[BASE[run.vehicle.name]])
        if run.vehicle.name == 'px4':
            station.ready_to_arm(30)
        station.arm()
        station.wait('armed', lambda: station.now['armed'], 5)
        if change('armed', mode) == 'refused':
            refused.append(mode)
    run.check(mission in refused and 'land' not in refused, f'armed, refused: {refused}: the step proves nothing')


@scenario
def mode_refused(run, judge):
    """In the air the vehicle does not begin a mission that it does not have, and stays where it is"""
    judge.take_off()
    before = judge.station.fresh().mode
    answer = judge.ask('set_mode', 'refused', mode=MISSION[run.vehicle.name])
    is_px4 = run.vehicle.name == 'px4'
    judge.refused(answer, 'TEMPORARILY_REJECTED' if is_px4 else 'FAILED', 'Mission' if is_px4 else 'Mode change to Auto failed')
    judge.still_flies(5)
    run.check(judge.station.fresh().mode == before, 'the mode is another one than before')
    judge.ask('set_mode', 'done', mode='land')
    judge.on_ground()


@scenario
def mode_newer(run, judge):
    """The first order, RTL, is lost, and before it is repeated the user wants the vehicle to hold: RTL is not sent any more"""
    hold = HOLD[run.vehicle.name]
    judge.lose(once=[MODE_KEY])
    before, start = len(judge.orders), time.monotonic()
    first = run.app.ask('set_mode', 5, system=1, mode='rtl', wait=False)
    run.check(first.get('ok') and 'id' in first, f'with "wait": false it answers at once: {first}')
    judge.station.wait('the first order on the link', lambda: sent_of(judge.orders[before:], MODE), 2)
    judge.ask('set_mode', 'done', mode=hold)
    judge.event('CommandEnded', start, id=first.get('id'), how='replaced')
    time.sleep(6)                       # it would have been sent again by now
    wanted = [order.params[1:3] for order in sent_of(judge.orders[before:], MODE)]
    run.check(len(wanted) == 2 and wanted[0] != wanted[1], f'sent: {wanted}, expected RTL once and then {hold} once')
    later = [state for state in judge.station.states if state.time >= start and state.mode == judge.modes['rtl']]
    run.check(not later, 'the vehicle was in RTL')
    run.check(judge.station.fresh().mode == judge.modes[hold], f'the vehicle is not in {hold}')


@scenario
def rtl_lost_once(run, judge):
    """In the air: the first order is lost, the second one is enough"""
    judge.take_off()
    judge.lose(once=[MODE_KEY])
    answer = judge.ask('set_mode', 'done', mode='rtl')
    run.check(answer.get('sent') == 2, f'sent {answer.get("sent")} times, expected 2')
    judge.station.wait('at home again', judge.landed, 120)


@scenario
def land_never_arrives(run, judge):
    """In the air: the user learns that the vehicle does not land, and the next order works"""
    judge.take_off()
    judge.lose(always=[MODE_KEY])
    answer = judge.ask('set_mode', mode='land')
    run.check(answer['how'] in ('not_done', 'unknown') and answer.get('sent') == MOST, f'{answer}, expected not_done after {MOST}')
    judge.still_flies(3)
    judge.lose()
    judge.ask('set_mode', 'done', mode='land')
    judge.on_ground()


@scenario
def disarm_in_air(run, judge):
    """The vehicle refuses it. ArduCopter says no word about it: then the engine does"""
    judge.take_off()
    answer = judge.ask('disarm', 'refused')
    if run.vehicle.name == 'px4':
        judge.refused(answer, 'TEMPORARILY_REJECTED', 'not landed')
    else:
        judge.refused_without_a_word(answer, 'FAILED', 'the vehicle is in the air')
    judge.still_flies(5)
    judge.ask('set_mode', 'done', mode='land')
    judge.on_ground()


@scenario
def commands_bad_link(run, judge):
    """A quarter is lost, two of five come twice, late and out of order: `unknown` may be said, nothing untrue"""
    modes = ['rtl', HOLD[run.vehicle.name], 'land', BASE[run.vehicle.name]]
    lost, arms, most = {}, [], OPEN_READING if run.vehicle.name == 'px4' else OPEN
    for seed in range(1, 4):
        run.proxy.disorder({direction: Disorder(seed=seed, dup=0.4, delay=50, jitter=100, reorder=3) for direction in (TO_APP, TO_VEHICLE)})
        judge.lose(seed=seed, share=0.25)
        for _ in range(2):
            arms.append(judge.arm(OWN[run.vehicle.name] if arms else (), expected=None, most=most))
            judge.ask('disarm')
            for mode in modes:
                judge.ask('set_mode', mode=mode)
        for name, count in judge.lose().lost.items():
            lost[name] = lost.get(name, 0) + count
        run.proxy.disorder({})
    run.check(lost.get('COMMAND_LONG', 0) >= 10 and lost.get('COMMAND_ACK', 0) >= 10, f'lost: {lost}: the step proves nothing')
    # Not all of them: three heartbeats lost in a row, and the vehicle counts as lost (3.5 s). The parameters and the plan are then
    # read again, and until they are there the engine does not arm
    run.check(any(answer.get('sent') for answer in arms), f'no order to arm was sent: the step proves nothing: {arms}')
    judge.ask('disarm', 'done')


def is_lost(state):
    return bool(state['vehicles']) and state['vehicles'][0]['lost']


@scenario
def commands_cut(run, judge):
    """The link is gone as soon as the order is there, for 6 s and more: nobody knows what has become of it, and nothing is sent
    by itself when the link is back"""
    for command, arguments, arrives in (('arm', {}, True), ('set_mode', {'mode': 'rtl'}, False)):
        def gone(arrives=arrives):
            run.proxy.deaf, run.proxy.cut = arrives, not arrives
        judge.lose(then=gone)
        start = time.monotonic()
        judge.ask(command, 'unknown', **arguments)
        run.proxy.cut = True
        if arrives:
            run.check(any(state.armed for state in judge.station.states if state.time >= start), 'it has not armed: the step proves nothing')
        time.sleep(max(0, start + 6 - time.monotonic()))
        run.wait('the vehicle is lost', is_lost, 10)
        before = len(judge.orders)
        run.proxy.deaf = run.proxy.cut = False
        run.wait('the vehicle is back', lambda state: not is_lost(state), 10)
        judge.silent(5, before, 'after the link is back')
        judge.ask('disarm', 'done')
        judge.ready()


@scenario
def commands_other_station(run, judge):
    """Another station arms and changes the mode: the engine says so, and that it was not us. What is so counts as done, whoever
    has done it"""
    station, modes = judge.station, judge.modes
    base, hold = BASE[run.vehicle.name], HOLD[run.vehicle.name]
    judge.ask('set_mode', 'done', mode=base)
    before = len(judge.orders)
    steps = (('ArmedChanged', station.arm), ('ArmedChanged', lambda: station.order(ARM, 0)),
             ('ModeChanged', lambda: station.set_mode(modes['rtl'])))
    for kind, act in steps:
        start = time.monotonic()
        act()
        judge.event(kind, start, by='other')
    judge.silent(1, before, 'the other station commands')

    # Our own order never arrives, and the other station wants the same 1 s later
    judge.lose(always=[MODE_KEY])
    problems = []

    def same():
        try:
            station.set_mode(modes[hold])
        except Failed as error:
            problems.append(str(error))
    timer = threading.Timer(1, same)
    timer.start()
    judge.ask('set_mode', 'done', mode=hold)
    timer.join()
    run.problems += problems


SCENARIOS = {f.__name__.replace('_', '-'): f for f in (
    arm_disarm, arm_reason, arm_lost, arm_ack_lost, arm_in_progress, arm_late_copy, mode_all, mode_refused, mode_newer, rtl_lost_once,
    land_never_arrives, disarm_in_air, commands_bad_link, commands_cut, commands_other_station)}

if __name__ == '__main__':
    main(SCENARIOS, __doc__)
