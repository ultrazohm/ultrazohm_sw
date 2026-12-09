"""Host training contract checks; no UltraZohm connection required."""
import random
import re
from types import SimpleNamespace

import numpy as np
import polars as pl
import pytest
import torch

from evaluate_pt1 import POLICIES, evaluate
from learners import LEARNERS
from pt1_learner import (
    DDPG_CHANNELS, DQN_CHANNELS, ddpg_transitions, dqn_transitions,
    layer_shapes, make_ddpg_actor, make_ddpg_critic, make_dqn_network, parameters,
    soft_update, train_ddpg, train_dqn,
)
from update_parameters_prototype import (
    EXAMPLES, ROOT, feedback_slots, network_info, read_parameters_from_csv,
)

FIXTURES = ROOT / "vitis/software/Baremetal/test/uz/uz_exported_actor/fixtures"


def batch(algorithm="dqn", exploration=0.05):
    """One intact firmware batch for the given actor, as collect_replay returns it."""
    k = np.arange(3000)
    # Cross both the float32 consecutive-integer limit and a 16-bit limb wrap.
    counter = np.uint64(2**48 + 65500) + k.astype(np.uint64)
    dqn = algorithm == "dqn"
    channels = (*(DQN_CHANNELS if dqn else DDPG_CHANNELS), "time", "done")
    fields = {name: np.zeros(3000, dtype=np.float32) for name in channels}
    fields.update(actor=np.full(3000, 1.0 if dqn else 2.0), time=k,
                  episode=k // 500 + 1, episode_k=k % 500, done=(k % 500 == 499),
                  reference=np.ones(3000), reward=-np.ones(3000))
    fields["epsilon" if dqn else "noise_sigma"] = np.full(3000, np.float32(exploration))
    fields.update({f"isr_{i}": (counter >> (16*i)) & 65535 for i in range(4)})
    return pl.DataFrame({f"JSO_pt1_{name}": values for name, values in fields.items()})


def forward(layers, obs, output_activation):
    """uz_nn reference inference from exported parameter lists."""
    result = obs.copy()
    for i, layer in enumerate(layers):
        weight = np.asarray(layer["weights"], dtype=np.float32).reshape(result.shape[1], -1)
        result = result @ weight + np.asarray(layer["bias"], dtype=np.float32)
        result = np.maximum(result, 0) if i < len(layers) - 1 else output_activation(result)
    return result


def load_export(network, target):
    """Load a bundled uz_nn CSV export into a PyTorch policy."""
    linear = [m for m in network if isinstance(m, torch.nn.Linear)]
    for module, layer in zip(linear, read_parameters_from_csv(EXAMPLES / f"pt1_{target}"),
                             strict=True):
        weights = np.asarray(layer["weights"], dtype=np.float32)
        module.weight.data = torch.from_numpy(
            weights.reshape(module.in_features, module.out_features).T.copy())
        module.bias.data = torch.tensor(layer["bias"], dtype=torch.float32)
    return network


def trace(target):
    text = (FIXTURES / f"pt1_{target}_trace.h").read_text()
    rows = re.findall(r"\{([^{}]+)\}", text.split("=", 1)[1])
    return np.array([[float(v.strip().rstrip("f")) for v in row.split(",")] for row in rows],
                    dtype=np.float32)


# --------------------------------------------------------------------------- DQN

def test_complete_batch_with_exact_counter_and_terminal_next_observation():
    data = batch().with_columns(pl.when(pl.col("JSO_pt1_done") == 1)
                               .then(0.25).otherwise(0.0).alias("JSO_pt1_next_y"))
    replay = dqn_transitions(data, 0.05)
    assert len(replay) == 3000
    np.testing.assert_array_equal(replay[499][3], [0.25, 1.0])
    np.testing.assert_array_equal(replay[500][0], [0.0, 1.0])


@pytest.mark.parametrize("kind", ["missing", "duplicate", "gap", "action", "epsilon",
                                  "alignment", "other_actor"])
def test_reject_invalid_data(kind):
    data = batch()
    if kind == "missing":
        data = data.slice(1)
    elif kind == "duplicate":
        data = pl.concat([data.head(2999), data.tail(1), data.tail(1)])
    else:
        column, value = {"gap": ("isr_0", 0), "action": ("action_index", 3),
                         "epsilon": ("epsilon", 0), "alignment": ("next_y", 1),
                         "other_actor": ("actor", 2)}[kind]
        data = data.with_columns(pl.lit(value).alias(f"JSO_pt1_{column}"))
    with pytest.raises(ValueError):
        dqn_transitions(data, 0.05)


def test_export_order_reproduces_pytorch_and_training_updates_weights():
    torch.manual_seed(1)
    network = make_dqn_network()
    obs = np.array([[0.3, -0.7]], dtype=np.float32)
    np.testing.assert_allclose(forward(parameters(network), obs, lambda x: x),
                               network(torch.from_numpy(obs)).detach().numpy(), atol=1e-7)
    target = make_dqn_network()
    target.load_state_dict(network.state_dict())
    before = network[0].weight.detach().clone()
    optimizer = torch.optim.Adam(network.parameters(), lr=1e-4)
    updates, loss = train_dqn(network, target, optimizer, dqn_transitions(batch(), 0.05),
                              random.Random(1), 10, 0)
    assert updates == 10 and np.isfinite(loss)
    assert not torch.equal(before, network[0].weight)
    for a, b in zip(network.parameters(), target.parameters(), strict=True):
        assert torch.equal(a, b)


# -------------------------------------------------------------------------- DDPG

def ddpg_batch(sigma=0.1):
    k = np.arange(3000)
    return batch("ddpg", sigma).with_columns(
        pl.Series("JSO_pt1_action_value", np.sin(k / 50.0).astype(np.float32)))


def test_ddpg_transitions_keep_the_continuous_applied_action():
    replay = ddpg_transitions(ddpg_batch(), 0.1)
    assert len(replay) == 3000
    obs, action, reward, next_obs = replay[7]
    assert action.shape == (1,) and action.dtype == np.float32
    assert action[0] == np.float32(np.sin(7 / 50.0))
    assert reward == -1.0
    np.testing.assert_array_equal(obs, [0.0, 1.0])


@pytest.mark.parametrize("kind", ["sigma", "range", "gap", "dqn_actor"])
def test_ddpg_rejects_invalid_data(kind):
    data = ddpg_batch()
    if kind == "sigma":
        data = data.with_columns(pl.lit(0.0).alias("JSO_pt1_noise_sigma"))
    elif kind == "range":
        data = data.with_columns(pl.lit(1.5).alias("JSO_pt1_action_value"))
    elif kind == "gap":
        data = data.with_columns(pl.lit(0).alias("JSO_pt1_isr_0"))
    else:
        data = data.with_columns(pl.lit(1.0).alias("JSO_pt1_actor"))
    with pytest.raises(ValueError):
        ddpg_transitions(data, 0.1)


def test_ddpg_export_order_matches_firmware_layout_and_tanh_output():
    torch.manual_seed(1)
    actor = make_ddpg_actor()
    assert layer_shapes(actor) == [(x["inputs"], x["neurons"])
                                   for x in network_info("ddpg")["layers"]]
    obs = np.array([[0.3, -0.7], [-2.0, 4.0]], dtype=np.float32)
    np.testing.assert_allclose(forward(parameters(actor), obs, np.tanh),
                               actor(torch.from_numpy(obs)).detach().numpy(), atol=1e-6)


def test_ddpg_training_updates_actor_critic_and_soft_targets():
    torch.manual_seed(1)
    actor, critic = make_ddpg_actor(), make_ddpg_critic()
    actor_target, critic_target = make_ddpg_actor(), make_ddpg_critic()
    actor_target.load_state_dict(actor.state_dict())
    critic_target.load_state_dict(critic.state_dict())
    before = [m[0].weight.detach().clone() for m in (actor, critic, actor_target)]
    critic_loss, actor_loss = train_ddpg(
        actor, critic, actor_target, critic_target,
        torch.optim.Adam(actor.parameters(), lr=1e-3),
        torch.optim.Adam(critic.parameters(), lr=1e-3),
        ddpg_transitions(ddpg_batch(), 0.1), random.Random(1), 10)
    assert np.isfinite(critic_loss) and np.isfinite(actor_loss)
    for old, new in zip(before, (actor, critic, actor_target), strict=True):
        assert not torch.equal(old, new[0].weight)
    # Polyak targets trail the online networks instead of copying them.
    assert not torch.equal(actor_target[0].weight, actor[0].weight)


def test_soft_update_moves_target_by_tau():
    source, target = torch.nn.Linear(1, 1), torch.nn.Linear(1, 1)
    source.weight.data.fill_(1.0)
    target.weight.data.fill_(0.0)
    soft_update(target, source, tau=0.25)
    assert target.weight.item() == pytest.approx(0.25)


def test_learners_fit_the_javascope_slots_and_differ_in_actor_and_exploration():
    dqn = LEARNERS["dqn"](SimpleNamespace())
    ddpg = LEARNERS["ddpg"](SimpleNamespace(noise_sigma=0.2))
    for learner in (dqn, ddpg):
        assert len(learner.channels) < feedback_slots().start  # last five: upload feedback
        assert learner.exploration_channel in learner.channels
    assert (dqn.actor_id, dqn.start_button) == (1, 4)
    assert (ddpg.actor_id, ddpg.start_button) == (2, 5)
    assert ddpg.exploration(0, 20) == ddpg.exploration(19, 20) == 0.2
    assert dqn.exploration(0, 20) == 1.0 and dqn.exploration(19, 20) == 0.05


# ---------------------------------------------- host policies vs R5 reference traces

@pytest.mark.parametrize(("algorithm", "factory"),
                         [("dqn", make_dqn_network), ("ddpg", make_ddpg_actor)])
def test_host_policy_reproduces_firmware_trace_of_bundled_export(algorithm, factory):
    assert POLICIES[algorithm][0] is factory
    rows = list(evaluate(load_export(factory(), algorithm), algorithm))
    expected = trace(algorithm)
    assert len(rows) == len(expected) == 3000
    np.testing.assert_array_equal([r["reference"] for r in rows], expected[:, 1])
    np.testing.assert_allclose([r["y"] for r in rows], expected[:, 2], atol=2e-4)
    np.testing.assert_allclose([r["action_value"] for r in rows], expected[:, 3], atol=2e-4)
