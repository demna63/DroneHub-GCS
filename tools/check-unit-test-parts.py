#!/usr/bin/env python3
"""A Qt test that takes too long for one run in CI (sitl.yml stops each run after 300 s) is run in parts: tools/unit-test-parts.json
names the functions of each part. This checks that every test function of the class is in exactly one part, so that a new one
cannot be left out without anybody noticing, and that no part names a function that is not there.

  check-unit-test-parts.py                 checks all of them
  check-unit-test-parts.py --list <Test>   one line for each part: its functions with spaces between them (for sitl.yml)
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PARTS = ROOT / 'tools' / 'unit-test-parts.json'
NOT_TESTS = {'init', 'cleanup', 'initTestCase', 'cleanupTestCase'}


def functions_of(header):
    """The test functions of the class in this header: its private slots, without the ones of Qt and without the data of others"""
    text = re.sub(r'//[^\n]*|/\*.*?\*/', '', header, flags=re.S)
    names = []
    for slots in re.findall(r'private\s+slots\s*:(.*?)(?=\b(?:public|protected|private|signals)\b[^;{}]*:|\};)', text, flags=re.S):
        names += re.findall(r'\bvoid\s+(\w+)\s*\(\s*\)', slots)
    return [name for name in names if name not in NOT_TESTS and not name.endswith('_data')]


def problems_of(test, parts, header):
    there = functions_of(header)
    problems = []
    if not there:
        problems.append(f'{test}: no test function was found in its header')
    named = [name for part in parts for name in part]
    for name in there:
        count = named.count(name)
        if count != 1:
            problems.append(f'{test}: {name} is in {count} parts, and has to be in one')
    for name in sorted(set(named) - set(there)):
        problems.append(f'{test}: {name} is in a part, and the class has no such test function')
    for number, part in enumerate(parts, 1):
        if not part:
            problems.append(f'{test}: part {number} is empty')
    return problems


def header_of(test):
    found = sorted((ROOT / 'custom' / 'test').rglob(f'{test}.h'))
    return found[0] if len(found) == 1 else None


def main(arguments):
    parts = json.loads(PARTS.read_text(encoding='utf-8'))
    if arguments[:1] == ['--list']:
        for part in parts[arguments[1]]:
            print(' '.join(part))
        return 0
    problems = []
    for test, its in parts.items():
        header = header_of(test)
        if header is None:
            problems.append(f'{test}: not exactly one {test}.h under custom/test')
            continue
        problems += problems_of(test, its, header.read_text(encoding='utf-8'))
    for problem in problems:
        print(f'check-unit-test-parts: {problem}', file=sys.stderr)
    if not problems:
        print(f'check-unit-test-parts: OK ({", ".join(f"{test}: {len(its)} parts" for test, its in parts.items())})')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
