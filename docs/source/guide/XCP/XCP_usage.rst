.. _xcp_usage:

===
XCP
===

XCP (Universal Measurement and Calibration Protocol) is the ASAM standard for measuring and calibrating the variables of an embedded system by their memory addresses.
An A2L file describes the variables, and an XCP master such as CANape reads and writes them while the application runs.
XCP separates the protocol from the transport, so the same protocol runs on CAN, Ethernet, USB and other interfaces.

On the UltraZohm the open-source engine `XCPlite <https://github.com/vectorgrp/XCPlite>`_ (Vector, MIT license) runs on the R5 next to the control algorithm, and the A53 forwards the XCP frames to Ethernet (UDP).
Every global and every ``static`` variable of the R5 application can therefore be measured and calibrated by its address, without changing the code.
XCP is an alternative to the JavaScope and is selected at compile time.

This page shows how to switch from the JavaScope to XCP, how to check the connection without CANape, how to get an A2L file, and what the limits are.

- :doc:`XCP_architecture` explains the implementation: the rasters, the DAQ budget and the memory access rules.
- :doc:`XCP_diagnostics` lists the counters and typical problems.
- :doc:`XCP_testing` is the check list after a change of the XCP code.
- :doc:`CANape` is a tutorial for the A2L file and the CANape project.

XCP masters are CANape (Vector), INCA (ETAS), ControlDesk (dSPACE), PCAN-Explorer (PEAK-System), pyXCP (open source) and MATLAB/Simulink.
Vector's reference book `XCP – The Standard Protocol for ECU Development <https://www.vector.com/int/en/download/reference-book-xcp-the-standard-protocol-for-ecu-development-pdf/>`_ is free.

.. _xcp_usage_select:

Select JavaScope or XCP
-----------------------

The :ref:`JavaScope <JavaScope>` and XCP use the same Ethernet interface and the same interrupt between the processors.
One of them is selected at compile time, for both processors at once, in ``vitis/software/shared/uz_logging_path.h``:

.. code-block:: c

    /* <<< select the logging path here >>> */
    #define UZ_LOGGING_PATH UZ_LOGGING_PATH_XCP        // or UZ_LOGGING_PATH_JAVASCOPE

After changing the switch, **build and flash both applications** (Baremetal and FreeRTOS).
A JavaScope build does not contain the XCP code.
The :ref:`A53 accelerator <A53accelerator>` (``USE_A53_AS_ACCELERATOR_FOR_R5_ISR``) works only with the JavaScope: an XCP build with it enabled stops with an error.
The R5 publishes its setting at start-up and the A53 compares it with its own.
If the two applications on the board were built with different settings, the A53 prints a warning on the serial console when the network is up:

.. code-block:: text

    APU: Warning: logging path mismatch - APU built for XCP, RPU built for JavaScope.
    APU:          Rebuild and flash BOTH applications (shared/uz_logging_path.h).

The check compares only this setting.
It does not notice that the two applications were built from different versions of the source code.

Everything else on this page assumes ``UZ_LOGGING_PATH_XCP``.

Find the IP address
-------------------

The A53 prints the XCP endpoint on the serial console when the network is up (115200 baud, see :doc:`/guide/how_to_guides/vitis/connect_terminal`):

.. code-block:: text

    APU: XCPlite slave (UDP) at 192.168.1.233:5556
    APU:   test with  python tools/xcp_test/xcp_poll.py --ip 192.168.1.233

It also prints a line for every ``CONNECT`` and ``DISCONNECT`` it receives, with the address and port of the master:

.. code-block:: text

    APU: XCP CONNECT from 192.168.1.10:54321
    APU: XCP DISCONNECT from 192.168.1.10:54321

The line shows that the command reached the board, not that the R5 accepted it; the master reports that.
If the gateway closes a session itself because the master can no longer be reached (master supervision, see :doc:`XCP_architecture`), it prints ``APU: XCP session closed, ...`` with the reason and the address.

Check the connection without CANape
-----------------------------------

``tools/xcp_test/xcp_poll.py`` is a small XCP master.
It needs Python 3.7 or newer and no additional packages.
Variable names are resolved from ``vitis/workspace/Baremetal/Debug/Baremetal.elf`` with the ``nm`` tool of Vitis 2022.2 in its default installation folder.
For another installation pass the tool with ``--nm``.
A variable can also be given by its address (``0x...``) instead of its name.

.. code-block:: bash

    # connect only: proves Ethernet, gateway, OCM rings and engine
    python tools/xcp_test/xcp_poll.py --ip 192.168.1.233

    # read any R5 variable by name, optionally with a byte offset (type u8, i8, u16, i16, u32, i32, f32 or f64);
    # timingR5+8 is the low word of the interrupt counter and rises by the control rate per second
    python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 --watch timingR5+8:u32

    # stream one variable with a real DAQ list, on raster 1 (daq_1ms)
    python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 --daq --daq-event 1

    # throughput test: 2000 bytes per control cycle for 10 s, then the loss counters
    python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 --stress

The default of 2000 bytes per cycle is meant for a control rate of 10 kHz.
At 40 kHz it exceeds the DAQ budget of the R5 (1250 bytes per cycle, see :ref:`xcp_architecture_budget`) and the start is refused, so choose the load with ``--stress-bytes``, for example 938 bytes for 300 Mbit/s.
The stress test prints at the start how many bytes per cycle the budget counts for the chosen load.
For overload tests, ``--daq-budget`` raises the budget for one run and restores it afterwards.
The data rate it prints at the start assumes 10 kHz; the summary at the end shows the real one.

The stress test prints the data rate, the gaps in the transport counter and the change of the counters of :ref:`xcp_diagnostics` during the run.
Its exit code tells the result:

- 0: passed, every transport counter value arrived once, and no buffer of the UltraZohm dropped data;
- 1: no measurement data received;
- 2: gaps in the transport counter that no loss counter of the UltraZohm explains, so the data was lost after sending (lwIP, wire, PC), or duplicates;
- 3: data dropped inside the UltraZohm before the transport counter was stamped; these losses are counter gaps as well;
- 4: the loss counters could not be read, typically because the main loop of the R5 had no time to execute commands;
- 5: the start was refused by the DAQ budget of the R5.

A2L file
--------

The XCP master needs an A2L file that describes the variables and their addresses.
Addresses change with every build of the Baremetal application.

The repository contains a CANape project in ``CANape/UZ_XCP`` with the database ``uz.A2L``.
When the project is loaded, CANape reads ``Baremetal.elf`` from the Vitis workspace if the file has changed and updates the addresses in ``uz.A2L``.
The addresses therefore do not have to be maintained by hand.
Creating such a project from scratch is described in :doc:`CANape`.

Two points are specific to the UltraZohm:

Complete structures
    CANape cannot import the types of ``Global_Data`` on its own, because they contain unions with anonymous members and pointers.
    ``uz.A2L`` therefore already contains structure descriptions for ``Global_Data`` and its members ``rasv``, ``av`` and ``aa``, which can be added to a measurement window as a whole.

    CANape updates the addresses of these descriptions, but not their layout.
    The members and their offsets are those of the build the description was generated from.
    After changing one of these structures, and for every other structure, generate the description from the ELF file and paste it into the A2L file:

    .. code-block:: bash

        python tools/xcp_test/dwarf_structs.py --elf vitis/workspace/Baremetal/Debug/Baremetal.elf Global_Data.av

    The script uses ``objdump`` of Vitis 2022.2 in its default installation folder (``--objdump`` for another path).

Without CANape
    ``tools/xcp_test/gen_a2l.py`` writes a complete stand-alone A2L file for other XCP masters, by default to ``tools/xcp_test/UltraZohm_XCP.a2l``:

    .. code-block:: bash

        python tools/xcp_test/gen_a2l.py --ip 192.168.1.233 --diag --struct Global_Data.av \
               --symbols uz_xcp_daq_budget_bytes:u32

    The addresses in this file are those of the ELF file it was generated from.
    Generate it again after every build.

Settings that an A2L file for the UltraZohm must contain:

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Setting
     - Value
   * - Transport
     - XCP on UDP, port 5556, transport layer version 1.4 (``0x0104``, the version of the engine; 1.3 works too)
   * - ``MAX_CTO`` / ``MAX_DTO``
     - 248 / 1024
   * - Byte order
     - little endian (``MSB_LAST``)
   * - Largest ODT entry
     - 240 bytes
   * - Address extension
     - one per DAQ list (``ADDRESS_EXTENSION_DAQ``), always 0
   * - Identification field
     - ``RELATIVE_WORD_ALIGNED``
   * - Time stamp
     - 4 bytes (``SIZE_DWORD``), resolution 10 ns (``0x0A UNIT_1NS``), wraps every 42.9 s
   * - Events
     - 0 ``DAQ_R5``, 1 ``daq_1ms``, 2 ``daq_10ms``, 3 ``daq_100ms``, 4 ``daq_1s``
   * - Command timeout ``T1``
     - 5000 ms

Measure
-------

Assign every signal to the slowest raster that is sufficient (``DAQ_R5`` fires in every control cycle, the others every 1 ms to 1 s, see :ref:`xcp_architecture_rasters`).
A measurement on ``DAQ_R5`` produces one sample per control cycle; 2000 bytes per cycle at 10 kHz are already 160 Mbit/s.

Every sample carries the start of its control interrupt, read from the 100 MHz system timer of ``uz_SystemTime``.
Consecutive samples on ``DAQ_R5`` are therefore one control period apart, give or take the interrupt latency.
CANape converts the time of the UltraZohm to the clock of the PC, so the times in a recording also contain the drift between the two clocks (about 17 ppm on the test bench).

At 40 kHz, keep the data on ``DAQ_R5`` so small that the DTOs of one cycle fit into one datagram of 1400 bytes, which is about 1350 bytes in one DAQ list, and put everything else on a slower raster.
The DAQ budget of 1250 bytes per cycle stays below this (see :ref:`xcp_architecture_budget`).
Each ODT also costs time in the interrupt, see :doc:`XCP_architecture`.

.. warning::
   Every variable that is not adjacent in memory to another measured one is an ODT entry of its own and costs about 0.03 µs per control cycle, in addition to its bytes. At 40 kHz, about 200 separate variables on ``DAQ_R5`` (an estimate) lock out the main loop of the R5, although they are only 800 bytes: the measurement can then no longer be stopped, and only a reset of the board ends it. The DAQ budget counts bytes only and does not refuse such a measurement. Up to 150 separate variables at 40 kHz were safe on the test bench. Variables of one structure or array that are measured together are merged into one entry by CANape and cost little.

Calibrate
---------

A variable is calibrated by writing to its address while the application runs.
Writes are accepted for every variable with static storage duration: global variables, ``static`` variables of a file and ``static`` variables inside a function.
This includes the instances of the ``uz_`` software modules, which are stored in ``static`` arrays (usually named ``instances``).
Local variables of a function and constants (``const``) cannot be written, see the memory access rules in :ref:`xcp_architecture`.

Many modules use the same name for their ``static`` variables.
``xcp_poll.py`` and ``gen_a2l.py`` look a variable up by its name only and cannot tell such variables apart.
Use the address for them.

.. warning::
   A calibration write changes a variable of the running control application immediately. The value is not checked. Only calibrate variables whose effect on your test bench you understand.

Values of 1, 2, 4 and 8 bytes are written in one piece, so the control interrupt never sees half of a new value.
Larger blocks, for example arrays, are not, and a set of several variables that are written with separate commands changes one variable after the other.

A calibrated value is kept until the next reset.
It is not stored permanently.

To build a firmware that can only be measured, set ``UZ_XCP_READ_ONLY`` to ``1`` in ``vitis/software/Baremetal/src/uz/uz_xcp/uz_xcp.h``.
Every write is then answered with ``ERR_WRITE_PROTECTED``.

Limits
------

- One XCP master at a time. The gateway serves the endpoint that sent the last valid datagram.
- No authentication. Use XCP in an isolated lab network only.
- XCP and JavaScope cannot run at the same time.
- Both applications must always be built from the same state of the repository and flashed together.
- Only memory of the R5 can be accessed. Variables of the A53 application and registers in the PL are not reachable.
- The measurement configuration is limited by the DAQ tables of the R5 (6 KB, about 1200 signals in total). A larger configuration is refused with ``ERR_MEMORY_OVERFLOW``. The size is set with ``OPTION_DAQ_MEM_SIZE`` in ``xcplib_r5_cfg.h``.
- The amount of measurement data per control cycle is limited by the DAQ budget (1250 bytes at 40 kHz, 5000 bytes at 10 kHz). A larger measurement is refused with ``ERR_DAQ_CONFIG``, see :ref:`xcp_architecture_budget`.
- The A53 sends at most about 60,000 datagrams per second. At 40 kHz the DTOs of one control cycle must therefore fit into one datagram of 1400 bytes: 1350 bytes per cycle (432 Mbit/s) ran without loss on the test bench, and from 1400 bytes per cycle on the A53 dropped data. At 10 kHz, 3750 bytes per cycle (300 Mbit/s) ran without loss.
- The number of separate variables per control cycle is not limited, but each costs about 0.03 µs in the control interrupt. At 40 kHz, about 200 lock out the R5 (see the warning in `Measure`_).
- A command takes about 0.25 ms from the PC back to the PC, with or without a running measurement. Other programs on the PC can delay it by milliseconds.
