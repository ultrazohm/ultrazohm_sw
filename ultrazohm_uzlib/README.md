# UltraZohm library (`ultrazohm_uzlib`)

Python counterpart of the UltraZohm firmware library.

| Module | Purpose | Extra dependencies |
| --- | --- | --- |
| `ultrazohm_uzlib.pmsm` | PMSM parameters, flux maps, differential inductances, operation area, linear flux fit | none |
| `ultrazohm_uzlib.catalog` | Validate PMSM datasets and generate the firmware's machine catalog, flux-map and inductance C headers | none |
| `ultrazohm_uzlib.plotting` | matplotlib/plotly figures from `pmsm` objects | `plot` |

## Install

```sh
uv pip install "ultrazohm-uzlib[plot]"
```

Inside a checkout, `./uz_developer build` installs the checkout's version into the development environment (`./uz venv dev`).

## Example

```python
from ultrazohm_uzlib.pmsm import FluxMap, DifferentialInductanceMap
from ultrazohm_uzlib import plotting

flux_map = FluxMap.from_csv("flux_map.csv")
plotting.plot_flux_map(flux_map)
plotting.plot_differential_inductances(DifferentialInductanceMap.from_flux_map(flux_map))
```

## Catalog command

All paths are explicit; the package does not assume a repository layout.

```sh
ultrazohm-uzlib-catalog prepare   --uz-pmsm-dir DATASETS [--check]
ultrazohm-uzlib-catalog machines  --uz-pmsm-dir DATASETS --c-header uz_PMSM_config.h \
    --inventory-output available_machines.csv --header-output uz_available_machines_auto_generated.h [--check]
ultrazohm-uzlib-catalog flux-maps --uz-pmsm-dir DATASETS \
    --flux-header-output uz_pmsm_flux_maps_auto_generated.h \
    --inductance-header-output uz_pmsm_differential_inductances_auto_generated.h [--check]
ultrazohm-uzlib-catalog add-machine --uz-pmsm-dir DATASETS MOTOR DATASET [--with-flux-data]
```

In the UltraZohm repository, `./uz_developer uzlib generate` and `./uz_developer uzlib check-generated` call these with the repository paths.
