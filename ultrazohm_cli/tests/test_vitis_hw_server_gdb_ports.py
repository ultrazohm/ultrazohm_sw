"""Run the hw_server check of vitis_debug_run_UltraZohm.tcl against a fake netstat."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

import fake_vitis_platform as fake

SCRIPTS = Path(__file__).resolve().parents[2] / "tcl_scripts"
SERVER = 500
# "exec" stands for the four programs that the check runs. taskkill and
# hw_server change the socket table that netstat prints. OWN is the process ID
# of the Tcl interpreter. $::start_fails makes hw_server start no server.
EXEC_STUB = """
set start_fails 0
proc exec {args} {
    puts "CALL $args"
    switch -- [lindex $args 0] {
        netstat { return [join $::sockets \\n] }
        tasklist {
            regexp {PID eq (\\d+)} [lindex $args 2] -> pid
            return "\\"[dict get $::programs $pid]\\",\\"$pid\\",\\"Console\\",\\"1\\",\\"5.000 K\\""
        }
        taskkill {
            set kept {}
            foreach socket $::sockets {
                if {[lindex $socket end] != [lindex $args 3]} { lappend kept $socket }
            }
            set ::sockets $kept
        }
        hw_server {
            if {!$::start_fails} { lappend ::sockets "  TCP    127.0.0.1:3121    0.0.0.0:0    LISTENING    900" }
        }
        default { error "unexpected program [lindex $args 0]" }
    }
}
"""
GDB_PORTS = [
    f"  TCP    0.0.0.0:{port}    0.0.0.0:0    LISTENING    {SERVER}"
    for port in (3000, 3001, 3002, 3003)
]
TCF_PORT = [f"  TCP    127.0.0.1:3121    0.0.0.0:0    LISTENING    {SERVER}"]
# One line of the server and one of the client, as netstat prints a local connection.
OWN_CLIENT = [
    f"  TCP    127.0.0.1:3121    127.0.0.1:50001    HERGESTELLT    {SERVER}",
    "  TCP    127.0.0.1:50001    127.0.0.1:3121    HERGESTELLT    OWN",
]
VIVADO_CLIENT = [
    f"  TCP    127.0.0.1:3121    127.0.0.1:50002    ESTABLISHED    {SERVER}",
    "  TCP    127.0.0.1:50002    127.0.0.1:3121    ESTABLISHED    700",
]
REMOTE_CLIENT = [f"  TCP    10.0.0.5:3121    10.0.0.7:50003    ESTABLISHED    {SERVER}"]
CLOSED_CONNECTION = ["  TCP    127.0.0.1:3121    127.0.0.1:50004    WARTEND    0"]
UNRELATED = ["  TCP    0.0.0.0:445    0.0.0.0:0    LISTENING    4"]
PROGRAMS = {SERVER: "hw_server.exe", 700: "vivado.exe"}


@unittest.skipUnless(shutil.which("tclsh"), "Tcl interpreter required")
class HwServerGdbPortsTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.workspace = self.root / "workspace"
        elf = self.workspace / "FreeRTOS/Debug/FreeRTOS.elf"
        elf.parent.mkdir(parents=True)
        elf.write_bytes(b"\x7fELF.text\0" + fake.MARKER.encode() + b"\0")

    def launch(self, sockets, programs=PROGRAMS, platform="windows", setup=""):
        """Run the launch script up to its connect and return the process result."""
        harness = self.root / "launch.tcl"
        table = " ".join(f"{{{line}}}" for line in sockets)
        names = " ".join(f"{pid} {name}" for pid, name in programs.items())
        harness.write_text(
            "set ::env(XILINX_VITIS) /fake/vitis\n"
            "unset -nocomplain ::env(UZ_KEEP_GDB_PORTS)\n"
            "set UZ_PROGRAMMING_MODE RUN\n"
            f"set ::tcl_platform(platform) {platform}\n"
            f"set sockets [string map [list OWN [pid]] {{{table}}}]\n"
            f"set programs {{{names}}}\n"
            # The waits of the check need no real time.
            "proc after {args} {}\n"
            f"{EXEC_STUB}{setup}\n"
            f"proc getws {{}} {{return {{{self.workspace.as_posix()}}}}}\n"
            'proc connect {args} {puts "CALL connect"; error "end of the test"}\n'
            f"source {{{(SCRIPTS / 'vitis_debug_run_UltraZohm.tcl').as_posix()}}}\n"
        )
        result = subprocess.run(
            ["tclsh", str(harness)], capture_output=True, text=True, timeout=20
        )
        self.assertIn("end of the test", result.stderr, result.stdout)
        return result

    def calls(self, result, program):
        return [
            line
            for line in result.stdout.splitlines()
            if line.startswith(f"CALL {program}")
        ]

    def assert_server_kept(self, result):
        self.assertEqual(self.calls(result, "taskkill"), [])
        self.assertEqual(self.calls(result, "hw_server"), [])

    def test_starts_a_server_without_gdb_ports_if_none_runs(self):
        result = self.launch(UNRELATED)
        self.assertEqual(self.calls(result, "taskkill"), [])
        self.assertEqual(
            self.calls(result, "hw_server"),
            ["CALL hw_server -d -I10 -p0 -s tcp:127.0.0.1:3121 <NUL >NUL 2>NUL"],
        )
        self.assertIn("INFO: Started hw_server without GDB ports.", result.stdout)
        self.assertLess(
            result.stdout.index("CALL hw_server"), result.stdout.index("CALL connect")
        )

    def test_keeps_a_server_without_gdb_ports(self):
        result = self.launch(TCF_PORT + VIVADO_CLIENT + UNRELATED)
        self.assert_server_kept(result)
        self.assertIn("INFO: hw_server has no GDB ports.", result.stdout)

    def test_replaces_a_server_with_gdb_ports_that_only_this_launch_uses(self):
        result = self.launch(GDB_PORTS + TCF_PORT + OWN_CLIENT + CLOSED_CONNECTION)
        self.assertEqual(
            self.calls(result, "taskkill"), [f"CALL taskkill /F /PID {SERVER}"]
        )
        self.assertLess(
            result.stdout.index("CALL taskkill"), result.stdout.index("CALL hw_server")
        )
        self.assertIn("INFO: Started hw_server without GDB ports.", result.stdout)
        self.assertNotIn("WARNING", result.stdout)

    def test_keeps_a_server_with_gdb_ports_that_another_program_uses(self):
        result = self.launch(GDB_PORTS + TCF_PORT + OWN_CLIENT + VIVADO_CLIENT)
        self.assert_server_kept(result)
        self.assertIn(
            "WARNING: hw_server keeps its GDB ports. It is in use by: vivado.exe.",
            result.stdout,
        )

    def test_keeps_a_server_with_gdb_ports_that_another_pc_uses(self):
        result = self.launch(GDB_PORTS + TCF_PORT + REMOTE_CLIENT)
        self.assert_server_kept(result)
        self.assertIn("It is in use by: 10.0.0.7.", result.stdout)

    def test_does_not_end_a_program_that_is_not_hw_server(self):
        result = self.launch(GDB_PORTS + TCF_PORT, programs={SERVER: "other.exe"})
        self.assert_server_kept(result)
        self.assertIn(
            "WARNING: The program on port 3121 is not hw_server", result.stdout
        )

    def test_warns_and_connects_if_the_new_server_does_not_start(self):
        result = self.launch(GDB_PORTS + TCF_PORT, setup="set start_fails 1")
        self.assertEqual(len(self.calls(result, "taskkill")), 1)
        self.assertIn(
            "WARNING: The GDB ports of hw_server may be open (hw_server -p0 did not start).",
            result.stdout,
        )
        self.assertIn("CALL connect", result.stdout)

    def test_does_nothing_if_uz_keep_gdb_ports_is_set(self):
        result = self.launch(
            GDB_PORTS + TCF_PORT, setup="set ::env(UZ_KEEP_GDB_PORTS) 1"
        )
        self.assertEqual(self.calls(result, "netstat"), [])
        self.assert_server_kept(result)
        self.assertIn("INFO: UZ_KEEP_GDB_PORTS is set", result.stdout)

    def test_only_warns_on_linux(self):
        result = self.launch(GDB_PORTS + TCF_PORT, platform="unix")
        self.assertEqual(self.calls(result, "netstat"), [])
        self.assert_server_kept(result)
        self.assertIn("on Windows only", result.stdout)


if __name__ == "__main__":
    unittest.main()
