.. _tcl_scripts:

===========
Tcl Scripts
===========

Xilinx uses Tcl to control vivado and vitis by script.
See Xilinx `UG835 <https://www.xilinx.com/support/documentation/sw_manuals/xilinx2020_1/ug835-vivado-tcl-commands.pdf>`_, `UG1416 <https://www.xilinx.com/html_docs/xilinx2020_1/vitis_doc/upu1569395223804.html>`_ and `UG1400 <https://www.xilinx.com/support/documentation/sw_manuals/xilinx2019_2/ug1400-vitis-embedded.pdf>`_ for reference.
All Tcl scripts of the UltraZohm Community are located in the ``ultrazohm_sw`` repository in the folder ``tcl_scripts``.
The three different kinds of Tcl scripts are differentiated by prefix:

* ci\_ marks scripts that are used for continuous integration
* vivado\_ marks scripts for Vivado
* vitis\_ marks scripts for Vitis

The Vivado scripts can be called from Vivado Tcl console (``Window -> Tcl console`` in Vivado) or choose a Tcl script (``Tools -> Run Tcl script...``) as well as the command line in batch mode on linux:

::

  vivado -nolog -nojournal -mode batch -source $NAME.tcl

The ``settings64.sh`` might need to be executed if vivado is not on path after a boot of the system.
The path depends on your install location (e.g. ``/opt/`` instead of ``/tools/``).

::

  source /tools/Xilinx/Vivado/2020.1/settings64.sh

The Vitis scripts can be called from the XSCT console from Vitis (see :ref:`vitis_gen_workspace_tcl`) or from the command line:

::

  xsct $NAME.tcl

The ``settings64.sh`` might need to be executed if Vitis is not on path after a boot of the system.
The path depends on your install location (e.g. ``/opt/`` instead of ``/tools/``).

::

  source /tools/Xilinx/Vitis/2020.1/settings64.sh

ci\_
****

The CI scripts draw from `this tutorial <https://vhdlwhiz.com/jenkins-for-fpga#vivado-gui-projects-in-batch-mode>`_.

ci_generate_bitstream.tcl
-------------------------

Opens the ``ultrazohm.xpr`` Vivado project and runs the design flow to ``write_bitstream``.
Returns ``0`` if successful and ``1`` if not.

vivado\_
********

.. _vivado_export_xsa_tcl:

vivado_export_xsa.tcl
---------------------

Exports the Bitstream (``.xsa`` file) to the folder in which Vitis expects the current Bitstream (``ultrazohm_sw/vitis/vivado_exported_xsa``).
Usage:

Export Bitstream Tcl script
---------------------------

A Tcl script can be added to the Vivado icons to automate the process of exporting the Bitstream since it is a common task.

- ``Tools -> Custom Commands -> Customize Commands``
- Click on the `plus` and enter a name, e.g., export_xsa
- Click on ``Source Tcl file``
- Path: ``~/ultrazohm/ultrazohm_sw/tcl_scripts/vivado_export_xsa.tcl``
- Click ok

.. image:: https://images2.imgbox.com/20/97/ltbV6vKQ_o.gif

vitis\_
*******

.. _vitis_update_platform_tcl:

vitis_update_platform.tcl
-------------------------

Updates the Vitis workspace after the platform, i.e., the bitstream and the ``.xsa`` file have changed.
Usage:

- Open Vitis or launch Vitis from Vivado (``Tools -> Launch Vitis IDE``)
- Choose the workspace
- Path: ``~/ultrazohm/ultrazohm_sw/vitis/workspace``
- Open the XSCT Console in Vitis: ``Window -> Show view... -> XSCT Console``
- Type the following commands

::

   cd [getws]

::

   source {../../tcl_scripts/vitis_update_platform.tcl}

.. _vitis_gen_workspace_tcl:

vitis_generate_UltraZohm_workspace.tcl
--------------------------------------

Generates the Vitis Platform workspace for the UltraZohm.
Usage:

- Open Vitis or launch Vitis from Vivado (``Tools -> Launch Vitis IDE``)
- Choose the workspace
- Path: ``~/ultrazohm/ultrazohm_sw/vitis/workspace``
- Open the XSCT Console in Vitis: ``Window -> Show view... -> XSCT Console``
- Type the following commands

::

   cd [getws]

::

   source {../../tcl_scripts/vitis_generate_UltraZohm_workspace.tcl}

.. _vitis_patch_freertos_bsp_tcl:

vitis_patch_UltraZohm_freertos_bsp.tcl
--------------------------------------

The FreeRTOS port of Vitis 2022.2 for the A53 lacks ``portMEMORY_BARRIER``, and without it the A53 can freeze under network load.
This script adds the define to the FreeRTOS BSP and checks that the compiled kernel has it.
You do not run it yourself: ``vitis_generate_UltraZohm_workspace.tcl``, ``vitis_update_platform.tcl`` and ``vitis_headless.tcl`` use it.

Vitis removes the define when it regenerates the BSP, e.g. after you change the BSP settings in the Vitis GUI.
You then get one of these errors:

- The FreeRTOS application does not compile: ``FreeRTOS BSP without portMEMORY_BARRIER``.
- The launch (``vitis_debug_run_UltraZohm.tcl``) stops before it programs the UltraZohm, because ``FreeRTOS.elf`` is built without the define.

A workspace generated with an older version of the scripts stops the launch in the same way.
To fix the workspace, run :ref:`vitis_update_platform.tcl <vitis_update_platform_tcl>`.
``build``, ``build-clean`` and ``flash`` of ``ultrazohm-cli`` and ``vitis_headless.tcl`` fix the workspace themselves.

If another process blocks a build step, the scripts repeat the step after 30 s, with at most 4 attempts per step.


.. _vitis_debug_run_ultrazohm_tcl:

vitis_debug_run_UltraZohm.tcl
-----------------------------

Programs the UltraZohm over JTAG and starts FreeRTOS on the A53 and Baremetal on the R5.
You do not run it yourself: the launch configurations of Vitis, ``ultrazohm-cli flash`` and ``vitis_headless.tcl`` source it.

Before the script connects, it makes sure that the hardware server (``hw_server``) has no GDB ports.
``hw_server`` opens one GDB port per processor architecture next to its JTAG port 3121: port 3000 for the R5 and port 3001 for the A53.
Any TCP connection to such a port halts the processors of that architecture, even if the connection sends no data.
They stay halted after the connection closes.
The ports accept connections from other PCs, so a port scan in your network halts both processors of a running UltraZohm.
The control loop then stops, and the PWM outputs keep their last duty cycles.

The script handles the hardware server on port 3121 as follows:

.. list-table::
   :header-rows: 1
   :widths: 45 55

   * - Hardware server
     - Action and message
   * - None runs
     - Starts ``hw_server`` with ``-p0``, which opens no GDB ports. ``INFO: Started hw_server without GDB ports.``
   * - Without GDB ports
     - Uses it. ``INFO: hw_server has no GDB ports.``
   * - With GDB ports, used by this launch only
     - Ends it and starts one with ``-p0``. ``INFO: Started hw_server without GDB ports.``
   * - With GDB ports, used by another program, e.g. the Vivado hardware manager
     - Uses it. ``WARNING: hw_server keeps its GDB ports. It is in use by: vivado.exe.``

The hardware server that the script starts ends 10 s after its last client disconnects.
Vitis and the Vivado hardware manager work with a hardware server without GDB ports.

If you get the warning, close the ports as follows:

#. Close the programs that the warning names. In Vivado, close the hardware manager.
#. Launch again.
   Expected: ``INFO: Started hw_server without GDB ports.``
   If the warning appears again, it names the programs that still use the hardware server.
#. Open the programs again. They use the running hardware server.

To check the ports yourself, run this in PowerShell:

.. code-block:: powershell

   Get-NetTCPConnection -State Listen | Where-Object LocalPort -in 3000,3001,3002,3003

No output means that no GDB port is open.

Set the environment variable ``UZ_KEEP_GDB_PORTS`` to any value to skip the check.
Use it only if a debugger has to attach through the GDB ports.
The Debug action of the UltraZohm VS Code extension sets it.

Limits:

- The check runs on Windows. On Linux, the script prints a warning: start the hardware server with ``hw_server -p0`` before the launch.
- The Vivado hardware manager starts a hardware server with GDB ports if none runs. Launch the UltraZohm first, or start ``hw_server -p0`` first.
- The script checks the hardware server of this PC on port 3121 only.
- Attach debugger of the VS Code extension needs the GDB ports. It waits up to 15 s for a hardware server without GDB ports to end, then starts its own. It fails while Vitis or Vivado uses that server: close the program and attach again.

Command-line workspace operations
---------------------------------

``vitis_headless.tcl`` is the shared XSCT entry point for workspace generation, building, and JTAG programming.
The Makefile and Windows batch wrappers in ``vitis/`` delegate to it.
It resolves the workspace relative to its own location, so callers can use an absolute script path from any working directory.
It rejects any XSCT other than Vitis 2022.2 before it touches the workspace.

With Vitis 2022.2's ``xsct`` on ``PATH``, run from the repository root:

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

On Windows, use ``xsct.bat`` if required by the command shell.
No Bash or Make installation is needed for direct XSCT invocation.
Native Windows build and hardware programming still require validation.

Windows convenience wrappers are also available.
From the repository root in Command Prompt:

.. code-block:: bat

   vitis\run_generate_workspace.bat
   vitis\open_workspace.bat
   vitis\build_and_flash.bat

The first creates/builds an empty workspace and opens Vitis (``generate-open``).
The second opens an existing workspace.
The third incrementally builds, then programs and runs over JTAG (``flash``), defaulting to ``Run_UltraZohm``; this profile can also be passed explicitly.
``build``, ``build-clean`` and ``flash`` repeat a build step that another process blocks, see :ref:`vitis_patch_freertos_bsp_tcl`.
Before programming, ``flash`` checks ``FreeRTOS.elf`` for the ``portMEMORY_BARRIER`` patch like the launch configurations of Vitis.
Close Vitis before building/flashing.
The wrappers locate the Tcl script relative to themselves and forward its exit status.
They run the launcher named by the ``XSCT`` environment variable, else ``xsct.bat`` on ``PATH``, else ``C:\Xilinx\Vitis\2022.2\bin\xsct.bat``.
Started from Explorer or PowerShell, they wait for a key press before the window closes.
In PowerShell, prefix the commands with ``.\``.

``generate`` creates and builds an empty workspace; only the placeholder file ``create_Vitis_workspace_here.txt`` may already exist.
``generate-open`` also starts the GUI after successful generation.
``open`` launches the GUI for an existing workspace.
Both GUI actions require ``vitis`` on ``PATH`` and return after launching it.

``flash`` (also accepted as ``run``) incrementally builds first, then programs and runs through JTAG using the existing ``Run_UltraZohm`` profile.
It does not write persistent flash storage.
Debug profiles require the Vitis GUI.
Build or programming failures return a nonzero status.
Programming requires the vendor environment (including ``XILINX_VITIS``), JTAG drivers, and a local hardware server at ``127.0.0.1:3121``.

Ubuntu users can use the convenience Makefile:

.. code-block:: bash

   make -C vitis generate
   make -C vitis build
   make -C vitis flash
   make -C vitis open

``generate-open``, ``run``, and ``build-run`` are also available.
``XSCT`` can select another executable and ``PROFILE`` defaults to ``Run_UltraZohm``.
Close Vitis before modifying the workspace and do not run separate workspace operations concurrently.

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
