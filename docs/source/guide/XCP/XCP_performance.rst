.. _xcp_performance:

==========================
XCP performance and limits
==========================

This page collects what was measured with the current implementation, explains where its limits come from, and lists what was tried without success and what is still open.
The implementation itself is described in :ref:`xcp_architecture`, the test procedure in :ref:`xcp_testing`.

Test bench
----------

All numbers on this page were measured on one UltraZohm test bench in November 2026:

- control rate 40 kHz (``ISR_Control`` every 25 µs), unless a value is given for 10 kHz,
- Debug build of Vitis, with the consistency checks of the engine active,
- the UltraZohm connected directly to a Windows PC with a Gigabit Ethernet adapter on USB,
- ``xcp_poll.py --stress`` as XCP master for throughput and losses: one DAQ list on ``DAQ_R5`` that reads a block of the OCM, split into ODTs of up to 1016 bytes,
- ``isr_jitter.py`` for the run time of ``ISR_Control``: one DAQ list on ``DAQ_R5`` with ``timingR5`` and, as additional load, a block of a large array in the DDR memory.

"Bytes per cycle" is the measured data of one control cycle, without headers.
At 40 kHz, 1000 bytes per cycle are 320 Mbit/s.

Throughput
----------

``xcp_poll.py --stress`` at 40 kHz, 20 to 60 s per point:

.. list-table::
   :header-rows: 1
   :widths: 13 19 20 10 13 25

   * - Bytes per cycle
     - Data rate
     - Datagrams per second
     - A53 idle
     - ``ISR_Control``, average
     - Result
   * - 938
     - 300 Mbit/s
     - 40,000
     - 40 %
     - 18.2 µs
     - no loss
   * - 1250
     - 398 Mbit/s
     - 40,000, two DTOs each
     - 38 %
     - 19.5 µs
     - no loss
   * - 1350
     - 432 Mbit/s
     - 40,000, two DTOs each
     - 34 %
     - 19.9 µs
     - no loss
   * - 1400
     - 410 Mbit/s delivered
     - 73,000, one DTO each
     - 0.3 %
     - 19.9 µs
     - the A53 drops data in its DAQ queue
   * - 1563 to 2500
     - 434 to 555 Mbit/s delivered
     - 63,000 to 72,000
     - about 0 %
     - 20.3 to 22.5 µs
     - the A53 drops data in its DAQ queue
   * - 2813 to 3125
     - 370 to 410 Mbit/s delivered
     - about 65,000
     - about 0 %
     - not recorded
     - the main loop of the R5 starves, commands no longer run

The sweep was run before the DAQ budget existed.
Today the R5 refuses to start a measurement with more than 1250 bytes per cycle at 40 kHz, headers included, which is about 1230 bytes of data in two ODTs (see :ref:`xcp_architecture_budget`).

**The A53 sets the limit.**
One datagram costs the A53 about 11.8 µs plus 3.4 ns per byte, so it sends at most 60,000 to 70,000 datagrams per second.
At 40 kHz that is one datagram per control cycle, but not two.
Up to 1350 bytes per cycle, the two DTOs of a cycle share one datagram of 1400 bytes.
From 1400 bytes per cycle on, every cycle needs two datagrams, and the A53 drops segments in its DAQ queue (``uz_xcp_gateway_daq_queue_dropped_count``).
The R5 is not the limit at these rates.

**With much more data, the R5 locks itself out.**
At 2500 bytes per cycle, ``ISR_Control`` took 22.5 of the 25 µs.
From about 2800 bytes per cycle on, the main loop no longer got enough time to execute commands.
At 3125 bytes the command to stop the measurement was never executed, and only reprogramming the board ended the measurement.
This is why the DAQ budget exists.

At 10 kHz, 3750 bytes per cycle (300 Mbit/s) ran without loss.

Load of the processors
----------------------

Run time of ``ISR_Control``, measured with ``isr_jitter.py`` for 30 s per point, in µs as median / 99th percentile / 99.9th percentile.
The firmware was built with ``UZ_ISR_DIAG`` set to 1, which adds about 0.8 µs to every value.
The bytes per cycle include the 48 bytes that ``isr_jitter.py`` itself measures.

.. list-table::
   :header-rows: 1
   :widths: 20 40 40

   * - Bytes per cycle
     - 40 kHz
     - 10 kHz
   * - 48
     - 16.81 / 17.14 / 17.29
     - 16.81 / 17.14 / 17.35
   * - 248
     - 17.34 / 17.77 / 17.99
     -
   * - 548
     - 18.14 / 18.61 / 18.81
     -
   * - 948
     - 19.02 / 19.48 / 19.68
     - 19.06 / 19.52 / 19.74
   * - 2048
     -
     - 22.48 / 23.00 / 23.18
   * - 3648
     -
     - 26.66 / 27.34 / 27.65

- Most of the 16 µs belong to the control application, not to XCP. The register writes to the PWM IP core alone take 9.8 µs, see `Jitter of the control interrupt`_.
- The XCP part follows the costs given in :ref:`xcp_architecture`: about 2.2 µs per KB of data and about 0.5 µs for every further ODT.
- The run time varies little. The 99.9th percentile is at most 0.7 µs above the median up to 2 KB per cycle and 1 µs above it at 3.6 KB. In 99 % of the cycles the interrupt starts at most 0.19 µs late at every load (one run: 0.37 µs at 3648 bytes per cycle).
- Share of the R5 taken by ``ISR_Control`` (without ``UZ_ISR_DIAG``): 69 % at 500 bytes per cycle and 73 % at 938 bytes per cycle at 40 kHz, 26 % at 3750 bytes per cycle at 10 kHz. The rest is left to the main loop.
- Idle time of the A53: 69 % at 500 bytes per cycle and 40 % at 938 bytes per cycle at 40 kHz, 43 % at 3750 bytes per cycle at 10 kHz.
- The DAQ ring was at most 4.6 % full (40 kHz, 938 bytes per cycle) and 6.9 % full (10 kHz, 3750 bytes per cycle). At 300 Mbit/s the A53 received about 8000 IPIs per second.
- The consistency checks of the engine cost about 0.2 µs per control cycle while a DAQ list runs. This was measured with the former transport; the checks are part of the engine and did not change.

Command round trip
------------------

A Python master on the PC sent ``SHORT_UPLOAD`` commands of 4 bytes one after the other, 400 per load, without measurement and with 500 and 900 bytes per cycle on ``DAQ_R5`` at 40 kHz:

- median 0.23 to 0.28 ms, 99th percentile 0.35 to 0.55 ms, maximum 0.40 to 0.63 ms,
- almost independent of the measurement load, because commands and measurement data use separate rings and the gateway sends responses before waiting measurement data.

Windows and Python add 50 to 100 µs to the time a Python master measures, compared with a capture on the network adapter of the PC.
Other programs on the same PC delay the round trip much more: while a documentation build and a web browser were busy, single commands took up to 24 ms, although the main loop of the R5 never waited longer than 0.9 ms.
Measure latencies on an otherwise idle PC.

Jitter of the control interrupt
-------------------------------

A CANape recording of ``timingR5`` showed a spike of about 2 µs in the run time of ``ISR_Control`` once per millisecond and about 1 µs of jitter in its period.
``isr_jitter.py`` with ``UZ_ISR_DIAG`` set to 1 records the run time of each part of the interrupt, cache misses and what the main loop was doing when the interrupt came.
It found these causes:

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Cause
     - Effect and state
   * - A slow raster with a DAQ list, for example ``daq_1ms``
     - The event costs about 1 µs, plus about 0.1 µs for every further ODT entry in a cache line that is not in the cache. The 23 counters of a CANape configuration, spread over 9 places in memory, cost 2.2 µs in every 40th cycle. An event without a DAQ list costs 0.3 µs. Put counters that change slowly on ``daq_100ms`` or ``daq_1s``, and keep variables that are measured together close to each other in memory.
   * - Cache maintenance with ``Xil_DCacheFlushRange()``
     - The BSP function masks the interrupts for the whole range and its final barrier, so the control interrupt started up to 2 µs late. Solved: the rings clean the cache line by line with interrupts enabled (see :ref:`xcp_architecture`).
   * - The interrupt hit the copy of measurement data in the main loop
     - Twice the cache misses and up to 1.5 µs more run time. Solved: with the rings the main loop no longer copies measurement data.
   * - Accesses to the PL
     - The BSP maps the PL address range (``0x80000000`` to ``0xBFFFFFFF``, all IP cores) as strongly ordered memory, so every access waits until all earlier writes are complete. 9.1 µs of the 16 µs of the interrupt are cycles in which the R5 waits for memory accesses. The 15 register writes to the PWM IP core take 9.8 µs, about 650 ns each. Open, see below.

``UZ_ISR_DIAG`` in ``vitis/software/Baremetal/src/include/isr_diag.h`` is 0 by default, because it costs 0.7 to 0.9 µs in every control cycle.

Tried and rejected
------------------

Do not try these again without a new idea.

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - Change
     - Result
   * - Datagrams of 1472 bytes, the most that a 1500-byte MTU carries without IP fragmentation
     - The limit at 40 kHz rose from 1350 to 1450 bytes per cycle (464 Mbit/s). But from 1464 bytes on, one ``lwip_sendto()`` took 13.1 µs instead of 5.9 µs, and the A53 was idle 7 % of the time instead of 34 %. The cause of this step was not found. Find it before trying again.
   * - ``Xil_DCacheFlushRange()`` on pieces of 128 or 32 bytes, to shorten the time with masked interrupts
     - The interrupt started as late as before, and every call waits for its own write-back: 2.4 and 4.1 µs per KB instead of 1.3 µs.
   * - Transmit task of the gateway one priority lower, instead of letting the other tasks run after every datagram
     - Commands were as fast as with the current solution, but there were rare delays of 5 to 29 ms next to the priority-1 tasks of the application (polled I2C, CAN).
   * - Former transport: a faster copy of the measurement data in the main loop (software prefetch, dropping old data, shorter chains, interrupting the copy for a command)
     - None of them moved the limit of about 1000 bytes per cycle at 40 kHz, and interrupting the copy lost data. The rings replaced the copy.

Open points
-----------

- The number of datagrams the A53 can send limits the throughput. Denser packing would raise the limit, for example DTOs whose size fills a datagram, at the price of more ODTs in the interrupt. Not tried.
- The step of ``lwip_sendto()`` at 1464 bytes is not explained.
- Publishing the DTOs of a cycle costs about 0.3 µs, even with little data. At low data rates, publishing only every *n*-th cycle would save this.
- The thresholds for the IPI of the measurement data (``UZ_XCP_DAQ_NOTIFY_BYTES`` and ``UZ_XCP_DAQ_NOTIFY_US`` in ``uz_xcp_transport.c``) were not tuned.
- The PL range as Device memory instead of strongly ordered memory would make register writes posted and remove most of the waiting in the interrupt. This changes the whole platform: a write to the PL is then no longer complete when the next instruction runs, and PL accesses are no longer ordered against accesses to normal memory. Whether a driver of an IP core relies on this has to be checked. Not tried.
- At start-up each processor takes over the position of the other side, so either processor may start first. A start of both at exactly the same moment is not handled.
- Restarting only one of the two processors was not tested. Always program both.
- The master supervision of the gateway was not tested on hardware.
- Calibration has no range check per parameter, and several values, or values larger than 8 bytes, are not taken over consistently. The calibration segments of XCPlite would allow this.
- There is no authentication: any computer on the network can connect.
