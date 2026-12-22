.. _uz_spacevectorlimiation:

=======================
Space vector limitation
=======================

.. doxygenfunction:: uz_CurrentControl_SpaceVector_Limitation

.. doxygenfunction:: uz_6ph_Space_Vector_Limitation

Example
=======

.. code-block:: c
  :linenos:
  :caption: Example function call for 3ph-space vector limitation

  #include "uz/uz_CurrentControl/uz_space_vector_limitation.h"
  int main(void) {
     float V_dc_volts = 24.0f;
     float omega_el_rad_per_sec = 100.0f;
     uz_3ph_dq_t i_reference_Ampere = {.d = 1.0f, .q = 2.0f, .zero = 0.0f};
     uz_3ph_dq_t v_input_Volts = {.d = 5.0f, .q = 8.0f, .zero = 0.0f};
     bool ext_clamping = false;
     float max_modulation_index = 1.0f / sqrtf(3.0f);
     uz_3ph_dq_t output = uz_CurrentControl_SpaceVector_Limitation(v_input_Volts, V_dc_volts, max_modulation_index, omega_el_rad_per_sec, i_reference_Ampere, &ext_clamping);
  }

.. code-block:: c
  :linenos:
  :caption: Example function call for 6ph-space vector limitation

  #include "uz/uz_CurrentControl/uz_space_vector_limitation.h"
  int main(void) {
     float V_dc_volts = 24.0f;
     float omega_el_rad_per_sec = 100.0f;
     uz_6ph_dq_t i_reference_Ampere = {.d = 1.0f, .q = 2.0f, .x = 3.0f, y = 4.0f};
     uz_6ph_dq_t v_input_Volts = {.d = 5.0f, .q = 8.0f, .x = 10.0f, .y = 3.0f};
     bool ext_clamping = false;
     float max_modulation_index = 1.0f / sqrtf(3.0f);
     uz_6ph_dq_t output = uz_6ph_Space_Vector_Limitation(v_input_Volts, V_dc_volts, max_modulation_index, omega_el_rad_per_sec, i_reference_Ampere, &ext_clamping);
  }


Description
===========

Limitation for dq-axis
----------------------

Limits the input voltages according to the following flowchart.
Further information can be found in [#Quang]_ .
This function is already included in the :ref:`uz_CurrentControl`.
With the max modulation index :math:`m_\mathrm{max}` the following voltages can be calculated.

.. math::

  V_\mathrm{max} &= V_\mathrm{DC} \cdot m_\mathrm{max} \\
  V_\mathrm{abs} &= \sqrt{v_d^2 + v_q^2} \\
  V_\mathrm{res} &= \sqrt{1 - 0.95^2} \cdot V_\mathrm{max} \approx 0.31 \cdot V_\mathrm{max}

In motor mode the d-axis has priority, in generator mode the q-axis.
The other axis keeps a reserve :math:`V_\mathrm{res}`, but only as much as it requests.
The priority axis gets what it requests, at most the rest of the circle: 95 % of :math:`V_\mathrm{max}` if the other axis needs its full reserve, up to 100 % otherwise.
Then the other axis gets what it requests, at most the remaining rest.
No axis gets more voltage than requested.

.. _limit_flowchart:

.. tikz:: space vector limitation flow chart for dq-axis
  :align: center

  \usetikzlibrary{shapes,arrows, patterns,calc,shadows};
  \node[draw, drop shadow,rectangle, fill=black!20,align = center, rounded corners=6pt, minimum width=5cm,minimum height = 2.5cm, font=\Large](Eval1){$V_{abs} > V_{max}$};
  \node[draw,  drop shadow,rectangle, fill=green!20,align = center, rounded corners=6pt, minimum width=5cm,minimum height = 2.5cm, font=\Large] at ($(Eval1.east)+(7,0)$)(End5){$v_{d,lim} = v_d$ \\\\ $v_{q,lim} = v_q$};
  \node[draw,  drop shadow,rectangle, fill=yellow!20, align = center, rounded corners=6pt, minimum width=5cm,minimum height = 2.5cm, font=\Large] at ($(Eval1.south)+(0,-3)$)(Eval2){$sign(\omega_{el}) == sign(i_{q,ref})$};
  \draw[-latex](Eval1.east) -- (End5.west);
  \node[font=\Large] at($(Eval1.east)+(2,0.3)$){No};
  \draw[-latex](Eval1.south) -- (Eval2.north);
  \node[font=\Large] at($(Eval1.south)+(0.5,-1)$){Yes};
  \node[draw,  drop shadow,rectangle, fill=green!20, align = center,rounded corners=6pt, minimum width=5cm,minimum height = 3.2cm, font=\Large] at ($(Eval2.west)+(-5,-4)$)(EndD){$v_{q,res} = min(|v_q|, V_{res})$ \\\\ $v_{d,lim} = sign(v_d) \cdot min(|v_d|, \sqrt{V_{max}^2 - v_{q,res}^2})$ \\\\ $v_{q,lim} = sign(v_q) \cdot min(|v_q|, \sqrt{V_{max}^2 - v_{d,lim}^2})$};
  \node[draw,  drop shadow,rectangle, fill=green!20, align = center,rounded corners=6pt, minimum width=5cm,minimum height = 3.2cm, font=\Large] at ($(Eval2.east)+(5,-4)$)(EndQ){$v_{d,res} = min(|v_d|, V_{res})$ \\\\ $v_{q,lim} = sign(v_q) \cdot min(|v_q|, \sqrt{V_{max}^2 - v_{d,res}^2})$ \\\\ $v_{d,lim} = sign(v_d) \cdot min(|v_d|, \sqrt{V_{max}^2 - v_{q,lim}^2})$};
  \draw[-latex](Eval2.west) -| (EndD.north);
  \draw[-latex](Eval2.east) -| (EndQ.north);
  \node[font=\Large] at($(Eval2.west)+(-2,0.3)$){Yes};
  \node[font=\Large] at($(Eval2.west)+(-2,-0.3)$){motor mode};
  \node[font=\Large] at($(Eval2.east)+(2,0.3)$){No};
  \node[font=\Large] at($(Eval2.east)+(2,-0.3)$){generator mode};

.. note::

    Earlier versions always gave the other axis the full rest of the circle :math:`\sqrt{V_\mathrm{max}^2 - v_{lim}^2}` of the priority axis, also if it requested much less.
    Example (24 V, :math:`m_\mathrm{max} = 1/\sqrt{3}`, generator mode): a request of :math:`v_d = 0.1\,\mathrm{V}`, :math:`v_q = 15\,\mathrm{V}` gave :math:`v_d = 4.33\,\mathrm{V}`, :math:`v_q = 13.16\,\mathrm{V}`, now :math:`v_d = 0.1\,\mathrm{V}`, :math:`v_q = 13.86\,\mathrm{V}`.
    After a short dip of the DC-link voltage near the voltage limit, the current controller could stay in limitation and brake the motor.

Limitation for six phases
-------------------------

Limits the input voltages according to the following scheme. 

.. note::

    This only applies for a six-phase machine, where the :math:`\alpha\beta`-system is transformed 
    with :math:`\vartheta_{el}` into the :math:`dq` system and the :math:`XY`-system is transformed with :math:`-\vartheta_{el}` into the :math:`xy`-system.
    The basis for the :math:`\alpha\beta`- and :math:`XY`-systems is the :ref:`uz_transformation`.
    Furthermore, this approach is only valid, if the two neutral points of the 6ph-PMSM are disconnected from each other (2N-configuration).

With the max modulation index :math:`m_\mathrm{max}`, the maximum stator voltage according to 

.. math::

  V_\mathrm{max} = V_\mathrm{DC} \cdot m_\mathrm{max}\,,

can be realized. 
First, the :math:`xy`-subspace is limited to a maximum voltage of 

.. math::

  	V_\mathrm{lim}^{xy} = \frac{V_\mathrm{max}}{\sqrt{2}} = \frac{V_\mathrm{DC} \cdot m_{max}}{\sqrt{2}}\,.

The absolute value of the :math:`xy`-voltages is 

.. math::

  	V_\mathrm{abs}^{xy} = \sqrt{v_x^2 + v_y^2}\,.

The :math:`xy`-voltages are limited with the same rule as the :math:`dq`-voltages, with priority to the :math:`y`-axis and :math:`V_\mathrm{max}` replaced by :math:`V_\mathrm{lim}^{xy}`:

.. math::

  v_{x,res} &= min(|v_x|, \sqrt{1 - 0.95^2} \cdot V_\mathrm{lim}^{xy}) \\
  v_{y,out} &= sign(v_y) \cdot min(|v_y|, \sqrt{(V_\mathrm{lim}^{xy})^2 - v_{x,res}^2}) \\
  v_{x,out} &= sign(v_x) \cdot min(|v_x|, \sqrt{(V_\mathrm{lim}^{xy})^2 - v_{y,out}^2})

Afterwards, the :math:`dq`-voltages are limited with the resulting voltages :math:`v_{x,out}` and :math:`v_{y,out}` of the :math:`xy`-limitation according to

.. math::

  	V_\mathrm{lim}^{dq} = \sqrt{V_\mathrm{max}^2 - (V_\mathrm{out}^{xy})^2}\,,

with

.. math::

  	V_\mathrm{out}^{xy} = \sqrt{(v_\mathrm{out}^x)^2 + (v_\mathrm{out}^y)^2}\,,

being the limited voltages of the :math:`xy`-axis which will be output.


The voltages of the :math:`dq`-subspace are limited according to the flowchart in :numref:`limit_flowchart`, with :math:`V_\mathrm{max}` being replaced by :math:`V_\mathrm{lim}^{dq}`.


Sources
=======

.. [#Quang] Vector Control of Three-Phase AC Machines, Nguyen Phung Quang, Jörg-Andreas Dittrich, Springer, ISBN 978-3-662-46914-9

Designed by
===========

The Limitation for six phases was designed by Dennis Hufnagel.