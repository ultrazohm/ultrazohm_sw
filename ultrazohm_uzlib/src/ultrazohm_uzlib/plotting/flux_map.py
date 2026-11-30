"""Flux-map figures."""

from __future__ import annotations

from typing import TYPE_CHECKING

from ..pmsm.flux_map import FluxMap

if TYPE_CHECKING:
    import plotly.graph_objects as go
    from matplotlib.figure import Figure


def plot_flux_map(flux_map: FluxMap) -> Figure:
    import matplotlib.pyplot as plt
    import numpy as np

    fig, axes = plt.subplots(
        1,
        2,
        figsize=(12, 5),
        subplot_kw={"projection": "3d"},
        constrained_layout=True,
    )

    for ax, values, title in (
        (axes[0], flux_map.psi_d, r"$\psi_d(i_d, i_q)$"),
        (axes[1], flux_map.psi_q, r"$\psi_q(i_d, i_q)$"),
    ):
        i_d_values = values.columns.to_numpy()
        i_q_values = values.index.to_numpy()
        mesh_i_d, mesh_i_q = np.meshgrid(i_d_values, i_q_values)
        surface = ax.plot_surface(mesh_i_d, mesh_i_q, values.to_numpy(), cmap="viridis")
        ax.set_title(title)
        ax.set_xlabel("i_d / A")
        ax.set_ylabel("i_q / A")
        ax.set_zlabel("Flux linkage / Vs")
        plt.colorbar(surface, ax=ax, label="Flux linkage / Vs", shrink=0.7)

    title = flux_map.source_path.parent.name if flux_map.source_path is not None else flux_map.name
    fig.suptitle(f"Flux map: {title}")
    return fig


def plot_flux_map_plotly(flux_map: FluxMap) -> go.Figure:
    import numpy as np
    import plotly.graph_objects as go
    from plotly.subplots import make_subplots

    psi_d = flux_map.psi_d
    psi_q = flux_map.psi_q
    mesh_i_d_d, mesh_i_q_d = np.meshgrid(psi_d.columns.to_numpy(), psi_d.index.to_numpy())
    mesh_i_d_q, mesh_i_q_q = np.meshgrid(psi_q.columns.to_numpy(), psi_q.index.to_numpy())

    fig = make_subplots(
        rows=1,
        cols=2,
        specs=[[{"type": "surface"}, {"type": "surface"}]],
        subplot_titles=(r"psi_d(i_d, i_q)", r"psi_q(i_d, i_q)"),
    )
    fig.add_trace(
        go.Surface(
            x=mesh_i_d_d,
            y=mesh_i_q_d,
            z=psi_d.to_numpy(),
            colorscale="Viridis",
            showscale=False,
        ),
        row=1,
        col=1,
    )
    fig.add_trace(
        go.Surface(
            x=mesh_i_d_q,
            y=mesh_i_q_q,
            z=psi_q.to_numpy(),
            colorscale="Viridis",
            showscale=False,
        ),
        row=1,
        col=2,
    )
    title = flux_map.source_path.parent.name if flux_map.source_path is not None else flux_map.name
    fig.update_layout(title=f"Flux map: {title}")
    return fig


def plot_linear_flux_model_comparison(
    flux_map: FluxMap,
    *,
    grid_points: int = 20,
    fit_name: str = "Linear Fit",
) -> Figure:
    import matplotlib.pyplot as plt
    import numpy as np
    from matplotlib.lines import Line2D
    from matplotlib.patches import Patch

    from ..pmsm.fitting import (
        compare_linear_flux_model_assuming_no_saturation,
        fit_linear_flux_model_assuming_no_saturation,
        predict_linear_flux_model_assuming_no_saturation,
    )

    data = compare_linear_flux_model_assuming_no_saturation(
        flux_map,
        fit_name=fit_name,
    )
    coefficients = fit_linear_flux_model_assuming_no_saturation(
        flux_map,
        fit_name=fit_name,
    )

    i_d_grid, i_q_grid = np.meshgrid(
        np.linspace(data["i_d_A"].min(), data["i_d_A"].max(), grid_points),
        np.linspace(data["i_q_A"].min(), data["i_q_A"].max(), grid_points),
    )
    psi_d_linear, psi_q_linear = predict_linear_flux_model_assuming_no_saturation(
        coefficients,
        i_d_grid,
        i_q_grid,
    )

    fig, axes = plt.subplots(
        1,
        2,
        figsize=(12, 5),
        subplot_kw={"projection": "3d"},
        constrained_layout=True,
    )

    plot_specs = (
        (
            axes[0],
            "psi_d_Vs",
            psi_d_linear,
            r"$\psi_d$: measured samples and linear fit",
            float(coefficients.loc[0, "r2_d"]),
            135,
        ),
        (
            axes[1],
            "psi_q_Vs",
            psi_q_linear,
            r"$\psi_q$: measured samples and linear fit",
            float(coefficients.loc[0, "r2_q"]),
            245,
        ),
    )
    for ax, psi_column, psi_linear, title, r2_score, azimuth in plot_specs:
        ax.view_init(elev=30, azim=azimuth)
        scatter = ax.scatter(
            data["i_d_A"],
            data["i_q_A"],
            data[psi_column],
            c=data[psi_column],
            cmap="viridis",
            depthshade=False,
        )
        ax.plot_surface(
            i_d_grid,
            i_q_grid,
            psi_linear,
            alpha=0.45,
            color="red",
            rstride=1,
            cstride=1,
        )
        ax.set_title(f"{title}\nR2 = {r2_score:.5f}")
        ax.set_xlabel("i_d / A")
        ax.set_ylabel("i_q / A")
        ax.set_zlabel("Flux linkage / Vs")
        fig.colorbar(scatter, ax=ax, label="Measured flux linkage / Vs", shrink=0.7)

    axes[0].legend(
        handles=[
            Line2D(
                [0],
                [0],
                marker="o",
                color="w",
                markerfacecolor="black",
                label="Measured",
            ),
            Patch(facecolor="red", alpha=0.45, label="Linear fit"),
        ],
        loc="upper left",
    )
    title = flux_map.source_path.parent.name if flux_map.source_path is not None else flux_map.name
    fig.suptitle(f"Linear flux-model comparison: {title}")
    return fig
