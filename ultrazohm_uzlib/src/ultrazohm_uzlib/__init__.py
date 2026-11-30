"""UltraZohm Python library: PMSM data models, catalog management, and plotting."""

from importlib import import_module
from importlib.metadata import PackageNotFoundError, version

try:
    # Release builds stamp the version into the wheel metadata only.
    __version__ = version("ultrazohm-uzlib")
except PackageNotFoundError:  # imported from a source tree without installation
    __version__ = "0+unknown"

__all__ = ["__version__", "catalog", "plotting", "pmsm"]


def __getattr__(name: str):
    # Lazy so that importing the package never pulls in the optional plot stack.
    if name in {"catalog", "plotting", "pmsm"}:
        return import_module(f"{__name__}.{name}")
    raise AttributeError(f"module {__name__!r} has no attribute {name!r}")
