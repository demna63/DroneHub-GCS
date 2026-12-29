#!/usr/bin/env python3
"""The stack of every program that has crashed, from the core dumps that Linux has left in a folder.

    crash_stacks.py <folder>                 one .txt beside each core, which is then deleted; the thread that crashed is printed too
    crash_stacks.py <folder> --try <app>     lets the app crash on purpose and fails when its stack cannot be read

Linux only, with gdb. Before the programs start: ulimit -c unlimited, and kernel.core_pattern = <folder>/core.%t.%p.%E
It changes no result: a crash is a failure where it happens (run.py, exit_two.py), this only shows its place.
"""
import argparse
import os
import pathlib
import re
import signal
import subprocess
import sys
import tempfile

GDB = ['gdb', '--batch', '--nx', '-iex', 'set debuginfod enabled off', '-ex', 'set width 0', '-ex', 'set print frame-arguments none']
CRASHED = 'The thread that crashed:'
OTHERS = 'All threads:'


def program(core):
    """core.<time>.<pid>.<path of the program, with ! for each />"""
    return core.name.split('.', 3)[3].replace('!', '/')


def read(core):
    commands = [f'echo {CRASHED}\\n', 'bt', 'info registers', 'x/12i $pc', f'echo \\n{OTHERS}\\n', 'thread apply all bt']
    arguments = [word for command in commands for word in ('-ex', command)]
    done = subprocess.run([*GDB, *arguments, program(core), str(core)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, errors='replace', timeout=240)
    return f'{program(core)}\n{done.stdout}'


def crashed_thread(text):
    """Only the frames, without the registers"""
    part = text.partition(CRASHED)[2].partition(OTHERS)[0]
    return [line for line in part.splitlines() if re.match(r'#\d+ ', line)]


def stacks(folder):
    """{file: text} for every core. The core goes: it is large, and it holds the whole memory of the program"""
    found = {}
    for core in sorted(folder.glob('core.*')):
        if core.suffix == '.txt':
            continue
        try:
            text = read(core)
        except (OSError, subprocess.TimeoutExpired) as error:
            text = f'{program(core)}\nno stack: {error}'
        file = core.with_name(core.name + '.txt')
        file.write_text(text)
        core.unlink()
        found[file] = text
    return found


def crash_on_purpose(app_path, folder):
    from run import App      # needs pymavlink; the stacks above do not
    # gdb cannot go through the machine code that QML makes while it runs (JIT): a stack ends there. The signal may come at
    # such a moment, so this one app only interprets QML. The apps of the scenarios are as they are shipped
    os.environ['QV4_FORCE_INTERPRETER'] = '1'
    with tempfile.TemporaryDirectory() as work:
        app = App(app_path.resolve(), pathlib.Path(work))
        app.process.send_signal(signal.SIGSEGV)
        code = app.process.wait(60)
    found = stacks(folder)
    good = [text for text in found.values() if any(re.search(r'\bmain \(', line) for line in crashed_thread(text))]
    for file in found:
        file.unlink()        # nothing has gone wrong here, so nothing is to be kept
    if code == -signal.SIGSEGV and len(found) == len(good) == 1:
        print('a crash of the app leaves its stack:', *crashed_thread(good[0])[-3:], sep='\n')
        return True
    print(f'::error::a crash of the app would leave no stack (ended with {code}, {len(found)} core dumps)')
    print(*found.values(), sep='\n')
    return False


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('folder', type=pathlib.Path)
    parser.add_argument('--try', dest='app', type=pathlib.Path, metavar='APP')
    arguments = parser.parse_args()
    if arguments.app:
        sys.exit(0 if crash_on_purpose(arguments.app, arguments.folder) else 1)
    found = stacks(arguments.folder)
    for file, text in found.items():
        print(f'::error::{pathlib.Path(program(file)).stem} has crashed; all threads: {file.name} in the logs of this job')
        print(*(crashed_thread(text) or [text]), sep='\n')
    if not found:
        print('nothing has crashed')


if __name__ == '__main__':
    main()
