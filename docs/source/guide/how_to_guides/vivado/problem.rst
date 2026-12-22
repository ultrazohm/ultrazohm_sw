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


.. _processors_halt_without_breakpoint:

Processors halt without a breakpoint
------------------------------------

* Symptom: Both processors of a running UltraZohm halt at a random time.
  The XSCT console of Vitis prints ``Cortex-R5 #0 ... (Suspended)`` and ``Cortex-A53 #0 ... (External Debug Request)``.
* Affected versions: Vitis and Vivado 2022.2 and 2024.2.
* Explanation: The hardware server (``hw_server``) opens GDB ports from 3000 to 3005 on all network interfaces.
  Any TCP connection to port 3000 halts the R5, and any TCP connection to port 3001 halts the A53.
  A port scan from another PC is enough.
* Solution for Vitis on Windows: Use the launch configurations of the UltraZohm.
  They replace the hardware server of Vitis by one without GDB ports.
  This interrupts a connected Vivado hardware manager. Disconnect the server in Vivado and connect it again after the launch.
* Solution for Linux, or for Vivado without Vitis: Run ``hw_server -p0 -s tcp:127.0.0.1:3121`` in a terminal before you open Vitis or Vivado.
  ``-p0`` opens no GDB ports, and ``-s`` accepts JTAG connections from this PC only.
* **Debug** and **Attach debugger** of the UltraZohm VS Code extension need the GDB ports.
  Close Vitis and Vivado, stop a hardware server that you started yourself, and wait 20 s before you use them.
  On Windows, close the GDB ports towards the network instead.

Close the GDB ports towards the network on Windows
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Firewall rules block the GDB ports for other PCs. Programs on your PC, such as the VS Code debuggers, can still use them.
The rules apply to ``hw_server`` only, so other programs can still use the ports 3000 to 3005.
They have no effect if a firewall policy of your organization ignores local rules.

#. Open PowerShell as administrator.
#. Add a rule for each ``hw_server.exe`` of Vitis and Vivado. The search takes about 1 min:

   .. code-block:: powershell

      Get-ChildItem C:\Xilinx -Recurse -Filter hw_server.exe | ForEach-Object {
          New-NetFirewallRule -DisplayName "Block hw_server GDB ports" -Direction Inbound -Program $_.FullName -Protocol TCP -LocalPort 3000-3005 -Action Block
      }

   Expected: each rule in the output contains ``Enabled : True`` and ``Action : Block``.
   If there is no output, replace ``C:\Xilinx`` with the installation folder of Vitis and Vivado.
   If you get ``Access is denied``, PowerShell does not run as administrator.

To remove the rules, run ``Remove-NetFirewallRule -DisplayName "Block hw_server GDB ports"`` as administrator.
After you install another Vitis or Vivado version, remove the rules and add them again.
