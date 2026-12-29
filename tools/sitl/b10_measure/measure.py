#!/usr/bin/env python3
"""B10: what commands to real autopilots do: arming, modes, COMMAND_ACK. Measures only: no expectation, no verdict (README.md).

  tools/sitl/b10_measure/measure.py --vehicle px4 --px4 DIR [--instance 8] [--work DIR] [experiment ...]

Without a name all experiments run, one after the other, with one simulator. Each prints lines of JSON; every command, answer, text and
change of state on both links goes to gcs.log and other.log in the folder of --work.
"""
import importlib.util, json, math, pathlib, struct, sys, threading, time, traceback
HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
_spec = importlib.util.spec_from_file_location('b9', HERE.parent / 'b9_measure' / 'measure.py')      # its station, simulator and options
b9 = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(b9)
from pymavlink.dialects.v20 import ardupilotmega as mav
out = b9.out

ARM, MODE, TAKEOFF, LAND, PREARM, REQUEST, INTERVAL, CALIBRATE, AUTOTUNE, GROUP_TEST = 400, 176, 22, 21, 401, 512, 511, 241, 212, 309
RESULT = {v: k[11:] for k, v in vars(mav).items() if k.startswith('MAV_RESULT_') and k != 'MAV_RESULT_ENUM_END' and isinstance(v, int)}
RESULT[6] = 'CANCELLED'         # this pymavlink does not know it
NAN = math.nan
MODES = {
    'arducopter': {'stabilize': 0, 'alt_hold': 2, 'auto': 3, 'guided': 4, 'loiter': 5, 'rtl': 6, 'land': 9, 'brake': 17},
    'px4': {'manual': (1, 0), 'altitude': (2, 0), 'position': (3, 0), 'takeoff': (4, 2), 'hold': (4, 3), 'mission': (4, 4), 'rtl': (4, 5),
            'land': (4, 6), 'acro': (5, 0), 'offboard': (6, 0), 'stabilized': (7, 0)},
}
UNKNOWN_MODE = {'arducopter': 99, 'px4': (99, 0)}
REST = {'arducopter': 'guided', 'px4': 'hold'}       # arms from a ground station, and stays where it is


def raw_of(m):
    """The payload of a message that this pymavlink does not know, with the zeros at the end that MAVLink 2 cuts off"""
    data = bytes(m.get_msgbuf())
    return data[10:10 + data[1]] + bytes(64)


def ident(m):
    data = bytes(m.get_msgbuf())
    return int.from_bytes(data[7:10], 'little') if data and data[0] == 0xFD else m.get_msgId()


class Station(b9.Gcs):
    """Notes commands, answers, texts and changes of state instead of the messages of the mission"""
    last = None

    def _take(self, now, m):
        with self.lock:
            self.got.append((now, m))
            kind = m.get_type()
            if kind == 'HEARTBEAT' and m.get_srcComponent() == 1:
                state = m.base_mode & 128, m.custom_mode
                if state != self.last:
                    self._note(f'{now - self.t0:9.3f} <- armed {bool(state[0])} mode {state[1]:#x}')
                    self.last = state
            elif kind.startswith('COMMAND_') and getattr(m, 'command', 0) != REQUEST or kind == 'STATUSTEXT':
                self._note(f'{now - self.t0:9.3f} <- {m}')
            self.lock.notify_all()

    def raw(self, m):
        super().raw(m)
        if m.get_type() in ('COMMAND_LONG', 'COMMAND_INT', 'SET_MODE'):
            with self.lock:
                self._note(f'{time.monotonic() - self.t0:9.3f} -> {m}')

    def command(self, command, *p, system=1, component=1, confirmation=0, whole=False):
        p = (list(p) + [0.0] * 7)[:7]
        if whole:
            self.raw(mav.MAVLink_command_int_message(system, component, 3, command, 0, 0, *p[:4], int(p[4]), int(p[5]), p[6]))
        else:
            self.raw(mav.MAVLink_command_long_message(system, component, command, confirmation, *p))

    def answers(self, mark, command):
        return [(t, m) for t, m in self.since(mark, 'COMMAND_ACK') if m.command == command]

    def do(self, command, *p, timeout=3, **more):
        """Sends it once. {'result', 'ms' (until the answer), 'mark', 't'}"""
        mark, t = self.mark(), time.monotonic()
        self.command(command, *p, **more)
        got = self.wait(mark, lambda m: m.get_type() == 'COMMAND_ACK' and m.command == command and m.target_system in (0, self.system), timeout)
        return {'result': RESULT.get(got[1].result, got[1].result) if got else None, 'ms': round((got[0] - t) * 1000) if got else None, 'mark': mark, 't': t}

    def texts(self, mark, t):
        """What it says, in ms after t"""
        return [(round((when - t) * 1000), m.severity, m.text) for when, m in self.since(mark, 'STATUSTEXT')]


b9.Gcs = Station


class World(b9.World):
    """gcs: the station that is measured. other: a link of its own, with ten heartbeats a second: the truth"""
    settled = sticks = False
    asks = False        # PX4 keeps HEARTBEAT at one a second; there each one is asked for
    def __init__(self, *arguments):
        super().__init__(*arguments)
        self.px = self.name == 'px4'
        self.modes = MODES[self.name]
        self.watch()

    def watch(self):
        for message, hz in ((0, 10), (1, 5), (33, 5), (245, 5)):
            self.other.command(INTERVAL, message, 1e6 / hz)
            time.sleep(0.1)
        self.asks = self.px
        if self.px: threading.Thread(target=self._ask, daemon=True).start()

    def _ask(self):
        while not self.other.stop:
            if self.sticks: super(Station, self.other).raw(mav.MAVLink_manual_control_message(1, 0, 0, 500, 0, 0))       # PX4: some modes need them to arm
            if self.asks: super(Station, self.other).raw(mav.MAVLink_command_long_message(1, 1, REQUEST, 0, 0, 0, 0, 0, 0, 0, 0))
            time.sleep(0.1)

    def mode_name(self, number):
        for name, mode in self.modes.items():
            if number == (mode[0] << 16 | mode[1] << 24 if self.px else mode): return name
        return hex(number)

    def _state_of(self, m): return bool(m.base_mode & 128), self.mode_name(m.custom_mode)

    def state(self):
        """(armed, mode) from a heartbeat that is still to come"""
        got = self.other.wait(self.other.mark(), lambda m: m.get_type() == 'HEARTBEAT' and m.get_srcComponent() == 1, 3)
        return self._state_of(got[1]) if got else None

    def beats(self, station, mark):
        return [(t, *self._state_of(m)) for t, m in station.since(mark, 'HEARTBEAT') if m.get_srcComponent() == 1]

    def history(self, station, mark, t):
        """The changes of state after the mark, in ms after t; the first is what it was"""
        result = []
        for when, armed, mode in self.beats(station, mark):
            if not result or result[-1][1:] != (armed, mode): result.append((round((when - t) * 1000), armed, mode))
        return result

    def until(self, armed=None, mode=None, timeout=5, station=None):
        """ms until a heartbeat says so, or None"""
        station, t = station or self.other, time.monotonic()
        got = station.wait(station.mark(), lambda m: m.get_type() == 'HEARTBEAT' and m.get_srcComponent() == 1
                           and armed in (None, self._state_of(m)[0]) and mode in (None, self._state_of(m)[1]), timeout)
        return round((got[0] - t) * 1000) if got else None

    def mode_params(self, mode):
        number = UNKNOWN_MODE[self.name] if mode == 'unknown' else self.modes[mode]
        return (1, *number) if self.px else (1, number)

    def mode(self, mode, station=None, **more): return (station or self.gcs).do(MODE, *self.mode_params(mode), **more)
    def arm(self, on=True, force=0, station=None, **more): return (station or self.gcs).do(ARM, float(on), float(force), **more)

    def altitude(self):
        got = self.other.wait(self.other.mark(), lambda m: m.get_type() == 'GLOBAL_POSITION_INT', 2)
        return round(got[1].relative_alt / 1000, 1) if got else None

    def ready(self, timeout=90, wanted=True):
        """s until the vehicle says in SYS_STATUS that it can be armed; None: not"""
        t = time.monotonic()
        got = self.other.wait(self.other.mark(), lambda m: m.get_type() == 'SYS_STATUS'
                              and bool(m.onboard_control_sensors_health & 0x10000000) == wanted, timeout)
        return round(got[0] - t, 1) if got else None

    def set(self, name, value):
        """A parameter, until the vehicle has confirmed it"""
        whole = self.px and isinstance(value, int)
        sent = struct.unpack('<f', struct.pack('<i', value))[0] if whole else float(value)
        for _ in range(5):
            mark = self.other.mark()
            self.other.raw(mav.MAVLink_param_set_message(1, 1, name.encode(), sent, 6 if whole else 9))
            got = self.other.wait(mark, lambda m: m.get_type() == 'PARAM_VALUE' and m.param_id == name, 1)
            if got and struct.pack('<f', got[1].param_value) == struct.pack('<f', sent): return True
        out('parameter not set', name=name, value=value)
        return False

    def ground(self):
        """Before each experiment: on the ground, disarmed, in the mode of rest, ready"""
        armed, _ = self.state()
        if armed:
            self.arm(False, station=self.other)
            if self.until(armed=False, timeout=2) is None:
                self.mode('land', station=self.other)
                if self.until(armed=False, timeout=90) is None: self.arm(False, 21196, station=self.other)
        if self.state()[1] != REST[self.name] or not self.settled:
            self.mode(REST[self.name], station=self.other)
            time.sleep(3)           # ArduPilot checks once a second, and by the mode: without a position it is ready in STABILIZE only
        if not self.settled and not self.px and not self.other.wait(0, lambda m: m.get_type() == 'STATUSTEXT' and 'is using GPS' in m.text, 60):
            out('no position')
        if self.ready() is None: out('not ready')
        self.settled = True
        time.sleep(1.2)

    def up(self, height=10):
        """In the air at this height, by the other station"""
        o = self.other
        if self.px:
            home = o.wait(o.mark(), lambda m: m.get_type() == 'GLOBAL_POSITION_INT', 2)[1]
            took = o.do(TAKEOFF, NAN, NAN, 0, NAN, NAN, NAN, home.alt / 1000 + height)['result'], self.arm(station=o)['result']
        else:
            took = self.mode('guided', station=o)['result'], self.arm(station=o)['result'], o.do(TAKEOFF, 0, 0, 0, 0, 0, 0, height)['result']
        got = o.wait(o.mark(), lambda m: m.get_type() == 'GLOBAL_POSITION_INT' and m.relative_alt > (height - 1) * 1000, 60)
        time.sleep(2)
        out('in the air', answers=took, reached=bool(got), altitude=self.altitude(), state=self.state())


def numbers(values):
    values = sorted(v for v in values if v is not None)
    return {'n': len(values), 'least': values[0], 'middle': values[len(values) // 2], 'most': values[-1]} if values else None


def e_early(w):
    """Arming right after the start (only as the first experiment): what the answer and the texts are until it can be armed"""
    g = w.gcs
    mark, t = g.mark(), time.monotonic()
    first = w.arm()
    time.sleep(1)
    out('armed at once', result=first['result'], ms=first['ms'], texts=g.texts(mark, t))
    out('ready', after_s=w.ready())


def e_arm(w):
    """Six times: until the answer, until the own link and the other one show it"""
    g = w.gcs
    w.ground()
    for on in (True, False):
        answer, own, truth, results = [], [], [], set()
        for i in range(6):
            w.arm(not on, station=w.other)
            w.until(armed=not on)
            time.sleep(1.2 + 0.17 * i)       # not always at the same time after a heartbeat
            other = w.other.mark()
            a = w.arm(on)
            results.add(a['result'])
            answer.append(a['ms'])
            if a['result'] != 'ACCEPTED': out('not accepted', on=on, **pick(a), texts=g.texts(a['mark'], a['t']))
            time.sleep(1.2)
            own.append(next((ms for ms, armed, _ in w.history(g, a['mark'], a['t']) if armed == on), None))
            truth.append(next((ms for ms, armed, _ in w.history(w.other, other, a['t']) if armed == on), None))
        out('arm' if on else 'disarm', results=sorted(map(str, results)), ms_answer=numbers(answer), ms_own_heartbeat=numbers(own), ms_ten_a_second=numbers(truth))
    w.ground()
    out('disarm while disarmed', **pick(w.arm(False)))
    w.arm()
    w.until(armed=True)
    a = w.arm()
    time.sleep(0.3)
    m = g.answers(a['mark'], ARM)[0][1]
    out('arm while armed', **pick(a), answer=dict(progress=m.progress, result_param2=m.result_param2, target=(m.target_system, m.target_component)))
    w.arm(False)
    for value in (0.5, 2):
        w.ground()
        a = g.do(ARM, value)
        time.sleep(0.5)
        out(f'param1 {value}', **pick(a), state=w.state(), texts=g.texts(a['mark'], a['t']))


def pick(a): return {'result': a['result'], 'ms': a['ms']}


def e_idle(w):
    """Armed and nothing else: when it disarms itself"""
    w.ground()
    mark, t = w.other.mark(), time.monotonic()
    w.arm()
    w.until(armed=True)
    w.until(armed=False, timeout=40)
    out('armed, no takeoff', history=w.history(w.other, mark, t), texts=w.gcs.texts(0, t)[-3:])


def refuse(w, on):
    """Something that forbids arming: a voltage that the battery does not have; no satellites"""
    ok = w.set('SIM_GPS_USED', 0 if on else 10) if w.px else w.set('BATT_ARM_VOLT', 13.5 if on else 0)
    out('arming is forbidden' if on else 'arming is allowed again', set=ok, after_s=w.ready(wanted=not on))


def events(w, mark, t):
    result = []
    for when, m in w.gcs.since(mark):
        if ident(m) == 410:
            number, _, sequence, _, _, levels = struct.unpack('<IIHBBB', raw_of(m)[:13])
            result.append((round((when - t) * 1000), number, sequence, levels & 15))
    return result


def e_reasons(w):
    """Arming that is refused: answer, texts, and in which order"""
    g = w.gcs
    w.ground()
    refuse(w, True)
    time.sleep(6)
    for wait in (0, 0.2, 1, 5):
        time.sleep(wait)
        a = w.arm()
        time.sleep(1.5)
        out(f'arm, {wait} s after the last', **pick(a), texts=g.texts(a['mark'], a['t']), events=events(w, a['mark'], a['t']), state=w.state())
    a = g.do(PREARM)
    time.sleep(1.5)
    out('RUN_PREARM_CHECKS', **pick(a), texts=g.texts(a['mark'], a['t']), events=events(w, a['mark'], a['t'])[:12])
    mark, t = g.mark(), time.monotonic()
    time.sleep(35)
    out('35 s without a command', texts=g.texts(mark, t), events=len(events(w, mark, t)))
    for force in (2989, 21196):
        a = w.arm(force=force)
        time.sleep(1.5)
        out(f'arm, param2 {force}', **pick(a), texts=g.texts(a['mark'], a['t']), state=w.state())
        w.arm(False)
        w.until(armed=False)
    refuse(w, False)
    w.ground()
    if not w.px:
        for mode in ('rtl', 'land', 'auto', 'brake', 'loiter', 'stabilize'):
            before = w.mode(mode)
            a = w.arm()
            time.sleep(1)
            out(f'arm in {mode}', mode_answer=before['result'], **pick(a), texts=g.texts(a['mark'], a['t']), state=w.state())
            w.arm(False)
            w.until(armed=False)
    else:
        for mode in ('mission', 'rtl', 'land', 'takeoff', 'position', 'manual', 'offboard'):
            before = w.mode(mode)
            time.sleep(1)
            a = w.arm()
            time.sleep(1)
            out(f'arm in {mode}', mode_answer=before['result'], **pick(a), texts=g.texts(a['mark'], a['t']), state=w.state())
            w.ground()
    w.ground()
    a = g.do(TAKEOFF, 0, 0, 0, 0, 0, 0, 10) if not w.px else None
    if a: time.sleep(1); out('takeoff while disarmed', **pick(a), texts=g.texts(a['mark'], a['t']))


def try_modes(w, names, rest):
    g = w.gcs
    for mode in names:
        if w.state()[1] != rest:
            w.mode(rest, station=w.other)
            w.until(mode=rest)
        time.sleep(0.3)
        other = w.other.mark()
        a = w.mode(mode)
        time.sleep(2)
        out(f'{rest} to {mode}', **pick(a), own=w.history(g, a['mark'], a['t']), truth=w.history(w.other, other, a['t']), texts=g.texts(a['mark'], a['t']))


def e_modes(w):
    """Each mode while disarmed and while armed on the ground"""
    g, rest = w.gcs, REST[w.name]
    w.ground()
    out('disarmed')
    try_modes(w, [*w.modes, 'unknown'], rest)
    w.ground()
    a = w.mode(rest)
    time.sleep(1.2)
    out('the mode that it has', **pick(a), own=w.beats(g, a['mark'])[:1])
    number = w.modes['rtl']
    mark, t = g.mark(), time.monotonic()
    g.raw(mav.MAVLink_set_mode_message(1, 1, number[0] << 16 | number[1] << 24 if w.px else number))
    time.sleep(2)
    out('SET_MODE instead', answers=[RESULT[m.result] for _, m in g.answers(mark, MODE)] + [RESULT[m.result] for _, m in g.answers(mark, 11)], own=w.history(g, mark, t))
    w.ground()
    w.set('COM_DISARM_PRFLT', -1.0) if w.px else w.set('DISARM_DELAY', 0)
    w.arm()
    out('armed on the ground', state=w.state())
    for mode in [*w.modes, 'unknown']:
        if mode == 'takeoff': continue
        if not w.state()[0]:
            w.ground()
            w.arm()
            w.until(armed=True)
        try_modes(w, [mode], rest)
    w.ground()
    w.set('COM_DISARM_PRFLT', 10.0) if w.px else w.set('DISARM_DELAY', 10)


def e_list(w):
    """AVAILABLE_MODES and CURRENT_MODE"""
    g = w.gcs
    w.asks = False
    mark = g.mark()
    a = g.do(REQUEST, 435, 0)
    time.sleep(4)
    modes = {}
    for _, m in g.since(mark):
        if ident(m) == 435:
            p = raw_of(m)
            custom, properties, count, index, standard = struct.unpack('<IIBBB', p[:11])
            modes[index] = (index, p[11:46].split(b'\0')[0].decode(), hex(custom), standard, properties, count)
    out('AVAILABLE_MODES, all', **pick(a), received=len([1 for _, m in g.since(mark) if ident(m) == 435]), modes=[modes[i] for i in sorted(modes)])
    count, names = max(m[-1] for m in modes.values()), {}
    for index in range(1, count + 1):
        mark = g.mark()
        g.do(REQUEST, 435, index)
        got = g.wait(mark, lambda m: ident(m) == 435 and raw_of(m)[9] == index, 1)
        if got: names[index] = raw_of(got[1])[11:46].split(b'\0')[0].decode() + f' {struct.unpack("<I", raw_of(got[1])[:4])[0]:#x}'
    out('AVAILABLE_MODES, one by one', wanted=count, got=len(names), modes=list(names.values()))
    mark = g.mark()
    a = g.do(REQUEST, 436)
    time.sleep(1)
    out('CURRENT_MODE', **pick(a), got=[struct.unpack('<IIB', raw_of(m)[:9]) for _, m in g.since(mark) if ident(m) == 436][:2])


def e_fields(w):
    """Who it is for, and the other form"""
    g = w.gcs
    for name, more in {'component 0': dict(component=0), 'component 190': dict(component=190), 'component 99': dict(component=99), 'system 0': dict(system=0),
                       'system 2': dict(system=2), 'system 0, component 0': dict(system=0, component=0), 'confirmation 3': dict(confirmation=3),
                       'COMMAND_INT': dict(whole=True)}.items():
        w.ground()
        a = w.arm(timeout=1.5, **more)
        time.sleep(0.5)
        out(f'arm, {name}', **pick(a), armed=w.state()[0], texts=g.texts(a['mark'], a['t']))
    w.ground()
    out('a command that does not exist', **pick(g.do(31999)))


def e_copies(w):
    """The same command again, at once or late"""
    g = w.gcs
    w.ground()
    mark, t = g.mark(), time.monotonic()
    for _ in range(3): g.command(ARM, 1)
    time.sleep(1.5)
    out('arm three times at once', answers=[(round((x - t) * 1000), RESULT[m.result]) for x, m in g.answers(mark, ARM)], state=w.state())
    for wait in (0.05, 0.5, 2):
        w.ground()
        w.arm()
        w.until(armed=True)
        a = w.arm(False)
        w.until(armed=False)
        time.sleep(wait)
        late = w.arm()
        time.sleep(1)
        out(f'arm, disarm, {wait} s later a copy of arm', disarm=a['result'], copy=late['result'], state=w.state())
    first, second = ('loiter', 'alt_hold') if not w.px else ('position', 'altitude')
    w.ground()
    w.mode(first)
    w.mode(second)
    w.until(mode=second)
    late = w.mode(first)
    time.sleep(1)
    out(f'{first}, {second}, then a copy of {first}', copy=late['result'], state=w.state())


def e_stations(w):
    """Two stations at once: whose answer comes where"""
    g, o = w.gcs, w.other
    w.ground()
    mark, other = g.mark(), o.mark()
    a = w.arm(station=o)
    time.sleep(1.5)
    seen = lambda s, m: [(x.command, RESULT[x.result], (x.target_system, x.target_component)) for _, x in s.since(m, 'COMMAND_ACK') if x.command != REQUEST]
    out('the other station arms', answer=a['result'], we_see=seen(g, mark), it_sees=seen(o, other), our_heartbeat=w.history(g, mark, a['t']))
    w.ground()
    mark, other = g.mark(), o.mark()
    g.command(ARM, 1)
    o.command(ARM, 0)
    time.sleep(1.5)
    out('we arm, it disarms at the same moment', we_see=seen(g, mark), it_sees=seen(o, other), state=w.state())


def e_burst(w):
    """Many commands without waiting for an answer"""
    g = w.gcs
    w.ground()
    w.asks = False       # it would take a place in the queue
    for command, p in ((MODE, w.mode_params(REST[w.name])), (REQUEST, (0,)), (INTERVAL, (0, 1e6))):
        for n in (4, 8, 12, 50):
            for gap in (0, 0.02) if n > 8 else (0,):
                mark = g.mark()
                t = time.monotonic()
                for _ in range(n):
                    g.command(command, *p)
                    if gap: time.sleep(gap)
                time.sleep(1)
                got = g.answers(mark, command)
                out(f'command {command}, {n} times, {gap * 1000:.0f} ms apart', answers=len(got), last_ms=round((got[-1][0] - t) * 1000) if got else None)
    mark = g.mark()
    for p in ((ARM, 1), (REQUEST, 0), (INTERVAL, 0, 1e6), (PREARM,), (MODE, *w.mode_params(REST[w.name]))): g.command(*p)
    time.sleep(2)
    out('five different ones at once', answers=[(m.command, RESULT[m.result]) for _, m in g.since(mark, 'COMMAND_ACK')])
    w.asks = w.px


def e_fresh(w):
    """A heartbeat when it is asked for: REQUEST_MESSAGE, and more of them a second"""
    g = w.gcs
    w.ground()
    took = []
    for i in range(6):
        time.sleep(0.23)
        mark, t = g.mark(), time.monotonic()
        a = g.do(REQUEST, 0)
        time.sleep(0.2)
        beats = w.beats(g, mark)
        took.append(round((beats[0][0] - t) * 1000) if beats else None)
    out('REQUEST_MESSAGE HEARTBEAT', result=a['result'], ms_until_one=took)
    for hz in (5, 1):
        a = g.do(INTERVAL, 0, 1e6 / hz)
        time.sleep(0.5)
        mark = g.mark()
        time.sleep(5)
        out(f'{hz} a second', **pick(a), in_5_s=len(w.beats(g, mark)))


def e_progress(w):
    """Commands that take long: IN_PROGRESS, a copy meanwhile, another command meanwhile, COMMAND_CANCEL"""
    g = w.gcs
    w.ground()
    line = lambda mark, t, *only: [(round((x - t) * 1000), m.command, RESULT[m.result], m.progress) for x, m in g.since(mark, 'COMMAND_ACK') if not only or m.command in only]
    def long(name, seconds, command, *p):
        mark, t = g.mark(), time.monotonic()
        g.command(command, *p)
        time.sleep(seconds)
        out(name, answers=line(mark, t), texts=g.texts(mark, t), state=w.state())
        time.sleep(1)
        mark, t = g.mark(), time.monotonic()
        g.command(command, *p)
        time.sleep(0.1)
        g.command(command, *p)
        w.gcs.command(REQUEST, 0)
        time.sleep(seconds)
        out('  a copy after 0.1 s, and another command', answers=line(mark, t), texts=g.texts(mark, t))
        time.sleep(1)
        mark, t = g.mark(), time.monotonic()
        g.command(command, *p)
        time.sleep(0.1)
        cancel(g, command)
        time.sleep(seconds)
        out('  COMMAND_CANCEL after 0.1 s', answers=line(mark, t))
    if w.px:
        w.set('COM_DISARM_PRFLT', -1.0)
        w.arm()
        w.until(armed=True)
        long('ACTUATOR_GROUP_TEST roll, armed', 2, GROUP_TEST, 0, 0.1)
        w.ground()
        w.set('COM_DISARM_PRFLT', 10.0)
        a = g.do(GROUP_TEST, 0, 0.1)
        out('ACTUATOR_GROUP_TEST roll, disarmed', **pick(a))
        long('DO_AUTOTUNE_ENABLE, disarmed', 3, AUTOTUNE, 1)
    else:
        w.set('ARSPD_ENABLE', 1)
        w.set('ARSPD_TYPE', 2)
        long('PREFLIGHT_CALIBRATION of the airspeed', 12, CALIBRATE, 0, 0, 1)
        w.set('ARSPD_ENABLE', 0)
    beats = g.mark()
    t = time.monotonic()
    a = g.do(CALIBRATE, 1, timeout=40)
    time.sleep(2)
    times = [x for x, *_ in w.beats(g, beats)]
    out('PREFLIGHT_CALIBRATION of the gyroscope', **pick(a), longest_ms_without_heartbeat=round(1000 * max((b - a for a, b in zip([t, *times], times)), default=0)), texts=g.texts(beats, t))


def cancel(g, command):
    """COMMAND_CANCEL (80), which this pymavlink does not know: command, target_system, target_component; crc_extra 14"""
    from pymavlink.generator.mavcrc import x25crc
    payload = struct.pack('<HBB', command, 1, 1)
    with g.lock:
        head = struct.pack('<BBBBBBBHB', 0xFD, len(payload), 0, 0, g.mav.seq, g.system, g.component, 80, 0)
        g.mav.seq = (g.mav.seq + 1) % 256
    crc = x25crc(head[1:] + payload + bytes([14])).crc
    g._out(head + payload + struct.pack('<H', crc))


def e_flying(w):
    """In the air: takeoff, disarm, each mode, a copy of takeoff, landing"""
    g, rest = w.gcs, REST[w.name]
    w.ground()
    mark, t = w.other.mark(), time.monotonic()
    w.up(10)
    out('takeoff', history=w.history(w.other, mark, t))
    a = w.arm(False)
    time.sleep(2)
    out('disarm in the air', **pick(a), texts=g.texts(a['mark'], a['t']), state=w.state(), altitude=w.altitude())
    a = w.arm()
    out('arm in the air', **pick(a))
    height = w.altitude()
    a = g.do(TAKEOFF, *((NAN, NAN, 0, NAN, NAN, NAN, 1760.0) if w.px else (0, 0, 0, 0, 0, 0, 10)))
    time.sleep(3)
    out('a copy of takeoff in the air', **pick(a), texts=g.texts(a['mark'], a['t']), state=w.state(), altitude=(height, w.altitude()))
    if w.state()[1] != rest: w.mode(rest, station=w.other)
    safe = [m for m in w.modes if m in ('position', 'altitude', 'mission', 'offboard', 'rtl', 'land', 'loiter', 'auto', 'brake', 'alt_hold')]
    def high():
        if w.altitude() < 7:            # without sticks some modes come down
            w.ground()
            w.up(10)
    for mode in [*safe, 'unknown']:
        high()
        out('altitude', m=w.altitude())
        try_modes(w, [mode], rest)
    high()
    w.mode(rest, station=w.other)
    w.until(mode=rest)
    out('altitude', m=w.altitude())
    a = w.mode('land')
    mark, t = w.other.mark(), a['t']
    w.until(armed=False, timeout=90)
    out('land', **pick(a), history=w.history(w.other, mark, t))
    a = g.do(TAKEOFF, *((NAN, NAN, 0, NAN, NAN, NAN, 1760.0) if w.px else (0, 0, 0, 0, 0, 0, 10)))
    time.sleep(3)
    out('a copy of takeoff after the landing', **pick(a), state=w.state(), altitude=w.altitude())


def e_cutoff(w):
    """Disarming in the air by force (param2 21196). The last one: the vehicle falls"""
    w.ground()
    w.up(10)
    mark = w.other.mark()
    a = w.arm(False, 21196)
    time.sleep(3)
    out('disarm by force at 10 m', **pick(a), history=w.history(w.other, mark, a['t']), texts=w.gcs.texts(a['mark'], a['t']), altitude=w.altitude())


def e_nan(w):
    """arm with param1 NaN. The very last one: the simulator of ArduCopter may end"""
    w.ground()
    a = w.gcs.do(ARM, NAN)
    time.sleep(1)
    out('param1 NaN', **pick(a), state=w.state(), simulator_ended=w.sim.process.poll())


def main():
    experiments = {k[2:]: v for k, v in globals().items() if k.startswith('e_')}
    parser = b9.options(__doc__)
    parser.add_argument('experiments', nargs='*', metavar='experiment', help=', '.join(experiments))
    chosen = parser.parse_args()
    if unknown := set(chosen.experiments) - set(experiments): parser.error(f'no experiment {", ".join(sorted(unknown))}')
    b9.heading(chosen)
    w = World(chosen.vehicle, getattr(chosen, chosen.vehicle), chosen.work.resolve(), chosen.instance)
    failed = 0
    try:
        for e in chosen.experiments or experiments:
            print(f'\n=== {chosen.vehicle} {e}', flush=True)
            t = time.monotonic()
            try:
                w.asks = w.px
                experiments[e](w)
            except Exception:
                failed += 1
                traceback.print_exc(file=sys.stdout)
            out('took', seconds=round(time.monotonic() - t, 1))
    finally: w.close()
    print(f'\ncomplete: {len(chosen.experiments or experiments)} experiments, {failed} broke off', flush=True)      # without this line it did not end
    return failed


if __name__ == '__main__':
    sys.exit(min(main(), 1))
