"""train_uz.py end to end against the fake firmware: scratch, finetune, deploy, checkpoints."""

import json

import numpy as np

from applications.pendulum import train_uz
from applications.pendulum.pendulum import ddpg, export, params

P = params.load()
QUIET = lambda *_: None


def run(argv):
    return train_uz.main(argv, log=QUIET)


def progress(path):
    return [json.loads(line) for line in (path / "progress.jsonl").read_text().splitlines()]


def test_scratch_finetune_deploy_chain(tmp_path):
    scratch = tmp_path / "scratch"
    run(["scratch", "--fake", "--episodes", "3", "--steps", "100", "--eval-every", "0", "--eval-episodes", "1",
         "--output", str(scratch), "--learning-starts", "100", "--gradient-steps", "50", "--batch-size", "64"])
    records = progress(scratch)
    train = [r for r in records if r["kind"] == "train"]
    assert [r["episode"] for r in train] == [1, 2, 3]
    assert train[0]["sigma"] > train[-1]["sigma"]
    assert all(r["steps"] <= 100 for r in train)
    latest = ddpg.load_checkpoint(scratch / "latest" / "agent", P)
    assert latest.steps == 150  # 3 episodes x 50 updates (async, all joined at the end)
    replay = np.load(scratch / "latest" / "replay.npz")
    assert replay["obs"].shape[1] == 6 and replay["obs"].shape[0] == sum(r["steps"] for r in train)

    finetune = tmp_path / "finetune"
    run(["finetune", "--fake", "--checkpoint", str(scratch / "latest"), "--episodes", "2", "--steps", "80",
         "--critic-warmup-episodes", "1", "--eval-every", "1", "--eval-episodes", "1", "--gradient-steps", "20",
         "--batch-size", "32", "--learning-starts", "1", "--seed-replay", str(scratch / "latest" / "replay.npz"),
         "--output", str(finetune), "--exploration", "song", "--song-index", "0"])
    records = progress(finetune)
    assert [r["critic_only"] for r in records if r["kind"] == "train"] == [True, False]
    assert any(r["kind"] == "eval" and r["label"] == "initial" for r in records)
    assert (finetune / "best" / "agent.npz").exists()
    tuned = ddpg.load_checkpoint(finetune / "latest" / "agent", P)
    assert tuned.steps == latest.steps + 40

    deploy = tmp_path / "deploy"
    summary = run(["deploy", "--fake", "--checkpoint", str(finetune / "latest"), "--episodes", "2",
                   "--steps", "80", "--output", str(deploy)])
    assert summary["episodes"] == 2
    assert json.loads((deploy / "summary.json").read_text())["episodes"] == 2


def test_sim_checkpoint_is_uploaded_unchanged(tmp_path, monkeypatch):
    """A checkpoint written by the simulation trainer (ddpg.save_checkpoint) runs on the bench as is."""
    agent = ddpg.DDPG.create(P, seed=11)
    ddpg.save_checkpoint(agent, tmp_path / "sim" / "agent", extra={"source": "sim"})
    uploaded = {}
    from applications.pendulum.pendulum import fake_uz

    original = fake_uz.FakeUZ.receive_block

    def spy(self, target, payload):
        uploaded[target] = payload
        return original(self, target, payload)

    monkeypatch.setattr(fake_uz.FakeUZ, "receive_block", spy)
    run(["deploy", "--fake", "--checkpoint", str(tmp_path / "sim"), "--episodes", "1", "--steps", "50",
         "--output", str(tmp_path / "deploy")])
    assert uploaded[4] == export.block_payload(agent)


def test_deploy_loop(tmp_path):
    agent = ddpg.DDPG.create(P, seed=2)
    ddpg.save_checkpoint(agent, tmp_path / "ck" / "agent")
    summary = run(["deploy", "--fake", "--checkpoint", str(tmp_path / "ck"), "--episodes", "3", "--steps", "60",
                   "--loop", "--output", str(tmp_path / "loop")])
    assert summary["episodes"] == 3


def test_sigma_schedule():
    class A:
        episodes, noise_sigma, noise_final = 11, 0.4, 0.05
    assert train_uz.sigma_at(0, A) == 0.4
    assert abs(train_uz.sigma_at(10, A) - 0.05) < 1e-12
    assert train_uz.sigma_at(5, A) < 0.4
