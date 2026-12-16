.. _deskbench_software:

==========
Software 
==========

Following, the step-by-step setup of the software implementation is shown, to successfully commission the deskbench.

1. Make sure you complete the whole :ref:`getting_started` section, to guarantee you can flash the UZ and connect to the :ref:`JavaScope`.

2. :ref:`clone` and checkout the feature-branch feature/ZC/Deskbench.

::

   git clone https://bitbucket.org/ultrazohm/ultrazohm_sw.git
   git checkout feature/ZC/Deskbench

3. Open vitis and create the workspace, see :ref:`genvitis`.

4. Power up UZ, set the power supply to 48V and a 5A current limit and try to debug the UZ and get a connection to the :ref:`JavaScope` GUI.

.. image:: Deskbench/connected_1.png
  :height: 500
  :align: center

5. Press ``Enable System`` and ``Enable Control``, set a reference speed for the left motor ,e.g. 500 rpm, in the respective input field of the GUI and press ``set``. Now the load machine should spin at 500 rpm.

.. image:: Deskbench/connected_2.png
  :height: 500
  :align: center

6. Set a q-current reference, e.g. 4A, in the respective input field of the GUI and press ``set``. Now the phase currents, dq-currents and the torque (should be around 1 Nm) are visible in the scope.
For better visibility, the currents have an offset of +-5A. 

.. image:: Deskbench/connected_3.png
  :height: 500
  :align: center

Now everything is properly setup and the deskbench the user can extend functionality with own algorithms or simply investigate the performance of the implemented control algorithm.

Control structure
==================

The control structure in software is organized into three components. Two static functions in ``isr.c`` handle the control of the left and right motors.
Therefore, the left motor is speed-controlled and serves as the load machine, while the right motor is used for testing algorithms.
The third component is responsible for reading and converting measurement data, such as phase currents.
Several safety features are implemented, such as monitoring current limits and inverter temperatures. 
If any of these conditions are met, the UZ transitions into ``idle_state``, resetting all instances and reference values.
Allocation and assigning controller parameters, filters and motor parameter is managed in ``pi_foc_init.c``. 
Additionally, controller adjustments can be made in real-time during operation using the Javascope GUI within the ``MoreSendAndReceive`` section.

.. image:: Deskbench/controller_adjustment.png
  :height: 500
  :align: center

RL current control
==================

The DUT backend ``rl_real`` replaces the current controller of the DUT by a neural network with 9 inputs, one hidden layer with 64 neurons and the d- and q-voltage as outputs.
The network runs in the 10 kHz ISR of the R5 and is trained online on the host PC with DDPG or TD3.

1. In ``idle_state`` press ``rl_real``, then ``Enable System`` and ``Enable Control``. The DUT inverter is enabled and stays tristated until an episode runs.

2. Send field 7 ``RL-PM-Enable`` switches the prime mover on (1) or off (0). It takes over the shaft at its present speed and then follows ``speed_ref_prime_mover`` with 1000 rpm/s. With the prime mover off the shaft is free.

3. ``applications/pt1/train_pt1_live.py`` does these steps by itself and runs the episodes, the training and the weight uploads. ``applications/pt1/train_song.py`` uses a song as exploration signal.

By default the d- and q-current references change in steps. The option ``--no-jump`` (send field 8 ``RL-No-Jump``) moves them along the inclined sine instead, which reduces the stress on the bench.

A phase current of the DUT above 5 A, phase currents that do not sum to zero or a DC-link voltage above 51 V tristate the DUT in the same ISR and stop the platform.
The firmware for this backend uses 40 JavaScope channels, so the Java JavaScope does not connect; use ``ultrazohm_cli`` and ``ultrazohm_dataviewer``.
Interface, safety notes and all options are described in ``applications/pt1/README.md``.
