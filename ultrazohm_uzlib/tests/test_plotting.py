import numpy as np
import pytest
from _data import DUMMY

matplotlib = pytest.importorskip("matplotlib")
matplotlib.use("Agg")
pytest.importorskip("plotly")

from matplotlib.figure import Figure  # noqa: E402

from ultrazohm_uzlib import plotting  # noqa: E402
from ultrazohm_uzlib.pmsm import (  # noqa: E402
    DifferentialInductanceMap,
    FluxMap,
    PMSMParameters,
)
from ultrazohm_uzlib.pmsm.operation_area import (  # noqa: E402
    calculate_max_torque_curve,
    calculate_operation_area,
)


@pytest.fixture
def flux_map():
    return FluxMap.from_csv(DUMMY / "flux_map.csv")


@pytest.fixture
def parameters():
    return PMSMParameters.from_csv(DUMMY / "machine_parameters.csv")


def test_flux_map_figures(flux_map):
    assert isinstance(plotting.plot_flux_map(flux_map), Figure)
    assert isinstance(plotting.plot_linear_flux_model_comparison(flux_map, grid_points=5), Figure)
    figure = plotting.plot_flux_map_plotly(flux_map)
    assert [trace.type for trace in figure.data] == ["surface", "surface"]


def test_differential_inductance_figure(flux_map):
    inductances = DifferentialInductanceMap.from_flux_map(flux_map)
    assert isinstance(plotting.plot_differential_inductances(inductances), Figure)


def test_operation_area_figures(parameters):
    area = calculate_operation_area(
        parameters, v_dc_V=24.0, speed_rpm=1000.0, grid_points=12, speeds_rpm=[0.0, 500.0]
    )
    assert isinstance(plotting.plot_operation_area(area), Figure)
    max_torque = calculate_max_torque_curve(
        parameters, speeds_rpm=np.array([0.0, 500.0]), v_dc_V=24.0
    )
    assert isinstance(plotting.plot_max_torque_curve(max_torque), Figure)


def test_plotting_takes_objects_not_paths():
    with pytest.raises(AttributeError):
        plotting.plot_flux_map(str(DUMMY / "flux_map.csv"))
