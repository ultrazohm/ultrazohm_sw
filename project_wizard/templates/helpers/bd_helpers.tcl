# -----------------------------------------------------------------------------
# Shared block-design helper procedures for Project Wizard generated TCL.
# -----------------------------------------------------------------------------

proc uz_pw_create_hier_if_missing {hier_path} {
  if {[llength [get_bd_cells -quiet $hier_path]] == 0} {
    create_bd_cell -type hier $hier_path
  } else {
    puts "Reusing existing hierarchy $hier_path"
  }
}

proc uz_pw_create_bd_pin_if_missing {direction pin_path {left ""} {right ""}} {
  if {[llength [get_bd_pins -quiet $pin_path]] == 0} {
    if {$left ne "" && $right ne ""} {
      create_bd_pin -dir $direction -from $left -to $right $pin_path
    } else {
      create_bd_pin -dir $direction $pin_path
    }
  } else {
    puts "Reusing existing pin $pin_path"
  }
}

proc uz_pw_create_bd_port_if_missing {direction port_name {left ""} {right ""}} {
  set old_instance [current_bd_instance .]
  current_bd_instance [get_bd_cells /]
  if {[llength [get_bd_ports -quiet $port_name]] == 0} {
    if {$left ne "" && $right ne ""} {
      create_bd_port -dir $direction -from $left -to $right $port_name
    } else {
      create_bd_port -dir $direction $port_name
    }
  } else {
    puts "Reusing existing port $port_name"
  }
  current_bd_instance $old_instance
}

proc uz_pw_create_hier_pin_if_missing {hier_path direction pin_name {left ""} {right ""}} {
  set old_instance [current_bd_instance .]
  current_bd_instance [get_bd_cells $hier_path]
  set pin_path "${hier_path}/${pin_name}"
  if {[llength [get_bd_pins -quiet $pin_path]] == 0 && [llength [get_bd_pins -quiet $pin_name]] == 0} {
    if {$left ne "" && $right ne ""} {
      if {[catch {create_bd_pin -dir $direction -from $left -to $right $pin_name} result]} {
        puts "WARNING: Could not create hierarchy pin $pin_path: $result"
      }
    } else {
      if {[catch {create_bd_pin -dir $direction $pin_name} result]} {
        puts "WARNING: Could not create hierarchy pin $pin_path: $result"
      }
    }
  } else {
    puts "Reusing existing pin $pin_path"
  }
  current_bd_instance $old_instance
}

proc uz_pw_create_bd_intf_pin_if_missing {hier_path mode vlnv pin_name} {
  set pin_path "${hier_path}/${pin_name}"
  if {[llength [get_bd_intf_pins -quiet $pin_path]] > 0} {
    puts "Reusing existing interface pin $pin_path"
    return
  }
  set old_instance [current_bd_instance .]
  current_bd_instance [get_bd_cells $hier_path]
  create_bd_intf_pin -mode $mode -vlnv $vlnv $pin_name
  current_bd_instance $old_instance
}

proc uz_pw_create_bd_intf_port_if_missing {mode vlnv port_name} {
  set old_instance [current_bd_instance .]
  current_bd_instance [get_bd_cells /]
  if {[llength [get_bd_intf_ports -quiet $port_name]] > 0} {
    puts "Reusing existing interface port $port_name"
    current_bd_instance $old_instance
    return
  }
  create_bd_intf_port -mode $mode -vlnv $vlnv $port_name
  current_bd_instance $old_instance
}

proc uz_pw_disconnect_pin_path_from_all_nets {pin_path} {
  foreach pin [get_bd_pins -quiet $pin_path] {
    foreach net [get_bd_nets -quiet -of_objects $pin] {
      uz_pw_try_disconnect_bd_net $net $pin
    }
  }
}

proc uz_pw_delete_pin_if_exists {pin_path} {
  set pins [get_bd_pins -quiet $pin_path]
  if {[llength $pins] == 0} {
    return
  }
  foreach pin $pins {
    foreach net [get_bd_nets -quiet -of_objects $pin] {
      uz_pw_try_disconnect_bd_net $net $pin
    }
  }
  delete_bd_objs $pins
}

proc uz_pw_create_ip_cell_if_missing {cell_path vlnv} {
  if {[llength [get_bd_cells -quiet $cell_path]] == 0} {
    set old_instance [current_bd_instance .]
    set path_parts [split $cell_path "/"]
    set cell_name [lindex $path_parts end]
    set parent_path [join [lrange $path_parts 0 end-1] "/"]
    if {$parent_path eq ""} {
      set parent_path "/"
    }
    current_bd_instance [get_bd_cells $parent_path]
    create_bd_cell -type ip -vlnv $vlnv $cell_name
    current_bd_instance $old_instance
  } else {
    puts "Reusing existing cell $cell_path"
  }
}

proc uz_pw_delete_cell_if_exists {cell_path} {
  set cells [get_bd_cells -quiet $cell_path]
  if {[llength $cells] == 0} {
    return
  }
  foreach pin [get_bd_pins -quiet ${cell_path}/*] {
    foreach net [get_bd_nets -quiet -of_objects $pin] {
      uz_pw_try_disconnect_bd_net $net $pin
    }
  }
  foreach intf_pin [get_bd_intf_pins -quiet ${cell_path}/*] {
    foreach intf_net [get_bd_intf_nets -quiet -of_objects $intf_pin] {
      catch {delete_bd_objs $intf_net}
    }
  }
  delete_bd_objs $cells
}

proc uz_pw_set_property_dict_if_objects {property_dict objects label} {
  if {[llength $objects] == 0} {
    puts "WARNING: Could not set properties on $label because no object was found"
    return
  }
  set_property -dict $property_dict $objects
}

proc uz_pw_try_disconnect_bd_net {net endpoint} {
  if {![catch {disconnect_bd_net $net $endpoint}]} {
    return
  }
  if {![catch {disconnect_bd_net $endpoint}]} {
    return
  }
  set net_name [get_property NAME $net]
  if {![catch {disconnect_bd_net -net $net_name $endpoint}]} {
    return
  }
  puts "WARNING: disconnect_bd_net failed for $endpoint"
}

proc uz_pw_try_connect_bd_net {args} {
  if {[catch {uplevel 1 [linsert $args 0 connect_bd_net]} result]} {
    if {[string match "*already connected*" $result] || [string match "*all ports/pins are already connected*" $result]} {
      return
    }
    puts "WARNING: connect_bd_net failed: $result"
  }
}

proc uz_pw_connect_intf_pair_if_unconnected {source_pin sink_pin} {
  set source [get_bd_intf_pins -quiet $source_pin]
  set sink [get_bd_intf_pins -quiet $sink_pin]
  if {[llength $source] == 0} {
    puts "WARNING: Source interface pin not found: $source_pin"
    return
  }
  if {[llength $sink] == 0} {
    puts "WARNING: Sink interface pin not found: $sink_pin"
    return
  }

  set source_nets [get_bd_intf_nets -quiet -of_objects $source]
  set sink_nets [get_bd_intf_nets -quiet -of_objects $sink]
  foreach source_net $source_nets {
    if {[lsearch -exact $sink_nets $source_net] >= 0} {
      return
    }
  }

  foreach sink_net $sink_nets {
    catch {delete_bd_objs $sink_net}
  }
  connect_bd_intf_net $source $sink
}

proc uz_pw_connect_intf_port_to_pin_if_unconnected {source_port sink_pin} {
  set source [get_bd_intf_ports -quiet $source_port]
  set sink [get_bd_intf_pins -quiet $sink_pin]
  if {[llength $source] == 0} {
    puts "WARNING: Source interface port not found: $source_port"
    return
  }
  if {[llength $sink] == 0} {
    puts "WARNING: Sink interface pin not found: $sink_pin"
    return
  }

  set source_nets [get_bd_intf_nets -quiet -of_objects $source]
  set sink_nets [get_bd_intf_nets -quiet -of_objects $sink]
  foreach source_net $source_nets {
    if {[lsearch -exact $sink_nets $source_net] >= 0} {
      return
    }
  }

  foreach sink_net $sink_nets {
    catch {delete_bd_objs $sink_net}
  }
  connect_bd_intf_net $source $sink
}

proc uz_pw_connect_pin_pair_if_unconnected {source_pin sink_pin} {
  set source [get_bd_pins -quiet $source_pin]
  set sink [get_bd_pins -quiet $sink_pin]
  if {[llength $source] == 0} {
    puts "WARNING: Source pin not found: $source_pin"
    return
  }
  if {[llength $sink] == 0} {
    puts "WARNING: Sink pin not found: $sink_pin"
    return
  }

  set source_nets [get_bd_nets -quiet -of_objects $source]
  set sink_nets [get_bd_nets -quiet -of_objects $sink]
  foreach source_net $source_nets {
    if {[lsearch -exact $sink_nets $source_net] >= 0} {
      return
    }
  }

  foreach sink_net $sink_nets {
    uz_pw_try_disconnect_bd_net $sink_net $sink
  }

  uz_pw_try_connect_bd_net $source $sink
}

proc uz_pw_connect_pins_to_shared_net {pin_paths} {
  set pins {}
  foreach pin_path $pin_paths {
    set pin [get_bd_pins -quiet $pin_path]
    if {[llength $pin] == 0} {
      puts "WARNING: Shared-net pin not found: $pin_path"
      continue
    }
    lappend pins $pin
  }
  if {[llength $pins] < 2} {
    return
  }

  # Hierarchical pins have a net on each side (outer and inner). The shared net must live at the
  # hierarchy level that all pins can reach: e.g. DataMover/ADC_A1 (hier pin) + AXI2TCM_0/DATA_IN
  # meet inside DataMover, uz_system/trigger_conversions + uz_analog_adapter/TRIGGER_CNV meet at
  # the top. Selecting the wrong side and connecting by the short NAME made connect_bd_net fail
  # ("Cannot find parent cell") and left e.g. AXI2TCM_0/DATA_IN without a driver.
  set scope [uz_pw_shared_net_scope $pins]
  set selected_net ""
  foreach pin $pins {
    set nets [uz_pw_shared_net_candidates $pin $scope]
    if {[llength $nets] > 0} {
      set selected_net [lindex $nets 0]
      break
    }
  }

  if {$selected_net eq ""} {
    uz_pw_try_connect_bd_net {*}$pins
    return
  }

  foreach pin $pins {
    set already_connected 0
    foreach net [uz_pw_shared_net_candidates $pin $scope] {
      if {$net eq $selected_net} {
        set already_connected 1
      }
    }
    if {!$already_connected} {
      uz_pw_try_connect_bd_net -net $selected_net $pin
    }
  }
}

proc uz_pw_bd_parent_path {path} {
  set index [string last "/" $path]
  if {$index <= 0} {
    return ""
  }
  return [string range $path 0 [expr {$index - 1}]]
}

# Hierarchy levels on which a pin can join a net: the level of its cell, plus the inside of the
# cell when the cell is a hierarchy.
proc uz_pw_pin_net_scopes {pin} {
  set cell [get_bd_cells -quiet -of_objects $pin]
  if {[llength $cell] == 0} {
    return [list [uz_pw_bd_parent_path $pin]]
  }
  set scopes [list [uz_pw_bd_parent_path $cell]]
  if {[get_property TYPE $cell] eq "hier"} {
    lappend scopes $cell
  }
  return $scopes
}

proc uz_pw_shared_net_scope {pins} {
  set common [uz_pw_pin_net_scopes [lindex $pins 0]]
  foreach pin [lrange $pins 1 end] {
    set next {}
    foreach scope [uz_pw_pin_net_scopes $pin] {
      if {[lsearch -exact $common $scope] >= 0} {
        lappend next $scope
      }
    }
    set common $next
  }
  if {[llength $common] == 0} {
    return "?"
  }
  return [lindex $common end]
}

proc uz_pw_shared_net_candidates {pin scope} {
  set result {}
  foreach net [concat [get_bd_nets -quiet -of_objects $pin] [get_bd_nets -quiet -boundary_type lower -of_objects $pin]] {
    if {$scope eq "?" || [uz_pw_bd_parent_path $net] eq $scope} {
      if {[lsearch -exact $result $net] < 0} {
        lappend result $net
      }
    }
  }
  return $result
}

proc uz_pw_connect_net_if_unconnected {source_pin sink_pin} {
  set source [get_bd_pins -quiet $source_pin]
  set sink [get_bd_pins -quiet $sink_pin]
  if {[llength $source] == 0} {
    puts "WARNING: Source pin not found: $source_pin"
    return
  }
  if {[llength $sink] == 0} {
    puts "WARNING: Sink pin not found: $sink_pin"
    return
  }
  set source_nets [get_bd_nets -quiet -of_objects $source]
  set sink_nets [get_bd_nets -quiet -of_objects $sink]
  if {[llength $source_nets] == 0 && [llength $sink_nets] == 0} {
    uz_pw_try_connect_bd_net $source $sink
    return
  }
  if {[llength $source_nets] > 0 && [llength $sink_nets] == 0} {
    set net_name [get_property NAME [lindex $source_nets 0]]
    uz_pw_try_connect_bd_net -net $net_name $sink
    return
  }
  if {[llength $source_nets] == 0 && [llength $sink_nets] > 0} {
    set net_name [get_property NAME [lindex $sink_nets 0]]
    uz_pw_try_connect_bd_net -net $net_name $source
    return
  }
  if {[lindex $source_nets 0] ne [lindex $sink_nets 0]} {
    puts "Refreshing stale net on $sink_pin"
    uz_pw_try_disconnect_bd_net [lindex $sink_nets 0] $sink
    set net_name [get_property NAME [lindex $source_nets 0]]
    uz_pw_try_connect_bd_net -net $net_name $sink
  }
}

proc uz_pw_connect_upper_boundary_net_if_unconnected {source_pin sink_pin} {
  set source [get_bd_pins -quiet $source_pin]
  set sink [get_bd_pins -quiet $sink_pin]
  if {[llength $source] == 0 || [llength $sink] == 0} {
    puts "WARNING: Could not connect upper boundary net from $source_pin to $sink_pin"
    return
  }
  uz_pw_try_connect_bd_net -boundary_type upper $source $sink
}

proc uz_pw_connect_port_if_unconnected {source_pin port_name} {
  set source [get_bd_pins -quiet $source_pin]
  if {[llength $source] == 0} {
    puts "WARNING: Source pin not found: $source_pin"
    return
  }
  set old_instance [current_bd_instance .]
  current_bd_instance [get_bd_cells /]
  set port [get_bd_ports -quiet $port_name]
  current_bd_instance $old_instance
  if {[llength $port] == 0} {
    puts "WARNING: Port not found: $port_name"
    return
  }

  set source_nets [get_bd_nets -quiet -of_objects $source]
  set port_nets [get_bd_nets -quiet -of_objects $port]
  if {[llength $source_nets] == 0 && [llength $port_nets] == 0} {
    uz_pw_try_connect_bd_net $source $port
    return
  }
  if {[llength $source_nets] > 0 && [llength $port_nets] == 0} {
    set net_name [get_property NAME [lindex $source_nets 0]]
    uz_pw_try_connect_bd_net -net $net_name $port
    return
  }
  if {[llength $source_nets] == 0 && [llength $port_nets] > 0} {
    set net_name [get_property NAME [lindex $port_nets 0]]
    uz_pw_try_connect_bd_net -net $net_name $source
    return
  }
  if {[lindex $source_nets 0] ne [lindex $port_nets 0]} {
    puts "Refreshing stale net on port $port_name"
    uz_pw_try_disconnect_bd_net [lindex $port_nets 0] $port
    set net_name [get_property NAME [lindex $source_nets 0]]
    uz_pw_try_connect_bd_net -net $net_name $port
  }
}

proc uz_pw_get_bd_port_from_root {port_name} {
  set old_instance [current_bd_instance .]
  current_bd_instance [get_bd_cells /]
  set port [get_bd_ports -quiet $port_name]
  current_bd_instance $old_instance
  return $port
}

proc uz_pw_connect_port_to_pin_if_unconnected {port_name sink_pin} {
  set source [uz_pw_get_bd_port_from_root $port_name]
  set sink [get_bd_pins -quiet $sink_pin]
  if {[llength $source] == 0} {
    puts "WARNING: Source port not found: $port_name"
    return
  }
  if {[llength $sink] == 0} {
    puts "WARNING: Sink pin not found: $sink_pin"
    return
  }
  uz_pw_try_connect_bd_net $source $sink
}

proc uz_pw_connect_pin_to_port_if_unconnected {source_pin port_name} {
  set source [get_bd_pins -quiet $source_pin]
  set sink [uz_pw_get_bd_port_from_root $port_name]
  if {[llength $source] == 0} {
    puts "WARNING: Source pin not found: $source_pin"
    return
  }
  if {[llength $sink] == 0} {
    puts "WARNING: Sink port not found: $port_name"
    return
  }
  uz_pw_try_connect_bd_net $source $sink
}

proc uz_pw_set_property_if_objects {property_name property_value objects label} {
  if {[llength $objects] == 0} {
    puts "WARNING: Could not set $property_name on $label because no object was found"
    return
  }
  set_property $property_name $property_value $objects
}

proc uz_pw_constraint_base_dir {constraint_names} {
  foreach constraint_name $constraint_names {
    set constraint_file [get_files -quiet $constraint_name]
    if {[llength $constraint_file] > 0} {
      return [file dirname [lindex $constraint_file 0]]
    }
  }
  return ""
}

proc uz_pw_find_or_add_constraint {constraint_name constraint_names} {
  set constraint_file [get_files -quiet $constraint_name]
  if {[llength $constraint_file] > 0} {
    return $constraint_file
  }

  set base_dir [uz_pw_constraint_base_dir $constraint_names]
  if {$base_dir eq ""} {
    puts "WARNING: Could not find a constraint directory for $constraint_name"
    return {}
  }

  set candidate_path [file normalize [file join $base_dir $constraint_name]]
  if {[file exists $candidate_path]} {
    puts "Adding constraint file $candidate_path"
    add_files -fileset constrs_1 $candidate_path
    return [get_files -quiet $constraint_name]
  }

  puts "WARNING: Could not find $constraint_name"
  return {}
}

proc uz_pw_disable_slot_constraints {slot constraint_names} {
  puts "Disabling adapter constraints for slot ${slot}"
  foreach constraint_name $constraint_names {
    set constraint_file [get_files -quiet $constraint_name]
    if {[llength $constraint_file] > 0} {
      uz_pw_set_property_if_objects is_enabled false $constraint_file $constraint_name
    }
  }
}

proc uz_pw_apply_slot_constraints {slot constraint_names enable_constraint_names} {
  puts "Switching adapter constraints for slot ${slot}"
  uz_pw_disable_slot_constraints $slot $constraint_names

  foreach constraint_name $enable_constraint_names {
    set constraint_file [uz_pw_find_or_add_constraint $constraint_name $constraint_names]
    if {[llength $constraint_file] > 0} {
      uz_pw_set_property_if_objects is_enabled true $constraint_file $constraint_name
    }
  }
}
