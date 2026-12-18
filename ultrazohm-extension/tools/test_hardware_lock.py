"""The extension's hardware lock helper must match uz_cpld's lock contract."""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPT = Path(__file__).resolve().parents[1] / 'hardware-lock.py'
spec = importlib.util.spec_from_file_location('hardware_lock', SCRIPT)
hardware_lock = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hardware_lock)


class HardwareLockTest(unittest.TestCase):
    def test_path_follows_uz_cpld_user_data_directory_and_ignores_tmp(self):
        with tempfile.TemporaryDirectory() as temp:
            with patch.dict(os.environ, {'UZ_CPLD_DATA_DIR': temp, 'TMPDIR': '/elsewhere', 'TEMP': '/elsewhere'}):
                self.assertEqual(hardware_lock.lock_path(), Path(temp).resolve() / 'locks' / 'uz-hardware.lock')
        if sys.platform != 'win32':
            with patch.dict(os.environ, {'XDG_DATA_HOME': '/data'}, clear=False):
                os.environ.pop('UZ_CPLD_DATA_DIR', None)
                self.assertEqual(hardware_lock.lock_path(), Path('/data/uz_cpld/locks/uz-hardware.lock'))

    def test_second_holder_is_refused_until_the_first_closes_stdin(self):
        with tempfile.TemporaryDirectory() as temp:
            env = dict(os.environ, UZ_CPLD_DATA_DIR=temp)
            first = subprocess.Popen([sys.executable, '-I', '-B', str(SCRIPT)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=env)
            try:
                self.assertEqual(json.loads(first.stdout.readline()), {'locked': True})
                second = subprocess.run([sys.executable, '-I', '-B', str(SCRIPT)], input='', capture_output=True, text=True, env=env, timeout=30)
                self.assertEqual(second.returncode, 3)
                self.assertFalse(json.loads(second.stdout)['locked'])
                first.stdin.close()
                self.assertEqual(first.wait(10), 0)
                third = subprocess.run([sys.executable, '-I', '-B', str(SCRIPT)], input='', capture_output=True, text=True, env=env, timeout=30)
                self.assertEqual((third.returncode, json.loads(third.stdout)), (0, {'locked': True}))
            finally:
                if first.poll() is None:
                    first.kill()
                first.wait(10)
                first.stdout.close()


if __name__ == '__main__':
    unittest.main()
