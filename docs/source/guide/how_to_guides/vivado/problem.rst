======================
Problems and Solutions
======================

Cannot support older hw_server version
--------------------------------------

* This happens if you want to connect from Vivado to the ILA:

  ..	image:: ./images_problems/problems0.png

* Or if you want to load the MPSoC via JTAG:

  ..	image:: ./images_problems/problems1.png

* This error occurs if you have several Xilinx/Vivado versions on your computer (maybe running also in parallel).
* Explanation: Each Vivado version has its own hardware server (hw_server). If, for example, the older Vivado was running (even if it is already closed), a new/other Vivado version cannot be used to connect to a target.
* Solution: Go to the task manager, search for ``hw_server.exe``, and terminate this task. As soon as this task is closed (or the computer is restarted) a new hw_server from another/new Vivado version can be opened.

  ..	image:: ./images_problems/problems2.png

* It is not possible with Xilinx/Vivado to use different hw_server instances for different Vivado versions.


Processors halt while Vitis or Vivado is connected
--------------------------------------------------

* Symptom: Both processors of a running UltraZohm halt at a random time, without a breakpoint and without a click on Suspend.
  The XSCT console of Vitis prints ``Cortex-R5 #0 ... (Suspended)`` and ``Cortex-A53 #0 ... (External Debug Request)``.
* Affected versions: Vitis and Vivado 2022.2 and 2024.2, while a hardware server (``hw_server``) with GDB ports runs on the PC.
* Explanation: A TCP connection to a GDB port of the hardware server halts the processors, see :ref:`vitis_debug_run_UltraZohm.tcl <vitis_debug_run_ultrazohm_tcl>`.
* Solution: On Windows, program the UltraZohm with the launch configurations of Vitis or with ``ultrazohm-cli flash``. They start the hardware server without GDB ports.
  On Linux, or if you use only the Vivado hardware manager, start the hardware server yourself with ``hw_server -p0`` before you connect.


