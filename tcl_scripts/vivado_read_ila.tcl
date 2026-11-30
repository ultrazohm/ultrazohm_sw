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
# Read an ILA of the running UltraZohm with Vivado, without programming the FPGA.
#
# usage:
#   vivado -mode batch -nolog -nojournal -notrace -source tcl_scripts/vivado_read_ila.tcl -tclargs list [<ila>]
#   vivado -mode batch -nolog -nojournal -notrace -source tcl_scripts/vivado_read_ila.tcl -tclargs <ila> <csv> [<probe>:<value> ...] [position:<n>] [timeout:<min>]
# Both forms also take ltx:<file>. The default is vivado/DebugProbes.ltx; it must
# belong to the bitstream on the board. Options use ":" because cmd splits the
# arguments of vivado.bat at "=".
#
#   list            print the ILAs and their probes, with the block-design net
#                   behind each probeN_1 of a system_ila (from vivado/bd/zusys.tcl),
#                   and the VIOs
#   <ila>           part of the ILA cell name that matches one ILA, for example
#                   Interrupt, D1_adapter/Gates or adc_debug
#   <csv>           output file: a header, a radix row, then one row per sample in
#                   hex; the TRIGGER column marks the trigger sample
#   <probe>:<value> trigger condition; all conditions must hold. <probe> is the end
#                   of the probe name, for example probe6_1. <value> is a Vivado
#                   compare value such as eq1'bR or neq4'h0, or for a 1-bit probe
#                   R (rising edge), F (falling), B (either edge), 0 or 1. Without a
#                   condition, the ILA triggers immediately.
#   position:<n>    samples kept before the trigger, default 0
#   timeout:<min>   minutes to wait for the trigger, default 1
#
# The last line is "UZ_ILA: OK ..." or "UZ_ILA: FAILED <reason>"; the exit code
# is 0 or 1.
###########################################################################

set uz_repo [file dirname [file dirname [file normalize [info script]]]]

proc uz_ila_fail {msg} {
  puts "UZ_ILA: FAILED $msg"
  catch {close_hw_manager}
  exit 1
}

# Probes of a system_ila show up as probeN_1. Look up the net connected to
# probeN in the proc of the ILA's hierarchy in the block design script.
proc uz_ila_probe_nets {cell} {
  set nets [dict create]
  if {![regexp {/([^/]+)/system_ila_[0-9]+/} $cell -> hier]} {
    return $nets
  }
  if {[catch {open [file join $::uz_repo vivado bd zusys.tcl] r} fp]} {
    return $nets
  }
  set text [read $fp]
  close $fp
  set start [string first "proc create_hier_cell_${hier} " $text]
  if {$start < 0} {
    return $nets
  }
  set end [string first "\nproc " $text [expr {$start + 1}]]
  if {$end < 0} {
    set end end
  }
  foreach line [split [string range $text $start $end] "\n"] {
    if {[regexp {connect_bd_net -net (\S+) .*system_ila_[0-9]+/probe([0-9]+)\]} $line -> net idx]} {
      dict set nets $idx $net
    }
  }
  return $nets
}

proc uz_ila_print_probes {ila} {
  set nets [uz_ila_probe_nets [get_property CELL_NAME $ila]]
  foreach probe [lsort -dictionary [get_hw_probes -of_objects $ila]] {
    set line [format "  %-45s width %s" [file tail $probe] [get_property WIDTH $probe]]
    if {[regexp {probe([0-9]+)_[0-9]+$} $probe -> idx] && [dict exists $nets $idx]} {
      append line "  net [dict get $nets $idx]"
    }
    puts $line
  }
}

proc uz_ila_find_probe {ila name} {
  set probes [get_hw_probes -quiet -of_objects $ila */$name]
  if {[llength $probes] == 0} {
    set probes [get_hw_probes -quiet -of_objects $ila *$name*]
  }
  if {[llength $probes] != 1} {
    error "probe '$name' matches [llength $probes] probes of this ILA, run with 'list' to see them"
  }
  return $probes
}

proc uz_ila_main {args} {
  set ltx [file join $::uz_repo vivado DebugProbes.ltx]
  set position 0
  set timeout 1
  set conditions {}
  set usage "use: list \[<ila>\], or <ila> <csv> \[<probe>:<value> ...\] \[position:<n>\] \[timeout:<min>\] \[ltx:<file>\]"
  set mode [lindex $args 0]
  if {$mode eq ""} {
    error "missing arguments, $usage"
  }
  # The csv path may contain a drive letter, so take it by position.
  set rest [lrange $args 1 end]
  set filter ""
  set csv ""
  if {$mode ne "list"} {
    set csv [lindex $rest 0]
    set rest [lrange $rest 1 end]
    if {$csv eq "" || [regexp {^[A-Za-z0-9_]{2,}:} $csv]} {
      error "missing output file, $usage"
    }
  }
  foreach arg $rest {
    if {![regexp {^([^:]+):(.+)$} $arg -> key value]} {
      if {$mode eq "list" && $filter eq ""} {
        set filter $arg
        continue
      }
      error "unexpected argument '$arg', $usage"
    }
    if {$key in {ltx position timeout}} {
      set $key $value
    } else {
      lappend conditions $key $value
    }
  }
  set ltx [file normalize $ltx]
  if {![file exists $ltx]} {
    error "probes file $ltx not found"
  }

  open_hw_manager
  connect_hw_server -url localhost:3121
  open_hw_target
  set dev [lindex [get_hw_devices -filter {NAME =~ "xczu*" || NAME =~ "xck26*"}] 0]
  if {$dev eq ""} {
    error "no Zynq UltraScale+ device among [get_hw_devices]"
  }
  current_hw_device $dev
  set_property PROBES.FILE $ltx $dev
  set_property FULL_PROBES.FILE $ltx $dev
  refresh_hw_device -update_hw_probes true $dev
  set ilas [get_hw_ilas -of_objects $dev]

  if {$mode eq "list"} {
    set listed 0
    foreach ila $ilas {
      set cell [get_property CELL_NAME $ila]
      if {[string match "*$filter*" $cell]} {
        puts [format "ILA %s  depth %s" $cell [get_property CONTROL.DATA_DEPTH $ila]]
        uz_ila_print_probes $ila
        incr listed
      }
    }
    foreach vio [get_hw_vios -of_objects $dev] {
      puts "VIO [get_property CELL_NAME $vio]"
    }
    set result "listed $listed of [llength $ilas] ILAs"
  } else {
    set csv [file normalize $csv]
    set matches {}
    set cells {}
    foreach ila $ilas {
      set cell [get_property CELL_NAME $ila]
      lappend cells $cell
      if {[string match "*$mode*" $cell]} {
        lappend matches $ila
      }
    }
    if {[llength $matches] != 1} {
      error "'$mode' matches [llength $matches] ILAs. The ILAs are: [join $cells {, }]"
    }
    set ila [lindex $matches 0]
    puts "ILA [get_property CELL_NAME $ila]"
    uz_ila_print_probes $ila

    # Start from a known state: the ILA keeps the settings of earlier sessions.
    foreach probe [get_hw_probes -of_objects $ila] {
      set width [get_property WIDTH $probe]
      catch {set_property TRIGGER_COMPARE_VALUE "eq${width}'b[string repeat X $width]" $probe}
    }
    catch {set_property CONTROL.TRIGGER_CONDITION AND $ila}
    catch {set_property CONTROL.TRIGGER_MODE BASIC_ONLY $ila}
    catch {set_property CONTROL.CAPTURE_MODE ALWAYS $ila}
    catch {set_property CONTROL.WINDOW_COUNT 1 $ila}
    set_property CONTROL.TRIGGER_POSITION $position $ila

    foreach {name value} $conditions {
      set probe [uz_ila_find_probe $ila $name]
      if {[string first ' $value] < 0} {
        set value [string toupper $value]
        if {[get_property WIDTH $probe] != 1 || ![regexp {^[RFBN01X]$} $value]} {
          error "use a compare value such as eq4'h3 for probe $name"
        }
        set value "eq1'b$value"
      }
      set_property TRIGGER_COMPARE_VALUE $value $probe
      puts "trigger: [file tail $probe] $value"
    }

    if {[llength $conditions] == 0} {
      run_hw_ila -trigger_now $ila
    } else {
      run_hw_ila $ila
    }
    if {[catch {wait_on_hw_ila -timeout $timeout $ila} err]} {
      error "no trigger within $timeout min: $err"
    }
    write_hw_ila_data -force -csv_file $csv [upload_hw_ila_data $ila]
    set result "[get_property CONTROL.DATA_DEPTH $ila] samples, trigger at sample $position, written to $csv"
  }
  close_hw_target
  disconnect_hw_server
  close_hw_manager
  return $result
}

if {[catch {uz_ila_main {*}$argv} result]} {
  uz_ila_fail $result
}
puts "UZ_ILA: OK $result"
exit 0
