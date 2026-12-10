.. _uz_pmsm_flux_estimator:

PMSM active-flux estimator
==========================

This native module estimates electrical rotor angle and signed electrical speed from time-aligned stator voltage and current in the stationary alpha-beta frame.
It is intended for parallel comparison with an encoder at medium and high speed on a surface PMSM or linear interior PMSM.
Use the actual applied voltage when available. The caller supplies the voltage and accounts for sampling or actuation delay.
Gamma is ignored on both inputs and is always zero in the reported flux.

Filter and angle
----------------

The active-flux vector is :math:`\psi_a=\psi_s-L_q i`. Its d-axis component :math:`\Psi_\mathrm{PM}+(L_d-L_q)i_d` must be positive for the angle to identify the rotor d-axis.
A negative component introduces a half-turn ambiguity. Neither PM flux nor pole-pair count is an estimator parameter.
In rotor coordinates the stator linkage is :math:`(\Psi_\mathrm{PM}+L_d i_d, L_q i_q)`.
Subtracting :math:`L_q i` cancels the q component. For a surface machine the remaining magnitude is the PM linkage;
for a salient linear machine it varies with d-axis current. The voltage model supplies stator flux from
:math:`u-R_s i`, so only phase resistance and q-axis inductance are required. Saturation and cross-coupling can invalidate
this linear-machine interpretation. The active-flux derivation follows [#active]_ and [#ipmsm]_.

.. tikz:: Flux vectors in rotor coordinates for positive active flux and positive q-axis current.
   :align: center

   \draw[->,gray] (-0.2,0) -- (4.4,0) node[right] {$d$};
   \draw[->,gray] (0,-0.2) -- (0,2.4) node[above] {$q$};
   \draw[->,thick] (0,0) -- (2.1,0) node[midway,below] {$\psi_a$};
   \draw[->,thick] (2.1,0) -- (3.4,1.8) node[midway,right] {$L_q i$};
   \draw[->,thick] (0,0) -- (3.4,1.8) node[midway,above] {$\psi_s$};

.. mermaid::

   flowchart TD
      U["Aligned voltage and current"] --> F["Filtered voltage model on alpha and beta"]
      F --> A["Subtract Lq times current"]
      A --> M["Flux magnitude and raw angle"]
      M --> P["PLL on raw angle"]
      P --> C["Signed phase correction using electrical speed"]
      M --> C
      M --> V["Flux, speed and phase checks with consecutive-sample dwell"]
      P --> V

For cutoff :math:`\omega_c=2\pi f_c`, the continuous state on each stationary axis satisfies

.. math::

   \dot{x} = -\omega_c x + u - (R_s-\omega_c L_q)i, \qquad \psi_f=x-L_q i.

Applying the Tustin discretization with sample interval :math:`T_s` gives

.. math::

   R_\mathrm{eff} &= R_s-\omega_c L_q, \qquad v_k=u_k-R_\mathrm{eff}i_k,\\
   a &= (2-\omega_c T_s)/(2+\omega_c T_s), \qquad b=T_s/(2+\omega_c T_s),\\
   x_k &= a x_{k-1}+b(v_k+v_{k-1}), \qquad \psi_{f,k}=x_k-L_q i_k.

The first sample sets :math:`x=L_q i` and saves the effective voltage. Integration starts on the second sample.
The raw angle is the direction of filtered flux. At or above the minimum speed the estimator subtracts the signed phase lead
:math:`\operatorname{sgn}(\omega)\operatorname{atan2}(\omega_c,|\omega|)`. Both reported angles are in :math:`[0,2\pi)`.
At constant speed the continuous filter attenuates flux by :math:`|\omega|/\sqrt{\omega^2+\omega_c^2}`.
Voltage offset and parameter mismatch can bias an estimate that passes the internal checks.
The stable realization avoids storing an unbounded pure integral. In the continuous model, a constant stationary
voltage bias produces a steady flux bias :math:`\Delta u/\omega_c`. At extremely small normalized cutoff
:math:`\omega_c T_s`, the discrete pole approaches one. Quantizing the coefficients and rounding each float32
state update can substantially change the effective DC gain. Passing configuration validation establishes numerical
admissibility; verify the required accuracy at the intended cutoff and sample interval.
Filtered voltage integration and parameter sensitivity are discussed
in [#integrator]_ and [#parameters]_. Choose the cutoff by balancing this bias against attenuation and phase sensitivity
at the lowest intended speed. Set the flux threshold above the expected disturbance floor.

Acquisition and recovery
------------------------

The owned PLL processes the raw angle with one pole pair. Phase error is raw angle minus the prediction **before** the step,
wrapped to :math:`[-\pi,\pi)`. Speed is the integral speed exported by that step. It precedes the internal speed update.
For constant electrical acceleration :math:`\alpha`, the standalone locked PLL has approximate discrete speed bias
:math:`-\alpha(K_p/K_i-T_s/2)` relative to the instantaneous input speed. The complete estimator also tracks the
filtered-flux angle, whose phase varies during acceleration.

* The first sample returns zero diagnostics and invalid. Nonfinite alpha/beta input or filter overflow also returns zero and invalid. The next finite sample primes the filter.
* When flux is below threshold, the estimator retains flux and magnitude and clears other diagnostics and dwell. The next flux-qualified sample seeds the PLL at the raw angle and zero speed.
* Below the speed threshold, the PLL continues tracking, the corrected angle equals the raw angle and dwell clears.
* At or above electrical Nyquist, or on a nonfinite PLL result, the estimator retains flux, magnitude and filter history. It resets the PLL, clears dwell and zeros all angle, speed and phase diagnostics. The next flux-qualified sample reseeds the PLL.
* Excess phase error clears dwell while the PLL continues tracking and reporting finite diagnostics.

Validity starts on the Nth consecutive sample meeting all flux, speed and phase thresholds.
N is the ceiling of the float32 dwell-time/sample-time ratio. Zero dwell declares validity on the first plausible sample.
The counter saturates and any failed check invalidates immediately. Call reset after a known gap or stale sample.
Finite zeros cannot identify a dropout. Validity does not establish suitability for feedback or guarantee physical rotor speed below Nyquist.

.. warning::

   Internal validity indicates plausible flux, speed and PLL phase error over the configured dwell.
   Verifying rotor-angle and speed accuracy requires independent truth. In a 15 electrical Hz host test,
   configuring the resistance 40% above its actual value produced a valid mean angle error of +40.61 degrees.

Configuration and use
---------------------

Set ``UZ_PMSM_FLUX_ESTIMATOR_MAX_INSTANCES`` for the intended number of estimators in ``uz_global_configuration.h``
and reserve one ``UZ_POS_TO_SPEED_PLL_MAX_INSTANCES`` slot per estimator in addition to other PLL users. Both production defaults are zero.
Set the sample interval to the application's actual value. This example uses a 20 kHz call rate.
For an initial small-signal PLL design, choose :math:`K_p=2\zeta\omega_n` and :math:`K_i=\omega_n^2`.
The example uses a natural frequency of 50 Hz (:math:`\omega_n=2\pi\,50\;\mathrm{rad/s}`) and critical damping
(:math:`\zeta=1`). Check the resulting discrete gains at the actual sample interval.

.. code-block:: c

   uz_pmsm_flux_estimator_config_t config = {
       .R_ph_Ohm = 0.2715f, .Lq_Henry = 240e-6f,
       .sampling_time_seconds = 50e-6f, .cutoff_frequency_Hz = 5.0f,
       .pll_kp = 628.3185f, .pll_ki = 98696.044f,
       .minimum_omega_el_rad_per_sec = 62.832f, .minimum_flux_magnitude_Vs = 0.010f,
       .maximum_pll_phase_error_rad = 0.087266f, .acquisition_time_seconds = 0.020f
   };
   uz_pmsm_flux_estimator_t* estimator = uz_pmsm_flux_estimator_init(config);

   // Once per sample, with aligned alpha-beta signals:
   uz_pmsm_flux_estimator_output_t sample = uz_pmsm_flux_estimator_step(estimator, voltage_V, current_A);

Initialization asserts on invalid or unrepresentable configurations before allocating.
The PLL Jury stability check uses outward-rounded binary32 bounds for both strict inequalities. With
:math:`B=K_i T_s`, it requires :math:`K_p>B_{hi}` and an upper bound on
:math:`K_pT_s+(K_p-B_{lo})T_s` strictly below four. A configuration on or too close to
a stability boundary, or with a proof product outside the normal finite range, is rejected.
The estimator separately bounds the generated float32 products and sums with a discriminator magnitude of at most two.
The last accepted exported speed is below Nyquist. One hidden integral increment can already have occurred,
and another occurs before an out-of-band speed is rejected. The bounds cover both updates, the angle prediction and its wrap.
Invalid configuration, exhausted allocation pools and null handles invoke the standard UZ assertion handler.
The estimator assumes that a failed assertion stops execution. Continuing after an assertion, for example
by releasing the BSP assertion wait in a debugger, is outside the module contract.

Numerical fault handling assumes nontrapping float32 arithmetic. An overflowing operation must be able to
produce a nonfinite result so that the estimator can detect it and apply the documented recovery policy. Build the estimator and PLL with finite-math-only and fast-math optimizations disabled.
Electrical Nyquist supervision applies to the exported speed and cannot detect an aliased physical rotor speed.

Numerical operating envelope
----------------------------

In host tests with ideal SPMSM and linear IPMSM inputs at ±50 and ±300 electrical Hz, sampled at 10 and 20 kHz,
the largest steady peak angle error was 0.01355 degrees and the largest mean magnitude discrepancy from the
continuous filtered prediction was 0.334%. These are numerical results for the example gains and cutoff.
At 4 kHz and ±600 Hz the magnitude discrepancy reached 8.46%. The continuous voltage derivative and the
frequency response of the discrete current-cancellation path differ at coarse sampling, leaving a current-dependent residual.

An internally valid result can precede accurate speed during acquisition. In ideal ±50 Hz tests the largest such
speed error was 12.98 rad/s. An independent rotor reference is required to assess accuracy under disturbances.

In a one-hour, 20 kHz host test with a 100 mV stationary voltage offset, the stable float32 realization differed from
the binary64 filtered reference by 0.129 µVs vector RMS over the final second. A float32 pure integrator followed
by a high-pass filter differed by 471.9 µVs. Both figures measure numerical error on the same sampled inputs.
The continuous-model flux bias from the offset itself is 3.183 mVs at the 5 Hz cutoff.

In the Vitis 2022.2 Cortex-R5 reference workspace, enabling one estimator and one PLL slot added 5376 bytes
to linked text and 160 bytes to BSS. This includes the additional math-library code pulled into that firmware.
The estimator and native PLL objects contribute zero text, data and BSS with their allocation counts set to zero.

On one isolated UltraZohm running the standard 10 kHz PWM-triggered ISR, 6691 valid +50 Hz synthetic samples
gave a median estimator timing interval of 4.90 µs and a 99th percentile of 5.12 µs, including timer overhead.
The equivalent empty interval had a 1.47 µs median. Over 7500 calls including acquisition, adding one estimator
increased the mean instrumented ISR duration from 24.68 to 28.07 µs. These observations apply to this firmware
and stimulus; the largest measured time is not a worst-case execution-time bound.

Physical validation on a surface PMSM
-------------------------------------

A passive observer ran at 10 kHz on a four-pole-pair Beckhoff AM8142 surface PMSM coupled to an AM8141 load machine.
It used measured stator currents and the final limited voltage command supplied to PWM.
This application averaged the stationary-frame voltage commands from samples :math:`k-2` and :math:`k-1`
to approximate the voltage associated with current sample :math:`k` on this deskbench.
The estimator used 0.20 Ω phase resistance, 0.66 mH q-axis inductance, a 5 Hz filter and a critically damped PLL with a 50 Hz natural frequency.
The acquisition settings were 62.832 electrical rad/s, 0.010 Vs minimum flux, 5 electrical degrees maximum phase error and 20 ms dwell.

With the load machine commanded to zero current, validity was intermittent near the configured 150 rpm threshold.
It remained asserted throughout the 5.2 s settled windows at both +160 and −160 rpm.
During unloaded reversals between +750 and −750 rpm, validity cleared before zero speed and returned 181–186 ms after crossing zero.
This interval includes acceleration through the configured minimum-speed region and subsequent acquisition dynamics.
It therefore cannot be used as a standalone PLL settling time.

.. figure:: unloaded_reversal.svg
   :align: center
   :alt: Encoder and observer speeds reverse together. Validity clears around standstill while electrical-angle error grows.

   One unloaded +750 to −750 rpm reversal at 10 kHz. Zero time marks the command change.
   The dotted line marks the first encoder-speed zero crossing. Angle error uses the original same-ISR programmable-logic (PL) encoder angle.
   That channel has a known wrapping defect at three exact encoder counts. This recording predates the separate FOC reference capture.

Loaded tests covered both torque signs at ±200, ±400 and ±750 rpm, with 48 selected operating points and 56 recorded plateaus.
Maximum absolute **mean** shaft torque was 2.040 Nm. The highest instantaneous measured magnitude was 2.069 Nm.
Each error statistic uses the complete plateau, including settling samples.
Against the electrical angle used by field-oriented control (FOC) in the same ISR, the worst plateau RMS and peak errors were
7.325° and 8.853° electrical. Comparing observer sample :math:`k` with FOC sample :math:`k+2` gave 3.747° RMS and 5.238° peak.
Under the documented SSI trigger-sampling model, the two-sample shift accounts for one transaction interval
and one additional derived-register publication interval verified on this deskbench.
The exact encoder sampling aperture was not independently measured. The shift applies only to the offline reference comparison.

.. figure:: loaded_angle_error.svg
   :align: center
   :alt: Plateau electrical-angle RMS error against signed shaft torque at six signed speeds, with both encoder timing conventions.

   Loaded plateau RMS errors at 10 kHz with the configuration above. Each marker represents one complete 0.6–1.5 s plateau.
   The horizontal coordinate is mean measured shaft torque. Both panels use the same physical records and axis scales.
   Repeated measurements at the same operating point may overlap.

Internal validity was asserted throughout every loaded plateau, including 3.3 ms of aligned angle error above 5°.
Plateau RMS mechanical-speed disagreement was 0.969–2.177 rpm against an encoder PLL with the same 50 Hz natural frequency
and critical damping as the observer PLL. It was 1.949–3.736 rpm against the commissioned encoder PLL with a 200 Hz natural frequency.
Both comparisons used reference index :math:`k+2`.
These observations characterize short load pulses on one surface PMSM. Rated torque, sustained load, elevated temperature
and physical IPMSM performance remain outside the measured envelope.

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
