#!/usr/bin/env python3
"""The app ends with two vehicles, each with a polygon as its geofence: it must say nothing about memory, no thread of the map
may be left when the application goes, and it must end with 0.

    exit_two.py <app> [--arducopter FILE] [--work DIR] [--instance N]      (the second vehicle is instance N + 1)

Most useful with a build with ASan (README.md): without it only a crash is seen. Two ArduCopters, without the proxy.
"""
import argparse
import pathlib
import shutil
import sys

from run import App, wait_for_home
from vehicles import ArduCopter, Failed, Ports

HOME = [42.66, 44.64, 1750]
FENCE = {'polygons': [{'inclusion': True, 'points': [[42.65, 44.63], [42.67, 44.63], [42.67, 44.65], [42.65, 44.65]]}], 'circles': []}
WAYPOINT = {'command': 16, 'frame': 3, 'params': [0, 0, 0, 0], 'lat': 42.661, 'lon': 44.641, 'alt': 30}
# What happens right before the app ends
CASES = {
    'both-connected': [],
    'one-just-closed': [('disconnect', {'id': 2})],
    'used-one-just-closed': [('disconnect', {'id': 1})],
    'both-selected': [('select_vehicles', {})],
    'selected-and-one-just-closed': [('select_vehicles', {}), ('disconnect', {'id': 2})],
}
MEMORY = ('ERROR: AddressSanitizer', 'runtime error:', 'ERROR: a thread of the map')


def direct(instance):
    """The vehicle sends to the app itself"""
    ports = Ports(instance)
    ports.vehicle = ports.app
    return ports


def ask(app, command, **arguments):
    answer = app.ask(command, **arguments)
    if not answer['ok']:
        raise Failed(f'{command}: {answer}')
    return answer


def run(app_path, files, work, instance, before_the_end):
    problems, vehicles, app = [], [], None
    try:
        for system in (1, 2):
            folder = work / f'vehicle-{system}'
            folder.mkdir()
            vehicles.append(ArduCopter(files, folder, direct(instance + system - 1), system))
        # ArduCopter waits for a connection on its first port. It stays there until the vehicle has a home, because closed
        # at once it would be waited for again
        for vehicle in vehicles:
            wait_for_home(vehicle)
        app = App(app_path, work)
        ask(app, 'connect', udp_port=vehicles[0].ports.app, units='metric')
        ask(app, 'connect_another', udp_port=vehicles[1].ports.app)
        plan = {'home': HOME, 'mission': [WAYPOINT], 'fence': FENCE, 'rally': []}
        ask(app, 'upload_mission', **plan)
        ask(app, 'use_vehicle', id=2)
        ask(app, 'upload_mission', **plan)
        ask(app, 'use_vehicle', id=1)
        for command, arguments in before_the_end:
            answer = ask(app, command, **arguments)
            if answer.get('selected', 2) != 2:
                raise Failed(f'{command}: {answer}')
    except (Failed, OSError) as error:
        problems.append(str(error))
    finally:
        if app and not app.close():
            problems.append(f'the app did not end by itself with 0, but with {app.process.returncode}')
        for vehicle in vehicles:
            vehicle.close()
    if app:
        problems += [line for line in app.log.read_text(errors='replace').splitlines() if any(m in line for m in MEMORY)]
    return problems


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('app', type=pathlib.Path)
    parser.add_argument('cases', nargs='*', help=f'all when none is given: {", ".join(CASES)}')
    parser.add_argument('--work', type=pathlib.Path, default=pathlib.Path('sitl-work'))
    parser.add_argument('--arducopter', type=pathlib.Path, metavar='FILE', help='built on this computer')
    parser.add_argument('--instance', type=int, default=0, choices=range(9), metavar='0..8')
    arguments = parser.parse_args()
    work = arguments.work.resolve()
    (work / 'files').mkdir(parents=True, exist_ok=True)
    ArduCopter.fetch(work / 'files', arguments.arducopter)
    bad = 0
    for name in arguments.cases or CASES:
        folder = work / f'exit-{name}'
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir()
        problems = run(arguments.app.resolve(), work / 'files', folder, arguments.instance, CASES[name])
        print(name, *(f'  WRONG {problem}' for problem in problems), '  FAILED' if problems else '  passed', sep='\n', flush=True)
        bad += bool(problems)
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
