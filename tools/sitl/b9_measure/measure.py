#!/usr/bin/env python3
"""B9: what the mission protocol of the real autopilots does. Measures only: no expectation, no verdict (README.md).

  tools/sitl/b9_measure/measure.py --vehicle px4 --px4 DIR [--instance 8] [--work DIR] [experiment ...]

Without a name all experiments run, one after the other, with one simulator. Each prints lines of JSON; every mission
message of both stations goes to gcs.log and other.log in the folder of --work.
"""
import argparse, json, math, pathlib, random, shutil, socket, struct, subprocess, sys, threading, time, traceback, zlib
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from pymavlink.dialects.v20 import ardupilotmega as mav
from vehicles import VEHICLES, Ports

M, F, R = 0, 1, 2
NAME = {0: 'mission', 1: 'fence', 2: 'rally', 255: 'all'}
RES = {v: k[12:] for k, v in vars(mav).items() if k.startswith('MAV_MISSION_') and isinstance(v, int) and 'TYPE' not in k and 'STATE' not in k}


def opaque_of(m):
    """The last extension of MISSION_COUNT and MISSION_ACK; this pymavlink does not know it. Zeros at the end are cut off"""
    if hasattr(m, 'opaque_id'): return m.opaque_id
    at = {'MISSION_COUNT': 5, 'MISSION_ACK': 4}[m.get_type()]       # behind mission_type
    data = bytes(m.get_msgbuf())
    length = data[1]
    return int.from_bytes((data[10:10 + length] + bytes(16))[at:at + 4], 'little')


def current_of(m):
    data = bytes(m.get_msgbuf())
    p = data[10:10 + data[1]] + bytes(18)
    seq, total, state, mode, mission_id, fence_id, rally_id = struct.unpack('<HHBBIII', p[:18])
    return dict(seq=seq, total=total, state=state, mode=mode, mission_id=mission_id, fence_id=fence_id, rally_id=rally_id)


class Gcs:
    """A ground station on one link. Everything received is kept with its time."""
    def __init__(self, sock, stream=False, system=255, component=190, log=None):
        self.sock, self.peer = sock, None
        self.mav = mav.MAVLink(None, srcSystem=system, srcComponent=component)
        self.parser = mav.MAVLink(None)
        self.parser.robust_parsing = True
        self.system, self.component = system, component
        self.got, self.stream = [], stream
        self.lock = threading.Condition()
        self.delay = 0.0            # each way
        self.stop = False
        self.log = open(log, 'w', buffering=1) if log else None     # line by line: a restart of the computer took one away
        self.t0 = time.monotonic()
        threading.Thread(target=self._read, daemon=True).start()
        threading.Thread(target=self._beat, daemon=True).start()

    def _read(self):
        self.sock.settimeout(0.2)
        while not self.stop:
            try:
                data, self.peer = self.sock.recvfrom(65535) if not self.stream else (self.sock.recv(65535), None)
            except TimeoutError:
                continue
            except OSError:
                return
            now = time.monotonic()
            for m in self.parser.parse_buffer(data) or []:
                if m.get_type() == 'BAD_DATA': continue
                if self.delay:
                    threading.Timer(self.delay, self._take, (now + self.delay, m)).start()
                else:
                    self._take(now, m)

    def _take(self, now, m):
        with self.lock:
            self.got.append((now, m))
            if m.get_type().startswith('MISSION_') or m.get_type() == 'STATUSTEXT':
                self._note(f'{now - self.t0:9.3f} <- {m}')
            self.lock.notify_all()

    def _note(self, line):
        if self.log: self.log.write(line + '\n')

    def _beat(self):
        while not self.stop:
            if self.stream or self.peer:
                self.raw(mav.MAVLink_heartbeat_message(6, 8, 0, 0, 4, 3))
            time.sleep(1)

    def _out(self, data):
        try:
            self.sock.sendall(data) if self.stream or self.peer is None else self.sock.sendto(data, self.peer)
        except OSError:
            pass

    def raw(self, m):
        with self.lock:
            data = m.pack(self.mav)
            if m.get_type().startswith('MISSION_'):
                self._note(f'{time.monotonic() - self.t0:9.3f} -> {m}')
        threading.Timer(self.delay, self._out, (data,)).start() if self.delay else self._out(data)

    def mark(self):
        with self.lock:
            return len(self.got)

    def since(self, mark, *types):
        with self.lock:
            return [(t, m) for t, m in self.got[mark:] if not types or m.get_type() in types]

    def wait(self, mark, wanted, timeout):
        """(time, message, next mark) or None"""
        end = time.monotonic() + timeout
        with self.lock:
            i = mark
            while True:
                while i < len(self.got):
                    t, m = self.got[i]
                    i += 1
                    if wanted(m): return t, m, i
                left = end - time.monotonic()
                if left <= 0: return None
                self.lock.wait(left)

    def mine(self, m):
        return getattr(m, 'target_system', None) == self.system

    # messages
    def count(self, n, kind=M): self.raw(mav.MAVLink_mission_count_message(1, 1, n, kind))
    def list(self, kind=M): self.raw(mav.MAVLink_mission_request_list_message(1, 1, kind))
    def request(self, seq, kind=M): self.raw(mav.MAVLink_mission_request_int_message(1, 1, seq, kind))
    def ack(self, result=0, kind=M): self.raw(mav.MAVLink_mission_ack_message(1, 1, result, kind))
    def clear(self, kind=M): self.raw(mav.MAVLink_mission_clear_all_message(1, 1, kind))
    autocontinue = 1
    def item(self, it, seq, kind=M, current=0):
        cmd, frame, p, x, y, z = it
        self.raw(mav.MAVLink_mission_item_int_message(1, 1, seq, frame, cmd, current, self.autocontinue, *p, x, y, z, kind))

    def drain(self, seconds=0.5): time.sleep(seconds)

    def upload(self, items, kind=M, timeout=20, stop_after=None, current=0):
        """Answers what is asked. {'ack', 'seconds', 'requests': [(t, seq)], 'form', 'opaque'}"""
        mark, t0 = self.mark(), time.monotonic()
        self.count(len(items), kind)
        requests, form, i = [], set(), mark
        while True:
            got = self.wait(i, lambda m: m.get_type() in ('MISSION_REQUEST', 'MISSION_REQUEST_INT', 'MISSION_ACK') and self.mine(m)
                            and m.mission_type == kind, timeout)
            if not got: return {'ack': None, 'seconds': time.monotonic() - t0, 'requests': requests, 'form': form}
            t, m, i = got
            if m.get_type() == 'MISSION_ACK':
                return {'ack': RES[m.type], 'seconds': t - t0, 'requests': requests, 'form': form, 'opaque': opaque_of(m), 'mark': i}
            requests.append((t - t0, m.seq))
            form.add(m.get_type())
            if stop_after is not None and m.seq >= stop_after:
                assert m.seq == stop_after
                return {'ack': 'stopped', 'requests': requests, 'mark': i, 'form': form}
            self.item(items[m.seq], m.seq, kind, int(current == m.seq) if kind == M else 0)

    def download(self, kind=M, window=1, ack=True, timeout=1.5, most=6):
        mark, t0 = self.mark(), time.monotonic()
        for _ in range(most):
            self.list(kind)
            got = self.wait(mark, lambda m: m.get_type() == 'MISSION_COUNT' and self.mine(m) and m.mission_type == kind, timeout)
            if got: break
        else:
            return {'error': 'no count', 'said': self.said(mark)}
        n, opaque = got[1].count, opaque_of(got[1])
        items, out, i, nxt, lost = {}, {}, got[2], 0, 0
        while len(items) < n:
            now = time.monotonic()
            for s, (when, tries) in list(out.items()):
                if now - when > timeout:
                    if tries >= most: return {'error': f'no item {s}', 'items': items, 'count': n, 'said': self.said(mark), 'lost': lost}
                    lost += 1
                    out[s] = (now, tries + 1)
                    self.request(s, kind)
            while nxt < n and len(out) < window:
                out[nxt] = (now, 1)
                self.request(nxt, kind)
                nxt += 1
            got = self.wait(i, lambda m: (m.get_type() == 'MISSION_ITEM_INT' or m.get_type() == 'MISSION_ACK') and self.mine(m)
                            and m.mission_type == kind, 0.1)
            if not got: continue
            t, m, i = got
            if m.get_type() == 'MISSION_ACK':
                return {'error': RES[m.type], 'items': items, 'count': n, 'said': self.said(mark), 'lost': lost, 'seconds': t - t0}
            items[m.seq] = m
            out.pop(m.seq, None)
        seconds = time.monotonic() - t0
        if ack: self.ack(0, kind)
        return {'count': n, 'items': [items[s] for s in range(n)], 'seconds': seconds, 'opaque': opaque, 'lost': lost, 'said': self.said(mark)}

    def said(self, mark):
        return [m.text for _, m in self.since(mark, 'STATUSTEXT')]

    def acks(self, mark, kind=None):
        return [(round(t, 3), RES[m.type], NAME.get(m.mission_type)) for t, m in self.since(mark, 'MISSION_ACK') if self.mine(m) and kind in (None, m.mission_type)]


def wp(i, alt=30, cmd=16, frame=6, p=(0, 0, 0, 0)):
    return (cmd, frame, p, 426600000 + 1000 * i, 446400000 + 1000 * i, float(alt))
def mission(n, alt=30): return [wp(0, 1750, frame=5)] + [wp(i, alt) for i in range(1, n)]
def fence(n, d=0):      # one polygon
    return [(5001, 5, (n, 0, 0, 0), int((42.66 + 0.01 * math.cos(2 * math.pi * i / n)) * 1e7) + d, int((44.64 + 0.01 * math.sin(2 * math.pi * i / n)) * 1e7) + d, 0.0) for i in range(n)]
def rally(n, alt=40): return [(5100, 6, (0, 0, 0, 0), 426600000 + 5000 * i, 446400000 + 5000 * i, float(alt)) for i in range(n)]
MAKE = {M: mission, F: fence, R: rally}


def crc(items, autocontinue=1):
    """opaque_id of PX4: crc32part, start 0, no inversion"""
    c = 0
    for cmd, frame, p, x, y, z in items:
        for b in struct.pack('<BHB4fiif', frame, cmd, autocontinue, *p, x, y, z):
            c ^= b
            for _ in range(8): c = (c >> 1) ^ (0xEDB88320 if c & 1 else 0)
    return c


def brief(items): return [(m.seq, m.command, m.frame, round(m.z, 2), m.x) for m in items]


def out(name, **values):
    print(f'{name}: ' + json.dumps(values, default=str, ensure_ascii=False), flush=True)


class World:
    def __init__(self, name, built, work, instance):
        self.name = name
        cls = VEHICLES[name]
        self.ports = Ports(instance)
        shutil.rmtree(work, ignore_errors=True)
        (work / 'files').mkdir(parents=True)
        cls.fetch(work / 'files', built)
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.bind(('127.0.0.1', self.ports.vehicle))
        self.sim = cls(work / 'files', work, self.ports)
        self.gcs = Gcs(sock, log=work / 'gcs.log')
        self.other = Gcs(self.sim.connect(), stream=True, system=240, component=190, log=work / 'other.log')
        assert self.gcs.wait(0, lambda m: m.get_type() == 'HEARTBEAT', 20), 'no vehicle'
        # until it has a home
        for _ in range(90):
            mk = self.gcs.mark()
            self.gcs.raw(mav.MAVLink_command_long_message(1, 1, 512, 0, 242, 0, 0, 0, 0, 0, 0))
            if self.gcs.wait(mk, lambda m: m.get_type() == 'HOME_POSITION', 1): break
        else: out('no home')
        self.work = work

    def close(self):
        for g in (self.gcs, self.other):
            g.stop = True
        self.sim.close()
        for g in (self.gcs, self.other):
            g.sock.close()


def idle(w):
    """Ends what is open: PX4 takes a cancel; ArduPilot lets the same station begin again, so a whole upload ends it"""
    time.sleep(0.2)
    if w.name == 'px4':
        for g in (w.gcs, w.other):
            for k in (M, F, R): g.ack(15, k)
        time.sleep(0.3)
    else:
        for g in (w.gcs, w.other):
            for k in (M, F, R): g.upload(MAKE[k](5), k, timeout=2)


# ---- experiments

def e_empty(w):
    g = w.gcs
    for k in (M, F, R):
        d = g.download(k)
        out(f'empty {NAME[k]}', count=d.get('count'), opaque=d.get('opaque'), items=brief(d.get('items', [])), error=d.get('error'), said=d.get('said'))
    mk = g.mark()
    g.request(0, M)
    time.sleep(1)
    out('REQUEST_INT 0 with nothing open', got=[str(m)[:150] for _, m in g.since(mk) if m.get_type().startswith('MISSION_') and g.mine(m)], said=g.said(mk))


def e_clean(w):
    g = w.gcs
    for k, sizes in ((M, (15, 100, 500)), (F, (10, 60)), (R, (5, 30 if w.name == 'px4' else 5))):
        for n in sizes:
            items = MAKE[k](n)
            mk = g.mark()
            u = g.upload(items, k)
            t = [a for a, _ in u['requests']]
            gaps = sorted(b - a for a, b in zip(t, t[1:]))
            out(f'upload {NAME[k]} {n}', ack=u['ack'], seconds=round(u['seconds'], 3), requests=len(t), first_ms=round(t[0] * 1000, 1) if t else None,
                gap_ms=[round(gaps[len(gaps) // 2] * 1000, 1), round(gaps[-1] * 1000, 1)] if gaps else None, form=u['form'], opaque=u.get('opaque'), crc=crc(items), said=g.said(mk))
            time.sleep(0.3)
            for window in (1, 5, 20):
                d = g.download(k, window)
                out(f'  download window {window}', count=d.get('count'), seconds=round(d.get('seconds', 0), 3), lost=d.get('lost'), opaque=d.get('opaque'), error=d.get('error'), said=d['said'][:3])
                if d.get('error'): idle(w)


def e_current(w):
    g = w.gcs
    def show(what, wait=2.2):
        mk = g.mark()
        time.sleep(wait)
        ms = g.since(mk, 'MISSION_CURRENT')
        out(f'MISSION_CURRENT {what}', per_second=round(len(ms) / wait, 2), last=current_of(ms[-1][1]) if ms else None)
    show('at the start')
    m = mission(6)
    u = g.upload(m)
    show('after upload of 6')
    out('  crc', crc=crc(m), opaque=u.get('opaque'))
    u = g.upload(m)
    show('after the same again')
    f = fence(5)
    u = g.upload(f, F)
    show('after fence')
    out('  crc', crc=crc(f), opaque=u.get('opaque'))
    r = rally(3)
    u = g.upload(r, R)
    show('after rally')
    out('  crc', crc=crc(r), opaque=u.get('opaque'))
    mk = g.mark()
    t = time.monotonic()
    m2 = mission(6, 44)
    u = w.other.upload(m2)
    got = g.wait(mk, lambda x: x.get_type() == 'MISSION_CURRENT' and w.name == 'px4' and current_of(x)['mission_id'] == crc(m2), 5)
    out('another station uploads 6 others', ack=u['ack'], seen_by_id_s=round(got[0] - t, 2) if got else None)
    show('after it')
    mk = g.mark()
    w.other.clear(M)
    show('after the other cleared the mission')
    out('to us while the other wrote', messages=[str(x)[:120] for _, x in g.since(mk) if x.get_type() in ('MISSION_ACK', 'MISSION_COUNT', 'STATUSTEXT')])
    u = g.upload(mission(6))
    mk = g.mark()
    g.raw(mav.MAVLink_mission_set_current_message(1, 1, 3))
    time.sleep(1.5)
    out('MISSION_SET_CURRENT 3', got=[str(x) for _, x in g.since(mk, 'MISSION_CURRENT')][:3], said=g.said(mk))
    mk = g.mark()
    g.raw(mav.MAVLink_command_long_message(1, 1, 224, 0, 2, 0, 0, 0, 0, 0, 0))
    time.sleep(1.5)
    out('DO_SET_MISSION_CURRENT 2', got=[str(x) for _, x in g.since(mk, 'MISSION_CURRENT', 'COMMAND_ACK')][:4], said=g.said(mk))
    mk = g.mark()
    g.raw(mav.MAVLink_command_long_message(1, 1, 224, 0, 99, 0, 0, 0, 0, 0, 0))
    time.sleep(1.5)
    out('DO_SET_MISSION_CURRENT 99', got=[str(x) for _, x in g.since(mk, 'MISSION_CURRENT', 'COMMAND_ACK')][:4], said=g.said(mk))


def e_interval(w):
    """MISSION_CURRENT on request, and what tells of a change by another station"""
    g = w.gcs
    def per(what, seconds=3):
        mk = g.mark()
        time.sleep(seconds)
        ms = g.since(mk, 'MISSION_CURRENT')
        out(what, per_second=round(len(ms) / seconds, 2), last=current_of(ms[-1][1]) if ms else None)
    mk = g.mark()
    g.raw(mav.MAVLink_command_long_message(1, 1, 512, 0, 42, 0, 0, 0, 0, 0, 0))
    time.sleep(0.6)
    out('REQUEST_MESSAGE 42', got=[(m.get_type(), getattr(m, 'result', None)) for _, m in g.since(mk, 'MISSION_CURRENT', 'COMMAND_ACK')])
    mk = g.mark()
    g.raw(mav.MAVLink_command_long_message(1, 1, 511, 0, 42, 1e6, 0, 0, 0, 0, 0))
    time.sleep(0.3)
    out('SET_MESSAGE_INTERVAL 42 1 Hz', got=[m.result for _, m in g.since(mk, 'COMMAND_ACK')])
    per('  then')
    u = g.upload(mission(6))
    per('after 6 items', 2)
    for what, f in (('another station uploads as many others', lambda: w.other.upload(mission(6, 44))), ('another station uploads 9', lambda: w.other.upload(mission(9, 44))),
                    ('another station clears', lambda: w.other.clear(M)), ('another station writes a fence', lambda: w.other.upload(fence(5), F)), ('another station clears the fence', lambda: w.other.clear(F)),
                    ('another station writes rally points', lambda: w.other.upload(rally(3), R))):
        mk = g.mark()
        f()
        time.sleep(1.5)
        out(what, params=[(m.param_id, m.param_value) for _, m in g.since(mk, 'PARAM_VALUE') if 'TOTAL' in m.param_id], current=[current_of(m) for _, m in g.since(mk, 'MISSION_CURRENT')][-1:],
            fence_status=len(g.since(mk, 'FENCE_STATUS')), said=g.said(mk))


def e_setcurrent(w):
    g = w.gcs
    g.raw(mav.MAVLink_command_long_message(1, 1, 511, 0, 42, 5e5, 0, 0, 0, 0, 0))
    u = g.upload(mission(6))
    time.sleep(1)
    mk = g.mark()
    g.raw(mav.MAVLink_mission_set_current_message(1, 1, 3))
    time.sleep(4)
    out('MISSION_SET_CURRENT 3, not armed', seqs=[m.seq for _, m in g.since(mk, 'MISSION_CURRENT')], said=g.said(mk))
    d = g.download()
    out('  item with current=1', seq=[m.seq for m in d['items'] if m.current])
    mk = g.mark()
    g.upload(mission(6), current=2)
    time.sleep(2.5)
    out('upload with current=1 at item 2', seqs=[m.seq for _, m in g.since(mk, 'MISSION_CURRENT')])
    d = g.download()
    out('  item with current=1', seq=[m.seq for m in d['items'] if m.current])


def e_silent(w):
    """The station stops in the middle of an upload over another plan of the same kind"""
    g = w.gcs
    for k, old, new, stop in ((M, 8, 12, 5), (F, 8, 10, 4), (R, 5, 5, 2)):
        a = MAKE[k](old)
        b = [(*i[:5], 77.0) if k != F else (*i[:3], i[3] + 5000, *i[4:]) for i in MAKE[k](new)]
        assert g.upload(a, k)['ack'] == 'ACCEPTED'
        before = brief(g.download(k)['items'])
        u = g.upload(b, k, stop_after=stop)
        mk = u['mark']
        t0 = time.monotonic()
        time.sleep(11)
        req = [round(t - t0, 2) for t, m in g.since(mk, 'MISSION_REQUEST', 'MISSION_REQUEST_INT') if g.mine(m)]
        out(f'silent {NAME[k]}, item {stop} asked', again_at=req, acks=[(round(t - t0, 2), r) for t, r, _ in g.acks(mk)], said=g.said(mk))
        d = g.download(k)
        after = brief(d.get('items', []))
        out(f'  then the vehicle has', count=d.get('count'), kept_old=after == before, items=[(s, z if k != F else x % 10000) for s, _, _, z, x in after], error=d.get('error'))


def e_refused(w):
    g = w.gcs
    for k, bad in ((M, (30000, 6, (0, 0, 0, 0), 426600000, 446400000, 30.0)), (F, (16, 6, (0, 0, 0, 0), 426600000, 446400000, 30.0)), (R, (16, 6, (0, 0, 0, 0), 426600000, 446400000, 30.0)),
                   (F, (30000, 6, (0, 0, 0, 0), 426600000, 446400000, 30.0)), (R, (30000, 6, (0, 0, 0, 0), 426600000, 446400000, 30.0))):
        n = 5
        a = MAKE[k](n)
        assert g.upload(a, k)['ack'] == 'ACCEPTED'
        before = brief(g.download(k)['items'])
        b = [(*i[:5], 77.0) if k != F else (*i[:3], i[3] + 5000, *i[4:]) for i in a]
        b[3] = bad
        mk = g.mark()
        u = g.upload(b, k)
        time.sleep(0.5)
        out(f'{NAME[k]}, item 3 of {n} is command {bad[0]}', ack=u['ack'], asked=[s for _, s in u['requests']], acks=[r for _, r, _ in g.acks(mk)], said=g.said(mk))
        d = g.download(k)
        after = brief(d.get('items', []))
        out('  then the vehicle has', count=d.get('count'), kept_old=after == before, items=[(s, z if k != F else x % 10000) for s, _, _, z, x in after], error=d.get('error'))
        time.sleep(0.5)


def e_busy(w):
    g, o = w.gcs, w.other
    g.upload(mission(5))
    g.upload(fence(5), F)
    u = g.upload(mission(10, 50), stop_after=0)
    mk = g.mark()
    g.count(10)
    time.sleep(0.3)
    out('MISSION_COUNT again, item 0 wanted', acks=[r for _, r, _ in g.acks(mk)], asked=[m.seq for _, m in g.since(mk, 'MISSION_REQUEST', 'MISSION_REQUEST_INT')], said=g.said(mk))
    idle(w)
    u = g.upload(mission(10, 50), stop_after=4)
    mk = g.mark()
    g.count(10)
    time.sleep(0.3)
    out('MISSION_COUNT again, item 4 wanted', acks=[r for _, r, _ in g.acks(mk)], asked=[m.seq for _, m in g.since(mk, 'MISSION_REQUEST', 'MISSION_REQUEST_INT')], said=g.said(mk))
    idle(w)
    for what, act in (('MISSION_REQUEST_LIST, same part', lambda s: s.list(M)), ('MISSION_REQUEST_LIST, fence', lambda s: s.list(F)), ('MISSION_COUNT, fence', lambda s: s.count(4, F)), ('MISSION_COUNT, same part', lambda s: s.count(4, M)), ('CLEAR_ALL mission', lambda s: s.clear(M))):
        for who, s in (('we', g), ('another station', o)):
            g.upload(mission(5))
            u = g.upload(mission(10, 50), stop_after=4)
            mk = s.mark()
            mg = g.mark()
            act(s)
            time.sleep(0.4)
            out(f'upload open at item 4; {who}: {what}', acks=[(r, k) for _, r, k in s.acks(mk)], got=[str(m)[:90] for _, m in s.since(mk, 'MISSION_COUNT', 'MISSION_REQUEST', 'MISSION_REQUEST_INT') if s.mine(m)][:3], said=s.said(mk))
            idle(w)
    g.upload(mission(5))
    u = g.upload(mission(10, 50), stop_after=4)
    mk = g.mark()
    g.ack(15, M)
    time.sleep(0.4)
    out('we cancel (ACK OPERATION_CANCELLED)', acks=[r for _, r, _ in g.acks(mk)], asked=[m.seq for _, m in g.since(mk, 'MISSION_REQUEST', 'MISSION_REQUEST_INT')], said=g.said(mk))
    d = g.download(M, most=1)
    out('  a download right after it', count=d.get('count'), error=d.get('error'), said=d.get('said'))
    idle(w)


def e_two(w):
    """mission, fence and rally uploaded and read at the same time"""
    g = w.gcs
    res = {}
    ts = [threading.Thread(target=lambda k=k: res.update({NAME[k]: g.upload(MAKE[k](5), k, timeout=9)})) for k in (M, F, R)]
    [t.start() for t in ts]
    [t.join() for t in ts]
    out('three uploads at once', **{k: (v['ack'], round(v['seconds'], 2)) for k, v in res.items()})
    idle(w)
    res.clear()
    for k in (M, F, R): out(f'  one after the other {NAME[k]}', ack=g.upload(MAKE[k](5), k)['ack'])
    ts = [threading.Thread(target=lambda k=k: res.update({NAME[k]: g.download(k)})) for k in (M, F, R)]
    [t.start() for t in ts]
    [t.join() for t in ts]
    out('three downloads at once', **{k: (v.get('count'), v.get('error'), round(v.get('seconds', 0), 2)) for k, v in res.items()})
    idle(w)
    # a download that is not ended with an ACK
    for first, then in ((M, F), (M, M)):
        g.download(first, ack=False)
        mk = g.mark()
        t = time.monotonic()
        u = g.upload(MAKE[then](6), then, timeout=1)
        out(f'download {NAME[first]} without the last ACK, then upload {NAME[then]}', ack=u['ack'], said=g.said(mk))
        idle(w)
        g.download(first, ack=False)
        d = g.download(then, most=1)
        out(f'  then download {NAME[then]}', count=d.get('count'), error=d.get('error'), said=d.get('said'))
        idle(w)
    g.list(M)
    mk = g.mark()
    time.sleep(7)
    t0 = g.since(mk)[0][0]
    out('MISSION_REQUEST_LIST, then nothing', counts_at=[round(t - t0, 2) for t, m in g.since(mk, 'MISSION_COUNT') if g.mine(m)], said=g.said(mk))


def e_dup(w):
    g = w.gcs
    it = mission(6)
    base = lambda: g.upload(it, stop_after=3)
    def act(what, f, before=base, settle=0.4):
        before()
        mk = g.mark()
        f()
        time.sleep(settle)
        out(what, acks=[r for _, r, _ in g.acks(mk)], asked=[m.seq for _, m in g.since(mk, 'MISSION_REQUEST', 'MISSION_REQUEST_INT')], said=g.said(mk))
        idle(w)
    act('item 3 wanted; item 2 again', lambda: g.item(it[2], 2))
    act('item 3 wanted; item 5 comes', lambda: g.item(it[5], 5))
    act('item 3 wanted; item 3 twice', lambda: (g.item(it[3], 3), g.item(it[3], 3)))
    act('item 3 wanted; item 3 of the fence', lambda: g.item(fence(6)[3], 3, F))
    full = lambda: g.upload(it)
    act('done; last item again', lambda: g.item(it[5], 5), full)
    act('done; item 2 again', lambda: g.item(it[2], 2), full)
    act('done; count again (late copy)', lambda: g.count(6), full, 1.0)
    d = g.download(M)
    out('  and the vehicle has', count=d.get('count'), error=d.get('error'))
    def opened(n):
        def f():
            g.upload(it)
            g.list(M)
            time.sleep(0.1)
            for s in range(n):
                g.request(s)
                time.sleep(0.03)
        return f
    def req(what, seqs, n=4):
        opened(n)()
        mk = g.mark()
        [g.request(s) for s in seqs]
        time.sleep(0.4)
        out(what, items=[m.seq for _, m in g.since(mk, 'MISSION_ITEM_INT') if g.mine(m)], acks=[r for _, r, _ in g.acks(mk)], said=g.said(mk))
        idle(w)
    req('reading, 0-3 asked; 3 again', [3])
    req('reading, 0-3 asked; 2 again', [2])
    req('reading, 0-3 asked; 5 (4 left out)', [5])
    req('reading, 0-3 asked; 9 of 6', [9])
    opened(4)()
    mk = g.mark()
    g.list(M)
    time.sleep(0.4)
    out('reading, 0-3 asked; list again', counts=len([1 for _, m in g.since(mk, 'MISSION_COUNT') if g.mine(m)]), acks=[r for _, r, _ in g.acks(mk)], said=g.said(mk))
    idle(w)
    # the last ACK is lost: how else to know
    u = g.upload(it)
    mk = g.mark()
    g.item(it[5], 5)
    time.sleep(0.4)
    out('ACK lost, last item again', acks=[(r, ) for _, r, _ in g.acks(mk)], opaque=[opaque_of(m) for _, m in g.since(mk, 'MISSION_ACK')], crc=crc(it))


def e_limits(w):
    g = w.gcs
    for k in (M, F, R):
        assert g.upload(MAKE[k](5), k)['ack'] == 'ACCEPTED'
        mk = g.mark()
        g.count(60000, k)
        time.sleep(0.5)
        a = [r for _, r, _ in g.acks(mk)]
        q = len(g.since(mk, 'MISSION_REQUEST', 'MISSION_REQUEST_INT'))
        out(f'COUNT 60000 {NAME[k]}', acks=a, asked=q, said=g.said(mk))
        idle(w)
        d = g.download(k)
        out('  then the vehicle has', count=d.get('count'))
        # the most that it takes
        lo, hi = 1, 60000
        while lo < hi:
            mid = (lo + hi + 1) // 2
            mk = g.mark()
            g.count(mid, k)
            got = g.wait(mk, lambda m: m.get_type() in ('MISSION_ACK', 'MISSION_REQUEST', 'MISSION_REQUEST_INT') and g.mine(m), 2)
            ok = got and got[1].get_type() != 'MISSION_ACK'
            if ok and w.name == 'px4':
                g.ack(15, k)
                time.sleep(0.3)
            lo, hi = (mid, hi) if ok else (lo, mid - 1)
        out(f'  most {NAME[k]}', items=lo)
        idle(w)
        g.upload(MAKE[k](5), k)
        mk = g.mark()
        g.count(0, k)
        time.sleep(0.5)
        a = [r for _, r, _ in g.acks(mk)]
        d = g.download(k)
        out(f'  COUNT 0 {NAME[k]}', acks=a, then=d.get('count'))
        g.upload(MAKE[k](5), k)
        mk = g.mark()
        g.clear(k)
        time.sleep(0.5)
        a = [r for _, r, _ in g.acks(mk)]
        d = g.download(k)
        out(f'  CLEAR_ALL {NAME[k]}', acks=a, then=d.get('count'))
    [g.upload(MAKE[k](5), k) for k in (M, F, R)]
    mk = g.mark()
    g.clear(255)
    time.sleep(0.5)
    out('CLEAR_ALL all', acks=g.acks(mk), then=[g.download(k).get('count') for k in (M, F, R)])

NAN = float('nan')

def e_values(w):
    """What comes back of what was sent"""
    g = w.gcs
    cases = [wp(0, 1750, frame=5), wp(1, 30), wp(2, 30.123456, p=(5.4, 3.7, 2.2, 0)), wp(2, 30, p=(5.4, 3.7, 0, 0)), wp(3, 30, p=(0, 0, 0, 90)), wp(4, 30, p=(0, 0, 0, NAN)), wp(5, 1800.55, frame=0), wp(6, 40, frame=3), wp(7, 40, frame=5),
             (178, 2, (1, 7.5, -1, 0), 0, 0, 0.0), (178, 2, (1, 7.123456, -1, 0), 0, 0, 0.0), (177, 2, (2, 3, 0, 0), 0, 0, 0.0), (206, 2, (25.5, 0, 1, 0), 0, 0, 0.0), wp(12, 20, cmd=19, p=(12, 0, 1, NAN)), wp(13, 20, cmd=19, p=(12.6, 0, 30, 0)),
             (195, 6, (0, 0, 0, 0), 426600000, 446400000, 5.0), (93, 2, (4, -1, -1, -1), 0, 0, 0.0), wp(16, 25, cmd=22, p=(15, 0, 0, NAN)), (20, 2, (0, 0, 0, 0), 0, 0, 0.0), wp(18, 0, cmd=21, p=(0, 0, 0, NAN))]
    cases += [wp(19, 20, frame=10), wp(20, 20, cmd=82), wp(21, 20, cmd=18, p=(2, 0, 20.4, 0)), wp(22, 20, cmd=18, p=(300, 0, 500, 0))]
    good = []
    for c in cases:
        u = g.upload([cases[0], c])
        if u['ack'] != 'ACCEPTED':
            out(f'  refused {c}', ack=u['ack'])
            continue
        good.append(c)
    g.upload(good)
    d = g.download()
    for s, (c, m) in enumerate(zip(good, d['items'])):
        sent = (c[0], c[1], *c[2], c[3], c[4], c[5])
        has = (m.command, m.frame, m.param1, m.param2, m.param3, m.param4, m.x, m.y, m.z)
        names = ('command', 'frame', 'p1', 'p2', 'p3', 'p4', 'x', 'y', 'z')
        diff = {n: (a, round(b, 6) if isinstance(b, float) else b) for n, a, b in zip(names, sent, has) if a != b and not abs(a - b) < 1e-6 and not (a != a and b != b)}
        out(f'  {s} cmd {c[0]} frame {c[1]}', changed=diff, autocontinue=m.autocontinue, current=m.current)
    out('  opaque', count=d['opaque'], crc=crc(good))
    f = [(5003, 5, (100.7, 0, 0, 0), 426600000, 446400000, 12.0), (5004, 3, (30.25, 0, 0, 0), 426610000, 446410000, 0.0)] + fence(3)
    u = g.upload(f, F)
    d = g.download(F)
    out('fence', ack=u['ack'], items=[(m.command, m.frame, round(m.param1, 3), m.z) for m in d['items']])
    r = [(5100, 6, (0, 0, 0, 0), 426600000, 446400000, 40.6)]
    u = g.upload(r, R)
    out('one rally point at 40.6 m', ack=u['ack'], z=[m.z for m in g.download(R)['items']])
    r = [*r, (5100, 5, (0, 0, 0, 0), 426600000, 446400000, 1790.5), (5100, 3, (0, 0, 0, 90), 426600000, 446400000, 10.0)]
    u = g.upload(r, R)
    d = g.download(R)
    out('rally', ack=u['ack'], items=[(m.command, m.frame, m.param4, m.z) for m in d['items']])


def e_autocontinue(w):
    """autocontinue 0: what comes back, and what PX4 counts"""
    g = w.gcs
    for kind in (M, F, R):
        items = MAKE[kind](4)
        g.autocontinue = 0
        try: u = g.upload(items, kind)
        finally: g.autocontinue = 1
        time.sleep(1)
        d = g.download(kind)
        out(f'autocontinue 0, {NAME[kind]}', ack=u['ack'], back=[m.autocontinue for m in d.get('items', [])], opaque=u.get('opaque'),
            crc_with_0=crc(items, 0), crc_with_1=crc(items), error=d.get('error'))


def e_timesync(w):
    """TIMESYNC: is it answered, how fast; while a plan goes there and back; when a quarter gets lost and copies come"""
    g = w.gcs
    choose = random.Random(1)
    number = iter(range(10 ** 15 + 7, 10 ** 16, 1000003))        # unique, and larger than a double holds
    def ping(name, n, gap):
        sent, mark = {}, g.mark()
        for _ in range(n):
            ts = next(number)
            sent[ts] = time.monotonic()
            g.raw(mav.MAVLink_timesync_message(0, ts))
            time.sleep(gap)
        time.sleep(1.2)
        answers = [(t, m) for t, m in g.since(mark, 'TIMESYNC') if m.tc1]
        trips, foreign = {}, 0
        for t, m in answers:
            if m.ts1 in sent: trips.setdefault(m.ts1, (t - sent[m.ts1]) * 1000)
            else: foreign += 1
        ms = sorted(trips.values())
        out(name, sent=n, answered=len(ms), copies=len(answers) - len(ms) - foreign, foreign=foreign, asked_of_us=len([1 for _, m in g.since(mark, 'TIMESYNC') if not m.tc1]),
            ms=[round(x, 1) for x in (ms[0], ms[len(ms) // 2], ms[-1])] if ms else None)
    ping('alone', 20, 0.1)
    ping('20 at once', 20, 0)
    big = mission(500)
    done = []
    def there_and_back():
        for _ in range(3):
            u = g.upload(big)
            d = g.download(window=5)
            done.append((u['ack'], d.get('count'), d.get('error')))
    t = threading.Thread(target=there_and_back)
    t.start()
    while t.is_alive(): ping('while 500 items go there and back', 10, 0.1)
    t.join()
    out('  the plans', done=done)
    send, take = g._out, g._take
    def twice(way, *a):
        for _ in range(0 if choose.random() < 0.25 else 2 if choose.random() < 0.4 else 1):
            threading.Timer(0.05 + choose.random() * 0.1, way, a).start()
    g._out = lambda data: twice(send, data)
    g._take = lambda now, m: twice(lambda x: take(time.monotonic(), x), m)
    try: ping('a quarter is lost each way, 40% twice, 50 to 150 ms', 100, 0.1)
    finally: g._out, g._take = send, take


def e_erase(w):
    g = w.gcs
    for _ in range(5):
        g.upload(fence(6), F)
        time.sleep(1.5)
        out('polygon', count=g.download(F)['count'])
        mk = g.mark()
        t = time.monotonic()
        u = g.upload([(5003, 5, (300, 0, 0, 0), 426600000, 446400000, 0.0)], F)
        res = []
        while time.monotonic() < t + 2:
            d = g.download(F)
            res.append((round(time.monotonic() - t, 2), d.get('count')))
            time.sleep(0.02)
        changes = [r for i, r in enumerate(res) if not i or res[i - 1][1] != r[1]]
        out('one circle in its place', ack=u['ack'], count_over_time=changes, FENCE_TOTAL=[(round(a - t, 2), m.param_value) for a, m in g.since(mk, 'PARAM_VALUE') if m.param_id == 'FENCE_TOTAL'], said=g.said(mk))


def e_slow(w):
    """A round trip of 0.2, 0.8 and 2 s, without loss"""
    g = w.gcs
    for ms in (100, 400, 1000):
        g.delay = ms / 1000
        items = mission(15)
        mk = g.mark()
        u = g.upload(items, timeout=12)
        time.sleep(3 * g.delay + 1)
        out(f'{ms} ms each way: upload 15', ack=u['ack'], seconds=round(u['seconds'], 1), requests=len(u['requests']), later_acks=[r for _, r, _ in g.acks(u.get('mark', mk))], said=sorted(set(g.said(mk))))
        d = g.download(timeout=2 * g.delay + 1.5)
        out('  download', count=d.get('count'), seconds=round(d.get('seconds', 0), 1), error=d.get('error'), said=sorted(set(d.get('said', []))))
        g.delay = 0
        idle(w)


def options(description, **more):
    """What both scripts are told on the command line"""
    parser = argparse.ArgumentParser(description=description, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--vehicle', choices=VEHICLES, default='arducopter')
    parser.add_argument('--arducopter', type=pathlib.Path, metavar='FILE', help='built on this computer (tools/sitl/README.md)')
    parser.add_argument('--px4', type=pathlib.Path, metavar='DIR', help='build/px4_sitl_sih, built on this computer')
    parser.add_argument('--instance', type=int, default=8, choices=range(10), metavar='0..9')
    parser.add_argument('--work', type=pathlib.Path, default=pathlib.Path('sitl-work'), help='is emptied first')
    return parser


def heading(chosen):
    """What a result was made with"""
    commit = subprocess.run(['git', '-C', pathlib.Path(__file__).parent, 'describe', '--always', '--dirty'], capture_output=True, text=True).stdout.strip()
    print(f'{time.strftime("%Y-%m-%d %H:%M:%S")} {chosen.vehicle} {VEHICLES[chosen.vehicle].version}, scripts {commit}', flush=True)


def main():
    experiments = {k[2:]: v for k, v in globals().items() if k.startswith('e_')}
    parser = options(__doc__)
    parser.add_argument('experiments', nargs='*', metavar='experiment', help=', '.join(experiments))
    chosen = parser.parse_args()
    if unknown := set(chosen.experiments) - set(experiments): parser.error(f'no experiment {", ".join(sorted(unknown))}')
    heading(chosen)
    w = World(chosen.vehicle, getattr(chosen, chosen.vehicle), chosen.work.resolve(), chosen.instance)
    failed = 0
    try:
        for e in chosen.experiments or experiments:
            print(f'\n=== {chosen.vehicle} {e}', flush=True)
            t = time.monotonic()
            try:
                if e != 'empty': idle(w)       # it uploads a plan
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
