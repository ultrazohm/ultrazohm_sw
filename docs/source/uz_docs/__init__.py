"""Documentation helpers for this repository (not part of any published package).

``uz_docs.pmsm`` turns repository CSV files into :mod:`ultrazohm_uzlib.plotting`
figures for ``.. plot::`` snippets; ``uz_docs.test_results`` locates C-test exports.
Relative paths are resolved against the repository root, so snippets work from
any working directory. ``conf.py`` puts this directory and ``ultrazohm_uzlib/src``
on ``sys.path``.
"""

from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]


def repo_path(path: str | Path) -> Path:
    """Absolute ``path``; relative paths are taken from the repository root."""
    path = Path(path)
    return path if path.is_absolute() else REPO_ROOT / path
