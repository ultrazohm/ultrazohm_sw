"""Self-contained test data: the dummy-motor dataset and a uz_PMSM_t header.

Copies of the repository's ``dummy_motor/nominal_v1`` dataset and
``uz_PMSM_config.h``, so the package tests run without a checkout. The
repository's own data is checked by ``repo_tests``.
"""

from pathlib import Path

DATA = Path(__file__).resolve().parent / "data"
UZ_PMSM_DIR = DATA / "uz_pmsm"
DUMMY = UZ_PMSM_DIR / "dummy_motor" / "nominal_v1"
C_HEADER = DATA / "uz_PMSM_config.h"


def data_paths() -> dict[str, Path]:
    return {
        "uz_pmsm_dir": UZ_PMSM_DIR,
        "c_header_path": C_HEADER,
        # uz_PMSM_config.h includes the machine header under this name.
        "generated_header_output": Path("uz_available_machines_auto_generated.h"),
    }
