.. _r5_statemachine:

================
R5 state machine
================

The state of the UltraZohm is controlled by a state machine in the R5 (``uz_platform_state_machine.c``).
The initialization of the system is not part of the state machine and is done in ``main.c`` of the R5.

.. _state_machine_figure:

.. mermaid::

    stateDiagram-v2
        [*] --> Idle
        Idle --> Running: Enable System
        Running --> Control: Enable Control
        Control --> Error: Error
        Running --> Error: Error
        Idle --> Error: Error
        Error --> Idle: Stop
        Running --> Idle: Stop
        Control --> Idle: Stop
        state "Idle" as Idle: Slowly blink ready LED
        state "Running" as Running: Blink ready LED <br> Enable FPGA outputs
        state "Control" as Control: Blink ready LED <br> Turn on running LED <br> Enable control algorithm
        state "Error" as Error: Disable FPGA outputs <br> Turn on error LED

The figure above shows the four states of the UltraZohm:

- Idle
- Running
- Control
- Error

The implicit state *assertion* is not shown (see :ref:`assertions`).
If an assertion is triggered in any state, the assertion callback requests the error state (FPGA outputs off, error LED on) and the processor stays in the assertion loop until it is rebooted.
From error state, the system returns to idle when a stop input is present.
The state machine has the following input variables:

- Enable system
- Enable control
- Stop
- Error

For all UltraZohm versions >2, enable system, enable control, and stop are available as buttons on the front panel.
Additionally, these signals can be set using the :ref:`JavaScope` setter functions (e.g., ``ultrazohm_state_machine_set_enable_system``).
The effective state machine inputs are updated in every ``ultrazohm_state_machine_step`` by merging both sources:

- Enable system = front-panel button ``OR`` latched JavaScope request
- Enable control = front-panel button ``OR`` latched JavaScope request (only considered in running state)
- Stop = front-panel stop ``OR`` latched JavaScope request (plus optional external stop, if enabled at compile time)

JavaScope requests are latched by the setter functions and consumed (cleared) once per ``ultrazohm_state_machine_step``.
A stop input takes priority: any pending enable requests are discarded in the same step that stop is active.
The input ``Error`` is only set from software with ``ultrazohm_state_machine_set_error(true)``, for example by user code in ``ISR_Control``, by ``My_Button_1`` in ``ipc_ARM.c``, or by the assertion callback.
The function can be called from any context, including the ISR.
In the same call it disables the FPGA outputs and turns on the error LED, and from then on ``ultrazohm_state_machine_get_state`` returns ``error_state``, so the ISR skips the control algorithm.
It does not run the state machine in the caller's context.
The next ``ultrazohm_state_machine_step`` in the main loop completes the transition to the error state, also if another transition was still pending (e.g., to *Running*, which would enable the FPGA outputs), and prints one line to the serial console:

.. code ::

    RPU: Error state entered because ultrazohm_state_machine_set_error(true) was called. PWM and power electronics are disabled, STOP returns to idle.

The different states are indicated by the status of the LEDs on the front panel.
The main difference between the states is that no output signals are routed through the CPLD (*gate signals* are off) if the system is not in the state *Running* or *Control*.
Likewise, the control algorithm in the ISR is not executed, if the system is not in the state *Control*.

The following table shows the complete state table.
In this table, ``Enable System``, ``Enable Control``, and ``Stop`` refer to the merged effective inputs described above.

.. csv-table:: State table with inputs and outputs of the UltraZohm
    :file: r5_statemachine_table.csv
    :widths: 10 10 10 10 10 10 10 10 10 10 10 10
    :header-rows: 3




Software reference
==================

.. doxygenenum:: platform_state_t

.. doxygenfunction:: ultrazohm_state_machine_get_state

.. doxygenfunction:: ultrazohm_state_machine_step

.. doxygenfunction:: ultrazohm_state_machine_set_enable_system

.. doxygenfunction:: ultrazohm_state_machine_set_enable_control

.. doxygenfunction:: ultrazohm_state_machine_set_stop

.. doxygenfunction:: ultrazohm_state_machine_set_error

.. doxygenfunction:: ultrazohm_state_machine_get_enable_system

.. doxygenfunction:: ultrazohm_state_machine_get_enable_control

.. doxygenfunction:: ultrazohm_state_machine_is_control_state

.. doxygenfunction:: ultrazohm_state_get_led_running

.. doxygenfunction:: ultrazohm_state_get_led_ready

.. doxygenfunction:: ultrazohm_state_get_led_error
