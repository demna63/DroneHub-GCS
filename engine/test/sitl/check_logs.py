#!/usr/bin/env python3
"""check_logs.py <work>: fails when a sanitizer has written into an app.log below <work>, also when the scenario itself
has passed: what is found when the program ends says nothing on its link. No app.log at all is a failure too."""
import pathlib
import sys

MARKS = ('AddressSanitizer', 'LeakSanitizer', 'UndefinedBehaviorSanitizer', 'runtime error:')


def findings(work):
    """(the logs, the lines of a sanitizer as (file, number, text))"""
    logs = sorted(pathlib.Path(work).rglob('app.log'))
    return logs, [(log, number, line) for log in logs
                  for number, line in enumerate(log.read_text(errors='replace').splitlines(), 1) if any(mark in line for mark in MARKS)]


def main():
    logs, found = findings(sys.argv[1])
    for log, number, line in found:
        print(f'::error::{log}:{number}: {line}')
    for log in dict.fromkeys(log for log, _, _ in found):
        print(f'== {log}\n{log.read_text(errors="replace")[:10000]}')
    if not logs:
        print(f'::error::no app.log below {sys.argv[1]}: nothing was checked')
    print(f'{len(logs)} logs, {len(found)} lines of a sanitizer')
    sys.exit(1 if found or not logs else 0)


if __name__ == '__main__':
    main()
