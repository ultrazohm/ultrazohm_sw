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

``ISR_Control`` interrupts the main loop of the R5, which runs the :ref:`state machine <r5_statemachine>`, the buttons and the external STOP.
If ``ISR_Control`` takes almost the whole ISR period, the main loop no longer runs and STOP has no effect while the outputs keep switching.

``uz_SystemTime_IsrStarvesMainLoop()`` returns ``true`` if the measured execution time of ``ISR_Control`` left the main loop less than ``UZ_ISR_MIN_MAIN_LOOP_TIME_US`` (default 2.5 µs) of the ISR period in 10 consecutive cycles, and ``false`` again after one short enough cycle.
The limit is a fixed time and not a share of the period: entering and leaving the interrupt takes about 1.8 µs that the measurement does not see, so the main loop stops below about 1.8 µs left at every ISR rate (measured on carrier board revision 3 at 10 kHz and 40 kHz).

The check is off by default.
Set ``UZ_ISR_STARVATION_CHECK_ENABLE`` to ``1U`` in ``uz_global_configuration.h`` (see :ref:`global_configuration`).
``ISR_Control`` in ``isr.c`` then requests the error state, which switches the outputs off and stops the control code:

.. code-block:: c

    uz_SystemTime_ISR_Tic();
    #if (UZ_ISR_STARVATION_CHECK_ENABLE == 1U)
    if (uz_SystemTime_IsrStarvesMainLoop(Global_Data.av.isr_samplerate_s) && (ultrazohm_state_machine_get_state() != error_state))
    {
        ultrazohm_state_machine_set_error(true);
    }
    #endif

The main loop calls ``uz_SystemTime_PrintIsrStarvation()``, which prints one line::

    RPU: ISR_Control left the main loop too little time in 10 consecutive cycles: execution time 105.1 us, allowed 97.5 us

A lasting overload trips the check again after every short enough cycle.
The function prints at most one line every 5 s, with the times of the latest trip.

The execution time and the period of ``ISR_Control`` are also slow data of the :ref:`JavaScope` (``ISR_ExecTime_us``, ``ISR_Period_us``).

.. doxygenfunction:: uz_SystemTime_IsrStarvesMainLoop

.. doxygenfunction:: uz_SystemTime_PrintIsrStarvation

Limits
^^^^^^

- Not detected: an ``ISR_Control`` that never returns, and a main loop that blocks itself.
- The check trusts the calculated period ``Global_Data.av.isr_samplerate_s``.
- Code that runs in ``ISR_Control`` in every state keeps running in the error state. If this code causes the overload, STOP does not clear the error: the R5 ends in an :ref:`assertion <assertions>` of the state machine with the outputs off and needs a reboot. Shorten that code.

IP Core
-------

- The AXI Timer v2.0 IP core is abstracted by ``uz_AxiTimer64Bit.h`` which wraps the Xilinx drivers (``xtmrctr.h``)
- Timer is called ``timer_uptime_64bit`` in Vivado Block Design

.. figure:: SystemTime_CounterVivado.png

   ``timer_uptime_64bit`` IP core for system time
