"""A UDP link between the simulator and the app that loses chosen messages, the same ones in every run.

Which message is lost must not depend on time: telemetry comes in another order in every run, so "every
tenth packet" or a random number per packet would lose something else each time. Here the seed and the
content decide (a PARAM_SET of WP_ACC, not "packet 812"), and only the first transmission is lost. An
engine that repeats what was not answered always gets through; one that does not repeat never does.
"""
import hashlib
import select
import socket
import threading
from collections import Counter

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


class Loss:
    """seed, rate: this part of the messages listed in `messages` loses its first transmission.
    always: these keys never get through."""

    def __init__(self, seed=0, rate=0.0, messages=(), always=()):
        self.seed, self.rate, self.messages, self.always = seed, rate, frozenset(messages), frozenset(always)
        self.seen = Counter()
        self.lost = Counter()

    def chosen(self, key):
        digest = hashlib.sha256(f'{self.seed}:{key}'.encode()).digest()
        return int.from_bytes(digest[:8], 'big') < self.rate * 2 ** 64

    def loses(self, message):
        key = key_of(message)
        self.seen[key] += 1
        lost = key in self.always or (
            key.split(':')[0] in self.messages and self.seen[key] == 1 and self.chosen(key))
        if lost:
            self.lost[key] += 1
        return lost


class Proxy:
    def __init__(self, vehicle_port, app_port):
        """The simulator sends to vehicle_port; the app listens on app_port."""
        self.app = ('127.0.0.1', app_port)
        self.vehicle = None         # known from its first packet
        self.vehicle_side = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.vehicle_side.bind(('127.0.0.1', vehicle_port))
        self.app_side = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.app_side.bind(('127.0.0.1', 0))
        self.parsers = {TO_APP: self._parser(), TO_VEHICLE: self._parser()}
        self.loss = Loss()
        self.cut = False            # nothing gets through, in both directions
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

    def close(self):
        self.stopping = True
        self.thread.join(2)
        self.vehicle_side.close()
        self.app_side.close()

    def _run(self):
        try:
            while not self.stopping:
                for ready in select.select([self.vehicle_side, self.app_side], [], [], 0.2)[0]:
                    try:
                        data, sender = ready.recvfrom(65535)
                    except ConnectionError:     # nobody listens on the other side yet
                        continue
                    if ready is self.vehicle_side:
                        self.vehicle = sender
                        self._pass(TO_APP, data, self.app_side, self.app)
                    elif self.vehicle:
                        self._pass(TO_VEHICLE, data, self.vehicle_side, self.vehicle)
        except Exception as error:      # said by the runner: a dead proxy would look like a dead link
            self.error = error

    def _pass(self, direction, data, side, address):
        # Message by message: the simulator writes a stream, and one packet can hold many messages or a part
        for message in self.parsers[direction].parse_buffer(data) or []:
            with self.lock:
                lost = message.get_type() != 'BAD_DATA' and self.loss.loses(message)
            if not lost and not self.cut:
                try:
                    side.sendto(bytes(message.get_msgbuf()), address)
                except ConnectionError:
                    pass
