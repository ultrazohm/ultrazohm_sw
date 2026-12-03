"""Build/program UltraZohm, train PT1 DQN/DDPG or PMSM DDPG on the host, optionally watch live.

Run in the checkout's development environment (CLI and DataViewer must match
this checkout). By default the board is flashed through Vitis/XSCT and JTAG and
DataViewer shows each round. --no-flash uses already deployed firmware;
--no-viewer runs CLI-only. The launcher owns one acquisition service; close
other board clients first.
"""

import argparse
import copy
import importlib.util
import json
import math
import random
import socket
import subprocess
import sys
import time
from collections import deque
from contextlib import closing, contextmanager, nullcontext
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ALGORITHMS = ("dqn", "ddpg", "pmsm_ddpg", "pmsm_td3")
# Algorithms with constant Gaussian action noise (--noise-sigma) and its default.
NOISE_ALGORITHMS = {"ddpg": 0.1, "pmsm_ddpg": 0.1, "pmsm_td3": 0.3}


def wait_until(check, description, timeout=30):
    """Poll until a check returns a truthy value, or raise on timeout."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        result = check()
        if result:
            return result
        time.sleep(0.05)
    raise TimeoutError(f"Timed out waiting for {description}")


def require_free_endpoint(endpoint):
    """Fail early if another process owns a requested local endpoint."""
    host, port = endpoint.rsplit(":", 1)
    with socket.socket() as probe:
        try:
            probe.bind((host, int(port)))
        except OSError as error:
            raise RuntimeError(
                f"Endpoint {endpoint} is busy; close its owner or choose another port"
            ) from error


def wait_for_viewer(factory, endpoint, process, log_path, timeout=60):
    """Probe read-only status with fresh credentials until the GUI is ready."""
    last_error = None

    def ready():
        nonlocal last_error
        if process.poll() is not None:
            raise RuntimeError(f"DataViewer exited; see {log_path}")
        # Client caches discovered credentials, including a missing token. Never
        # reuse a client that probed before the GUI published its credentials.
        with factory(endpoint, timeout=1) as probe:
            try:
                probe.status()
                return True
            except (OSError, EOFError) as error:
                last_error = error
            except RuntimeError as error:
                if getattr(error, "code", None) != "unauthorized":
                    raise
                last_error = error
        return False

    try:
        wait_until(ready, "DataViewer startup", timeout)
    except TimeoutError as error:
        raise TimeoutError(
            f"DataViewer startup failed at {endpoint}; last error: {last_error!r}. "
            f"See {log_path}"
        ) from error


def signal_name(name, prefix="JSO_pt1_"):
    """JavaScope name of a learner channel or upload feedback signal."""
    return f"JSO_{name}" if name.startswith("nn_update_") else f"{prefix}{name}"


def configure_viewer(viewer, learner):
    """Configure the live plots once, without altering them between rounds."""
    viewer.live_follow(True)
    view = viewer.live_view()
    plots = learner.plots
    required = {signal_name(name, learner.prefix) for names in plots for name in names}

    def ready():
        runs = viewer.list_runs(view=view)
        return next((r for r in runs if required <= set(r["signals"])), None)

    run = wait_until(ready, "live training channels")["handle"]
    viewer.set_grid(3, 2, view=view)
    for plot, names in enumerate(plots, 1):
        viewer.clear_plot(plot, view=view)
        for name in names:
            viewer.add_signal(plot, run, signal_name(name, learner.prefix), view=view)
    viewer.live_time_depth(15.0)
    viewer.live_follow(True)


def completed_recording(client):
    """Return finalized recording metadata, propagating recording failures."""
    state = client.status()["logging"]["fast"]
    if state["phase"] == "failed":
        raise RuntimeError(f"Recording failed: {state}")
    return state if state["phase"] == "complete" else None


@contextmanager
def continuous_recording(uz, output):
    """Keep one native recording open for uploads, training and evaluation."""
    uz.start_logging()
    try:
        number = max(r["recording"] for r in uz.recordings() if r["stream"] == "fast")

        def ready():
            try:
                info = uz.data_info(recording=number)
            except RuntimeError as error:
                if str(error) != "recording is initializing":
                    raise
                return None
            return info if info["stop"] is not None else None

        wait_until(ready, "continuous recording startup")
        handle = uz.status()["logging"]["fast"]["handle"]
        recording = {"number": number, "handle": handle}
        (output / "recording.json").write_text(json.dumps(recording, indent=2) + "\n")
        yield recording
    finally:
        try:
            uz.stop()
        finally:
            uz.stop_logging()
            wait_until(lambda: completed_recording(uz), "recording finalization", 60)


def collect_replay(uz, recording, learner, evaluation=False):
    """Read only the next batch from the continuously growing recording."""
    import polars as pl

    batch = learner.batch_size(evaluation)
    number = recording["number"]
    start = position = uz.data_info(recording=number)["stop"]
    frames = []
    samples = 0
    deadline = time.monotonic() + 10.0
    try:
        learner.start(uz, evaluation)
        while time.monotonic() < deadline:
            status = uz.status()
            if not status["state"]["connected"]:
                raise RuntimeError("Device disconnected during replay")
            if status["logging"]["fast"]["phase"] != "recording":
                raise RuntimeError(
                    f"Continuous recording interrupted: {status['logging']['fast']}"
                )
            stop = min(uz.data_info(recording=number)["stop"], position + 10000)
            if stop > position:
                data = uz.read_range(position, stop, recording=number)
                if data.height != stop - position:
                    raise ValueError("Incomplete recording range during replay")
                position = stop
                active = learner.active(data)
                frames.append(active)
                samples += active.height
                if samples >= batch:
                    data = learner.finish(pl.concat(frames))
                    return data, {
                        "recording": recording["handle"],
                        "start": start,
                        "stop": position,
                    }
            time.sleep(0.02)
        raise TimeoutError(f"Replay captured {samples}/{batch} samples")
    finally:
        uz.stop()


def evaluate_final(uz, output, recording, learner):
    """Evaluate uploaded weights without updating the network or replay buffer."""
    uz.stop()
    uz.set_variable(learner.exploration_variable, 0.0)
    time.sleep(0.1)
    print(
        f"Evaluating final {learner.name.upper()} network: "
        f"{learner.batch_size(True)} ISRs, no exploration, no learning",
        flush=True,
    )
    data, segment = collect_replay(uz, recording, learner, evaluation=True)
    # summarize requires an intact batch with zero exploration.
    report = learner.summarize(data)
    summary = {
        "algorithm": learner.name,
        learner.exploration_channel: 0.0,
        "transitions": learner.active(data).height,
        **segment,
        **report,
    }
    (output / "evaluation.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(f"Evaluation: {json.dumps(summary)}", flush=True)
    return summary


def upload_network(uz, network, info):
    """Upload weights without changing live channels or interrupting logging."""
    from pt1_learner import parameters
    from update_parameters_prototype import uz_nn_update_weights

    uz_nn_update_weights(
        uz, parameters(network), info, command_interval=0.0002, assign_feedback=False
    )


def require_viewer(viewer_process, stage):
    """Abort if the user closed DataViewer; CLI-only runs have no process."""
    if viewer_process is not None and viewer_process.poll() is not None:
        raise RuntimeError(f"DataViewer closed before {stage}")


def run_training(args, uz, viewer=None, viewer_process=None):
    """Collect and learn in rounds, then evaluate the final uploaded network.

    viewer and viewer_process are None for CLI-only runs.
    """
    import numpy as np
    import torch
    from learners import LEARNERS
    from pt1_learner import layer_shapes, parameters
    from update_parameters_prototype import FEEDBACK, feedback_slots, network_info

    torch.set_num_threads(1)
    torch.manual_seed(args.seed)
    learner = LEARNERS[args.algorithm](args)
    info = network_info(learner.upload_target)
    if layer_shapes(learner.policy) != [
        (x["inputs"], x["neurons"]) for x in info["layers"]
    ]:
        raise ValueError(
            f"Host {learner.name.upper()} network differs from the compiled export"
        )
    rng = random.Random(args.seed)
    replay = deque(maxlen=100_000)

    slots = feedback_slots()
    if len(learner.channels) >= slots.start:
        raise ValueError(f"{len(learner.channels)} channels do not fit before the upload "
                         f"feedback slots {slots.start}..{slots.stop - 1}")
    uz.stop()
    # Training channels use slots 1..N, upload feedback the last five slots.
    for slot, name in enumerate(learner.channels, 1):
        uz.set_observable(f"{learner.prefix}{name}", slot)
    for slot, name in zip(slots, FEEDBACK, strict=True):
        uz.set_observable(f"JSO_nn_update_{name}", slot)
    time.sleep(0.1)
    if viewer is not None:
        configure_viewer(viewer, learner)
    with continuous_recording(uz, args.output) as recording:
        for iteration in range(args.rounds):
            require_viewer(viewer_process, "training finished")
            exploration = learner.exploration(iteration, args.rounds)
            print(f"Round {iteration + 1}/{args.rounds}: uploading weights", flush=True)
            upload_network(uz, learner.policy, info)
            uz.set_variable(learner.exploration_variable, exploration)
            time.sleep(0.1)
            data, segment = collect_replay(uz, recording, learner)
            replay.extend(learner.transitions(data, exploration))
            losses = learner.update(replay, rng, args.gradient_steps)
            learner.save(args.output)
            metrics = {
                "round": iteration + 1,
                learner.exploration_channel: exploration,
                **losses,
                "reward": learner.batch_return(data),
                **learner.batch_metrics(data),
                "transitions": len(replay),
                **segment,
            }
            with (args.output / "progress.jsonl").open("a", encoding="utf-8") as log:
                log.write(json.dumps(metrics) + "\n")
            print(json.dumps(metrics), flush=True)

        export = args.output / "export"
        export.mkdir()
        for number, layer in enumerate(parameters(learner.policy), 1):
            for kind, values in layer.items():
                np.savetxt(
                    export / f"layer{number}_{kind}.csv", [values], delimiter=","
                )
        require_viewer(viewer_process, "the final upload")
        upload_network(uz, learner.policy, info)
        evaluate_final(uz, args.output, recording, learner)
        print(
            f"Training and evaluation complete; controller stopped. Results: {args.output}",
            flush=True,
        )


def parse_args(argv=None):
    """Parse launcher options and validate them before touching hardware."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--algorithm",
        choices=ALGORITHMS,
        default="dqn",
        help="R5 actor to train (default: dqn)",
    )
    parser.add_argument(
        "--noise-sigma",
        type=float,
        help="DDPG/PMSM DDPG/PMSM TD3 Gaussian action-noise sigma in (0, 1] "
        "(default: 0.1, PMSM TD3 0.3)",
    )
    parser.add_argument(
        "--overcurrent-termination",
        action="store_true",
        help="PMSM: end a training episode when |i_dq| exceeds the machine's maximum "
        "current (terminal transition with penalty); evaluation is unaffected",
    )
    parser.add_argument(
        "--overcurrent-penalty",
        type=float,
        help="reward added to the terminal overcurrent transition, <= 0 "
        "(default: -1; requires --overcurrent-termination)",
    )
    parser.add_argument("--device", default="192.168.1.233:1000")
    parser.add_argument("--endpoint", default="127.0.0.1:19740")
    parser.add_argument("--viewer-endpoint", default="127.0.0.1:19741")
    parser.add_argument(
        "--xsct", help="Vitis XSCT executable; otherwise CLI preferences/PATH"
    )
    parser.add_argument(
        "--output",
        type=Path,
        help="new run directory (default: artifacts/pt1-live-ALGORITHM-TIMESTAMP)",
    )
    parser.add_argument("--rounds", type=int, default=20)
    parser.add_argument("--gradient-steps", type=int, default=3000)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument(
        "--exit-after-training",
        action="store_true",
        help="close viewer/service after training",
    )
    parser.add_argument(
        "--no-viewer",
        action="store_true",
        help="CLI-only: do not start DataViewer; exit after training",
    )
    parser.add_argument(
        "--no-flash",
        action="store_true",
        help="use the firmware already running on the board instead of flashing",
    )
    args = parser.parse_args(argv)
    if args.rounds < 1 or args.gradient_steps < 1:
        parser.error("rounds and gradient-steps must be positive")
    if not args.no_viewer and args.endpoint == args.viewer_endpoint:
        parser.error("acquisition and viewer endpoints must differ")
    if args.no_flash and args.xsct:
        parser.error("--xsct is only used for flashing; omit it with --no-flash")
    if args.algorithm in NOISE_ALGORITHMS:
        if args.noise_sigma is None:
            args.noise_sigma = NOISE_ALGORITHMS[args.algorithm]
        if not 0 < args.noise_sigma <= 1:
            parser.error("--noise-sigma must be in (0, 1]")
    elif args.noise_sigma is not None:
        parser.error("--noise-sigma applies only to --algorithm "
                     + ", ".join(NOISE_ALGORITHMS))
    if args.overcurrent_termination and not args.algorithm.startswith("pmsm_"):
        parser.error("--overcurrent-termination applies only to the PMSM algorithms")
    if args.overcurrent_penalty is None:
        args.overcurrent_penalty = -1.0
    elif not args.overcurrent_termination:
        parser.error("--overcurrent-penalty requires --overcurrent-termination")
    elif not (math.isfinite(args.overcurrent_penalty) and args.overcurrent_penalty <= 0):
        parser.error("--overcurrent-penalty must be finite and <= 0")
    if args.output is None:
        stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ")
        args.output = ROOT / "artifacts" / f"pt1-live-{args.algorithm}-{stamp}"

    return args


def viewer_supports_live(parser):
    """True if the DataViewer CLI has `gui --live` (not just the `--live-repo` prefix)."""
    for action in parser._actions:
        if isinstance(action, argparse._SubParsersAction) and "gui" in action.choices:
            gui = action.choices["gui"]
            return any("--live" in option.option_strings for option in gui._actions)
    return False


def check_dependencies(viewer=True):
    """Keep --help usable without optional training and GUI dependencies."""

    required = ["ultrazohm_cli", "torch", "numpy", "polars"]
    if viewer:
        required.append("ultrazohm_dataviewer")
    missing = [name for name in required if importlib.util.find_spec(name) is None]
    if missing:
        raise SystemExit(
            f"Missing packages in {sys.executable}: {', '.join(missing)}\n"
            "Build and enter the checkout development environment:\n"
            "  ./uz_developer build linux_wheels\n"
            "  ./uz_developer shell\n"
            '  uv pip install --python "$(command -v python)" -r applications/pt1/requirements.txt\n'
            "Then run this script again. The development shell uses a separate\n"
            "cached environment by default, not the repository .venv.\n"
        )

    # Fail before programming if learner dependencies are missing.
    import learners  # noqa: F401


def attach_viewer(viewer, endpoint):
    """Wait for repository preparation before attaching to acquisition."""
    from ultrazohm_dataviewer import ViewerError

    def attach():
        try:
            return viewer.live_attach(endpoint)
        except ViewerError as error:
            # Only this pre-dispatch rejection is safe to retry.
            if "root directory preparation" not in str(error):
                raise
            return None

    wait_until(attach, "viewer repository preparation", 60)


@contextmanager
def open_viewer(args, viewer_args):
    """Own the viewer process and connection, including startup-failure cleanup."""
    from ultrazohm_dataviewer import Client

    log_path = args.output / "dataviewer.log"
    with log_path.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(
            [sys.executable, "-u", "-m", "ultrazohm_dataviewer", *viewer_args],
            cwd=ROOT,
            stdout=log,
            stderr=subprocess.STDOUT,
        )
        try:
            wait_for_viewer(Client, args.viewer_endpoint, process, log_path)
            with Client(args.viewer_endpoint, timeout=30) as viewer:
                attach_viewer(viewer, args.endpoint)
                yield viewer, process
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


def main(argv=None):
    """Prepare the run, program the board, and manage the training session."""
    args = parse_args(argv)
    use_viewer = not args.no_viewer
    check_dependencies(viewer=use_viewer)

    from ultrazohm_cli import Acquisition, Client

    viewer_args = [
        "--endpoint",
        args.viewer_endpoint,
        "gui",
        "--live",
        "--live-repo",
        str(ROOT),
    ]
    if use_viewer:
        from ultrazohm_dataviewer.cli import parser as viewer_parser

        # Reject an older installed viewer before building/programming the board.
        if not viewer_supports_live(viewer_parser()):
            raise SystemExit(
                "The installed DataViewer predates `gui --live` (needed for live "
                "training plots).\n"
                "Rebuild this checkout's CLI and DataViewer, then re-enter the shell:\n"
                "  ./uz_developer build linux_wheels\n"
                "  ./uz_developer shell\n"
                "Or run without the viewer: add --no-viewer."
            )
        viewer_parser().parse_args(viewer_args)

    require_free_endpoint(args.endpoint)
    if use_viewer:
        require_free_endpoint(args.viewer_endpoint)
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=False)
    (args.output / "settings.json").write_text(
        json.dumps(vars(args), default=str, indent=2)
    )
    profile = args.output / "profile.json"
    profile.write_text(
        json.dumps(
            {
                "schema_version": 1,
                "name": "pt1-training-live",
                "sample_period_us": 100,
                "initial_channels": {},
            }
        )
    )
    acquisition = {
        "repo": str(ROOT),
        "endpoint": args.endpoint,
        "profile": str(profile),
        "output": str(args.output / "acquisition"),
    }
    if args.no_flash:
        # Connect directly to the firmware already running on the board.
        acquisition["device"] = args.device
    else:
        # Flash owns the first board connection.
        acquisition["xsct"] = args.xsct
    # Acquisition stops the device and finalizes recordings on every exit,
    # including failed startup or training.
    with Acquisition(**acquisition), closing(Client(args.endpoint)) as uz:
        if not args.no_flash:
            print("Building and programming UltraZohm through CLI flash…", flush=True)
            subprocess.run(
                [
                    sys.executable,
                    "-m",
                    "ultrazohm_cli",
                    "--endpoint",
                    args.endpoint,
                    "flash",
                    "--device",
                    args.device,
                ],
                check=True,
                cwd=ROOT,
            )
        session = (
            open_viewer(args, viewer_args) if use_viewer else nullcontext((None, None))
        )
        with session as (viewer, process):
            run_training(args, uz, viewer, process)
            if process is not None and not args.exit_after_training:
                print(
                    "Close DataViewer or press Ctrl-C here to stop the service.",
                    flush=True,
                )
                while process.poll() is None:
                    time.sleep(0.2)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print(
            "Interrupted; acquisition cleanup requested device Stop.", file=sys.stderr
        )
        sys.exit(130)
