#!/usr/bin/env python3
"""Checks how the engine reads the parameters of a real autopilot in simulation (README.md).

  engine/test/sitl/run_params.py engine/build/dh-engine --arducopter FILE [--instance 7] [--work DIR] [scenario ...]
"""
import shutil
import struct
import time

from run_link import Failed, main, mavlink
from proxy import TO_APP, TO_VEHICLE, Disorder, Loss
from run import App, read_vehicle, wait_for_home
from vehicles import HOME


def independent(run):
    """What pymavlink reads, on a link that the engine has no part in"""
    return read_vehicle(run.work, run.simulator)


def connect(run, cache=None, **expected):
    answer = run.app.ask('connect_params', 90, udp_port=run.ports.app, **({'cache': str(cache)} if cache else {}))
    has = {name: answer.get(name) for name in expected}
    if has != expected:
        raise Failed(f'connect_params: {answer}, expected {expected}')
    return run.app.ask('params_state', 5, system=1)


def compare(before, has, after, without=()):
    """What is wrong with the values that the engine has. One that is another before than after changes by itself"""
    problems = []
    for what, names in (('missing', set(before) - set(has) - set(without)), ('too many', set(has) - set(before))):
        if names:
            problems.append(f'{len(names)} {what}: {sorted(names)[:5]}')
    for name in sorted(set(before) & set(has)):
        if has[name] not in (before[name], after.get(name)) and before[name] == after.get(name):
            problems.append(f'{name}: the engine has {has[name]!r}, the vehicle {before[name]!r}')
    return problems


def check_all(run, before, without=()):
    answer = run.app.ask('params', 10)
    run.check(answer['ok'] == (not without), f'params: ok is {answer["ok"]}, {answer.get("error")}')
    run.problems += compare(before, answer['values'], independent(run), without)


def params_read(run):
    """All of them, with the values that another reader finds. Nothing is asked for twice"""
    before = independent(run)
    state = connect(run, ok=True, params=len(before))
    run.check(state['requests'] == {'list': 1, 'read': 1}, f'one list and one question after it are enough: {state["requests"]}')
    run.check((state['hash'] is not None) == (run.vehicle.name == 'px4'), f'hash {state["hash"]}')
    check_all(run, before)
    name = sorted(before)[len(before) // 2]
    answer = run.app.ask('read_param', 15, system=1, name=name)
    run.check(answer['ok'] and answer['value'] == before[name], f'read_param {name}: {answer}, expected {before[name]}')
    answer = run.app.ask('read_param', 15, system=1, name='DH_NO_SUCH')
    run.check(not answer['ok'], f'read_param of one that is not there: {answer}')
    if run.vehicle.name == 'px4':           # ArduPilot does not always say so
        run.check('no such parameter' in answer.get('error', ''), f'PX4 says that it does not exist, the engine: {answer}')


def params_list_lost(run):
    """The first request for the list is lost"""
    before = independent(run)
    run.proxy.use(Loss(rate=1, messages=['PARAM_REQUEST_LIST']))
    state = connect(run, ok=True, params=len(before))
    lost = run.proxy.use(Loss()).lost
    run.check(sum(lost.values()) == 1, f'lost: {dict(lost)}, so the step proves nothing')
    run.check(state['requests']['list'] == 2, f'{state["requests"]}, expected 2 lists')
    check_all(run, before)


def params_lost(run):
    """Every tenth parameter is lost the first time, and every tenth request for a single one"""
    before = independent(run)
    run.proxy.use(Loss(seed=8, rate=0.1, messages=['PARAM_VALUE', 'PARAM_REQUEST_READ']))
    state = connect(run, ok=True, params=len(before))
    lost = run.proxy.use(Loss()).lost
    values = sum(key.startswith('PARAM_VALUE') for key in lost)
    requests = len(lost) - values
    run.check(values >= 50 and requests >= 3, f'{values} values and {requests} requests lost: too few, the step proves nothing')
    run.check(state['requests']['list'] == 1, f'{state["requests"]}: only what is missing should be read again')
    check_all(run, before)


def params_one_missing(run):
    """One never comes: the engine says so, and has all others. Without the loss it is there again"""
    before = independent(run)
    name = sorted(before)[len(before) // 2]
    run.proxy.use(Loss(always=[f'PARAM_VALUE:{name}']))
    state = connect(run, ok=False, params=len(before) - 1, missing=1)
    run.check(state['state'] == 'incomplete' and len(state['missing']) == 1 and state['why'], f'{state}')
    check_all(run, before, [name])
    lost = run.proxy.use(Loss()).lost
    run.check(sum(lost.values()) >= 6, f'lost: {dict(lost)}, expected the list and 5 answers')
    answer = run.app.ask('refresh_params', 60, system=1)
    run.check(answer == {'ok': True, 'params': len(before)}, f'refresh_params: {answer}')
    check_all(run, before)


def params_back(run):
    """The link is gone for 6 s, and something changes meanwhile. The vehicle that comes back says that it is the same one: its
    list is read once more, and is right"""
    before = independent(run)
    connect(run, ok=True, params=len(before))
    asked = time.monotonic()
    run.proxy.cut = True
    name, value, _ = writable(run)
    run.check(before[name] != value, f'{name} is {value} already, the step proves nothing')
    with run.simulator.connect() as link:
        set_from_elsewhere(link, name, value)
        time.sleep(6)
    vehicle = run.app.ask('state', 5)['vehicles'][0]
    run.check(vehicle['lost'], f'not lost after 6 s: {vehicle}')
    now = independent(run)
    run.check(now[name] == value, f'the vehicle has {name} = {now[name]}: the step proves nothing')
    run.proxy.cut = False
    end, state = time.monotonic() + 15, None
    while time.monotonic() < end:
        # First that it is back, and then the state: what was asked for before that is the one from before the loss
        back = not run.app.ask('state', 5)['vehicles'][0]['lost'] and any(
            s.name == 'AUTOPILOT_VERSION' for s in run.proxy.since(asked, TO_APP))
        state = run.app.ask('params_state', 5, system=1)
        if back and state['state'] == 'complete':
            break
        time.sleep(0.2)
    else:
        run.check(False, f'not complete 15 s after the link is there again: {state}')
    lists = sum(s.name == 'PARAM_REQUEST_LIST' for s in run.proxy.since(asked, TO_VEHICLE))
    run.check(lists == 1, f'the list was asked for {lists} times after the loss, not once')
    check_all(run, now)


def params_back_same(run):
    """PX4 is lost for 6 s and is back with the same hash: only those are read that it does not cover, and they are right.
    At first nothing is changed, then one of them"""
    connect(run, ok=True, params=len(independent(run)))
    for value in (None, 0.125):
        asked = time.monotonic()
        run.proxy.cut = True
        before = independent(run)
        if value is not None:
            run.check(before['CAL_ACC0_XOFF'] != value, f'CAL_ACC0_XOFF is {value} already, the step proves nothing')
            with run.simulator.connect() as link:
                set_from_elsewhere(link, 'CAL_ACC0_XOFF', value)
                time.sleep(1)
        end = time.monotonic() + 15
        while not run.app.ask('state', 5)['vehicles'][0]['lost']:
            run.check(time.monotonic() < end, 'not lost 15 s after the link was cut')
            if time.monotonic() >= end:
                return
            time.sleep(0.2)
        now = independent(run)
        run.check(value is None or now['CAL_ACC0_XOFF'] == value, f'the vehicle has CAL_ACC0_XOFF = {now["CAL_ACC0_XOFF"]}: the step proves nothing')
        run.proxy.cut = False
        end, state = time.monotonic() + 15, None
        while time.monotonic() < end:
            # First that it is back, and then the state: what was asked for before that is the one from before the loss
            back = not run.app.ask('state', 5)['vehicles'][0]['lost'] and any(
                s.name == 'AUTOPILOT_VERSION' for s in run.proxy.since(asked, TO_APP))
            state = run.app.ask('params_state', 5, system=1)
            if back and state['state'] == 'complete':
                break
            time.sleep(0.2)
        else:
            run.check(False, f'not complete 15 s after the link is there again: {state}')
        lists = sum(s.name == 'PARAM_REQUEST_LIST' for s in run.proxy.since(asked, TO_VEHICLE))
        reads = sum(s.name == 'PARAM_REQUEST_READ' for s in run.proxy.since(asked, TO_VEHICLE))
        run.check(lists == 0 and 10 <= reads <= 110, f'{lists} lists and {reads} single ones were asked for after the loss')
        check_all(run, now)


params_back_same.only = 'px4'


def params_refused(run):
    """What cannot be right is refused with its reason, and nothing at all is sent"""
    before = independent(run)
    connect(run, ok=True, params=len(before))
    px4 = run.vehicle.name == 'px4'
    real, whole = ('MC_ROLL_P', 'COM_DL_LOSS_T') if px4 else ('WP_ACC', 'NTF_LED_TYPES')
    wrong = [('DH_NO_SUCH', 1), (whole, 1.5), (whole, 2 ** 31), (real, 1e300), ('_HASH_CHECK', 0)]
    if not px4:
        wrong.append((whole, 16777217))         # it travels as a float, which cannot hold it
    run.proxy.use(Loss())
    for name, value in wrong:
        # The first name comes before all others: also what is right must not be sent
        right = 'BAT_LOW_THR' if px4 else 'ACRO_BAL_PITCH'
        answer = run.app.ask('set_params', 15, system=1, values={right: 0.23, name: value})
        run.check(answer.get('ok') is False and answer.get('written') == answer.get('not_written') == []
                  and sorted(answer['not_sent']) == sorted([right, name]) and list(answer['why']) == [name] and answer['message'],
                  f'{name} = {value}: {answer}')
    answer = run.app.ask('set_params', 15, system=1, values={real: float('nan')})
    run.check(answer.get('ok') is False and answer.get('error'), f'{real} = NaN: {answer}')
    sent = [key for key in run.proxy.use(Loss()).seen if key.startswith('PARAM_SET')]
    run.check(not sent, f'sent all the same: {sent}')
    check_all(run, before)


def params_bad_link(run):
    """Lost, twice, late and out of order, all at once"""
    before = independent(run)
    rules = {direction: Disorder(seed=3, dup=0.3, delay=300, reorder=5) for direction in (TO_APP, TO_VEHICLE)}
    run.proxy.disorder(rules)
    run.proxy.use(Loss(seed=8, rate=0.2, messages=['PARAM_VALUE', 'PARAM_REQUEST_READ']))
    connect(run, ok=True, params=len(before))
    lost = run.proxy.use(Loss()).lost
    run.proxy.disorder({})
    values = sum(key.startswith('PARAM_VALUE') for key in lost)
    rule = rules[TO_APP]
    run.check(values >= 100 and len(lost) > values and rule.twice['PARAM_VALUE'] >= 100 and rule.overtaken['PARAM_VALUE'] >= 100
              and rule.shortest >= 0.3 - 1e-6, f'{values} values and {len(lost) - values} requests lost, {rule.summary()}: the step proves nothing')
    check_all(run, before)


def is_lost(state):
    return bool(state['vehicles']) and state['vehicles'][0]['lost']


def wait_complete(run, timeout):
    end = time.monotonic() + timeout
    while (state := run.app.ask('params_state', 5, system=1))['state'] != 'complete':
        if time.monotonic() > end:
            raise Failed(f'not complete in {timeout} s: {state}')
        time.sleep(0.1)
    return state


def params_cut(run):
    """The link is gone in the middle of the list. It is said, and afterwards only the missing ones are read. What had come
    before may be old then, so the whole list follows, once (#183)"""
    before = independent(run)

    def cut():
        run.proxy.cut = True
    run.proxy.at('PARAM_VALUE', 500, cut)
    state = connect(run, ok=False)
    run.check(state['state'] == 'incomplete' and 'lost' in state['why'], f'while the link is cut: {state}')
    missing = len(state['missing'])
    run.check(100 <= missing <= len(before) - 100, f'{missing} missing of {len(before)}: the cut was not in the middle, the step proves nothing')
    time.sleep(2.5)
    back = time.monotonic()
    run.proxy.cut = False
    state = wait_complete(run, 90)
    run.check(state['requests']['list'] == 1, f'the list was asked for again: {state["requests"]}')
    run.check(state['requests']['read'] <= missing + 20, f'{state["requests"]}, but only {missing} were missing')
    sent = [seen.name for seen in run.proxy.since(back, TO_VEHICLE)]
    lists, reads = sent.count('PARAM_REQUEST_LIST'), sent.count('PARAM_REQUEST_READ')
    run.check(lists == 1 and reads <= missing + 20, f'after the cut {lists} lists and {reads} single ones were asked for, {missing} were missing')
    kinds = [event['kind'] for event in run.state()['events'] if event['kind'].startswith('Params')]
    run.check(kinds == ['ParamsIncomplete', 'ParamsOutdated', 'ParamsComplete'], f'events: {kinds}')
    check_all(run, before)


def cut_change(run, name, value):
    """The link is gone in the middle of the list, and meanwhile another station changes one that had come already. The old
    value is never called right: whatever the engine does, when it says `complete` it has what the vehicle has (#183)"""
    before = independent(run)

    def cut():
        run.proxy.cut = True
    run.proxy.at('PARAM_VALUE', 800, cut)
    state = connect(run, ok=False)
    run.check(state['state'] == 'incomplete' and 'lost' in state['why'], f'while the link is cut: {state}')
    had = run.app.ask('params', 10)['values']
    run.check(had.get(name) == before[name] != value, f'{name}: the engine has {had.get(name)}, the vehicle {before[name]}: the step proves nothing')
    with run.simulator.connect() as link:
        set_from_elsewhere(link, name, value)
        time.sleep(1)
    now = independent(run)
    run.check(now[name] == value, f'the vehicle has {name} = {now[name]}: the step proves nothing')
    run.proxy.cut = False
    state = wait_complete(run, 90)
    has = run.app.ask('params', 10)['values'][name]
    run.check(has == value, f'{name}: the engine says that the list is complete and has {has}, the vehicle {value} ({state["requests"]})')
    check_all(run, now)


def params_cut_change(run):
    """One that the hash of PX4 covers. ArduPilot has no hash. Not its first name in the alphabet: the engine asks for that one at the
    end, to know how many there are, and would have its new value by chance"""
    cut_change(run, *(('BAT_LOW_THR', 0.25) if run.vehicle.name == 'px4' else ('BATT_LOW_TIMER', 12)))


def params_cut_volatile(run):
    """One that PX4 calls volatile: its hash says nothing about it"""
    cut_change(run, 'CAL_ACC0_XOFF', 0.125)


params_cut_volatile.only = 'px4'


def writable(run):
    """A parameter that changes nothing else, and two values that it does not have at first"""
    return ('MC_ROLL_P', 6.25, 6.75) if run.vehicle.name == 'px4' else ('WP_ACC', 2.75, 3.25)


def params_cut_write(run):
    """The vehicle takes a value, and its answer does not come. Nobody knows, and nothing is written again. When the link is
    back the truth is read"""
    before = independent(run)
    connect(run, ok=True, params=len(before))
    name, value, _ = writable(run)
    other = 'MC_PITCH_P' if run.vehicle.name == 'px4' else 'WP_SPD'
    run.check(before[name] != value, f'{name} is {value} already, the step proves nothing')

    def deaf():
        run.proxy.deaf = True
    run.proxy.at('PARAM_SET', 1, deaf)
    answer = run.app.ask('set_params', 30, system=1, values={name: value, other: before[other] + 0.5})
    run.check(answer.get('not_written') == [name] and answer.get('not_sent') == [other] and answer['why'].get(name) == 'unknown', f'{answer}')
    run.wait('the vehicle is lost', is_lost, 10)
    back = time.monotonic()
    run.proxy.deaf = False
    run.wait('the vehicle is back', lambda state: not is_lost(state), 10)
    now = independent(run)
    run.check(now[name] == value, f'the vehicle has {name} = {now[name]}: it has not taken it, the step proves nothing')
    end = time.monotonic() + 15
    while (has := run.app.ask('params', 10))['values'][name] != value or not has['ok']:
        if time.monotonic() > end:
            raise Failed(f'{name} is {has["values"][name]} for the engine, {value} for the vehicle: {has.get("error")}')
        time.sleep(0.1)
    time.sleep(3)
    sent = [seen for seen in run.proxy.since(back, TO_VEHICLE) if seen.name == 'PARAM_SET']
    run.check(not sent, f'written again {len(sent)} times')
    check_all(run, now)


def read_elsewhere(link, name, timeout=5):
    """One by its name, on a link that the engine has no part in: (type, value, index). It travels with the bytes of its type (PX4)"""
    reader = mavlink.MAVLink(None, srcSystem=240)
    reader.robust_parsing = True
    # What has come since the last reading fills the buffer of the socket, and then the answer has no place in it
    link.setblocking(False)
    try:
        while link.recv(65535):
            pass
    except BlockingIOError:
        pass
    link.sendall(mavlink.MAVLink_param_request_read_message(1, 1, name.encode(), -1).pack(reader))
    end = time.monotonic() + timeout
    while (left := end - time.monotonic()) > 0:
        link.settimeout(left)
        try:
            data = link.recv(65535)
        except TimeoutError:
            break
        for message in reader.parse_buffer(data) or []:
            if message.get_type() == 'PARAM_VALUE' and message.param_id == name:
                whole = message.param_type == mavlink.MAV_PARAM_TYPE_INT32
                value = struct.unpack('<i', struct.pack('<f', message.param_value))[0] if whole else message.param_value
                return message.param_type, value, message.param_index
    raise Failed(f'{name}: no answer to the other reader')


def params_unlisted(run):
    """PX4 has parameters that are not in its list. They are read by their names first, written, and confirmed; without an answer,
    or when the vehicle is armed, nothing at all is sent, also not what stands beside them"""
    before = independent(run)
    connect(run, ok=True, params=len(before))
    real, whole, listed = 'FW_LND_ANG', 'FW_LND_USETER', 'BAT_LOW_THR'
    run.check(not {real, whole} & set(before), 'they are in the list: the step proves nothing')
    with run.simulator.connect() as link:
        old = {name: read_elsewhere(link, name) for name in (real, whole)}
        run.check(all(index == 65535 for _, _, index in old.values()), f'by their names: {old}')

        def write(values, **more):
            start = time.monotonic()
            answer = run.app.ask('set_params', 30, system=1, values=values, **more)
            seen = [one.name for one in run.proxy.since(start, TO_VEHICLE) if one.name.startswith('PARAM_')]
            return answer, seen

        def refused(what, values, fault, text, **more):
            answer, seen = write(values, **more)
            run.check(answer['ok'] is False and answer['written'] == answer['not_written'] == [] and list(answer['why']) == [fault]
                      and text in answer['message'], f'{what}: {answer}')
            run.check('PARAM_SET' not in seen, f'{what}: sent all the same: {seen}')
            return seen
        run.proxy.use(Loss(always=[f'PARAM_VALUE:{whole}']))
        seen = refused('no answer', {listed: 0.23, whole: 2}, whole, 'does not answer')
        run.check(seen == ['PARAM_REQUEST_READ'] * 5, f'no answer: {seen}')
        run.proxy.use(Loss())
        refused('a fraction', {listed: 0.23, whole: 1.5}, whole, 'cannot hold')
        refused('another one was shown', {real: 7.5}, real, 'another value', shown={real: old[real][1] + 1})

        answer, seen = write({listed: 0.23, real: 7.5, whole: 2})
        run.check(answer['ok'] and sorted(answer['written']) == sorted([listed, real, whole]), f'written: {answer}')
        run.check(sorted(answer['unlisted']) == sorted([real, whole]), f'which are not in the list: {answer}')
        run.check(seen == ['PARAM_REQUEST_READ'] * 2 + ['PARAM_SET'] * 3, f'read first, then written: {seen}')
        now = {name: read_elsewhere(link, name)[1] for name in (real, whole)}
        run.check(now == {real: 7.5, whole: 2}, f'the vehicle has {now}')

    def list_stays():
        state = run.app.ask('params_state', 5, system=1)
        run.check(state['state'] == 'complete' and state['requests']['list'] == 1, f'the list is the same one: {state}')
    list_stays()
    # Before it is armed: with that PX4 changes COM_FLIGHT_UUID and EKF2_SENS_EN, and tells nobody (commit_no_notification)
    check_all(run, independent(run))        # over the only other way to the vehicle, so not while `link` has it

    with run.simulator.connect() as link:
        def arm(on):
            link.sendall(mavlink.MAVLink_command_long_message(      # 21196: without its checks
                1, 1, mavlink.MAV_CMD_COMPONENT_ARM_DISARM, 0, on, 21196, 0, 0, 0, 0, 0).pack(mavlink.MAVLink(None, srcSystem=240)))

        def armed():
            return bool(run.app.ask('state', 5)['vehicles'][0]['base_mode'] & mavlink.MAV_MODE_FLAG_SAFETY_ARMED)
        arm(1)
        end = time.monotonic() + 10
        while not armed():
            if time.monotonic() > end:
                raise Failed('not armed after 10 s')
            time.sleep(0.05)
        seen = refused('armed', {listed: 0.25, real: 9.5}, real, 'armed')
        run.check(not seen, f'armed: {seen}')
        run.check(armed(), 'disarmed too early: the step proves nothing')
        arm(0)
        run.check(read_elsewhere(link, real)[1] == 7.5, f'armed: {real} was written')
        run.check(read_elsewhere(link, listed)[1] == as_float(0.23), f'armed: {listed} was written')
        list_stays()


params_unlisted.only = 'px4'


def set_from_elsewhere(link, name, value):
    kind = mavlink.MAV_PARAM_TYPE_REAL32 if isinstance(value, float) else mavlink.MAV_PARAM_TYPE_INT8
    link.sendall(mavlink.MAVLink_param_set_message(1, 1, name.encode(), value, kind).pack(mavlink.MAVLink(None, srcSystem=240)))


def params_other_station(run):
    """Another ground station writes on a link of its own: the engine has the new value within 2 s, and says it once"""
    before = independent(run)
    connect(run, ok=True, params=len(before))
    name, *values = writable(run)
    old = before[name]
    with run.simulator.connect() as link:
        for value in values:
            set_from_elsewhere(link, name, value)
            end = time.monotonic() + 2
            while run.app.ask('params', 10)['values'][name] != value:
                if time.monotonic() > end:
                    raise Failed(f'{name} = {value} of another station has not come in 2 s')
                time.sleep(0.05)
    time.sleep(1)
    events = [(event['before'], event['value']) for event in run.state()['events'] if event['kind'] == 'ParamChanged' and event['text'] == name]
    run.check(events == [(old, values[0]), (values[0], values[1])], f'events of {name}: {events}')
    sent = [seen for seen in run.proxy.since(0, TO_VEHICLE) if seen.name == 'PARAM_SET']
    run.check(not sent, 'the engine has written something')
    check_all(run, independent(run))


def params_count(run):
    """Others are switched on before the place that the list has reached: every index comes, and 13 names do not. It is not
    complete before they are there"""
    before = independent(run)
    with run.simulator.connect() as link:
        run.proxy.at('PARAM_VALUE', 1100, lambda: set_from_elsewhere(link, 'BTN_ENABLE', 1))
        answer = run.app.ask('connect_params', 90, udp_port=run.ports.app)
    now = independent(run)
    run.check(len(now) > len(before), f'{len(now)} parameters, before {len(before)}: the step proves nothing')
    run.check(answer == {'ok': True, 'params': len(now)}, f'connect_params: {answer}, the vehicle has {len(now)}')
    check_all(run, now)


params_count.only = 'arducopter'


def upload_waypoint(simulator):
    """A mission of one item, on a link that the engine has no part in. After the first one PX4 has more parameters"""
    station = 240
    mav = mavlink.MAVLink(None, srcSystem=station)
    mav.robust_parsing = True
    end, state = time.monotonic() + 20, 'no answer'
    with simulator.connect() as link:
        link.settimeout(0.5)
        while time.monotonic() < end:
            link.sendall(mavlink.MAVLink_mission_count_message(1, 1, 1).pack(mav))
            again = time.monotonic() + 2
            while time.monotonic() < again:
                try:
                    data = link.recv(65535)
                except TimeoutError:
                    continue
                for message in mav.parse_buffer(data) or []:
                    kind = message.get_type()
                    if not kind.startswith('MISSION_') or getattr(message, 'target_system', None) != station:
                        continue
                    if kind in ('MISSION_REQUEST_INT', 'MISSION_REQUEST'):
                        link.sendall(mavlink.MAVLink_mission_item_int_message(
                            1, 1, 0, mavlink.MAV_FRAME_GLOBAL_RELATIVE_ALT_INT, mavlink.MAV_CMD_NAV_WAYPOINT, 1, 1, 0, 0, 0, float('nan'),
                            round(HOME[0] * 1e7), round(HOME[1] * 1e7), 20).pack(mav))
                    elif kind == 'MISSION_ACK':
                        if message.type == mavlink.MAV_MISSION_ACCEPTED:
                            return
                        state = f'MISSION_ACK {message.type}'
    raise Failed(f'the mission was not accepted: {state}')


def params_switched(run):
    """The vehicle has more parameters than when the list was read, and says so when one is written: the list is read again"""
    before = independent(run)
    connect(run, ok=True, params=len(before))
    if run.vehicle.name == 'px4':
        upload_waypoint(run.simulator)
        name, value = 'MIS_TAKEOFF_ALT', 7.25
    else:
        name, value = 'BTN_ENABLE', 1
    answer = run.app.ask('set_params', 15, system=1, values={name: value})
    run.check(answer.get('written') == [name], f'{name} = {value}: {answer}')

    def read_again(state):
        return [event['kind'] for event in state['events'] if event['kind'].startswith('Params')] == [
            'ParamsComplete', 'ParamsOutdated', 'ParamsComplete']
    run.wait('the list is read again', read_again, 30)
    now = independent(run)
    run.check(len(now) > len(before), f'{len(now)} parameters, before {len(before)}: the scenario proves nothing')
    state = run.app.ask('params_state', 5, system=1)
    run.check(state['state'] == 'complete' and state['known'] == state['count'] == len(now), f'the vehicle has {len(now)}: {state}')
    check_all(run, now)


def start_again(run, name):
    """The engine as a new process: it knows only what is in the files"""
    run.check(run.app.close(), 'the engine did not end by itself')
    folder = run.work / name
    folder.mkdir()
    run.app = App(run.app.process.args[0], folder)


def check_cached(run, cache, name, from_cache):
    """A new engine has what the vehicle has, and has read the whole list or not"""
    now = independent(run)
    start_again(run, name.replace(' ', '-'))
    state = connect(run, cache, ok=True, params=len(now))
    run.check(state['from_cache'] == from_cache and state['requests']['list'] == (not from_cache), f'{name}: {state}')
    if from_cache:
        run.check(10 <= state['requests']['read'] <= 110, f'{name}: {state["requests"]}, expected those that the hash does not cover')
    check_all(run, now)
    return now


def params_cache(run):
    """The second time only those are read that the hash of PX4 does not cover, and the values are right whatever has changed"""
    cache = run.work / 'cache'
    cache.mkdir()
    before = independent(run)
    connect(run, cache, ok=True, params=len(before))
    kept = list(cache.iterdir())
    run.check(len(kept) == 1, f'kept: {kept}')          # only when the engine gets the same hash from the list as PX4
    check_cached(run, cache, 'nothing has changed', True)
    with run.simulator.connect() as link:
        set_from_elsewhere(link, 'CAL_ACC0_XOFF', 0.125)
        time.sleep(1)
    now = check_cached(run, cache, 'one that the hash does not cover', True)
    run.check(now['CAL_ACC0_XOFF'] == 0.125 != before['CAL_ACC0_XOFF'], 'CAL_ACC0_XOFF has not changed, the step proves nothing')
    with run.simulator.connect() as link:
        set_from_elsewhere(link, 'BAT_LOW_THR', 0.25)
        time.sleep(1)
    now = check_cached(run, cache, 'one that the hash covers', False)
    run.check(now['BAT_LOW_THR'] == 0.25 != before['BAT_LOW_THR'], 'BAT_LOW_THR has not changed, the step proves nothing')
    check_cached(run, cache, 'the new list', True)
    data = bytearray(kept[0].read_bytes())
    data[len(data) // 2] ^= 1
    kept[0].write_bytes(data)
    check_cached(run, cache, 'a damaged file', False)


params_cache.only = 'px4'


def params_cache_restart(run):
    """The vehicle is switched off and on twice, with the parameters that it has saved. PX4 1.18 has another list after its very
    first start (it moves SDLOG_MODE to SDLOG_BACKEND, and nine are not used any more): that one is read whole. Then nothing
    changes any more, and what was kept is used"""
    cache = run.work / 'cache'
    cache.mkdir()
    before = independent(run)
    connect(run, cache, ok=True, params=len(before))
    simulator = type(run.simulator)

    def switch_on_again(name):
        time.sleep(3)                   # PX4 saves them a moment after a change
        old = run.simulator
        folder = run.work / name
        folder.mkdir()

        class Again(simulator):
            def _start(self, command, work, *rest, **more):
                shutil.copytree(old.log.parent / 'rootfs', work / 'rootfs', dirs_exist_ok=True)
                super()._start(command, work, *rest, **more)
        old.close()
        run.simulator = Again(run.work.parent / 'files', folder, run.ports)
    switch_on_again('second-start')
    second = check_cached(run, cache, 'after the first restart', False)
    run.check(set(second) != set(before), 'the first restart has changed nothing, the step proves nothing')
    switch_on_again('third-start')
    third = check_cached(run, cache, 'after the second restart', True)
    run.check(set(third) == set(second), 'the second restart has changed the list too')


params_cache_restart.only = 'px4'


def params_armed(run):
    """The vehicle was lost, its list is being read again by itself, and it is armed: nothing more is asked for in flight, the
    old list stays, and it is read from the beginning after the vehicle is disarmed"""
    if run.vehicle.name == 'arducopter':        # with it BARO*_GND_PRESS change, and it does not say so for each
        wait_for_home(run.simulator)
    before = independent(run)
    connect(run, ok=True, params=len(before))
    name, value, _ = writable(run)

    def arm(link, on):
        link.sendall(mavlink.MAVLink_command_long_message(      # 21196: without its checks
            1, 1, mavlink.MAV_CMD_COMPONENT_ARM_DISARM, 0, on, 21196, 0, 0, 0, 0, 0).pack(mavlink.MAVLink(None, srcSystem=240)))

    def armed():
        return bool(run.app.ask('state', 5)['vehicles'][0]['base_mode'] & mavlink.MAV_MODE_FLAG_SAFETY_ARMED)
    with run.simulator.connect() as link:
        run.proxy.cut = True
        if run.vehicle.name == 'px4':       # its hash is another one then: else only a few are read again, and not the list
            set_from_elsewhere(link, 'BAT_LOW_THR', 0.25)
        time.sleep(6)

        def in_the_middle():
            # The rest is missing: there is something to ask for. And nobody hears of the change in flight, which PX4 says twice
            run.proxy.use(Loss(rate=1, messages=['PARAM_VALUE'], always=[f'PARAM_VALUE:{name}']))
            arm(link, 1)
        run.proxy.at('PARAM_VALUE', 300, in_the_middle)
        run.proxy.cut = False
        end = time.monotonic() + 15
        while not armed():
            if time.monotonic() > end:
                raise Failed(f'not armed 15 s after the link is there again: {run.app.ask("params_state", 5, system=1)}')
            time.sleep(0.05)
        time.sleep(0.5)
        start = time.monotonic()
        set_from_elsewhere(link, name, value)
        time.sleep(4)                   # both disarm by themselves after 10 s on the ground
        run.check(armed(), 'disarmed too early: the step proves nothing')
        asked = [seen.name for seen in run.proxy.since(start, TO_VEHICLE) if seen.name in ('PARAM_REQUEST_LIST', 'PARAM_REQUEST_READ')]
        run.check(not asked, f'{len(asked)} requests while it is armed: {asked[:5]}')
        state = run.app.ask('params_state', 5, system=1)
        run.check(state['state'] == 'outdated' and 'lost' in state['why'] and 'armed' in state['why'], f'while it is armed: {state}')
        run.check(state['known'] == state['count'] == len(before) and (state['hash'] is not None) == (run.vehicle.name == 'px4'),
                  f'while it is armed the old list of {len(before)} is there: {state}')
        has = run.app.ask('params', 10)['values']
        run.check(set(has) == set(before), f'while it is armed the engine has {len(has)} parameters, and not {len(before)}')
        run.check(has[name] == before[name] != value, f'{name} is {has[name]} in the engine already: the step proves nothing')
        run.proxy.use(Loss())
        landed = time.monotonic()
        arm(link, 0)
    wait_complete(run, 60)
    lists = sum(seen.name == 'PARAM_REQUEST_LIST' for seen in run.proxy.since(landed, TO_VEHICLE))
    run.check(lists == 1, f'{lists} lists were asked for after it was disarmed')
    now = independent(run)
    run.check(now[name] == value, f'the vehicle has {name} = {now[name]}: the step proves nothing')
    check_all(run, now)


def as_float(value):
    """As the vehicle holds it"""
    return struct.unpack('f', struct.pack('f', value))[0]


def fly(run, link, height=5):
    """It hovers, commanded from a link that the engine has no part in"""
    said = {}

    def until(what, true, again, timeout=60):
        end, sent = time.monotonic() + timeout, 0
        while not true():
            if time.monotonic() > end:
                raise Failed(f'{what}: not after {timeout} s, {said}')
            if time.monotonic() - sent > 2:
                again()
                sent = time.monotonic()
            for message in parser.parse_buffer(link.recv(65536)) or []:
                if message.get_srcSystem() == 1 and message.get_srcComponent() == 1:
                    said[message.get_type()] = message

    def command(number, *params):
        link.sendall(mavlink.MAVLink_command_long_message(1, 1, number, 0, *params, *[0] * (7 - len(params))).pack(
            mavlink.MAVLink(None, srcSystem=240)))

    def armed():
        return 'HEARTBEAT' in said and said['HEARTBEAT'].base_mode & mavlink.MAV_MODE_FLAG_SAFETY_ARMED

    def is_in(mode):
        return 'HEARTBEAT' in said and said['HEARTBEAT'].custom_mode == mode

    def high():
        return 'GLOBAL_POSITION_INT' in said and said['GLOBAL_POSITION_INT'].relative_alt > 2000     # mm. PX4 goes to 2.5 m
    parser = mavlink.MAVLink(None)
    parser.robust_parsing = True
    link.settimeout(5)
    command(mavlink.MAV_CMD_SET_MESSAGE_INTERVAL, mavlink.MAVLINK_MSG_ID_GLOBAL_POSITION_INT, 200000)
    if run.vehicle.name == 'px4':               # in Takeoff arming is enough
        until('Takeoff', lambda: is_in(4 << 16 | 2 << 24), lambda: command(mavlink.MAV_CMD_DO_SET_MODE, 1, 4, 2))
        until('armed', armed, lambda: command(mavlink.MAV_CMD_COMPONENT_ARM_DISARM, 1))
        until('in the air', high, lambda: None)
    else:
        until('Guided', lambda: is_in(4), lambda: command(mavlink.MAV_CMD_DO_SET_MODE, 1, 4))
        until('armed', armed, lambda: command(mavlink.MAV_CMD_COMPONENT_ARM_DISARM, 1))
        until('in the air', high, lambda: command(mavlink.MAV_CMD_NAV_TAKEOFF, 0, 0, 0, 0, 0, 0, height))
    return lambda: until('landed and disarmed', lambda: not armed(), lambda: command(mavlink.MAV_CMD_NAV_LAND), 90)


def params_in_flight_unknown(run):
    """As params-in-flight, but the first five answers to who it is are lost. Until it has said so nothing is written; the engine
    asks on, and then the gain is written"""
    wait_for_home(run.simulator)
    name = 'MC_ROLLRATE_P' if run.vehicle.name == 'px4' else 'ATC_RAT_RLL_P'
    with run.simulator.connect() as link:
        land = fly(run, link)
        connect(run, ok=True)
        shown = run.app.ask('params', 10)['values'][name]
        value = as_float(round(shown * 1.05, 4))
        run.proxy.cut = True
        run.wait('the vehicle is lost', is_lost, 15)
        time.sleep(1)
        rule = Loss(always=['AUTOPILOT_VERSION'])
        run.proxy.use(rule)
        back = time.monotonic()
        run.proxy.cut = False
        end = back + 20
        while rule.lost['AUTOPILOT_VERSION'] < 5:
            if time.monotonic() > end:
                raise Failed(f'20 s after the link is there again it was asked only so often who it is: {rule.lost}')
            time.sleep(0.05)
        run.proxy.use(Loss())
        answer = run.app.ask('set_params', 30, system=1, values={name: value}, shown={name: shown})
        run.check(answer['not_sent'] == [name], f'before it has said who it is: {answer}')
        end, state = time.monotonic() + 15, {}
        while not (state.get('state') == 'outdated' and 'disarmed' in state['why']):
            if time.monotonic() > end:
                raise Failed(f'15 s after the answers get through: {state}')
            time.sleep(0.1)
            state = run.app.ask('params_state', 5, system=1)
        answer = run.app.ask('set_params', 30, system=1, values={name: value}, shown={name: shown})
        run.check(answer['ok'] and answer['written'] == [name], f'{name}: {answer}')
        vehicle = run.app.ask('state', 5)['vehicles'][0]
        run.check(vehicle['base_mode'] & mavlink.MAV_MODE_FLAG_SAFETY_ARMED, 'disarmed too early: the steps prove nothing')
        asked = [seen.name for seen in run.proxy.since(back, TO_VEHICLE)]
        run.check('PARAM_REQUEST_LIST' not in asked, 'the list was asked for in flight')
        run.check(asked.count('PARAM_SET') == 1, f'{asked.count("PARAM_SET")} PARAM_SET, and not 1')
        land()
    wait_complete(run, 60)
    now = independent(run)
    run.check(now[name] == value, f'the vehicle has {now[name]}, and not {value}')
    check_all(run, now)


def params_in_flight(run):
    """The link is gone for 6 s in flight. When it is back a gain of the rate controller can be tuned: it is read, compared with the
    one that was shown, and written. The list is not read before the landing"""
    wait_for_home(run.simulator)
    first, second = ('MC_ROLLRATE_P', 'MC_PITCHRATE_P') if run.vehicle.name == 'px4' else ('ATC_RAT_RLL_P', 'ATC_RAT_PIT_P')

    def tune(name, factor, **shown):
        value = as_float(round(run.app.ask('params', 10)['values'][name] * factor, 4))
        return value, run.app.ask('set_params', 30, system=1, values={name: value}, **shown)
    with run.simulator.connect() as link:
        land = fly(run, link)
        connect(run, ok=True)
        shown = run.app.ask('params', 10)['values']
        run.proxy.cut = True
        elsewhere = as_float(round(shown[second] * 1.04, 4))
        set_from_elsewhere(link, second, elsewhere)
        run.wait('the vehicle is lost', is_lost, 15)
        time.sleep(1)
        back = time.monotonic()
        run.proxy.cut = False
        end, state = time.monotonic() + 15, {}
        while not (state.get('state') == 'outdated' and 'disarmed' in state['why']):
            if time.monotonic() > end:
                raise Failed(f'15 s after the link is there again: {state}')
            time.sleep(0.1)
            state = run.app.ask('params_state', 5, system=1)

        _, answer = tune(first, 1.05)
        run.check(answer['not_sent'] == [first], f'without the value that was shown: {answer}')
        began = time.monotonic()
        value, answer = tune(first, 1.05, shown={first: shown[first]})
        took = time.monotonic() - began
        run.check(answer['ok'] and answer['written'] == [first], f'{first}: {answer}')
        run.check(took < 5, f'{first}: written after {took:.1f} s')
        _, answer = tune(second, 1.05, shown={second: shown[second]})
        run.check(answer['not_sent'] == [second] and 'another value' in answer['message'], f'{second}, changed elsewhere: {answer}')
        has = run.app.ask('params', 10)['values']
        run.check(has[first] == value, f'{first} is {has[first]} in the engine, and not {value}')
        run.check(has[second] == elsewhere, f'{second} is {has[second]} in the engine, and not {elsewhere}')
        last, answer = tune(second, 1.02, shown={second: elsewhere})
        run.check(answer['ok'], f'{second}, after the new one was shown: {answer}')

        state = run.app.ask('params_state', 5, system=1)
        vehicle = run.app.ask('state', 5)['vehicles'][0]
        run.check(vehicle['base_mode'] & mavlink.MAV_MODE_FLAG_SAFETY_ARMED, 'disarmed too early: the steps prove nothing')
        run.check(state['state'] == 'outdated' and 'disarmed' in state['why'], f'after the writes: {state}')
        asked = [seen.name for seen in run.proxy.since(back, TO_VEHICLE)]
        run.check('PARAM_REQUEST_LIST' not in asked, 'the list was asked for in flight')
        run.check(asked.count('PARAM_SET') == 2, f'{asked.count("PARAM_SET")} PARAM_SET, and not 2')
        land()
    wait_complete(run, 60)
    now = independent(run)
    run.check(now[first] == value and now[second] == last, f'the vehicle has {now[first]} and {now[second]}, and not {value} and {last}')
    check_all(run, now)


def params_before_arm(run):
    """Another station changes a parameter and the engine hears nothing of it: the check before arming finds it, puts the list
    right and says that it has to be confirmed. When the vehicle does not answer the check is not ok, and says for which one"""
    px4 = run.vehicle.name == 'px4'
    name, value = ('MC_ROLL_P', 6.25) if px4 else ('FENCE_ALT_MAX', 80.0)
    before = independent(run)
    run.check(before[name] != value, f'{name} is {value} already, the step proves nothing')
    connect(run, ok=True, params=len(before))
    good = {'ok': True, 'confirm': False, 'changed': [], 'not_checked': [], 'absent': []}

    def check(timeout=60):
        start = time.monotonic()
        answer = run.app.ask('check_params_before_arm', timeout, system=1)
        sent = [seen.name for seen in run.proxy.since(start, TO_VEHICLE) if seen.name.startswith('PARAM_')]
        return answer, sent
    answer, sent = check()
    run.check(answer == good, f'nothing has changed: {answer}')
    run.check(sent == ['PARAM_REQUEST_READ'] * (1 if px4 else 15), f'nothing has changed, and it sends {sent}')

    run.proxy.use(Loss(always=[f'PARAM_VALUE:{name}']))
    with run.simulator.connect() as link:
        set_from_elsewhere(link, name, value)
        time.sleep(2)
    lost = run.proxy.use(Loss()).lost
    run.check(sum(lost.values()) >= 1, 'the vehicle has said nothing that could be lost, the step proves nothing')
    has = run.app.ask('params', 10)['values'][name]
    run.check(has == before[name], f'the engine has {name} = {has} already, the step proves nothing')
    answer, sent = check()
    run.check(answer == {**good, 'confirm': True, 'changed': [{'name': name, 'before': before[name], 'value': value}]},
              f'{name} has changed: {answer}')
    lists = sent.count('PARAM_REQUEST_LIST')
    run.check(lists == (1 if px4 else 0), f'{lists} lists were asked for')
    events = [(event['before'], event['value']) for event in run.state()['events'] if event['kind'] == 'ParamChanged' and event['text'] == name]
    run.check(events == [(before[name], value)], f'events of {name}: {events}')
    now = independent(run)
    run.check(now[name] == value, f'the vehicle has {name} = {now[name]}: the step proves nothing')
    check_all(run, now)
    answer, _ = check()
    run.check(answer == good, f'it is in the list now: {answer}')

    silent = '_HASH_CHECK' if px4 else 'FS_THR_VALUE'
    run.proxy.use(Loss(always=[f'PARAM_VALUE:{silent}']))
    answer, sent = check()
    run.proxy.use(Loss())
    run.check(answer['ok'] is False and answer['not_checked'] == [silent] and f'could not be checked: {silent}' in answer.get('error', ''),
              f'no answer about {silent}: {answer}')
    run.check(sent == ['PARAM_REQUEST_READ'] * (5 if px4 else 19), f'no answer about {silent}, and it sends {sent}')
    answer, _ = check()
    run.check(answer == good, f'it answers again: {answer}')


SCENARIOS = {f.__name__.replace('_', '-'): f for f in (
    params_read, params_list_lost, params_lost, params_one_missing, params_back, params_back_same, params_refused, params_unlisted, params_switched,
    params_bad_link, params_cut, params_cut_write, params_other_station, params_count,
    params_cut_change, params_cut_volatile, params_armed, params_in_flight, params_in_flight_unknown, params_cache, params_cache_restart,
    params_before_arm)}

if __name__ == '__main__':
    main(SCENARIOS, __doc__)
