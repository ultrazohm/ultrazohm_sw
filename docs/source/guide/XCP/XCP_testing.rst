.. _xcp_testing:

=======================
Testing XCP on hardware
=======================

This page is the check list for the first start of XCP on an UltraZohm and for the test after a change to the XCP code.
Every step adds one layer of the data path, so the first step that fails points to the problem.
The tools are in ``tools/xcp_test``. They need Python 3.7 or newer and no additional packages; only the benchmark with pyxcp (:ref:`xcp_testing_pyxcp`) needs pyxcp.
The examples use the address ``192.168.1.233``; use the one your UltraZohm prints, see :ref:`xcp_usage`.

Before you start
----------------

- Select XCP with ``UZ_LOGGING_PATH`` (see :ref:`xcp_usage_select`), build **both** applications and flash both.
  The OCM layout is the protocol between the two applications, and an older image on one processor does not work with a newer one on the other.
- ``xcp_poll.py``, ``xcp_functional_checks.py``, ``isr_jitter.py`` and ``gen_a2l.py`` take the addresses of the variables from ``vitis/workspace/Baremetal/Debug/Baremetal.elf``.
  This must be exactly the build that runs on the R5.
  With another build on the board, the tools read wrong addresses without any error message.
  Pass the matching file with ``--elf`` if needed.

Step 1: both processors start
-----------------------------

Watch the serial console of the UltraZohm (115200 baud).
The R5 prints ``Welcome to the UltraZohm``, and the A53 prints the XCP endpoint when the network is up:

.. code-block:: text

    APU: XCPlite slave (UDP) at 192.168.1.233:5556

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Output
     - Meaning
   * - both lines
     - Both processors run, ``uz_xcp_init()`` passed, and the gateway started.
   * - ``APU: Error: XCP R5 gateway init failed (...)``
     - The gateway could not create its queues, its socket or its tasks. The number is a ``uz_xcp_gateway_status_t`` (``uz_xcp_gateway.h``).
   * - ``APU: Warning: logging path mismatch ...``
     - The two applications were built with different settings of ``UZ_LOGGING_PATH``.
   * - ``RPU: Assertion in file ... on line ...``
     - A check of the R5 failed and the R5 stopped, for example in ``uz_xcp_init()`` when the engine could not be initialised.

Step 2: connect
---------------

.. code-block:: bash

    python tools/xcp_test/xcp_poll.py --ip 192.168.1.233

The tool sends ``CONNECT`` and prints ``CONNECTED (MAX_CTO=248 MAX_DTO=1024)``.
This proves the whole command path: UDP, gateway, CMD ring, engine, RSP ring, IPI and back.
The A53 prints ``APU: XCP CONNECT from ...`` for every ``CONNECT`` it receives.
If the tool reports a timeout, see the troubleshooting in :ref:`xcp_diagnostics`.

Step 3: read a variable
-----------------------

.. code-block:: bash

    python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 --watch uz_xcp_control_cycle_count:u32

``uz_xcp_control_cycle_count`` counts the control cycles, so it must rise by the control rate per second, for example by 40,000 at 40 kHz.
``ERR_ACCESS_DENIED`` means that the address is outside the memory of the R5: the ELF file does not belong to the firmware on the board.

Step 4: measure with DAQ
------------------------

.. code-block:: bash

    python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 --daq
    python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 --daq --daq-event 1

The tool sets up a real DAQ list with one variable, by default ``uz_xcp_control_cycle_count``, streams it for 3 s and prints ``DAQ OK: N samples ... (~F Hz)``.
*F* must be the control rate on event 0 (``DAQ_R5``) and 1000, 100, 10 and 1 Hz on the events 1 to 4 (``daq_1ms`` to ``daq_1s``) if the control rate is a multiple of 1 kHz, which checks the dividers of the slow rasters.
``no DTOs received`` with working commands means that the measurement data does not get through; check the counters in :ref:`xcp_diagnostics`.

Step 5: throughput and losses
-----------------------------

.. code-block:: bash

    python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 --stress --stress-bytes 938 --daq-seconds 60

The stress test measures a block of the OCM on ``DAQ_R5`` with the given number of bytes per control cycle (938 bytes are 300 Mbit/s at 40 kHz).
It prints the data rate, the frames per datagram, a check of the transport counter and the change of the counters of both processors.
The meaning of its exit code is given in :ref:`xcp_usage`.

The A53 stamps the transport counter when it sends a datagram, in the order of sending.
The check follows every counter value:

- **missing**: the value never arrived. Messages lost inside the UltraZohm before the counter was stamped are reported as missing values as well (see :ref:`xcp_diagnostics`).
- **duplicated**: the value arrived twice. This is a defect of the UltraZohm. The former defect of this kind, a transmit buffer reused while the Ethernet controller still read it, also lost the datagrams whose content was overwritten.
- **late**: the value arrived after a later one. On a direct connection this can only happen in the receive path of the PC. CANape reports every step of the counter other than +1 as an invalid counter, late values included.

The check follows every message from the start of the measurement to the last counter read after it, so the losses at the end of the measurement are included.
It then compares the missing values with the loss counters of the UltraZohm: ``counter gaps N = M reported by the ECU + K lost at or after sendto``.
*M* is the change of ``uz_xcp_transport_dto_lost_count``, ``uz_xcp_gateway_daq_queue_dropped_dto_count`` and ``uz_xcp_gateway_response_queue_dropped_count``; the test fails with exit code 3 if it is not 0.
*K* was lost after the stamp: in datagrams that could not be sent (``uz_xcp_gateway_sendto_dropped_count``), on the wire or in the PC; the test fails with exit code 2 if it is not 0.
Fewer gaps than *M* would mean that a loss was not reported; the summary marks it.

Further runs:

- **DAQ budget** at 40 kHz: ``--stress-bytes 1200`` passes (1220 bytes counted by the budget), ``--stress-bytes 1250`` is refused with exit code 5 (1272 bytes counted).
- **Soak**: ``--daq-seconds 600`` at 938 and at 1200 bytes per cycle, then a run over night.
- **Loss reporting on the A53**: at 40 kHz, ``--stress-bytes 1400 --daq-budget 1600`` needs two datagrams per control cycle, more than the A53 can send, and its DAQ queue drops segments. ``--daq-budget`` raises the DAQ budget of the R5 for this run only. Expected: exit code 3, and the counter gaps equal the change of ``uz_xcp_gateway_daq_queue_dropped_dto_count`` (*K* = 0 on an otherwise idle PC).
- At 10 kHz, the default of 2000 bytes per cycle is 160 Mbit/s, and 3750 bytes per cycle are 300 Mbit/s.

The engine has no DAQ prescaler: ``--prescaler`` values above 1 are refused with ``ERR_OUT_OF_RANGE``.

Step 6: run time of the control interrupt
-----------------------------------------

.. code-block:: bash

    python tools/xcp_test/isr_jitter.py --ip 192.168.1.233 --seconds 30
    python tools/xcp_test/isr_jitter.py --ip 192.168.1.233 --seconds 30 --load-r5 900 --load-symbol instances_ParaID_OnlineID

The tool records the run time, the period and the start delay of ``ISR_Control`` in every cycle and prints their distribution.
``--load-r5`` adds measurement data on ``DAQ_R5``, read from ``Global_Data`` by default, which holds only about 500 bytes; name a larger variable with ``--load-symbol`` for more.
Compare the results with :ref:`xcp_performance`.

.. _xcp_testing_isr_cost:

Measuring the cost of a change
******************************

- The same firmware flashed again repeats within 0.03 µs, but the same code linked in another order differs by up to 0.7 µs through misses in the instruction cache. Judge a change only above about 0.5 µs, or build the old and the new firmware in several link orders: reorder the ``-include`` lines of the ``subdir.mk`` files in ``vitis/workspace/Baremetal/Debug/makefile``, delete the ELF file and build again.
- Flash the builds alternately (old, new, new, old), and copy each flashed ELF file into the workspace before its runs, because the tools take the addresses from there.
- ``isr_jitter.py`` and ``xcp_poll.py --stress`` use ODT entries of 240 bytes and show the cost per byte. For the cost per signal, set ``MAX_ENTRY`` in ``isr_jitter.py`` to 4, so that the load is split into entries of 4 bytes, and raise ``--load-r5`` in steps. From about 200 entries at 40 kHz (an estimate; 150 ran) the main loop of the R5 locks out, and only reprogramming the board ends the measurement.
- Keep the PC idle during the runs: no documentation build, browser or other session on the test bench.

Step 7: CANape
--------------

Open the project in ``CANape/UZ_XCP`` or create an A2L file with ``gen_a2l.py`` (see :ref:`xcp_usage`), connect to the XCP device on UDP port 5556, and measure on ``DAQ_R5`` and on a slow raster.
To check a recording for lost samples, measure ``lifecheck`` on ``DAQ_R5``, see :ref:`xcp_diagnostics`.

- Before changing the CANape configuration because something is missing, check that both applications were built and flashed after the last change. A firmware that is older than the A2L file is the most common cause.
- After a change of the A2L file that affects the protocol settings, for example the unit of the time stamp, restart CANape. A running CANape keeps the settings it loaded.

.. _xcp_testing_pyxcp:

Benchmark with pyxcp
--------------------

``tools/xcp_test/xcp_bench_pyxcp.py`` checks the XCP slave with `pyxcp <https://github.com/christoph2/pyxcp>`_, an XCP master that shares no code with the tools of the UltraZohm.
It is meant for reviews and for comparing two firmware versions:

.. code-block:: bash

    pip install pyxcp
    python tools/xcp_test/xcp_bench_pyxcp.py --ip 192.168.1.233 --loads 300 938 1200 --seconds 20

The benchmark

- prints what the slave reports: identification, DAQ processor, time stamp resolution and the event channels,
- measures the round trip of ``SHORT_UPLOAD`` without DAQ,
- runs DAQ on ``DAQ_R5`` for each load of ``--loads`` (bytes per control cycle) with two DAQ lists: ``uz_xcp_control_cycle_count`` with the time stamp of the event, and a block of the OCM test area as the load.

For each load it checks that the cycle count of consecutive samples steps by exactly 1, that every value of the transport counter arrives once, and that the loss counters of the UltraZohm do not change.
It also prints the period of the control interrupt from the time stamps.
The DTOs are checked as raw frames: pyxcp decodes them in Python, which does not keep up with 40,000 samples of 150 values per second, while its receive path does.
The connection is set in ``tools/xcp_test/pyxcp_conf_uz.py``; ``--ip`` overrides the address.
pyxcp may warn ``Response wait extended by DAQ traffic``: a response waited behind DAQ data, which is expected.

Exit code 0: passed. 1: no connection, or the DAQ setup failed. 2: data was lost in the UltraZohm, or a check failed. 3: data was lost after the UltraZohm, on the network or in the PC (counter gaps that the loss counters of the UltraZohm do not explain).
A load above the DAQ budget is refused by the firmware and reported, not counted as a failure.

Result on the test bench (40 kHz, pyxcp 0.30.5, Windows PC with a USB Gigabit Ethernet adapter, 20 s per load):

.. list-table::
   :header-rows: 1
   :widths: 20 25 15 40

   * - Load per cycle
     - Samples, all present
     - Counter gaps
     - Period of ``ISR_Control`` (mean, min, max)
   * - 300 bytes
     - 800,038
     - 0
     - 25.000 µs, 23.98 µs, 25.97 µs
   * - 936 bytes (306 Mbit/s)
     - 800,044
     - 0
     - 25.000 µs, 24.23 µs, 25.86 µs
   * - 1200 bytes (392 Mbit/s)
     - 800,052
     - 0
     - 25.000 µs, 24.16 µs, 25.87 µs
   * - 1300 bytes
     - refused by the DAQ budget
     -
     -

The round trip of ``SHORT_UPLOAD`` was 0.21 ms median and 0.34 ms at the 99th percentile.

Functional checks
-----------------

After a change to the memory access rules, the DAQ configuration, the transport or the gateway, check the rules below with ``xcp_functional_checks.py``:

.. code-block:: bash

    python tools/xcp_test/xcp_functional_checks.py --ip 192.168.1.233

It prints one line per check and ``N of N checks passed`` at the end.
Exit code 0: all checks passed. 1: a check failed. 2: no connection, or the ELF file does not belong to the firmware on the board.
Close CANape first: the checks connect and disconnect many times, and the gateway follows the newest master.
For an R5 built with ``UZ_XCP_READ_ONLY`` set to 1, add ``--read-only``; then every write must be refused.
The write checks write back the bytes they have just read, so a broken gate cannot change memory.
Only the 8-byte checks write test patterns, into three counters of ``uz_xcp.c``, and restore them afterwards.

.. list-table::
   :header-rows: 1
   :widths: 55 45

   * - Action
     - Expected
   * - Write to a global or ``static`` variable (``.data``, ``.bss``)
     - accepted (``ERR_WRITE_PROTECTED`` with ``UZ_XCP_READ_ONLY``)
   * - Write to code, a constant, the heap, the stack, the TCM or the OCM
     - ``ERR_WRITE_PROTECTED``, counted in ``uz_xcp_write_denied_count``
   * - Write 8 bytes, aligned and unaligned
     - the bytes read back as written
   * - Read from the PL (``0x80000000``), from the memory of the A53 (``0x10000000``), from ``0x48000000`` or across the end of the DDR memory of the R5
     - ``ERR_ACCESS_DENIED``
   * - Read from address 0
     - ``ERR_ACCESS_DENIED``
   * - ODT entry of 241 bytes / of 240 bytes
     - ``ERR_OUT_OF_RANGE`` / accepted
   * - DAQ prescaler 2
     - ``ERR_OUT_OF_RANGE``
   * - More than about 1100 signals in one DAQ list
     - ``ERR_MEMORY_OVERFLOW``
   * - DAQ above the DAQ budget
     - ``ERR_DAQ_CONFIG`` at the start, counted in ``uz_xcp_daq_refused_count``
   * - Datagrams with a frame of length 0, a truncated frame or a frame longer than ``MAX_CTO``
     - dropped and counted in ``uz_xcp_gateway_rx_malformed_count``; the session goes on
   * - 30 times connect, DAQ of up to 1000 bytes per control cycle (within the budget), stop, disconnect
     - no failure, and none of the loss counters of the R5 and the A53 changes

On the test bench at 40 kHz, all 41 checks passed, and all 38 with ``--read-only`` on an R5 built with ``UZ_XCP_READ_ONLY``.

Debugging without XCP
---------------------

If XCP does not answer at all, the counters can still be read with the debugger.
In ``xsct``, ``mrd -force`` on the target ``PSU`` reads memory without halting a processor, for example the counters of the A53 from ``0xFFFFC008`` (see :ref:`xcp_diagnostics`).
The R5 counters are ``static`` variables of ``uz_xcp.c`` and ``uz_xcp_transport.c``; their addresses are in the ELF file.

To go back to the JavaScope, see :ref:`xcp_usage_select`.
