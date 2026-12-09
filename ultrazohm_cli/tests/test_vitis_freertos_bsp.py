"""Run vitis_patch_UltraZohm_freertos_bsp.tcl against a fake Vitis platform."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

import fake_vitis_platform as fake

SCRIPTS = Path(__file__).resolve().parents[2] / "tcl_scripts"
HELPER = SCRIPTS / "vitis_patch_UltraZohm_freertos_bsp.tcl"
# "app build" writes the makefile and the ELF. $::silent_failures makes that
# many builds return without an ELF (the BSP failure that Vitis only prints).
# $::compiler_error makes every build return without one and make fail: "app
# build" of XSCT 2022.2 raises no error for a compiler error either.
# "exec" stands for make, the only program that the helper runs.
# $::make_missing makes it fail like a make that is not on PATH.
APP_STUB = """
set silent_failures 0
set compiler_error 0
set make_missing 0
set makefile "all: -Lexport/sw/FreeRTOS_domain/bsplib/lib"
set build_config debug
proc app {args} {
    puts "CALL app $args"
    if {[lindex $args 0] eq "list"} {
        return "====\\n NAME   DOMAIN   PLATFORM\\n====\\n Baremetal  d  p\\n FreeRTOS  d  p\\n"
    }
    if {[lindex $args 0] eq "config"} {return $::build_config}
    set name [lindex $args 2]
    set folder [file join $::workspace $name [string totitle $::build_config]]
    fake_write [file join $folder makefile] $::makefile
    if {$::compiler_error} {return}
    if {$::silent_failures > 0} {incr ::silent_failures -1; return}
    fake_write [file join $folder $name.elf] fresh
}
proc exec {args} {
    puts "CALL exec $args"
    if {$::make_missing} {
        error "couldn't execute make: no such file or directory" "" {POSIX ENOENT {}}
    }
    if {$::compiler_error} {
        set output "main.c:1:1: error: unknown type name 'x'\\nmake: *** \\[main.o\\] Error 1"
        error $output "" {CHILDSTATUS 1 2}
    }
    set folder [lindex $args 2]
    fake_write [file join $folder [file tail [file dirname $folder]].elf] made
    return "Finished building target"
}
"""


@unittest.skipUnless(shutil.which("tclsh"), "Tcl interpreter required")
class FreertosBspTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.workspace = self.root / "workspace"
        self.header = self.workspace / fake.FREERTOS_SRC / "FreeRTOSConfig.h"
        fake.write_bsp_sources(self.workspace)

    def tcl(self, script):
        harness = self.root / "test.tcl"
        harness.write_text(
            f"set workspace {{{self.workspace.as_posix()}}}\n"
            f"{fake.STUBS}{APP_STUB}source {{{HELPER.as_posix()}}}\n{script}\n"
        )
        return subprocess.run(
            ["tclsh", str(harness)], capture_output=True, text=True, timeout=10
        )

    def passes(self, script):
        result = self.tcl(script)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout

    def fails(self, script):
        result = self.tcl(script)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        return result

    def assert_patched_once(self):
        text = self.header.read_text()
        self.assertEqual(text.count("portMEMORY_BARRIER()"), 1)
        self.assertEqual(text.count(fake.MARKER), 1)
        self.assertLess(text.index(fake.MARKER), text.index(fake.ASSERT))

    def test_patch_inserts_the_block_once(self):
        output = self.passes(
            "uz_vitis_patch_freertos_bsp $workspace\n"
            "uz_vitis_patch_freertos_bsp $workspace"
        )
        self.assertEqual(output.count("inserted portMEMORY_BARRIER"), 2)
        self.assertEqual(output.count("already present"), 2)
        self.assert_patched_once()
        include = self.workspace / fake.BSP / "include/FreeRTOSConfig.h"
        self.assertEqual(include.read_text(), self.header.read_text())

    def test_patch_replaces_the_define_of_older_scripts(self):
        fake.write_bsp_sources(self.workspace, fake.OLD_DEFINE + fake.CONFIG_H)
        output = self.passes("uz_vitis_patch_freertos_bsp $workspace")
        self.assertEqual(output.count("inserted portMEMORY_BARRIER"), 2)
        self.assert_patched_once()

    def test_patch_stops_if_the_header_has_changed(self):
        fake.write_bsp_sources(self.workspace, "#define configUSE_TIMERS 1\n")
        self.assertIn(
            "'#define configASSERT' not found",
            self.fails("uz_vitis_patch_freertos_bsp $workspace").stderr,
        )

    def test_bsp_regenerate_is_repeated_until_the_sources_are_complete(self):
        output = self.passes(
            "set failed_regenerates 1\n"
            "uz_vitis_bsp_regenerate $workspace FreeRTOS_domain 2 0"
        )
        self.assertIn("(attempt 1 of 2): the generated sources are incomplete", output)
        self.assertEqual(output.count("CALL bsp regenerate"), 2)
        self.assertTrue(self.header.is_file())

    def test_bsp_regenerate_only_warns_after_the_last_attempt(self):
        output = self.passes(
            "set failed_regenerates 2\n"
            "uz_vitis_bsp_regenerate $workspace FreeRTOS_domain 2 0"
        )
        self.assertIn("(attempt 2 of 2): the generated sources are incomplete", output)
        self.assertFalse(self.header.exists())

    def test_platform_is_built_with_the_barrier(self):
        output = self.passes("uz_vitis_generate_platform $workspace 1 0")
        self.assertEqual(output.count("CALL platform generate"), 1)
        self.assertNotIn("CALL bsp regenerate", output)
        self.assertIn("are built with portMEMORY_BARRIER", output)
        self.assert_patched_once()

    def test_platform_build_regenerates_missing_sources(self):
        self.header.unlink()
        output = self.passes("uz_vitis_generate_platform $workspace 2 0")
        self.assertIn("(attempt 1 of 2): Error (UltraZohm): portMEMORY_BARRIER", output)
        self.assertLess(
            output.index("CALL bsp regenerate"), output.index("CALL platform generate")
        )
        self.assertEqual(output.count("CALL platform generate"), 1)
        self.assert_patched_once()

    def test_platform_build_is_repeated_until_the_kernel_has_the_barrier(self):
        # Vitis generated the sources during the build, after the patch.
        output = self.passes(
            "set unpatched_builds 1\nuz_vitis_generate_platform $workspace 2 0"
        )
        self.assertIn("attempt 1 of 2", output)
        self.assertLess(
            output.index("CALL platform clean"), output.index("CALL bsp regenerate")
        )
        self.assertEqual(output.count("CALL platform generate"), 2)
        self.assertIn("are built with portMEMORY_BARRIER", output)

    def test_platform_build_stops_if_the_kernel_never_gets_the_barrier(self):
        result = self.fails(
            "set unpatched_builds 2\nuz_vitis_generate_platform $workspace 2 0"
        )
        for name in ("bspinclude/include/FreeRTOSConfig.h", "bsplib/lib/libfreertos.a"):
            self.assertIn(
                f"built without the portMEMORY_BARRIER patch: "
                f"{(self.workspace / fake.EXPORT / name).as_posix()}",
                result.stderr,
            )
        self.assertIn("uz_vitis_generate_platform [getws]", result.stderr)
        self.assertEqual(result.stdout.count("CALL platform generate"), 2)

    def test_check_stops_if_the_platform_is_not_exported(self):
        result = self.fails("uz_vitis_verify_freertos_bsp $workspace")
        self.assertEqual(result.stderr.count("missing: "), 2)

    def test_applications_are_built_once(self):
        stale = self.workspace / "FreeRTOS/Debug/FreeRTOS.elf"
        stale.parent.mkdir(parents=True)
        stale.write_text("stale")
        output = self.passes("uz_vitis_build_apps $workspace")
        for name in ("Baremetal", "FreeRTOS"):
            self.assertEqual(output.count(f"CALL app build -name {name}"), 1)
        self.assertNotIn("CALL platform", output)
        self.assertEqual(stale.read_text(), "fresh")

    def test_application_of_another_build_configuration(self):
        output = self.passes(
            "set build_config release\nuz_vitis_build_apps $workspace FreeRTOS"
        )
        self.assertEqual(output.count("CALL app build"), 1)
        self.assertTrue((self.workspace / "FreeRTOS/Release/FreeRTOS.elf").is_file())

    def test_build_without_elf_is_repeated_with_a_new_platform(self):
        output = self.passes(
            "set silent_failures 1\nuz_vitis_build_apps $workspace FreeRTOS 2 0"
        )
        self.assertIn("produced no ELF (attempt 1 of 2)", output)
        # The BSP has no barrier yet: the platform build fixes that, not make.
        self.assertNotIn("CALL exec", output)
        first, second = (
            index
            for index, line in enumerate(output.splitlines())
            if line == "CALL app build -name FreeRTOS"
        )
        generate = output.splitlines().index("CALL platform generate")
        self.assertTrue(first < generate < second)
        self.assert_patched_once()

    def test_build_without_elf_stops_after_the_last_attempt(self):
        result = self.fails(
            "set silent_failures 2\nuz_vitis_build_apps $workspace FreeRTOS 2 0"
        )
        self.assertIn("FreeRTOS was not built (2 attempts)", result.stderr)
        self.assertFalse((self.workspace / "FreeRTOS/Debug/FreeRTOS.elf").exists())

    def test_compiler_error_is_reported_at_once(self):
        result = self.fails(
            "uz_vitis_generate_platform $workspace 1 0\n"
            "set compiler_error 1\nuz_vitis_build_apps $workspace FreeRTOS 2 0"
        )
        self.assertIn("unknown type name", result.stdout)
        self.assertIn("FreeRTOS does not compile or link", result.stderr)
        self.assertEqual(result.stdout.count("CALL app build"), 1)
        self.assertEqual(result.stdout.count("CALL exec make"), 1)
        self.assertEqual(result.stdout.count("CALL platform generate"), 1)

    def test_missing_make_is_not_reported_as_a_compiler_error(self):
        result = self.fails(
            "uz_vitis_generate_platform $workspace 1 0\n"
            "set compiler_error 1\nset make_missing 1\n"
            "uz_vitis_build_apps $workspace FreeRTOS 2 0"
        )
        self.assertIn("make did not run", result.stdout)
        self.assertNotIn("does not compile or link", result.stderr)
        self.assertIn("FreeRTOS was not built (2 attempts)", result.stderr)

    def test_makefile_without_the_bsp_libraries_is_not_run(self):
        # An "app build" that builds nothing can leave such a makefile.
        result = self.fails(
            "uz_vitis_generate_platform $workspace 1 0\n"
            'set makefile "all:"\nset compiler_error 1\n'
            "uz_vitis_build_apps $workspace FreeRTOS 2 0"
        )
        self.assertNotIn("CALL exec", result.stdout)
        self.assertIn("FreeRTOS was not built (2 attempts)", result.stderr)

    def test_failed_bsp_build_is_not_reported_as_a_compiler_error(self):
        # A failed BSP build leaves the export of its domain without libraries,
        # make then fails on the missing BSP headers.
        domain = self.workspace / Path(fake.EXPORT).with_name("Baremetal_domain")
        domain.mkdir(parents=True)
        (domain / "system.mss").touch()
        result = self.fails(
            "uz_vitis_generate_platform $workspace 1 0\n"
            "set compiler_error 1\nuz_vitis_build_apps $workspace Baremetal 2 0"
        )
        self.assertNotIn("CALL exec", result.stdout)
        self.assertIn("Baremetal was not built (2 attempts)", result.stderr)

    def test_elf_of_make_is_replaced_by_a_build_with_a_new_platform(self):
        # The application compiles, so "app build" failed on the platform.
        output = self.passes(
            "uz_vitis_generate_platform $workspace 1 0\n"
            "set silent_failures 1\nuz_vitis_build_apps $workspace FreeRTOS 2 0"
        )
        calls = [
            line.split()[1:3]
            for line in output.splitlines()
            if line.startswith(("CALL app build", "CALL exec", "CALL platform gen"))
        ]
        self.assertEqual(
            calls,
            [
                ["platform", "generate"],
                ["app", "build"],
                ["exec", "make"],
                ["platform", "generate"],
                ["app", "build"],
            ],
        )
        elf = self.workspace / "FreeRTOS/Debug/FreeRTOS.elf"
        self.assertEqual(elf.read_text(), "fresh")

    def write_elf(self, *sections):
        elf = self.workspace / "FreeRTOS/Debug/FreeRTOS.elf"
        elf.parent.mkdir(parents=True, exist_ok=True)
        elf.write_bytes(b"\x7fELF" + "\0".join(sections).encode() + b"\0")
        return elf

    def launch_check(self, *sections, override=None):
        elf = self.write_elf(*sections)
        if override:
            (self.workspace / override).touch()
        return self.tcl(f"uz_vitis_check_freertos_elf $workspace {{{elf.as_posix()}}}")

    def test_launch_accepts_a_kernel_with_the_barrier(self):
        result = self.launch_check(".text", fake.MARKER, ".comment")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("is built with portMEMORY_BARRIER", result.stdout)

    def test_launch_stops_without_the_barrier(self):
        result = self.launch_check(".text", ".comment")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("The UltraZohm was not programmed", result.stderr)
        self.assertIn("uz_vitis_build_apps [getws] FreeRTOS", result.stderr)
        self.assertIn("uz_start_without_memory_barrier.txt", result.stderr)

    def test_launch_only_warns_if_the_override_file_exists(self):
        for name in (
            "uz_start_without_memory_barrier.txt",
            "uz_start_without_memory_barrier.txt.txt",
            "uz_start_without_memory_barrier",
        ):
            result = self.launch_check(".text", override=name)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("starting anyway", result.stdout)
            (self.workspace / name).unlink()

    def test_launch_stops_if_the_elf_is_missing(self):
        result = self.fails("uz_vitis_check_freertos_elf $workspace missing.elf")
        self.assertIn("missing.elf not found", result.stderr)

    def launch_script(self, *sections):
        self.write_elf(*sections)
        harness = self.root / "launch.tcl"
        harness.write_text(
            "set ::env(XILINX_VITIS) /fake/vitis\n"
            "set UZ_PROGRAMMING_MODE RUN\n"
            f"proc getws {{}} {{return {{{self.workspace.as_posix()}}}}}\n"
            'proc connect {args} {puts "CALL connect"; error "end of the test"}\n'
            f"source {{{(SCRIPTS / 'vitis_debug_run_UltraZohm.tcl').as_posix()}}}\n"
        )
        return subprocess.run(
            ["tclsh", str(harness)], capture_output=True, text=True, timeout=10
        )

    def test_launch_script_checks_the_kernel_before_it_connects(self):
        result = self.launch_script(".text", ".comment")
        self.assertIn("The UltraZohm was not programmed", result.stderr)
        self.assertNotIn("CALL connect", result.stdout)
        result = self.launch_script(".text", fake.MARKER)
        self.assertIn("end of the test", result.stderr)
        self.assertLess(
            result.stdout.index("is built with portMEMORY_BARRIER"),
            result.stdout.index("CALL connect"),
        )
