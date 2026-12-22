.. _assertions:

==========
Assertions
==========

The UltraZohm uses assertions to handle errors.

.. warning:: The UltraZohm error handling follows the concept to fail loudly, i.e., all assertions stop the processor and require a power cycle (and code changes to fix the bug that caused the failing assertion).

Reference
---------

.. doxygendefine:: uz_assert

.. doxygendefine:: uz_assert_not_NULL

.. doxygendefine:: uz_assert_not_zero_uint32

.. doxygendefine:: uz_assert_not_zero_int32

.. doxygendefine:: uz_assert_not_zero_int

.. doxygendefine:: uz_assert_not_zero_unsigned_int

.. doxygendefine:: uz_assert_false

How to use
----------

Use assertions to guarantee that the conditions and limits of a function are met at runtime.
Use ``uz_assert()`` or ``uz_assert_not_NULL()`` from the :ref:`HAL`.

Example code:

.. code :: c

    #include "uz/HAL.h"
    #define LIMIT 10

    function void fnc(int *foo, int bar){
        uz_assert_not_NULL(foo);
        uz_assert(bar < LIMIT);
        // do something 
    };


If the assertion fails, the following message is printed to the serial console to see where the assertions failed:

.. code :: c

    Assertion in file /home/ts/Dokumente/ultrazohm_testbench/ultrazohm_sw/vitis/software/Baremetal/src/main.c on line 135


Assertion callback
------------------

The assertion callback tells the UltraZohm to execute the function ``uz_assertCallback`` if an assertion fires:

.. code :: c

    Xil_AssertSetCallback((Xil_AssertCallback) uz_assertCallback);

The function ``uz_assertCallback`` prints the file and line to the terminal in which the assertion failed.
Furthermore, the callback calls ``ultrazohm_state_machine_set_error(true)`` (see :ref:`r5_statemachine`), which disables the FPGA outputs and turns on the error LED.
The ISR is not stopped: after an assertion in the main loop, ``ISR_Control`` keeps running without the control algorithm; after an assertion in the ISR, the processor stays in the ISR.
If an assertion fires before the GPIOs are initialized in ``main.c``, the drivers that ``ultrazohm_state_machine_set_error`` uses assert as well and that second assertion is printed, too.
Use the Vitis Serial Terminal to display the messages.
After that, the system is kept in an infinite error loop.
To reset the error, you have to reboot.
Note that there is no error handling / exceptions since assertions are used to prevent wrong function calls which have to be fixed in the source code.
Common examples are the passing of ``NULL`` pointers or passing wrong arguments to init function (e.g. wrong base address, violation of min/max values). 

Exception handlers
------------------

A data abort, a prefetch abort, or an undefined instruction (e.g., a wild pointer, a corrupted stack, a jump into data) is not an assertion: the handlers of the BSP stay in an infinite loop with the FPGA outputs left on.
``uz_rpu_assert_configuration()`` therefore registers UltraZohm handlers for these three exceptions together with the assertion callback.
They print the exception and the address of the faulting instruction to the serial console, for example

.. code ::

    RPU: Undefined instruction at 0x00012345. Outputs off, reboot required.

and call ``ultrazohm_state_machine_set_error(true)`` like the assertion callback, which disables the FPGA outputs and turns on the error LED.
Then they stay in the infinite loop of the BSP handler.
Neither ``ISR_Control`` nor the main loop run afterwards, and a reboot is required.
Before the GPIOs are initialized in ``main.c``, the drivers that ``ultrazohm_state_machine_set_error`` uses assert as well, the same as for an assertion at that point.
If the abort was caused by an access to the PL (e.g., a hung AXI bus), the register access in ``ultrazohm_state_machine_set_error`` may abort again.

.. doxygenfunction:: uz_rpu_assert_configuration

Implementation
--------------

The implementation relies on ``xil_assert.h`` (part of libmetal).
While ``xil_assert.h`` provides assert macros (e.g., ``Xil_AssertVoid``), these use ``return`` in the marko.
This results in multiple warnings, MISRA violations and causes bugs in functions that return a ``struct``.
Thus, we do not use them!
The ``uz_assert`` macro is *function like* but has to be implemented as a macro to use ``__FILE__`` and ``__LINE``.
The ``uz_assert`` macro is wrapped in a ``do{..}while(0)`` statement to ensure the right behavior regarding ``;``

Further information:

- https://interrupt.memfault.com/blog/asserts-in-embedded-systems
- https://stackoverflow.com/questions/154136/why-use-apparently-meaningless-do-while-and-if-else-statements-in-macros
- https://github.com/zephyrproject-rtos/zephyr/blob/b8add4aa0b20b3b15c989ee1a03443ba154d06a7/include/sys/__assert.h#L54-L60
- https://wiki.sei.cmu.edu/confluence/display/c/PRE10-C.+Wrap+multistatement+macros+in+a+do-while+loop
