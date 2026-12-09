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
You do not need to run it yourself: ``vitis_generate_UltraZohm_workspace.tcl``, ``vitis_update_platform.tcl`` and ``vitis_headless.tcl`` use it.

Without the barrier, the compiler may optimize ``xTaskResumeAll`` so that it loops forever.
The FreeRTOS forum thread `Should the Microblaze FreeRTOS port define portMEMORY_BARRIER()? <https://forums.freertos.org/t/should-the-microblaze-freertos-port-define-portmemory-barrier/16704>`_ describes the same bug on the MicroBlaze port.
The FreeRTOS-Kernel pull request `Introduce portMEMORY_BARRIER for Microblaze port <https://github.com/FreeRTOS/FreeRTOS-Kernel/pull/621>`_ fixes it there.

Regenerating the BSP removes the define again, e.g. after changing the BSP settings in the Vitis GUI.
You then get one of these errors:

- The FreeRTOS application does not compile: ``FreeRTOS BSP without portMEMORY_BARRIER``.
- The launch (``vitis_debug_run_UltraZohm.tcl``) stops before programming the UltraZohm, because ``FreeRTOS.elf`` is built without the define.

A workspace generated with an older version of the scripts stops the launch in the same way.
To fix it, run ``vitis_update_platform.tcl``, or type in the XSCT console:

::

   cd [getws]
   source {../../tcl_scripts/vitis_patch_UltraZohm_freertos_bsp.tcl}
   platform active UltraZohm
   uz_vitis_generate_platform [getws]
   uz_vitis_build_apps [getws] FreeRTOS

Without the Vitis GUI, you do not need these commands.
``build``, ``build-clean`` and ``flash`` (``ultrazohm-cli``, or ``vitis_headless.tcl`` below) build the platform first if its FreeRTOS kernel lacks the define.

To start the UltraZohm anyway, create an empty file ``uz_start_without_memory_barrier.txt`` in ``ultrazohm_sw/vitis/workspace``.
The launch then only warns, and the A53 can freeze.
Delete the file once the workspace is fixed.

The workspace scripts build the platform and the applications with the procs of this script.
``vitis_headless.tcl`` does so whenever it builds with Vitis instead of the generated Makefiles (first build, added or removed source files, changed platform).
These builds behave as follows:

- A step that another process blocks is repeated after a pause of 30 s, with at most 4 attempts.
  This applies to ``bsp regenerate``, to the platform build and to the build of each application.
- After the last attempt, the script stops with the error of that attempt.
  Only ``bsp regenerate`` goes on with a warning, because the platform build generates missing BSP sources.
- A compiler or linker error stops the script at the first attempt.
  The script prints the compiler output, which ``app build`` of XSCT does not show.
- Each ELF is deleted before its build, so a failed build leaves no ELF of an earlier build.
- ``build``, ``build-clean`` and ``flash`` build the platform first if its export is missing.
  A BSP build that fails inside ``app build`` removes the exported platform file ``UltraZohm.xpfm``, and Vitis then refuses every application command.

Known issue of a workspace inside a folder that is open in VS Code with the C/C++ extension:

- Symptom: a script prints ``Error in deleting the directory`` or ``permission denied`` for a BSP file. If that leaves the step incomplete, ``Warning (UltraZohm): ... (attempt 1 of 4)`` follows and the script repeats the step after 30 s.
- Affected versions: Vitis 2022.2 on Windows, measured with version 1.35.6 of the C/C++ extension. The extension opens each new C file of the workspace to parse it, and Windows refuses to delete the file meanwhile.
- Fix: none needed, the scripts repeat the step. To make the pauses less frequent, add ``"C_Cpp.files.exclude": {"**/vitis/workspace": true}`` to ``.vscode/settings.json``. In a test, ``bsp regenerate`` then failed in 1 of 80 calls instead of 7 of 116. The extension then leaves the files of the workspace out of its code navigation database.

``ultrazohm-cli`` and the VS Code extension do not run the Tcl scripts of your checkout.
They run the scripts that were embedded when ``ultrazohm-cli`` was built, see :doc:`Live mode of the UltraZohm DataViewer </guide/gui/ultrazohm_dataviewer/ultrazohm_dataviewer_live>`.
Known issue of an ``ultrazohm-cli`` whose embedded scripts lack the checks of this section:

- Symptom: ``generate`` can end without an error although ``vitis/workspace/FreeRTOS/Debug/FreeRTOS.elf`` is missing. ``build`` and ``flash`` then stop with ``Build did not produce .../FreeRTOS.elf``. After a failed BSP build, ``flash`` can program the ELF files of an earlier build.
- Affected versions: ``ultrazohm-cli`` 0.1.176, and every other version whose copy of ``vitis_headless.tcl`` in ``artifacts/cli-tools/<id>/tcl_scripts`` of your checkout does not contain ``uz_vitis_generate_platform``.
- Fix: update ``ultrazohm-cli``. If no fixed version is available, set the environment variable ``UZ_CLI_TCL_DIR`` to the ``tcl_scripts`` folder of your checkout before you start ``ultrazohm-cli`` or VS Code, then run ``build-clean``.


Command-line workspace operations
---------------------------------

``vitis_headless.tcl`` is the shared XSCT entry point for workspace generation, building, and JTAG programming.
The Makefile and Windows batch wrappers in ``vitis/`` delegate to it.
It resolves the workspace relative to its own location, so callers can use an absolute script path from any working directory.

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
The wrappers locate the Tcl script relative to themselves, forward its exit status, and require ``xsct.bat`` on ``PATH``.
Set the ``XSCT`` environment variable to an alternative launcher path if needed.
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
