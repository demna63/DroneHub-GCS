#!/usr/bin/env python3
"""B10: the rules of docs/B10_VEHICLE_PLAN_ka.md (part 2) as a prototype, tried on the real autopilots (README.md).

  tools/sitl/b10_measure/rules.py --vehicle px4 --px4 DIR bad-link rules        # loss, copies, disorder, delay
  tools/sitl/b10_measure/rules.py --arducopter FILE slow-link ack               # 2 s there and back, without loss

rules: the state in HEARTBEAT is the judge, arming is sent once. ack: for comparison, the first COMMAND_ACK is believed and every command
is sent up to three times. Both get the same commands. The truth is read on another link, without the proxy.
"""
import collections, hashlib, random, shutil, socket, time
from measure import ARM, MODE, MODES, REQUEST, Station, World, b9, mav
from proxy import TO_APP, TO_VEHICLE, Disorder, Loss, Proxy, key_of

STAYS = {'arducopter': ['guided', 'loiter', 'alt_hold', 'stabilize'], 'px4': ['hold', 'position', 'altitude']}


class Share(Loss):
    """Each transmission can be lost, not only the first one"""
    def loses(self, message):
        key = key_of(message)
        self.seen[key] += 1
        digest = hashlib.sha256(f'{self.seed}:{self.seen[key]}:{key}'.encode()).digest()
        lost = key.split(':')[0] in self.messages and int.from_bytes(digest[:8], 'big') < self.rate * 2 ** 64
        self.lost[key] += lost
        return lost


class Behind(World):
    """The world with the proxy between the simulator and our station"""
    def __init__(self, name, built, work, instance):
        self.name, self.px, cls = name, name == 'px4', b9.VEHICLES[name]
        self.modes, self.work, self.ports = MODES[name], work, b9.Ports(instance)
        shutil.rmtree(work, ignore_errors=True)
        (work / 'files').mkdir(parents=True)
        cls.fetch(work / 'files', built)
        self.sim = cls(work / 'files', work, self.ports)
        self.proxy = Proxy(self.ports.vehicle, self.ports.app)
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.bind(('127.0.0.1', self.ports.app))
        self.gcs = Station(sock, log=work / 'gcs.log')
        self.other = Station(self.sim.connect(), stream=True, system=240, component=190, log=work / 'other.log')
        assert self.gcs.wait(0, lambda m: m.get_type() == 'HEARTBEAT', 20), 'no vehicle'
        self.watch()

    def close(self):
        super().close()
        self.proxy.close()


class Ack:
    """What the answer says"""
    def __init__(self, w): self.w, self.g, self.sends = w, w.gcs, 0

    def run(self, op):
        g, (command, p) = self.g, message_of(self.w, op)
        i = g.mark()
        for _ in range(3):
            g.command(command, *p)
            self.sends += 1
            got = g.wait(i, lambda m: m.get_type() == 'COMMAND_ACK' and m.command == command and m.target_system == g.system, 1.2)
            if got: return 'done' if got[1].result == 0 else 'refused'
        return 'no answer'


class Rules:
    """What the vehicle says of its state, in a heartbeat that has left it after our command came"""
    def __init__(self, w):
        self.w, self.g, self.sends, self.asked, self.trips = w, w.gcs, 0, 0, collections.deque(maxlen=5)

    def ping(self, n=3):
        for _ in range(n):
            t, mark = time.monotonic(), self.g.mark()
            stamp = int(t * 1e9)
            self.g.raw(mav.MAVLink_timesync_message(0, stamp))
            got = self.g.wait(mark, lambda m: m.get_type() == 'TIMESYNC' and m.ts1 == stamp and m.tc1, 3)
            if got: self.trips.append(got[0] - t)

    def run(self, op):
        w, g, (command, p) = self.w, self.g, message_of(self.w, op)
        trip, least = max(self.trips, default=1.0), min(self.trips, default=0) / 2
        wait = min(6, max(1.5, 2 * trip))
        most = 1 if op == 'arm' else 5
        i, first, sent, tries, next_ask = g.mark(), None, 0, 0, 0
        refused = accepted = fresh = False
        while True:
            now = time.monotonic()
            if not tries or now > sent + wait:
                if tries >= most:
                    return 'refused' if refused else 'unknown' if not fresh else 'accepted, not done' if accepted else 'not done'
                g.command(command, *p)
                self.sends, tries, sent, next_ask, fresh = self.sends + 1, tries + 1, now, now + 0.05, False
                first = first or now
            if now > next_ask:                  # a heartbeat, now and not within a second
                g.command(REQUEST, 0)
                self.asked, next_ask = self.asked + 1, now + 0.4
            got = g.wait(i, lambda m: m.get_type() == 'HEARTBEAT' and m.get_srcComponent() == 1
                         or m.get_type() == 'COMMAND_ACK' and m.command == command and m.target_system == g.system, 0.05)
            if not got: continue
            when, m, i = got
            if m.get_type() == 'COMMAND_ACK':
                if when < first + least: continue           # faster than the link: of an earlier one
                if m.result == 0: accepted = True
                elif m.result != 5: refused = True
                continue
            if when < first + trip: continue        # it can be older than the command; another one comes soon
            fresh = True
            if there(w, op, w._state_of(m)): return 'done'
            if refused and not accepted: return 'refused'


def message_of(w, op): return (ARM, (float(op == 'arm'),)) if op in ('arm', 'disarm') else (MODE, w.mode_params(op))
def there(w, op, state): return state[0] == (op == 'arm') if op in ('arm', 'disarm') else state[1] == op


def commands(seed, n, modes):
    """Mostly what changes something; one in six is a mode that does not exist"""
    choose, armed, mode, result = random.Random(seed), False, modes[0], []
    while len(result) < n:
        what = choose.random()
        op = 'unknown' if what < 1 / 6 else ('disarm' if armed else 'arm') if what < 0.6 else choose.choice([m for m in modes if m != mode])
        armed = {'arm': True, 'disarm': False}.get(op, armed)
        mode = op if op in modes else mode
        result.append(op)
    return result


def main():
    parser = b9.options(__doc__)
    parser.add_argument('link', choices=('good-link', 'bad-link', 'slow-link'))
    parser.add_argument('policy', choices=('rules', 'ack'))
    parser.add_argument('--rounds', type=int, default=2, help='each with its own seed')
    parser.add_argument('--seed', type=int, default=1, help='of the first round')
    parser.add_argument('--commands', type=int, default=16, help='in each round')
    chosen = parser.parse_args()
    b9.heading(chosen)
    w = Behind(chosen.vehicle, getattr(chosen, chosen.vehicle), chosen.work.resolve(), chosen.instance)
    tally, times, sends = collections.Counter(), [], 0
    try:
        w.set('COM_DISARM_PRFLT', -1.0) if w.px else w.set('DISARM_DELAY', 0)
        if w.px:
            w.set('COM_RC_IN_MODE', 1)
            w.sticks = True
        for seed in range(chosen.seed, chosen.seed + chosen.rounds):
            w.proxy.use(Loss())
            w.proxy.disorder({})
            time.sleep(0.5)
            w.ground()
            if chosen.link == 'bad-link':
                w.proxy.use(Share(seed=seed, rate=0.25, messages=['COMMAND_LONG', 'COMMAND_ACK', 'HEARTBEAT', 'STATUSTEXT', 'TIMESYNC']))
                w.proxy.disorder({TO_APP: Disorder(seed=seed, dup=0.4, reorder=4, delay=50, jitter=100),
                                  TO_VEHICLE: Disorder(seed=seed + 1000, dup=0.4, reorder=2, delay=50, jitter=100)})
            elif chosen.link == 'slow-link':
                w.proxy.disorder({TO_APP: Disorder(delay=1000), TO_VEHICLE: Disorder(delay=1000)})
            policy = {'rules': Rules, 'ack': Ack}[chosen.policy](w)
            if chosen.policy == 'rules': policy.ping()
            for n, op in enumerate(commands(seed, chosen.commands, STAYS[w.name])):
                before, t, sent = w.state(), time.monotonic(), policy.sends
                said = policy.run(op)
                took = time.monotonic() - t
                state = w.state()
                is_there = there(w, op, state)
                time.sleep(0.4)
                later = w.state()
                false = said == 'done' and not is_there or said in ('refused', 'not done') and is_there
                false = false or said == 'refused' and op != 'unknown'
                tally[said + (', FALSE' if false else '')] += 1
                if later != state: tally['changed after the answer'] += 1
                times.append(took)
                print(f'{seed}.{n:2} {op:10} {said:18} {"FALSE " if false else ""}{took:4.1f} s, sent {policy.sends - sent}, {before} -> {state}'
                      + (f' -> {later}' if later != state else ''), flush=True)
            sends += policy.sends
    finally: w.close()
    times.sort()
    print(f'{chosen.link} {chosen.policy}: {dict(tally)}, {len(times)} commands, {sends} sent, middle {times[len(times) // 2]:.1f} s, most {times[-1]:.1f} s')
    print(f'complete: {chosen.rounds} seeds from {chosen.seed}')      # without this line it did not end


if __name__ == '__main__':
    main()
