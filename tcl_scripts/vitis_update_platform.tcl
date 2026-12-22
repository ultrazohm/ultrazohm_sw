###########################################################################
# Copyright 2021 Eyke Liegmann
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
# See the License for the specific language governing permissions and limitations under the License.
#
#
# execute in XSCT console in Vitis workspace
#	cd [getws] 
#	source {../../tcl_scripts/vitis_update_platform.tcl}
#
# XSCT Programming Reference
# https://www.xilinx.com/html_docs/xilinx2020_1/vitis_doc/
###########################################################################

# Capture the script directory at source time (info script is only valid here,
# not inside a proc invoked later) so shared helpers can be sourced reliably.
set ::uz_vitis_script_dir [file dirname [file normalize [info script]]]


proc vitis_main {} {

set WS_PATH [getws]
cd $WS_PATH
cd ..
set FOLDER_PATH [pwd]
cd $WS_PATH

# portMEMORY_BARRIER patch of the FreeRTOS BSP and the build helpers
source [file join $::uz_vitis_script_dir vitis_patch_UltraZohm_freertos_bsp.tcl]
# uz_vitis_apply_freertos_bsp_runtime_settings
source [file join $::uz_vitis_script_dir vitis_configure_UltraZohm_bsp_settings.tcl]

set PLATFORM_NAME 	UltraZohm
set XSA_FOLDER 		$FOLDER_PATH/vivado_exported_xsa

#####################################################
puts "Info (UltraZohm): Chose active platform"
platform active $PLATFORM_NAME

#####################################################
puts "Info (UltraZohm): Import new xsa hardware file from:"
puts "Info (UltraZohm): $XSA_FOLDER"
if {[catch {set XSA_FILES [glob -join -dir ${XSA_FOLDER} *.xsa]} ]} {puts "Error:(UltraZohm) update of ${PLATFORM_NAME} failed: .xsa does not exist in ${XSA_FOLDER}."}
#
set XSA_FILE [lindex $XSA_FILES 0]
puts "WARNING (UltraZohm): Make sure there is only one xsa file in ${XSA_FOLDER} "
puts "Info (UltraZohm): using $XSA_FILE"
platform config -updatehw $XSA_FILE

#####################################################
puts "Info (UltraZohm): Regenerate FreeRTOS_domain BSP"
domain active FreeRTOS_domain
# the .xsa re-import resets these BSP settings
uz_vitis_apply_freertos_bsp_runtime_settings
platform write
# uz_vitis_generate_platform inserts portMEMORY_BARRIER right before the platform build.
uz_vitis_bsp_regenerate $WS_PATH FreeRTOS_domain

#####################################################
puts "Info (UltraZohm): Regenerate Baremetal_domain BSP"
uz_vitis_bsp_regenerate $WS_PATH Baremetal_domain

#####################################################
#puts "Info (UltraZohm): Regenerate FSBL_domain BSP"
#domain active FSBL_domain
#bsp regenerate

#####################################################
puts "Info (UltraZohm): generate Platform project"
uz_vitis_generate_platform $WS_PATH

#####################################################
# clean up stale _ide folders - see Issue #353 in uz_sw
  foreach d [list \
      [file join $WS_PATH Baremetal _ide] \
      [file join $WS_PATH FreeRTOS _ide] \
  ] {
      if {[file isdirectory $d]} {
          if {![catch {file delete -force -- $d}]} {
              puts "Info (UltraZohm): removed stale folder $d"
          }
      }
  }

#####################################################
puts "Info (UltraZohm): build all application projects"

puts "==========================================================================="
puts "Info (UltraZohm): if Vitis stalls, restart Vitis and run this script again"
puts "==========================================================================="

uz_vitis_build_apps $WS_PATH

puts "==========================================================================="
puts "Info (UltraZohm): vitis_update_platform.tcl script finished successfully"
puts "==========================================================================="


}

vitis_main
