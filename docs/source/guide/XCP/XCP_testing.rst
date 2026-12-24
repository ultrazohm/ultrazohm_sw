.. _xcp_testing:

==========================
Testing XCP after a change
==========================

Run these checks on the hardware after a change of the XCP code, the OCM map, the BSP settings or the engine.
Every check adds one layer of the data path, so the first one that fails points to the problem.
The tools are in ``tools/xcp_test``; they need Python 3.7 or newer and no additional packages, except pyxcp for the benchmark.
The examples use the address ``192.168.1.233``; use the one your UltraZohm prints, see :ref:`xcp_usage`.

Before you start:

- Build **both** applications and flash both. The OCM layout is the protocol between them, and an older image on one processor does not work with a newer one on the other.
- The tools take the addresses of the variables from ``vitis/workspace/Baremetal/Debug/Baremetal.elf``. This must be exactly the build on the R5; with another build they read wrong addresses without an error message. Pass another file with ``--elf``.
- Close CANape. The checks connect and disconnect many times, and the gateway follows the newest master.

1. **Both processors start.** On the serial console (115200 baud) the R5 prints ``Welcome to the UltraZohm`` and the A53 prints ``APU: XCPlite slave (UDP) at 192.168.1.233:5556``.
   ``APU: Error: XCP R5 gateway init failed (...)``: the gateway could not create its queues, its socket or its tasks; the number is a ``uz_xcp_gateway_status_t`` of ``uz_xcp_gateway.h``.
   ``APU: Warning: logging path mismatch ...``: the two applications were built with different settings.
   ``RPU: Assertion in file ...``: a check of the R5 failed and the R5 stopped, for example in ``uz_xcp_init()``.

2. **Connection and a variable.**

   .. code-block:: bash

       python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 --watch timingR5+8:u32

   ``timingR5+8`` is the low word of the interrupt counter of ``uz_SystemTime.c``.
   Expected: ``CONNECTED (MAX_CTO=248 MAX_DTO=1024)``, which proves the whole command path, and a value that rises by the control rate per second.
   A timeout: see the troubleshooting in :ref:`xcp_diagnostics`.
   ``ERR_ACCESS_DENIED``: the ELF file does not belong to the firmware on the board.

3. **DAQ rasters.**

   .. code-block:: bash

       python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 --daq
       python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 --daq --daq-event 1

   Expected: ``DAQ OK: N samples ... (~F Hz)`` with *F* at the control rate on event 0 and at 1000, 100, 10 and 1 Hz on the events 1 to 4, if the control rate is a multiple of 1 kHz.
   ``no DTOs received`` with working commands: the measurement data does not get through; check the counters in :ref:`xcp_diagnostics`.

4. **Functional checks**: the memory access rules, the DAQ limits, the DAQ budget, malformed datagrams and 30 reconnects with DAQ.

   .. code-block:: bash

       python tools/xcp_test/xcp_functional_checks.py --ip 192.168.1.233

   Expected: ``41 of 41 checks passed``, exit code 0; with ``--read-only`` on an R5 built with ``UZ_XCP_READ_ONLY``, 38 of 38.
   Exit code 1: a check failed. 2: no connection, or the ELF file does not match.
   The write checks write back the bytes they have just read; only the 8-byte checks write test patterns into three counters of ``uz_xcp.c`` and restore them afterwards.

5. **Throughput and losses.**

   .. code-block:: bash

       python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 --stress --stress-bytes 938 --daq-seconds 60

   938 bytes per control cycle are 300 Mbit/s at 40 kHz; at 10 kHz, 2000 bytes are 160 Mbit/s and 3750 bytes 300 Mbit/s.
   Expected: exit code 0, every transport counter value once, no loss counter changed.
   The check reports a counter value as missing (it never arrived; losses inside the UltraZohm count here too), duplicated (a defect of the UltraZohm) or late (it arrived after a later one, which only the receive path of the PC can cause).
   It then compares the gaps with the loss counters of the UltraZohm: ``counter gaps N = M reported by the ECU + K lost at or after sendto``, and fails with exit code 3 if *M* is not 0 and with exit code 2 if *K* is not 0.
   Also at 40 kHz: ``--stress-bytes 1250`` must be refused by the DAQ budget (exit code 5), and ``--stress-bytes 1400 --daq-budget 1600`` must end with exit code 3 and counter gaps equal to the change of ``uz_xcp_gateway_daq_queue_dropped_dto_count``, because two datagrams per cycle are more than the A53 sends.
   For a soak, run ``--daq-seconds 600``, then over night.

6. **Run time of the control interrupt.**

   .. code-block:: bash

       python tools/xcp_test/isr_jitter.py --ip 192.168.1.233 --seconds 30
       python tools/xcp_test/isr_jitter.py --ip 192.168.1.233 --seconds 30 --load-r5 900 --load-symbol instances_ParaID_OnlineID

   The tool records the run time, the period and the start delay of ``ISR_Control`` in every cycle and prints their distribution.
   ``--load-r5`` adds measurement data on ``DAQ_R5``, read from ``Global_Data`` by default; name a larger variable with ``--load-symbol`` for more than about 500 bytes.
   Compare with the build before the change.
   Two builds of the same code in another link order differ by up to 0.7 µs through the instruction cache, so only a larger difference is the change itself.

7. **Benchmark with pyxcp**, an XCP master that shares no code with the tools above, for reviews and for comparing two firmware versions.

   .. code-block:: bash

       pip install pyxcp
       python tools/xcp_test/xcp_bench_pyxcp.py --ip 192.168.1.233 --loads 300 938 1200 --seconds 20

   For each load (bytes per control cycle) it checks that the cycle count of consecutive samples steps by 1, that every transport counter value arrives once and that the loss counters of the UltraZohm do not change, and it prints the period of the control interrupt.
   Expected: exit code 0; a load above the DAQ budget is reported as refused.
   Exit code 1: no connection, or the DAQ setup failed. 2: loss inside the UltraZohm, or a failed check. 3: loss after the UltraZohm.
   ``Response wait extended by DAQ traffic`` is a warning of pyxcp and expected.

8. **CANape.** Open the project in ``CANape/UZ_XCP`` (see :doc:`CANape`), measure on ``DAQ_R5`` and on a slow raster, and check ``lifecheck`` for gaps (see :ref:`xcp_diagnostics`).
   If something is missing, check first that both applications were built and flashed after the last change.
   After a change of the A2L file that affects the protocol settings, restart CANape.

9. **JavaScope build.** Build both applications with ``UZ_LOGGING_PATH_JAVASCOPE`` and run the JavaScope: the switch must not break it.

Debugging without XCP
---------------------

If XCP does not answer at all, the counters can still be read with the debugger.
In ``xsct``, ``mrd -force`` on the target ``PSU`` reads memory without halting a processor, for example the counters of the A53 from ``0xFFFFC008`` (see :ref:`xcp_diagnostics`).
The R5 counters are ``static`` variables of ``uz_xcp.c`` and ``uz_xcp_transport.c``; their addresses are in the ELF file.

To go back to the JavaScope, see :ref:`xcp_usage_select`.
