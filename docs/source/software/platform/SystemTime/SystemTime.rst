.. _systemTimeR5:

==============
System Time R5
==============

The ``uz_SystemTime`` can be used to read the total uptime of the UltraZohm and the number of executed ISR routines on the R5 processor.
See ``uz/uz_SystemTime/uz_SystemTime.h`` for API.

- Counter with 64-bit at 100 MHz for the uptime of the system.
- Uses Xilinx `AXI Timer v2.0 <https://www.xilinx.com/support/documentation/ip_documentation/axi_timer/v2_0/pg079-axi-timer.pdf>`_
- 64 Bit Mode enabled
- Timer will overflow in >5000 years after system boot
- Works with two 32-bit counter (*lower* and *upper* bits)
- Only one instance of system time is possible and only on the R5

Usage
-----

- Include ``uz/uz_SystemTime/uz_SystemTime.h`` and call the API
- Intended for usage in the ISR of the R5 processor
- Initialize the function outside of the ISR by calling ``uz_SystemTime_init()``
- Call ``uz_SystemTime_ISR_Tic()`` to start a time measurement, e.g., the first line of ISR
- Call ``uz_SystemTime_ISR_Toc()`` to stop the time measurement, e.g., last line of ISR
- Call the getter functions to read the system time that was read by **the last tic call**
- A lock prevents the call to ``toc`` before ``tic`` was called
- Calling ``toc`` before ``tic`` fires an :ref:`assertion <assertions>`
- Calling any function of the component before ``uz_SystemTime_init()`` fires an :ref:`assertion <assertions>`

.. warning:: The getter functions, e.g., ``uz_SystemTime_GetUptimeInMs()``, return the system time that was read out at the last call to ``uz_SystemTime_ISR_Tic()``! This is intended behavior to have the system time aligned with the start of the ISR.

Example
-------

The variable ``uptimeInMs`` holds the uptime in milliseconds at the start of ``ISR_Control``.
The variable ``IsrExectionTimeInUs`` holds the execution time of the ISR, which will be about 100 microseconds + some time for reading the timer.

.. code-block:: c

    void ISR_Control(void *data)
    {
      uz_SystemTime_ISR_Tic();
      float uptimeInMs=uz_SystemTime_GetUptimeInMs();
      usleep(100); // Do nothing for 100 microseconds
      uz_SystemTime_ISR_Toc();
    }

    int main (void){
    float IsrExectionTimeInUs=uz_SystemTime_GetIsrExectionTimeInUs();
    }


.. _isr_starvation_check:

ISR starvation check
--------------------

``ISR_Control`` interrupts the main loop of the R5, which runs the :ref:`state machine <r5_statemachine>` and reads the buttons and the external STOP.
If ``ISR_Control`` takes almost the whole ISR period, the main loop no longer runs: STOP has no effect while the outputs keep switching.

``uz_SystemTime_IsrStarvesMainLoop()`` detects this.
It compares the measured execution time of ``ISR_Control`` with the calculated ISR period.
``ISR_Control`` has to leave the main loop ``UZ_ISR_MIN_MAIN_LOOP_TIME_US`` (default 2.5 µs) of every period:

- At 10 kHz, ``ISR_Control`` may take 97.5 µs of the 100 µs.
- At 40 kHz, ``ISR_Control`` may take 22.5 µs of the 25 µs.

The function returns ``true`` after 10 consecutive cycles that took longer, and ``false`` again after one cycle that was short enough.
A single long cycle is not reported, since it delays the main loop by one period only.

The check is off by default.
Set ``UZ_ISR_STARVATION_CHECK_ENABLE`` to ``1U`` in ``uz_global_configuration.h`` to use it (see :ref:`global_configuration`).
``ISR_Control`` in ``isr.c`` then requests the error state of the :ref:`state machine <r5_statemachine>`:

.. code-block:: c

    uz_SystemTime_ISR_Tic();
    #if (UZ_ISR_STARVATION_CHECK_ENABLE == 1U)
    if (uz_SystemTime_IsrStarvesMainLoop(Global_Data.av.isr_samplerate_s) && (ultrazohm_state_machine_get_state() != error_state))
    {
        ultrazohm_state_machine_set_error(true);
    }
    #endif

In the error state the outputs are off and the control code in ``ISR_Control`` no longer runs.
If the control code caused the long execution time, the main loop runs again and STOP returns to the idle state.
The main loop calls ``uz_SystemTime_PrintIsrStarvation()``, which prints one line after the check started to report::

    RPU: ISR_Control leaves the main loop too little time: execution time 105.1 us, allowed 97.5 us

The execution time and the period of ``ISR_Control`` are also part of the slow data of the :ref:`JavaScope` (``ISR_ExecTime_us``, ``ISR_Period_us``).

.. doxygenfunction:: uz_SystemTime_IsrStarvesMainLoop

.. doxygenfunction:: uz_SystemTime_PrintIsrStarvation

Why a fixed time
^^^^^^^^^^^^^^^^

Entering and leaving the interrupt takes about 1.8 µs that the measurement between ``uz_SystemTime_ISR_Tic()`` and ``uz_SystemTime_ISR_Toc()`` does not see.
The main loop therefore stops at the same remaining time at every ISR rate.
Measured with the template ``ISR_Control`` and an added delay (carrier board revision 3, one iteration of the template main loop takes about 2.4 µs):

.. list-table:: Main loop iterations per second over the time that ``ISR_Control`` leaves (ISR period minus measured execution time)
   :widths: 30 35 35
   :header-rows: 1

   * - Time left
     - ISR rate 10 kHz
     - ISR rate 40 kHz
   * - 3.0 µs
     - 4700
     - 18200
   * - 2.5 µs
     - 2800
     - 10300
   * - 2.0 µs
     - 900
     - 3400
   * - 1.8 µs to 1.9 µs
     - 80, gaps of 29 ms
     - 800, gaps of 12 ms
   * - 1.6 µs
     - 0
     - 0

Limits
^^^^^^

- An ``ISR_Control`` that never returns is not detected, since the check runs at the start of the next ``ISR_Control``.
- A main loop that blocks itself while ``ISR_Control`` is short is not detected.
- The check trusts the calculated ISR period ``Global_Data.av.isr_samplerate_s``.
- Code that runs in ``ISR_Control`` in every state keeps running in the error state. If it causes the long execution time, the outputs stay off, but the main loop stays short of time: below about 1.8 µs it does not run at all, so STOP has no effect and nothing is printed until that code takes less time. STOP does not clear this error: after STOP, ``ISR_Control`` requests the error state again while the main loop is still entering the idle state. The assertion in the state machine then fails (see :ref:`assertions`) and the R5 stays in the assertion with the outputs off until it is rebooted. Shorten that code instead.

IP Core
-------

- The AXI Timer v2.0 IP core is abstracted by ``uz_AxiTimer64Bit.h`` which wraps the Xilinx drivers (``xtmrctr.h``)
- Timer is called ``timer_uptime_64bit`` in Vivado Block Design

.. figure:: SystemTime_CounterVivado.png

   ``timer_uptime_64bit`` IP core for system time