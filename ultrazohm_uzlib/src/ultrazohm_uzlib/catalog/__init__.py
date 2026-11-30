"""PMSM dataset validation and generation of the firmware's catalog headers.

Command line: ``ultrazohm-uzlib-catalog`` or ``python -m ultrazohm_uzlib.catalog``
(see :mod:`ultrazohm_uzlib.catalog.cli`). Depends only on :mod:`ultrazohm_uzlib.pmsm`.
"""

from .check import check_generated_artifacts
from .dataset_pipeline import collect_dataset_outputs
from .flux_map_catalog import (
    DifferentialInductanceCatalogEntry,
    FluxMapCatalogEntry,
    discover_differential_inductance_catalog,
    discover_flux_map_catalog,
    generate_differential_inductance_header,
    generate_flux_map_header,
    render_differential_inductance_header,
    render_flux_map_header,
)
from .machine_catalog import (
    MachineCatalogEntry,
    create_machine_template,
    discover_machine_catalog,
    generate_machine_catalog,
    parse_uz_pmsm_struct_fields,
    render_available_machines_csv,
    render_c_init_header,
    renumber_duplicate_machine_ids,
    validate_uz_pmsm_dataset_maps,
)

__all__ = [
    "DifferentialInductanceCatalogEntry",
    "FluxMapCatalogEntry",
    "MachineCatalogEntry",
    "check_generated_artifacts",
    "collect_dataset_outputs",
    "create_machine_template",
    "discover_differential_inductance_catalog",
    "discover_flux_map_catalog",
    "discover_machine_catalog",
    "generate_differential_inductance_header",
    "generate_flux_map_header",
    "generate_machine_catalog",
    "parse_uz_pmsm_struct_fields",
    "render_available_machines_csv",
    "render_c_init_header",
    "render_differential_inductance_header",
    "render_flux_map_header",
    "renumber_duplicate_machine_ids",
    "validate_uz_pmsm_dataset_maps",
]
