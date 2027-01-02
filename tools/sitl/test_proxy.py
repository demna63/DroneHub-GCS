"""python3 -m unittest discover tools/sitl"""
import socket
import time
import unittest

from pymavlink.dialects.v20 import ardupilotmega as mavlink

from proxy import TO_APP, TO_VEHICLE, Disorder, Line, Loss, Narrow, Progress, Proxy

NAMES = [f'P_{i}' for i in range(200)]


def param_set(name, value=1.0):
    return mavlink.MAVLink_param_set_message(1, 1, name.encode(), value, 9)


def lost(names, seed=1, rate=0.3, noise=0):
    loss = Loss(seed, rate, ['PARAM_SET'])
    result = []
    for name in names:
        for _ in range(noise):
            loss.loses(mavlink.MAVLink_heartbeat_message(6, 8, 0, 0, 4, 3))
        if loss.loses(param_set(name)):
            result.append(name)
    return result


class LossTest(unittest.TestCase):
    def test_order_and_other_traffic_change_nothing(self):
        first = lost(NAMES)
        self.assertTrue(40 < len(first) < 80, len(first))
        self.assertEqual(sorted(first), sorted(lost(NAMES[::-1], noise=3)))

    def test_the_seed_chooses(self):
        self.assertNotEqual(lost(NAMES, seed=1), lost(NAMES, seed=2))

    def test_the_second_transmission_arrives(self):
        loss = Loss(1, 1.0, ['PARAM_SET'])
        self.assertEqual([loss.loses(param_set('A')) for _ in range(3)], [True, False, False])

    def test_always(self):
        loss = Loss(always=['PARAM_SET:A'])
        self.assertEqual([loss.loses(param_set(n)) for n in 'ABA'], [True, False, True])

    def test_once(self):
        loss = Loss(once=['PARAM_SET:A'])
        self.assertEqual([loss.loses(param_set(n)) for n in 'ABA'], [True, False, False])

    def test_the_answer_to_one_command(self):
        arm, takeoff = (mavlink.MAVLink_command_ack_message(command, 0) for command in (400, 22))
        for rule, lost in (('always', [True, False, True]), ('once', [True, False, False])):
            loss = Loss(**{rule: ['COMMAND_ACK:MAV_CMD_COMPONENT_ARM_DISARM']})
            self.assertEqual([loss.loses(m) for m in (arm, takeoff, arm)], lost)
            self.assertEqual(loss.lost, {'COMMAND_ACK:MAV_CMD_COMPONENT_ARM_DISARM': sum(lost)})
            self.assertEqual(loss.seen['COMMAND_ACK'], 3)


def through(rule, names, step=0.001):
    """Names in the order in which they come out, one sent every ms; [(name, seconds it took)]"""
    line, mav, now, result = Line(), mavlink.MAVLink(None, srcSystem=1, srcComponent=1), 0.0, []
    line.rule = rule
    parser = mavlink.MAVLink(None)
    sent = {}
    for number in range(len(names) + 1000):
        now = number * step
        if number < len(names):
            sent[names[number]] = now
            line.add(parser.parse_buffer(param_set(names[number]).pack(mav))[0], now)
        for data in line.due(now):
            name = parser.parse_buffer(data)[0].param_id
            result.append((name, round(now - sent[name], 4)))
    assert not line.held and not line.delayed
    return result


class DisorderTest(unittest.TestCase):
    def test_nothing_is_set(self):
        rule = Disorder(seed=1)
        self.assertEqual(through(rule, NAMES), [(name, 0) for name in NAMES])
        self.assertEqual(sum((rule.twice + rule.delayed + rule.overtaken).values()), 0)

    def test_dup(self):
        rule = Disorder(seed=1, dup=0.3)
        names = [name for name, _ in through(rule, NAMES)]
        twice = [name for name in NAMES if names.count(name) == 2]
        self.assertTrue(40 < len(twice) < 80, len(twice))
        self.assertEqual(rule.twice['PARAM_SET'], len(twice))
        self.assertEqual(names, [name for name in NAMES for _ in range(1 + (name in twice))])
        again = [name for name, _ in through(Disorder(seed=1, dup=0.3), NAMES[::-1])]
        self.assertEqual(sorted(again), sorted(names))      # the same ones, whatever comes before
        self.assertNotEqual(sorted(name for name, _ in through(Disorder(seed=2, dup=0.3), NAMES)), sorted(names))

    def test_the_second_transmission_has_its_own_luck(self):
        rule = Disorder(seed=1, dup=0.5)
        self.assertEqual({len(rule.copies(param_set('A'))[1]) for _ in range(20)}, {1, 2})

    def test_delay_keeps_the_order(self):
        rule = Disorder(seed=1, delay=300, jitter=100)
        result = through(rule, NAMES)
        self.assertEqual([name for name, _ in result], NAMES)
        self.assertGreaterEqual(min(s for _, s in result), 0.3)
        self.assertLessEqual(max(s for _, s in result), 0.402)
        self.assertGreater(max(s for _, s in result) - min(s for _, s in result), 0.02)
        self.assertEqual((rule.delayed['PARAM_SET'], rule.overtaken['PARAM_SET']), (200, 0))

    def test_reorder(self):
        rule = Disorder(seed=1, reorder=5)
        names = [name for name, _ in through(rule, NAMES)]
        self.assertEqual(sorted(names), sorted(NAMES))          # none is lost, none comes twice
        overtaken = [name for i, name in enumerate(names) if any(NAMES.index(n) > NAMES.index(name) for n in names[:i])]
        self.assertGreater(len(overtaken), 50)
        self.assertEqual(rule.overtaken['PARAM_SET'], len(overtaken))
        for i, name in enumerate(names):
            self.assertLessEqual(sum(NAMES.index(n) > NAMES.index(name) for n in names[:i]), 5, name)

    def test_one_message_that_comes_late(self):
        rule = Disorder(late={'PARAM_SET:B': 2})
        self.assertEqual([name for name, _ in through(rule, list('ABCDE'))], list('ABCDBE'))
        self.assertEqual((rule.twice['PARAM_SET'], rule.overtaken['PARAM_SET']), (1, 1))

    def test_nobody_comes_who_could_overtake_it(self):
        self.assertEqual({name: s <= Line.HOLD + 0.001 for name, s in through(Disorder(seed=1, reorder=50), ['A', 'B'])},
                         {'A': True, 'B': True})

    def test_what_is_on_its_way_goes_before_what_comes_without_a_rule(self):
        line, mav, parser = Line(), mavlink.MAVLink(None, srcSystem=1), mavlink.MAVLink(None)
        line.rule = Disorder(delay=300)
        line.add(parser.parse_buffer(param_set('A').pack(mav))[0], 0)
        line.rule = None
        line.add(parser.parse_buffer(param_set('B').pack(mav))[0], 0.1)
        self.assertEqual(line.due(0.2), [])
        self.assertEqual([parser.parse_buffer(d)[0].param_id for d in line.due(0.3)], ['A', 'B'])


class NarrowTest(unittest.TestCase):
    """The time comes from here, nothing waits"""
    def setUp(self):
        self.mav, self.parser = mavlink.MAVLink(None, srcSystem=1), mavlink.MAVLink(None)
        self.packed = {}

    def message(self, name):
        self.packed[name] = param_set(name, 2.6).pack(self.mav)
        return self.parser.parse_buffer(self.packed[name])[0]

    def run_line(self, line, end, step=0.001, start=0.0):
        """[(when, data)] of all that has got through until then"""
        return [(i * step, data) for i in range(round(start / step), round(end / step) + 1) for data in line.due(i * step)]

    def test_never_more_than_its_width(self):
        line, rate = Line(), 300
        line.through(Narrow(rate, queue=50), 0)
        names = NAMES[:40]
        for name in names:
            line.add(self.message(name), 0)
        there = self.run_line(line, 10)
        self.assertEqual([data for _, data in there], [self.packed[name] for name in names])        # whole, in order, unchanged
        longest = max(len(data) for data in self.packed.values())
        for i, (begin, _) in enumerate(there):
            for j in range(i, len(there)):
                sent = sum(len(data) for _, data in there[i:j + 1])
                # The first of them was on its way before; the clock of the test has steps
                self.assertLessEqual(sent, rate * (there[j][0] - begin + 0.002) + longest)
        self.assertAlmostEqual(there[-1][0], sum(map(len, self.packed.values())) / rate, delta=0.002)
        self.assertEqual(line.narrow.lost, {})

    def test_a_new_one_of_the_same_width_changes_nothing(self):
        """A step of a scenario has one of its own. What waited must not get through at once, or an order finds an empty queue"""
        def run(changes, rate=300):
            line = Line()
            links = [Narrow(300, buffer=1000)]
            line.through(links[0], 0)
            for name in NAMES[:30]:
                line.add(self.message(name), 0)
            there = []
            for i in range(8001):
                if i / 1000 in changes:
                    links.append(Narrow(rate, buffer=1000))
                    line.through(links[-1], i / 1000)
                there += [(i, data) for data in line.due(i / 1000)]
            return there, links
        alone, (one,) = run([])
        changed, links = run([0.25, 0.5, 2])
        self.assertEqual([data for _, data in changed], [data for _, data in alone])
        for (when, _), (then, _) in zip(alone, changed):
            self.assertAlmostEqual(when, then, delta=2)
        # Each counts what it has carried, and together that is all
        self.assertEqual(sum(link.bytes for link in links), one.bytes)
        self.assertTrue(all(link.bytes for link in links))
        self.assertEqual(links[0].lost, one.lost)
        # Half as wide from 0.5 s on: the rest takes twice as long
        slower, _ = run([0.5], 150)
        self.assertAlmostEqual(slower[-1][0], 500 + 2 * (alone[-1][0] - 500), delta=3)

    def test_a_pause_is_not_saved_up(self):
        line = Line()
        line.through(Narrow(300), 0)
        self.assertEqual(self.run_line(line, 5), [])
        for name in ('A', 'B'):
            line.add(self.message(name), 5)
        size = len(self.packed['A'])
        self.assertEqual([round(when - 5, 2) for when, _ in self.run_line(line, 6, start=5)], [round(size / 300, 2), round(2 * size / 300, 2)])

    def test_what_does_not_fit_into_the_queue_is_lost(self):
        line = Line()
        line.through(Narrow(300, queue=3), 0)
        for name in 'ABCDEF':
            line.add(self.message(name), 0)
        there = self.run_line(line, 2)
        self.assertEqual([data for _, data in there], [self.packed[name] for name in 'ABCD'])       # one on its way and three that wait
        self.assertEqual((line.narrow.lost['PARAM_SET'], line.narrow.messages['PARAM_SET'], line.narrow.most), (2, 4, 3))
        line.add(self.message('G'), 2)
        self.assertEqual(len(self.run_line(line, 3, start=2)), 1)

    def test_the_directions_do_not_slow_each_other(self):
        alone, both = [], []
        for result, count in ((alone, 1), (both, 2)):
            lines = [Line() for _ in range(count)]
            for line in lines:
                line.through(Narrow(300), 0)
                for name in 'ABC':
                    line.add(self.message(name), 0)
            for i in range(1000):
                result += [(i, data) for data in lines[0].due(i / 1000)]
                for line in lines[1:]:
                    line.due(i / 1000)
        self.assertEqual([when for when, _ in alone], [when for when, _ in both])

    def test_without_it_all_goes_at_once(self):
        line = Line()
        for name in 'ABC':
            line.add(self.message(name), 0)
        self.assertEqual(line.due(0), list(self.packed.values()))
        line.through(Narrow(300), 0)
        for name in 'DE':
            line.add(self.message(name), 1)
        self.assertEqual(line.due(1), [])
        line.through(None, 1)                       # the link is wide again: what waited goes first
        line.add(self.message('F'), 1.01)
        self.assertEqual(line.due(1.01), [self.packed[name] for name in 'DEF'])
        self.assertIsNone(line.next_due())

    def test_the_log_says_when_it_was_there(self):
        line = Line()
        line.through(Narrow(300), 0)
        line.add(self.message('A'), 0)
        self.run_line(line, 1)
        (when, took, overtaken, what), = line.log
        self.assertAlmostEqual(took, len(self.packed['A']) / 300, delta=0.002)
        self.assertEqual((overtaken, what), (False, 'PARAM_SET:A'))

    def test_a_buffer_of_bytes(self):
        line = Line()
        line.through(Narrow(300, buffer=300), 0)
        for name in NAMES[:20]:
            line.add(self.message(name), 0)
        there = self.run_line(line, 0)
        size = len(self.packed[NAMES[0]])
        fits = 300 // size
        self.assertEqual((there, sum(line.narrow.lost.values())), ([], 20 - fits))
        self.assertEqual(line.narrow.free(0), int((300 - fits * size) * 100 / 300))
        self.assertEqual(line.narrow.free(fits * size / 300 / 2), int((300 - fits * size / 2) * 100 / 300))       # half of it is sent
        self.assertEqual(len(self.run_line(line, 2)), fits)
        self.assertEqual(line.narrow.free(2), 100)

    def test_a_link_without_room(self):
        for wrong in ({'bytes_per_second': 0}, {'bytes_per_second': 300, 'queue': 0}, {'bytes_per_second': 300, 'buffer': 100},
                      {'bytes_per_second': 300, 'tells': True}):
            self.assertRaises(ValueError, Narrow, **wrong)


class ProxyTest(unittest.TestCase):
    def setUp(self):
        self.app = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.app.bind(('127.0.0.1', 0))
        self.vehicle = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.vehicle.bind(('127.0.0.1', 0))
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as free:
            free.bind(('127.0.0.1', 0))
            self.port = free.getsockname()[1]
        self.proxy = Proxy(self.port, self.app.getsockname()[1])
        for side in (self.app, self.vehicle):
            side.settimeout(2)

    def tearDown(self):
        self.proxy.close()
        self.app.close()
        self.vehicle.close()
        self.assertIsNone(self.proxy.error)

    def test_who_has_sent_each_heartbeat(self):
        mav = mavlink.MAVLink(None, srcSystem=255, srcComponent=190)
        beat = mavlink.MAVLink_heartbeat_message(mavlink.MAV_TYPE_GCS, mavlink.MAV_AUTOPILOT_INVALID, 0, 0, 0, 3)
        self.vehicle.sendto(b'x', ('127.0.0.1', self.port))
        _, side = self.app.recvfrom(100)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as second:        # another link of the app
            second.bind(('127.0.0.1', 0))
            for number, link in ((7, self.app), (8, self.app), (30, second)):
                mav.seq = number
                link.sendto(beat.pack(mav), side)
                self.vehicle.recvfrom(100)
            self.assertEqual(self.proxy.heartbeats_from, [(link.getsockname(), '255/190', number)
                                                          for link, number in ((self.app, 7), (self.app, 8), (second, 30))])
        self.assertEqual(len(self.proxy.heartbeats), 3)

    def test_a_proxy_that_also_writes_down_what_it_takes(self):
        """As the Recorder of the scenarios of the engine does (engine/test/sitl)"""
        class Recorder(Proxy):
            def _take(self, direction, data):
                taken.append(direction)
                super()._take(direction, data)
        taken = []
        self.proxy.close()
        self.proxy = Recorder(self.port, self.app.getsockname()[1])
        self.vehicle.sendto(b'x', ('127.0.0.1', self.port))
        _, side = self.app.recvfrom(100)
        self.app.sendto(b'y', side)
        self.assertEqual(self.vehicle.recvfrom(100)[0], b'y')
        self.assertEqual(taken, [TO_APP, TO_VEHICLE])

    def test_bytes_are_unchanged_both_ways_also_when_a_message_is_cut(self):
        mav = mavlink.MAVLink(None, srcSystem=1, srcComponent=1)
        sent = param_set('WP_ACC', 2.6).pack(mav)
        self.vehicle.sendto(sent[:7], ('127.0.0.1', self.port))
        time.sleep(0.05)
        self.vehicle.sendto(sent[7:], ('127.0.0.1', self.port))
        got, proxy_address = self.app.recvfrom(1000)
        self.assertEqual(got, sent)
        self.app.sendto(sent, proxy_address)
        self.assertEqual(self.vehicle.recv(1000), sent)

    def test_only_the_chosen_message_is_missing(self):
        self.proxy.use(Loss(always=['PARAM_SET:B']))
        mav = mavlink.MAVLink(None, srcSystem=1, srcComponent=1)
        packed = {name: param_set(name).pack(mav) for name in 'ABC'}
        self.vehicle.sendto(b''.join(packed.values()), ('127.0.0.1', self.port))
        self.assertEqual([self.app.recv(1000), self.app.recv(1000)], [packed['A'], packed['C']])

    def test_a_deaf_vehicle_is_still_heard(self):
        mav = mavlink.MAVLink(None, srcSystem=1, srcComponent=1)
        sent = param_set('A').pack(mav)
        self.vehicle.sendto(sent, ('127.0.0.1', self.port))
        _, proxy_address = self.app.recvfrom(1000)
        self.proxy.unheard = True
        self.app.sendto(sent, proxy_address)
        self.vehicle.settimeout(0.3)
        self.assertRaises(TimeoutError, self.vehicle.recv, 1000)
        self.vehicle.sendto(sent, ('127.0.0.1', self.port))
        self.assertEqual(self.app.recv(1000), sent)
        self.proxy.unheard = False
        self.app.sendto(sent, proxy_address)
        self.assertEqual(self.vehicle.recv(1000), sent)

    def test_a_narrow_link_in_one_direction(self):
        self.proxy.narrow({TO_APP: Narrow(200)})
        mav = mavlink.MAVLink(None, srcSystem=1, srcComponent=1)
        sent = param_set('A').pack(mav)
        start = time.monotonic()
        self.vehicle.sendto(sent, ('127.0.0.1', self.port))
        got, proxy_address = self.app.recvfrom(1000)
        self.assertEqual(got, sent)
        self.assertGreaterEqual(time.monotonic() - start, len(sent) / 200)
        start = time.monotonic()
        self.app.sendto(sent, proxy_address)
        self.assertEqual(self.vehicle.recv(1000), sent)
        self.assertLess(time.monotonic() - start, len(sent) / 200)

    def test_the_radio_tells_the_vehicle_how_full_it_is(self):
        self.proxy.narrow({TO_APP: Narrow(100, buffer=300, tells=True)})
        mav, parser = mavlink.MAVLink(None, srcSystem=1, srcComponent=1), mavlink.MAVLink(None)
        for name in 'ABC':
            self.vehicle.sendto(param_set(name).pack(mav), ('127.0.0.1', self.port))
        said = [parser.parse_buffer(self.vehicle.recv(1000))[0] for _ in range(30)]
        self.assertEqual({(m.get_type(), m.get_srcComponent()) for m in said}, {('RADIO_STATUS', mavlink.MAV_COMP_ID_TELEMETRY_RADIO)})
        self.assertLess(min(m.txbuf for m in said), 80)
        self.assertLess(said[-1].txbuf - min(m.txbuf for m in said), 40)
        self.proxy.narrow({})                   # the app never sees it, and without a narrow link nobody says it
        self.app.settimeout(0.3)
        got = []
        try:
            while True:
                got += parser.parse_buffer(self.app.recv(1000))
        except TimeoutError:
            pass
        self.assertEqual({m.get_type() for m in got}, {'PARAM_SET'})

    def test_each_direction_has_its_own_rule(self):
        self.proxy.disorder({TO_APP: Disorder(dup=1.0), TO_VEHICLE: Disorder(delay=200)})
        mav = mavlink.MAVLink(None, srcSystem=1, srcComponent=1)
        sent = param_set('A').pack(mav)
        self.vehicle.sendto(sent, ('127.0.0.1', self.port))
        got, proxy_address = self.app.recvfrom(1000)
        self.assertEqual([got, self.app.recv(1000)], [sent, sent])
        start = time.monotonic()
        self.app.sendto(sent, proxy_address)
        self.assertEqual(self.vehicle.recv(1000), sent)
        self.assertTrue(0.19 < time.monotonic() - start < 1)
        self.vehicle.settimeout(0.3)
        self.assertRaises(TimeoutError, self.vehicle.recv, 1000)

    def test_the_log_has_what_the_two_sides_agree_on(self):
        mav = mavlink.MAVLink(None, srcSystem=1, srcComponent=1)
        ack = mav.mission_ack_encode(255, 190, mavlink.MAV_MISSION_ERROR, mavlink.MAV_MISSION_TYPE_FENCE)
        self.vehicle.sendto(param_set('A').pack(mav), ('127.0.0.1', self.port))
        self.app.recv(1000)
        before = self.proxy.traced()
        for message in (mav.system_time_encode(0, 0), ack):
            self.vehicle.sendto(message.pack(mav), ('127.0.0.1', self.port))
            self.app.recv(1000)
        self.assertEqual(self.proxy.since(before), {TO_APP: ['MISSION_ACK:fence result 1'], TO_VEHICLE: []})
        self.assertEqual(len(self.proxy.log().splitlines()), 2)

    def test_an_answer_that_is_in_progress_first(self):
        self.proxy.in_progress(Progress('MAV_CMD_COMPONENT_ARM_DISARM', 300))
        mav = mavlink.MAVLink(None, srcSystem=1, srcComponent=1)
        arm, takeoff = (mav.command_ack_encode(command, 0, 0, 0, 255, 190).pack(mav) for command in (400, 22))
        start = time.monotonic()
        self.vehicle.sendto(arm + takeoff, ('127.0.0.1', self.port))
        first, other, last = (self.app.recv(1000) for _ in range(3))
        self.assertTrue(0.29 < time.monotonic() - start < 1)
        self.assertEqual([other, last], [takeoff, arm])         # the others do not wait
        message = mavlink.MAVLink(None).parse_buffer(first)[0]
        self.assertEqual((message.command, message.result, message.target_system, message.target_component, message.get_srcSystem(),
                          message.get_srcComponent()), (400, mavlink.MAV_RESULT_IN_PROGRESS, 255, 190, 1, 1))
        self.assertEqual(self.proxy.since({TO_APP: 0, TO_VEHICLE: 0})[TO_APP],
                         ['COMMAND_ACK:400 result 5', 'COMMAND_ACK:22 result 0', 'COMMAND_ACK:400 result 0'])

    def test_what_is_lost_does_not_come_twice(self):
        self.proxy.use(Loss(always=['PARAM_SET:B']))
        self.proxy.disorder({TO_APP: Disorder(dup=1.0)})
        mav = mavlink.MAVLink(None, srcSystem=1, srcComponent=1)
        packed = {name: param_set(name).pack(mav) for name in 'BA'}
        self.vehicle.sendto(b''.join(packed.values()), ('127.0.0.1', self.port))
        self.assertEqual([self.app.recv(1000), self.app.recv(1000)], [packed['A']] * 2)
        self.assertEqual(self.proxy.use(Loss()).seen['PARAM_SET:A'], 1)     # the app has sent it once


if __name__ == '__main__':
    unittest.main()
