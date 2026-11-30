"""Module layering: pmsm <- catalog, pmsm <- plotting; plot libraries stay optional."""

import subprocess
import sys

import pytest

BLOCK_PLOT_LIBRARIES = (
    "import sys\n"
    "for name in ('matplotlib', 'plotly', 'sklearn'):\n"
    "    sys.modules[name] = None  # any import of these now raises ImportError\n"
)


@pytest.mark.parametrize(
    "module", ["ultrazohm_uzlib", "ultrazohm_uzlib.pmsm", "ultrazohm_uzlib.catalog"]
)
def test_core_modules_import_without_plot_libraries(module):
    code = BLOCK_PLOT_LIBRARIES + f"import {module}\n"
    subprocess.run([sys.executable, "-c", code], check=True)


def test_catalog_command_runs_without_plot_libraries():
    code = (
        BLOCK_PLOT_LIBRARIES
        + "from ultrazohm_uzlib.catalog.cli import main\n"
        + "raise SystemExit(main(['--help']))\n"
    )
    subprocess.run([sys.executable, "-c", code], check=True, capture_output=True)


@pytest.mark.parametrize(
    ("module", "forbidden"),
    [
        ("ultrazohm_uzlib.pmsm", ("ultrazohm_uzlib.catalog", "ultrazohm_uzlib.plotting")),
        ("ultrazohm_uzlib.catalog", ("ultrazohm_uzlib.plotting",)),
        ("ultrazohm_uzlib.plotting", ("ultrazohm_uzlib.catalog",)),
    ],
)
def test_module_layering(module, forbidden):
    code = (
        f"import sys, {module}\n"
        f"loaded = [name for name in {forbidden!r} if name in sys.modules]\n"
        "assert not loaded, loaded\n"
    )
    subprocess.run([sys.executable, "-c", code], check=True)
