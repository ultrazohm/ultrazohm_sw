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

For cutoff :math:`\omega_c=2\pi f_c` and sample interval :math:`T_s`, the discrete filter on each axis is

.. math::

   R_\mathrm{eff} &= R_s-\omega_c L_q, \qquad v_k=u_k-R_\mathrm{eff}i_k,\\
   a &= (2-\omega_c T_s)/(2+\omega_c T_s), \qquad b=T_s/(2+\omega_c T_s),\\
   x_k &= a x_{k-1}+b(v_k+v_{k-1}), \qquad \psi_{f,k}=x_k-L_q i_k.

The first sample sets :math:`x=L_q i` and saves the effective voltage. Integration starts on the second sample.
The raw angle is the direction of filtered flux. At or above the minimum speed the estimator subtracts the signed phase lead
:math:`\operatorname{sgn}(\omega)\operatorname{atan2}(\omega_c,|\omega|)`. Both reported angles are in :math:`[0,2\pi)`.
At constant speed the continuous filter attenuates flux by :math:`|\omega|/\sqrt{\omega^2+\omega_c^2}`.
Voltage offset and parameter mismatch can bias an estimate that passes the internal checks.

Acquisition and recovery
------------------------

The owned PLL processes the raw angle with one pole pair. Phase error is raw angle minus the prediction **before** the step,
wrapped to :math:`[-\pi,\pi)`. Speed is the integral speed exported by that step. It precedes the internal speed update.

* The first sample returns zero diagnostics and invalid. Nonfinite alpha/beta input or filter overflow also returns zero and invalid. The next finite sample primes the filter.
* When flux is below threshold, the estimator retains flux and magnitude and clears other diagnostics and dwell. The next flux-qualified sample seeds the PLL at the raw angle and zero speed.
* Below the speed threshold, the PLL continues tracking, the corrected angle equals the raw angle and dwell clears.
* At or above electrical Nyquist, or on a nonfinite PLL result, the estimator retains flux, magnitude and filter history. It resets the PLL, clears dwell and zeros all angle, speed and phase diagnostics. The next flux-qualified sample reseeds the PLL.
* Excess phase error clears dwell while the PLL continues tracking and reporting finite diagnostics.

Validity starts on the Nth consecutive sample meeting all flux, speed and phase thresholds.
N is the ceiling of the float32 dwell-time/sample-time ratio. Zero dwell declares validity on the first plausible sample.
The counter saturates and any failed check invalidates immediately. Call reset after a known gap or stale sample.
Finite zeros cannot identify a dropout. Validity does not establish suitability for feedback or guarantee physical rotor speed below Nyquist.

Configuration and use
---------------------

Set ``UZ_PMSM_FLUX_ESTIMATOR_MAX_INSTANCES`` for the intended number of estimators in ``uz_global_configuration.h``
and reserve one ``UZ_POS_TO_SPEED_PLL_MAX_INSTANCES`` slot per estimator in addition to other PLL users. Both production defaults are zero.
Set the sample interval to the application's actual value. This example uses a 20 kHz call rate.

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
