"""This checkout's layout, for tests that check repository content against the package."""

import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
DOCS_SOURCE = REPO_ROOT / "docs/source"
UZ_PMSM_DIR = DOCS_SOURCE / "software/control/uz_pmsm"
PMSM_CONFIG_DIR = REPO_ROOT / "vitis/software/Baremetal/src/uz/uz_PMSM_config"

# The repository-only docs helpers (uz_docs) live next to the Sphinx sources.
if str(DOCS_SOURCE) not in sys.path:
    sys.path.insert(0, str(DOCS_SOURCE))
