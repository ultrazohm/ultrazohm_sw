"""The uz_docs snippet helpers render every catalog dataset used on the docs pages."""

import pytest
from _repo import REPO_ROOT, UZ_PMSM_DIR

matplotlib = pytest.importorskip("matplotlib")
matplotlib.use("Agg")
pytest.importorskip("plotly")

import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402
import uz_docs.pmsm  # noqa: E402

from ultrazohm_uzlib.pmsm import PMSMParameters  # noqa: E402

FLUX_MAPS = sorted(UZ_PMSM_DIR.glob("*/*/flux_map.csv"))
PARAMETERS = sorted(UZ_PMSM_DIR.glob("*/*/machine_parameters.csv"))


@pytest.fixture(autouse=True)
def close_figures():
    yield
    plt.close("all")


@pytest.mark.parametrize("csv_path", FLUX_MAPS, ids=lambda path: path.parent.parent.name)
def test_flux_map_snippets(csv_path):
    # Docs snippets pass repository-relative paths.
    relative = csv_path.relative_to(REPO_ROOT)
    uz_docs.pmsm.plot_flux_map(relative)
    uz_docs.pmsm.plot_flux_map_plotly(relative)
    uz_docs.pmsm.plot_linear_flux_model_comparison(relative, grid_points=5)
    uz_docs.pmsm.plot_differential_inductances(relative)


@pytest.mark.parametrize("csv_path", PARAMETERS, ids=lambda path: path.parent.parent.name)
def test_operation_area_snippets(csv_path):
    v_dc = PMSMParameters.from_csv(csv_path).V_dc_nominal_V
    uz_docs.pmsm.plot_operation_area(csv_path, v_dc_V=v_dc, speed_rpm=500.0, grid_points=12)
    uz_docs.pmsm.plot_max_torque_curve(csv_path, v_dc_V=v_dc, speeds_rpm=np.array([0.0, 500.0]))


def test_catalog_has_datasets():
    assert FLUX_MAPS and PARAMETERS
