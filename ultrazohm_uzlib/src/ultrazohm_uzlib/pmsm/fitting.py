from __future__ import annotations

import numpy as np
import pandas as pd

from .flux_map import FluxMap


def predict_linear_flux_model_assuming_no_saturation(coefficients, i_d_A, i_q_A):
    """Predict dq flux linkage from the fitted linear no-saturation model."""

    coefficient_row = coefficients.iloc[0]
    psi_q = (
        coefficient_row["intercept_q"]
        + coefficient_row["L_qq"] * i_q_A
        + coefficient_row["L_qd"] * i_d_A
    )
    psi_d = (
        coefficient_row["intercept_d"]
        + coefficient_row["L_dq"] * i_q_A
        + coefficient_row["L_dd"] * i_d_A
    )
    return psi_d, psi_q


def _least_squares(design: np.ndarray, target: np.ndarray) -> tuple[float, np.ndarray, float]:
    """Ordinary least squares with intercept; returns intercept, slopes and R^2."""
    solution, *_ = np.linalg.lstsq(design, target, rcond=None)
    residual = target - design @ solution
    total = target - target.mean()
    total_sum = float(total @ total)
    r2 = 1.0 - float(residual @ residual) / total_sum if total_sum > 0.0 else 1.0
    return float(solution[0]), solution[1:], r2


def fit_linear_flux_model_assuming_no_saturation(
    flux_map: FluxMap,
    fit_name: str = "Linear Fit",
) -> pd.DataFrame:
    """Fit linear flux-linkage maps in canonical dq notation."""

    data = flux_map.data
    design = np.column_stack(
        (np.ones(len(data)), data["i_q_A"].to_numpy(float), data["i_d_A"].to_numpy(float))
    )
    intercept_q, coefficients_q, r2_q = _least_squares(design, data["psi_q_Vs"].to_numpy(float))
    intercept_d, coefficients_d, r2_d = _least_squares(design, data["psi_d_Vs"].to_numpy(float))

    return pd.DataFrame(
        {
            "fit_name": [fit_name],
            "intercept_q": [intercept_q],
            "L_qq": [coefficients_q[0]],
            "L_qd": [coefficients_q[1]],
            "r2_q": [r2_q],
            "intercept_d": [intercept_d],
            "L_dd": [coefficients_d[1]],
            "L_dq": [coefficients_d[0]],
            "r2_d": [r2_d],
        }
    )


def compare_linear_flux_model_assuming_no_saturation(
    flux_map: FluxMap,
    fit_name: str = "Linear Fit",
) -> pd.DataFrame:
    """Compare measured flux-map samples with the fitted linear flux model."""

    coefficients = fit_linear_flux_model_assuming_no_saturation(
        flux_map,
        fit_name=fit_name,
    )
    data = flux_map.data.copy()
    psi_d_linear, psi_q_linear = predict_linear_flux_model_assuming_no_saturation(
        coefficients,
        data["i_d_A"],
        data["i_q_A"],
    )

    data["psi_d_linear_Vs"] = psi_d_linear
    data["psi_q_linear_Vs"] = psi_q_linear
    data["psi_d_error_Vs"] = data["psi_d_Vs"] - data["psi_d_linear_Vs"]
    data["psi_q_error_Vs"] = data["psi_q_Vs"] - data["psi_q_linear_Vs"]
    data["fit_name"] = fit_name
    data["r2_d"] = coefficients.loc[0, "r2_d"]
    data["r2_q"] = coefficients.loc[0, "r2_q"]
    return data
