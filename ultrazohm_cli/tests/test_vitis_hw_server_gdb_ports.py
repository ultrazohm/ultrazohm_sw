"""Run the hw_server check of vitis_debug_run_UltraZohm.tcl against a fake netstat."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

import fake_vitis_platform as fake

SCRIPT = (
    Path(__file__).resolve().parents[2] / "tcl_scripts/vitis_debug_run_UltraZohm.tcl"
)
IDE = "tcfchan#0 tcp:127.0.0.1:3121"
TCF_PORT = "  TCP    127.0.0.1:3121    0.0.0.0:0    ABHOEREN    500\n"
GDB_PORT = "  TCP    0.0.0.0:3000    0.0.0.0:0    ABHOEREN    500\n"
OTHER_PROGRAM = "  TCP    0.0.0.0:3000    0.0.0.0:0    ABHOEREN    700\n"


@unittest.skipUnless(shutil.which("tclsh"), "Tcl interpreter required")
class HwServerGdbPortsTest(unittest.TestCase):
    def launch(self, connections, netstat, platform="windows"):
        """Run the launch script up to its connect and return the programs it runs."""
        with tempfile.TemporaryDirectory() as folder:
            elf = Path(folder, "FreeRTOS/Debug/FreeRTOS.elf")
            elf.parent.mkdir(parents=True)
            elf.write_bytes(b"\x7fELF" + fake.MARKER.encode() + b"\0")
            harness = Path(folder, "launch.tcl")
            harness.write_text(
                f"""
set ::env(XILINX_VITIS) /fake/vitis
set ::tcl_platform(platform) {platform}
set UZ_PROGRAMMING_MODE RUN
proc getws {{}} {{return {{{Path(folder).as_posix()}}}}}
proc after {{args}} {{}}
proc connect {{option args}} {{
    if {{$option eq "-list"}} {{return {{{connections}}}}}
    error "end of the test"
}}
proc exec {{program args}} {{
    if {{$program eq "netstat"}} {{{netstat}}}
    puts "CALL $program $args"
}}
source {{{SCRIPT.as_posix()}}}
"""
            )
            result = subprocess.run(
                ["tclsh", str(harness)], capture_output=True, text=True, timeout=10
            )
        self.assertIn("end of the test", result.stderr, result.stdout)
        self.output = result.stdout
        return [x[5:] for x in result.stdout.splitlines() if x.startswith("CALL ")]

    def test_replaces_the_server_of_the_ide(self):
        self.assertEqual(
            self.launch(IDE, f"return {{{GDB_PORT}{TCF_PORT}}}"),
            [
                "taskkill /F /PID 500",
                "hw_server -d -I10 -p0 -s tcp:127.0.0.1:3121 <NUL >NUL 2>NUL",
            ],
        )

    def test_keeps_other_servers(self):
        for name, connections, sockets, platform in (
            ("CLI flash", "", GDB_PORT + TCF_PORT, "windows"),
            ("no GDB ports", IDE, OTHER_PROGRAM + TCF_PORT, "windows"),
            ("Linux", IDE, GDB_PORT + TCF_PORT, "unix"),
        ):
            with self.subTest(name):
                calls = self.launch(connections, f"return {{{sockets}}}", platform)
                self.assertEqual(calls, [])

    def test_warns_and_connects_if_the_check_fails(self):
        self.assertEqual(self.launch(IDE, "error {no netstat}"), [])
        self.assertIn("ports of hw_server may be open: no netstat", self.output)


if __name__ == "__main__":
    unittest.main()
