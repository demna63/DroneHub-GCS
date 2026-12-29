"""python -m unittest discover engine/test/sitl"""
import pathlib
import subprocess
import sys
import tempfile
import unittest

from check_logs import findings
from run_link import App

# Stands for the engine. A sanitizer writes to the descriptor, past everything that the program itself does with stderr
PROGRAM = """#!{python}
import os
print('DRIVER {{"ready": "dh-engine"}}', flush=True)
input()
print('DRIVER {{"ok": true}}', flush=True)
os.write(2, b'==1==ERROR: LeakSanitizer: detected memory leaks\\n')
"""


class LogsTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.work = pathlib.Path(folder.name)

    def log(self, name, text):
        (self.work / name).mkdir()
        (self.work / name / 'app.log').write_text(text)

    def check(self):
        return subprocess.run([sys.executable, pathlib.Path(__file__).with_name('check_logs.py'), self.work], capture_output=True, text=True)

    def test_clean_logs(self):
        self.log('link-found', '')
        self.log('params-read', 'the port is closed\n')
        self.assertEqual(self.check().returncode, 0)

    def test_each_sanitizer(self):
        for number, line in enumerate(('==7==ERROR: AddressSanitizer: heap-use-after-free on address 0x1',
                                       '==7==ERROR: LeakSanitizer: detected memory leaks',
                                       'Params.cc:7:3: runtime error: signed integer overflow')):
            self.log(f'one-{number}', f'something else\n{line}\n')
            self.assertEqual([(log.parent.name, at, text) for log, at, text in findings(self.work / f'one-{number}')[1]], [(f'one-{number}', 2, line)])
        result = self.check()
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout.count('::error::'), 3)

    def test_nothing_to_check_is_a_failure(self):
        self.assertEqual(self.check().returncode, 1)

    def test_what_is_written_at_the_end_is_in_the_log_and_the_scenario_does_not_see_it(self):
        program = self.work / 'program'
        program.write_text(PROGRAM.format(python=sys.executable))
        program.chmod(0o755)
        work = self.work / 'link-found'
        work.mkdir()
        self.assertTrue(App(program, work).close())
        self.assertEqual(len(findings(self.work)[1]), 1)


if __name__ == '__main__':
    unittest.main()
