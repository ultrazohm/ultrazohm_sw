"""Operation-area and maximum-torque figures."""

from __future__ import annotations

from typing import TYPE_CHECKING

from ..pmsm.operation_area import OperationArea

if TYPE_CHECKING:
    from matplotlib.figure import Figure


def plot_operation_area(
    operation_area: OperationArea,
    *,
    torque_isoline_levels=None,
) -> Figure:
    import matplotlib.pyplot as plt
    import numpy as np

    fig, ax = plt.subplots(figsize=(8, 6), constrained_layout=True)
    torque_contour = ax.contourf(
        operation_area.i_d_A,
        operation_area.i_q_A,
        operation_area.torque_Nm,
        levels=50,
        cmap="viridis",
    )
    fig.colorbar(torque_contour, ax=ax, label="Torque / Nm")

    torque_isoline_levels = (
        _default_torque_isoline_levels(operation_area.torque_Nm)
        if torque_isoline_levels is None
        else torque_isoline_levels
    )
    if len(torque_isoline_levels) > 0:
        torque_isolines = ax.contour(
            operation_area.i_d_A,
            operation_area.i_q_A,
            operation_area.torque_Nm,
            levels=torque_isoline_levels,
            colors="white",
            linestyles="dashed",
            linewidths=0.8,
        )
        ax.clabel(torque_isolines, fmt="%g Nm", colors="white")

    theta = np.linspace(0.0, 2.0 * np.pi, 500)
    ax.plot(
        operation_area.current_limit_A * np.cos(theta),
        operation_area.current_limit_A * np.sin(theta),
        color="red",
        linewidth=2,
        label="Current limit",
    )

    voltage_contour = ax.contour(
        operation_area.i_d_A,
        operation_area.i_q_A,
        operation_area.v_dq_V,
        levels=[operation_area.v_max_V],
        colors="blue",
        linestyles="dashed",
    )
    ax.clabel(
        voltage_contour,
        fmt={operation_area.v_max_V: f"{operation_area.v_max_V:.2f} V"},
    )

    if operation_area.max_torque is not None:
        optimal = operation_area.max_torque[operation_area.max_torque["strategy"] == "optimal"]
        ax.plot(
            optimal["i_d_A"],
            optimal["i_q_A"],
            color="white",
            marker="o",
            linewidth=1.5,
            label="Optimal torque curve",
        )

    ax.set_xlabel("i_d / A")
    ax.set_ylabel("i_q / A")
    ax.set_title(
        f"PMSM operation area at {operation_area.speed_rpm:g} rpm, "
        f"{operation_area.v_dc_V:g} V DC ({operation_area.modulation})"
    )
    ax.grid(True)
    ax.legend()
    return fig


def _default_torque_isoline_levels(torque_Nm) -> list[float]:
    import numpy as np

    torque_min = float(np.nanmin(torque_Nm))
    torque_max = float(np.nanmax(torque_Nm))
    if not np.isfinite(torque_min) or not np.isfinite(torque_max):
        return []
    if torque_min == torque_max:
        return []

    lower = np.ceil(torque_min)
    upper = np.floor(torque_max)
    if upper > lower and (upper - lower) <= 30.0:
        return np.arange(lower, upper + 1.0, 1.0).tolist()
    return np.linspace(torque_min, torque_max, 12).tolist()


def plot_max_torque_curve(max_torque) -> Figure:
    import matplotlib.pyplot as plt

    fig, axes = plt.subplots(3, 1, figsize=(8, 12), sharex=True, constrained_layout=True)
    successful = max_torque[max_torque["success"]]

    for (modulation, strategy), group in successful.groupby(["modulation", "strategy"]):
        label = f"{modulation} {strategy}"
        axes[0].plot(group["speed_rpm"], group["max_torque_Nm"], marker="o", label=label)
        axes[1].plot(group["speed_rpm"], group["i_d_A"], marker="o", label=f"{label} i_d")
        axes[1].plot(group["speed_rpm"], group["i_q_A"], marker="x", label=f"{label} i_q")
        axes[2].plot(group["speed_rpm"], group["current_angle_deg"], marker="o", label=label)

    axes[0].set_ylabel("Max torque / Nm")
    axes[0].set_title("Maximum torque over speed")
    axes[1].set_ylabel("Current / A")
    axes[1].set_title("Optimal dq currents")
    axes[2].set_xlabel("Mechanical speed / rpm")
    axes[2].set_ylabel("Current angle / degree")
    axes[2].set_title("Current angle")

    for axis in axes:
        axis.grid(True)
        axis.legend()
    return fig
