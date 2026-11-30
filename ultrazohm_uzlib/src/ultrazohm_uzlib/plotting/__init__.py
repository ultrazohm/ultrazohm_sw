"""Figures for :mod:`ultrazohm_uzlib.pmsm` objects (requires the ``plot`` extra).

Every function takes data objects, never file paths, and returns its figure:
a matplotlib ``Figure`` or, for ``*_plotly`` functions, a plotly ``Figure``.
"""

from .flux_map import (
    plot_flux_map,
    plot_flux_map_plotly,
    plot_linear_flux_model_comparison,
)
from .inductance import plot_differential_inductances
from .operation_area import plot_max_torque_curve, plot_operation_area

__all__ = [
    "plot_differential_inductances",
    "plot_flux_map",
    "plot_flux_map_plotly",
    "plot_linear_flux_model_comparison",
    "plot_max_torque_curve",
    "plot_operation_area",
]
