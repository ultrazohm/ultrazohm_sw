"""Execute the real Tcl entry point with stubbed Vitis commands."""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import fake_vitis_platform as fake

ROOT = Path(__file__).resolve().parents[2]


@unittest.skipUnless(shutil.which("tclsh"), "Tcl interpreter required")
class HeadlessBuildTest(unittest.TestCase):
    def run_build(
        self, action, config="Debug", fail=False, completion=None, exported=True
    ):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            scripts = repo / "tcl_scripts"
            scripts.mkdir()
            for name in (
                "vitis_headless.tcl",
                "vitis_incremental.tcl",
                "vitis_patch_UltraZohm_freertos_bsp.tcl",
            ):
                shutil.copy(ROOT / "tcl_scripts" / name, scripts)
            for name in ("UltraZohm", "Baremetal", "FreeRTOS"):
                folder = repo / "vitis/workspace" / name / "Debug"
                folder.mkdir(parents=True)
                (folder / f"{name}.elf").touch()
            fake.write_fixtures(repo / "fixtures")
            fake.write_bsp_sources(repo / "vitis/workspace")
            if exported:
                platform = repo / "vitis/workspace/UltraZohm/export/UltraZohm"
                platform.mkdir(parents=True)
                (platform / "UltraZohm.xpfm").touch()
            harness = scripts / "test.tcl"
            harness.write_text(
                """set ::env(XILINX_VITIS) /fake/vitis
set fixtures [file join [file dirname [info script]] .. fixtures]
proc setws {args} {}
"""
                + fake.STUBS
                + """
proc app {args} {
    puts "CALL app $args"
    if {[lindex $args 0] eq "config"} {
        set name [lindex $args 2]
        if {[llength $args] == 5} {set ::config($name) [lindex $args 4]}
        if {![info exists ::config($name)]} {return $::initial_config}
        return $::config($name)
    }
    if {[lindex $args 0] eq "build"} {
        if {$::fail} {error "build failed"}
        # The ELF is deleted before each build; a successful build writes it again.
        set name [lindex $args 2]
        close [open [file join $::workspace $name Debug $name.elf] w]
    }
}
proc sysproj {args} {error "Unexpected system project operation"}
set initial_config [lindex $argv 1]
set fail [lindex $argv 2]
set argv [list [lindex $argv 0]]
source [file join [file dirname [info script]] vitis_headless.tcl]
"""
            )
            return subprocess.run(
                ["tclsh", str(harness), action, config, str(int(fail))],
                env={
                    **os.environ,
                    **({"UZ_VITIS_COMPLETION": str(completion)} if completion else {}),
                },
                capture_output=True,
                text=True,
                timeout=10,
            )

    def test_completion_is_written_only_after_success(self):
        with tempfile.TemporaryDirectory() as tmp:
            receipt = Path(tmp) / "completed"
            result = self.run_build("build", completion=receipt)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(receipt.read_text(), "build")
            receipt.unlink()
            result = self.run_build("build", fail=True, completion=receipt)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(receipt.exists())

    @unittest.skipUnless(sys.platform == "linux", "Linux display validation")
    def test_gui_requires_desktop_before_creating_workspace(self):
        with tempfile.TemporaryDirectory() as tmp:
            env = {
                **os.environ,
                "UZ_WORKSPACE_ROOT": tmp,
                "DISPLAY": "",
                "NO_DISP": "1",
            }
            for action in ("open", "generate-open"):
                result = subprocess.run(
                    ["tclsh", str(ROOT / "tcl_scripts/vitis_headless.tcl"), action],
                    env=env,
                    capture_output=True,
                    text=True,
                    timeout=10,
                )
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("usable desktop DISPLAY", result.stderr)
                self.assertFalse((Path(tmp) / "vitis/workspace").exists())

    def test_incremental_does_not_force_generation_or_configuration(self):
        result = self.run_build("build")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("changes found, building", result.stdout)
        self.assertNotIn("generate", result.stdout)
        self.assertNotIn("clean", result.stdout)
        self.assertNotIn("build-config Debug", result.stdout)
        for name in ("Baremetal", "FreeRTOS"):
            self.assertEqual(result.stdout.count(f"CALL app build -name {name}"), 1)

    def test_clean_precedes_build(self):
        result = self.run_build("build-clean")
        self.assertEqual(result.returncode, 0, result.stderr)
        for command in (
            "app clean -name Baremetal",
            "app clean -name FreeRTOS",
            "platform clean",
        ):
            self.assertLess(
                result.stdout.index(f"CALL {command}"),
                result.stdout.index("CALL app build"),
            )
        # The clean build inserts portMEMORY_BARRIER and checks the kernel library.
        self.assertLess(
            result.stdout.index("CALL platform clean"),
            result.stdout.index("inserted portMEMORY_BARRIER"),
        )
        self.assertLess(
            result.stdout.index("are built with portMEMORY_BARRIER"),
            result.stdout.index("CALL app build"),
        )

    def test_missing_exported_platform_is_built_first(self):
        # A BSP build that failed in an earlier session leaves no exported platform.
        result = self.run_build("build", exported=False)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertLess(
            result.stdout.index("CALL platform generate"),
            result.stdout.index("CALL app config"),
        )

    def test_switches_release_to_debug(self):
        result = self.run_build("build", config="Release")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.count("build-config Debug"), 2)

    def test_flash_build_failure_stops_before_programming(self):
        result = self.run_build("flash", fail=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("build failed", result.stderr)
        self.assertNotIn("Missing", result.stderr)
        self.assertNotIn("successfully", result.stdout)

    def test_make_reuse_and_invalidation(self):
        with tempfile.TemporaryDirectory() as tmp:
            script = Path(tmp) / "test.tcl"
            script.write_text("""source [lindex $argv 0]
set root [lindex $argv 1]
set workspace [file join $root workspace]
set scripts [file join $root scripts]
set ::env(XILINX_VITIS) /fake/vitis
proc writefile {path contents} {
    file mkdir [file dirname $path]
    set f [open $path w]; puts $f $contents; close $f
}
proc check {condition} {
    if {![uplevel 1 [list expr $condition]]} {error "Assertion failed: $condition"}
}
foreach app {Baremetal FreeRTOS} {
    writefile [file join $workspace $app Debug makefile] "all:"
}
set header [file join $workspace UltraZohm include header.h]
writefile $header original
set source [file join $root software main.c]
writefile $source original
set stamp [file join $workspace stamp]
set signature [uz_build_signature $workspace $scripts]
check {![uz_can_make $workspace $signature $stamp]}
uz_save_build_signature $stamp $signature
check {[uz_can_make $workspace $signature $stamp]}
# Editing existing source is handled by Make without restarting Vitis.
writefile $source changed-source
check {[uz_can_make $workspace [uz_build_signature $workspace $scripts] $stamp]}
# Adding a source requires new generated Makefiles.
set added [file join $root software new.c]
writefile $added new
check {![uz_can_make $workspace [uz_build_signature $workspace $scripts] $stamp]}
file delete $added
# Missing generated platform outputs must be restored by Vitis.
file delete $header
check {![uz_can_make $workspace [uz_build_signature $workspace $scripts] $stamp]}
writefile $header changed-header
check {![uz_can_make $workspace [uz_build_signature $workspace $scripts] $stamp]}
# Metadata changes and toolchain changes invalidate Makefile reuse.
uz_save_build_signature $stamp [uz_build_signature $workspace $scripts]
writefile [file join $workspace Baremetal .cproject] new-settings
check {![uz_can_make $workspace [uz_build_signature $workspace $scripts] $stamp]}
uz_save_build_signature $stamp [uz_build_signature $workspace $scripts]
set ::env(XILINX_VITIS) /other/vitis
check {![uz_can_make $workspace [uz_build_signature $workspace $scripts] $stamp]}
file delete [file join $workspace Baremetal Debug makefile]
check {![uz_can_make $workspace $signature $stamp]}
""")
            result = subprocess.run(
                [
                    "tclsh",
                    str(script),
                    str(ROOT / "tcl_scripts/vitis_incremental.tcl"),
                    tmp,
                ],
                capture_output=True,
                text=True,
                timeout=10,
            )
            self.assertEqual(result.returncode, 0, result.stderr)

    @unittest.skipUnless(shutil.which("make"), "Make required")
    def test_build_and_flash_report_dependency_changes(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            scripts = repo / "tcl_scripts"
            scripts.mkdir()
            workspace = repo / "vitis/workspace"
            for name in (
                "vitis_headless.tcl",
                "vitis_incremental.tcl",
                "vitis_patch_UltraZohm_freertos_bsp.tcl",
            ):
                shutil.copy(ROOT / "tcl_scripts" / name, scripts)
            hardware = workspace / "UltraZohm/hw"
            hardware.mkdir(parents=True)
            (hardware / "psu_init.tcl").touch()
            (hardware / "design.bit").touch()
            exported = workspace / "UltraZohm/export/UltraZohm"
            exported.mkdir(parents=True)
            (exported / "UltraZohm.xpfm").touch()
            utility = repo / "tools/scripts/vitis/util"
            utility.mkdir(parents=True)
            for name in ("zynqmp_utils.tcl", "fsbl.tcl"):
                (utility / name).touch()
            (scripts / "vitis_run_freertos_baremetal_fpga.tcl").write_text(
                'puts "PROGRAMMED"'
            )
            for app in ("Baremetal", "FreeRTOS"):
                folder = workspace / app / "Debug"
                folder.mkdir(parents=True)
                (folder / "source.c").write_text("original")
                (folder / "header.h").write_text("original")
                (folder / "makefile").write_text(
                    f".PHONY: all\nall: {app}.elf\n{app}.elf: source.c header.h\n\tcp source.c $@\n"
                )
            harness = scripts / "test.tcl"
            harness.write_text("""set ::env(XILINX_VITIS) [lindex $argv 1]
set argv [list [lindex $argv 0]]
proc setws {args} {}
proc platform {args} {}
proc disconnect {} {}
proc app {args} {
    if {[lindex $args 0] eq "config"} {return "Debug"}
    if {[lindex $args 0] eq "build"} {
        exec make -C [file join $::workspace [lindex $args 2] Debug] all
    }
}
source [file join [file dirname [info script]] vitis_headless.tcl]
""")

            def run(action):
                return subprocess.run(
                    ["tclsh", str(harness), action, str(repo / "tools")],
                    capture_output=True,
                    text=True,
                    timeout=10,
                )

            first = run("build")
            self.assertEqual(first.returncode, 0, first.stderr)
            self.assertIn("changes found, building", first.stdout)
            # The service's internal stage programs the existing successful build,
            # without a second implicit build that could change its mapping.
            programmed = run("program-built")
            self.assertEqual(programmed.returncode, 0, programmed.stderr)
            self.assertIn("PROGRAMMED", programmed.stdout)
            self.assertNotIn("building", programmed.stdout)
            self.assertNotIn("changes found", programmed.stdout)
            for action in ("build", "flash"):
                unchanged = run(action)
                self.assertEqual(unchanged.returncode, 0, unchanged.stderr)
                self.assertIn("no changes found", unchanged.stdout)
                self.assertEqual("PROGRAMMED" in unchanged.stdout, action == "flash")
                # An updated header must trigger a build even though source names are unchanged.
                elf = workspace / "Baremetal/Debug/Baremetal.elf"
            (workspace / "Baremetal/Debug/header.h").write_text("updated header")
            os.utime(elf, (1, 1))
            changed = run("flash")
            self.assertEqual(changed.returncode, 0, changed.stderr)
            self.assertIn("changes found, building", changed.stdout)
            self.assertIn("PROGRAMMED", changed.stdout)
            (workspace / "FreeRTOS/Debug/FreeRTOS.elf").unlink()
            missing = run("build")
            self.assertEqual(missing.returncode, 0, missing.stderr)
            self.assertIn("changes found, building", missing.stdout)
            # Dependency-check failures must not be mistaken for an up-to-date build.
            (workspace / "Baremetal/Debug/header.h").unlink()
            failed = run("flash")
            self.assertNotEqual(failed.returncode, 0)
            self.assertNotIn("no changes found", failed.stdout)
            self.assertNotIn("PROGRAMMED", failed.stdout)
