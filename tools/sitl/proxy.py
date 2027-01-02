"""A UDP link between the simulator and the app that loses, repeats, delays and mixes up messages, the same ones in every run.

Which message is lost must not depend on time: telemetry comes in another order in every run, so "every
tenth packet" or a random number per packet would lose something else each time. Here the seed and the
content decide (a PARAM_SET of WP_ACC, not "packet 812"), and only the first transmission is lost. An
engine that repeats what was not answered always gets through; one that does not repeat never does.

What is not lost can come twice, later, or behind messages that were sent after it (Disorder), in each direction with
rules of its own. There, too, the seed and the content decide.
"""
import hashlib
import select
import socket
import threading
import time
from collections import Counter, deque

from pymavlink.dialects.v20 import ardupilotmega as mavlink

TO_APP, TO_VEHICLE = 'to app', 'to vehicle'
VEHICLE = 1                 # sysid
MISSION_TYPES = {mavlink.MAV_MISSION_TYPE_MISSION: 'mission', mavlink.MAV_MISSION_TYPE_FENCE: 'fence',
                 mavlink.MAV_MISSION_TYPE_RALLY: 'rally'}


def key_of(message):
    """What makes two transmissions the same message: 'PARAM_SET:WP_ACC', 'MISSION_ITEM_INT:fence:3'. Both sides
    send messages of the mission protocol; the ones to the app end with ':to app'."""
    name = message.get_type()
    if name in ('PARAM_SET', 'PARAM_VALUE'):
        return f'{name}:{message.param_id}'
    if name == 'PARAM_REQUEST_READ':
        return f'{name}:{message.param_id or message.param_index}'
    if name == 'FILE_TRANSFER_PROTOCOL':      # opcode, the opcode that it answers, offset; not the counter in it
        data = message.payload
        return f'{name}:{data[3]}:{data[5]}:{int.from_bytes(bytes(data[8:12]), "little")}'
    if name.startswith('MISSION_') and hasattr(message, 'mission_type'):
        # The old and the _INT form are the same item and the same request
        if name == 'MISSION_ITEM' and message.current == 2:       # ArduPilot: fly there now, no part of a plan
            return 'GUIDED_ITEM'
        name = {'MISSION_ITEM': 'MISSION_ITEM_INT', 'MISSION_REQUEST': 'MISSION_REQUEST_INT'}.get(name, name)
        key = f'{name}:{MISSION_TYPES.get(message.mission_type, message.mission_type)}'
        if hasattr(message, 'seq'):
            key += f':{message.seq}'
        return key if message.target_system == VEHICLE else f'{key}:to app'
    if name in ('COMMAND_LONG', 'COMMAND_INT'):
        return f'{name}:{mavlink.enums["MAV_CMD"][message.command].name if message.command in mavlink.enums["MAV_CMD"] else message.command}'
    return name


def answered_command(message):
    """'COMMAND_ACK:MAV_CMD_NAV_TAKEOFF', None for other messages. key_of() names no command: it also chooses what Disorder does"""
    if message.get_type() != 'COMMAND_ACK':
        return None
    known = mavlink.enums['MAV_CMD']
    return f'COMMAND_ACK:{known[message.command].name if message.command in known else message.command}'


class Loss:
    """seed, rate: this part of the messages listed in `messages` loses its first transmission.
    always: these keys never get through. once: these lose their first transmission, whatever the seed.
    Both also take the answer to one command, as 'COMMAND_ACK:MAV_CMD_NAV_TAKEOFF'."""

    def __init__(self, seed=0, rate=0.0, messages=(), always=(), once=()):
        self.seed, self.rate, self.messages, self.always = seed, rate, frozenset(messages), frozenset(always)
        self.once = frozenset(once)
        self.seen = Counter()
        self.lost = Counter()

    def chosen(self, key):
        digest = hashlib.sha256(f'{self.seed}:{key}'.encode()).digest()
        return int.from_bytes(digest[:8], 'big') < self.rate * 2 ** 64

    def loses(self, message):
        key = key_of(message)
        self.seen[key] += 1
        lost = key in self.always or (key in self.once and self.seen[key] == 1) or (
            key.split(':')[0] in self.messages and self.seen[key] == 1 and self.chosen(key))
        if answer := answered_command(message):
            self.seen[answer] += 1
            if answer in self.always or (answer in self.once and self.seen[answer] == 1):
                lost, key = True, answer
        if lost:
            self.lost[key] += 1
        return lost


class Progress:
    """The vehicle answers `command` first with MAV_RESULT_IN_PROGRESS, and `ms` later with what it has really said. No
    autopilot does this with arming; the app must be ready for one that does."""

    def __init__(self, command, ms):
        self.command, self.seconds = getattr(mavlink, command), ms / 1000
        self.answered = 0           # how many answers were held back

    def first(self, message):
        """The answer that comes before this one, None when it is not about the command"""
        if message.get_type() != 'COMMAND_ACK' or message.command != self.command:
            return None
        self.answered += 1
        first = mavlink.MAVLink_command_ack_message(message.command, mavlink.MAV_RESULT_IN_PROGRESS, 0, 0,
                                                    message.target_system, message.target_component)
        sender = mavlink.MAVLink(None, srcSystem=message.get_srcSystem(), srcComponent=message.get_srcComponent())
        sender.seq = message.get_seq()
        first.pack(sender)
        return first


class Disorder:
    """What one direction does to the messages that are not lost.
    dup: this part comes twice. delay, jitter: ms; each message comes `delay` to `delay + jitter` later, in the same order.
    reorder: up to so many later messages overtake a message; the two copies of one are held back apart from each other, so
    an old copy can come after the answer to the first one.
    late: {message: n}; a further copy of its first transmission comes behind the next n messages of the same name. This does
    not leave to the timing whether an old message comes at all."""

    def __init__(self, seed=0, dup=0.0, delay=0, jitter=0, reorder=0, late=None):
        self.seed, self.dup, self.delay, self.jitter, self.reorder = seed, dup, delay / 1000, jitter / 1000, reorder
        self.late = late or {}
        self.seen = Counter()
        # By the name of the message
        self.messages, self.twice, self.delayed, self.overtaken = Counter(), Counter(), Counter(), Counter()
        self.shortest, self.longest = float('inf'), 0.0      # seconds in the proxy

    def number(self, what, key):
        """0 to 1, for this transmission of this message"""
        digest = hashlib.sha256(f'{self.seed}:{what}:{self.seen[key]}:{key}'.encode()).digest()
        return int.from_bytes(digest[:8], 'big') / 2 ** 64

    def copies(self, message):
        """(seconds of delay, [for each copy: how many later messages overtake it], the same for the copy of `late`)"""
        key = key_of(message)
        self.seen[key] += 1
        self.messages[message.get_type()] += 1
        count = 1
        if self.number('dup', key) < self.dup:
            self.twice[message.get_type()] += 1
            count = 2
        if self.delay or self.jitter:
            self.delayed[message.get_type()] += 1
        behind = self.late.get(key, 0) if self.seen[key] == 1 else 0
        if behind and count == 1:
            self.twice[message.get_type()] += 1
        return self.delay + self.jitter * self.number('jitter', key), \
            [int(self.number(f'reorder {copy}', key) * (self.reorder + 1)) for copy in range(count)], behind

    def summary(self):
        text = f'{sum(self.messages.values())} messages, {sum(self.twice.values())} twice, ' \
               f'{sum(self.delayed.values())} delayed, {sum(self.overtaken.values())} overtaken'
        return text + (f', {self.shortest * 1000:.0f} to {self.longest * 1000:.0f} ms' if self.longest else '')


class Waiting:
    """A message on its way: data, the rule that it came under, and when it came"""

    def __init__(self, data, name, rule, number, came, overtakers, trace=None, late=False):
        self.late = late                # only messages of the same name count as overtakers
        self.trace = trace
        self.data, self.name, self.rule, self.number, self.came = data, name, rule, number, came
        self.overtakers, self.until = overtakers, 0.0
        self.overtaken = False


# What the two sides agree on: the only messages that are worth a line in link.log
TRACED = ('MISSION_COUNT', 'MISSION_REQUEST', 'MISSION_ITEM', 'MISSION_ACK', 'MISSION_CLEAR', 'PARAM_SET', 'COMMAND_', 'SET_MODE')


def trace_of(message):
    name = message.get_type()
    if not name.startswith(TRACED):
        return None
    result = getattr(message, 'result', message.type if name == 'MISSION_ACK' else None)
    command = f':{message.command}' if name == 'COMMAND_ACK' else ''
    return key_of(message).removesuffix(':to app') + command + (f' result {result}' if result is not None else '')


class Narrow:
    """A link with room for so many bytes a second, as the radio of a transmitter: one message after the other, whole, each there when its
    last byte is. `queue`: so many wait for their turn, and what comes when it is full is lost. `buffer`: the same in bytes, with what is not
    sent yet of the message on its way. `tells`: the radio says to the sender how much of the buffer is free (RADIO_STATUS), as the receiver of
    ExpressLRS does to the autopilot (src/src/rx-serial/SerialMavlink.cpp at 4d7e86c: 1024 bytes, every 10 ms). Without that an autopilot
    sends its telemetry as if the link had no end."""
    TELLS_EVERY = 0.01

    def __init__(self, bytes_per_second, queue=None, buffer=None, tells=False):
        queue = 16 if queue is None and buffer is None else queue
        if bytes_per_second <= 0 or (queue is not None and queue < 1) or (buffer is not None and buffer < 300) or (tells and not buffer):
            raise ValueError(f'a link for {bytes_per_second} bytes a second with a queue of {queue}, a buffer of {buffer}, tells: {tells}')
        self.rate, self.room, self.buffer, self.tells = bytes_per_second, queue, buffer, tells
        self.told = float('-inf')
        self.least_free = 100           # % of the buffer
        self.waiting = deque()          # [(when it is there, what)]; only the first one is being sent
        self.bytes = 0                  # that got through
        self.messages, self.lost = Counter(), Counter()     # by name
        self.longest = 0.0              # seconds from its coming until it was there
        self.most = 0                   # messages that waited at a time

    def take(self, waiting, now):
        """False: lost. To be called after due(now), so that what has left takes no room"""
        on_air = 1 if self.waiting else 0
        if (self.room is not None and len(self.waiting) - on_air >= self.room) or \
                (self.buffer is not None and self.unsent(now) + len(waiting.data) > self.buffer):
            self.lost[waiting.name] += 1
            return False
        free = self.waiting[-1][0] if self.waiting else now
        self.waiting.append((max(free, now) + len(waiting.data) / self.rate, now, waiting))
        self.most = max(self.most, len(self.waiting) - 1)
        if self.buffer is not None:
            self.least_free = min(self.least_free, self.free(now))
        return True

    def goes_on(self, before, now):
        """What waits in `before`, sent in part or not at all yet, now waits here. None of it is lost, also when there is less room"""
        when = now
        for there, came, waiting in before.waiting:
            # Of the first one, which is on its way, only the rest
            when += min(len(waiting.data), max(0.0, there - now) * before.rate) / self.rate
            self.waiting.append((when, came, waiting))
        before.waiting.clear()
        self.told = before.told
        self.most = max(0, len(self.waiting) - 1)
        if self.buffer is not None:
            self.least_free = self.free(now)

    def unsent(self, now):
        """Bytes that wait, with the rest of the message on its way"""
        return max(0.0, self.waiting[-1][0] - now) * self.rate if self.waiting else 0.0

    def free(self, now):
        """% of the buffer, as the radio counts it"""
        return max(0, int((self.buffer - self.unsent(now)) * 100 / self.buffer))

    def next_due(self):
        return self.waiting[0][0] if self.waiting else None

    def due(self, now):
        there = []
        while self.waiting and self.waiting[0][0] <= now:
            when, came, waiting = self.waiting.popleft()
            self.bytes += len(waiting.data)
            self.messages[waiting.name] += 1
            self.longest = max(self.longest, when - came)
            there.append(waiting)
        return there

    def summary(self):
        return f'{sum(self.messages.values())} messages, {self.bytes} bytes, {sum(self.lost.values())} lost in the full queue, ' \
               f'up to {self.most} waiting, up to {self.longest * 1000:.0f} ms' + \
               ('' if self.buffer is None else f', at least {self.least_free} % free')


class Line:
    """One direction: first the delay, which keeps the order, then the place where messages overtake each other, and last the narrow link"""
    HOLD_LATE = 5       # seconds, for a copy of `late`
    HOLD = 0.1          # seconds: nobody may come who could overtake it, and to the vehicle there is little traffic

    def __init__(self):
        self.rule = None
        self.narrow = None
        self.left = []                  # what the narrow link still had when it ended
        self.delayed = deque()          # [(when, [Waiting])]
        self.held = []
        self.count = self.last_sent = 0
        self.log = []                   # [(when it went on, how long it took, whether later ones were faster, what)]

    def add(self, message, now):
        """rule None: what is still on its way goes first"""
        self.count += 1
        delay, copies, behind = self.rule.copies(message) if self.rule else (0, [0], 0)
        when = max(now + delay, self.delayed[-1][0] if self.delayed else 0)
        data = bytes(message.get_msgbuf())
        self.delayed.append((when, [Waiting(data, message.get_type(), self.rule, self.count, now, c, trace_of(message))
                                    for c in copies]))
        if behind:
            self.delayed[-1][1].append(Waiting(data, message.get_type(), self.rule, self.count, now, behind, trace_of(message), True))

    def through(self, narrow, now):
        """A Narrow from now on, or None. What waited in the one before goes first, and through the new one if there is one: each step of
        a scenario has its own, which counts only what it has carried"""
        if self.narrow and narrow:
            narrow.goes_on(self.narrow, now)
        elif self.narrow:
            self.left += [waiting for *_, waiting in self.narrow.waiting]
            self.narrow.waiting.clear()
        self.narrow = narrow

    def next_due(self):
        times = [self.delayed[0][0]] if self.delayed else []
        if self.left:
            times.append(0.0)
        if self.narrow and self.narrow.waiting:
            times.append(self.narrow.next_due())
        return min(times + [w.until for w in self.held], default=None)

    def due(self, now):
        """The data to send now, in this order"""
        result = []
        for waiting in self.left + (self.narrow.due(now) if self.narrow else []):
            self._is_there(waiting, now, result)
        self.left = []
        while self.delayed and self.delayed[0][0] <= now:
            when, copies = self.delayed.popleft()
            for copy in copies:
                if copy.overtakers:
                    copy.until = when + (self.HOLD_LATE if copy.late else self.HOLD)
                    self.held.append(copy)
                else:
                    self._send(copy, now, result)
        for waiting in [w for w in self.held if w.until <= now]:
            if waiting in self.held:
                self.held.remove(waiting)
                self._send(waiting, now, result)
        return result

    def _is_there(self, waiting, now, result):
        result.append(waiting.data)
        if waiting.trace:
            self.log.append((now, now - waiting.came, waiting.overtaken, waiting.trace))

    def _send(self, waiting, now, result):
        waiting.overtaken = waiting.number < self.last_sent
        if self.narrow:
            self.narrow.take(waiting, now)
        else:
            self._is_there(waiting, now, result)
        rule = waiting.rule
        if rule:
            if waiting.number < self.last_sent:
                rule.overtaken[waiting.name] += 1
            rule.shortest, rule.longest = min(rule.shortest, now - waiting.came), max(rule.longest, now - waiting.came)
        self.last_sent = max(self.last_sent, waiting.number)
        for other in list(self.held):
            if other.number < waiting.number and other in self.held and (not other.late or other.name == waiting.name):        # it has just been overtaken
                other.overtakers -= 1
                if other.overtakers <= 0:
                    self.held.remove(other)
                    self._send(other, now, result)


class Proxy:
    def __init__(self, vehicle_port, app_port):
        """The simulator sends to vehicle_port; the app listens on app_port."""
        self.app = ('127.0.0.1', app_port)
        self.vehicle = None         # known from its first packet
        self.vehicle_side = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.vehicle_side.bind(('127.0.0.1', vehicle_port))
        self.app_side = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.app_side.bind(('127.0.0.1', 0))
        self.radio = mavlink.MAVLink(None, srcSystem=255, srcComponent=mavlink.MAV_COMP_ID_TELEMETRY_RADIO)     # as ExpressLRS
        self.parsers = {TO_APP: self._parser(), TO_VEHICLE: self._parser()}
        self.loss = Loss()
        self.progress = None
        self.postponed = []         # [(when, message to the app)] of Progress
        self.lines = {TO_APP: Line(), TO_VEHICLE: Line()}
        self.cut = False            # nothing gets through, in both directions
        self.unheard = False           # the vehicle is heard, and nothing of the app gets to it
        self.heartbeats = []        # when the app has sent one, lost or not
        self.heartbeats_from = []   # of each: (the address it came from, 'system/component', its number)
        self.app_from = None        # the address that the last bytes of the app came from
        self.app_wrote = None       # when the last bytes of any kind came from the app
        self.lock = threading.Lock()
        self.error = None
        self.stopping = False
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    @staticmethod
    def _parser():
        parser = mavlink.MAVLink(None)
        parser.robust_parsing = True        # what is not MAVLink is passed on, not an exception
        return parser

    def use(self, loss):
        """From now on; returns the rule that ends, with what it saw and lost."""
        with self.lock:
            before, self.loss = self.loss, loss
        return before

    def in_progress(self, rule):
        """A Progress from now on, or None. An answer that is still held back comes in its time."""
        with self.lock:
            self.progress = rule

    def disorder(self, rules):
        """{direction: Disorder} from now on, none for a direction that is not named"""
        with self.lock:
            for direction, line in self.lines.items():
                line.rule = rules.get(direction)

    def narrow(self, links):
        """{direction: Narrow} from now on, as wide as it is for a direction that is not named"""
        with self.lock:
            now = time.monotonic()
            for direction, line in self.lines.items():
                line.through(links.get(direction), now)

    def traced(self):
        """{direction: how many lines the log has}"""
        with self.lock:
            return {direction: len(line.log) for direction, line in self.lines.items()}

    def since(self, before):
        """{direction: [the lines after `before` of traced()]}"""
        with self.lock:
            return {direction: [what for *_, what in line.log[before[direction]:]] for direction, line in self.lines.items()}

    def log(self):
        """The messages of the plan, of written parameters and of commands, in the order in which they went on"""
        lines = sorted((*entry, direction) for direction, line in self.lines.items() for entry in line.log)
        return ''.join(f'{when - lines[0][0]:9.3f} {direction:10} {what}{" overtaken" if late else ""} ({took * 1000:.0f} ms)\n'
                       for when, took, late, what, direction in lines)

    def close(self):
        self.stopping = True
        self.thread.join(2)
        self.vehicle_side.close()
        self.app_side.close()

    def _run(self):
        try:
            while not self.stopping:
                self._take_postponed()
                due = [when for line in self.lines.values() if (when := line.next_due()) is not None] + [when for when, _ in self.postponed]
                self._tell_how_full()
                wait = min([Narrow.TELLS_EVERY if self._tells() else 0.2] + [max(0.0, when - time.monotonic()) for when in due])
                for ready in select.select([self.vehicle_side, self.app_side], [], [], wait)[0]:
                    try:
                        data, sender = ready.recvfrom(65535)
                    except ConnectionError:     # nobody listens on the other side yet
                        continue
                    if ready is self.vehicle_side:
                        self.vehicle = sender
                        self._take(TO_APP, data)
                    elif self.vehicle:
                        self.app_from = sender
                        self._take(TO_VEHICLE, data)
                self._send(TO_APP, self.app_side, self.app)
                self._send(TO_VEHICLE, self.vehicle_side, self.vehicle)
        except Exception as error:      # said by the runner: a dead proxy would look like a dead link
            self.error = error

    def _take(self, direction, data):
        if direction == TO_VEHICLE:
            self.app_wrote = time.monotonic()
        # Message by message: the simulator writes a stream, and one packet can hold many messages or a part
        for message in self.parsers[direction].parse_buffer(data) or []:
            with self.lock:
                if direction == TO_VEHICLE and message.get_type() == 'HEARTBEAT':
                    self.heartbeats_from.append((self.app_from, f'{message.get_srcSystem()}/{message.get_srcComponent()}', message.get_seq()))
                    self.heartbeats.append(time.monotonic())        # last: who waits for so many finds the other one, too
                lost = message.get_type() != 'BAD_DATA' and self.loss.loses(message)
                if not lost and not self._closed(direction):
                    now = time.monotonic()
                    first = self.progress.first(message) if self.progress and direction == TO_APP else None
                    if first:
                        self.postponed.append((now + self.progress.seconds, message))
                    self.lines[direction].add(first or message, now)

    def _tells(self):
        narrow = self.lines[TO_APP].narrow
        return narrow if narrow and narrow.tells else None

    def _tell_how_full(self):
        """From the radio to the vehicle beside it: this does not go over the narrow link, and is there when that is cut"""
        now = time.monotonic()
        with self.lock:
            narrow = self._tells()
            if not narrow or not self.vehicle or now - narrow.told < narrow.TELLS_EVERY:
                return
            narrow.told = now
            data = self.radio.radio_status_encode(255, 200, narrow.free(now), 0, 0, 0, 0).pack(self.radio)
        try:
            self.vehicle_side.sendto(data, self.vehicle)
        except ConnectionError:
            pass

    def _closed(self, direction):
        return self.cut or (self.unheard and direction == TO_VEHICLE)

    def _take_postponed(self):
        now = time.monotonic()
        with self.lock:
            for entry in [entry for entry in self.postponed if entry[0] <= now]:
                self.postponed.remove(entry)
                if not self.cut:
                    self.lines[TO_APP].add(entry[1], now)

    def _send(self, direction, side, address):
        with self.lock:
            messages = self.lines[direction].due(time.monotonic())
        for data in messages if not self._closed(direction) else []:       # what is on its way is lost with the link
            try:
                side.sendto(data, address)
            except ConnectionError:
                pass
