"""python3 -m unittest discover tools/sitl: what is kept of a core dump. CI also reads a real one (crash_stacks.py --try)"""
import pathlib
import subprocess
import tempfile
import unittest
from unittest import mock

import crash_stacks

GDB = f'''[New LWP 7]
#0  0x01 in not_this_one ()
{crash_stacks.CRASHED}
#0  0x02 in broken () from /lib/libx.so
#1  0x03 in main ()
rax            0x0                 0
{crash_stacks.OTHERS}
Thread 2 (LWP 8):
#0  0x04 in poll ()
'''


class CrashStacks(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = pathlib.Path(folder.name)
        self.core = self.folder / 'core.1700000000.42.!home!me!App-1.2'
        self.core.write_bytes(b'memory')

    def test_the_stack_stays_and_the_core_goes(self):
        with mock.patch('subprocess.run', return_value=mock.Mock(stdout=GDB)) as gdb:
            (file, text), = crash_stacks.stacks(self.folder).items()
        self.assertEqual(gdb.call_args.args[0][-2:], ['/home/me/App-1.2', str(self.core)])
        self.assertEqual([p.name for p in self.folder.iterdir()], [self.core.name + '.txt'])
        self.assertEqual(file.read_text(), text)
        self.assertEqual(crash_stacks.crashed_thread(text), ['#0  0x02 in broken () from /lib/libx.so', '#1  0x03 in main ()'])
        self.assertEqual(crash_stacks.stacks(self.folder), {})      # its own file is no core

    def test_a_core_that_cannot_be_read_is_told(self):
        with mock.patch('subprocess.run', side_effect=subprocess.TimeoutExpired('gdb', 240)):
            (_, text), = crash_stacks.stacks(self.folder).items()
        self.assertIn('no stack', text)


if __name__ == '__main__':
    unittest.main()
