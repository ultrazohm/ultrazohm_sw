.. _uzlib:

===================================
UltraZohm library (ultrazohm-uzlib)
===================================

``ultrazohm-uzlib`` (import name ``ultrazohm_uzlib``) is the Python counterpart of the UltraZohm firmware library.
It is published to PyPI together with ``ultrazohm-cli`` and ``ultrazohm-dataviewer`` and has three independent modules:

.. list-table::
   :header-rows: 1

   * - Module
     - Purpose
     - Extra dependencies
   * - ``ultrazohm_uzlib.pmsm``
     - PMSM parameters (``uz_PMSM_t``), flux maps, differential inductances, operation area, linear flux fit
     - none
   * - ``ultrazohm_uzlib.catalog``
     - Validate PMSM datasets and generate the machine catalog, flux-map and inductance C headers
     - none
   * - ``ultrazohm_uzlib.plotting``
     - Matplotlib and Plotly figures from ``pmsm`` objects
     - ``plot`` extra

``catalog`` and ``plotting`` depend only on ``pmsm``, never on each other.
The package contains no repository paths: every function takes the files it works on as arguments.

Installation
============

Outside a checkout:

.. code-block:: bash

	uv pip install "ultrazohm-uzlib[plot]"

``./uz venv stable`` and ``./uz venv prerelease`` include the published library.
Inside a checkout, ``./uz_developer build`` installs the checkout's version into the development environment opened by ``./uz venv dev``.

PMSM workflow
=============

``ultrazohm_uzlib.pmsm.PMSM`` keeps scalar machine parameters, flux maps, fitting results, and export routines together.
Plots are made by passing the data objects to ``ultrazohm_uzlib.plotting``; every plot function returns its figure.

.. code-block:: python

	import numpy as np

	from ultrazohm_uzlib import plotting
	from ultrazohm_uzlib.pmsm import PMSM

	motor = PMSM()
	motor.load_parameters_csv("dummy_motor/nominal_v1/machine_parameters.csv")
	flux_map = motor.load_flux_map_csv("dummy_motor/nominal_v1/flux_map.csv")

	fit = motor.fit_linear_flux_model()
	motor.export_result_csv("linear_no_saturation", "linear_flux_fit.csv")

	plotting.plot_flux_map(flux_map)
	plotting.plot_differential_inductances(motor.calculate_differential_inductances())

	operation_area = motor.calculate_operation_area(
	    v_dc_V=24.0,
	    speed_rpm=1000.0,
	    grid_points=40,
	    speeds_rpm=np.linspace(0.0, 1500.0, 6),
	)
	plotting.plot_operation_area(operation_area)
	plotting.plot_max_torque_curve(operation_area.max_torque)

Relative CSV paths are resolved against the current working directory.

The flux-map importer accepts custom column names and normalizes the data internally to ``i_d_A``, ``i_q_A``, ``psi_d_Vs``, and ``psi_q_Vs``:

.. code-block:: python

	motor.load_flux_map_csv(
	    "flux_map.csv",
	    i_d_col="Id",
	    i_q_col="Iq",
	    psi_d_col="PsiD",
	    psi_q_col="PsiQ",
	)

``PMSMParameters`` stores all 20 C-compatible fields of ``uz_PMSM_t``: ``machine_id``, the physical parameters (``R_ph_Ohm``, ``Ld_Henry``, ``Lq_Henry``, ``Psi_PM_Vs``, ``polePairs``, ``J_kg_m_squared``), and the rating and limit values (``I_max_Ampere``, ``I_rated_Ampere``, ``Torque_rated_Nm``, ``Torque_max_Nm``, ``Torque_min_Nm``, ``speed_rated_rpm``, ``speed_max_rpm``, ``speed_min_rpm``, ``V_dc_nominal_V``, ``I_d_max_A``, ``I_d_min_A``, ``I_q_max_A``, ``I_q_min_A``).
Additional scalar values from parameter CSV files (e.g. ``machine_name``) are preserved separately in ``additional_parameters`` for documentation and controller workflows.

PMSM API overview
=================

Besides the methods shown above, ``PMSM`` provides:

* ``update_parameters(**values)``: update C fields or additional parameters in place.
* ``get_flux_map(name)``: access a loaded flux map as a ``FluxMap`` object.
* ``compare_linear_flux_model(fit_name="Linear Fit")``: calculate a linear fit from the selected flux map and compare it against that map.
  The fit coefficients ``L_dd``, ``L_dq``, ``L_qd`` and ``L_qq`` are the constant slopes of the linear model.
* ``calculate_differential_inductances()`` / ``get_differential_inductances()``: derive :math:`L_{dd}`, :math:`L_{dq}`, :math:`L_{qd}`, :math:`L_{qq}` from the flux map as a ``DifferentialInductanceMap``.
* ``export_parameters_csv(path)``, ``export_flux_map_csv(path)``, ``export_differential_inductances_csv(path)``: write the canonical CSV files.

``calculate_operation_area`` returns an ``OperationArea`` object containing the sampled dq current grid, torque and voltage values, and the supplied voltage and current limits.
The grid includes points outside the feasible region; ``plotting.plot_operation_area`` draws the current and voltage boundaries and torque contours from these arrays.
The optional maximum-torque-over-speed data is calculated only when ``speeds_rpm`` is supplied.
The optimization constrains voltage magnitude and current magnitude; catalog torque limits, speed limits, and individual d/q current limits are not enforced.

A complete runnable example is included in the repository:

.. literalinclude:: uzlib_showcase.py
   :language: python
   :caption: ``docs/source/software/uzlib/uzlib_showcase.py``

Plotting
========

``ultrazohm_uzlib.plotting`` takes data objects, never file paths, and has no knowledge of Sphinx:

* ``plot_flux_map(flux_map)`` and ``plot_flux_map_plotly(flux_map)``: static (Matplotlib) and interactive (Plotly) flux-map surfaces.
* ``plot_linear_flux_model_comparison(flux_map)``: measured flux map against a linear fit.
* ``plot_differential_inductances(inductances)``: the four differential inductance maps.
* ``plot_operation_area(operation_area)`` and ``plot_max_torque_curve(max_torque)``: operation area and maximum torque over speed.

The flux-map plots expect the columns ``i_d_A``, ``i_q_A``, ``psi_d_Vs``, and ``psi_q_Vs`` on a complete rectangular grid.

Documentation snippets
----------------------

The ``.. plot::`` snippets on the motor pages use ``uz_docs.pmsm`` from ``docs/source/uz_docs``.
It is a thin, repository-only wrapper that loads a CSV file (relative paths are taken from the repository root) and passes the objects to ``ultrazohm_uzlib.plotting``:

.. code-block:: python

	import uz_docs.pmsm

	uz_docs.pmsm.plot_flux_map(
	    "docs/source/software/control/uz_pmsm/beckhoff_AM8141-0j00-000/"
	    "measured_psi_dq_averaged_800_rpm/flux_map.csv"
	)

For a concrete dataset example, see :doc:`../control/uz_pmsm/beckhoff_AM8141-0j00-000/beckhoff_AM8141-0j00-000`.

Machine catalog
===============

``ultrazohm-uzlib-catalog`` (or ``python -m ultrazohm_uzlib.catalog``) prepares canonical maps and differential inductances from each ``dataset.json`` and ``flux_map_source.csv``, then generates the machine inventory CSV and the C headers.
All paths are explicit arguments; each generating subcommand has a read-only ``--check`` mode:

.. code-block:: bash

	ultrazohm-uzlib-catalog prepare   --uz-pmsm-dir DATASETS [--check]
	ultrazohm-uzlib-catalog machines  --uz-pmsm-dir DATASETS --c-header uz_PMSM_config.h \
	    --inventory-output available_machines.csv \
	    --header-output uz_available_machines_auto_generated.h [--check]
	ultrazohm-uzlib-catalog flux-maps --uz-pmsm-dir DATASETS \
	    --flux-header-output uz_pmsm_flux_maps_auto_generated.h \
	    --inductance-header-output uz_pmsm_differential_inductances_auto_generated.h [--check]
	ultrazohm-uzlib-catalog add-machine --uz-pmsm-dir DATASETS MOTOR DATASET [--with-flux-data]

The ``uz_PMSM_t`` field list is read from the header passed with ``--c-header``, so the generator always follows the firmware it is run against.

In this repository, use the developer tasks, which supply the repository paths:

.. code-block:: bash

	# from the repository root
	./uz_developer uzlib generate          # regenerate maps, inventory and headers
	./uz_developer uzlib check-generated   # read-only check, as CI runs it
	./uz_developer uzlib add-machine my_motor nominal_v1 [--with-flux-data]

The dataset layout and the ``--with-flux-data`` flag are documented in :ref:`uz_pmsm`, section "Adding a new motor".

Development
===========

.. code-block:: bash

	# from the repository root
	./uz_developer uzlib check        # Ruff lint and format check, package and repository tests
	./uz_developer uzlib smoke-plot   # C exports from Ceedling plus a headless docs plot
	./uz_developer uzlib format

``check`` builds the wheel and runs the tests against the installed wheel in a temporary environment from ``ultrazohm_uzlib/uv.lock``.
The package tests (``ultrazohm_uzlib/tests``) use their own copy of the dummy-motor dataset; ``ultrazohm_uzlib/repo_tests`` checks this checkout (C/Python constraint parity, docs helpers, plot scripts).
The tests compile generated declarations using ``cc`` (or the command set in ``CC``).
``smoke-plot`` additionally requires Ceedling.
