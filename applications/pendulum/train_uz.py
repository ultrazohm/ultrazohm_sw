#!/usr/bin/env python3
"""DDPG swing-up on the real pendulum bench: training on the host, episodes on the UltraZohm.

Modes (each episode starts at x = 0 with the pendulum hanging at rest; the firmware's catch
controller resets the bench between episodes, CONTRACT.md section 5):

    train_uz.py deploy   --checkpoint applications/pendulum/checkpoints/sim_v1   # transfer, no learning
    train_uz.py finetune --checkpoint applications/pendulum/checkpoints/sim_v1   # continue on the bench
    train_uz.py scratch                                                          # fresh agent on the bench

Common options: --device IP:PORT, --flash, --viewer (DataViewer live plots), --fake (simulated firmware
and plant, in-process and as fast as possible, for dry runs and tests), --fake-live (the same emulation in
real time behind the real JavaScope / block-transfer protocols and ultrazohm_cli, with MuJoCo in the browser;
works with --viewer). Checkpoints use the format of the simulation trainer
(pendulum.ddpg.save_checkpoint), so sim and bench checkpoints are interchangeable.

Loop of the trainer (async, as applications/pt1 on feature/uz_m4inverter_4machines_rl):
after episode k ends, the update thread of episode k-1 is joined, episode k goes into the replay
buffer, the actor (trained through k-1) is uploaded, episode k+1 starts and the update thread
trains on the buffer including episode k while it runs. The actor on the board lags one episode.
"""

from __future__ import annotations

import argparse
import contextlib
import json
import math
import sys
import threading
import time
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from applications.pendulum.pendulum import ddpg
from applications.pendulum.pendulum import params as params_module
from applications.pendulum.pendulum import uz_bench as ub

APP_DIR = Path(__file__).resolve().parent
RUNS = APP_DIR / "runs"
ROOT = APP_DIR.parents[1]


# --------------------------------------------------------------------------------------------
# helpers
# --------------------------------------------------------------------------------------------


def actor_layers(agent):
    """Firmware layout [(W[in, out], b)]; export.actor_layers when available."""
    try:
        from applications.pendulum.pendulum import export

        return [(np.asarray(w, np.float32), np.asarray(b, np.float32)) for w, b in export.actor_layers(agent)]
    except (ImportError, AttributeError):
        return agent.actor_layers_np()


def checkpoint_file(path):
    path = Path(path)
    return path / "agent" if path.is_dir() else path


def load_agent(path, P, log=print):
    agent = ddpg.load_checkpoint(checkpoint_file(path), P)
    meta_path = checkpoint_file(path).with_suffix(".json")
    meta = json.loads(meta_path.read_text()) if meta_path.exists() else {}
    if meta.get("params_hash") not in (None, params_module.params_hash(P)):
        log(f"warning: {path} was trained with a different pendulum_params.json "
            f"(hash {meta.get('params_hash')} vs {params_module.params_hash(P)})")
    return agent


def sigma_at(episode, args):
    """Geometric decay from --noise-sigma to --noise-final over --episodes."""
    if args.episodes <= 1 or args.noise_sigma <= 0:
        return args.noise_sigma
    if args.noise_final <= 0:
        return args.noise_sigma * (1 - episode / (args.episodes - 1))
    ratio = args.noise_final / args.noise_sigma
    return float(args.noise_sigma * ratio ** (min(episode, args.episodes - 1) / (args.episodes - 1)))


def jsonable(value):
    if isinstance(value, dict):
        return {k: jsonable(v) for k, v in value.items()}
    if isinstance(value, (list, tuple)):
        return [jsonable(v) for v in value]
    if isinstance(value, (np.floating, np.integer)):
        return value.item()
    if hasattr(value, "shape") and getattr(value, "shape", None) == ():
        return float(value)
    if isinstance(value, Path):
        return str(value)
    return value


class Progress:
    def __init__(self, path):
        self.path = Path(path)
        self.path.parent.mkdir(parents=True, exist_ok=True)

    def write(self, **record):
        record.setdefault("time", time.time())
        with self.path.open("a", encoding="utf-8") as handle:
            handle.write(json.dumps(jsonable(record)) + "\n")


def exploration_code(args, bench, log=print):
    """RL-Explore value; uploads the song for --exploration song --song FILE / --song-bin FILE."""
    if args.exploration == "gaussian":
        return ub.EXPLORE_GAUSSIAN
    if args.song is not None or args.song_bin is not None:
        if args.song_bin is not None:
            raw = np.fromfile(args.song_bin, dtype="<i2")
            pcm = raw.reshape(-1, 2) if raw.size % 2 == 0 else raw.reshape(-1, 1)
        else:
            block = ub.load_pt1_module("block_transfer")
            pcm = block.load_song(args.song)
        seconds = bench.upload_song(pcm)
        log(f"song uploaded: {pcm.shape[0] / 10_000:.1f} s in {seconds:.2f} s")
        return ub.EXPLORE_SONG_LOADED
    return ub.EXPLORE_SONG_FIRST + int(args.song_index)


@contextlib.contextmanager
def dataviewer(args, output, log=print):
    """Optional DataViewer with live plots attached to the acquisition service (real bench)."""
    if not args.viewer or args.fake:
        yield None
        return
    import subprocess

    log_path = Path(output) / "dataviewer.log"
    with log_path.open("w", encoding="utf-8") as handle:
        process = subprocess.Popen(
            [sys.executable, "-u", "-m", "ultrazohm_dataviewer", "--endpoint", args.viewer_endpoint,
             "gui", "--live", "--live-repo", str(ROOT)],
            cwd=ROOT, stdout=handle, stderr=subprocess.STDOUT)
        try:
            try:
                from ultrazohm_dataviewer import Client as ViewerClient

                deadline = time.monotonic() + 60
                while True:
                    try:
                        with ViewerClient(args.viewer_endpoint, timeout=30) as viewer:
                            viewer.live_attach(args.endpoint)
                        break
                    except Exception as error:  # noqa: BLE001 - startup races; give up after 60 s
                        if time.monotonic() > deadline or process.poll() is not None:
                            log(f"DataViewer not attached ({error}); see {log_path}")
                            break
                        time.sleep(0.5)
            except ImportError:
                log("ultrazohm_dataviewer not installed; continuing without the viewer")
            yield process
        finally:
            if process.poll() is None:
                process.terminate()
                with contextlib.suppress(Exception):
                    process.wait(timeout=5)


# --------------------------------------------------------------------------------------------
# deploy
# --------------------------------------------------------------------------------------------


def run_deploy(args, bench, P, agent, output, log=print):
    progress = Progress(output / "progress.jsonl")
    bench.prepare_rl(iq_max=args.iq_max)
    seconds = bench.upload_actor(actor_layers(agent))
    log(f"actor uploaded in {seconds:.3f} s")
    bench.configure_exploration(0.0, steps=args.steps)
    results = []
    if args.loop:
        position = bench.start_deploy_loop()
        try:
            for index in range(args.episodes):
                try:
                    episode = bench.collect_episode(position, train=False, sigma=0.0, steps=args.steps)
                    position = episode.info["next_start"]
                except ub.EpisodeInvalid as error:
                    log(f"episode {index + 1}: invalid ({error})")
                    position = bench.position()
                    continue
                metrics = ub.episode_metrics(episode, P)
                results.append(metrics)
                progress.write(kind="deploy", episode=index + 1, **metrics)
                log(f"episode {index + 1}: {fmt(metrics)}")
        finally:
            bench.abort()
    else:
        for index in range(args.episodes):
            try:
                episode = bench.run_episode(train=False, sigma=0.0, steps=args.steps)
            except ub.EpisodeTripped as error:
                log(f"episode {index + 1}: trip ({error}); recovering")
                bench.recover()
                bench.prepare_rl(iq_max=args.iq_max)
                continue
            except ub.EpisodeInvalid as error:
                log(f"episode {index + 1}: invalid ({error})")
                continue
            metrics = ub.episode_metrics(episode, P)
            results.append(metrics)
            progress.write(kind="deploy", episode=index + 1, **metrics)
            log(f"episode {index + 1}: {fmt(metrics)}")
            if episode.info.get("tripped_after"):
                log("tripped after the episode ended; recovering")
                bench.recover()
                bench.prepare_rl(iq_max=args.iq_max)
    summary = summarize(results)
    (output / "summary.json").write_text(json.dumps(jsonable(summary), indent=2) + "\n")
    log(f"deploy summary: {fmt(summary)}")
    return summary


def summarize(results):
    if not results:
        return {"episodes": 0}
    return {
        "episodes": len(results),
        "success_rate": float(np.mean([r["success"] for r in results])),
        "mean_return": float(np.mean([r["return"] for r in results])),
        "terminated": int(sum(r["terminated"] for r in results)),
        "mean_upright_last_2s": float(np.mean([r["upright_fraction_last_2s"] for r in results])),
        "max_abs_x": float(np.max([r["max_abs_x"] for r in results])),
    }


def fmt(metrics):
    parts = []
    for key, value in metrics.items():
        if isinstance(value, float):
            parts.append(f"{key}={value:.3f}")
        else:
            parts.append(f"{key}={value}")
    return " ".join(parts)


# --------------------------------------------------------------------------------------------
# training (finetune / scratch)
# --------------------------------------------------------------------------------------------


class Trainer:
    def __init__(self, args, bench, P, agent, output, log=print):
        self.args, self.bench, self.P, self.agent, self.output, self.log = args, bench, P, agent, output, log
        self.buffer = ddpg.ReplayBuffer(args.replay_size, obs_dim=P["network"]["actor_layers"][0],
                                        act_dim=P["network"]["actor_layers"][-1], seed=args.seed)
        if args.seed_replay is not None:
            self.buffer.load(args.seed_replay)
            log(f"replay seeded with {len(self.buffer)} transitions from {args.seed_replay}")
        self.progress = Progress(output / "progress.jsonl")
        self.rng = np.random.default_rng(args.seed)
        self.thread = None
        self.thread_result = {}
        self.best_return = -math.inf
        self.episodes_done = 0
        self.failed = 0
        self.trips_after = 0
        self.explore = ub.EXPLORE_GAUSSIAN
        self.last_eval = None

    # ---- learning --------------------------------------------------------------------------

    def gradient_steps(self, episode_steps):
        if self.args.gradient_steps:
            return int(self.args.gradient_steps)
        # Short (terminated) episodes still get min_gradient_steps: with utd alone a 13-step episode
        # of a saturated young actor buys 13 updates and the actor never leaves saturation.
        steps = int(max(self.args.min_gradient_steps, round(self.args.utd * episode_steps)))
        # never more updates than transitions in the buffer (feature/uz_m4inverter_4machines_rl: without
        # the cap the first episodes over-train the critic)
        return min(steps, max(len(self.buffer), 1))

    def _train(self, agent, block, n_steps, train_actor):
        started = time.perf_counter()
        new = agent.update(block, n_steps, train_actor=train_actor)
        self.thread_result = {"agent": new, "seconds": time.perf_counter() - started,
                              "metrics": dict(getattr(new, "last_metrics", {}) or {})}

    def start_training(self, n_steps, train_actor):
        if len(self.buffer) < self.args.learning_starts:
            return False
        block = self.buffer.sample_block(n_steps, self.args.batch_size)
        if self.args.sync_training:
            self._train(self.agent, block, n_steps, train_actor)
            self.agent = self.thread_result["agent"]
            return True
        self.thread = threading.Thread(target=self._train, args=(self.agent, block, n_steps, train_actor),
                                       daemon=True)
        self.thread.start()
        return True

    def finish_training(self):
        """Join the background update; returns its timing/metrics."""
        if self.thread is None:
            return dict(self.thread_result) if self.args.sync_training else {}
        self.thread.join()
        self.thread = None
        self.agent = self.thread_result["agent"]
        return dict(self.thread_result)

    # ---- bench -----------------------------------------------------------------------------

    def upload(self):
        return self.bench.upload_actor(actor_layers(self.agent))

    def recover(self, error):
        self.log(f"trip: {error}; leaving the error state and re-arming")
        self.bench.recover()
        self.bench.prepare_rl(iq_max=self.args.iq_max)

    def episode(self, train, sigma):
        if self.bench.platform() == ub.PLATFORM_ERROR:
            # tripped after the previous episode had been read (e.g. coasting past the hard limit)
            self.trips_after += 1
            self.recover("tripped after the previous episode ended")
            self.upload()
        seed = int(self.rng.integers(1, ub.MAX_SEED))
        self.bench.configure_exploration(sigma if train else 0.0, self.explore if train else ub.EXPLORE_GAUSSIAN,
                                         seed=seed, steps=self.args.steps)
        return self.bench.run_episode(train=train, sigma=sigma if train else 0.0, steps=self.args.steps)

    def evaluate(self, label):
        self.finish_training()  # catch up: evaluate the newest actor
        self.upload()
        results = []
        for _ in range(self.args.eval_episodes):
            try:
                episode = self.episode(False, 0.0)
            except ub.EpisodeTripped as error:
                self.recover(error)
                continue
            except ub.EpisodeInvalid as error:
                self.log(f"eval episode invalid: {error}")
                continue
            results.append(ub.episode_metrics(episode, self.P))
            if episode.info.get("tripped_after"):
                self.recover("tripped after the evaluation episode ended")
        summary = summarize(results)
        self.last_eval = (self.episodes_done, summary)
        self.progress.write(kind="eval", label=label, episode=self.episodes_done, updates=self.agent.steps, **summary)
        self.log(f"eval after {self.episodes_done} episodes: {fmt(summary)}")
        if summary.get("episodes") and summary["mean_return"] > self.best_return:
            self.best_return = summary["mean_return"]
            ddpg.save_checkpoint(self.agent, self.output / "best" / "agent",
                                 extra={"source": "bench", "episodes": self.episodes_done, "eval": summary})
            self.log(f"new best actor saved ({self.best_return:.2f})")
        return summary

    def save(self):
        ddpg.save_checkpoint(self.agent, self.output / "latest" / "agent",
                             extra={"source": "bench", "episodes": self.episodes_done, "mode": self.args.mode})
        self.buffer.save(self.output / "latest" / "replay.npz")

    def run(self):
        args = self.args
        self.bench.prepare_rl(iq_max=args.iq_max)
        self.explore = exploration_code(args, self.bench, self.log)
        self.upload()
        if args.eval_every and args.mode == "finetune":
            self.evaluate("initial")
        try:
            while self.episodes_done < args.episodes:
                if self.failed > args.max_failed_episodes:
                    self.log(f"stopping: {self.failed} failed episodes")
                    break
                sigma = sigma_at(self.episodes_done, args)
                started = time.perf_counter()
                try:
                    episode = self.episode(True, sigma)
                except ub.EpisodeTripped as error:
                    self.failed += 1
                    self.finish_training()
                    self.recover(error)
                    self.upload()
                    continue
                except ub.EpisodeInvalid as error:
                    self.failed += 1
                    self.log(f"episode rejected: {error}")
                    continue
                collect_seconds = time.perf_counter() - started
                training = self.finish_training()  # update thread of the previous episode
                self.buffer.add(episode.obs, episode.action, episode.reward, episode.next_obs, episode.done)
                self.episodes_done += 1
                if episode.info.get("tripped_after"):
                    self.trips_after += 1
                    self.recover("tripped after the episode ended (cart past the hard limit)")
                critic_only = self.episodes_done <= args.critic_warmup_episodes
                pause_started = time.perf_counter()
                if not args.sync_training:
                    self.upload()  # actor trained through the previous episode
                n_steps = self.gradient_steps(episode.steps)
                trained = self.start_training(n_steps, train_actor=not critic_only)
                if args.sync_training:
                    self.upload()
                metrics = ub.episode_metrics(episode, self.P)
                self.progress.write(kind="train", episode=self.episodes_done, sigma=sigma, buffer=len(self.buffer),
                                    updates=self.agent.steps, gradient_steps=n_steps if trained else 0,
                                    critic_only=critic_only, collect_s=collect_seconds,
                                    pause_s=time.perf_counter() - pause_started,
                                    train_s=training.get("seconds"), learner=training.get("metrics", {}),
                                    **metrics)
                self.log(f"episode {self.episodes_done}/{args.episodes} sigma={sigma:.3f} "
                         f"return={metrics['return']:.1f} steps={metrics['steps']} "
                         f"term={metrics['termination']} upright={metrics['upright_fraction_last_2s']:.2f}"
                         f"{' (tripped afterwards)' if episode.info.get('tripped_after') else ''}"
                         f"{' (critic only)' if critic_only else ''}")
                if args.save_every and self.episodes_done % args.save_every == 0:
                    self.save()
                if args.eval_every and self.episodes_done % args.eval_every == 0:
                    self.evaluate(f"episode_{self.episodes_done}")
        finally:
            self.finish_training()
            self.save()
        if not args.eval_episodes:
            final = {}
        elif self.last_eval is not None and self.last_eval[0] == self.episodes_done:
            final = self.last_eval[1]
        else:
            final = self.evaluate("final")
        (self.output / "summary.json").write_text(json.dumps(jsonable({
            "mode": args.mode, "episodes": self.episodes_done, "failed": self.failed, "trips_after": self.trips_after,
            "updates": self.agent.steps, "best_return": self.best_return, "final_eval": final}), indent=2) + "\n")
        return final


# --------------------------------------------------------------------------------------------
# CLI
# --------------------------------------------------------------------------------------------


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="mode", required=True)
    parsers = {name: sub.add_parser(name) for name in ("deploy", "finetune", "scratch")}
    for name, p in parsers.items():
        ub.add_session_arguments(p)
        p.add_argument("--output", type=Path, default=None, help="run directory (default runs/uz_<mode>_<time>)")
        p.add_argument("--viewer", action="store_true", help="launch the DataViewer with live plots")
        p.add_argument("--viewer-endpoint", default="127.0.0.1:19741")
        p.add_argument("--steps", type=int, default=None, help="agent steps per episode (default 800)")
        p.add_argument("--iq-max", type=float, default=None, help="PD-Iq-Max [A] (default params)")
        if name in ("deploy", "finetune"):
            p.add_argument("--checkpoint", type=Path, required=True,
                           help="checkpoint directory (agent.npz/json) or file stem")
        if name == "deploy":
            p.add_argument("--episodes", type=int, default=10)
            p.add_argument("--loop", action="store_true",
                           help="PD-Run 3: firmware runs evaluation episodes back to back")
            continue
        p.add_argument("--episodes", type=int, default=200, help="training episodes on the bench")
        p.add_argument("--gradient-steps", type=int, default=None, help="updates per episode (default utd * steps)")
        p.add_argument("--utd", type=float, default=1.0, help="updates per collected transition")
        p.add_argument("--min-gradient-steps", type=int, default=1000,
                       help="at least this many updates per episode (runs during the next episode)")
        p.add_argument("--batch-size", type=int, default=256)
        p.add_argument("--replay-size", type=int, default=1_000_000)
        p.add_argument("--learning-starts", type=int, default=800, help="transitions before the first update")
        p.add_argument("--seed-replay", type=Path, default=None,
                       help="replay.npz to start from (e.g. the sim run or an earlier bench run)")
        p.add_argument("--noise-sigma", type=float, default=0.3 if name == "scratch" else 0.15)
        p.add_argument("--noise-final", type=float, default=0.05)
        p.add_argument("--exploration", choices=("gaussian", "song"), default="gaussian")
        p.add_argument("--song", type=Path, default=None, help="audio file, converted and uploaded (needs ffmpeg)")
        p.add_argument("--song-bin", type=Path, default=None, help="int16 PCM from music/convert_music.py")
        p.add_argument("--song-index", type=int, default=0, help="baked firmware song (RL-Explore 4 + n)")
        p.add_argument("--critic-warmup-episodes", type=int, default=3 if name == "finetune" else 0,
                       help="first episodes update only the critic (sim -> bench transfer)")
        p.add_argument("--eval-every", type=int, default=10)
        p.add_argument("--eval-episodes", type=int, default=3)
        p.add_argument("--save-every", type=int, default=5)
        p.add_argument("--max-failed-episodes", type=int, default=20)
        p.add_argument("--sync-training", action="store_true",
                       help="train between episodes instead of in the background")
        p.add_argument("--actor-lr", type=float, default=None)
        p.add_argument("--critic-lr", type=float, default=None)
    return parser.parse_args(argv)


def main(argv=None, log=print):
    args = parse_args(argv)
    P = params_module.load(args.params)
    output = args.output or RUNS / f"uz_{args.mode}_{time.strftime('%Y%m%d_%H%M%S')}"
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    (output / "settings.json").write_text(json.dumps(jsonable(vars(args)), indent=2, default=str) + "\n")
    hyper = {}
    if args.mode != "deploy":
        if args.actor_lr is not None:
            hyper["actor_lr"] = args.actor_lr
        if args.critic_lr is not None:
            hyper["critic_lr"] = args.critic_lr
        hyper["batch_size"] = args.batch_size
    if args.mode == "scratch":
        # as in sim training: layer-normalised critic, actor output starts at exactly 0 A
        agent = ddpg.DDPG.create(P, args.seed, critic_layernorm=True, actor_final_scale=0.0, **hyper)
    else:
        agent = load_agent(args.checkpoint, P, log)
    if args.steps is None:
        args.steps = int(P["episode"]["steps"])
    with ub.session(args, P, output, name=f"pendulum-{args.mode}", log=log) as (bench, _uz), \
            dataviewer(args, output, log):
        try:
            if args.mode == "deploy":
                return run_deploy(args, bench, P, agent, output, log)
            return Trainer(args, bench, P, agent, output, log).run()
        except KeyboardInterrupt:
            log("interrupted: aborting the episode and stopping the platform")
            with contextlib.suppress(Exception):
                bench.abort()
            raise
        finally:
            with contextlib.suppress(Exception):
                bench.disarm()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(130)
