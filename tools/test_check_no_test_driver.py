#!/usr/bin/env python3
"""check-no-test-driver.sh with a .zip, with unzip and without it: the bash of the Windows runners has only 7z (#206).

    python3 tools/test_check_no_test_driver.py      (needs unzip and 7z)
"""
import os
import pathlib
import shutil
import subprocess
import tempfile
import unittest
import zipfile

SCRIPT = pathlib.Path(__file__).resolve().parent / 'check-no-test-driver.sh'
MARKER = b'DRONEHUB_TEST_DRIVER_BUILD'
APP = 'DroneHubGCS-1.4.4-win64/bin/DroneHubGCS.exe'
TOOLS = ('bash', 'mktemp', 'rm', 'mkdir', 'find', 'grep')      # what the script needs besides something that opens a .zip


class Zip(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = pathlib.Path(folder.name)
        self.zip = self.folder / 'DroneHubGCS-1.4.4-win64.zip'

    def pack(self, name, content):
        with zipfile.ZipFile(self.zip, 'w', zipfile.ZIP_DEFLATED) as file:
            file.writestr(name, content)

    def check(self, *openers):
        """The script, on a computer that has only these programs to open a .zip"""
        path = self.folder / '-'.join(('path', *openers))
        path.mkdir()
        for tool in (*TOOLS, *openers):
            found = shutil.which(tool)
            self.assertIsNotNone(found, f'this test needs {tool}')
            (path / tool).symlink_to(found)
        return subprocess.run([path / 'bash', SCRIPT, self.zip], env={**os.environ, 'PATH': str(path)}, capture_output=True, text=True)

    def test_an_app_without_the_driver_passes(self):
        self.pack(APP, bytes(3 << 20))
        for opener in ('unzip', '7z'):
            with self.subTest(opener):
                result = self.check(opener)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn('no test driver (1 app file(s) checked)', result.stdout)

    def test_an_app_with_the_driver_is_refused(self):
        self.pack(APP, bytes(2 << 20) + MARKER + bytes(1 << 20))
        for opener in ('unzip', '7z'):
            with self.subTest(opener):
                result = self.check(opener)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('has the test driver', result.stderr)

    def test_no_app_inside_is_an_error(self):
        self.pack('DroneHubGCS-1.4.4-win64/readme.txt', b'nothing')
        for opener in ('unzip', '7z'):
            with self.subTest(opener):
                result = self.check(opener)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('no app found inside', result.stderr)

    def test_a_zip_that_cannot_be_opened_is_an_error(self):
        self.zip.write_bytes(b'not a zip')
        for openers in (('unzip',), ('7z',), ()):
            with self.subTest(openers):
                result = self.check(*openers)
                self.assertNotEqual(result.returncode, 0)
                self.assertNotIn('no test driver (', result.stdout)


if __name__ == '__main__':
    unittest.main()
