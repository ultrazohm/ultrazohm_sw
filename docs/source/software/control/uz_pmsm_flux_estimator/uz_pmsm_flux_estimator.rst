.. _uz_pmsm_flux_estimator:

PMSM active-flux estimator
==========================

The active-flux estimator calculates the electrical rotor angle and signed electrical speed of a permanent magnet
synchronous machine (PMSM) from stator voltage and current. It needs no rotor position signal.
You can run it alongside encoder-based field-oriented control (FOC) to compare the estimates with the measured rotor motion.

The estimator is designed for medium and high speeds on surface-mounted PMSMs and interior PMSMs with a linear magnetic model.
At low speed the voltage induced by rotor motion becomes small, so voltage offsets and errors in the stator resistance
have a greater influence on the estimated angle. Use a separate position source for startup and reversal through standstill.

How the estimator works
-----------------------

The *active flux* is a magnetic flux vector that points along the rotor d-axis under the conditions described below.
Each instance keeps its own filter history and a :ref:`position-to-speed phase-locked loop (PLL) <pos_to_speed_pll>`.

#. **Estimate the flux.** A filtered voltage model processes the stationary alpha and beta components independently.
   Subtracting the current contribution associated with the q-axis inductance gives the filtered active-flux vector.
#. **Track the rotation.** Once the flux magnitude reaches the configured minimum, the PLL tracks the vector's
   direction and estimates signed electrical speed.
#. **Correct the angle.** The filter shifts the direction of the flux vector. The estimator uses the PLL speed
   to correct this shift in either direction of rotation. The reported angle comes from the current flux sample.
#. **Check plausibility.** The estimator monitors flux magnitude, speed and the difference between the raw
   flux angle and the PLL prediction. All three checks must pass for the configured acquisition time.

.. mermaid::

   flowchart TD
      U["Time-aligned voltage and current"] --> F["Filtered voltage model on alpha and beta"]
      F --> A["Subtract Lq times current"]
      A --> M["Flux magnitude and raw angle"]
      M --> P["PLL on raw angle"]
      P --> C["Signed phase correction using electrical speed"]
      M --> C
      M --> V["Flux, speed and phase checks with consecutive-sample dwell"]
      P --> V

Configuration and use
---------------------

**Before building**, set ``UZ_PMSM_FLUX_ESTIMATOR_MAX_INSTANCES`` in ``uz_global_configuration.h`` and reserve one
``UZ_POS_TO_SPEED_PLL_MAX_INSTANCES`` slot per estimator in addition to other PLL users. Both defaults are zero.

**At startup**, call ``uz_pmsm_flux_estimator_init`` once per instance. The only machine parameters are the stator phase resistance
and q-axis inductance. Set ``sampling_time_seconds`` to the interval between calls.

**At each sample**, pass the applied stator voltage in volts and the measured stator current in amperes to
``uz_pmsm_flux_estimator_step``. Both inputs use ``uz_3ph_alphabeta_t`` and must represent the same instant in
the same stationary frame. If you use the voltage command, account for voltage limiting and the delay between
command and application at the motor.

In ``uz_3ph_alphabeta_t``, ``gamma`` is the zero-sequence component, equal to the average of the three phase values.
The estimator uses only ``alpha`` and ``beta`` from both inputs and always returns zero for ``flux_alphabeta_Vs.gamma``.

.. code-block:: c

   // Once during initialization, here for a 10 kHz sampling rate
   uz_pmsm_flux_estimator_config_t config = {
       .R_ph_Ohm = 0.2715f, .Lq_Henry = 240e-6f,
       .sampling_time_seconds = 100e-6f, .cutoff_frequency_Hz = 5.0f,
       .pll_kp = 628.3185f, .pll_ki = 98696.044f,
       .minimum_omega_el_rad_per_sec = 62.832f, .minimum_flux_magnitude_Vs = 0.010f,
       .maximum_pll_phase_error_rad = 0.087266f, .acquisition_time_seconds = 0.020f
   };
   uz_pmsm_flux_estimator_t* estimator = uz_pmsm_flux_estimator_init(config);

   // Once per sampling interval in the control ISR
   uz_pmsm_flux_estimator_output_t sample = uz_pmsm_flux_estimator_step(estimator, voltage_V, current_A);

Read ``sample.theta_el_rad`` for the rotor angle in electrical radians and ``sample.omega_el_rad_per_sec``
for signed electrical speed in rad/s. To investigate a loss of tracking, inspect the flux vector and magnitude,
the raw flux angle and the PLL phase error returned with the same sample.

.. warning::

   ``sample.is_valid`` indicates that the internal plausibility checks have passed. A voltage offset, incorrect
   motor parameters or a timing error can still bias the angle. Speed can also lag during acquisition.
   Verify angle and speed against an independent rotor reference before using the estimates for feedback.

**After a missed or stale sample**, call ``uz_pmsm_flux_estimator_reset(estimator)`` before passing the next
fresh voltage and current pair. Reset clears the filter, PLL and acquisition history and keeps the configuration.
The estimator cannot detect a dropout from finite zeros or repeated values alone.

Acquisition and recovery
------------------------

The first call after initialization or reset primes the filter and returns zero diagnostics with ``is_valid`` false.
When the flux first reaches the threshold, the PLL starts at the raw flux angle with zero speed.
Validity begins on the Nth consecutive sample that meets all three conditions below.

* Flux magnitude is at least ``minimum_flux_magnitude_Vs``.
* Absolute electrical speed is at least ``minimum_omega_el_rad_per_sec`` and below the Nyquist limit :math:`\pi/T_s`.
* Absolute PLL phase error is at most ``maximum_pll_phase_error_rad``.

N is the ceiling of the float32 ratio of ``acquisition_time_seconds`` to ``sampling_time_seconds``.
At 10 kHz, the example's 20 ms acquisition time requires 200 consecutive qualifying samples.
With zero acquisition time, the first qualifying sample suffices.
Any failed check clears validity immediately and restarts the count.

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Condition
     - Output and recovery
   * - Flux below the minimum
     - The flux vector and magnitude remain available. Other diagnostics are zero.
       The PLL restarts at the raw angle and zero speed when flux recovers.
   * - Speed below the minimum
     - The PLL keeps tracking. The reported angle equals the raw flux angle.
   * - Excessive phase error
     - The PLL keeps tracking and the estimator continues to report diagnostics.
   * - Speed at or above Nyquist, or a nonfinite PLL result
     - The estimator keeps the flux and filter history, zeros the angle, speed and phase diagnostics,
       and restarts the PLL on the next sample with sufficient flux.
   * - Nonfinite alpha or beta input, or filter overflow
     - The estimator resets and returns zero diagnostics. The next finite sample initializes the filter.

The speed check applies to the PLL output. A physical speed above Nyquist can alias into the accepted range.

Active-flux model and implementation
------------------------------------

In rotor coordinates, the stator flux linkage vector is :math:`\psi_s=(\Psi_\mathrm{PM}+L_d i_d, L_q i_q)`.
Subtracting :math:`L_q i = (L_q i_d, L_q i_q)` gives the active-flux vector [#active]_ [#ipmsm]_.
The term :math:`L_q i_q` cancels the q-axis component, while :math:`L_q i_d` is subtracted from the d-axis component.

.. math::

   \psi_a = \psi_s - L_q i, \qquad
   \psi_{a,d} = \Psi_\mathrm{PM} + (L_d-L_q)i_d, \qquad \psi_{a,q}=0.

For a surface machine with equal d- and q-axis inductances, the active flux equals the permanent magnet linkage.
For an interior machine it varies with d-axis current. **The d-axis component must stay positive.**
A negative value reverses the vector and introduces a half-turn error. Saturation and cross-coupling can invalidate
the linear model.

.. tikz:: Flux vectors in rotor coordinates for positive active flux and positive q-axis current.
   :align: center

   \draw[->,gray] (-0.2,0) -- (4.4,0) node[right] {$d$};
   \draw[->,gray] (0,-0.2) -- (0,2.4) node[above] {$q$};
   \draw[->,thick] (0,0) -- (2.1,0) node[midway,below] {$\psi_a$};
   \draw[->,thick] (2.1,0) -- (3.4,1.8) node[midway,right] {$L_q i$};
   \draw[->,thick] (0,0) -- (3.4,1.8) node[midway,above] {$\psi_s$};

The voltage model uses :math:`u-R_s i` to track changes in stator flux. A first-order filter limits drift from voltage offsets.
For cutoff :math:`\omega_c=2\pi f_c`, the continuous state on each stationary axis satisfies

.. math::

   \dot{x} = -\omega_c x + u - (R_s-\omega_c L_q)i, \qquad \psi_f=x-L_q i.

Applying the Tustin discretization with sample interval :math:`T_s` gives

.. math::

   R_\mathrm{eff} &= R_s-\omega_c L_q, \qquad v_k=u_k-R_\mathrm{eff}i_k,\\
   a &= (2-\omega_c T_s)/(2+\omega_c T_s), \qquad b=T_s/(2+\omega_c T_s),\\
   x_k &= a x_{k-1}+b(v_k+v_{k-1}), \qquad \psi_{f,k}=x_k-L_q i_k.

The first sample sets :math:`x=L_q i` and saves the effective voltage. Integration starts on the second sample.
The direction of the filtered flux gives ``theta_raw_el_rad``. At or above the minimum absolute speed the estimator
subtracts the signed phase lead :math:`\operatorname{sgn}(\omega)\operatorname{atan2}(\omega_c,|\omega|)`.
Both angles are in :math:`[0,2\pi)`.

The PLL uses one pole pair because its input angle is already electrical. The phase error is the raw angle minus
the PLL prediction **before** the step, wrapped to :math:`[-\pi,\pi)`. The reported speed is the integral speed
at the beginning of that step. For constant electrical acceleration :math:`\alpha`, the approximate speed bias of the
locked PLL alone is :math:`-\alpha(K_p/K_i-T_s/2)`. In the complete estimator the filter phase also varies during acceleration.

Choosing the cutoff and PLL gains
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

A higher cutoff reduces the effect of a constant voltage offset but increases attenuation and phase lead at low speed.
In the continuous model, a stationary voltage offset produces a steady flux bias :math:`\Delta u/\omega_c`,
and the magnitude at constant speed scales by :math:`|\omega|/\sqrt{\omega^2+\omega_c^2}`.
Choose the cutoff for the lowest intended speed and set the flux threshold above the expected disturbance floor
[#integrator]_ [#parameters]_.

Check the full speed range at the intended sample interval. With few samples per electrical period, the discrete
filter leaves a current-dependent error in the flux estimate. At very small :math:`\omega_c T_s`, the filter pole
approaches one and float32 rounding can substantially change the DC gain.

For an initial small-signal PLL design, choose :math:`K_p=2\zeta\omega_n` and :math:`K_i=\omega_n^2`.
The example uses a natural frequency of 50 Hz (:math:`\omega_n=2\pi\,50\;\mathrm{rad/s}`) and critical damping (:math:`\zeta=1`).
The discrete PLL requires :math:`K_p>K_iT_s` and :math:`4-2K_pT_s+K_iT_s^2>0`.
Initialization uses conservative float32 bounds and can reject gains close to either stability limit.
It also checks that the filter coefficients, acquisition count and intermediate PLL calculations are representable.

Invalid configurations, exhausted instance pools and null handles invoke the standard UZ assertion handler.
The estimator assumes that a failed assertion stops execution. Fault recovery requires nontrapping float32 arithmetic
that preserves nonfinite results. Build the estimator and PLL with fast-math and finite-math-only optimizations disabled.

Physical validation on a surface PMSM
-------------------------------------

The estimator ran alongside encoder-based FOC at 10 kHz on a four-pole-pair Beckhoff AM8142 surface PMSM
coupled to an AM8141 load machine. It used measured currents and the limited voltage command, aligned with the
current samples. The encoder supplied the feedback for control.

The test used a phase resistance of 0.20 Ω, a q-axis inductance of 0.66 mH, a 5 Hz filter cutoff and a critically
damped PLL with a 50 Hz natural frequency. The minimum speed was 62.832 electrical rad/s (150 rpm on this machine),
the minimum flux was 0.010 Vs and the maximum phase error was 5 electrical degrees. Acquisition required 20 ms.

**Low speed and reversal.** With the load machine commanded to zero current, validity was intermittent near 150 rpm
and continuous throughout the 5.2 s settled windows at both +160 and −160 rpm. During unloaded reversals between
+750 and −750 rpm, validity cleared before standstill and returned 181–186 ms after crossing zero.
This includes the time to accelerate through the minimum-speed region and reacquire tracking.

.. figure:: unloaded_reversal.svg
   :align: center
   :alt: Encoder and observer speeds reverse together. Validity clears around standstill while electrical-angle error grows.

   Unloaded reversal from +750 to −750 rpm. The command changes at zero time and the dotted line marks the
   encoder-speed zero crossing. The angle trace compares the observer with the encoder angle from programmable logic (PL).

**Operation under load.** Tests covered both torque signs at ±200, ±400 and ±750 rpm.
Across 56 plateaus at 48 operating points, the largest absolute mean shaft torque was 2.040 Nm.
The worst plateau RMS electrical-angle error was 7.325° against the encoder angle available to FOC in the same
control cycle and 3.747° after accounting for the reference delay offline. The corresponding peak errors were
8.853° and 5.238°. With both PLLs set to 50 Hz natural frequency and critical damping, the RMS mechanical-speed difference
from the time-aligned encoder reference ranged from 0.969 to 2.177 rpm across plateaus.

.. figure:: loaded_angle_error.svg
   :align: center
   :alt: RMS electrical-angle error versus mean shaft torque at six signed speeds, before and after reference alignment.

   Each marker represents a complete 0.6–1.5 s plateau, including settling. Both panels show the same measurements.
   The left panel uses the angle available to FOC during the control cycle. The right panel compensates for the
   estimated delay of the reference encoder in this setup.

Validity stayed high throughout the loaded plateaus, even when the time-aligned angle error exceeded 5°.
The phase threshold monitors how closely the PLL follows the flux angle. It does not bound the error relative to the rotor.
The tests covered short load pulses on one surface PMSM. Sustained load, rated torque, elevated temperature
and operation on an interior PMSM were outside the scope of the measurements.

References
----------

.. [#active] I. Boldea, M. C. Paicu and G.-D. Andreescu, “Active Flux Concept for Motion-Sensorless Unified AC Drives,”
   IEEE Transactions on Power Electronics, 23(5), 2612–2618, 2008. `DOI <https://doi.org/10.1109/TPEL.2008.2002394>`__.
.. [#ipmsm] I. Boldea, M. C. Paicu, G.-D. Andreescu and F. Blaabjerg, “'Active Flux' DTFC-SVM Sensorless Control of IPMSM,”
   IEEE Transactions on Energy Conversion, 24(2), 314–322, 2009. `DOI <https://doi.org/10.1109/TEC.2009.2016137>`__.
.. [#integrator] J. Hu and B. Wu, “New integration algorithms for estimating motor flux over a wide speed range,”
   IEEE Transactions on Power Electronics, 13(5), 969–977, 1998. `DOI <https://doi.org/10.1109/63.712323>`__.
.. [#parameters] A. Piippo, M. Hinkkanen and J. Luomi, “Adaptation of motor parameters in sensorless PMSM drives,”
   IEEE Transactions on Industry Applications, 45(1), 203–212, 2009. `DOI <https://doi.org/10.1109/TIA.2008.2009614>`__.

API
---

.. doxygentypedef:: uz_pmsm_flux_estimator_t

.. doxygenstruct:: uz_pmsm_flux_estimator_config_t
   :members:

.. doxygenstruct:: uz_pmsm_flux_estimator_output_t
   :members:

.. doxygenfunction:: uz_pmsm_flux_estimator_init

.. doxygenfunction:: uz_pmsm_flux_estimator_step

.. doxygenfunction:: uz_pmsm_flux_estimator_reset
