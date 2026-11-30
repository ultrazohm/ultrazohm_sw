"""CSV-path wrappers around :mod:`ultrazohm_uzlib.plotting` for docs snippets."""

from __future__ import annotations

from pathlib import Path

import numpy as np

from ultrazohm_uzlib import plotting
from ultrazohm_uzlib.pmsm import DifferentialInductanceMap, FluxMap, PMSMParameters
from ultrazohm_uzlib.pmsm.operation_area import (
    Modulation,
    calculate_max_torque_curve,
    calculate_operation_area,
)

from . import repo_path


def _flux_map(csv_path: str | Path) -> FluxMap:
    return FluxMap.from_csv(repo_path(csv_path))


def _parameters(csv_path: str | Path) -> PMSMParameters:
    return PMSMParameters.from_csv(repo_path(csv_path))


def plot_flux_map(csv_path: str | Path):
    return plotting.plot_flux_map(_flux_map(csv_path))


def plot_flux_map_plotly(csv_path: str | Path):
    return plotting.plot_flux_map_plotly(_flux_map(csv_path))


def plot_linear_flux_model_comparison(
    csv_path: str | Path, *, grid_points: int = 20, fit_name: str = "Linear Fit"
):
    return plotting.plot_linear_flux_model_comparison(
        _flux_map(csv_path), grid_points=grid_points, fit_name=fit_name
    )


def plot_differential_inductances(csv_path: str | Path, *, edge_order: int = 2):
    inductances = DifferentialInductanceMap.from_flux_map(
        _flux_map(csv_path), edge_order=edge_order
    )
    return plotting.plot_differential_inductances(inductances)


def plot_operation_area(
    machine_parameters_csv_path: str | Path,
    *,
    v_dc_V: float,
    speed_rpm: float,
    current_limit_A: float | None = None,
    modulation: Modulation = "svpwm",
    grid_points: int = 80,
    current_grid_factor: float = 1.2,
    speeds_rpm=None,
    show_optimal_torque_curve: bool = True,
    include_id_zero: bool = True,
    torque_isoline_levels=None,
):
    if show_optimal_torque_curve and speeds_rpm is None:
        speeds_rpm = np.linspace(0.0, speed_rpm, 20)
    elif not show_optimal_torque_curve:
        speeds_rpm = None
    area = calculate_operation_area(
        _parameters(machine_parameters_csv_path),
        v_dc_V=v_dc_V,
        speed_rpm=speed_rpm,
        current_limit_A=current_limit_A,
        modulation=modulation,
        grid_points=grid_points,
        current_grid_factor=current_grid_factor,
        speeds_rpm=speeds_rpm,
        include_id_zero=include_id_zero,
    )
    return plotting.plot_operation_area(area, torque_isoline_levels=torque_isoline_levels)


def plot_max_torque_curve(
    machine_parameters_csv_path: str | Path,
    *,
    v_dc_V: float,
    speeds_rpm,
    current_limit_A: float | None = None,
    modulation: Modulation = "svpwm",
    include_id_zero: bool = True,
):
    max_torque = calculate_max_torque_curve(
        _parameters(machine_parameters_csv_path),
        speeds_rpm=speeds_rpm,
        v_dc_V=v_dc_V,
        current_limit_A=current_limit_A,
        modulation=modulation,
        include_id_zero=include_id_zero,
    )
    return plotting.plot_max_torque_curve(max_torque)
