"""Train the PMSM RL current controller (DDPG or TD3) on the host, optionally watch live.

The actor runs on the R5 of the 4-machine bench firmware of this branch, against
uz_pmsm_swmodel (--plant swmodel) or the real DUT M2 with M1 as prime mover
(--plant real); see pmsm_bench.py for the procedure and the README for the safety
notes. The CLI and DataViewer must be built from this checkout. The launcher uses
the firmware that is running on the board; --flash builds and programs it first
through the CLI (Vitis/XSCT and JTAG). --no-viewer runs CLI-only. The launcher owns
one acquisition service; close other board clients first.
"""

import argparse
import importlib.util
import json
import math
import socket
import subprocess
import sys
import time
from contextlib import closing, contextmanager, nullcontext
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
# The PT1 demo actors (dqn, ddpg) are compiled into this branch's firmware but not wired
# to a button or control mode, so only the PMSM algorithms can be trained here.
ALGORITHMS = ("pmsm_ddpg", "pmsm_td3")
# Gaussian action noise relative to the full voltage range. 0.1 is 2.8 V rms per axis;
# the 0.3 that jax uses for TD3 trips the 5 A limit on exploration alone.
# Exploration noise. The real plant trips at a third of the noise the model takes: with 0.1
# the actor from the model tripped five times in a row at 600 rpm.
NOISE_SIGMA = {"swmodel": 0.1, "real": 0.03}
# Sweep mode: start and final sigma, falling geometrically over the episodes of the run.
SWEEP_NOISE_SIGMA = {"swmodel": (0.2, 0.05), "real": (0.06, 0.02)}
# Sweep mode from random weights: episodes with the P controller on the board before pass 1,
# and the growth of the reference range per pass (2 A is the full range from pass 1 on).
WARMUP_EPISODES = 3
# Episodes after which only the critic is trained. Off by default: on the simulator it moved the
# trips to the first episode with actor updates and did not reduce them (v17 runs).
CRITIC_ONLY_EPISODES = 0
EXPLORATION = ("gaussian", "melody")
# The melody's low octave drives more current than noise of the same sigma: 0.2 trips the model.
MELODY_SIGMA = {"swmodel": (0.08, 0.03), "real": (0.06, 0.02)}
REFERENCE_STEP_A = 0.5
REFERENCE_LIMIT_A = 2.0
# Host updates per training call: per round of short episodes, per sweep episode. The
# trainer runs fewer while the replay buffer holds fewer transitions than this.
# 10000 per sweep episode over-trained: the second pass on the model ended in a chattering
# actor that tripped; 1000 kept two passes over all speeds stable.
GRADIENT_STEPS = {"short": 3000, "sweep": 1000}
# Episodes with the melody are 5.12 times as long as the 10 s sweep episode.
MELODY_GRADIENT_STEPS = 5000
# Transitions per update. 256 in short mode from random weights diverged on the model (critic
# values far above zero, trips in 99 of 100 rounds): the first rounds run as many updates as
# there are transitions, so each one is drawn 256 times per round instead of 32.
BATCH_SIZE = {"short": 32, "sweep": 256}
MAX_SEED = 16_777_215  # sent to the R5 as float (RL-Seed)
# Mirrors pmsm_bench.SWEEP_SPEEDS_RPM (not imported: --help works without torch).
SWEEP_SPEEDS_RPM = tuple(float(speed) for speed in range(-900, 1000, 100))
MAX_SPEED_RPM = 1000.0  # below the 1100 rpm limit of the prime mover's speed reference


def parse_speeds(text):
    """--sweep-speeds: comma separated DUT speeds in rpm."""
    try:
        speeds = tuple(float(field) for field in text.split(","))
    except ValueError as error:
        raise argparse.ArgumentTypeError(f"not a comma separated list of speeds: {text}") from error
    if not speeds or not all(abs(speed) <= MAX_SPEED_RPM for speed in speeds):
        raise argparse.ArgumentTypeError(f"speeds must be within +/- {MAX_SPEED_RPM:.0f} rpm")
    return speeds


def wait_until(check, description, timeout=30):
    """Poll until a check returns a truthy value, or raise on timeout."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        result = check()
        if result:
            return result
        time.sleep(0.05)
    raise TimeoutError(f"Timed out waiting for {description}")


def require_free_endpoint(endpoint, wait=75.0):
    """Fail early if another process owns a requested local endpoint.

    After the DataViewer or service of the previous run has closed, its port stays blocked
    until the closed connections have expired, which takes up to 60 s on Linux (measured on
    the viewer port). The endpoint is therefore given `wait` seconds to become free.
    """
    host, port = endpoint.rsplit(":", 1)
    deadline = time.monotonic() + wait
    announced = False
    while True:
        with socket.socket() as probe:
            probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            try:
                probe.bind((host, int(port)))
                return
            except OSError as error:
                if time.monotonic() >= deadline:
                    raise RuntimeError(
                        f"Endpoint {endpoint} is busy; close its owner (the DataViewer or "
                        "service of a previous run) or choose another port"
                    ) from error
        if not announced:
            print(f"Endpoint {endpoint} is still in use; waiting up to {wait:.0f} s for the "
                  "previous run to close", flush=True)
            announced = True
        time.sleep(0.5)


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


def signal_name(name, prefix="JSO_pmsm_"):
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
        # The service can publish the handle shortly after the first samples; it only
        # labels the progress records, so a missing handle does not fail the run.
        handle = uz.status()["logging"]["fast"]["handle"]
        deadline = time.monotonic() + 2.0
        while handle is None and time.monotonic() < deadline:
            time.sleep(0.05)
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


def require_viewer(viewer_process, stage):
    """Abort if the user closed DataViewer; CLI-only runs have no process."""
    if viewer_process is not None and viewer_process.poll() is not None:
        raise RuntimeError(f"DataViewer closed before {stage}")


def run_training(args, uz, viewer=None, viewer_process=None):
    """Collect and learn, then evaluate the final uploaded network.

    viewer and viewer_process are None for CLI-only runs.
    """
    from pmsm_bench import run_pmsm_training

    run_pmsm_training(args, uz, viewer, viewer_process)


def require_checkpoint_for_plant(args):
    """Refuse to switch real inverters with a checkpoint that failed in its own evaluation."""
    if args.plant != "real" or args.checkpoint is None or args.force:
        return
    from pmsm_bench import checkpoint_problems

    problems = checkpoint_problems(args.checkpoint)
    if problems:
        raise SystemExit(
            "This checkpoint is not used on the real plant:\n- " + "\n- ".join(problems)
            + "\nTrain it further or evaluate it with --plant swmodel; --force overrides."
        )


def parse_args(argv=None):
    """Parse launcher options and validate them before touching hardware."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--algorithm",
        choices=ALGORITHMS,
        default="pmsm_ddpg",
        help="host learner for the R5 actor (default: pmsm_ddpg)",
    )
    parser.add_argument(
        "--plant",
        choices=("swmodel", "real"),
        default="swmodel",
        help="swmodel: uz_pmsm_swmodel on the R5, all inverters tristated. real: DUT M2 "
        "with M1 as speed-controlled prime mover; switches real inverters (default: swmodel)",
    )
    parser.add_argument(
        "--mode",
        choices=("short", "sweep"),
        default="short",
        help="short: rounds of up to 30 episodes of 100 ISRs at random speeds within "
        "+/- 500 rpm. sweep: one episode of 100 references of 0.1 s per speed of "
        "--sweep-speeds, in a new random order every pass (default: short)",
    )
    parser.add_argument("--rounds", type=int, default=20,
                        help="short mode: number of rounds (default: 20)")
    parser.add_argument(
        "--passes",
        type=int,
        default=1,
        help="sweep mode: full passes over the speeds; tripped episodes are repeated "
        "and do not count (default: 1)",
    )
    parser.add_argument(
        "--sweep-speeds",
        type=parse_speeds,
        default=SWEEP_SPEEDS_RPM,
        help="sweep mode: DUT speeds in rpm, comma separated, e.g. --sweep-speeds=-300,0,300 "
        "(default: -900..900 in steps of 100)",
    )
    parser.add_argument(
        "--speed-schedule",
        type=parse_speeds,
        help="sweep mode: DUT speeds in rpm of the episodes of a pass, in exactly this order "
        "in every pass; a speed may occur more than once, e.g. "
        "--speed-schedule=0,0,100,200,-100,-200,300,-300,500,-500. Replaces --sweep-speeds; "
        "the evaluation runs each of its speeds once",
    )
    parser.add_argument(
        "--checkpoint",
        type=Path,
        help="start from the run directory of a previous run of the same algorithm (actor, "
        "critics and its newest replay transitions). With --plant real the run must have "
        "finished its evaluation without a trip and without chatter",
    )
    parser.add_argument(
        "--evaluate-only",
        action="store_true",
        help="no training: upload the actor of --checkpoint or --actor-csv and run the "
        "evaluation of --mode (no exploration noise), then write evaluation.json",
    )
    parser.add_argument(
        "--actor-csv",
        type=Path,
        help="with --evaluate-only: directory with an externally trained 9-64-2 actor as "
        "layer CSVs in uz_nn order (layer1/layer2 or ac_layer1/ac_layer_out, _weights.csv "
        "and _bias.csv). It must have been trained with the normalization of "
        "pmsm_ddpg_config.h",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="use a --checkpoint with --plant real although its evaluation is missing, "
        "tripped or chattered",
    )
    parser.add_argument(
        "--gradient-steps",
        type=int,
        help="minibatches drawn and trained on after every episode (short mode: after every "
        "round), limited to the number of transitions in the replay buffer (default: 3000 "
        "in short mode, 1000 in sweep mode, 5000 in sweep mode with --exploration melody)",
    )
    parser.add_argument(
        "--batch-size",
        type=int,
        help=f"transitions per host update (default: {BATCH_SIZE['short']} in short mode, "
        f"{BATCH_SIZE['sweep']} in sweep mode)",
    )
    parser.add_argument("--replay-size", type=int,
                        help="replay buffer capacity in transitions, 84 bytes each (default: "
                        "sized to hold the whole training, at least 2000000)")
    parser.add_argument(
        "--noise-sigma",
        type=float,
        help="Gaussian action-noise sigma in (0, 1]; in sweep mode the sigma at the start "
        f"(default: short mode {NOISE_SIGMA['swmodel']} on the model, {NOISE_SIGMA['real']} "
        f"on the real plant; sweep mode {SWEEP_NOISE_SIGMA['swmodel'][0]} and "
        f"{SWEEP_NOISE_SIGMA['real'][0]})",
    )
    parser.add_argument(
        "--noise-final",
        type=float,
        help="sweep mode: sigma of the last training episode; the noise falls geometrically "
        f"from --noise-sigma (default: {SWEEP_NOISE_SIGMA['swmodel'][1]} on the model, "
        f"{SWEEP_NOISE_SIGMA['real'][1]} on the real plant; with a given --noise-sigma: "
        "that value, i.e. constant noise)",
    )
    parser.add_argument(
        "--exploration",
        choices=EXPLORATION,
        default="gaussian",
        help="exploration signal of training episodes. gaussian: independent noise on both "
        "axes in every step. melody: a voltage vector of the amplitude sigma that rotates "
        "with the notes of Jingle Bells; every warm-up and training episode is then as long "
        "as the song (51.2 s instead of 10 s; warm-up in the low, middle and high octave in "
        "turn, training in the middle one) "
        "(default: gaussian)",
    )
    parser.add_argument(
        "--melody-octave",
        choices=("low", "middle", "high"),
        default="middle",
        help="octave of the melody in training episodes: low G2..A3 (98..220 Hz), middle "
        "G3..A4 (196..440 Hz), high G4..A5 (392..880 Hz). Higher notes drive less current "
        "at the same sigma. Warm-up episodes take the three in turn (default: middle)",
    )
    parser.add_argument(
        "--warmup-episodes",
        type=int,
        help="sweep mode: completed episodes before pass 1 in which the board runs the "
        "--warmup-controller instead of the actor "
        f"(default: {WARMUP_EPISODES}, with --checkpoint 0)",
    )
    parser.add_argument(
        "--warmup-controller",
        choices=("zero", "p"),
        default="zero",
        help="network on the board during the warm-up. zero: all weights zero, the board "
        "applies the exploration signal alone, at standstill (zero voltage short-circuits a "
        "turning machine). p: P current controller with the exploration signal on top, at "
        "random speeds of --sweep-speeds (default: zero)",
    )
    parser.add_argument(
        "--actor-learning-rate",
        type=float,
        default=1e-4,
        help="Adam learning rate of the actor; the critic keeps 1e-3 (default: 1e-4)",
    )
    parser.add_argument(
        "--actor-output-zero",
        action="store_true",
        help="without --checkpoint: the output layer of the actor starts at zero, so the "
        "first actor commands 0 V for every input instead of the offset of a random "
        "initialization (often several volts, enough for a trip at standstill). The hidden "
        "layer stays random, so the actor trains normally",
    )
    parser.add_argument(
        "--critic-only-episodes",
        type=int,
        help="sweep mode: after this many first episodes of the run (warm-up included, tripped "
        "or not) the host trains only the critic; the actor keeps its starting weights until "
        f"then (default: {CRITIC_ONLY_EPISODES})",
    )
    parser.add_argument(
        "--trips-per-update",
        type=int,
        default=1,
        help="sweep mode: a tripped episode is repeated with the same actor, and the host "
        "trains only after a completed episode or after this many trips in a row "
        "(default: 1, train after every trip)",
    )
    parser.add_argument(
        "--reference-step",
        type=float,
        help="sweep mode: pass n draws its references in +/- n times this value in A, at "
        f"most +/- {REFERENCE_LIMIT_A:g} A; the warm-up uses the range of pass 1 (default: "
        f"{REFERENCE_STEP_A}, with --checkpoint {REFERENCE_LIMIT_A:g}, the full range)",
    )
    parser.add_argument(
        "--overcurrent-penalty",
        type=float,
        default=-30.0,
        help="reward added to the terminal transition of a tripped episode, <= 0. Weaker "
        "than about -28 pays the agent for tripping (default: -30)",
    )
    parser.add_argument(
        "--reward",
        choices=("l1", "sigmoid"),
        default="l1",
        help="l1: minus the sum of the normalized current errors. sigmoid: per axis the "
        "logistic function of the error scaled with --reward-bad, 0.95 at zero error and "
        "0.05 at --reward-bad (r_sigma of the thesis, eq. 5.20). A --checkpoint must have "
        "been trained with the same reward (default: l1)",
    )
    parser.add_argument(
        "--free-shaft",
        action="store_true",
        help="sweep mode on the real plant: training and warm-up episodes run without prime "
        "mover. M1 brings the shaft to standstill and is then disabled (tristated) for the "
        "episode, so the torque of the DUT sets the speed. The firmware mirrors a q "
        "reference that accelerates the shaft above 1000 rpm and ends the episode at "
        "1300 rpm (no trip, no penalty). The speeds of --sweep-speeds or --speed-schedule "
        "then only set the number of episodes per pass and the speeds of the evaluation, "
        "which always runs with the prime mover",
    )
    parser.add_argument(
        "--integrator-gain",
        type=float,
        default=1.0,
        help="gain of the integrated-error observations 1 and 3 on the board (send field "
        "RL-Int-Gain): observation = gain x sum of the normalized error over the control "
        "steps. 1: the plain sum, as in the IEMDC firmware and training models. 1e-4: the "
        "time integral, 1 after one second of rated-current error (lambda_i = 1/f_c of the "
        "thesis). 0: no integrated error. A --checkpoint or --actor-csv must have been "
        "trained with the same gain (default: 1)",
    )
    parser.add_argument(
        "--reward-bad",
        type=float,
        default=0.1,
        help="sigmoid reward: error relative to the rated current of 8 A that counts as bad "
        "(b_bad; default: 0.1, i.e. 0.8 A)",
    )
    parser.add_argument(
        "--max-failed-episodes",
        type=int,
        default=0,
        help="end the run after this many tripped episodes in a row; 0 is no limit "
        "(default: 0)",
    )
    parser.add_argument(
        "--manual-arm",
        action="store_true",
        help="the trainer does not select the control mode or enable anything: it waits "
        "until you have armed the bench in the DataViewer (rl_real or rl_swmodel in idle, "
        "Enable System, m1_enable and m2_enable on the real plant, Enable Control), also "
        "after every trip. Enable Control is the click that starts the training",
    )
    parser.add_argument("--device", default="192.168.1.233:1000")
    parser.add_argument("--endpoint", default="127.0.0.1:19740")
    parser.add_argument("--viewer-endpoint", default="127.0.0.1:19741")
    parser.add_argument(
        "--flash",
        action="store_true",
        help="build the firmware and program the board through the CLI (Vitis/XSCT and "
        "JTAG) before training (default: use the firmware running on the board)",
    )
    parser.add_argument(
        "--xsct", help="Vitis XSCT executable for --flash; otherwise CLI preferences/PATH"
    )
    parser.add_argument(
        "--output",
        type=Path,
        help="new run directory (default: artifacts/pmsm-live-ALGORITHM-PLANT-TIMESTAMP)",
    )
    parser.add_argument("--seed", type=int, default=1,
                        help=f"host and R5 random seed, 1..{MAX_SEED} (default: 1)")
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
    args = parser.parse_args(argv)
    if args.gradient_steps is None:
        melody = args.mode == "sweep" and args.exploration == "melody"
        args.gradient_steps = MELODY_GRADIENT_STEPS if melody else GRADIENT_STEPS[args.mode]
    if args.batch_size is None:
        args.batch_size = BATCH_SIZE[args.mode]
    sweep = args.mode == "sweep"
    sweep_sigma = (MELODY_SIGMA if args.exploration == "melody" else SWEEP_NOISE_SIGMA)[args.plant]
    if args.noise_final is None:
        # A given start value alone keeps its old meaning: constant noise.
        args.noise_final = sweep_sigma[1] if sweep and args.noise_sigma is None else args.noise_sigma
    if args.noise_sigma is None:
        args.noise_sigma = sweep_sigma[0] if sweep else NOISE_SIGMA[args.plant]
    if args.noise_final is None:
        args.noise_final = args.noise_sigma
    if args.warmup_episodes is None:
        args.warmup_episodes = WARMUP_EPISODES if sweep and args.checkpoint is None else 0
    if args.reference_step is None:
        args.reference_step = (REFERENCE_STEP_A if sweep and args.checkpoint is None
                               else REFERENCE_LIMIT_A)
    if not sweep and (args.warmup_episodes or args.noise_final != args.noise_sigma
                      or args.exploration != "gaussian"
                      or args.reference_step != REFERENCE_LIMIT_A):
        parser.error("--warmup-episodes, --noise-final, --exploration and --reference-step need --mode sweep")
    if not 0 < args.actor_learning_rate <= 1e-2:
        parser.error("--actor-learning-rate must be in (0, 0.01]")
    if args.actor_output_zero and (args.checkpoint is not None or args.actor_csv is not None):
        parser.error("--actor-output-zero starts a new actor: not with --checkpoint or --actor-csv")
    if args.critic_only_episodes is None:
        args.critic_only_episodes = CRITIC_ONLY_EPISODES if sweep and args.checkpoint is None else 0
    if args.critic_only_episodes < 0 or (args.critic_only_episodes and not sweep):
        parser.error("--critic-only-episodes must be 0 or positive and needs --mode sweep")
    if args.trips_per_update < 1:
        parser.error("--trips-per-update must be positive")
    if args.warmup_episodes < 0:
        parser.error("--warmup-episodes must be 0 or positive")
    if not 0 < args.reference_step <= REFERENCE_LIMIT_A:
        parser.error(f"--reference-step must be in (0, {REFERENCE_LIMIT_A:g}]")
    if args.speed_schedule is not None:
        if not sweep:
            parser.error("--speed-schedule needs --mode sweep")
        args.sweep_speeds = tuple(sorted(set(args.speed_schedule)))
    if min(args.rounds, args.passes, args.gradient_steps, args.batch_size,
           1 if args.replay_size is None else args.replay_size) < 1:
        parser.error("rounds, passes, gradient-steps, batch-size and replay-size must be positive")
    if args.max_failed_episodes < 0:
        parser.error("--max-failed-episodes must be 0 (no limit) or positive")
    if not 1 <= args.seed <= MAX_SEED:
        parser.error(f"--seed must be in 1..{MAX_SEED}")
    if args.manual_arm and args.no_viewer:
        parser.error("--manual-arm needs the DataViewer for the manual steps; omit --no-viewer")
    if not args.no_viewer and args.endpoint == args.viewer_endpoint:
        parser.error("acquisition and viewer endpoints must differ")
    if args.xsct and not args.flash:
        parser.error("--xsct is only used with --flash")
    if not (0 < args.noise_sigma <= 1 and 0 < args.noise_final <= 1):
        parser.error("--noise-sigma and --noise-final must be in (0, 1]")
    if not (math.isfinite(args.overcurrent_penalty) and args.overcurrent_penalty <= 0):
        parser.error("--overcurrent-penalty must be finite and <= 0")
    if args.checkpoint is not None and not args.checkpoint.is_dir():
        parser.error(f"--checkpoint {args.checkpoint} is not a run directory")
    if not 0 < args.reward_bad <= 1:
        parser.error("--reward-bad must be in (0, 1]")
    if args.free_shaft and (args.mode != "sweep" or args.plant != "real"):
        parser.error("--free-shaft needs --mode sweep and --plant real: the software model "
                     "on the board has an imposed speed")
    if args.free_shaft and args.manual_arm:
        parser.error("--free-shaft enables and disables M1 itself; it cannot be used with "
                     "--manual-arm")
    if not 0 <= args.integrator_gain <= 1:
        parser.error("--integrator-gain must be in [0, 1]")
    if args.checkpoint is not None:
        # The networks of the checkpoint belong to the observation scaling they were trained with.
        settings = args.checkpoint / "settings.json"
        trained = json.loads(settings.read_text()) if settings.is_file() else {}
        before = trained.get("integrator_gain", 1.0)
        if before != args.integrator_gain:
            parser.error(f"--checkpoint was trained with --integrator-gain {before:g}; it "
                         f"cannot be used with {args.integrator_gain:g}")
    if args.checkpoint is not None and not args.evaluate_only:
        # Critics and replay rewards of the checkpoint belong to its reward function.
        settings = args.checkpoint / "settings.json"
        trained = json.loads(settings.read_text()) if settings.is_file() else {}
        before = (trained.get("reward", "l1"), trained.get("reward_bad", 0.1))
        now = (args.reward, args.reward_bad)
        if before[0] != now[0] or (now[0] == "sigmoid" and before[1] != now[1]):
            parser.error(f"--checkpoint was trained with reward {before[0]} "
                         f"(bad {before[1]}); it cannot be continued with {now[0]} (bad {now[1]})")
    if args.actor_csv is not None and not args.actor_csv.is_dir():
        parser.error(f"--actor-csv {args.actor_csv} is not a directory")
    if args.actor_csv is not None and (args.checkpoint is not None or not args.evaluate_only):
        parser.error("--actor-csv has no critics: use it with --evaluate-only and without "
                     "--checkpoint")
    if args.evaluate_only and args.checkpoint is None and args.actor_csv is None:
        parser.error("--evaluate-only needs --checkpoint or --actor-csv")
    if args.output is None:
        stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ")
        args.output = ROOT / "artifacts" / f"pmsm-live-{args.algorithm}-{args.plant}-{stamp}"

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
            "Install this checkout's CLI and DataViewer and the learner requirements\n"
            "into the environment that runs this script; applications/pt1/README.md\n"
            "has the commands for this branch.\n"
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
                "Reinstall this checkout's CLI and DataViewer (applications/pt1/README.md),\n"
                "or run without the viewer: add --no-viewer."
            )
        viewer_parser().parse_args(viewer_args)

    require_checkpoint_for_plant(args)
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
                "name": "pmsm-training-live",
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
    if args.flash:
        # Flash owns the first board connection.
        acquisition["xsct"] = args.xsct
    else:
        # Connect directly to the firmware already running on the board.
        acquisition["device"] = args.device
    # Acquisition stops the device and finalizes recordings on every exit,
    # including failed startup or training.
    with Acquisition(**acquisition), closing(Client(args.endpoint)) as uz:
        if args.flash:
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
