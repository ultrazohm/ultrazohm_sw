"""Upload neural-network weights and biases to the R5 and report the upload time.

Example:
    python applications/pt1/update_parameters_prototype.py pmsm_ddpg
The board must run UZ_PT1_REPLAY=1 firmware. Close other device clients first.
On this branch the upload uses send fields 21..25 (NN-Layer .. NN-Target) and the
buttons nn_begin / nn_finish; only the PMSM actor is wired to the bench (RL backend).
"""

import argparse
import csv
import json
import math
import struct
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXAMPLES = ROOT / "vitis/software/Baremetal/src/uz/uz_exported_actor/examples"
FEEDBACK = ("active", "received", "error", "target", "expected")
SHARED_HEADER = ROOT / "vitis/software/shared/APU_RPU_shared.h"
JAVASCOPE_HEADER = ROOT / "vitis/software/Baremetal/src/include/javascope.h"
# Upload target name -> (example directory, NN-Target selector of uz_actor_pt1_replay).
TARGETS = {"dqn": ("pt1_dqn", 1), "ddpg": ("pt1_ddpg", 2), "pmsm_ddpg": ("pmsm_ddpg", 3)}
# My_Button numbers and labels of javascope.h.
BEGIN_BUTTON, FINISH_BUTTON = 10, 11
BUTTON_LABELS = {BEGIN_BUTTON: "nn_begin", FINISH_BUTTON: "nn_finish"}


def javascope_channels(header=SHARED_HEADER):
    """JS_CHANNELS of this checkout's firmware (streaming slots per sample)."""
    import re

    match = re.search(r"^\s*#\s*define\s+JS_CHANNELS\s+(\d+)", Path(header).read_text(),
                      re.MULTILINE)
    if match is None:
        raise ValueError(f"JS_CHANNELS not found in {header}")
    return int(match.group(1))


def button_label(number, header=JAVASCOPE_HEADER):
    """Label of My_Button_<number> in this checkout's firmware (MYBUTTONS_LABELS)."""
    import re

    labels = re.search(r"MYBUTTONS_LABELS_ZEROVALUE=0,(.*?)MYBUTTONS_LABELS_ENDMARKER",
                       Path(header).read_text(), re.DOTALL)
    if labels is None:
        raise ValueError(f"MYBUTTONS_LABELS not found in {header}")
    names = [name.strip() for name in labels.group(1).split(",") if name.strip()]
    if not 1 <= number <= len(names):
        raise ValueError(f"Firmware has no button {number}")
    return names[number - 1]


def require_button(number, label):
    """Refuse to press a button that means something else in this checkout's firmware.

    Button numbers are firmware specific: on the deskbench buttons 1..8 select the DUT
    backend, start experiments and apply duty cycles.
    """
    actual = button_label(number)
    if actual != label:
        raise RuntimeError(
            f"Button {number} of this checkout's firmware is {actual!r}, not {label!r}; "
            "refusing to press it")


def feedback_slots(channels=None):
    """Upload feedback uses the last five 1-based JavaScope slots."""
    channels = javascope_channels() if channels is None else channels
    return range(channels - len(FEEDBACK) + 1, channels + 1)


def export_directory(target):
    """Bundled export (manifest and, for PT1, layer CSVs) of an upload target."""
    return EXAMPLES / TARGETS[target][0]


def read_parameters_from_csv(directory):
    """Read layerN_weights.csv and layerN_bias.csv in exporter storage order."""
    directory = Path(directory)
    layers = []
    number = 1
    while (directory / f"layer{number}_weights.csv").is_file():
        parameters = {}
        for kind in ("weights", "bias"):
            with (directory / f"layer{number}_{kind}.csv").open(newline="") as source:
                values = [
                    float(value)
                    for row in csv.reader(source)
                    for value in row
                    if value.strip()
                ]
            # Validate representability before stopping the controller.
            values = [
                struct.unpack("<f", struct.pack("<f", value))[0] for value in values
            ]
            if not values or not all(math.isfinite(value) for value in values):
                raise ValueError(
                    f"Layer {number} {kind} must contain finite float32 values"
                )
            parameters[kind] = values
        layers.append(parameters)
        number += 1
    if not layers:
        raise ValueError(f"No layer1_weights.csv found in {directory}")
    return layers


def network_info(target):
    """Dimensions of this checkout's compiled upload target."""
    manifest = json.loads((export_directory(target) / "manifest.json").read_text())
    return {
        "target": target,
        "layers": [
            {
                "inputs": layer["weights"]["shape"][0],
                "neurons": layer["weights"]["shape"][1],
            }
            for layer in manifest["layers"]
        ],
    }


def feedback(uz):
    info = uz.data_info()
    if info["start"] is None or info["stop"] == info["start"]:
        return None
    row = uz.tail(1, channels=[f"JSO_nn_update_{name}" for name in FEEDBACK]).row(
        0, named=True
    )
    state = {name: row[f"JSO_nn_update_{name}"] for name in FEEDBACK}
    # The live buffer can still contain samples from before a channel assignment.
    if any(value is None or not math.isfinite(value) for value in state.values()):
        return None
    return state


def wait_feedback(uz, predicate, timeout):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        status = uz.status()
        if not status["state"]["connected"]:
            raise RuntimeError("Device disconnected during parameter upload")
        last = feedback(uz)
        if last is not None:
            if last["error"] != 0:
                raise RuntimeError(f"Firmware rejected parameter update: {last}")
            if predicate(last):
                return last
        time.sleep(0.02)
    raise TimeoutError(f"Timed out waiting for parameter update feedback: {last}")


def validate_parameters(parameters, info):
    """Check the complete set against the target before sending Stop."""
    target = info["target"]
    if target not in TARGETS or info != network_info(target):
        raise ValueError("info must match the compiled target dimensions")
    if len(parameters) != len(info["layers"]):
        raise ValueError("Incorrect number of layers")
    total = 0
    for layer, shape in zip(parameters, info["layers"], strict=True):
        for kind, count in (
            ("weights", shape["inputs"] * shape["neurons"]),
            ("bias", shape["neurons"]),
        ):
            if len(layer[kind]) != count:
                raise ValueError(f"Expected {count} {kind} entries in layer {shape}")
            for value in layer[kind]:
                if not math.isfinite(struct.unpack("<f", struct.pack("<f", value))[0]):
                    raise ValueError("Parameters must be finite float32 values")
            total += count
    return total


def parameter_fields(parameters):
    """Yield the four ordered fields for each parameter in firmware order."""
    for layer_index, layer in enumerate(parameters):
        for kind_id, kind in enumerate(("weights", "bias")):
            for index, value in enumerate(layer[kind]):
                yield (
                    ("NN-Layer", layer_index),
                    ("NN-Type", kind_id),
                    ("NN-Index", index),
                    ("NN-Value", value),
                )


def uz_nn_update_weights(
    uz,
    parameters,
    info,
    *,
    command_interval=0.002,
    timeout=5.0,
    assign_feedback=True,
    timings=None,
):
    """Upload a complete parameter set and finish it; the platform state is not changed.

    The upload works in idle and in control state. The firmware refuses to begin while a
    PMSM episode runs, so call this between episodes. If the upload fails, the platform
    is stopped.

    uz is an ultrazohm_cli.Client connected to an acquisition service.
    info contains target ('dqn'/'ddpg'/'pmsm_ddpg') and layers with inputs and neurons.
    Recording must be idle when assign_feedback is True. Pass False when all
    feedback channels are already assigned, to preserve a continuous recording.
    If timings is a dict, fill it with host wall-clock seconds by upload phase.
    Validation and feedback channel assignment are outside the measured interval.
    """
    if not math.isfinite(command_interval) or command_interval < 0.0001:
        raise ValueError("command_interval must be at least 0.0001 seconds")
    if not math.isfinite(timeout) or timeout <= 0:
        raise ValueError("timeout must be positive")
    total = validate_parameters(parameters, info)
    for number, label in BUTTON_LABELS.items():
        require_button(number, label)

    # Upload feedback uses the last five JavaScope slots.
    if assign_feedback:
        for slot, name in zip(feedback_slots(), FEEDBACK, strict=True):
            uz.set_observable(f"JSO_nn_update_{name}", slot)
    target_id = TARGETS[info["target"]][1]
    buckets = {}

    def measured(name, function, *args):
        if timings is None:
            return function(*args)
        before = time.perf_counter()
        try:
            return function(*args)
        finally:
            buckets[name] = buckets.get(name, 0.0) + time.perf_counter() - before

    try:
        started = time.perf_counter()
        measured("startup_commands", uz.set_variable, "NN-Target", target_id)
        measured("startup_sleeps", time.sleep, 0.05)
        measured("startup_commands", uz.button, BEGIN_BUTTON)
        begin_wait = time.perf_counter()
        # Begin clears any error left by a previous aborted upload.
        deadline = time.monotonic() + timeout
        while True:
            state = feedback(uz)
            if (
                state
                and state["active"] == 1
                and state["received"] == 0
                and state["error"] == 0
            ):
                if state["target"] != target_id or state["expected"] != total:
                    raise RuntimeError(
                        f"Board target or parameter count differs: {state}"
                    )
                break
            if time.monotonic() >= deadline:
                raise TimeoutError(f"Board did not enter update mode: {state}")
            time.sleep(0.02)

        buckets["begin_confirmation"] = time.perf_counter() - begin_wait

        for sent, fields in enumerate(parameter_fields(parameters), 1):
            for name, field in fields:
                measured("parameter_commands", uz.set_variable, name, field)
                measured("parameter_sleeps", time.sleep, command_interval)
            if sent % 32 == 0 or sent == total:
                measured(
                    "receipt_checks",
                    wait_feedback,
                    uz,
                    lambda state, sent=sent: state["received"] == sent,
                    timeout,
                )
                print(f"Received {sent}/{total} parameters", flush=True)
        measured("finish_command", uz.button, FINISH_BUTTON)
        result = measured(
            "finish_confirmation",
            wait_feedback,
            uz,
            lambda state: state["active"] == 0 and state["received"] == total,
            timeout,
        )
        elapsed = time.perf_counter() - started
        if timings is not None:
            timings.update(buckets)
            timings["other"] = elapsed - sum(buckets.values())
            timings["total"] = elapsed
        print(
            f"Uploaded {total} parameters in {elapsed:.3f} s.",
            flush=True,
        )
        return result
    except BaseException:
        uz.stop()
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=tuple(TARGETS))
    parser.add_argument(
        "directory",
        nargs="?",
        type=Path,
        help=(
            "directory containing layer CSV files "
            "(defaults to the bundled export for the target)"
        ),
    )
    parser.add_argument("--device", default="192.168.1.233:1000")
    parser.add_argument("--endpoint", default="127.0.0.1:19740")
    parser.add_argument("--command-interval", type=float, default=0.002)
    args = parser.parse_args()
    directory = args.directory or export_directory(args.target)
    parameters = read_parameters_from_csv(directory)
    info = network_info(args.target)

    from ultrazohm_cli import Acquisition, Client

    with Acquisition(device=args.device, endpoint=args.endpoint, repo=str(ROOT)):
        uz = Client(args.endpoint)
        try:
            uz_nn_update_weights(
                uz, parameters, info, command_interval=args.command_interval
            )
        finally:
            uz.close()


if __name__ == "__main__":
    try:
        main()
    except (
        OSError,
        ValueError,
        RuntimeError,
        OverflowError,
    ) as error:
        sys.exit(str(error))
    except KeyboardInterrupt:
        sys.exit(
            "Upload interrupted. A complete re-upload or firmware restart is required."
        )
