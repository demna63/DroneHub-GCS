#!/usr/bin/env python3
"""Checks how the engine reads the parameters of a real autopilot in simulation (README.md).

  engine/test/sitl/run_params.py engine/build/dh-engine --arducopter FILE [--instance 7] [--work DIR] [scenario ...]
"""
import time

from run_link import Failed, main
from proxy import TO_APP, Loss
from run import read_vehicle


def independent(run):
    """What pymavlink reads, on a link that the engine has no part in"""
    return read_vehicle(run.work, run.simulator)


def connect(run, **expected):
    answer = run.app.ask('connect_params', 90, udp_port=run.ports.app)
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
    """The link is gone for 6 s. The vehicle that comes back says that it is the same one, so its list is not read again"""
    before = independent(run)
    connect(run, ok=True, params=len(before))
    asked = time.monotonic()
    run.proxy.cut = True
    time.sleep(6)
    vehicle = run.app.ask('state', 5)['vehicles'][0]
    run.check(vehicle['lost'], f'not lost after 6 s: {vehicle}')
    run.proxy.cut = False
    end, state = time.monotonic() + 15, None
    while time.monotonic() < end:
        state = run.app.ask('params_state', 5, system=1)
        if not run.app.ask('state', 5)['vehicles'][0]['lost'] and state['state'] == 'complete' and any(
                s.name == 'AUTOPILOT_VERSION' for s in run.proxy.since(asked, TO_APP)):
            break
        time.sleep(0.2)
    else:
        run.check(False, f'not complete 15 s after the link is there again: {state}')
    run.check(state['requests'] == {'list': 1, 'read': 1}, f'it was read again: {state["requests"]}')
    check_all(run, before)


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
        answer = run.app.ask('set_params', 15, values={right: 0.23, name: value})
        run.check(answer.get('ok') is False and answer.get('written') == answer.get('not_written') == []
                  and sorted(answer['not_sent']) == sorted([right, name]) and list(answer['why']) == [name] and answer['message'],
                  f'{name} = {value}: {answer}')
    answer = run.app.ask('set_params', 15, values={real: float('nan')})
    run.check(answer.get('ok') is False and answer.get('error'), f'{real} = NaN: {answer}')
    sent = [key for key in run.proxy.use(Loss()).seen if key.startswith('PARAM_SET')]
    run.check(not sent, f'sent all the same: {sent}')
    check_all(run, before)


SCENARIOS = {f.__name__.replace('_', '-'): f for f in (
    params_read, params_list_lost, params_lost, params_one_missing, params_back, params_refused)}

if __name__ == '__main__':
    main(SCENARIOS, __doc__)
