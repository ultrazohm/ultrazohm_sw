"""Smoke tests of train_sim.Trainer and evaluate_sim (fork A)."""

import json

import numpy as np

from applications.pendulum import evaluate_sim, train_sim
from applications.pendulum.pendulum import ddpg, export


def test_trainer_smoke_and_resume(tmp_path):
    args = train_sim.parse_args([
        "--name", "t", "--runs-dir", str(tmp_path), "--envs", "4", "--iterations", "2", "--utd", "0.02",
        "--update-chunk", "20", "--batch-size", "32", "--replay-size", "20000", "--eval-every", "1",
        "--eval-envs", "3", "--exploration", "song", "--song-file", "demo", "--critic-warmup", "0",
    ])
    trainer = train_sim.Trainer(args)
    seen = []
    trainer.on_update.append(seen.append)
    before = trainer.latest_actor_layers()
    trainer.run()
    assert [m["iteration"] for m in seen] == [1, 2]
    assert "eval_success_rate" in seen[-1]
    after = trainer.latest_actor_layers()
    assert any(not np.array_equal(a[0], b[0]) for a, b in zip(before, after))
    run = tmp_path / "t"
    lines = (run / "progress.jsonl").read_text().strip().splitlines()
    assert len(lines) == 2 and json.loads(lines[-1])["env_steps"] > 0
    for name in ("agent.npz", "agent.json", "layer1_weights.csv", "actor_block.bin", "replay.npz"):
        assert (run / name).exists(), name
    assert (run / "best" / "agent.npz").exists()
    assert len((run / "actor_block.bin").read_bytes()) == 18692
    # resume: actor and replay buffer come back
    args2 = train_sim.parse_args(["--name", "t2", "--runs-dir", str(tmp_path), "--resume", str(run),
                                  "--envs", "2", "--iterations", "0"])
    t2 = train_sim.Trainer(args2)
    assert len(t2.buffer) == len(trainer.buffer)
    assert t2.agent.steps == ddpg.load_checkpoint(run).steps
    # evaluate_sim on the checkpoint and on the CSV export
    m = evaluate_sim.main([str(run), "--plants", "3"])
    assert 0.0 <= m["success_rate"] <= 1.0 and m["plants"] == 3
    m2 = evaluate_sim.main([str(run), "--plants", "3", "--actor-csv"])
    assert abs(m2["mean_return"] - m["mean_return"]) < 1e-3
    layers = export.read_csv(run)
    assert layers[0][0].shape == (6, 64)
