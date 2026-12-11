#!/usr/bin/env python3
"""Train the swing-up DDPG agent in simulation (MuJoCo MJX, JAX).

Fast mode (default): ``--envs`` randomised plants run 8 s episodes in on-device ``lax.scan`` segments of
``--segment-steps`` agent steps (actor + noise inside); after every segment the transitions go to the replay
buffer and ``--utd`` jit'ed updates per new transition follow, so the policy improves within an episode.

Sample-efficient defaults (sim study, README "Sample efficiency"): 8 plants, 1 s segments, UTD 4 with a
layer-normalised critic, zero-initialised actor output (first actor commands 0 A), updates capped at the
buffer size. About 0.2 M transitions (~25 min on 4 cores) to >95 % success with the speed limits.
Watch mode (``--watch``): the same training, plus a live real-time rollout of the latest actor in the
MuJoCo browser viewer and optionally the UltraZohm DataViewer (applications/pendulum/watch.py).

Examples (repository root)::

    .venv/bin/python applications/pendulum/train_sim.py --name run1
    .venv/bin/python applications/pendulum/train_sim.py --name song --exploration song --song-file demo
    .venv/bin/python applications/pendulum/train_sim.py --resume applications/pendulum/checkpoints/sim_pretrained
    .venv/bin/python applications/pendulum/train_sim.py --watch --dataviewer --http-port 8080

Outputs in ``applications/pendulum/runs/<name>/``: progress.jsonl, agent.npz/.json (last), best/ (best
evaluation, incl. uz_nn CSVs + actor_block.bin), config.json. ``--export-to DIR`` copies the best
agent with its firmware export to DIR at the end.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import sys
import threading
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
if str(REPO) not in sys.path:
    sys.path.insert(0, str(REPO))


def parse_args(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--name", default=time.strftime("sim_%Y%m%d_%H%M%S"))
    p.add_argument("--runs-dir", default=str(Path(__file__).resolve().parent / "runs"))
    p.add_argument("--seed", type=int, default=0)
    p.add_argument("--envs", type=int, default=8, help="parallel randomised plants per iteration")
    p.add_argument("--iterations", type=int, default=125, help="collection iterations (envs x 800 steps each)")
    p.add_argument("--algorithm", choices=("ddpg", "td3"), default="ddpg",
                   help="ddpg (default, delivered) or td3 (twin critics, target smoothing, delayed actor; comparison)")
    p.add_argument("--nstep", type=int, default=5, help="n-step returns (1 = classic 1-step DDPG target)")
    p.add_argument("--preact-penalty", type=float, default=0.0,
                   help="actor loss + lambda*mean(z^2) of the pre-tanh output (avoids tanh saturation)")
    p.add_argument("--critic-warmup", type=int, default=3,
                   help="first N iterations: critic-only updates (actor frozen) so that the end-stop penalty is learnt first")
    p.add_argument("--utd", type=float, default=4.0, help="gradient updates per collected transition")
    p.add_argument("--update-chunk", type=int, default=200, help="updates per jit call")
    p.add_argument("--batch-size", type=int, default=256)
    p.add_argument("--replay-size", type=int, default=1_000_000)
    p.add_argument("--actor-lr", type=float, default=1e-4)
    p.add_argument("--critic-lr", type=float, default=1e-3)
    p.add_argument("--gamma", type=float, default=0.99)
    p.add_argument("--tau", type=float, default=0.005)
    p.add_argument("--exploration", choices=("gaussian", "song"), default="gaussian")
    p.add_argument("--song-file", default=None, help="convert_music .bin, audio file, or 'demo'")
    p.add_argument("--noise-sigma", type=float, default=0.5)
    p.add_argument("--noise-final", type=float, default=0.1)
    p.add_argument("--dr-scale", type=float, default=1.0, help="domain-randomisation range scale (0 = nominal)")
    p.add_argument("--dr-warmup", type=float, default=0.3, help="fraction of iterations over which DR ramps 0.3->dr-scale")
    p.add_argument("--init-perturb", type=float, default=1.0, help="random offsets of the hanging start state")
    p.add_argument("--segment-steps", type=int, default=100,
                   help="agent steps collected per env between two learning phases (800 = whole episodes)")
    p.add_argument("--critic-layernorm", action=argparse.BooleanOptionalAction, default=True,
                   help="layer norm in the critic (stable at high --utd)")
    p.add_argument("--critic-hidden", type=int, default=None, help="critic hidden width (default: params network)")
    p.add_argument("--actor-final-scale", type=float, default=0.0,
                   help="init scale of the actor output layer (0 = first actor commands exactly 0 A)")
    p.add_argument("--iq-max", type=float, default=None, help="override limits.iq_rl_max_A")
    p.add_argument("--v-max", type=float, default=None, help="override limits.x_dot_max_m_s (terminal above, 0 = off)")
    p.add_argument("--brake-decel", type=float, default=None,
                   help="override limits.brake_decel_m_s2 (terminal when the cart cannot stop in x_soft, 0 = off)")
    p.add_argument("--speed-weight", type=float, default=None, help="override reward.speed_weight")
    p.add_argument("--action-rate-weight", type=float, default=None, help="override reward.action_rate_weight")
    p.add_argument("--max-env-steps", type=int, default=0, help="stop after this many collected transitions (0 = off)")
    p.add_argument("--stop-success", type=float, default=0.0,
                   help="stop once an evaluation reaches this success rate (0 = off); for sample-efficiency studies")
    p.add_argument("--eval-every", type=int, default=5)
    p.add_argument("--eval-envs", type=int, default=32)
    p.add_argument("--resume", default=None, help="checkpoint (.npz or directory) to continue from")
    p.add_argument("--export-to", default=None, help="copy best agent + firmware export here at the end")
    p.add_argument("--cpus", type=int, default=4,
                   help="restrict to the first N CPUs (0 = all); the small updates run ~2x faster on 4 than on 32 cores")
    p.add_argument("--watch", action="store_true", help="live viewer (browser) of the latest actor")
    p.add_argument("--dataviewer", action="store_true", help="with --watch: serve the DataViewer device protocol")
    p.add_argument("--http-port", type=int, default=8080)
    return p.parse_args(argv)


def apply_overrides(P: dict, args) -> dict:
    """Copy of P with the command-line overrides of limits / reward weights (stored in the checkpoint hash)."""
    import copy

    P = copy.deepcopy(P)
    lim = P["limits"]
    for key, attr in (("iq_rl_max_A", "iq_max"), ("x_dot_max_m_s", "v_max"), ("brake_decel_m_s2", "brake_decel")):
        value = getattr(args, attr, None)
        if value is not None:
            lim[key] = float(value)
    rew = P.setdefault("reward", {})
    for key, attr in (("speed_weight", "speed_weight"), ("action_rate_weight", "action_rate_weight")):
        value = getattr(args, attr, None)
        if value is not None:
            rew[key] = float(value)
    return P


class Trainer:
    """Fast-mode trainer. ``on_update`` callbacks receive the metrics dict after every iteration;
    ``latest_actor_layers()`` returns a thread-safe numpy copy of the current actor."""

    def __init__(self, args, P=None):
        import numpy as np

        from applications.pendulum.pendulum import ddpg, mjx_env, noise, params

        self.np = np
        self.args = args
        self.P = apply_overrides(P or params.load(), args)
        self.env = mjx_env.MjxEnv(self.P)
        self.rng = np.random.default_rng(args.seed)
        hyper = dict(
            actor_lr=args.actor_lr, critic_lr=args.critic_lr, gamma=args.gamma, tau=args.tau,
            batch_size=args.batch_size, algorithm=args.algorithm, preact_penalty=args.preact_penalty,
            critic_layernorm=args.critic_layernorm, actor_final_scale=args.actor_final_scale,
        )
        if args.critic_hidden:
            c = list(self.P["network"]["critic_layers"])
            hyper["critic_layers"] = tuple([c[0]] + [args.critic_hidden] * (len(c) - 2) + [1])
        if args.resume:
            self.agent = ddpg.load_checkpoint(args.resume, self.P)
            self.agent.P = self.P
            replay = Path(args.resume)
            replay = (replay if replay.is_dir() else replay.parent) / "replay.npz"
        else:
            self.agent = ddpg.DDPG.create(self.P, seed=args.seed, **hyper)
            replay = None
        self.buffer = ddpg.ReplayBuffer(args.replay_size, seed=args.seed)
        if replay is not None and replay.exists():
            self.buffer.load(replay)
        self.noise = noise.make(args.exploration, args.noise_sigma, args.song_file, seed=args.seed)
        self.run_dir = Path(args.runs_dir) / args.name
        self.run_dir.mkdir(parents=True, exist_ok=True)
        (self.run_dir / "config.json").write_text(json.dumps(vars(args), indent=2) + "\n")
        self.on_update: list = []
        self._lock = threading.Lock()
        self._layers = self.agent.actor_layers_np()
        self.best_score = -1.0
        self._update_debt = 0.0
        self.total_steps = 0
        self.iteration = 0
        self.stop_requested = False

    # ---------------------------------------------------------------- thread-safe accessors
    def latest_actor_layers(self):
        with self._lock:
            return [(W.copy(), b.copy()) for W, b in self._layers]

    def _publish(self):
        layers = self.agent.actor_layers_np()
        with self._lock:
            self._layers = layers

    # ---------------------------------------------------------------- pieces
    def dr_scale(self) -> float:
        a = self.args
        frac = self.iteration / max(1, a.iterations * a.dr_warmup)
        return float(min(a.dr_scale, 0.3 * a.dr_scale + (1.0 - 0.3) * a.dr_scale * min(frac, 1.0)))

    def sigma(self) -> float:
        from applications.pendulum.pendulum import noise

        return noise.sigma_schedule(self.args.noise_sigma, self.args.noise_final, self.iteration / max(1, self.args.iterations))

    def collect(self):
        """One batch of whole episodes, learning after every ``--segment-steps`` agent steps."""
        import jax.numpy as jnp

        from applications.pendulum.pendulum import ddpg, mjx_env, plant

        np, a, P = self.np, self.args, self.P
        T = int(P["episode"]["steps"])
        seg = max(1, min(a.segment_steps, T))
        scale = self.dr_scale()
        pps = [plant.PlantParams.sample(P, self.rng, scale) for _ in range(a.envs)]
        mx, drive = self.env.batch_params(pps)
        init = mjx_env.hanging_init(a.envs, self.rng, a.init_perturb)
        state = self.env.reset(mx, jnp.asarray(init))
        self.noise.sigma = self.sigma()
        eps = self.noise.sample_batch(a.envs, T)
        n_total, ep_return, terminated, metrics = 0, np.zeros(a.envs), np.zeros(a.envs, bool), {}
        for t0 in range(0, T, seg):
            state, ro = self.env.rollout(ddpg.actor_apply, mx, drive, state, self.agent.actor_params,
                                         jnp.asarray(eps[t0:t0 + seg]))
            valid = np.asarray(ro.valid)
            n = int(valid.sum())
            if n == 0:
                break
            batch = ddpg.nstep_transitions(ro.obs, ro.action, ro.reward, ro.obs_next, ro.terminal, valid,
                                           a.nstep, self.agent.hyper.gamma)
            self.buffer.add(*batch)
            n_total += n
            self.total_steps += n
            ep_return += (np.asarray(ro.reward) * valid).sum(axis=0)
            terminated |= np.asarray(ro.terminal).any(axis=0)
            metrics = self.learn(n, seg)
            if not np.asarray(state.active).any():
                break
        return {
            "collected": n_total,
            "train_return": float(ep_return.mean()),
            "train_terminated": float(terminated.mean()),
            "dr_scale": scale,
            "sigma": self.noise.sigma,
            **metrics,
        }

    def learn(self, n_new: int, seg_steps: int | None = None):
        a = self.args
        seg_steps = seg_steps or int(self.P["episode"]["steps"])
        # at least utd * a quarter of the planned segment: early crashing episodes would starve learning
        floor = a.envs * seg_steps // 4
        # never more updates than transitions in the buffer (feature/uz_m4inverter_4machines_rl)
        self._update_debt += min(a.utd * max(n_new, floor), len(self.buffer))
        metrics = {}
        if len(self.buffer) < a.batch_size:
            return {"updates": self.agent.steps}
        chunks = int(self._update_debt // a.update_chunk)
        self._update_debt -= chunks * a.update_chunk
        for _ in range(chunks):
            train_actor = self.iteration >= a.critic_warmup
            self.agent = self.agent.update(self.buffer.sample_block(a.update_chunk, a.batch_size), train_actor=train_actor)
            metrics = {k: float(v) for k, v in self.agent.last_metrics.items()}
        metrics["updates"] = self.agent.steps
        return metrics

    def evaluate(self, n_envs=None, seed=12345):
        from applications.pendulum.pendulum import mjx_env, plant

        n_envs = n_envs or self.args.eval_envs
        rng = self.np.random.default_rng(seed)
        pps = [plant.PlantParams.nominal(self.P)] + [plant.PlantParams.sample(self.P, rng, self.args.dr_scale) for _ in range(n_envs - 1)]
        return mjx_env.evaluate(self.env, self.agent.actor_params, pps, self.P)

    def save(self, directory: Path, extra=None):
        from applications.pendulum.pendulum import ddpg, export

        directory.mkdir(parents=True, exist_ok=True)
        ddpg.save_checkpoint(self.agent, directory / "agent", extra={"total_env_steps": self.total_steps, **(extra or {})})
        export.export_all(self.agent, directory)

    # ---------------------------------------------------------------- main loop
    def run(self):
        a = self.args
        log = open(self.run_dir / "progress.jsonl", "a", encoding="utf-8")
        t0 = time.time()
        try:
            while self.iteration < a.iterations and not self.stop_requested:
                tc = time.time()
                m = self.collect()
                tl = time.time()
                self._publish()
                self.iteration += 1
                m.update(iteration=self.iteration, env_steps=self.total_steps, wall_s=round(time.time() - t0, 1),
                         iter_s=round(tl - tc, 2))
                if self.iteration % a.eval_every == 0 or self.iteration == a.iterations:
                    ev = self.evaluate()
                    m.update({f"eval_{k}": v for k, v in ev.items()})
                    score = ev["success_rate"] + 1e-3 * ev["mean_return"] / 800.0
                    if score > self.best_score:
                        self.best_score = score
                        self.save(self.run_dir / "best", extra={"eval": ev, "iteration": self.iteration})
                    self.save(self.run_dir, extra={"eval": ev, "iteration": self.iteration})
                    if a.stop_success and ev["success_rate"] >= a.stop_success:
                        self.stop_requested = True
                log.write(json.dumps(m) + "\n")
                log.flush()
                print(" ".join(f"{k}={v:.4g}" if isinstance(v, float) else f"{k}={v}" for k, v in m.items()), flush=True)
                for cb in list(self.on_update):
                    cb(m)
                if a.max_env_steps and self.total_steps >= a.max_env_steps:
                    break
        finally:
            log.close()
        self.buffer.save(self.run_dir / "replay.npz")
        return self


def main(argv=None):
    args = parse_args(argv)
    if args.cpus:
        os.sched_setaffinity(0, range(args.cpus))
    trainer = Trainer(args)
    handle = None
    if args.watch:
        try:
            from applications.pendulum import watch
        except ImportError as error:
            raise SystemExit(f"--watch needs applications/pendulum/watch.py (watch mode): {error}") from error
        handle = watch.start(trainer.P, policy_provider=trainer.latest_actor_layers, noise=trainer.noise,
                             http_port=args.http_port, dataviewer=args.dataviewer)
    try:
        trainer.run()
    except KeyboardInterrupt:
        print("interrupted, saving", flush=True)
        trainer.save(trainer.run_dir, extra={"interrupted": True})
    finally:
        if handle is not None:
            handle.stop()
    if args.export_to:
        src = trainer.run_dir / "best" if (trainer.run_dir / "best").exists() else trainer.run_dir
        dst = Path(args.export_to)
        dst.mkdir(parents=True, exist_ok=True)
        for f in src.iterdir():
            if f.is_file() and f.name != "replay.npz":
                shutil.copy2(f, dst / f.name)
        print(f"exported {src} -> {dst}")


if __name__ == "__main__":
    main()
