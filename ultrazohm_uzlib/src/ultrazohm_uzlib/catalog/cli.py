"""``ultrazohm-uzlib-catalog`` / ``python -m ultrazohm_uzlib.catalog``.

Every path is an explicit argument: the package makes no assumption about where
the datasets or the firmware sources live. Each generating command has a
``--check`` mode that compares the would-be output with the existing files and
writes nothing (exit code 1 when stale).
"""

from __future__ import annotations

import argparse
from pathlib import Path

from .check import check_generated_artifacts
from .dataset_pipeline import collect_dataset_outputs
from .flux_map_catalog import (
    discover_differential_inductance_catalog,
    discover_flux_map_catalog,
    generate_differential_inductance_header,
    generate_flux_map_header,
    render_differential_inductance_header,
    render_flux_map_header,
)
from .machine_catalog import (
    _print_parameter_hints,
    create_machine_template,
    discover_machine_catalog,
    generate_machine_catalog,
    normalize_machine_identifier,
    render_available_machines_csv,
    render_c_init_header,
    renumber_duplicate_machine_ids,
)

PROGRAM = "ultrazohm-uzlib-catalog"
# Map values may differ by floating-point noise between platforms; grid coordinates may not.
DATASET_VALUE_COLUMNS = frozenset({"psi_d_Vs", "psi_q_Vs", "L_dd_H", "L_dq_H", "L_qd_H", "L_qq_H"})


def _path(value: str) -> Path:
    return Path(value)


def _regenerate(command: str, args: argparse.Namespace, options: dict[str, str]) -> list[str]:
    """Command line that rewrites what ``--check`` found stale."""
    arguments = [PROGRAM, command]
    for option, attribute in options.items():
        value = getattr(args, attribute)
        if value is not None:
            arguments += [option, str(Path(value).resolve())]
    return arguments


def _prepare(args: argparse.Namespace) -> int:
    outputs = collect_dataset_outputs(args.uz_pmsm_dir)
    if args.check:
        return check_generated_artifacts(
            outputs,
            numeric_csv_columns=DATASET_VALUE_COLUMNS,
            regenerate_args=_regenerate("prepare", args, {"--uz-pmsm-dir": "uz_pmsm_dir"}),
        )
    for path, content in outputs.items():
        path.write_text(content, encoding="utf-8", newline="")
        print(f"Generated: {path}")
    return 0


MACHINE_OPTIONS = {
    "--uz-pmsm-dir": "uz_pmsm_dir",
    "--c-header": "c_header",
    "--inventory-output": "inventory_output",
    "--header-output": "header_output",
    "--path-base": "path_base",
}


def _machines(args: argparse.Namespace) -> int:
    if args.check:
        c_fields, entries = discover_machine_catalog(
            uz_pmsm_dir=args.uz_pmsm_dir, c_header_path=args.c_header
        )
        return check_generated_artifacts(
            {
                args.inventory_output: render_available_machines_csv(entries, c_fields),
                args.header_output: render_c_init_header(
                    entries,
                    c_fields=c_fields,
                    source_root=args.uz_pmsm_dir,
                    path_base=args.path_base,
                ),
            },
            regenerate_args=_regenerate("machines", args, MACHINE_OPTIONS),
        )
    if args.renumber:
        changes = renumber_duplicate_machine_ids(args.uz_pmsm_dir)
        if changes:
            print(f"Renumbered {len(changes)} machine_id value(s):")
            for csv_path, old_id, new_id in changes:
                print(f"  {csv_path}: {old_id} -> {new_id}")
        else:
            print("No duplicate, missing, or zero machine_id values found.")
    entries = generate_machine_catalog(
        uz_pmsm_dir=args.uz_pmsm_dir,
        c_header_path=args.c_header,
        inventory_output=args.inventory_output,
        generated_header_output=args.header_output,
        path_base=args.path_base,
    )
    print(f"Generated {len(entries)} PMSM machine entries")
    print(f"Inventory CSV: {Path(args.inventory_output).resolve()}")
    print(f"Header: {Path(args.header_output).resolve()}")
    return 0


FLUX_MAP_OPTIONS = {
    "--uz-pmsm-dir": "uz_pmsm_dir",
    "--flux-header-output": "flux_header_output",
    "--inductance-header-output": "inductance_header_output",
    "--path-base": "path_base",
}


def _flux_maps(args: argparse.Namespace) -> int:
    if args.check:
        return check_generated_artifacts(
            {
                args.flux_header_output: render_flux_map_header(
                    discover_flux_map_catalog(args.uz_pmsm_dir),
                    source_root=args.uz_pmsm_dir,
                    path_base=args.path_base,
                ),
                args.inductance_header_output: render_differential_inductance_header(
                    discover_differential_inductance_catalog(args.uz_pmsm_dir),
                    source_root=args.uz_pmsm_dir,
                    path_base=args.path_base,
                ),
            },
            regenerate_args=_regenerate("flux-maps", args, FLUX_MAP_OPTIONS),
        )
    flux_entries = generate_flux_map_header(
        uz_pmsm_dir=args.uz_pmsm_dir,
        header_output=args.flux_header_output,
        path_base=args.path_base,
    )
    print(f"Generated {len(flux_entries)} PMSM flux-map entries")
    print(f"Header: {Path(args.flux_header_output).resolve()}")
    inductance_entries = generate_differential_inductance_header(
        uz_pmsm_dir=args.uz_pmsm_dir,
        header_output=args.inductance_header_output,
        path_base=args.path_base,
    )
    print(f"Generated {len(inductance_entries)} PMSM differential-inductance entries")
    print(f"Header: {Path(args.inductance_header_output).resolve()}")
    return 0


def _add_machine(args: argparse.Namespace) -> int:
    csv_path, recipe_path, next_id = create_machine_template(
        motor_name=args.motor_name,
        dataset_name=args.dataset_name,
        uz_pmsm_dir=args.uz_pmsm_dir,
        with_flux_data=args.with_flux_data,
    )
    identifier = normalize_machine_identifier(f"{args.motor_name}_{args.dataset_name}")
    print(f"Created: {csv_path}")
    if recipe_path is not None:
        print(f"Created: {recipe_path}")
        print("Add flux_map_source.csv and set its column names in dataset.json.")
    print("Fill in all empty values, then regenerate the catalog (prepare, machines, flux-maps).")
    print(f"C macro will be: UZ_PMSM_{identifier}_INIT")
    _print_parameter_hints(next_id)
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog=PROGRAM,
        description="Validate PMSM datasets and generate the firmware catalog files.",
    )
    commands = parser.add_subparsers(dest="command", required=True)

    def command(name: str, function, help_text: str, *, check: bool = True):
        sub = commands.add_parser(name, help=help_text, description=help_text)
        sub.add_argument("--uz-pmsm-dir", type=_path, required=True, help="PMSM datasets root")
        if check:
            sub.add_argument(
                "--check",
                action="store_true",
                help="compare with the existing files without writing; exit 1 when stale",
            )
        sub.set_defaults(function=function)
        return sub

    def path_base(sub):
        sub.add_argument(
            "--path-base",
            type=_path,
            help="base for paths written into generated comments (default: working directory)",
        )

    command(
        "prepare",
        _prepare,
        "Derive flux_map.csv and differential_inductances.csv from each dataset.json recipe.",
    )

    machines = command(
        "machines",
        _machines,
        "Generate the machine inventory CSV and the C init-macro header.",
    )
    machines.add_argument(
        "--c-header", type=_path, required=True, help="uz_PMSM_config.h defining uz_PMSM_t"
    )
    machines.add_argument("--inventory-output", type=_path, required=True)
    machines.add_argument("--header-output", type=_path, required=True)
    machines.add_argument(
        "--renumber",
        action="store_true",
        help="first reassign duplicate, missing, or zero machine_id values "
        "(rewrites the affected machine_parameters.csv files)",
    )
    path_base(machines)

    flux_maps = command(
        "flux-maps",
        _flux_maps,
        "Generate the flux-map and differential-inductance C macro headers.",
    )
    flux_maps.add_argument("--flux-header-output", type=_path, required=True)
    flux_maps.add_argument("--inductance-header-output", type=_path, required=True)
    path_base(flux_maps)

    add_machine = command(
        "add-machine",
        _add_machine,
        "Create a new dataset directory with a machine_parameters.csv template.",
        check=False,
    )
    add_machine.add_argument("motor_name", help="motor directory name, e.g. my_motor")
    add_machine.add_argument("dataset_name", help="dataset directory name, e.g. nominal_v1")
    add_machine.add_argument(
        "--with-flux-data",
        action="store_true",
        help="also create a dataset.json template for flux_map_source.csv",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.command == "machines" and args.check and args.renumber:
        parser.error("--check cannot be combined with --renumber")
    return args.function(args)


if __name__ == "__main__":
    raise SystemExit(main())
