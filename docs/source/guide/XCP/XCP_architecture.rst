.. _xcp_architecture:

================
XCP architecture
================

This page explains how XCP is implemented on the UltraZohm: which processor does what, how the two processors exchange data, and which rules the R5 applies to a measurement or a calibration.
Read :ref:`xcp_usage` first if you only want to measure.

Overview
--------

The XCP slave of the UltraZohm is split over both processors of the Zynq UltraScale+:

- The **R5** (bare metal, the control core) runs the XCP protocol engine. The engine is the open-source `XCPlite <https://github.com/vectorgrp/XCPlite>`_ from Vector (MIT license, upstream version 2.3.4). Because the engine runs on the R5, the XCP master addresses R5 memory directly: every variable of the R5 application with a fixed address, that is every global and every ``static`` variable, can be measured and calibrated by its address, without registering it anywhere in the code.
- The **A53** (FreeRTOS, lwIP) is a gateway. It moves XCP frames between a UDP socket and the on-chip memory (OCM) that both processors share. It does not interpret XCP commands and only knows the framing of XCP on Ethernet, that is the length and the counter in front of each message.
- The two processors exchange frames through three ring buffers in the OCM and one inter-processor interrupt (IPI) from the R5 to the A53.

.. mermaid::
    :align: center
    :caption: XCP data path of the UltraZohm

    flowchart TB
      pc["PC<br>XCP master: CANape or xcp_poll.py"]
      a53["A53, FreeRTOS<br>UDP gateway"]
      cmd["CMD ring in the OCM<br>commands, 4 KB"]
      r5["R5, bare metal<br>XCPlite engine"]
      rsp["RSP ring in the OCM<br>responses, 4 KB"]
      daq["DAQ ring in the OCM<br>measurement data, 112 KB"]
      pc <-- "UDP, port 5556" --> a53
      a53 -- "commands" --> cmd
      cmd --> r5
      r5 -- "responses" --> rsp
      r5 -- "measurement data" --> daq
      rsp --> a53
      daq --> a53
      r5 -. "IPI" .-> a53

The same Ethernet interface and the same IPI are used by the JavaScope.
JavaScope and XCP are therefore alternatives that are selected at compile time, see :ref:`xcp_usage_select`.

Interrupt and main loop of the R5
---------------------------------

In ``ISR_Control``, ``uz_xcp_trigger_daq_events()`` triggers the measurement rasters of the cycle.
The engine writes every DAQ message (DTO) straight into the DAQ ring in the OCM, and at the end of the call the DTOs of the cycle are published to the A53 together.
An IPI tells the A53 when 4 KB have been published since the last IPI or when the oldest of them is 1 ms old.
In the main loop, ``uz_xcp_process_commands()`` executes a new command at once with ``XcpCommand()`` and writes the response into the RSP ring.
Commands never run in the interrupt, because a command can take milliseconds (``BUILD_CHECKSUM`` over the largest allowed block of 64 KB takes about 3 ms), and measurement data never waits for the main loop.

Cost of a measurement in ``ISR_Control``, measured at a control rate of 40 kHz with ODT entries of up to 240 bytes:

.. list-table::
   :header-rows: 1
   :widths: 60 40

   * - Part
     - Cost per control cycle
   * - first ODT of the cycle, with the time stamp, the publishing and the IPI decision
     - about 1.5 µs
   * - every further ODT
     - about 0.5 µs
   * - every further ODT entry, that is every separately measured variable
     - about 0.03 µs
   * - the measured bytes, written into the OCM and cleaned from the cache
     - about 2.2 µs per kilobyte

Every ODT (object descriptor table, one packet of a DAQ list) becomes one DAQ message of up to 1016 bytes.
A raster without a running DAQ list costs only two checks, so the unused rasters are free.

.. _xcp_architecture_rasters:

DAQ rasters
-----------

The R5 offers five measurement rasters (XCP events).
A signal that only changes slowly should be measured on a slow raster, because the control-rate raster is what costs Ethernet bandwidth.

.. list-table::
   :header-rows: 1
   :widths: 10 20 70

   * - Event
     - Name
     - Rate
   * - 0
     - ``DAQ_R5``
     - every call of ``ISR_Control``
   * - 1
     - ``daq_1ms``
     - every *n* control cycles, nominally 1 ms
   * - 2
     - ``daq_10ms``
     - every 10 *n* control cycles
   * - 3
     - ``daq_100ms``
     - every 100 *n* control cycles
   * - 4
     - ``daq_1s``
     - every 1000 *n* control cycles

*n* is the control rate divided by 1 kHz, rounded down, and at least 1.
The slow rasters are therefore exact only if the control rate is a multiple of 1 kHz.
At 12.5 kHz, for example, ``daq_1ms`` fires every 12 control cycles, which is every 0.96 ms.
The time stamp of every sample is always the true one.
The slow rasters are offset against each other by one control cycle, so two of them never fire in the same cycle as long as *n* is at least 4, that is from a control rate of 4 kHz on.

.. _xcp_architecture_budget:

DAQ budget
----------

The XCP master decides how much is measured, and too much measurement data starves the main loop of the R5: commands no longer run, the stop of the measurement included, and only a reset of the board ends it.
The R5 therefore checks a measurement before it starts it:

- When the master starts the selected DAQ lists (``START_STOP_SYNCH``), the engine adds up, for every raster, the bytes that one trigger produces with all DAQ lists that run or are about to start. Every DTO counts with its 4-byte transport header, its 4-byte ODT header, the 4-byte time stamp in the first ODT and the measured bytes, rounded up to a multiple of 4.
- The worst control cycle carries the lists of ``DAQ_R5`` and those of the largest slow raster, because two slow rasters never fire in the same cycle. Below 4 kHz, all slow rasters count.
- If the worst cycle exceeds the budget, the start is refused with ``ERR_DAQ_CONFIG``, which CANape reports as an invalid DAQ configuration. ``uz_xcp_daq_refused_count`` counts refused starts, and ``uz_xcp_daq_requested_bytes`` holds the worst cycle of the last start request, accepted or not.

The default budget is 50,000,000 bytes per second (400 Mbit/s), divided by the control rate:

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Control rate
     - Budget per control cycle
   * - 40 kHz
     - 1250 bytes
   * - 20 kHz
     - 2500 bytes
   * - 10 kHz
     - 5000 bytes

At 40 kHz the full budget costs the interrupt about 5 µs per cycle, a fifth of the period.
Because the budget is a data rate, the share of the R5 spent on the measured bytes stays about the same at every control rate.
The budget is set at build time as a data rate with ``UZ_XCP_DAQ_BUDGET_BYTES_PER_S`` (``uz/uz_xcp/uz_xcp.c``) and divided by the control rate at start-up.
``uz_xcp_daq_budget_bytes`` is a variable in the data memory of the R5, so a master can also raise the budget at run time by writing it.

.. warning::
   A larger budget can starve the main loop of the R5. The measurement then can no longer be stopped over XCP, and only a reset of the board ends it. Raise the budget only deliberately.

The budget protects the R5 against too many bytes, but not against too many ODT entries.
Every separately measured variable is an entry of its own and costs about 0.03 µs on top of its bytes, so at 40 kHz about 200 separate variables of 4 bytes (an estimate) lock out the main loop, although they are only 800 bytes.
Measure variables that are adjacent in memory where possible: CANape merges them into one entry.
The budget also does not guarantee that the A53 keeps up with every configuration, see the limits in :ref:`xcp_usage`.

The gateway on the A53
----------------------

The gateway consists of two FreeRTOS tasks and a hook in the interrupt handler of the IPI.
Only the tasks use the UDP socket.

- The **rx task** receives the datagrams of the master. It forwards a datagram only if it consists of well-formed XCP frames, remembers the sender as the master and writes the whole datagram into the CMD ring at once, where the R5 finds it at its next pass through the main loop.
- The **hook in** ``APU_IPI_ISR`` runs once for every IPI of the R5. It moves the responses from the RSP ring into the response queue and packs the DTOs of the DAQ ring into segments of up to 1400 bytes for the DAQ queue, at most 32 KB per interrupt; the rest follows with the next IPI.
- The **tx task** sends the queued responses and segments as UDP datagrams and stamps the XCP transport counter in every frame, in the order of transmission. Responses are sent before waiting measurement data. After every datagram it lets the other tasks of its priority run, so that a command arriving during a burst of measurement data is not held back.

The DAQ queue holds 65536 segments, about 92 MB of the FreeRTOS heap, to bridge stalls of the network stack.
UDP has no flow control, so pauses on the PC must be absorbed by the receive buffer of the PC; ``xcp_poll.py`` sets 32 MB.
A datagram is kept at 1400 bytes, and the A53 sends at most about 60,000 of them per second, see the limits in :ref:`xcp_usage`.

The OCM
-------

The OCM has 256 KB in four banks of 64 KB and is shared by the R5 and the A53:

.. list-table::
   :header-rows: 1
   :widths: 15 15 10 60

   * - Bank
     - Address
     - Size
     - Content
   * - 0
     - ``0xFFFC0000``
     - 64 KB
     - start-up handshakes: version of the A53 (offset ``0x00``), version of the R5 (``0x40``), logging path (``0x80``); the rest is free
   * - 1
     - ``0xFFFD0000``
     - 32 KB
     - user data from the R5 to the A53
   * -
     - ``0xFFFD8000``
     - 32 KB
     - user data from the A53 to the R5
   * - 2 and 3
     - ``0xFFFE0000``
     - 128 KB
     - logging path: the XCP rings, or the JavaScope at ``0xFFFF0000``

The XCP rings use banks 2 and 3: the DAQ ring of 112 KB at ``0xFFFE0000``, the counters of the A53 from ``0xFFFFC008`` (see :ref:`xcp_diagnostics`), the ring positions, and the RSP and CMD rings of 4 KB each.
The map is defined in ``shared/APU_RPU_shared.h``, the XCP rings in ``shared/uz_xcp_ocm.h`` and the ring buffer itself in ``shared/uz_ocmRing.h``.
Both applications include the same files.

.. warning::
   The OCM layout is the protocol between the two applications. After any change to these files, rebuild and flash **both** applications.

Every ring has exactly one producer and one consumer, so nothing is locked and neither processor waits for the other one.
Every record is written once and read once: a command can neither get lost in the OCM nor be executed twice, a response is never overwritten, and half-written data is never visible.
A full DAQ ring refuses the DTO and counts it, and a full CMD ring drops the datagram and counts it; the master repeats the command after its timeout (see :ref:`xcp_diagnostics`).
When the master stops the measurement or disconnects, the R5 waits up to 20 ms until the A53 has taken everything out of the DAQ ring before it sends the response, and signals the A53 every millisecond meanwhile.
The last samples are then in the DAQ queue of the A53.
As responses are sent before waiting measurement data, the response can reach the master before the last samples: a master that wants them keeps receiving for a moment after the response.

Memory access rules
-------------------

The XCP master sends plain addresses, so the R5 checks every access before it touches memory.

.. list-table::
   :header-rows: 1
   :widths: 44 28 28

   * - Memory
     - Read (measure, upload)
     - Write (calibrate, download)
   * - ``.data``, ``.sdata``, ``.sbss``, ``.bss``: all global and ``static`` variables
     - yes
     - yes, unless ``UZ_XCP_READ_ONLY`` is set
   * - rest of the DDR memory of the R5 (``0x40000000`` to ``0x47FF0000``): code, constants, heap, stacks
     - yes
     - no
   * - TCM (``0x0`` and ``0x20000``, 64 KB each), contains the exception vectors
     - yes, except address 0 itself
     - no
   * - OCM (``0xFFFC0000`` to ``0xFFFFFFFF``)
     - yes
     - no
   * - everything else, for example A53 memory or the PL address space
     - no
     - no

A refused read is answered with ``ERR_ACCESS_DENIED``.
Address 0 itself is refused by the engine, which treats it as a null pointer.
A refused write is answered with ``ERR_WRITE_PROTECTED`` if the address is readable and with ``ERR_ACCESS_DENIED`` if it is not.
Without the read check, a wrong address in the A2L file would raise a data abort on the control core.

Local variables of a function live on the stack or in a register and have no fixed address.
They can neither be measured nor calibrated by name.
Declare such a variable ``static`` to make it accessible.

.. note::
   The write check protects the application from stale addresses. It does not validate values: a calibration value is applied as it is sent. A value of 1, 2 or 4 bytes is written with a single store. A value of 8 bytes (``double``, ``int64_t``) is copied with the interrupts of the R5 masked (IRQ and FIQ), so the control interrupt never sees one half new and the other half old. Larger values (arrays, structures) are not written atomically with respect to the control interrupt.

Master supervision
------------------

UDP has no connection that could break.
The gateway therefore ends an XCP session itself when it concludes that the master is gone: it sends a regular XCP ``DISCONNECT`` to the R5 engine, which stops the measurement, forgets the address of the master, and prints ``APU: XCP session closed, ...`` on the serial console with the reason and the address.
The next ``CONNECT`` starts a new session.

- Always active: 20 datagrams in a row could not be handed to the network, each after 20 retries of 10 ms. This is the case when the Ethernet link of the UltraZohm is down, and it takes about four seconds. It does **not** detect a master that crashed or was unplugged behind a switch, because sending still succeeds then.
- Optional: the master did not send anything for ``UZ_XCP_GATEWAY_MASTER_TIMEOUT_MS`` (``uz_xcp_gateway.h``) while the gateway was sending. This covers the second case. It is switched off by default (value 0), because the XCP standard does not oblige a master to send anything during a measurement.

Neither of the two has been tested on hardware yet.
