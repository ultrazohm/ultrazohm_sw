"""UltraZohm library tasks, run as ``./uz_developer uzlib TASK`` locally and in CI.

The package itself knows no repository paths; this file is the repository glue:
it supplies the dataset and firmware paths to ``ultrazohm_uzlib.catalog`` and runs
the package tests plus the checkout integration tests (``repo_tests``).
"""

import os
import shutil
import sys
import tempfile
from functools import partial
from pathlib import Path

import tomllib

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(ROOT))
from uz_build import Task, single_wheel, staged_sources, venv_bin  # noqa: E402
from uz_build import run as build_run  # noqa: E402

# The repository's single Python pin; uv reads .python-version only inside a project.
PYTHON = (ROOT / ".python-version").read_text(encoding="utf-8").strip()
PACKAGE = "ultrazohm_uzlib"

# Repository layout consumed by the catalog generator.
UZ_PMSM_DIR = ROOT / "docs/source/software/control/uz_pmsm"
FIRMWARE = ROOT / "vitis/software/Baremetal/src/uz"
CATALOG_COMMANDS = (
    ["prepare", "--uz-pmsm-dir", UZ_PMSM_DIR],
    [
        "machines",
        "--uz-pmsm-dir",
        UZ_PMSM_DIR,
        "--c-header",
        FIRMWARE / "uz_PMSM_config/uz_PMSM_config.h",
        "--inventory-output",
        UZ_PMSM_DIR / "available_machines.csv",
        "--header-output",
        FIRMWARE / "uz_PMSM_config/uz_available_machines_auto_generated.h",
        "--path-base",
        ROOT,
    ],
    [
        "flux-maps",
        "--uz-pmsm-dir",
        UZ_PMSM_DIR,
        "--flux-header-output",
        FIRMWARE / "uz_pmsm_flux_map/uz_pmsm_flux_maps_auto_generated.h",
        "--inductance-header-output",
        FIRMWARE
        / "uz_pmsm_differential_inductance/uz_pmsm_differential_inductances_auto_generated.h",
        "--path-base",
        ROOT,
    ],
)

run = partial(build_run, cwd=HERE)


def sync(venv, *, install_project):
    """Install the locked dependencies (dev and plot extras) into ``venv``."""
    env = {**os.environ, "UV_PROJECT_ENVIRONMENT": str(venv)}
    command = ["uv", "sync", "--locked", "--extra", "dev", "--extra", "plot", "--python", PYTHON]
    if not install_project:
        command.append("--no-install-project")
    run(*command, env=env)
    return venv_bin(venv)


def ruff(*arguments):
    """Run this project's pinned Ruff without installing the package."""
    config = HERE / "pyproject.toml"
    settings = tomllib.loads(config.read_text(encoding="utf-8"))["tool"]["ruff"]
    run(
        "uv",
        "tool",
        "run",
        "--from",
        "ruff" + settings["required-version"],
        "ruff",
        *arguments,
        "--config",
        config,
        ".",
    )


def lint(_args):
    """Check the Python code without changing files."""
    ruff("check")


def format_code(_args):
    """Format the Python code in place (no lint fixes)."""
    ruff("format")


def format_check(_args):
    """Check the Python formatting without changing files."""
    ruff("format", "--check")


def wheel(args):
    """Build the publishable wheel from staged sources (version from UZ_CLI_RELEASE_VERSION)."""
    output = args.out.resolve() if args.out else HERE / "dist-wheels"
    if args.out is None:
        shutil.rmtree(output, ignore_errors=True)
    with staged_sources(
        HERE, ("pyproject.toml", "README.md", "src"), os.environ.get("UZ_CLI_RELEASE_VERSION")
    ) as (stage, _version):
        run("uv", "build", "--wheel", "--out-dir", output, stage)


def _installed_environment(directory, wheel_path):
    """Locked dependencies plus the built wheel, imported from outside the checkout."""
    python = sync(Path(directory) / "environment", install_project=False)
    if wheel_path is None:
        run(sys.executable, ROOT / "uz_developer.py", "uzlib", "wheel", "--out", directory)
        wheel_path = single_wheel(directory, PACKAGE)
    # Relative to the caller's directory; commands below run inside this project.
    wheel_path = Path(wheel_path).resolve()
    run("uv", "pip", "install", "--python", python, "--reinstall", "--no-deps", wheel_path)
    run("uv", "pip", "check", "--python", python)
    with tempfile.TemporaryDirectory(prefix="installed-uzlib-") as outside:
        run(python, "-m", "ultrazohm_uzlib.catalog", "--help", cwd=outside)
    return python


def test(args):
    """Run the package tests and the checkout integration tests against the built wheel."""
    with tempfile.TemporaryDirectory(prefix="uz-uzlib-test-") as directory:
        python = _installed_environment(directory, args.wheel)
        run(python, "-m", "pytest", "-q", "-p", "no:cacheprovider", "tests", "repo_tests")


def check(args):
    """Lint, formatting and all tests, as CI does."""
    lint(args)
    format_check(args)
    test(args)


def smoke_plot(_args):
    """Run the PMSM software-model C tests with CSV export and render their docs plot."""
    with tempfile.TemporaryDirectory(prefix="uz-uzlib-smoke-") as directory:
        python = sync(Path(directory) / "environment", install_project=True)
        run(python, HERE / "repo_tests" / "smoke_pmsm_plot.py")


def _catalog(*extra):
    with tempfile.TemporaryDirectory(prefix="uz-uzlib-catalog-") as directory:
        python = sync(Path(directory) / "environment", install_project=True)
        for command in CATALOG_COMMANDS:
            run(python, "-m", "ultrazohm_uzlib.catalog", *command, *extra, cwd=ROOT)


def generate(_args):
    """Regenerate the PMSM dataset maps, machine catalog, and C headers in this checkout."""
    _catalog()


def check_generated(_args):
    """Check that the committed PMSM maps, catalog, and C headers are up to date."""
    _catalog("--check")


def add_machine(args):
    """Create a new PMSM dataset template in the docs motor database."""
    with tempfile.TemporaryDirectory(prefix="uz-uzlib-catalog-") as directory:
        python = sync(Path(directory) / "environment", install_project=True)
        flags = ["--with-flux-data"] if args.with_flux_data else []
        run(
            python,
            "-m",
            "ultrazohm_uzlib.catalog",
            "add-machine",
            "--uz-pmsm-dir",
            UZ_PMSM_DIR,
            *flags,
            args.motor_name,
            args.dataset_name,
        )


def _wheel_argument(parser):
    parser.add_argument("--wheel", type=Path, help="test this wheel instead of building one")


def _add_machine_arguments(parser):
    parser.add_argument("motor_name", help="motor directory name, e.g. my_motor")
    parser.add_argument("dataset_name", help="dataset directory name, e.g. nominal_v1")
    parser.add_argument(
        "--with-flux-data",
        action="store_true",
        help="also create a dataset.json template for flux_map_source.csv",
    )


LOCK = "uzlib"
TASKS = {
    "format": Task(format_code, format_code.__doc__),
    "format-check": Task(format_check, format_check.__doc__),
    "lint": Task(lint, lint.__doc__),
    "test": Task(test, test.__doc__, _wheel_argument),
    "check": Task(check, check.__doc__, _wheel_argument),
    "smoke-plot": Task(smoke_plot, smoke_plot.__doc__),
    "generate": Task(generate, generate.__doc__, locked=lambda args: True),
    "check-generated": Task(check_generated, check_generated.__doc__),
    "add-machine": Task(add_machine, add_machine.__doc__, _add_machine_arguments),
    # Private wheel outputs need no shared lock.
    "wheel": Task(
        wheel,
        wheel.__doc__,
        lambda parser: parser.add_argument("--out", type=Path),
        locked=lambda args: args.out is None,
    ),
}
