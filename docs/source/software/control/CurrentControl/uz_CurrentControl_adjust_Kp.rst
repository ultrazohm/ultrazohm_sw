.. _uz_kp_adjustment:

=============
Kp adjustment
=============

.. doxygenfunction:: uz_CurrentControl_adjust_Kp

Example
^^^^^^^

.. code-block:: c
  :linenos:
  :caption: Example function call to calculate kp adjustment parameters.

  int main(void) {
    struct uz_PI_Controller_config config_id = {.Kp = 1.0f, .Ki = 100.0f, .samplingTime_sec = 0.0001f};
    struct uz_PI_Controller_config config_iq = {.Kp = 1.0f, .Ki = 100.0f, .samplingTime_sec = 0.0001f};
    struct uz_CurrentControl_config config = {
      .config_id = config_id,
      .config_iq = config_iq,
      .max_modulation_index = 1.0f / sqrtf(3.0f),
      .Kp_adjustment_flag = true,
      .Kp_d_limit = 5.0f,
      .Kp_q_limit = 5.0f
    };
    uz_CurrentControl_t* instance = uz_CurrentControl_init(config);
    uz_3ph_dq_t i_actual_Ampere = {.d = 0.8f, .q = 0.8f, .zero = 0.0f};
    uz_3ph_dq_t i_reference_Ampere = {.d = 1.0f, .q = 1.0f, .zero = 0.0f};
    uz_3ph_dq_t flux_approx_real = {.d = 0.00040f, .q = 0.0019f, .zero = 0.0f};
    uz_3ph_dq_t flux_approx_reference = {.d = 0.00045f, .q = 0.002f, .zero = 0.0f};
    float factor = 2.0f; // magnitude optimum factor
    uz_CurrentControl_set_flux_approx(instance, flux_approx_real, flux_approx_reference);
    uz_CurrentControl_adjust_Kp(instance, i_reference_Ampere, i_actual_Ampere, factor);
    float Kp_d = uz_CurrentControl_get_Kp_id(instance); // 0.625 V/A
    float Kp_q = uz_CurrentControl_get_Kp_iq(instance); // 1.25 V/A
  }

Description
^^^^^^^^^^^
 
Calculates the new adjusted values of the kp parameters following the functions described in [[#Schroeder_Regelung]_, p. 913] or [[#Gemassmer_Diss]_, p. 102].
It has to be used in conjunction with :ref:`uz_CurrentControl_set_flux_approx`.

.. math::

    \hat{L}_{dd} = \frac{\psi_{d}(i_{d}^*,i_{q})-\psi_{d}(i_{d},i_{q})}{i_{d}^*-i_{d}} \\
    \hat{L}_{qq} = \frac{\psi_{q}(i_{d},i_{q}^*)-\psi_{q}(i_{d},i_{q})}{i_{q}^*-i_{q}}

To prevent numerical instability, Kp of an axis keeps its previous value if the absolute current error of that axis is below 0.001 A.

Then the new Kp parameters can be calculated:

.. math::

    K_{p,d} = \frac{\hat{L}_{dd}}{2\tau_\sigma}  \qquad \qquad \qquad K_{p,q} = \frac{\hat{L}{qq}}{2\tau_\sigma}

If the flag ``Kp_adjustment_flag`` is set to true in the ``uz_CurrentControl_config``, the calculated :math:`K_{p,d}` and :math:`K_{p,q}` are automatically written to the pi controllers.
If false, no adjustment of :math:`K_{p,d}` and :math:`K_{p,q}` is done. 
The config parameters ``Kp_d_limit`` and ``Kp_q_limit`` can be used to set a limit to the maximum allowed values of the adjusted Kp parameters.
E.g. set the values to 2x the Kp value calculated with linear :math:`L_{d}` and :math:`L_{q}`.
If the flag ``Kp_adjustment_flag`` is set to true, ``Kp_d_limit`` and ``Kp_q_limit`` must be larger than 0.


.. [#Schroeder_Regelung] Elektrische Antriebe - Regelung von Antriebssystemen, Dierk Schröder, Joachim Böcker, Springer, 2021, 5. Edition (German)
.. [#Gemassmer_Diss] Effiziente und dynamische Drehmomenteinprägung in hoch ausgenutzten Synchronmaschinen mit eingebetteten Magneten, Tobias Gemaßmer, KIT Scientific Publishing, ISBN: 978-3-7315-0366-8