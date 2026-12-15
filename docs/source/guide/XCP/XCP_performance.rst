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
At 100 kHz, in a configuration that writes one PWM IP core in ``ISR_Control``, 375 bytes per cycle (306 Mbit/s) ran for 60 s without loss, with ``ISR_Control`` at 4.1 µs median and 4.4 µs at the 99.9th percentile.

Long runs
---------

- ``xcp_poll.py --stress`` at 938 bytes per cycle (300 Mbit/s at 40 kHz): 5 min without loss.
- CANape, 13.5 h at 40 kHz with about 228 bytes per cycle on ``DAQ_R5`` (73 Mbit/s, six DTOs per datagram): three invalid counters in 12.4 h, 3225 messages or 80 ms of the stream in all, and the measurement went on. The counters of the UltraZohm explained 6 of them: one datagram was dropped after all retries (``uz_xcp_gateway_sendto_dropped_count`` 1, ``uz_xcp_gateway_sendto_error_count`` 144). No other loss counter moved, and the DAQ ring was never more than 7 KB full, so the other 3219 messages were lost after the UltraZohm had sent them. Two of the three events fell into the second in which a Remote Desktop session reconnected to the PC. Windows counted no UDP receive errors and no discarded packets, so the loss was inside the USB network adapter of the PC or its driver.

The Ethernet controller of the UltraZohm (GEM) honours pause frames from the network adapter of the PC and stops transmitting while they last; the controller counts them in its statistics register ``0xFF0E0164`` (cleared when read, readable with the debugger).
Its 512 transmit descriptors cover about 76 ms at 40,000 datagrams per second.
During a longer pause ``lwip_sendto()`` fails, and the gateway retries every 10 ms, up to 20 times, so that a pause of up to 200 ms costs no datagram (comment on ``UZ_XCP_GATEWAY_SEND_RETRY_MAX`` in ``uz_xcp_gateway.c``).
The 144 send errors of the soak above were such pauses; the one dropped datagram met a pause of more than 126 ms while the gateway still retried only 5 times.
The time until the gateway closes a session on a dead link grows with the retries, from about 1 s to about 4 s (see master supervision in :ref:`xcp_architecture`).

For a soak, prefer a PCIe network adapter on the PC to one on USB, switch Energy-Efficient Ethernet and "Green Ethernet" off in the driver, give it more receive buffers, and do not reconnect a Remote Desktop session during the run.

Load of the processors
----------------------

Run time of ``ISR_Control``, measured with ``isr_jitter.py`` for 30 s per point, in µs as median / 99th percentile / 99.9th percentile.
The firmware was built with the ISR timing diagnostics of that time (``UZ_ISR_DIAG``, removed since), which added about 0.8 µs to every value.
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
- Share of the R5 taken by ``ISR_Control`` (without the ISR diagnostics; this and the idle time of the A53 come from the time profiles of both processors, removed since): 69 % at 500 bytes per cycle and 73 % at 938 bytes per cycle at 40 kHz, 26 % at 3750 bytes per cycle at 10 kHz. The rest is left to the main loop.
- Idle time of the A53: 69 % at 500 bytes per cycle and 40 % at 938 bytes per cycle at 40 kHz, 43 % at 3750 bytes per cycle at 10 kHz.
- The DAQ ring was at most 4.6 % full (40 kHz, 938 bytes per cycle) and 6.9 % full (10 kHz, 3750 bytes per cycle). At 300 Mbit/s the A53 received about 8000 IPIs per second.
- The diagnostics cost no more than a different link order of the same code (see the next point), measured with entries of 240 bytes: the R5 time profile (``UZ_XCP_PROFILE``, removed since), the asserts of the engine and ``XCP_ENABLE_TEST_CHECKS`` each, and 0.35 µs all three together. Only the two checks per ODT entry in the copy loop of the engine matter, with many small entries (see `Many separate signals`_).
- Two builds of the same code with a different link order differ by up to 0.7 µs at 938 bytes per cycle (median), through conflicts in the instruction cache, while the same build repeats within 0.03 µs. Compare two firmware versions only by differences clearly above 0.5 µs, or link both in several orders (see :ref:`xcp_testing_isr_cost`).
- Example: the loss report in the counter field (see :ref:`xcp_diagnostics`) first seemed to cost 0.5 µs. Linked in five orders, the firmware with it took 16.12 to 16.76 µs at 0 bytes and 18.26 to 18.90 µs at 900 bytes per cycle, the firmware without it 16.25 and 18.28 to 18.38 µs (median, without the ISR diagnostics). The loss report costs no measurable time.

Many separate signals
---------------------

The time a DAQ list costs grows with its ODT entries, not only with its bytes.
An entry is one contiguous piece of memory.
CANape and pyxcp merge adjacent variables into one entry of up to 240 bytes, but every variable on its own is an entry of its own.
``isr_jitter.py`` and ``xcp_poll.py --stress`` use entries of 240 bytes and show the cost per byte.
With the load split into entries of 4 bytes, ``ISR_Control`` took (µs, median, with the ISR diagnostics, ``DAQ_R5`` at 40 kHz, two runs of each build, which agreed within 0.01 µs):

.. list-table::
   :header-rows: 1
   :widths: 34 11 11 11 11 11 11

   * - Entries of 4 bytes
     - 10
     - 25
     - 50
     - 75
     - 100
     - 150
   * - Copy loop as upstream
     - 18.1
     - 19.4
     - 21.6
     - locked out
     - locked out
     - locked out
   * - Current firmware
     - 17.5
     - 17.9
     - 18.7
     - 19.4
     - 20.1
     - 21.6

- With the copy loop as upstream an entry costs 0.086 µs on top of its bytes (4 bytes of data cost about 0.01 µs). Three changes of the engine, marked ``UZ patch``, bring it down to 0.029 µs:

  - No checks per entry in the copy loop. The two ``assert()`` calls in ``XcpTriggerDaqList_()`` repeated what ``XcpCheckDaqLists()`` checks for every entry when DAQ starts.
  - Entries of 1, 2, 4 or 8 bytes at aligned addresses are copied without calling ``memcpy()``.
  - One address extension per DAQ list instead of one per entry (``XCP_ENABLE_DAQ_ADDREXT`` off). The R5 only uses extension 0. The A2L file must say ``ADDRESS_EXTENSION_DAQ``, and the DAQ tables need 5 instead of 6 bytes per entry.

  Measured one at a time on an earlier state of the firmware, an entry cost 0.065 µs without the checks, 0.059 µs with the copy without ``memcpy()``, 0.037 µs with both, 0.069 µs with only the address extension per DAQ list and 0.032 µs with all three.

- At 50 entries the XCP part of ``ISR_Control`` takes 3.9 µs instead of 6.8 µs.
- Locked out: with the copy loop as upstream, from about 75 separate signals on ``DAQ_R5`` at 40 kHz, ``ISR_Control`` left the main loop too little time. Commands no longer ran, the command to stop the measurement included, and only reprogramming the board ended the measurement. With the current firmware, 150 separate signals ran. Extrapolated, the limit is now at about 200. The DAQ budget counts bytes only and does not prevent this: 200 entries of 4 bytes are 800 bytes.
- Moving the DAQ records into the TCM (see `Open points`_) saves time per byte, not per entry: 0.083 µs per entry with the copy loop as upstream.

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
``isr_jitter.py``, with ISR timing diagnostics in the firmware of that time (``UZ_ISR_DIAG``, removed since), recorded the run time of each part of the interrupt, cache misses and what the main loop was doing when the interrupt came.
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

The ISR timing diagnostics (``isr_diag.c``, switch ``UZ_ISR_DIAG``) cost 0.7 to 0.9 µs in every control cycle and were removed after this analysis. They are in the git history, should the PL accesses have to be measured again.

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
   * - Switching off the R5 time profile, the asserts of the engine or ``XCP_ENABLE_TEST_CHECKS`` to shorten ``ISR_Control``
     - Each alone changed the run time no more than a different link order of the same code, all three together by 0.35 µs (entries of 240 bytes). ``XCP_ENABLE_TEST_CHECKS`` also checks the length of every command from the network. The time profiles of both processors were removed in December 2026 to keep the code lean, not for their cost. Only the two checks per entry in the copy loop cost time. They are removed now, see `Many separate signals`_.

Open points
-----------

- The DAQ budget counts bytes, not ODT entries, so many separate signals can still lock out the R5, now from about 200 at 40 kHz (see `Many separate signals`_). ``XcpGetDaqEventLoad()``, already a change of the engine for the budget, would have to count the entries too, and the budget would have to estimate the time in the interrupt from bytes, ODTs and entries. A monitor of the main loop that sheds load before the R5 locks out is `issue 43 <https://github.com/ultrazohm/ultrazohm_sw/issues/43>`_.
- Once in about 100 recordings on the test bench, the ``SHORT_UPLOAD`` commands after the stop of a measurement got no response for 1.5 s, and the next connection 7 s later worked. The counters of that run were lost, because the board was programmed again before the failure was noticed, and it did not come back in 80 recordings on the same firmware. If it shows again, read the counters of both processors (:ref:`xcp_diagnostics`) before anything else.
- The changes of the engine for small entries (no checks per entry in the copy loop, copying small entries without ``memcpy()``) are candidates for the upstream XCPlite. The address extension per DAQ list is a setting of the engine and stays a change for the UltraZohm.
- The DAQ records in the BTCM of the R5 instead of the OCM: ``ISR_Control`` 0.9 µs shorter at 938 bytes per cycle (median, compared with the best of four link orders of the same code), 1.4 µs shorter at the 99th percentile, and the R5 4 to 5 percentage points less busy, because the R5 no longer misses the data cache or cleans it for the records. The A53 was 1 percentage point less idle and carried the same data rate. It was measured with 48 KB in the BTCM, where the OCM ring has 112 KB: at 1200 bytes per cycle the ring then bridges a pause of the A53 of 1 ms instead of 2.4 ms. Not adopted.

  The reads of the A53 cost the R5 no measurable time. The A53 reads the BTCM of R5_0 (at ``0xFFE20000`` in its address map) through the AXI slave port of R5_0, not through R5_1. At the TCM this port has the lowest priority: if R5_0 uses the BTCM in the same cycle, the access of the A53 waits, not the R5 (Cortex-R5 Technical Reference Manual r1p2, sections 8.4.4, 8.4.8 and 9.4). The exceptions are read-modify-write accesses, for which the manual names additional stall cycles for either side. The A53 only reads, because the positions of the ring stay in the OCM. But the BSP enables ECC on the TCMs, so every write of the R5 smaller than an ECC data chunk is a read-modify-write, for example the bytes of the ODT header. A read of the A53 that meets such a write can cost the R5 a few cycles. On the test bench, writing the records into the BTCM took the R5 as long as writing them into the OCM (2.46 µs at 938 bytes per cycle), and the A53 needed 1 µs more per IPI (12.5 instead of 11.5 µs). The BTCM of R5_1 would not help: R5_0 reaches it only over the interconnect, like the OCM.
- The code of ``ISR_Control`` in the ATCM of the R5 would remove the misses of the instruction cache (0 to 5.5 per interrupt in four link orders of the same code) and with them the dependence of the run time on the link order (up to 0.7 µs). Not tried.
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
