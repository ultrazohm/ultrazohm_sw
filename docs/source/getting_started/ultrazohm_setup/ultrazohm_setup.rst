.. _UltraZohmSetup:

===============
UltraZohm Setup
===============


Requirements
************

- Installed Xilinx toolchain (Vivado and Vitis)
- Installed Java 
- Vivado license
- Installed git
- Github account
- (Optional) Sourcetree

Aim
***

- Set up the physical connections of the UltraZohm
- :ref:`clone`
- Generate the bitstream with Vivado
- Generate the Vitis workspace
- Program the UltraZohm
- Debug the UltraZohm
- Connect the Javascope to the UltraZohm

.. _clone:

Clone the UltraZohm repositories
********************************

- Create a folder ``ultrazohm``
- Use Git Bash or a terminal to clone the repositories

::

   git clone https://github.com/ultrazohm/ultrazohm_sw.git


After executing the ``git clone`` command, the following directory structure exists.

::

  ./ultrazohm/
      ultrazohm_sw


.. image:: ./img_setup/1_folder_setup_gitclone.png


.. _gen_bitstream:

Generate the Bitstream with Vivado
**********************************

Open the block design
---------------------

To generate the bitstream in Vivado, open Vivado by double-clicking it.

- Open the project in ``File -> Project -> Open``
- Choose the file ``~/ultrazohm/ultrazohm_sw/vivado/project/ultrazohm.xpr``
- The project initializes
- Check if a valid Vivado license exists in ``Help -> Manage License -> View License Status``
- Click ``Open Block Design``
- The Block Design is opened (takes several minutes)

.. image:: ./img_open_block_design/1_open_project.png

.. image:: ./img_open_block_design/2_open_xpr.png

.. image:: ./img_open_block_design/3_init_project.png

.. image:: ./img_open_block_design/4_project_opened.png

.. image:: ./img_open_block_design/5_check_license.png

.. image:: ./img_open_block_design/6_license_manager.png

.. image:: ./img_open_block_design/7_open_block_design.png

.. image:: ./img_open_block_design/8_opened_block_design.png


Generate Bitstream
------------------

- Click on ``Generate Bitstream``
- Click ``Yes`` to launch synthesis and implementation
- Choose the number of CPU jobs/cores that should be used by Vivado (leave a few unused, e.g., for your OS etc.)
- Launch the run(s) by clicking ``OK``
- The bitstream is generated. This takes **20 to 60 minutes**, depending on your PC!
- Open the implemented design after the bitstream generation is completed

.. note::

  More CPU jobs decrease the time Vivado needs to generate the bitstream.
  However, Vivado requires more RAM for a higher number of jobs.
  If you run out of RAM and your OS writes to the disk (paging file or swap), decrease the number of jobs!


.. image:: ./img_gen_bitstream/1_gen_bitstream.png

.. image:: ./img_gen_bitstream/2_impl_results.png

.. image:: ./img_gen_bitstream/3_launch_run.png

.. image:: ./img_gen_bitstream/4_starts.png

.. image:: ./img_gen_bitstream/5_generated.png

.. image:: ./img_gen_bitstream/6_open_design.png



Export Bitstream via Tcl script
-------------------------------

A Tcl script can be added to the Vivado icons to automate the process of exporting the bitstream since it is a common task.

- ``Tools -> Custom Commands -> Customize Commands``
- Click on the `plus` and enter a name, e.g., export_xsa
- Click on ``Source Tcl file``
- Path: ``~/ultrazohm/ultrazohm_sw/tcl_scripts/vivado_export_xsa.tcl``
- Click OK

.. image:: https://images2.imgbox.com/20/97/ltbV6vKQ_o.gif

Export Bitstream manually (deprecated method)
---------------------------------------------

.. dropdown:: Show steps (collapsed by default)

   - Export the bitstream in ``File -> Export -> Export Hardware``
   - Choose ``Fixed``
   - Choose ``Include bitstream``
   - Choose the path to which the bitstream will be exported
   - Path: ``~/ultrazohm/ultrazohm_sw/vitis/vivado_exported_xsa``
   - Override the existing file
   - Vivado exports the file

   .. image:: ./img_exp_bit/1_export.png

   .. image:: ./img_exp_bit/2_export_fixed.png

   .. image:: ./img_exp_bit/3_inc_bitstream.png

   .. image:: ./img_exp_bit/4_choose_path.png

   .. image:: ./img_exp_bit/5_path.png

   .. image:: ./img_exp_bit/6_next.png

   .. image:: ./img_exp_bit/7_override.png

   .. image:: ./img_exp_bit/8_finish.png

   .. image:: ./img_exp_bit/9_load.png



.. _genvitis:

Generate the Vitis workspace
****************************

- See pictures below for all steps!
- Navigate to ``~/ultrazohm/ultrazohm_sw/vitis/software/Baremetal/src/uz``
- Check that the configuration in ``uz_global_configuration.h`` matches your setup (see :ref:`global_configuration` for details)

.. important:: You might have to adjust the UltraZohm version in ``uz_global_configuration.h`` by setting the define ``UZ_HARDWARE_VERSION`` to your version (e.g., ``2U``, ``3U``, ``4U``, ...)

- Open Vitis or launch Vitis from Vivado (``Tools -> Launch Vitis IDE``)
- Choose the workspace
- Path: ``~/ultrazohm/ultrazohm_sw/vitis/workspace``
- Open the XSCT Console in Vitis: ``Window -> Show view... -> XSCT Console``
- Type the following commands

::

   cd [getws]
   source {../../tcl_scripts/vitis_generate_UltraZohm_workspace.tcl}

- The script runs for several minutes
- The script displays `generate_UltraZohm_workspace.tcl script finished...`

.. image:: ./img_vitis_import/1_launch_vitis_vivado.png

.. image:: ./img_vitis_import/2_workspace.png

.. image:: ./img_vitis_import/4_xstc_console.png

.. note:: If the XSCT console is still not visible, press the *restore* button.

.. image:: ./img_vitis_import/5_build_workspace.png

.. image:: ./img_vitis_import/6_sucess.png

.. _vitis_restart_debug:

.. note:: After the script has finished and the workspace has been built, restart Vitis by clicking on ``File -> Restart`` . 
          This is recommended, because otherwise the pre-defined debug configurations are not visible.
          This is only necessary after the **initial build** of the workspace.
          For subsequent uses of the workspace, the debug configurations will be visible without additional steps.
 
          .. image:: ./img_vitis_import/7_restart.png  



Headless Vitis workflow (Linux)
*******************************

Source the Vitis 2022.2 ``settings64.sh`` so that ``vitis`` and ``hw_server`` are on ``PATH``.
``make`` runs the launcher named by ``XSCT``, else ``xsct`` on ``PATH``, else ``/tools/Xilinx/Vitis/2022.2/bin/xsct``.
Run the following commands from the repository root.
Close Vitis before modifying its workspace from the command line.

.. code-block:: bash

   # First use only: create and build an empty vitis/workspace, without a GUI.
   make -C vitis generate

   # Subsequent builds: platform/BSPs, all applications, and system projects.
   make -C vitis build

   # Start a local hardware server without GDB ports in another terminal if none is running.
   hw_server -p0

   # Build, then program the FPGA and download/start both processor applications.
   make -C vitis flash

``-p0`` keeps the GDB ports of the hardware server closed, see :ref:`vitis_debug_run_UltraZohm.tcl <vitis_debug_run_ultrazohm_tcl>`.

``build`` explicitly selects the ``Debug`` build configuration for Baremetal (R5_0) and FreeRTOS (A53_0), because the existing launch scripts load those ELF paths even in Run mode.
It uses the existing exported hardware; it does not run Vivado synthesis.
The workspace uses the checked-in FSBL binary, as configured by the workspace generator.

``make -C vitis flash`` always runs an incremental build of the platform and applications, including R5/Baremetal and A53/FreeRTOS, before programming.
Unchanged sources are not recompiled.
``run`` and ``build-run`` are aliases for ``flash``; direct invocation of the Tcl ``flash`` or ``run`` action also builds first.
It defaults to ``PROFILE=Run_UltraZohm`` and sources the same Tcl wrapper as ``vitis/software/Run_UltraZohm.launch``.
This resets the board, programs the FPGA, initializes the PS, and downloads and starts FreeRTOS and Baremetal via the local JTAG hardware server at ``127.0.0.1:3121``.
The download is volatile; it does not write QSPI flash or create an SD boot image.
Use one connected UltraZohm, as assumed by the existing target-selection script.

``Debug_UltraZohm`` and ``Debug_UltraZohm_fast_restart_PL_reset`` still require the Vitis GUI.
The headless launcher rejects these profiles until debugger session handling is implemented; it never silently substitutes Run mode.

``make -C vitis open`` opens the existing workspace.
``generate-open`` preserves the original generate-and-open workflow.
Generation refuses a nonempty workspace, except for ``create_Vitis_workspace_here.txt``.
The Ubuntu Makefile is a convenience wrapper around a shared Tcl entry point; Bash wrappers are not required.
Set ``XSCT`` to run a launcher outside ``PATH`` and the default install.

On Ubuntu or Windows, call the same Tcl entry point through XSCT directly.
From the repository root:

On Linux (GUI opening requires an existing desktop display):

.. code-block:: text

   xsct -norlwrap tcl_scripts/vitis_headless.tcl generate
   xsct -norlwrap tcl_scripts/vitis_headless.tcl build
   xsct -norlwrap tcl_scripts/vitis_headless.tcl flash Run_UltraZohm
   xsct -norlwrap -nodisp tcl_scripts/vitis_headless.tcl open

On native Windows:

.. code-block:: bat

   xsct.bat tcl_scripts/vitis_headless.tcl generate
   xsct.bat tcl_scripts/vitis_headless.tcl build
   xsct.bat tcl_scripts/vitis_headless.tcl flash Run_UltraZohm
   xsct.bat tcl_scripts/vitis_headless.tcl open

Use ``xsct.bat`` if required by your Windows command shell.
For other working directories, supply the absolute path to the Tcl script; workspace paths are resolved relative to that script.
``generate-open`` generates the workspace and then starts Vitis.
GUI actions require ``vitis`` on ``PATH`` and return after launching it; they do not wait for the GUI to close.

These scripts target Vitis 2022.2.
Programming also requires ``XILINX_VITIS`` to point to the installation containing its Tcl utility scripts.
Use the vendor environment setup and installed JTAG drivers.
Build and programming errors return a nonzero exit status; programming never proceeds after a failed build.
Do not run multiple workspace operations concurrently, including from separate terminals.
Native Windows build and hardware programming still require validation.


Physical Setup of the UltraZohm
*******************************

- Connect the UltraZohm to 230V AC 
- Connect the Ethernet to your PC
- Connect the USB (JTAG) to your PC
- For UltraZohm :ref:`carrier_board_rev03`: Plug an external stop or the external stop dummy into the front panel
- For UltraZohm :ref:`carrier_board_rev04` and newer: An external stop / dummy is not required
- Turn on the UltraZohm -- NB: See :ref:`here <hardware>` for important differences between an older (i.e., pre-Rev05) and newer (Rev05 ff.) system w.r.t. power-on/off
- All four LEDs are turned on

.. image:: ./img_physical/physical_setup.png

Program UltraZohm (Debug)
*************************

- Click on the red-marked windows to see the design perspective in Vitis.
- Click the arrow next to the debug-icon and choose ``Debug Configurations``.
- Choose the appropriate debug config.
  If the debug configurations are not visible, follow the advice :ref:`here <vitis_restart_debug>`.

.. note:: There are two different debug configurations:
   
          - To debug the code and use breakpoints, click on the debug-icon (red) and select the ``Debug_UltraZohm`` config.
          - To run the code and ignore all breakpoints, click on the run-icon (green) and select the ``Run_UltraZohm`` config.
          - :ref:`Vitis Programming Modes <vitis_programming_modes>` for more details about the different programming modes.     
 
          .. image:: ./img_debug/4_debug_buttons.png

- Click on ``Debug`` .
- After the first debug run, it is sufficient to click the debug-icon.
- Start all processors (click on the play button).

.. image:: ./img_debug/1_vitis_show_design.png

.. image:: ./img_debug/2_debug.png

.. image:: ./img_debug/3_start_debug.png


Javascope
*********

- Setup the network settings of the Ethernet adapter that is connected to the UltraZohm

::

   IP: 192.168.1.1
   Subnet-Mask: 255.255.255.0

- See :ref:`JavaScope`
- Go to the folder
- Start the Javascope

.. image:: https://images2.imgbox.com/99/98/KSNpOtWT_o.gif

Linux firmware display requirements
-----------------------------------

Batch firmware operations require xlsclients and, without a usable display,
Xvfb on the machine running XSCT. On Debian/Ubuntu install x11-utils and xvfb;
dbus-x11 provides the optional dbus-launch helper. Acquisition alone does not
need these tools. Native Windows needs no X11 packages or Linux launcher flags.
An attached laptop needs none of these firmware-host dependencies.

Use xsct -norlwrap for direct Linux batch execution. For Linux open and
generate-open, use xsct -norlwrap -nodisp with an existing desktop display.
ultrazohm-cli and Make targets select these flags automatically.
A temporary batch display cannot host a persistent Vitis GUI.

Start the ultrazohm-cli process normally over SSH after installing the dependencies; no xvfb-run wrapper is necessary.
Rebuild the checkout ultrazohm-cli and restart its ultrazohm-cli process to pick up launcher changes.
Failed generation can leave a partial workspace: preserve it before retrying in an empty workspace.
Inspect the job output and timestamp-matching vitis/workspace/IDE.log; Channel closed alone does not identify its cause.
