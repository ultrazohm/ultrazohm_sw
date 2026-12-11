"""Headless Project Wizard run for the pendulum-on-cart test bench.

Bench (feature/pendulum26):

* A1  analog_ltc2311_16        phase currents / voltages / DC link of the inverter
* D1  uz_d_inverter_adapter    3-phase inverter driving the Heidrive HMD06 (gate source pwm_2l_0)
* D4  uz_d_incremental_encoder rev04, ch1 = motor (256 lines), ch2 = cart (Festo EGC-M1,
                               500 lines / 5 mm), ch3 = pendulum (Kuebler 5000 lines)
* other slots empty

Usage (repo root, .venv from applications/pendulum/README.md)::

    .venv/bin/python -m applications.pendulum.hardware.pendulum_wizard config     # write .pw.json
    .venv/bin/python -m applications.pendulum.hardware.pendulum_wizard tcl        # BD TCL + Vivado wrapper
    .venv/bin/python -m applications.pendulum.hardware.pendulum_wizard software   # Vitis files (needs XSA/BSP)
    .venv/bin/python -m applications.pendulum.hardware.pendulum_wizard show       # resolved summary

The GUI (``project_wizard/start_project_wizard.sh``) can open the written configuration
``project_wizard/user_configurations/pendulum26.pw.json`` and produces the same output.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))

from project_wizard.golden_scenarios import base_document, with_assignments  # noqa: E402
from project_wizard.models import SystemConfig  # noqa: E402
from project_wizard.paths import DATA_FILE  # noqa: E402
from project_wizard.repositories import CardDatabase  # noqa: E402
from project_wizard.services.software_generator_service import SoftwareGenerator  # noqa: E402
from project_wizard.services.system_resolver import SystemResolver  # noqa: E402
from project_wizard.services.vivado_service import write_vivado_run_wrapper  # noqa: E402
from project_wizard.tcl_generator import TclGenerator  # noqa: E402

CONFIG_PATH = REPO / "project_wizard" / "user_configurations" / "pendulum26.pw.json"
TCL_PATH = REPO / "project_wizard" / "generated" / "vivado_bd_config" / "pendulum26_config.tcl"
WRAPPER_PATH = REPO / "project_wizard" / "generated" / "vivado_run_scripts" / "pendulum26_run_vivado.tcl"
XPR_PATH = REPO / "vivado" / "project" / "ultrazohm.xpr"
SOURCE_DIR = REPO / "vitis" / "software" / "Baremetal" / "src"

ASSIGNMENTS = {
    "A1": "analog_ltc2311_16",
    "A2": "no_adapter_board",
    "A3": "no_adapter_board",
    "D1": "uz_d_inverter_adapter",
    "D2": "empty",
    "D3": "empty",
    "D4": "uz_d_incremental_encoder",
    "D5": "empty",
}

OPTIONS = {
    "D1": {"gates_source": "uz_pwm/Gate_Signals_2L_0", "pwm_enable_source": "uz_system/Enable_Inverter"},
    "D4": {
        "adapter_revision": "rev04",
        "channel_1": "incremental_encoder",
        "channel_2": "incremental_encoder",
        "channel_3": "incremental_encoder",
        "period_end_source": "uz_system/trigger_conversions",
    },
}

HARDWARE = {
    "vivado_project_file": XPR_PATH.relative_to(REPO).as_posix(),  # repo-relative: portable between checkouts
    "block_design_name": "zusys",
    "tcl_workflow_local": "true",
    "tcl_workflow_remote": "false",
    "validate_block_design": "true",
    "save_block_design": "true",
    "open_vivado_gui": "false",
    "generate_bitstream": "true",
    "export_xsa_after_build": "true",
    "pwm_2l_instances": "1",
    "pwm_3l_instances": "0",
    "pwm_frequency": "10.0e3f",
    "pwm_deadtime_us": "1.0f",
    "pwm_min_pulse_width_us": "0.5f",
    "pwm_2l_idle_error_behavior": "tristate_with_duty_cycle",
    "pwm_2l_idle_error_duty_hb1": "0.5f",
    "pwm_2l_idle_error_duty_hb2": "0.5f",
    "pwm_2l_idle_error_duty_hb3": "0.5f",
    "interrupt_isr_source": "1U",
    "interrupt_isr_trigger_on_adc_data_ready": "1U",
    "interrupt_adc_to_isr_ratio": "1U",
    "adc_trigger_delay_us": "0.01f",
}

# Encoder driver settings per D4 channel (keys are matched against the resolved instance ids).
ENCODER_DRIVER = {
    "ch1": {  # Heidrive HMD06 motor encoder, 3 pole pairs -> electrical angle for FOC
        "line_number_per_turn_mech": "256U",
        "drive_pole_pair": "1U",  # mechanical angle; the firmware multiplies by 3 (256 % 3 != 0 disables theta_el)
        "OmegaPerOverSample_in_rpm": "500.0f",
    },
    "ch2": {  # Festo EGC-M1 linear encoder: 500 lines per 5 mm "turn" (index every 5 mm)
        "line_number_per_turn_mech": "500U",
        "drive_pole_pair": "1U",
        "OmegaPerOverSample_in_rpm": "500.0f",
    },
    "ch3": {  # Kuebler Sendix 5000 lines, pendulum angle
        "line_number_per_turn_mech": "5000U",
        "drive_pole_pair": "1U",
        "OmegaPerOverSample_in_rpm": "50.0f",
    },
}


def build_document() -> dict:
    database = CardDatabase.load(DATA_FILE)
    document = with_assignments(database, base_document(database), ASSIGNMENTS, options=OPTIONS, hardware=HARDWARE)
    document["toolchain"] = {
        "vivado_executable": "/tools/Xilinx/Vivado/2022.2/bin/vivado",
        "vitis_executable": "/tools/Xilinx/Vitis/2022.2/bin/vitis",
    }
    model = SystemResolver(database).resolve(SystemConfig.from_document(document))
    driver_config: dict[str, dict[str, str]] = {}
    for instance in SoftwareGenerator(database).driver_config_instances(model):
        if instance.driver != "incremental_encoder":
            continue
        channel = "ch" + instance.id.rsplit("_", 1)[-1]  # d4_incremental_encoder_<n>
        if channel in ENCODER_DRIVER:
            driver_config[instance.id] = {"mode": "custom", **ENCODER_DRIVER[channel]}
    document["software"]["driver_config"] = driver_config
    document["software"]["source_dir"] = SOURCE_DIR.relative_to(REPO).as_posix()
    return document


def resolve(document: dict):
    database = CardDatabase.load(DATA_FILE)
    return database, SystemResolver(database).resolve(SystemConfig.from_document(document))


def load_document() -> dict:
    if not CONFIG_PATH.exists():
        raise SystemExit(f"{CONFIG_PATH} missing, run the 'config' step first")
    return json.loads(CONFIG_PATH.read_text(encoding="utf-8"))


def cmd_config(_args) -> None:
    document = build_document()
    CONFIG_PATH.parent.mkdir(parents=True, exist_ok=True)
    CONFIG_PATH.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")
    print(f"wrote {CONFIG_PATH}")
    print("driver_config:", json.dumps(document["software"]["driver_config"], indent=1))


def cmd_tcl(_args) -> None:
    document = load_document()
    database, model = resolve(document)
    generator = TclGenerator(database)
    TCL_PATH.parent.mkdir(parents=True, exist_ok=True)
    TCL_PATH.write_text(generator.generate(model), encoding="utf-8")
    for warning in generator.validation_warnings(model):
        print("WARNING:", warning)
    hw = document["hardware"]
    write_vivado_run_wrapper(
        WRAPPER_PATH,
        XPR_PATH,
        TCL_PATH,
        hw.get("block_design_name", "zusys"),
        True,
        True,
        False,
        hw.get("generate_bitstream", "true") == "true",
        hw.get("export_xsa_after_build", "true") == "true",
        REPO / "tcl_scripts" / "vivado_export_xsa.tcl",
    )
    make_wrapper_portable(WRAPPER_PATH)
    print(f"wrote {TCL_PATH}\nwrote {WRAPPER_PATH}")
    print(f"run: cd vivado/project && /tools/Xilinx/Vivado/2022.2/bin/vivado -mode batch -source {WRAPPER_PATH}")


def make_wrapper_portable(path: Path) -> None:
    """Replace the absolute checkout paths in the generated Vivado wrapper by paths relative to the script."""
    text = path.read_text(encoding="utf-8")
    prefix = REPO.as_posix() + "/"
    text = re.sub(r"\{" + re.escape(prefix) + r"([^}]*)\}", r"[file join $project_wizard_repo {\1}]", text)
    header = "set project_wizard_repo [file normalize [file join [file dirname [info script]] .. .. ..]]\n"
    lines = text.splitlines(keepends=True)
    index = next(i for i, line in enumerate(lines) if line.startswith("set "))
    lines.insert(index, header)
    path.write_text("".join(lines), encoding="utf-8")


def cmd_software(_args) -> None:
    document = load_document()
    database, model = resolve(document)
    result = SoftwareGenerator(database).generate(model)
    for attr in ("written_files", "patched_files", "warnings"):
        value = getattr(result, attr, None)
        if value:
            print(f"{attr}:")
            for item in value:
                print("  ", item)


def cmd_show(_args) -> None:
    document = load_document()
    database, model = resolve(document)
    plan = SoftwareGenerator(database).build_plan(model, resolve_base_addresses=False)
    print("generated files:", *sorted(plan.generated_files), sep="\n  ")
    print("warnings:", plan.warnings)
    print("objects:", *plan.objects, sep="\n  ")
    print("actual values:", *plan.actual_values, sep="\n  ")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="cmd", required=True)
    for name, fn in (("config", cmd_config), ("tcl", cmd_tcl), ("software", cmd_software), ("show", cmd_show)):
        sub.add_parser(name).set_defaults(fn=fn)
    args = parser.parse_args()
    args.fn(args)


if __name__ == "__main__":
    main()
