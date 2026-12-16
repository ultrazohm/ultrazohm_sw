"""Experiments on the trips at the start of a sweep training, on fast_sim.

Usage: python trip_study.py [--x-option value ...] [trainer options]
Experimental options (host side only, not part of the trainer):
  --x-first-ref A,K     reference range A (in A) for the first K episode attempts of the run
  --x-int-scale S       the host networks see the integrated-error observations divided by S;
                        the scale is folded into the uploaded first layer, so the board computes
                        the same function
  --x-speed-ramp R,T    during training episodes the DUT speed follows a triangle of +/- R rpm
                        around the episode speed with period T seconds
  --x-actor-steps N,K   only N of the updates of each of the first K training calls move the actor
  --x-int-scale-actor S / --x-int-scale-critic S   as --x-int-scale, for one network only
  --x-trip-updates N    only N updates after a tripped episode
  --x-eval-speeds LIST  speeds of the evaluation, when they differ from the training schedule
  --x-free-shaft J,C,V  inertia J (kg m^2), Coulomb friction C (Nm) and viscous friction V
                        (Nm s/rad) of the free shaft of --free-shaft (default 3.06e-4,0.04,4e-5)
"""
import copy
import sys

import numpy as np

import fast_sim


def take(argv, name):
    if name in argv:
        index = argv.index(name)
        value = argv[index + 1]
        del argv[index:index + 2]
        return value
    return None


def main(argv):
    argv = list(argv)
    first_ref = take(argv, "--x-first-ref")
    int_scale = take(argv, "--x-int-scale")
    speed_ramp = take(argv, "--x-speed-ramp")
    actor_steps = take(argv, "--x-actor-steps")
    eval_speeds = take(argv, "--x-eval-speeds")
    trip_updates = take(argv, "--x-trip-updates")
    int_scale_actor = take(argv, "--x-int-scale-actor")
    int_scale_critic = take(argv, "--x-int-scale-critic")
    free_shaft = take(argv, "--x-free-shaft")

    def setup(sim, modules):
        import ctypes

        import torch

        if free_shaft is not None:
            sim.lib.sim_set_free_shaft.argtypes = [ctypes.c_float] * 3
            sim.lib.sim_set_free_shaft.restype = None
            sim.lib.sim_set_free_shaft(*(float(x) for x in free_shaft.split(",")))

        bench = modules.pmsm_bench
        init = bench.Trainer.__init__

        def trainer_init(self, *args, **kwargs):
            init(self, *args, **kwargs)
            if trip_updates is not None:
                learn = self.learn
                full = self.args.gradient_steps

                def learn_less_after_trip(episodes, **options):
                    self.args.gradient_steps = int(trip_updates) if episodes[-1].tripped else full
                    try:
                        return learn(episodes, **options)
                    finally:
                        self.args.gradient_steps = full

                self.learn = learn_less_after_trip
            if first_ref is not None:
                limit, count = (float(x) for x in first_ref.split(","))
                prepare = self.prepare
                calls = [0]

                def limited_prepare(*a, **k):
                    if calls[0] < count:
                        self.reference_limit = limit
                    calls[0] += 1
                    return prepare(*a, **k)

                self.prepare = limited_prepare
            if int_scale_actor is not None or int_scale_critic is not None:
                # The replay holds the critic's scaling; a fixed first layer of the actor
                # converts it to the actor's scaling. Upload folds the actor's scaling in.
                from torch import nn

                class Scale(nn.Module):
                    def __init__(self, factor):
                        super().__init__()
                        self.register_buffer("factor", torch.from_numpy(factor))

                    def forward(self, x):
                        return x * self.factor

                critic_scale = np.ones(9, dtype=np.float32)
                critic_scale[[1, 3]] = 1.0 / float(int_scale_critic or 1)
                actor_scale = np.ones(9, dtype=np.float32)
                actor_scale[[1, 3]] = 1.0 / float(int_scale_actor or 1)
                learner = self.learner
                learner.actor = nn.Sequential(Scale(actor_scale / critic_scale), *learner.actor)
                learner.actor_optimizer = torch.optim.Adam(
                    learner.actor.parameters(), lr=self.args.actor_learning_rate)
                learner.sync_targets()
                transitions = learner.transitions

                def critic_scaled(episode):
                    obs, action, reward, next_obs, done = transitions(episode)
                    return obs * critic_scale, action, reward, next_obs * critic_scale, done

                learner.transitions = critic_scaled
                upload = self.upload

                def actor_folded_upload(policy=None):
                    policy = copy.deepcopy(learner.policy if policy is None else policy)
                    linear = [layer for layer in policy if isinstance(layer, nn.Linear)]
                    with torch.no_grad():
                        if isinstance(policy[0], Scale):
                            linear[0].weight.mul_(torch.from_numpy(actor_scale))
                    return upload(nn.Sequential(*[m for m in policy if not isinstance(m, Scale)]))

                self.upload = actor_folded_upload
            if int_scale is not None:
                scale = np.ones(9, dtype=np.float32)
                scale[[1, 3]] = 1.0 / float(int_scale)
                transitions = self.learner.transitions

                def scaled(episode):
                    obs, action, reward, next_obs, done = transitions(episode)
                    return obs * scale, action, reward, next_obs * scale, done

                self.learner.transitions = scaled
                upload = self.upload

                def folded_upload(policy=None):
                    policy = copy.deepcopy(self.learner.policy if policy is None else policy)
                    with torch.no_grad():
                        policy[0].weight.mul_(torch.from_numpy(scale))
                    return upload(policy)

                self.upload = folded_upload
            if actor_steps is not None:
                steps, count = (int(x) for x in actor_steps.split(","))
                learner = self.learner
                update = learner.update
                calls = [0]

                def limited_update(replay, rng, total, **k):
                    if calls[0] < count and total > steps:
                        calls[0] += 1
                        update(replay, rng, total - steps, train_actor=False)
                        return update(replay, rng, steps)
                    calls[0] += 1
                    return update(replay, rng, total, **k)

                learner.update = limited_update

        bench.Trainer.__init__ = trainer_init
        if eval_speeds is not None:
            modules.args.sweep_speeds = tuple(float(x) for x in eval_speeds.split(","))
        if speed_ramp is not None:
            amplitude, period = (float(x) for x in speed_ramp.split(","))
            state = {"base": None}
            names = sim.names

            def ramp(sim_, samples):
                """While a training episode runs, the DUT speed follows a sine around the
                speed the episode started at; it starts and ends at that speed."""
                if "JSO_pmsm_state" not in names or sim_.count == sim_.first:
                    return
                row = sim_.buffer[sim_.count - sim_.first - 1]
                running = (row[names.index("JSO_pmsm_state")] == 1
                           and row[names.index("JSO_pmsm_mode")] in (3, 5))
                if not running:
                    state["base"] = None
                    return
                if state["base"] is None:
                    state["base"] = float(row[names.index("JSO_pmsm_speed_rpm")])
                seconds = float(row[names.index("JSO_pmsm_sample")]) / 10000.0
                target = state["base"] + amplitude * np.sin(2 * np.pi * seconds / period)
                # DUT speed -> prime mover reference (face to face).
                sim_.queue.append((sim_.variable["speed_ref_prime_mover"], -float(target)))

            sim.before_advance = ramp

    fast_sim.run(argv, setup)


if __name__ == "__main__":
    main(sys.argv[1:])
