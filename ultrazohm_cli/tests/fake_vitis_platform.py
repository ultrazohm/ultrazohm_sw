"""Fake Vitis platform for the Tcl tests that stub the XSCT commands.

Holds the generated FreeRTOS BSP sources and the kernel library that a platform
build makes of them, and Tcl stubs of ``domain``, ``bsp`` and ``platform`` that
write them like Vitis does.
"""

import struct

MARKER = ".uz_freertos_memory_barrier"
OLD_DEFINE = '#define portMEMORY_BARRIER() __asm volatile ( "" ::: "memory" )\n'
ASSERT = "#define configASSERT( x ) if( ( x ) == 0 ) vApplicationAssert()\n"
CONFIG_H = "#define configUSE_TIMERS 1\n\n" + ASSERT
BSP = "UltraZohm/psu_cortexa53_0/FreeRTOS_domain/bsp/psu_cortexa53_0"
FREERTOS_SRC = BSP + "/libsrc/freertos10_xilinx_v1_12/src"
EXPORT = "UltraZohm/export/UltraZohm/sw/UltraZohm/FreeRTOS_domain"

# Needs the globals workspace and fixtures. $::unpatched_builds makes that many
# platform builds regenerate the sources first, i.e. compile without the patch.
STUBS = f"""
set fake_bsp {BSP}
set fake_src {FREERTOS_SRC}
set fake_export {EXPORT}
set fake_marker {MARKER}
"""
STUBS += """set unpatched_builds 0
proc fake_generate_sources {} {
    set include [file join $::workspace $::fake_bsp include]
    set src [file join $::workspace $::fake_src]
    file mkdir $include $src
    close [open [file join $include xparameters.h] w]
    file copy -force [file join $::fixtures FreeRTOSConfig.h] $src
}
proc domain {args} {puts "CALL domain $args"}
proc bsp {args} {
    puts "CALL bsp $args"
    if {[lindex $args 0] eq "regenerate"} {fake_generate_sources}
}
proc platform {args} {
    puts "CALL platform $args"
    if {[lindex $args 0] ne "generate"} {return}
    if {$::unpatched_builds > 0} {
        incr ::unpatched_builds -1
        fake_generate_sources
    }
    # Compile the kernel from the libsrc header, export headers and library.
    set bsp [file join $::workspace $::fake_bsp]
    set export [file join $::workspace $::fake_export]
    set header [file join $::workspace $::fake_src FreeRTOSConfig.h]
    set stream [open $header]
    set patched [expr {[string first $::fake_marker [read $stream]] >= 0}]
    close $stream
    set library [file join $::fixtures [expr {$patched ? "patched.a" : "unpatched.a"}]]
    foreach folder [list [file join $bsp include] [file join $export bspinclude include]] {
        file mkdir $folder
        file copy -force $header $folder
    }
    foreach folder [list [file join $bsp lib] [file join $export bsplib lib]] {
        file mkdir $folder
        file copy -force $library [file join $folder libfreertos.a]
    }
    close [open [file join $export system.mss] w]
}
"""


def elf64(*sections):
    """A little-endian ELF64 file that holds only the named (empty) sections."""
    names = ["", *sections, ".shstrtab"]
    strings = b"".join(name.encode() + b"\0" for name in names)
    # Identification, then type .. section header offset .. string table index.
    header = b"\x7fELF" + bytes([2, 1, 1]) + bytes(9)
    header += struct.pack(
        "<HHIQQQIHHH", 1, 183, 1, 0, 0, 64 + len(strings), 0, 64, 0, 0
    )
    header += struct.pack("<HHH", 64, len(names), len(names) - 1)
    table, offset = b"", 0
    for name in names:
        position, size = (64, len(strings)) if name == ".shstrtab" else (0, 0)
        table += struct.pack("<IIQQQQIIQQ", offset, 1, 0, 0, position, size, 0, 0, 1, 0)
        offset += len(name) + 1
    return header + strings + table


def archive(members):
    """A GNU ar archive of the members (a dict of name to content)."""
    data = b"!<arch>\n"
    for name, content in members.items():
        data += (
            f"{name + '/':<16}{0:<12}{0:<6}{0:<6}{644:<8}{len(content):<10}`\n".encode()
        )
        data += content + b"\n" * (len(content) % 2)
    return data


def kernel_library(patched):
    sections = (".text", MARKER) if patched else (".text",)
    return archive({"list.o": b"odd", "tasks.o": elf64(*sections)})


def write_fixtures(folder):
    """The files that the stubs copy into the workspace."""
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "FreeRTOSConfig.h").write_text(CONFIG_H)
    (folder / "patched.a").write_bytes(kernel_library(True))
    (folder / "unpatched.a").write_bytes(kernel_library(False))


def write_bsp_sources(workspace, header=CONFIG_H):
    """The sources of the FreeRTOS BSP as "bsp regenerate" leaves them."""
    for path in (
        workspace / FREERTOS_SRC / "FreeRTOSConfig.h",
        workspace / BSP / "include/FreeRTOSConfig.h",
    ):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(header)
    (workspace / BSP / "include/xparameters.h").touch()
