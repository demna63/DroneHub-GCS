#!/usr/bin/env python3
"""B9, before the uploading: what a new mission does to a vehicle that is armed, and where a new mission begins. Measures only (README.md).

  tools/sitl/b9_measure/flying.py --vehicle px4 --px4 DIR [--instance 8] [--work DIR] [experiment ...]

The missions: A goes north and B goes east, a waypoint every 30 m, so the position tells which one is flown.
"""
import importlib.util, math, pathlib, sys, time
HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
_spec = importlib.util.spec_from_file_location('b10', HERE.parent / 'b10_measure' / 'measure.py')      # arming, modes, taking off
b10 = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(b10)
b9, mav, out = b10.b9, b10.mav, b10.out
from vehicles import HOME

FLIES = {'arducopter': 'auto', 'px4': 'mission'}
COUNT = 9           # waypoints of each mission


def plan(w, east):
    """As the vehicle counts. The same number of items in A and B"""
    height = 20 if east else 15
    def at(n):
        d = 30 * n / 111320
        return (0, d / math.cos(math.radians(HOME[0]))) if east else (d, 0)
    def item(command, n):
        lat, lon = at(n)
        return (command, 6, (0, 0, 0, 0), round((HOME[0] + lat) * 1e7), round((HOME[1] + lon) * 1e7), float(height))
    items = [item(22, 0)] + [item(16, n) for n in range(1, COUNT + 1)]
    return items if w.px else [b9.wp(0, HOME[2], frame=0)] + items


def first(w): return 0 if w.px else 1       # the first item of the user


def upload(w, east, **more): return w.gcs.upload(plan(w, east), current=first(w), **more)


def now(w):
    """The current item of the user, from 1, and where the vehicle is, in metres"""
    o = w.other
    c = o.wait(o.mark(), lambda m: m.get_type() == 'MISSION_CURRENT', 3)
    p = o.wait(o.mark(), lambda m: m.get_type() == 'GLOBAL_POSITION_INT', 3)
    armed, mode = w.state()
    return dict(item=b9.current_of(c[1])['seq'] + 1 - first(w) if c else None, north=round((p[1].lat / 1e7 - HOME[0]) * 111320),
                east=round((p[1].lon / 1e7 - HOME[1]) * 111320 * math.cos(math.radians(HOME[0]))), up=round(p[1].relative_alt / 1000), armed=armed, mode=mode)


def watch(w, mark, t):
    """The current items after the mark: (ms after t, item of the user), each change once"""
    seen = []
    for when, m in w.other.since(mark, 'MISSION_CURRENT'):
        item = b9.current_of(m)['seq'] + 1 - first(w)
        if not seen or seen[-1][1] != item: seen.append((round((when - t) * 1000), item))
    return seen


def holds(w):
    """What is in the vehicle, item by item: A, B, or ? (the home position is left out)"""
    d = w.gcs.download()
    if d.get('error') or 'items' not in d: return d.get('error')
    a, b = plan(w, False), plan(w, True)
    def which(m):
        for name, items in (('A', a), ('B', b)):
            if m.seq < len(items) and (m.command, m.x, m.y) == (items[m.seq][0], items[m.seq][3], items[m.seq][4]) and abs(m.z - items[m.seq][5]) < 0.02: return name
        return '?'
    return ''.join(which(m) for m in d['items'][first(w):])


def until_item(w, item, timeout=60):
    return bool(w.other.wait(w.other.mark(), lambda m: m.get_type() == 'MISSION_CURRENT' and b9.current_of(m)['seq'] + 1 - first(w) >= item, timeout))


def fly(w):
    """From the ground into the mission, as an operator does it"""
    if w.px:
        w.mode('mission', station=w.other)
        w.arm(station=w.other)
    else:
        w.up(10)
        w.mode('auto', station=w.other)


def begins(w, what):
    mark, t = w.other.mark(), time.monotonic()
    fly(w)
    time.sleep(14)
    out(f'  {what}: flown', items=watch(w, mark, t), now=now(w), said=[text for _, _, text in w.other.texts(mark, t)][-6:])
    w.ground()


def e_begins(w):
    """Where a new mission begins that was uploaded on the ground"""
    for restart in ((None,) if w.px else (0, 1)):
        if restart is not None: w.set('MIS_RESTART', restart)
        out('MIS_RESTART', value=restart)
        w.ground()
        upload(w, False)
        w.gcs.raw(mav.MAVLink_mission_set_current_message(1, 1, 3 + first(w) - 1))
        time.sleep(1.5)
        before = now(w)['item']
        u = upload(w, True)
        time.sleep(1.5)
        out('set to 3 on the ground, then B uploaded', before=before, ack=u['ack'], after=now(w)['item'])
        begins(w, 'set to 3')
        upload(w, False)
        time.sleep(1.5)
        fly(w)
        until_item(w, 4)
        w.ground()
        time.sleep(1.5)
        before = now(w)['item']
        u = upload(w, True)
        time.sleep(1.5)
        out('A flown to item 4, landed, disarmed, then B uploaded', before=before, ack=u['ack'], after=now(w)['item'])
        begins(w, 'flown partly')
    if not w.px: w.set('MIS_RESTART', 0)


def e_uploads(w):
    """An upload to a vehicle that flies: whole, and stopped after 6 items; in the mode of the mission and in another one"""
    for other in (False, True):
        for stop in (None, 5 + first(w)):
            w.ground()
            upload(w, False)
            time.sleep(1.5)
            fly(w)
            until_item(w, 3)
            if other: w.mode(b10.REST[w.name], station=w.other)
            time.sleep(1)
            before = now(w)
            mark, t = w.other.mark(), time.monotonic()
            u = upload(w, True, stop_after=stop, timeout=5)
            time.sleep(12)          # both have given the open upload up by then
            out(f'{"another mode" if other else "in the mission"}, B {"whole" if stop is None else "stopped"}', before=before, ack=u['ack'], items=watch(w, mark, t),
                after=now(w), history=w.history(w.other, mark, t), said=[text for _, _, text in w.other.texts(mark, t)])
            out('  in the vehicle', holds=holds(w))
            if other:
                mark, t = w.other.mark(), time.monotonic()
                w.mode(FLIES[w.name], station=w.other)
                time.sleep(8)
                out('  the mission goes on', items=watch(w, mark, t), now=now(w))


def e_arms(w):
    """It is armed in the middle of an upload on the ground: the upload goes on, or it stops there"""
    for goes_on in (True, False):
        w.ground()
        upload(w, False)
        time.sleep(1)
        g, items = w.gcs, plan(w, True)
        middle = 5 + first(w)
        u = upload(w, True, stop_after=middle, timeout=5)
        a = w.arm(station=w.other)
        ack = None
        if goes_on:
            i = u['mark']
            g.item(items[middle], middle)
            while got := g.wait(i, lambda m: m.get_type() in ('MISSION_REQUEST', 'MISSION_REQUEST_INT', 'MISSION_ACK') and g.mine(m) and m.mission_type == 0, 3):
                _, m, i = got
                if m.get_type() == 'MISSION_ACK':
                    ack = b9.RES[m.type]
                    break
                g.item(items[m.seq], m.seq)
        else: time.sleep(9)
        out('armed after 5 items, the upload ' + ('goes on' if goes_on else 'stops'), arm=a['result'], ack=ack, now=now(w), holds=holds(w))


def main():
    b10.e_begins, b10.e_uploads, b10.e_arms = e_begins, e_uploads, e_arms
    for name in [k for k in vars(b10) if k.startswith('e_') and k not in ('e_begins', 'e_uploads', 'e_arms')]: delattr(b10, name)
    b10.__doc__ = __doc__
    watched = b10.World.watch
    def watch_all(self):
        watched(self)
        self.other.command(b10.INTERVAL, 42, 2e5)       # MISSION_CURRENT; ArduPilot does not send it by itself
    b10.World.watch = watch_all
    return b10.main()


if __name__ == '__main__':
    sys.exit(min(main(), 1))
