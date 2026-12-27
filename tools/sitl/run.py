#!/usr/bin/env python3
"""Runs the scenarios of tools/sitl/scenarios with an app and a real ArduCopter in simulation (README.md).

  tools/sitl/run.py <app built with -DDRONEHUB_TEST_DRIVER=ON> [--work DIR] [scenario ...]

Linux x86_64, python3 with pymavlink. Starts and stops only its own processes.
"""
import argparse
import hashlib
import importlib.util
import json
import os
import pathlib
import queue
import re
import shutil
import subprocess
import sys
import threading
import time
import urllib.request

from proxy import Loss, Proxy

HERE = pathlib.Path(__file__).resolve().parent
SCENARIOS = HERE / 'scenarios'

# Pinned: a new ArduCopter must arrive as a change of this file, not as a surprise in an unrelated run.
COPTER = '4.7.3'
FILES = {
    'arducopter': (f'https://firmware.ardupilot.org/Copter/stable-{COPTER}/SITL_x86_64_linux_gnu/arducopter',
                   '37e8502e9dd7ed19f4e825c37e2992f4128d41f1cc92837c1dc07a172b62cb1e'),
    'copter.parm': (f'https://raw.githubusercontent.com/ArduPilot/ardupilot/Copter-{COPTER}/Tools/autotest/default_params/copter.parm',
                    '5e01345b45d1c6190b28bece5638bbdd4cf1cce35e05bbbf480ab24d2b51aa0e'),
}
VEHICLE_PORT, APP_PORT = 14561, 14560       # simulator -> proxy, proxy -> app
READER = 'tcp:127.0.0.1:5760'               # a link that the app and the proxy have no part in
MOST_SENDS = 10                             # more transmissions of one parameter than this is a flood

spec = importlib.util.spec_from_file_location('check_params_sitl', HERE.parent / 'check-params-sitl.py')
params = importlib.util.module_from_spec(spec)
spec.loader.exec_module(params)


class Failed(Exception):
    pass


def fetch(folder):
    folder.mkdir(parents=True, exist_ok=True)
    for name, (url, digest) in FILES.items():
        path = folder / name
        if not path.exists() or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            with urllib.request.urlopen(url, timeout=60) as response:
                data = response.read()
            if hashlib.sha256(data).hexdigest() != digest:
                raise Failed(f'{url}: wrong checksum')
            path.write_bytes(data)
        path.chmod(0o755)


def stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


class Simulator:
    def __init__(self, files, work):
        self.log = work / 'sitl.log'
        with open(self.log, 'w') as log:
            self.process = subprocess.Popen(
                [files / 'arducopter', '--model', '+', '--speedup', '1', '--defaults', files / 'copter.parm',
                 '--home', '42.66,44.64,1750,0', '--serial1', f'udpclient:127.0.0.1:{VEHICLE_PORT}'],
                cwd=work, stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
        for _ in range(100):
            if 'SERIAL0 on TCP port 5760' in self.log.read_text(errors='replace'):
                return
            if self.process.poll() is not None:
                break
            time.sleep(0.2)
        self.close()
        raise Failed('the simulator did not start:\n' + self.log.read_text(errors='replace')[-2000:])

    def close(self):
        stop(self.process)


class App:
    """The engine under test, behind the commands of README.md."""

    def __init__(self, path, work):
        # A home of its own: no settings and no parameter cache of an earlier run
        home = work / 'home'
        home.mkdir()
        environment = {k: v for k, v in os.environ.items() if not k.startswith('XDG_')}
        environment.update(HOME=str(home), QT_QPA_PLATFORM=os.environ.get('QT_QPA_PLATFORM', 'offscreen'))
        self.log = work / 'app.log'
        self.answers = queue.Queue()
        with open(self.log, 'w') as log:
            self.process = subprocess.Popen([path], cwd=work, env=environment, text=True, errors='replace',
                                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log)
        threading.Thread(target=self._read, daemon=True).start()
        try:
            self._answer('start', 60)
        except Failed:
            self.close()
            raise

    def _read(self):
        for line in self.process.stdout:
            if line.startswith('DRIVER '):
                self.answers.put(json.loads(line[len('DRIVER '):]))
        self.answers.put(None)

    def _answer(self, what, timeout):
        try:
            answer = self.answers.get(timeout=timeout)
        except queue.Empty:
            raise Failed(f'{what}: no answer in {timeout} s') from None
        if answer is None:
            raise Failed(f'{what}: the app ended ({self.process.wait()})')
        return answer

    def ask(self, command, timeout=120, **arguments):
        try:
            self.process.stdin.write(json.dumps({'cmd': command, **arguments}) + '\n')
            self.process.stdin.flush()
        except BrokenPipeError:
            raise Failed(f'{command}: the app ended ({self.process.wait()})') from None
        return self._answer(command, timeout)

    def close(self):
        """True when it ended by itself."""
        clean = False
        try:
            self.ask('quit', 5)
            clean = self.process.wait(15) == 0
        except (Failed, subprocess.TimeoutExpired):
            pass
        stop(self.process)
        return clean


def check_set_params(step, answer, loss, before, after):
    """What the app says must be what the vehicle has."""
    wanted, problems = step['values'], []
    expected_missing = sorted(step.get('not_written', []))
    written, missing = answer.get('written', []), answer.get('not_written', [])
    if 'error' in answer:
        return [f'refused: {answer["error"]}']
    if sorted(written + missing) != sorted(wanted):
        problems.append(f'the answer is about other parameters: {sorted(set(written + missing) ^ set(wanted))}')
    if answer['ok'] != (not missing):
        problems.append(f'ok is {answer["ok"]} with {len(missing)} not written')
    if not expected_missing and missing:
        problems.append(f'not written: {missing} ({answer.get("message")})')
    if any(name not in missing for name in expected_missing):
        problems.append(f'should be reported as not written: {expected_missing}, reported: {missing}')
    for name, value in wanted.items():
        has = after.get(name)
        if name in written and (has is None or not params.same(has, value)):
            problems.append(f'{name}: reported as written {value}, the vehicle has {has} (before {before.get(name)})')
        sent = loss.seen[f'PARAM_SET:{name}']
        arrived = sent - loss.lost[f'PARAM_SET:{name}']
        if name in missing and not arrived and not params.same(has, before[name]):
            problems.append(f'{name}: never arrived, but changed from {before[name]} to {has}')
        if name in written and not params.same(before[name], value) and not arrived:
            problems.append(f'{name}: written without a PARAM_SET')
        if sent > MOST_SENDS:
            problems.append(f'{name}: sent {sent} times')
    return problems


def run(path, app_path, files, work):
    scenario = json.loads(path.read_text())
    may_change = re.compile(scenario['may_change'])
    simulator = proxy = app = None
    problems, lost = [], {}
    try:
        simulator = Simulator(files, work)
        before = params.read(READER)
        proxy = Proxy(VEHICLE_PORT, APP_PORT)
        app = App(app_path, work)
        asked = set()
        for number, step in enumerate(scenario['steps'], 1):
            proxy.use(Loss(**step.get('loss', {})))
            if step['do'] == 'connect':
                answer = app.ask('connect', udp_port=APP_PORT)
            elif step['do'] == 'set_params':
                already = [n for n, v in step['values'].items() if n not in before or params.same(before[n], v)]
                if already:
                    raise Failed(f'the scenario changes nothing with {already}')
                answer = app.ask('set_params', values=step['values'])
                asked |= set(step['values'])
            else:
                raise Failed(f'unknown step {step["do"]}')
            loss = proxy.use(Loss())
            if proxy.error:
                raise Failed(f'proxy: {proxy.error!r}')
            name = f'{number} {step["do"]}'
            lost[name] = sorted(loss.lost)
            print(f'  {name}: {json.dumps(answer, ensure_ascii=False)[:160]}; lost {sum(loss.lost.values())}')
            for kind in step.get('loss', {}).get('messages', []):
                if not any(key.split(':')[0] == kind for key in loss.lost):
                    problems.append(f'{name}: no {kind} was lost, so the step proves nothing about it')
            if step['do'] == 'connect':
                if not answer['ok']:
                    problems.append(f'{name}: {answer}')
            else:
                after = params.read(READER)
                problems += [f'{name}: {p}' for p in check_set_params(step, answer, loss, before, after)]
                others = {n: (before.get(n), after.get(n)) for n in before.keys() | after.keys()
                          if n not in asked and not may_change.search(n)
                          and (n not in before or n not in after or not params.same(before[n], after[n]))}
                problems += [f'{name}: {n} changed without being asked, {a} -> {b}' for n, (a, b) in sorted(others.items())]
                before = after
    except (Failed, SystemExit) as error:       # SystemExit: params.read could not read them all
        problems.append(str(error))
    finally:
        if app and not app.close():
            problems.append('the app did not end by itself')
        if proxy:
            proxy.close()
        if simulator:
            simulator.close()
    (work / 'lost.json').write_text(json.dumps(lost, indent=1))
    return problems


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('app', type=pathlib.Path)
    parser.add_argument('scenarios', nargs='*', help='names, all when none is given')
    parser.add_argument('--work', type=pathlib.Path, default=pathlib.Path('sitl-work'))
    arguments = parser.parse_args()
    names = arguments.scenarios or sorted(p.stem for p in SCENARIOS.glob('*.json'))
    work = arguments.work.resolve()
    fetch(work / 'files')
    bad = 0
    for name in names:
        print(name, flush=True)
        folder = work / name
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir()
        problems = run(SCENARIOS / f'{name}.json', arguments.app.resolve(), work / 'files', folder)
        for problem in problems:
            print(f'  WRONG {problem}')
        print('  FAILED' if problems else '  passed', flush=True)
        bad += bool(problems)
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
