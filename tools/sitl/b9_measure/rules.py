#!/usr/bin/env python3
"""B9: the rules of docs/B9_MISSION_PLAN_ka.md (part 2) as a prototype, tried on the real autopilots (README.md).

  tools/sitl/b9_measure/rules.py --vehicle px4 --px4 DIR bad-link --rounds 8        # loss, copies, disorder, delay
  tools/sitl/b9_measure/rules.py --arducopter FILE round-trip                       # 2 s, without loss

Whether a plan really is in the vehicle is read on another link, without the proxy.
"""
import collections, pathlib, shutil, socket, sys, time
from measure import (F, M, NAME, R, RES, Gcs, World, crc, fence, heading, mission, opaque_of, options, rally)
from proxy import TO_APP, TO_VEHICLE, Disorder, Loss, Proxy
from vehicles import VEHICLES, Ports


class Rules:
    """T: without any answer; read back is the judge, except when PX4 names the CRC"""
    def __init__(self, g, px): self.g, self.px, self.sends = g, px, collections.Counter()

    def upload(self, items, kind, T=1.5, limit=40):
        g = self.g
        mark = g.mark()
        i = mark
        crc_ = crc(items)
        sent = set()
        tries = 0
        refusal = None
        last = time.monotonic()
        began = last
        g.count(len(items), kind)
        self.sends['count'] += 1
        want = lambda m: m.get_type() in ('MISSION_REQUEST', 'MISSION_REQUEST_INT', 'MISSION_ACK') and g.mine(m) and m.mission_type == kind
        notes = collections.Counter()
        while time.monotonic() < began + limit:
            got = g.wait(i, want, max(0.01, last + T - time.monotonic()))
            if got:
                t, m, i = got
                if m.get_type() == 'MISSION_ACK':
                    r = RES[m.type]
                    notes[r] += 1
                    if r == 'ACCEPTED':
                        if self.px and opaque_of(m) == crc_: return 'uploaded by crc', notes
                        if len(sent) == len(items) and not self.px: return self.judge(items, kind, notes, 'accepted')
                    elif r not in ('INVALID_SEQUENCE',): refusal = r        # counts only when no request follows
                    continue
                if m.seq < len(items):
                    refusal = None
                    g.item(items[m.seq], m.seq, kind, int(m.seq == 0 and kind == M))
                    self.sends[kind, m.seq] += 1
                    sent.add(m.seq)
                    last = time.monotonic()
                    tries = 0
                continue
            if refusal and refusal != 'ERROR': return self.judge(items, kind, notes, 'refused ' + refusal)
            if len(sent) == len(items): return self.judge(items, kind, notes, 'no answer')
            tries += 1
            if tries > 5: return self.judge(items, kind, notes, 'silent')
            if not sent:
                g.count(len(items), kind)
                self.sends['count'] += 1
                refusal = None       # else the vehicle asks by itself
            last = time.monotonic()
        return 'time', notes

    def judge(self, items, kind, notes, why):
        d = self.read(kind)
        if 'items' not in d or d.get('error'): return f'unknown ({why}; {d.get("error")})', notes
        there = same(sent_items(items), received(d['items']), kind == M and not self.px)
        return ('uploaded by read back' if there else 'other plan') + f' ({why})', notes

    def read(self, kind, T=1.5):
        """One request at a time; PX4 breaks off: again, 0.3 s later"""
        g = self.g
        breaks = 0
        while breaks < 12:
            mark = g.mark()
            i = mark
            n = None
            for _ in range(5):
                g.list(kind)
                got = g.wait(i, lambda m: m.get_type() == 'MISSION_COUNT' and g.mine(m) and m.mission_type == kind, T)
                if got:
                    n, op, i = got[1].count, opaque_of(got[1]), mark
                    break
            if n is None: return {'error': 'no count', 'breaks': breaks}
            items, broken = {}, False
            while len(items) < n and not broken:
                s = len(items)
                for _ in range(6):
                    g.request(s, kind)
                    got = g.wait(i, lambda m: g.mine(m) and getattr(m, 'mission_type', None) == kind and (m.get_type() == 'MISSION_ITEM_INT' and m.seq == s or m.get_type() == 'MISSION_ACK' and m.type not in (0,)), T)
                    if got:
                        i = got[2]
                        if got[1].get_type() == 'MISSION_ACK': broken = True
                        else: items[s] = got[1]
                        break
                else: return {'error': f'no item {s}', 'breaks': breaks}
            if broken:
                breaks += 1
                time.sleep(0.3)
                continue
            g.ack(0, kind)
            its = [items[s] for s in range(n)]
            return {'items': its, 'count': n, 'opaque': op, 'breaks': breaks}
        return {'error': 'broken off', 'breaks': breaks}


INT_FRAMES = {5: 0, 6: 3, 11: 10}      # the same frame with and without _INT


def item(command, frame, params, x, y, z): return command, INT_FRAMES.get(frame, frame), *params, x, y, z
def sent_items(items): return [item(*c) for c in items]
def received(items): return [item(m.command, m.frame, (m.param1, m.param2, m.param3, m.param4), m.x, m.y, m.z) for m in items]


def same(a, b, home):
    """By the limits of the plan: command and frame exactly, parameters 1e-3, position 2e-7 degrees, altitude 0.02 m. home: item 0 is the
    vehicle's own"""
    limits = (0, 0, 1e-3, 1e-3, 1e-3, 1e-3, 2, 2, 0.02)
    return len(a) == len(b) and all(abs(p - q) <= limit for one, two in zip(a[home:], b[home:]) for p, q, limit in zip(one, two, limits))


def bad_link(chosen):
    name, work, px = chosen.vehicle, chosen.work.resolve(), chosen.vehicle == 'px4'
    ports = Ports(chosen.instance)
    shutil.rmtree(work, ignore_errors=True)
    (work / 'files').mkdir(parents=True)
    cls = VEHICLES[name]
    cls.fetch(work / 'files', getattr(chosen, name))
    sim = cls(work / 'files', work, ports)
    proxy = Proxy(ports.vehicle, ports.app)
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(('127.0.0.1', ports.app))
    g = Gcs(sock, log=work / 'gcs.log')
    o = Gcs(sim.connect(), True, 240, 190, log=work / 'other.log')
    g.wait(0, lambda m: m.get_type() == 'HEARTBEAT', 20)
    time.sleep(3 if px else 12)
    tally, bad = collections.Counter(), []
    try:
        for n in range(chosen.rounds):
            seed = chosen.seed + n
            r = Rules(g, px)
            waypoints = [(c[0], c[1], (i % 5, 0, 0, 0), *c[3:]) for i, c in enumerate(mission(8 + seed % 7, 30 + seed % 50))]      # each with a delay
            plan_ = {M: waypoints, F: fence(5 + seed % 4, seed * 10), R: rally(3 + seed % 3, 40 + seed % 50)}
            for kind in (M, F, R):
                proxy.use(Loss(seed=seed, rate=0.25, messages=['MISSION_COUNT', 'MISSION_REQUEST', 'MISSION_REQUEST_INT', 'MISSION_ITEM_INT', 'MISSION_ACK', 'MISSION_REQUEST_LIST']))
                proxy.disorder({TO_APP: Disorder(seed=seed, dup=0.4, reorder=4, delay=50, jitter=100), TO_VEHICLE: Disorder(seed=seed + 1000, dup=0.4, reorder=2, delay=50, jitter=100)})
                t = time.monotonic()
                said, notes = r.upload(plan_[kind], kind)
                up = time.monotonic() - t
                t = time.monotonic()
                d = r.read(kind)
                down = time.monotonic() - t
                proxy.use(Loss())
                proxy.disorder({})
                time.sleep(0.25)
                truth = None
                for _ in range(8):
                    td = o.download(kind)
                    if not td.get('error'):
                        truth = received(td['items'])
                        break
                    time.sleep(1)
                home = kind == M and not px
                there = truth is not None and same(sent_items(plan_[kind]), truth, home)
                readright = not d.get('error') and truth is not None and same(received(d['items']), truth, home)
                tally[said.split(' (')[0], 'in the vehicle' if there else 'NOT in the vehicle'] += 1
                tally['read right' if readright else 'read ' + str(d.get('error'))] += 1
                tally['broken off reads'] += d.get('breaks', 0)
                if said.startswith('uploaded') != there or not readright or not said.startswith('uploaded'): bad.append((seed, NAME[kind], said, there, dict(notes), d.get('error')))
                print(f'{seed} {NAME[kind]:8} {said:45} {there} up {up:.1f} down {down:.1f} s, {dict(notes)}, breaks {d.get("breaks")}, most sends {max(r.sends.values())}', flush=True)
    finally:
        for x in (g, o):
            x.stop = True
        proxy.close()
        sim.close()
    print('tally', {str(k): v for k, v in tally.items()})
    print('bad', bad)
    print(f'complete: {chosen.rounds} seeds from {chosen.seed}')      # without this line it did not end


def round_trip(chosen):
    """1 s each way"""
    w = World(chosen.vehicle, getattr(chosen, chosen.vehicle), chosen.work.resolve(), chosen.instance)
    g, items = w.gcs, mission(15, 41)
    r = Rules(g, chosen.vehicle == 'px4')
    mark, t = g.mark(), time.monotonic()
    g.delay = 1.0
    said, notes = r.upload(items, M, T=3.5, limit=90)
    whole = time.monotonic() - t
    g.delay = 0
    time.sleep(3)
    d = w.other.download(M)
    accepted = [round(x - t, 1) for x, m in g.since(mark, 'MISSION_ACK') if g.mine(m) and m.type == 0]
    print('round trip 2 s, 15 items:', said, dict(notes), 'accepted after s', accepted, 'with the read back', round(whole, 1), 'items sent',
          sum(v for k, v in r.sends.items() if k != 'count'), 'in the vehicle', d.get('count'), d['items'][1].z if d.get('items') else None)
    w.close()
    print('complete')


if __name__ == '__main__':
    parser = options(__doc__)
    parser.add_argument('what', choices=('bad-link', 'round-trip'))
    parser.add_argument('--rounds', type=int, default=8, help='of bad-link: each with its own seed and the three parts')
    parser.add_argument('--seed', type=int, default=1, help='of the first round')
    chosen = parser.parse_args()
    heading(chosen)
    {'bad-link': bad_link, 'round-trip': round_trip}[chosen.what](chosen)
