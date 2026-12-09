"""Direct training without the CLI: the host learner against the firmware actor, sequencer and model
(the ./sil binary, built with ./build.sh). Fast, but it keeps no recording.

Usage: python train_sil.py ALGORITHM MODE COUNT SEED SIGMA PENALTY GRADIENT_STEPS
  e.g. SIL_CAP=replay python train_sil.py pmsm_td3 short 200 1 0.1 -30 3000
SIL_CAP=replay limits the updates to the transitions collected so far (the trainer's behaviour).
"""
import json
import os
import pathlib
import subprocess
import sys
import time
from types import SimpleNamespace

TOOLS = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS.parents[2] / "applications/pt1"))
import numpy as np
import polars as pl
import torch

import pmsm_learner as pmsm
from learners import LEARNERS
from pt1_learner import parameters

SIL = str(TOOLS / "sil")


class Sil:
    def __init__(self):
        self.process = subprocess.Popen([SIL], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def send(self, text):
        self.process.stdin.write(text + "\n")
        self.process.stdin.flush()

    def upload(self, policy):
        values = [v for layer in parameters(policy) for kind in ("weights", "bias") for v in layer[kind]]
        self.send("U " + " ".join(repr(float(v)) for v in values))
        reply = self.process.stdout.readline().split()
        assert reply == ["UPLOAD", "0", "770", "770"], reply

    def episode(self, mode, speed):
        self.send(f"R {mode} {speed!r}")
        rows = []
        while True:
            line = self.process.stdout.readline()
            if line.startswith("END"):
                assert rows, f"start refused: {line}"
                break
            rows.append(np.array(line.split(","), dtype=np.float64))
        table = np.vstack(rows).astype(np.float32)
        return pl.DataFrame({f"{pmsm.PREFIX}{name}": table[:, i] for i, name in enumerate(pmsm.CHANNELS)})


def main(algorithm, mode, count, seed, sigma, penalty, steps):
    torch.set_num_threads(1)
    torch.manual_seed(seed)
    rng = np.random.default_rng(seed)
    args = SimpleNamespace(noise_sigma=sigma, overcurrent_penalty=penalty)
    learner = LEARNERS[algorithm](args)
    replay = pmsm.ReplayBuffer(2_000_000)
    sil = Sil()
    sil.send(f"S {seed}")
    sil.send(f"N {sigma}")
    started = time.time()

    def collect(run_mode, speed, evaluation=False):
        return pmsm.validated_episode(sil.episode(run_mode, speed), sigma, run_mode, pmsm.PLANT_SWMODEL)

    def learn(episodes):
        for episode in episodes:
            replay.extend(*learner.transitions(episode))
        import os
        count = min(steps, len(replay)) if os.environ.get('SIL_CAP') == 'replay' else steps
        return learner.update(replay, rng, count) if len(replay) and count else {}

    def report(tag, episodes, losses):
        metrics = [learner.metrics(e) for e in episodes]
        mae = np.nanmean([m["mae_A"] for m in metrics], axis=0)
        print(json.dumps({"t": round(time.time() - started), **tag, "episodes": len(episodes),
                          "trips": sum(m["tripped"] for m in metrics),
                          "samples": sum(m["samples"] for m in metrics),
                          "return_per_step": round(sum(m["return"] for m in metrics) / max(1, sum(m["samples"] for m in metrics)), 4),
                          "mae_A": [round(float(x), 3) for x in mae],
                          **{k: round(v, 4) for k, v in losses.items()}}), flush=True)

    if mode == "short":
        for number in range(1, count + 1):
            sil.upload(learner.policy)
            episodes = []
            for _ in range(30):
                episodes.append(collect(pmsm.TRAINING, float(rng.uniform(-500, 500))))
                if episodes[-1].tripped:
                    break
            report({"round": number}, episodes, learn(episodes))
        sil.upload(learner.policy)
        sil.send(f"S {seed}")
        evaluation = [collect(pmsm.EVALUATION, 500.0) for _ in range(22)]
        report({"evaluation": "short"}, evaluation, {})
    else:
        for number in range(1, count + 1):
            for speed in range(0, 1000, 100):
                attempt = 0
                while True:
                    attempt += 1
                    sil.upload(learner.policy)
                    episode = collect(pmsm.SWEEP_TRAINING, float(speed))
                    report({"pass": number, "speed": speed, "attempt": attempt}, [episode], learn([episode]))
                    if episode.complete:
                        break
                    if attempt >= 400:
                        raise SystemExit("gave up")
        sil.upload(learner.policy)
        sil.send(f"S {seed}")
        evaluation = [collect(pmsm.SWEEP_EVALUATION, float(speed)) for speed in range(0, 1000, 100)]
        report({"evaluation": "sweep"}, evaluation, {})
    torch.save(learner.actor.state_dict(), TOOLS.parent / "without_recording" / f"{algorithm}_{mode}_{os.environ.get('SIL_TAG', '')}actor.pt")


if __name__ == "__main__":
    a = sys.argv
    main(a[1], a[2], int(a[3]), int(a[4]), float(a[5]), float(a[6]), int(a[7]))
