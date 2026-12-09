"""JAX PMSM learners: same updates as the PyTorch ones, same interface to the trainer."""

import json
from types import SimpleNamespace
from unittest.mock import patch

import numpy as np
import pytest
import torch

jax = pytest.importorskip("jax")  # the JAX backend is optional (requirements-jax.txt)

import block_transfer  # noqa: E402
import pmsm_bench  # noqa: E402
import pmsm_learner as pmsm  # noqa: E402
import pmsm_learner_jax as pmsm_jax  # noqa: E402
from learners import LEARNERS, learner_class  # noqa: E402
from pt1_learner import layer_shapes, parameters  # noqa: E402
from test_pmsm_bench import FakeBoard, fake_recording, progress, run_arguments  # noqa: E402
from test_pmsm_learner import ARGS, csv_actor, filled_replay  # noqa: E402
from update_parameters_prototype import network_info  # noqa: E402

ALGORITHMS = ["pmsm_ddpg", "pmsm_td3"]
# Float32 rounding of the two implementations: 6e-8 at most after the five updates of these
# tests. One update moves an actor weight by 1e-4, a critic weight by 1e-3, the target
# networks by 5e-7 and 5e-6.
TOLERANCE = 2e-7


def pair(algorithm, seed=3, **options):
    """PyTorch and JAX learner of one algorithm with the same starting weights."""
    args = SimpleNamespace(**vars(ARGS), **options)
    torch.manual_seed(seed)
    reference = LEARNERS[algorithm](args)
    torch.manual_seed(seed)
    return reference, learner_class(algorithm, "jax")(args)


def network_names(algorithm):
    twin = ["critic2", "critic2_target"] if algorithm == "pmsm_td3" else []
    return ["actor", "critic", "actor_target", "critic_target", *twin]


def values(learner, name):
    """Parameters of the network `name` of a learner of either backend."""
    return [p.detach().numpy().copy() for p in getattr(learner, name).parameters()]


def difference(first, second):
    return max(float(np.abs(a - b).max()) for a, b in zip(first, second, strict=True))


class FixedBatches:
    """Stands in for the replay buffer of the PyTorch learner: hands out the given batches."""

    def __init__(self, batches):
        self.batches = batches

    def sample(self, rng, steps):
        return iter(self.batches[:steps])


def minibatches(learner, steps, batch_size=64):
    replay = filled_replay(learner)
    replay.batch_size = batch_size
    return list(replay.sample(np.random.default_rng(5), steps))


def as_jax(batch):
    return tuple(jax.numpy.asarray(column.numpy()) for column in batch)


@pytest.mark.parametrize("algorithm", ALGORITHMS)
def test_same_seed_gives_both_backends_the_same_starting_networks(algorithm):
    reference, learner = pair(algorithm)
    for name in network_names(algorithm):
        assert difference(values(reference, name), values(learner, name)) == 0.0, name
    assert (learner.name, learner.upload_target, learner.plots, learner.prefix) == (
        reference.name, reference.upload_target, reference.plots, reference.prefix)


@pytest.mark.parametrize("train_actor", [True, False])
def test_ddpg_updates_match_pytorch_on_the_same_minibatches(train_actor):
    reference, learner = pair("pmsm_ddpg")
    batches = minibatches(reference, 5)
    before = {name: values(reference, name) for name in network_names("pmsm_ddpg")}
    expected = pmsm.train_pmsm_ddpg(
        reference.actor, reference.critic, reference.actor_target, reference.critic_target,
        reference.actor_optimizer, reference.critic_optimizer, FixedBatches(batches), None, 5,
        train_actor)
    for batch in batches:
        learner.state, critic_loss, actor_loss = pmsm_jax.ddpg_step(
            learner.state, as_jax(batch), learner.actor_learning_rate, train_actor)
    for name in network_names("pmsm_ddpg"):
        moved = difference(values(reference, name), before[name])
        assert (moved > 0) == (train_actor or "actor" not in name), name
        assert difference(values(reference, name), values(learner, name)) < TOLERANCE, name
    np.testing.assert_allclose((float(critic_loss), float(actor_loss)), expected, rtol=1e-4)
    assert np.isnan(expected[1]) == (not train_actor)


@pytest.mark.parametrize("train_actor", [True, False])
def test_td3_updates_match_pytorch_on_the_same_minibatches_and_noise(train_actor):
    reference, learner = pair("pmsm_td3")
    batches = minibatches(reference, 5)
    noise = [torch.randn(64, 2) for _ in batches]
    with patch.object(torch, "randn_like", side_effect=noise):
        expected = pmsm.train_pmsm_td3(
            reference.actor, (reference.critic, reference.critic2), reference.actor_target,
            (reference.critic_target, reference.critic2_target), reference.actor_optimizer,
            reference.critic_optimizer, FixedBatches(batches), None, 5, train_actor)
    actor_loss = float("nan")
    for step, (batch, smoothing) in enumerate(zip(batches, noise, strict=True), 1):
        learner.state, critic_loss, actor_loss = pmsm_jax.td3_step(
            learner.state, as_jax(batch), jax.numpy.asarray(smoothing.numpy()),
            step % pmsm.POLICY_DELAY == 0, learner.actor_learning_rate, actor_loss, train_actor)
    for name in network_names("pmsm_td3"):
        assert difference(values(reference, name), values(learner, name)) < TOLERANCE, name
    np.testing.assert_allclose((float(critic_loss), float(actor_loss)), expected, rtol=1e-4)


@pytest.mark.parametrize("algorithm", ALGORITHMS)
def test_compiled_loop_runs_the_single_steps_on_its_own_minibatches(algorithm):
    """update() is the loop over ddpg_step/td3_step that the tests above compare."""
    _, learner = pair(algorithm)
    _, stepwise = pair(algorithm)
    replay = filled_replay(learner)
    losses = learner.update(replay, np.random.default_rng(4), 5)
    key = jax.random.key(int(np.random.default_rng(4).integers(0, 2**31)))
    rows = stepwise.mirror.sync(replay)
    actor_loss = float("nan")
    for step in range(5):
        batch, noise = pmsm_jax.draw(rows, len(replay), replay.batch_size, key, step)
        if algorithm == "pmsm_ddpg":
            stepwise.state, critic_loss, actor_loss = pmsm_jax.ddpg_step(
                stepwise.state, batch, stepwise.actor_learning_rate)
        else:
            stepwise.state, critic_loss, actor_loss = pmsm_jax.td3_step(
                stepwise.state, batch, noise, (step + 1) % pmsm.POLICY_DELAY == 0,
                stepwise.actor_learning_rate, actor_loss)
    for name in network_names(algorithm):
        assert difference(values(learner, name), values(stepwise, name)) < TOLERANCE, name
    np.testing.assert_allclose((losses["critic_loss"], losses["actor_loss"]),
                               (float(critic_loss), float(actor_loss)), rtol=1e-4)


def test_td3_delays_actor_and_targets():
    _, learner = pair("pmsm_td3")
    replay = filled_replay(learner)
    delayed = ("actor", "actor_target", "critic_target", "critic2_target")
    before = {name: values(learner, name) for name in network_names("pmsm_td3")}
    losses = learner.update(replay, np.random.default_rng(0), 1)  # below POLICY_DELAY
    assert np.isfinite(losses["critic_loss"]) and np.isnan(losses["actor_loss"])
    for name in network_names("pmsm_td3"):
        assert (difference(values(learner, name), before[name]) > 0) == (name not in delayed)
    losses = learner.update(replay, np.random.default_rng(0), 2)
    assert all(np.isfinite(value) for value in losses.values())
    assert all(difference(values(learner, name), before[name]) > 0 for name in delayed)


@pytest.mark.parametrize("algorithm", ALGORITHMS)
def test_critic_only_update_keeps_the_actor(algorithm):
    _, learner = pair(algorithm)
    before = {name: values(learner, name) for name in network_names(algorithm)}
    losses = learner.update(filled_replay(learner), np.random.default_rng(0), 4,
                            train_actor=False)
    assert np.isfinite(losses["critic_loss"]) and np.isnan(losses["actor_loss"])
    for name in network_names(algorithm):
        assert (difference(values(learner, name), before[name]) > 0) == ("actor" not in name)


def test_update_needs_transitions():
    _, learner = pair("pmsm_ddpg")
    with pytest.raises(ValueError, match="empty"):
        learner.update(pmsm.ReplayBuffer(10), np.random.default_rng(0), 1)


@pytest.mark.parametrize("algorithm", ALGORITHMS)
def test_actor_output_zero_commands_nothing_at_the_start_and_still_trains(algorithm):
    torch.manual_seed(1)
    learner = learner_class(algorithm, "jax")(SimpleNamespace(noise_sigma=0.1))
    obs = torch.randn(32, pmsm.OBSERVATIONS)
    with torch.no_grad():
        assert float(learner.actor(torch.zeros(1, pmsm.OBSERVATIONS)).abs().max()) > 0.0
        learner.zero_actor_output()
        assert float(learner.actor(obs).abs().max()) == 0.0
        assert float(learner.actor_target(obs).abs().max()) == 0.0
        assert float(learner.actor[0].weight.abs().sum()) > 0.0  # hidden layer stays random
        learner.update(filled_replay(learner), np.random.default_rng(0), 4)
        assert float(learner.actor(obs).abs().max()) > 0.0
        assert float(learner.actor[2].weight.abs().sum()) > 0.0


def test_policy_snapshot_has_the_firmware_layout_and_the_block_payload_of_the_pytorch_actor():
    reference, learner = pair("pmsm_ddpg")
    info = network_info(learner.upload_target)
    assert layer_shapes(learner.policy) == [(9, 64), (64, 2)]
    assert parameters(learner.policy) == parameters(reference.policy)
    assert block_transfer.parameters_payload(parameters(learner.policy), info) == \
        block_transfer.parameters_payload(parameters(reference.policy), info)
    # The JAX parameters are in uz_nn order [input, neuron] themselves.
    weights, bias = learner.state["actor"][0]
    assert weights.shape == (9, 64) and bias.shape == (64,)
    assert parameters(learner.policy)[0]["weights"] == np.asarray(weights).flatten().tolist()
    assert float(weights[1, 0]) == float(reference.actor[0].weight.detach()[0, 1])
    # The snapshot follows the learner, and the same network function comes out.
    learner.update(filled_replay(learner), np.random.default_rng(0), 3)
    obs = np.random.default_rng(1).standard_normal((16, 9)).astype(np.float32)
    with torch.no_grad():
        np.testing.assert_allclose(learner.policy(torch.from_numpy(obs)).numpy(),
                                   np.asarray(pmsm_jax.policy(learner.state["actor"], obs)),
                                   atol=1e-6)
    assert parameters(learner.policy) != parameters(reference.policy)


@pytest.mark.parametrize("algorithm", ALGORITHMS)
def test_checkpoint_round_trip(algorithm, tmp_path):
    source = pair(algorithm, seed=1)[1]
    source.update(filled_replay(source), np.random.default_rng(0), 4)
    source.save(tmp_path)
    expected = {"network.pt", "critic.pt"} | ({"critic2.pt"} if algorithm == "pmsm_td3" else set())
    assert {p.name for p in tmp_path.iterdir()} == expected
    target = pair(algorithm, seed=2)[1]
    assert difference(values(target, "actor"), values(source, "actor")) > 0
    assert set(target.load_checkpoint(tmp_path)) == expected
    for name in network_names(algorithm):
        # The targets restart at the loaded networks, as in the PyTorch learner.
        loaded = name.removesuffix("_target")
        assert difference(values(target, name), values(source, loaded)) == 0.0, name
    with pytest.raises(FileNotFoundError, match=r"lacks network\.pt"):
        target.load_checkpoint(tmp_path / "missing")
    # The files are the state dicts the PyTorch learner writes.
    reference = LEARNERS[algorithm](ARGS)
    reference.load_checkpoint(tmp_path)
    assert difference(values(reference, "actor"), values(source, "actor")) == 0.0


def test_checkpoint_needs_the_critics_of_the_algorithm(tmp_path):
    pair("pmsm_ddpg")[1].save(tmp_path)
    with pytest.raises(FileNotFoundError, match=r"lacks critic2\.pt"):
        pair("pmsm_td3")[1].load_checkpoint(tmp_path)


def test_actor_csv_in_uz_nn_order_gives_the_same_network_as_the_pytorch_learner(tmp_path):
    csv_actor(tmp_path / "actor")
    reference, learner = pair("pmsm_ddpg")
    assert learner.load_actor_csv(tmp_path / "actor") == reference.load_actor_csv(
        tmp_path / "actor")
    for name in ("actor", "actor_target"):
        assert difference(values(reference, name), values(learner, name)) == 0.0
    csv_actor(tmp_path / "small", hidden=32)
    with pytest.raises(ValueError, match="do not fit"):
        learner.load_actor_csv(tmp_path / "small")
    with pytest.raises(FileNotFoundError, match="holds no actor"):
        learner.load_actor_csv(tmp_path / "missing")


def random_transitions(rng, count):
    return (rng.standard_normal((count, 9), dtype=np.float32),
            rng.uniform(-1, 1, (count, 2)).astype(np.float32),
            rng.standard_normal(count, dtype=np.float32),
            rng.standard_normal((count, 9), dtype=np.float32), np.zeros(count, np.float32))


def test_replay_mirror_follows_the_ring_buffer_with_only_the_new_transitions():
    rng = np.random.default_rng(0)
    replay = pmsm.ReplayBuffer(50)
    mirror = pmsm_jax.ReplayMirror(chunk_rows=16)
    # Less than a chunk, several chunks, across the end of the ring, nothing, more than the
    # capacity (of which only the newest 50 are left to copy).
    for count, copied in ((5, 5), (30, 30), (40, 40), (0, 0), (120, 50)):
        replay.extend(*random_transitions(rng, count))
        rows = np.asarray(mirror.sync(replay))
        assert mirror.copied == copied
        expected = np.column_stack([getattr(replay, name) for name in replay.COLUMNS])
        np.testing.assert_array_equal(rows, expected)
    other = pmsm.ReplayBuffer(50)
    other.extend(*random_transitions(rng, 7))
    np.testing.assert_array_equal(np.asarray(mirror.sync(other))[:7, :9], other.obs[:7])
    assert mirror.copied == 7


def test_growing_replay_and_other_step_counts_do_not_compile_again():
    _, learner = pair("pmsm_ddpg")
    rng = np.random.default_rng(0)
    replay = pmsm.ReplayBuffer(5000, 48)
    replay.extend(*random_transitions(rng, 10))
    learner.update(replay, rng, 3)
    run = pmsm_jax.compiled_update("pmsm_ddpg", 48, True)
    assert run._cache_size() == 1
    for count, steps in ((100, 7), (3000, 50), (4000, 1)):
        replay.extend(*random_transitions(rng, count))
        learner.update(replay, rng, steps)
    assert run._cache_size() == 1


def test_updates_draw_from_the_whole_buffer_and_only_from_it():
    """A critic trained on transitions of reward 1 without successor learns Q = 1; rows of
    the buffer that are not filled yet (zeros) would pull it to 0."""
    _, learner = pair("pmsm_ddpg")
    rng = np.random.default_rng(0)
    obs, action, _, next_obs, _ = random_transitions(rng, 200)
    replay = pmsm.ReplayBuffer(100_000, 64)
    replay.extend(obs, action, np.ones(200, np.float32), next_obs, np.ones(200, np.float32))
    learner.update(replay, rng, 600, train_actor=False)
    with torch.no_grad():
        q = learner.critic(torch.from_numpy(np.column_stack((obs, action))))
    assert float((q - 1).abs().mean()) < 0.05


@pytest.mark.parametrize("algorithm", ALGORITHMS)
def test_sweep_training_runs_with_the_jax_backend_and_can_be_continued(
        algorithm, tmp_path, monkeypatch):
    """The unchanged trainer: uploads, BestActor, checkpoint, replay file and export."""
    monkeypatch.setattr(pmsm, "SWEEP_SETPOINT_STEPS", 10)
    monkeypatch.setattr(pmsm, "SWEEP_STEPS", 200)
    first, second = tmp_path / "first", tmp_path / "second"
    first.mkdir()
    second.mkdir()
    options = {"algorithm": algorithm, "mode": "sweep", "backend": "jax", "gradient_steps": 300,
               "sweep_speeds": (0.0, 100.0)}
    with patch("train_pt1_live.continuous_recording", fake_recording), patch(
            "update_parameters_prototype.uz_nn_update_weights") as upload:
        # The evaluation of pass 2 (episodes 7 and 8) trips: back to the actor of pass 1.
        pmsm_bench.run_pmsm_training(run_arguments(first, passes=2, **options),
                                     FakeBoard(trips={7}))
        uploaded = upload.call_args.args[1]
        pmsm_bench.run_pmsm_training(run_arguments(second, checkpoint=first, **options),
                                     FakeBoard())
    log = progress(first)
    # Never more updates than transitions: the first episode has 199.
    assert [entry["gradient_steps"] for entry in log] == [199, 300, 300, 300]
    assert all(np.isfinite(entry["critic_loss"]) for entry in log)
    assert json.loads((first / "evaluation.json").read_text())["evaluated"] == "pass 1"
    learner = learner_class(algorithm, "jax")(run_arguments(first))
    files = learner.load_checkpoint(first)
    assert set(files) == {p.name for p in first.glob("*.pt")}
    assert learner.load_checkpoint(first / "best") == files
    # The actor of pass 1 is the checkpoint, the last upload and the export.
    assert uploaded == parameters(learner.policy)
    exported = np.loadtxt(first / "export" / "layer1_weights.csv", delimiter=",")
    np.testing.assert_allclose(exported, parameters(learner.policy)[0]["weights"], rtol=1e-6)
    # The continued run starts with the replay transitions of the first one.
    assert progress(second)[0]["transitions"] == log[-1]["transitions"] + 199
