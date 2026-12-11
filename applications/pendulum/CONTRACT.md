# Pendulum-on-cart: interface contract (feature/pendulum26)

This file fixes the interfaces between the three parts that are developed in parallel:

* **sim**: MuJoCo / MJX model, JAX DDPG, exploration noise, fast and watch training (`applications/pendulum/`).
* **fw**: R5 firmware: FOC, encoders, bring-up modes, catch controller, RL episode sequencer (`vitis/software/Baremetal/src/uz/uz_pendulum/`, `sw/pendulum_app.c`).
* **uz**: host trainer for the real bench (`applications/pendulum/train_uz.py`).

Numbers live in `pendulum_params.json` (mirrored by `uz_pendulum_params.h`). Change both together.

## 1. Conventions

* `x` [m]: cart position, +x to the right, `x = 0` axis middle. `theta` [rad]: 0 upright, pi hanging, wrapped to (-pi, pi].
  Bob position `(x + l sin theta, l cos theta)`. Positive `iq` accelerates the cart to +x.
* Observation (6 floats, agent rate 100 Hz):
  `[sin theta, cos theta, x/0.35, x_dot/3.0, theta_dot/15.0, a_prev]`, `a_prev` = action applied in the previous agent step (after noise, clipped), 0 at the episode start.
* Action `a` in [-1, 1] -> `iq_ref = a * iq_rl_max` (send field `PD-Iq-Max`, default `limits.iq_rl_max_A` = 6 A; raised from 4 A because 4 A cannot swing up the nominal plant within ±0.35 m), `id_ref = 0`.
* Firmware and simulation compute the observation identically (`uz_pendulum_observe()` / `pendulum.obs.observe()`).

## 2. Reward and termination (host only, `applications/pendulum/pendulum/reward.py`)

Single implementation used by sim training and by `train_uz.py`, operating on (obs_k, a_k, obs_k+1):

```
upright  = 0.5 * (1 + cos theta')          # 0 hanging .. 1 upright
centered = exp(-(x'/0.15)^2)
r = upright * (0.5 + 0.5 * centered)
    - 0.02 * (x'/0.35)^2
    - 0.002 * (theta_dot'/15)^2 * upright   # calm when up
    - 0.01 * a^2
    - 0.05 * (x_dot'/1.5)^2                 # reward.speed_weight: gentle swing-up
    - 0.05 * (a - a_prev)^2                 # reward.action_rate_weight: smooth current
terminal (done=1, r += -100): |x'| > 0.35 m  or |theta_dot'| > 20 rad/s
    or |x_dot'| > 1.5 m/s                   # limits.x_dot_max_m_s
    or x'*x_dot' > 0 and |x'| + x_dot'^2/(2*15) > 0.35   # limits.brake_decel_m_s2: cannot stop in x_soft
truncation (done=0, bootstrap): step 800 reached
```

## 3. Learner / export API (`applications/pendulum/pendulum/`)

```python
from applications.pendulum.pendulum import params, ddpg, export, noise, reward, obs
P = params.load()                                  # dict of pendulum_params.json
agent = ddpg.DDPG.create(P, seed, **hyper)         # actor 6-64-64-1 tanh, critic 7-256-256-1
agent.act(obs_batch) -> actions (deterministic)    # jit
agent = agent.update(batch, n_steps)               # jit, lax.fori_loop over minibatches
ddpg.save_checkpoint(agent, path) / ddpg.load_checkpoint(path)   # .npz (+ json meta)
buf = ddpg.ReplayBuffer(capacity, obs_dim=6, act_dim=1)  # numpy ring, sample() -> jnp batch
export.actor_layers(agent) -> list[(W[in,out], b[out])]   # uz_nn order (weights.flatten() == firmware layout)
export.write_csv(agent, dir)                        # layerN_weights.csv / layerN_bias.csv
export.block_payload(agent) -> bytes                # float32 little-endian, layer by layer, W then b
noise.Gaussian(sigma), noise.Song(bin_path, sigma)  # .sample(n_steps) at 100 Hz; Song = every 100th frame of a 10 kHz convert_music.py .bin
```

## 4. Firmware modes (send field `PD-Mode`, applied on change, only while no episode runs)

| PD-Mode | name | power stage | what it does |
|---|---|---|---|
| 0 | IDLE | off (tristate) | measurements only |
| 1 | OFFSET_ID | on | motor lies on bench: `uz_encoder_offset_estimation` spins it, result -> `pd_theta_offset` (used afterwards) |
| 2 | CHECK_CART | off | move cart by hand: compare `x` (linear encoder) and `x_motor` (motor encoder, 78 mm/rev) |
| 3 | CHECK_PENDULUM | off | move pendulum by hand: shows `theta`, `theta_dot`, index flag |
| 4 | SPEED | on | speed control of the motor, reference `PD-n-Ref` [rpm] (bring-up of current/speed loop) |
| 5 | AUTO_HOME | on | drive towards -x with `|iq| <= home_current`, detect stall, set `x = -stroke/2`, then CATCH to x=0 |
| 6 | CATCH | on | non-RL: position P -> speed PI -> iq; `n_ref += -K_angle*sin(theta)` damping, target `PD-x-Ref` (default 0), pendulum hangs (stable equilibrium) |
| 7 | RL | on | episode sequencer (section 5) |

Buttons: `My_Button_1` = set x zero here (manual zero, IDLE/CHECK modes), `My_Button_2` = set pendulum angle zero (pendulum hanging at rest -> theta = pi),
`My_Button_9` = start RL episode(s) (same as `PD-Run`), `My_Button_10` = abort episode, `My_Button_11` / `My_Button_12` = NN field upload begin / finish (from the RL branch).

Safety (all modes with power stage on): `|x| > 0.43` m -> `ultrazohm_state_machine_set_stop(true)`; phase current > 10 A or U_dc > 60 V -> stop;
RL: `|x| > 0.35` or `|theta_dot| > 20` (every ISR), speed limit (at agent steps, section 2) -> terminate episode (iq = 0 for 1 agent step, then CATCH).
Encoder plausibility: if `|x - x_motor| > 0.02` m while power is on -> stop (belt slip / encoder fault).

## 5. RL episode sequencer (mode 7)

States (`pd_seq`): 0 IDLE, 1 RESET (CATCH to x=0, hanging), 2 SETTLE (wait until `|x|<5 mm, |x_dot|<5 mm/s, |theta-pi| < 0.03, |theta_dot| < 0.05` for 0.5 s),
3 RUN, 4 DONE, 5 TERMINATED, 6 ABORTED.

`PD-Run`: 1 = one training episode (noise on), 2 = one evaluation episode (noise off), 3 = deploy loop (eval episodes back-to-back until `My_Button_10`).
The sequencer goes RESET -> SETTLE -> RUN; in RUN every 100th ISR: observe -> actor -> noise -> clip -> iq_ref, step counter `pd_sample` 1..800.
After RUN -> DONE/TERMINATED -> RESET (catch) automatically; the host waits for `pd_seq` in {DONE, TERMINATED} then reads the recording.

Exploration (training episodes only), as on `feature/uz_m4inverter_4machines_rl`:
`RL-Explore` 0 = gaussian `sigma*N(0,1)` (xorshift32 + Box-Muller, `RL-Seed`), 4+n = baked song n, 1000 = block-loaded song;
`DDPG-Noise` = sigma. The song player advances every ISR, the agent uses the current `.direct` frame every 100th ISR. The song position carries over.

## 6. JavaScope (40 channels, 10 kHz, every ISR is logged)

Agent-step quantities are held for the 100 ISRs of a step; the host keeps the first row of every new `pd_sample`.

| slot | JSO name | meaning |
|---|---|---|
| 1 | JSO_pd_sample | agent step 1..800 in RUN, else 0 |
| 2 | JSO_pd_episode | episode counter |
| 3-8 | JSO_pd_obs0..5 | observation used for the action of this step |
| 9 | JSO_pd_action | applied action (after noise and clip), [-1,1] |
| 10 | JSO_pd_actor | actor output before noise |
| 11 | JSO_pd_noise | noise added |
| 12 | JSO_pd_sigma | noise sigma |
| 13 | JSO_pd_seq | sequencer state |
| 14 | JSO_pd_term | termination code (0 none, 1 x limit, 2 theta_dot limit, 3 aborted, 4 trip, 5 speed limit) |
| 15 | JSO_pd_isr | 16-bit ISR counter (gap check) |
| 16 | JSO_pd_mode | PD-Mode |
| 17 | JSO_pd_x | cart position [m] |
| 18 | JSO_pd_x_dot | cart speed [m/s] |
| 19 | JSO_pd_theta | pendulum angle [rad] |
| 20 | JSO_pd_theta_dot | [rad/s] |
| 21 | JSO_pd_x_motor | cart position from motor encoder [m] |
| 22 | JSO_pd_n_motor | motor speed [rpm] |
| 23 | JSO_pd_iq_ref | |
| 24 | JSO_pd_iq | |
| 25 | JSO_pd_id | |
| 26 | JSO_pd_ud | |
| 27 | JSO_pd_uq | |
| 28 | JSO_pd_vdc | |
| 29-31 | JSO_pd_ia/ib/ic | |
| 32 | JSO_pd_theta_el | electrical angle used by FOC |
| 33 | JSO_pd_theta_offset | electrical offset (estimated / set) |
| 34 | JSO_pd_n_ref | speed reference (catch / speed mode) |
| 35 | JSO_pd_x_ref | position reference |
| 36-40 | JSO_nn_update_* | weight-upload feedback (unchanged from the RL branch) |

## 7. Send fields (names exactly as in `javascope.h`, used by `Client.set_variable`)

| # | name | meaning |
|---|---|---|
| 1 | PD-Mode | section 4 |
| 2 | PD-x-Ref | catch target [m] |
| 3 | PD-n-Ref | speed mode reference [rpm] |
| 4 | PD-Iq-Max | RL action scale [A] |
| 5 | PD-Kp-Pos | catch position gain [rpm/m] |
| 6 | PD-K-Angle | catch pendulum damping [rpm] |
| 7 | PD-Offset | manual electrical offset [rad] (NaN/0 = keep estimated) |
| 8 | PD-Home-Iq | auto-home current [A] |
| 9-20 | spare | |
| 21-25 | NN-Layer, NN-Type, NN-Index, NN-Value, NN-Target | field weight upload (RL branch) |
| 26 | DDPG-Noise | sigma |
| 27 | PD-Run | section 5 |
| 28 | RL-Seed | |
| 29 | PD-Episode-Steps | default 800 |
| 30 | RL-Explore | |
| 31 | spare | |
| 32 | RL-Song-Time | |

Weight upload: block transfer target 4 (`pendulum_actor`, 6-64-64-1, payload = `export.block_payload`), song = target 16 (from the RL branch).

## 8. Plant API shared by watch mode and the fake UZ (`applications/pendulum/pendulum/plant.py`, owned by sim)

```python
from applications.pendulum.pendulum import plant
pp = plant.PlantParams.nominal(P)            # dataclass: masses, friction, armature, kt, current tau, ...
pp = plant.PlantParams.sample(P, rng)        # domain randomisation (numpy Generator)
cp = plant.CpuPlant(P, pp)                   # plain mujoco, model/data exposed as cp.model / cp.data
cp.reset(x=0.0, theta=np.pi, x_dot=0.0, theta_dot=0.0)
cp.step_agent(iq_ref)                        # one 10 ms agent step = 10 physics substeps incl. current lag
cp.step_isr(iq_ref)                          # one 0.1 ms ISR step (for the fake UZ at 10 kHz; substeps the 1 ms physics)
cp.state() -> (x, x_dot, theta, theta_dot)   # theta wrapped (-pi, pi]
cp.iq                                         # actual current after the lag
obs.observe(x, x_dot, theta, theta_dot, a_prev, P) -> np.ndarray(6)   # same formula as the firmware
```

MJX vectorised environment (fast mode) lives in `pendulum/mjx_env.py` and must reproduce `CpuPlant.step_agent`
within numerical tolerance for identical parameters (tested in `tests/test_plant_equivalence.py`).
