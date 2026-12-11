#!/usr/bin/env python3
"""Evaluate a swing-up checkpoint on randomised simulated plants (MJX).

Success = no termination and |theta| < 0.2 rad, |x| < 0.05 m during the last 2 s of the 8 s episode.

    .venv/bin/python applications/pendulum/evaluate_sim.py applications/pendulum/checkpoints/sim_pretrained
    .venv/bin/python applications/pendulum/evaluate_sim.py CKPT --plants 256 --dr-scale 0.5 --csv traces.csv
    .venv/bin/python applications/pendulum/evaluate_sim.py CKPT --actor-csv   # actor from layerN_*.csv only

The first plant is always the nominal one.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
if str(REPO) not in sys.path:
    sys.path.insert(0, str(REPO))


def load_actor(path: Path, P, from_csv: bool):
    import jax.numpy as jnp

    from applications.pendulum.pendulum import ddpg, export

    if from_csv:
        return [(jnp.asarray(W), jnp.asarray(b)) for W, b in export.read_csv(path, tuple(P["network"]["actor_layers"]))]
    return ddpg.load_checkpoint(path, P).actor_params


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("checkpoint", help="checkpoint directory / agent.npz (or CSV directory with --actor-csv)")
    p.add_argument("--plants", type=int, default=128)
    p.add_argument("--dr-scale", type=float, default=1.0)
    p.add_argument("--seed", type=int, default=2024)
    p.add_argument("--perturb", type=float, default=0.0, help="random start-state offsets (0 = exactly hanging)")
    p.add_argument("--actor-csv", action="store_true")
    p.add_argument("--csv", default=None, help="write per-step traces (env, step, x, theta, action) to this CSV")
    p.add_argument("--json", default=None, help="write the metrics to this file")
    p.add_argument("--cpus", type=int, default=0)
    args = p.parse_args(argv)
    if args.cpus:
        import os

        os.sched_setaffinity(0, range(args.cpus))

    import numpy as np

    from applications.pendulum.pendulum import mjx_env, params, plant

    P = params.load()
    actor = load_actor(Path(args.checkpoint), P, args.actor_csv)
    rng = np.random.default_rng(args.seed)
    pps = [plant.PlantParams.nominal(P)] + [plant.PlantParams.sample(P, rng, args.dr_scale) for _ in range(args.plants - 1)]
    env = mjx_env.MjxEnv(P)
    init = mjx_env.hanging_init(len(pps), rng, args.perturb) if args.perturb else None
    metrics, ro = mjx_env.evaluate(env, actor, pps, P, init=init, return_rollout=True)
    ok = mjx_env.success_mask(ro, P)
    failures = [i for i in range(len(pps)) if not ok[i]][:10]
    metrics["plants"] = len(pps)
    metrics["dr_scale"] = args.dr_scale
    metrics["failed_examples"] = [{"index": i, **{k: round(v, 4) for k, v in pps[i].as_dict().items()}} for i in failures]
    print(json.dumps({k: v for k, v in metrics.items() if k != "failed_examples"}, indent=2))
    if failures:
        print(f"first failures: {[f['index'] for f in metrics['failed_examples']]}")
    if args.json:
        Path(args.json).write_text(json.dumps(metrics, indent=2) + "\n")
    if args.csv:
        x, th, a, valid = (np.asarray(v) for v in (ro.x, ro.theta, ro.action[..., 0], ro.valid))
        with open(args.csv, "w", encoding="utf-8") as f:
            f.write("env,step,t_s,x_m,theta_rad,action,valid\n")
            for e in range(x.shape[1]):
                for k in range(x.shape[0]):
                    f.write(f"{e},{k},{k / P['timing']['agent_hz']:.2f},{x[k, e]:.5f},{th[k, e]:.5f},{a[k, e]:.4f},{int(valid[k, e])}\n")
    return metrics


if __name__ == "__main__":
    main()
