###########################################################################
# Copyright 2026 UltraZohm
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
###########################################################################
#
# Builds the FreeRTOS kernel of the A53 with portMEMORY_BARRIER and checks that
# the compiled kernel has it. The workspace scripts, vitis_headless.tcl and
# vitis_debug_run_UltraZohm.tcl use these procs.
#
# Why a textual patch: the Xilinx ARM_CA53 FreeRTOS port (Vitis 2022.2, kernel
# 10.4.6) does not define portMEMORY_BARRIER, and no BSP parameter sets it, so
# the empty default of the kernel applies. xTaskResumeAll() needs the define as
# a compiler barrier in the loop that drains the pending ready list. Without
# it, GCC -O2 moves the load of the list head out of the loop. The kernel task
# lists then get corrupted whenever two or more tasks wake up while the
# scheduler is suspended: xTaskResumeAll() loops forever with all interrupts
# masked and the A53 freezes, after minutes and depending on the load. The port
# of embeddedsw 2023.1 (kernel 10.5.1) and newer has the define.
#
# Why the checks: Vitis writes FreeRTOSConfig.h without the define whenever it
# generates the BSP sources. It also does so inside "platform generate", after
# the patch, if a "bsp regenerate" has left the sources incomplete (see
# uz_vitis_bsp_regenerate). The kernel is then built without the define and
# without an error, and that only shows as a frozen A53.
#
# How the checks see the compiled kernel: next to the define, the patch puts
# one byte into the section .uz_freertos_memory_barrier of every kernel object
# file. The section is not loaded to the target, and the kernel code is the
# same as with the define alone. The linker keeps the section, so its name is
# in the patched FreeRTOSConfig.h, in a libfreertos.a compiled with it and in a
# FreeRTOS.elf linked against that library. The checks search these files for
# the name. They do not compare file times.
#
# A BSP regeneration outside these scripts (e.g. after a change of the BSP
# settings in the Vitis GUI) is caught when the FreeRTOS application is
# compiled (vitis/software/FreeRTOS/sw/uz_apu_assert_configuration.c), and at
# the latest before the UltraZohm is programmed (uz_vitis_check_freertos_elf).
###########################################################################

# Name of the marker section.
proc uz_vitis_barrier_section {} {
  return .uz_freertos_memory_barrier
}

# The lines that the patch inserts into FreeRTOSConfig.h. The define is a
# compiler barrier: an asm statement with a "memory" clobber and no
# instruction. Only the kernel sources define
# MPU_WRAPPERS_INCLUDED_FROM_API_FILE before they include FreeRTOS.h, so the
# application objects get no marker. The marker is an asm statement of its own:
# text inside the asm statement of the barrier changes how GCC lays out the
# kernel code.
proc uz_vitis_barrier_block {} {
  return [format \
{/* UltraZohm: see tcl_scripts/vitis_patch_UltraZohm_freertos_bsp.tcl */
#define portMEMORY_BARRIER() __asm volatile ( "" ::: "memory" )
#if defined( MPU_WRAPPERS_INCLUDED_FROM_API_FILE ) && !defined( __ASSEMBLER__ )
__asm__ ( ".pushsection %s, \"\"\n\t.byte 1\n\t.popsection" );
#endif
} [uz_vitis_barrier_section]]
}

proc uz_vitis_read_file {path {access r}} {
  set fp [open $path $access]
  set data [read $fp]
  close $fp
  return $data
}

# 1 if the file holds the name of the marker section: a patched
# FreeRTOSConfig.h, or a library or an ELF whose kernel is compiled with it.
proc uz_vitis_has_barrier_marker {path} {
  set data [uz_vitis_read_file $path rb]
  return [expr {[string first [uz_vitis_barrier_section] $data] >= 0}]
}

# How to fix a workspace whose kernel lacks portMEMORY_BARRIER.
# uz_vitis_build_apps links the application again, also if only libfreertos.a
# has changed.
proc uz_vitis_freertos_fix_hint {} {
  return {Fix it in the XSCT console of Vitis:
  cd [getws]
  source {../../tcl_scripts/vitis_patch_UltraZohm_freertos_bsp.tcl}
  platform active UltraZohm
  uz_vitis_generate_platform [getws]
  uz_vitis_build_apps [getws] FreeRTOS
Or close Vitis and run build-clean (ultrazohm-cli, or tcl_scripts/vitis_headless.tcl).}
}

# Glob pattern of the FreeRTOS BSP folder of the workspace.
proc uz_vitis_freertos_bsp {ws_path} {
  return [file join $ws_path * psu_cortexa53_0 FreeRTOS_domain bsp psu_cortexa53_0]
}

# The generated FreeRTOSConfig.h that the kernel is compiled from (a list,
# empty if the sources of the FreeRTOS BSP are missing).
proc uz_vitis_freertos_config_sources {ws_path} {
  return [glob -nocomplain -- [file join [uz_vitis_freertos_bsp $ws_path] \
      libsrc freertos10_xilinx_* src FreeRTOSConfig.h]]
}

# Inserts the block into the generated FreeRTOSConfig.h (idempotent), and into
# the copy that an earlier BSP build has put into include/. The exported copy
# is left to "platform generate", which copies it together with the rebuilt
# library.
proc uz_vitis_patch_freertos_bsp {ws_path} {
  set block [uz_vitis_barrier_block]
  set anchor "#define configASSERT"
  set sources [uz_vitis_freertos_config_sources $ws_path]
  if {[llength $sources] == 0} {
    error "Error (UltraZohm): portMEMORY_BARRIER patch: no FreeRTOSConfig.h in\
        the FreeRTOS BSP sources under $ws_path"
  }
  set copies [glob -nocomplain -- \
      [file join [uz_vitis_freertos_bsp $ws_path] include FreeRTOSConfig.h]]
  foreach header [concat $sources $copies] {
    set generated [uz_vitis_read_file $header]
    # Take out an earlier block, and the define that older scripts inserted
    # without the marker.
    set text [string map [list $block ""] $generated]
    regsub -all -line {^#define portMEMORY_BARRIER\(.*\n} $text "" text
    set index [string first $anchor $text]
    if {$index < 0} {
      error "Error (UltraZohm): portMEMORY_BARRIER patch: '$anchor' not found in $header.\
          The generated FreeRTOSConfig.h has changed, adapt\
          tcl_scripts/vitis_patch_UltraZohm_freertos_bsp.tcl."
    }
    set text "[string range $text 0 [expr {$index - 1}]]$block[string range $text $index end]"
    if {$text eq $generated} {
      puts "Info (UltraZohm): portMEMORY_BARRIER already present in $header"
      continue
    }
    set fp [open $header w]
    puts -nonewline $fp $text
    close $fp
    puts "Info (UltraZohm): inserted portMEMORY_BARRIER into $header"
  }
}

# Stops with an error unless the exported FreeRTOS domain has the marker in
# FreeRTOSConfig.h and in the kernel library. The applications compile and link
# against these two files.
proc uz_vitis_verify_freertos_bsp {ws_path} {
  set export [file join $ws_path * export * sw * FreeRTOS_domain]
  set problems {}
  foreach pattern [list \
      [file join $export bspinclude include FreeRTOSConfig.h] \
      [file join $export bsplib lib libfreertos.a]] {
    set files [glob -nocomplain -- $pattern]
    if {[llength $files] == 0} {
      lappend problems "missing: $pattern"
    }
    foreach f $files {
      if {![uz_vitis_has_barrier_marker $f]} {
        lappend problems "built without the portMEMORY_BARRIER patch: $f"
      }
    }
  }
  if {[llength $problems] > 0} {
    error "Error (UltraZohm): the FreeRTOS kernel is not built with portMEMORY_BARRIER,\
        the A53 can freeze under load:\n  [join $problems "\n  "]\n[uz_vitis_freertos_fix_hint]"
  }
  puts "Info (UltraZohm): the FreeRTOS kernel library and the exported headers\
      are built with portMEMORY_BARRIER"
}

# 1 if the generated sources of the BSP of 'domain' are there.
proc uz_vitis_bsp_sources_present {ws_path domain} {
  if {$domain eq "FreeRTOS_domain"
      && [llength [uz_vitis_freertos_config_sources $ws_path]] == 0} {
    return 0
  }
  set generated [glob -nocomplain -- [file join $ws_path * * $domain bsp * include xparameters.h]]
  return [expr {[llength $generated] > 0}]
}

# "bsp regenerate" of 'domain', again after a pause if it fails. If another
# process holds a BSP file open, XSCT only prints "Error in deleting the
# directory", or stops with "permission denied"; either way the sources are
# incomplete. After the last attempt the proc only warns: "platform generate"
# generates missing sources itself, and uz_vitis_generate_platform makes sure
# that the kernel is built with portMEMORY_BARRIER anyway.
proc uz_vitis_bsp_regenerate {ws_path domain {attempts 4} {pause_ms 30000}} {
  for {set attempt 1} {1} {incr attempt} {
    if {[catch {
      domain active $domain
      bsp regenerate
    } msg]} {
      set msg [lindex [split $msg \n] 0]
    } elseif {[uz_vitis_bsp_sources_present $ws_path $domain]} {
      return
    } else {
      set msg "the generated sources are incomplete"
    }
    puts "Warning (UltraZohm): bsp regenerate of $domain failed (attempt $attempt of\
        $attempts): $msg"
    if {$attempt >= $attempts} {
      return
    }
    puts "Info (UltraZohm): trying again in [expr {$pause_ms / 1000}] s"
    after $pause_ms
  }
}

# Builds the active platform with portMEMORY_BARRIER in the FreeRTOS kernel,
# used instead of "platform generate": patch, build, check. If a step fails, it
# waits, cleans the platform, regenerates the FreeRTOS BSP sources and tries
# again. A step fails on a BSP file held open by another process, or if Vitis
# generates the BSP sources during the build, i.e. after the patch. Stops with
# the last error after 'attempts' attempts.
proc uz_vitis_generate_platform {ws_path {attempts 4} {pause_ms 30000}} {
  for {set attempt 1} {1} {incr attempt} {
    if {![catch {
      uz_vitis_patch_freertos_bsp $ws_path
      platform generate
      uz_vitis_verify_freertos_bsp $ws_path
    } msg opts]} {
      return
    }
    if {$attempt >= $attempts} {
      return -options $opts $msg
    }
    puts "Warning (UltraZohm): building the platform with portMEMORY_BARRIER failed\
        (attempt $attempt of $attempts): [lindex [split $msg \n] 0]"
    puts "Info (UltraZohm): cleaning the platform and trying again in\
        [expr {$pause_ms / 1000}] s"
    after $pause_ms
    if {[catch {platform clean} clean_msg]} {
      puts "Warning (UltraZohm): platform clean failed: [lindex [split $clean_msg \n] 0]"
    }
    # A failed build can leave the BSP sources incomplete. Vitis then generates
    # them during the next build, after the patch.
    uz_vitis_bsp_regenerate $ws_path FreeRTOS_domain 1
  }
}

# Names of the application projects of the workspace.
proc uz_vitis_app_names {} {
  set names {}
  foreach line [split [app list] "\n"] {
    # Skip the header and separator lines of the table.
    if {[string match "*==*" $line] || [string match "*NAME*" $line]
        || [string trim $line] eq ""} {
      continue
    }
    lappend names [lindex $line 0]
  }
  return $names
}

# The ELF that "app build" writes for the application 'name'. "app config"
# reports the active build configuration in lower case ("debug"), its folder is
# named Debug.
proc uz_vitis_app_elf {ws_path name} {
  set config [string totitle [app config -name $name build-config]]
  return [file join $ws_path $name $config $name.elf]
}

# 1 if the last platform build exported the BSP libraries of every domain. A
# failed BSP build leaves the export of its domain without headers and
# libraries.
proc uz_vitis_platform_is_exported {ws_path} {
  foreach mss [glob -nocomplain -- [file join $ws_path * export * sw * * system.mss]] {
    set libs [glob -nocomplain -- [file join [file dirname $mss] bsplib lib *.a]]
    if {[llength $libs] == 0} {
      return 0
    }
  }
  return 1
}

# Stops with an error if the application 'name' does not compile or link.
# "app build" returns without an error and without the compiler output, both
# after a failed BSP build and after a compiler or linker error. To tell the
# two apart, this proc runs the makefile that "app build" generated and prints
# the output of make.
# It does not run make while the platform is not built (a domain is not
# exported, or the FreeRTOS BSP fails its check): make then fails on the BSP
# headers or libraries, and the next platform build fixes that.
# An ELF that make links is deleted, so that only an ELF of a complete "app
# build" counts as built.
proc uz_vitis_stop_on_app_error {ws_path name elf} {
  set dir [file dirname $elf]
  if {![file isfile [file join $dir makefile]]
      || ![uz_vitis_platform_is_exported $ws_path]
      || [catch {uz_vitis_verify_freertos_bsp $ws_path}]} {
    return
  }
  puts "Info (UltraZohm): building $name produced no ELF, running its makefile\
      to show compiler errors"
  set failed [catch {exec make -C $dir all 2>@1} output]
  puts $output
  if {$failed} {
    error "Error (UltraZohm): the application $name does not compile or link,\
        see the output of make above."
  }
  puts "Info (UltraZohm): $name compiles and links, so \"app build\" failed on\
      the platform"
  file delete -- $elf
}

# Builds the application projects 'names' ("app build"), or every application
# of the workspace if 'names' is empty. A build without ELF is repeated: "app
# build" rebuilds the BSPs first, and if that fails (e.g. on a BSP header held
# open by another process while it is copied), it only prints the error and
# builds nothing. It then does not build the application again in the same
# XSCT session until the platform has been generated again, so a retry builds
# the platform first. The pauses let the other process finish. A compiler or
# linker error of the application stops the proc at once
# (uz_vitis_stop_on_app_error), since a new platform does not fix it.
# The ELF is deleted before each build: it is then linked again (the makefile
# of the FreeRTOS application does not track the kernel library), and its
# existence shows that the build succeeded.
proc uz_vitis_build_apps {ws_path {names {}} {attempts 4} {pause_ms 30000}} {
  if {[llength $names] == 0} {
    set names [uz_vitis_app_names]
  }
  foreach name $names {
    set elf [uz_vitis_app_elf $ws_path $name]
    for {set attempt 1} {1} {incr attempt} {
      file delete -- $elf
      app build -name $name
      if {[file isfile $elf]} {
        break
      }
      uz_vitis_stop_on_app_error $ws_path $name $elf
      if {$attempt >= $attempts} {
        error "Error (UltraZohm): the application $name was not built\
            ($attempts attempts), see the messages above."
      }
      puts "Warning (UltraZohm): building $name produced no ELF (attempt $attempt of\
          $attempts), building the platform and $name again"
      after $pause_ms
      uz_vitis_generate_platform $ws_path $attempts $pause_ms
      after $pause_ms
    }
    puts "Info (UltraZohm): built the application $name"
  }
}

# Call it before the ELF is downloaded to the A53 (see
# vitis_debug_run_UltraZohm.tcl). Stops with an error unless the kernel linked
# into the ELF is compiled with portMEMORY_BARRIER. If the workspace folder
# holds the file uz_start_without_memory_barrier.txt, it only warns, so that
# the UltraZohm can be started anyway.
proc uz_vitis_check_freertos_elf {ws_path elf} {
  if {![file isfile $elf]} {
    error "Error (UltraZohm): $elf not found, build the FreeRTOS application.\
        The UltraZohm was not programmed."
  }
  # Also accepts the name without or with a second extension, e.g. ".txt.txt"
  # from the Windows Explorer.
  set override_name uz_start_without_memory_barrier.txt
  set override [lindex [glob -nocomplain -types f -directory $ws_path -- \
      "[file rootname $override_name]*"] 0]
  if {[uz_vitis_has_barrier_marker $elf]} {
    puts "Info (UltraZohm): the FreeRTOS kernel in $elf is built with portMEMORY_BARRIER"
    if {$override ne ""} {
      puts "Info (UltraZohm): $override is no longer needed, you can delete it."
    }
    return
  }
  if {$override eq ""} {
    error "Error (UltraZohm): the FreeRTOS kernel in $elf is not built with the\
        portMEMORY_BARRIER patch, the A53 can freeze under load. The UltraZohm was not\
        programmed.\n[uz_vitis_freertos_fix_hint]\nTo start the UltraZohm anyway, create\
        the (empty) file [file join $ws_path $override_name] and launch again."
  }
  puts "Warning (UltraZohm): the FreeRTOS kernel in $elf is not built with the\
      portMEMORY_BARRIER patch, the A53 can freeze under load."
  puts "Warning (UltraZohm): starting anyway, because $override exists.\
      Delete it once the workspace is fixed."
}
