# Batch entry point for Vitis 2022.2. Pass arguments as argv, not Tcl source text.
set script_dir [file dirname [file normalize [info script]]]
if {[info exists ::env(UZ_WORKSPACE_ROOT)]} {
    set workspace [file normalize [file join $::env(UZ_WORKSPACE_ROOT) vitis/workspace]]
} else {
    set workspace [file normalize [file join $script_dir ../vitis/workspace]]
}

# Keep this at global scope: the existing launch wrappers use global variables.
if {[catch {
    set requested_action [lindex $argv 0]
    set action $requested_action
    if {$action ni {build build-clean run flash program-built generate generate-open open}} {
        error "Usage: xsct vitis_headless.tcl {generate|generate-open|open|build|build-clean|flash|run|program-built} ?Run_UltraZohm?"
    }
    if {$action eq "flash"} { set action run }
    set profile Run_UltraZohm
    if {$action in {run program-built}} {
        if {[llength $argv] > 2} { error "Expected run or flash with at most one profile" }
        if {[llength $argv] == 2} { set profile [lindex $argv 1] }
        if {$profile ne "Run_UltraZohm"} {
            error "Unsupported headless profile: $profile. Use Vitis for Debug profiles."
        }
    } elseif {[llength $argv] != 1} {
        error "Unexpected arguments for $action"
    }

    # Resolve the GUI before generating anything. auto_execok also handles the
    # Windows batch launcher; expanding a Tcl list preserves paths with spaces.
    if {$action in {open generate-open}} {
        if {$::tcl_platform(os) eq "Linux"} {
            if {![info exists ::env(NO_DISP)] || $::env(NO_DISP) ne "1" ||
                ![info exists ::env(DISPLAY)] || $::env(DISPLAY) eq "" ||
                [catch {exec xlsclients}]} {
                error "Opening Vitis requires xsct -nodisp with a usable desktop DISPLAY and xlsclients. For SSH batch operation, use generate without --open."
            }
        }
        set vitis_launcher [auto_execok vitis]
        if {$vitis_launcher eq ""} { error "vitis not found on PATH" }
    }
    if {$action in {generate generate-open}} {
        # Check before setws: XSCT itself may populate workspace metadata.
        file mkdir $workspace
        foreach path [glob -nocomplain -directory $workspace * .*] {
            set name [file tail $path]
            if {$name in {. ..}} { continue }
            if {$name eq "create_Vitis_workspace_here.txt" && [file isfile $path]} { continue }
            error "Workspace is not empty: $path. Use an empty workspace for generation."
        }
    } elseif {$action eq "open"} {
        if {![file isdirectory $workspace]} { error "Workspace folder not found: $workspace" }
    } else {
        foreach project {UltraZohm Baremetal FreeRTOS} {
            if {![file isdirectory [file join $workspace $project]]} {
                error "Missing project $project. Run the generate action first."
            }
        }
    }
    if {$action ne "open"} { setws $workspace }
    cd $workspace
    # Public flash/run commands build first. The service uses program-built only
    # after a successful build and validation of its captured firmware headers.
    # Vitis/make track changed sources and headers; clean only on request.
    if {$action in {build build-clean run}} {
        source [file join $script_dir vitis_incremental.tcl]
        set stamp [file join $workspace .ultrazohm-build-state]
        set signature [uz_build_signature $workspace $script_dir]
        set use_make [expr {$action ne "build-clean" && [uz_can_make $workspace $signature $stamp]}]
        # Never reuse a state from a failed or interrupted build.
        file delete -force $stamp
        if {$use_make} {
            set changes 0
            foreach application {Baremetal FreeRTOS} {
                if {[uz_make_needs_build [file join $workspace $application Debug]]} {
                    set changes 1
                }
            }
            if {$changes} {
                puts "changes found, building"
                foreach application {Baremetal FreeRTOS} {
                    puts "Incremental build: $application"
                    exec make -C [file join $workspace $application Debug] all >@stdout 2>@stderr
                }
            } else {
                puts "no changes found"
            }
        } else {
            if {$action eq "build-clean"} {
                puts "clean build requested, building"
            } else {
                puts "changes found, building"
            }
            source [file join $script_dir vitis_patch_UltraZohm_freertos_bsp.tcl]
            # The active platform is needed by the platform commands below and by
            # a platform build after a failed application build.
            platform active UltraZohm
            # A BSP build that failed in an earlier session leaves no exported
            # platform, and every "app" command then stops with an error.
            if {![file isfile [file join $workspace UltraZohm export UltraZohm UltraZohm.xpfm]]} {
                puts "exported platform missing, building the platform"
                uz_vitis_generate_platform $workspace
            }
            # Launch scripts load Debug/*.elf even in RUN mode.
            foreach application {Baremetal FreeRTOS} {
                if {[app config -name $application build-config] ne "Debug"} {
                    app config -name $application build-config Debug
                }
            }
            if {$action eq "build-clean"} {
                foreach application {Baremetal FreeRTOS} {
                    app clean -name $application
                }
                platform clean
                # Build the platform here instead of leaving it to "app build":
                # this inserts portMEMORY_BARRIER into the FreeRTOS BSP, also of a
                # workspace generated by older scripts, and checks the kernel
                # library. See vitis_patch_UltraZohm_freertos_bsp.tcl.
                uz_vitis_generate_platform $workspace
            }
            # Named application builds let Vitis check platform dependencies. The
            # -all workspace build also packages system projects; JTAG needs only
            # the ELFs and bitstream, not BOOT.BIN. Do not force platform generation.
            # "app build" rebuilds the BSPs first if needed, and if that fails (e.g.
            # on a BSP header held open by another process) it only prints the
            # error and leaves the old ELFs in place. uz_vitis_build_apps deletes
            # each ELF before the build and repeats a build that produced none
            # with a freshly generated platform; a compiler or linker error stops
            # the build at once, with the output of make.
            uz_vitis_build_apps $workspace {Baremetal FreeRTOS}
        }
        foreach application {Baremetal FreeRTOS} {
            set elf [file join $workspace $application Debug ${application}.elf]
            if {![file isfile $elf]} { error "Build did not produce $elf" }
        }
        uz_save_build_signature $stamp [uz_build_signature $workspace $script_dir]
        puts "UltraZohm applications built successfully."
    }
    switch -- $action {
        generate - generate-open {
            source [file join $script_dir vitis_generate_UltraZohm_workspace.tcl]
        }
        run - program-built {
            # Use the same wrapper as the corresponding checked-in .launch file.
            # Add future debug profiles here together with debugger session handling.
            switch -- $profile {
                Run_UltraZohm { set launch_script vitis_run_freertos_baremetal_fpga.tcl }
                default { error "Unsupported headless profile: $profile" }
            }
            # Fail before connecting/resetting hardware if build artifacts are missing.
            foreach relative_path {
                Baremetal/Debug/Baremetal.elf FreeRTOS/Debug/FreeRTOS.elf
                UltraZohm/hw/psu_init.tcl
            } {
                if {![file isfile $relative_path]} { error "Missing $relative_path. Build the workspace first." }
            }
            if {[llength [glob -nocomplain UltraZohm/hw/*.bit]] != 1} {
                error "Expected exactly one bitstream in UltraZohm/hw."
            }
            if {![info exists ::env(XILINX_VITIS)]} { error "XILINX_VITIS is not set." }
            foreach utility {zynqmp_utils.tcl fsbl.tcl} {
                set path [file join $::env(XILINX_VITIS) scripts/vitis/util $utility]
                if {![file isfile $path]} { error "Missing Vitis utility: $path" }
            }
            source [file join $script_dir $launch_script]
            disconnect
        }
    }
    if {$action in {open generate-open}} {
        puts "Opening Vitis workspace: $workspace"
        # Return and release XSCT's workspace before the GUI uses it.
        exec {*}$vitis_launcher -workspace $workspace >@stdout 2>@stderr &
    }
    if {[info exists ::env(UZ_VITIS_COMPLETION)]} {
        set receipt [open $::env(UZ_VITIS_COMPLETION) w]
        puts -nonewline $receipt $requested_action
        close $receipt
    }
} message options]} {
    puts stderr "ERROR: $message"
    puts stderr [dict get $options -errorinfo]
    exit 1
}
exit 0
