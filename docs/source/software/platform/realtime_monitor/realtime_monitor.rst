.. _realtime_monitor:

=================
Real-time monitor
=================

``ISR_Control`` runs the control algorithm at the control frequency (default 10 kHz); the main loop runs everything else:
the front-panel buttons, the STOP from the GUI and the :ref:`R5 state machine <r5_statemachine>`.
If ``ISR_Control`` takes a full control period, or almost one, the main loop never gets its turn:
STOP stops working, the error state is never entered, and the outputs keep switching (issue #43).
Nothing in the PL switches the outputs off by itself.

The real-time monitor (``uz/uz_realtime_monitor``) notices this on the R5 and requests the error state, which switches the outputs off.
It is on by default.

What it detects
===============

.. list-table::
   :widths: 30 45 25
   :header-rows: 1

   * - Case
     - Check
     - Reaction
   * - Main loop starved: ``ISR_Control`` leaves no time for the main loop (too much user code in the ISR, a measurement setup that is too large)
     - The main loop increments a heartbeat once per iteration, ``ISR_Control`` checks it once per control period.
       No change for ``UZ_REALTIME_MONITOR_MAIN_LOOP_TIMEOUT_MS`` trips the monitor.
     - Error state, error code ``UZ_ERROR_RT_MAIN_LOOP_STARVED``
   * - ISR overrun: ``ISR_Control`` itself takes a full control period
     - ``ISR_Control`` is timed with the CPU cycle counter.
       ``UZ_REALTIME_MONITOR_OVERRUN_TRIP_COUNT`` overruns in a row trip the monitor.
     - Error state, error code ``UZ_ERROR_RT_ISR_OVERRUN``
   * - Main loop hangs: an endless loop or a blocking call in the main loop
     - As for a starved main loop.
     - Error state, error code ``UZ_ERROR_RT_MAIN_LOOP_STARVED``
   * - Control interrupt missing: trigger misconfigured, PL counter stopped, interrupt left disabled
     - The main loop checks that ``ISR_Control`` ran within ``UZ_REALTIME_MONITOR_ISR_MISSING_MS`` while the outputs are on.
     - Error state, error code ``UZ_ERROR_RT_CONTROL_INTERRUPT_MISSING``

Not detected: a dead R5 (endless wait inside ``ISR_Control``, data abort, undefined instruction).
The R5 cannot see that itself; the watchdog in the PL is planned for it (issue #43).
A halted debugger stops the ISR and the main loop together and never trips the monitor.
Single long cycles (cold caches at start, a print in the ISR) are counted but do not trip.

Reaction
========

The monitor requests the error state with ``ultrazohm_state_machine_request_error()``:

#. The FPGA outputs are switched off at once, in the same ``ISR_Control`` (two register writes, about 1.3 µs).
#. ``ultrazohm_state_machine_get_state()`` reports ``error_state`` from now on, so the ISR template skips the user control code from the next cycle on.
#. The error LED is on and the error code is latched for the GUI.
#. The main loop completes the transition to the error state at its next step, as for every other error.

The monitor runs in every state of the state machine, so a trip while the system is idle also enters the error state.
The way out is the normal one: STOP returns the system to idle, which re-arms the monitor.
If the cause is still there, the monitor trips again after the next enable.
If the platform part of ``ISR_Control`` alone does not fit into the period (e.g. the template ISR at 100 kHz), the main loop does not recover after the trip either: reduce the load or the control frequency and rebuild.

Configuration
=============

Switches in ``uz_global_configuration.h``, the defaults are repeated in ``uz_realtime_monitor.h``:

.. list-table::
   :widths: 45 10 45
   :header-rows: 1

   * - Define
     - Default
     - Meaning
   * - ``UZ_REALTIME_MONITOR_ENABLE``
     - ``1``
     - ``0``: the monitor hooks are empty.
   * - ``UZ_REALTIME_MONITOR_MAIN_LOOP_TIMEOUT_MS``
     - ``100``
     - No main-loop iteration for this long: error state. ``0``: check off.
       A main loop that blocks longer on purpose (``uz_printf`` of a long line, ``sleep()``) trips it as well.
   * - ``UZ_REALTIME_MONITOR_OVERRUN_TRIP_COUNT``
     - ``3``
     - Consecutive ``ISR_Control`` runs of at least one control period: error state. ``0``: count only.
   * - ``UZ_REALTIME_MONITOR_ISR_MISSING_MS``
     - ``10``
     - No control interrupt for this long while the outputs are on: error state. ``0``: check off.
   * - ``UZ_REALTIME_MONITOR_TEST_HOOKS``
     - ``0``
     - ``1``: adds the bench-test variables described below.

With the defaults, an overrun trips after three control periods (300 µs at 10 kHz) and a starved main loop after 100 ms.

Reporting
=========

- ``uz_realtime_monitor_status`` (``uz_realtime_monitor_status_t``): state, error code, trip and overrun counters, run time of the last ``ISR_Control``, longest run time, shortest free time between two runs and the longest main-loop gap since the last re-arm.
  Times are in CPU cycles (2 ns at 500 MHz), gaps in control periods. Read it with the debugger or XCP.
- One line on the UART from the main loop when the monitor trips or is re-armed, for example
  ``RPU: Real-time monitor: ISR overrun (error code 0x102), outputs off. ISR_Control max 51234 of 50000 cycles, main loop gap max 3 periods``.
  The start-up messages list the active thresholds.
- JavaScope: the ``error code`` field shows ``JSSD_FLOAT_Error_Code``, which is ``ultrazohm_state_machine_get_error_code()``, and the error LED indicator follows the state.
  ``Error Reset`` clears the code (see :ref:`error_codes`).

.. _error_codes:

Error codes
===========

``uz/uz_error_code/uz_error_code.h`` defines the error codes of the platform: 16 bit, high byte = category, low byte = cause.
The code names the cause; today every code leads to the error state.

- ``0x01xx``: raised by the platform (real-time monitor, ``ultrazohm_state_machine_set_error()``).
- ``0x02xx`` to ``0x05xx``: reserved for the application error handling of issue #132 (overcurrent, DC-link voltage, overspeed, sensors, hardware supervision). The platform does not raise them yet.
- ``0x8000`` and above: free for user applications.

User code raises an error with ``ultrazohm_state_machine_request_error(code)``, from the ISR or the main loop.
The last code stays readable after STOP until ``Error Reset`` in JavaScope (``ultrazohm_state_machine_clear_error_code()``).
JavaScope shows the code as a decimal number, e.g. ``258`` for ``UZ_ERROR_RT_ISR_OVERRUN`` (``0x0102``).

Cost and limits
===============

- Per control period: two reads of the CPU cycle counter and the evaluation on cached data, estimated below 0.1 µs (not measured yet). One read of the heartbeat in the ISR, one increment in the main loop.
- The run time of ``ISR_Control`` is measured from ``uz_SystemTime_ISR_Tic()`` to ``uz_SystemTime_ISR_Toc()``.
  The interrupt entry and exit of the BSP (register save, GIC acknowledge) are not included, so an ISR slightly below one period can still starve the main loop. The heartbeat check catches that.
- The cycle counter wraps every 8.6 s at 500 MHz; the differences stay valid for control periods up to 4 s.
- A fork with its own ``main.c`` must call ``uz_realtime_monitor_init()`` after ``uz_SystemTime_init()``; otherwise the first ``ISR_Control`` fails an assertion.

Bench tests
===========

With ``UZ_REALTIME_MONITOR_TEST_HOOKS 1``, two variables can be written with the debugger or XCP:

- ``uz_realtime_monitor_test_isr_load_cycles``: busy-wait added at the end of every ``ISR_Control``, in CPU cycles.
  97 % of a period (48500 cycles at 10 kHz) starves the main loop, 110 % overruns.
- ``uz_realtime_monitor_test_block_main_loop``: ``true`` hangs the main loop until the flag is cleared again.

Expected in all cases: error LED on, outputs off (scope on a gate pin), the UART line, the error code in JavaScope, and STOP returns the system to idle.

Measured on 2026-12-01 (carrier board revision 3, 10 kHz, template ISR with JavaScope: 16.3 µs run time, 50000 cycles per period, load set through a send field):

- Load 110 % (ISR run time 110.5 µs): trip after three periods, ``ISR overrun``, error code 258 visible in JavaScope while the main loop was completely starved (42946 periods).
  The UART line appeared as soon as the load was removed, then STOP re-armed the monitor.
- Load 98 % (98.1 µs): the main loop crawls and the monitor trips within 5 to 15 s, ``main loop starved``, error code 257, longest gap about 1050 periods.
- Load 95 % (94.3 µs) for 30 s and 50 % (66.4 µs) for 60 s in control state: no trip.
- Main loop hang: error LED and error code 257 through the ISR within 100 ms; the error state completed once the main loop ran again.
- While idle, the overrun load trips the monitor as well (error code 258 within 0.1 s). STOP returned the system to idle after every trip, it stayed idle, and the next enable worked; the starvation load then tripped the monitor again after 14 s.

Implementation
==============

- ``uz_realtime_monitor_core.c``: the decision core, pure C, tested with Ceedling (``test/uz/uz_realtime_monitor``).
- ``uz_realtime_monitor.c``: the R5 glue. It reads the Cortex-R5 cycle counter (PMCCNTR, one instruction, no bus access),
  feeds the core from ``uz_SystemTime_ISR_Tic()`` and ``uz_SystemTime_ISR_Toc()``, publishes the status and prints the UART line from ``ultrazohm_state_machine_step()``.
- The ISR owns the monitor state. The main loop only writes the heartbeat and a re-arm request, which the ISR applies at its next run. No locks are needed.
- ``uz_axigpio_enable_pwm_and_power_electronics()`` and its disable counterpart mask IRQ around their read-modify-write of the GPIO register,
  so the ISR cannot switch the outputs off between the read and the write of the main loop.

Reference
=========

.. doxygenfunction:: uz_realtime_monitor_init

.. doxygenfunction:: uz_realtime_monitor_print_configuration

.. doxygenfunction:: uz_realtime_monitor_isr_enter

.. doxygenfunction:: uz_realtime_monitor_isr_exit

.. doxygenfunction:: uz_realtime_monitor_main_loop_tick

.. doxygenfunction:: uz_realtime_monitor_rearm

.. doxygenstruct:: uz_realtime_monitor_status_t
   :members:

.. doxygenenum:: uz_error_code_t
