"""Differential-inductance figures."""

from __future__ import annotations

from typing import TYPE_CHECKING

from ..pmsm.differential_inductance import DifferentialInductanceMap

if TYPE_CHECKING:
    from matplotlib.figure import Figure


def plot_differential_inductances(
    differential_inductances: DifferentialInductanceMap,
) -> Figure:
    import matplotlib.pyplot as plt
    import numpy as np

    fig, axes = plt.subplots(
        2,
        2,
        figsize=(11, 9),
        subplot_kw={"projection": "3d"},
        constrained_layout=True,
    )
    plot_specs = (
        (axes[0, 0], differential_inductances.L_dd, r"$L_{dd}$ / H"),
        (axes[0, 1], differential_inductances.L_dq, r"$L_{dq}$ / H"),
        (axes[1, 0], differential_inductances.L_qd, r"$L_{qd}$ / H"),
        (axes[1, 1], differential_inductances.L_qq, r"$L_{qq}$ / H"),
    )

    for ax, values, title in plot_specs:
        i_d_values = values.columns.to_numpy(dtype=float)
        i_q_values = values.index.to_numpy(dtype=float)
        mesh_i_d, mesh_i_q = np.meshgrid(i_d_values, i_q_values)
        surface = ax.plot_surface(
            mesh_i_d,
            mesh_i_q,
            values.to_numpy(dtype=float),
            cmap="viridis",
        )
        fig.colorbar(surface, ax=ax, label="Inductance / H", shrink=0.7)
        ax.set_title(title)
        ax.set_xlabel("i_d / A")
        ax.set_ylabel("i_q / A")
        ax.set_zlabel("Inductance / H")

    fig.suptitle(f"Differential inductance maps: {differential_inductances.name}")
    return fig
