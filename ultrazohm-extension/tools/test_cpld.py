"""CPLD diagnostics must run both checks and propagate failures."""
import importlib.util
from pathlib import Path
import sys
import unittest
from unittest.mock import Mock, patch

spec = importlib.util.spec_from_file_location('cpld_check', Path(__file__).resolve().parents[1] / 'cpld-check.py')
cpld_check = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cpld_check)


SPEC = 'ultrazohm-cpld-user>=0.6.0.dev0,<1'
DESCRIBE = '{"host_protocol": 1, "worker_protocol": 1, "application_version": "0.6.0", "session_lock_command": ["py"]}\n'


class CpldCheckTest(unittest.TestCase):
    def run_check(self, codes, describe=DESCRIBE):
        argv = ['check', '--uv', '/private runtime/uv', '--channel', 'prerelease', '--spec', SPEC]
        results = [Mock(returncode=code) for code in codes] + [Mock(returncode=0, stdout=describe)]
        with patch.object(sys, 'argv', argv), patch.object(cpld_check.subprocess, 'run', side_effect=results) as run:
            return cpld_check.main(), [call.args[0] for call in run.call_args_list]

    def test_checks_run_in_order_and_report_either_failure(self):
        for codes in [(0, 0), (7, 0), (0, 8), (7, 8)]:
            with self.subTest(codes=codes):
                code, commands = self.run_check(codes)
                self.assertEqual(code, codes[0] or codes[1])
                self.assertEqual(commands[0][-1], 'doctor')
                self.assertEqual(commands[1][-2:], ['programmer_gui', '--check'])
                self.assertEqual(commands[2][-2:], ['programmer_web', '--describe'])
                for command in commands:
                    self.assertEqual(command[0], '/private runtime/uv')
                    self.assertIn('allow', command)
                    self.assertEqual(command[command.index('--from') + 1], SPEC)

    def test_unsupported_protocol_or_missing_describe_fails(self):
        for describe in ['{"host_protocol": 2, "worker_protocol": 1}\n', 'usage: unknown command\n', '']:
            with self.subTest(describe=describe):
                code, _ = self.run_check((0, 0), describe)
                self.assertNotEqual(code, 0)


if __name__ == '__main__':
    unittest.main()
