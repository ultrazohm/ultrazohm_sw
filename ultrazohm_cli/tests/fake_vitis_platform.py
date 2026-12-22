"""Fake Vitis platform for the Tcl tests that stub the XSCT commands.

Holds the generated FreeRTOS BSP sources, and Tcl stubs of ``domain``, ``bsp``
and ``platform`` that write the files of a platform build like Vitis does.
Runs the launch script up to its ``connect``.
"""

import subprocess
from pathlib import Path

LAUNCH_SCRIPT = (
    Path(__file__).resolve().parents[2] / "tcl_scripts/vitis_debug_run_UltraZohm.tcl"
)
MARKER = ".uz_freertos_memory_barrier"
OLD_DEFINE = '#define portMEMORY_BARRIER() __asm volatile ( "" ::: "memory" )\n'
ASSERT = "#define configASSERT( x ) if( ( x ) == 0 ) vApplicationAssert()\n"
CONFIG_H = "#define configUSE_TIMERS 1\n\n" + ASSERT
BSP = "UltraZohm/psu_cortexa53_0/FreeRTOS_domain/bsp/psu_cortexa53_0"
FREERTOS_SRC = BSP + "/libsrc/freertos10_xilinx_v1_12/src"
EXPORT = "UltraZohm/export/UltraZohm/sw/UltraZohm/FreeRTOS_domain"
SCRIPTS = (
    "vitis_headless.tcl",
    "vitis_incremental.tcl",
    "vitis_patch_UltraZohm_freertos_bsp.tcl",
)

# Needs the global workspace. $::failed_regenerates makes that many "bsp
# regenerate" leave no sources, like a BSP file held open by another process.
# $::unpatched_builds makes that many platform builds generate the sources
# first, i.e. compile the kernel without the patch.
# $::failed_baremetal_bsp makes the platform builds export no Baremetal BSP.
STUBS = f"""
set fake_bsp {BSP}
set fake_src {FREERTOS_SRC}
set fake_export {EXPORT}
set fake_marker {MARKER}
set fake_config_h {{{CONFIG_H}}}
"""
STUBS += """set failed_regenerates 0
set unpatched_builds 0
set failed_baremetal_bsp 0
proc fake_write {path content} {
    file mkdir [file dirname $path]
    set stream [open $path w]
    puts -nonewline $stream $content
    close $stream
}
proc fake_generate_sources {} {
    fake_write [file join $::workspace $::fake_bsp include xparameters.h] ""
    fake_write [file join $::workspace $::fake_src FreeRTOSConfig.h] $::fake_config_h
}
proc domain {args} {puts "CALL domain $args"}
proc bsp {args} {
    puts "CALL bsp $args"
    if {[lindex $args 0] ne "regenerate"} {return}
    if {$::failed_regenerates > 0} {
        incr ::failed_regenerates -1
        file delete -force [file join $::workspace $::fake_bsp]
        return
    }
    fake_generate_sources
}
proc platform {args} {
    puts "CALL platform $args"
    if {[lindex $args 0] ne "generate"} {return}
    if {$::unpatched_builds > 0} {
        incr ::unpatched_builds -1
        fake_generate_sources
    }
    # Compile the kernel from the libsrc header, export the header and the library.
    set stream [open [file join $::workspace $::fake_src FreeRTOSConfig.h]]
    set header [read $stream]
    close $stream
    set library "kernel objects"
    if {[string first $::fake_marker $header] >= 0} {append library " $::fake_marker"}
    set export [file join $::workspace $::fake_export]
    fake_write [file join $::workspace $::fake_bsp include FreeRTOSConfig.h] $header
    fake_write [file join $export bspinclude include FreeRTOSConfig.h] $header
    fake_write [file join $export bsplib lib libfreertos.a] $library
    fake_write [file join $export system.mss] ""
    if {!$::failed_baremetal_bsp} {
        fake_write [file join [file dirname $export] Baremetal_domain bsplib lib libxil.a] ""
    }
}
"""


def write_bsp_sources(workspace, header=CONFIG_H):
    """The FreeRTOS BSP sources, and the header copy of an earlier BSP build."""
    for path in (
        workspace / FREERTOS_SRC / "FreeRTOSConfig.h",
        workspace / BSP / "include/FreeRTOSConfig.h",
    ):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(header)
    (workspace / BSP / "include/xparameters.h").touch()


def write_exported_platform(workspace, barrier=True):
    """The export of a platform build, with or without portMEMORY_BARRIER."""
    for name in (
        EXPORT + "/bspinclude/include/FreeRTOSConfig.h",
        EXPORT + "/bsplib/lib/libfreertos.a",
        "UltraZohm/export/UltraZohm/UltraZohm.xpfm",
    ):
        path = workspace / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(MARKER if barrier else "")


def write_freertos_elf(workspace, *sections):
    """The FreeRTOS ELF of the Debug build, with the names of 'sections'."""
    elf = workspace / "FreeRTOS/Debug/FreeRTOS.elf"
    elf.parent.mkdir(parents=True, exist_ok=True)
    elf.write_bytes(b"\x7fELF" + "\0".join(sections).encode() + b"\0")
    return elf


def run_launch_script(root, workspace, setup):
    """Run the Tcl in 'setup', then the launch script up to its connect."""
    harness = root / "launch.tcl"
    harness.write_text(
        "set ::env(XILINX_VITIS) /fake/vitis\n"
        "set UZ_PROGRAMMING_MODE RUN\n"
        f"{setup}\n"
        f"proc getws {{}} {{return {{{workspace.as_posix()}}}}}\n"
        'proc connect {args} {puts "CALL connect"; error "end of the test"}\n'
        f"source {{{LAUNCH_SCRIPT.as_posix()}}}\n"
    )
    return subprocess.run(
        ["tclsh", str(harness)], capture_output=True, text=True, timeout=10
    )
