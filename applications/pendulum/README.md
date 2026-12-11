# Pendulum on a cart: DDPG swing-up (feature/pendulum26)

Swing-up and balancing of the inverted pendulum on the Festo EGC-70 belt axis (Rosner bench,
Heidrive HMD06, UltraZohm with A1 LTC2311, D1 inverter, D4 3-channel incremental encoder card).
Training runs on the host in JAX; the plant is MuJoCo (MJX for fast vectorised training);
the trained actor runs on the R5 (uz_exported_actor / uz_nn) at 100 Hz and commands `iq_ref`.

* Interfaces between simulation, firmware and host trainer: [CONTRACT.md](CONTRACT.md)
* Single source of truth for all numbers: [pendulum_params.json](pendulum_params.json)
* MuJoCo model: [model/cartpole.xml](model/cartpole.xml)

## Install

```sh
uv venv .venv --python 3.12                     # repository root
uv pip install --python .venv/bin/python -r applications/pendulum/requirements.txt
# GPU box (driver >= 525): additionally
uv pip install --python .venv/bin/python -r applications/pendulum/requirements-gpu.txt
# real bench and --fake-live: this checkout's ultrazohm_cli (40 channels, 32 send fields) and DataViewer
uv pip install --python .venv/bin/python ./ultrazohm_cli ./ultrazohm_dataviewer
.venv/bin/python -m pytest applications/pendulum/tests -q
```

JAX picks the GPU automatically when a CUDA jaxlib is installed; nothing in the code is device specific.
The development PC (driver 470 / CUDA 11.4) runs on the CPU (`An NVIDIA GPU may be present ...` is expected).

## Package layout (`applications/pendulum/pendulum/`)

| module | content |
|---|---|
| `params` | `load()` of `pendulum_params.json`, `params_hash()` (stored in checkpoints) |
| `obs` | observation `[sin θ, cos θ, x/0.35, ẋ/3, θ̇/15, a_prev]` (numpy / jax), identical to the firmware |
| `reward` | reward + termination incl. speed limit (CONTRACT §2), numpy / jax |
| `plant` | `PlantParams.nominal/sample` (domain randomisation), `CpuPlant` (plain MuJoCo, `step_agent`, `step_isr`) |
| `mjx_env` | `MjxEnv`: per-env randomised batched `mjx.Model`, `rollout()` = episode segments in one `lax.scan` with the actor inside (resumable state); `evaluate()` |
| `ddpg` | JAX DDPG / TD3 (actor 6-64-64-1 tanh, critic 7-256-256-1 with optional LayerNorm, optax Adam, soft targets), `ReplayBuffer`, `save/load_checkpoint` |
| `noise` | `Gaussian`, `Song` (convert_music `.bin`, every 100th 10 kHz frame, replaces the gaussian), `sigma_schedule` |
| `export` | uz_nn CSVs, `actor_block.bin` (block transfer target 4), reference uz_nn forward |

### Parameter changes vs. Rosner's Simulink values (feasibility study)

An energy-pumping controller and a DDPG agent cannot swing up the plant with the first parameter set
(pendulum damping 0.0086 N·m·s, cart viscous 10 N·s/m, 4 A): the pendulum damping drains the 0.37 J needed
for the swing-up in < 1 s. Changed in `pendulum_params.json`:

* `pendulum_damping` 0.0086 → **0.0015** N·m·s (old firmware waited 15 s for the hanging pendulum to settle
  and needed active damping → low natural damping; identify with a free swing in CHECK_PENDULUM),
* `cart_viscous` 10 → **3** N·s/m, `cart_coulomb` 4 → **3** N (Rosner PA2: breakaway at 0.5 A after the
  mechanical fix = 3.1 N with kt = 0.076),
* `limits.iq_rl_max_A` 4 → **6 A** (4 A ≈ 24 N cannot swing up the nominal plant within ±0.35 m; 6 A ≈ 37 N;
  motor Imax 10.8 A, phase-current trip 10 A). An LQR balances nominal, kt −40 % and 6 N Coulomb plants.

### Plant model and domain randomisation

`cartpole.xml`: slide joint `cart` (damping = viscous, frictionloss = Coulomb, armature = reflected drive +
belt mass, hard stops ±0.425 m), hinge `pole` (θ = 0 upright), actuator `drive` = belt force.
The drive model is `iq += α (iq_ref − iq)` per 1 ms physics step (current-loop time constant τ),
`F = kt · iq · 2/d`. Randomised per episode (`PlantParams.sample`, `--dr-scale` shrinks all ranges):

| quantity | nominal | range |
|---|---|---|
| cart mass | 0.414 kg | ±20 % |
| extra reflected mass (belt, pulleys) | 0.096 kg | +0 … 1.0 kg |
| cart viscous friction | 3 N·s/m | 1 … 15 (log-uniform) |
| cart Coulomb friction | 3 N | 1 … 6 (log-uniform) |
| pendulum damping | 0.0015 N·m·s | 0.0005 … 0.005 (log-uniform) |
| pendulum Coulomb | 0.002 N·m | 0 … 0.005 |
| pendulum mass / COM | 95.8 g / 195.8 mm | ±5 % |
| kt | 0.076 N·m/A | ±40 % |
| current-loop τ | 1 ms | 0.3 … 2 ms |
| actuation delay | 0 | 0 … 3 ms |

MJX vs C MuJoCo equivalence for randomised plants: `tests/test_plant_equivalence.py`.
Solver iterations are 20 in the model (8 does not converge the friction constraints in the stick regime; 20 equals 100 to 1e-7 and is much faster in MJX).

## Fast training (simulation, no viewer)

```sh
.venv/bin/python applications/pendulum/train_sim.py --name run1                      # gaussian noise
.venv/bin/python applications/pendulum/train_sim.py --name song --exploration song --song-file demo
.venv/bin/python applications/pendulum/train_sim.py --exploration song --song-file applications/pt1/music/audio/x.mp3
.venv/bin/python applications/pendulum/train_sim.py --resume applications/pendulum/checkpoints/sim_pretrained --name ft
.venv/bin/python applications/pendulum/train_sim.py ... --export-to applications/pendulum/checkpoints/my_actor
```

The learner is DDPG (default, delivered checkpoint) with **n-step returns** (`--nstep 5`): plain 1-step
DDPG over-estimates "push into the end stop" on this task and collapses (all episodes terminate at
|x| = 0.35 m within ~0.2 s); n-step targets propagate the −100 terminal penalty fast enough to avoid that.
`--algorithm td3` (twin critics, target smoothing, delayed actor) is available for comparison; the actor and
the firmware export are identical for both.

Each iteration runs `--envs` randomised plants for one 8 s episode (on-device rollout) in segments of
`--segment-steps` agent steps; after every segment the valid transitions go to the replay buffer and
`--utd × transitions` updates follow (`--update-chunk` per jit call, never more than the buffer holds),
so the actor improves during the episode. The domain randomisation ramps from 30 % to `--dr-scale` over the
first `--dr-warmup` of the iterations; σ decays geometrically from `--noise-sigma` to `--noise-final`. Every
`--eval-every` iterations the deterministic actor is evaluated on `--eval-envs` plants (first = nominal).
Outputs in `runs/<name>/`: `progress.jsonl`, `agent.npz/.json` (+ `replay.npz`), `best/` (best evaluation,
incl. firmware export). `--cpus N` (default 4: the small networks update ~2× faster on 4 than on 32 threads)
leaves the other cores free; `--stop-success 0.95` ends a run at the first evaluation that good.

### Gentle swing-up: speed limit

The first sim actor swung up in ~1 s with cart speeds up to 4 m/s; from 4 m/s the catch controller (4 A)
needs ~0.3 m to stop, but only 0.08 m lie between x_soft and x_hard. `pendulum_params.json` therefore adds
(CONTRACT §2, identical in reward.py, the fake and the firmware sequencer, checked at agent steps):

* `limits.x_dot_max_m_s` = 1.5: the episode ends (terminal, −100) above 1.5 m/s,
* `limits.brake_decel_m_s2` = 15: it also ends when the cart moving outwards could not stop before x_soft
  with 15 m/s² (|x| + ẋ²/30 > 0.35), i.e. the speed allowed shrinks towards the ends of the rail,
* `reward.speed_weight` 0.05 · (ẋ/1.5)² and `reward.action_rate_weight` 0.05 · (a − a_prev)²: calmer motion
  and current.

Termination code 5 (`speed limit`). With these limits a saturated actor (full current from the first step)
is stopped by the catch controller inside x_hard on the fake bench instead of tripping. Override for
studies: `train_sim.py --v-max / --brake-decel / --speed-weight / --action-rate-weight / --iq-max`.

### Sample efficiency

Sim study, gentle limits, 0.8 M transition budget, success = evaluation on 32 randomised plants ≥ 95 %
(single seeds unless stated; seeds vary by about ±30 %):

| setup | transitions to ≥ 95 % | wall clock (4 cores) |
|---|---|---|
| old defaults: 64 plants, whole episodes, UTD 0.25, no speed limit (`sim_pretrained` v1) | 1.32 M | 20 min (16 threads) |
| old defaults + speed limit | not reached in 0.49 M | – |
| 8 plants, 1 s segments, LN critic, zero actor output, UTD 1, DDPG | 0.53 M | 25 min |
| same, no speed limit | 0.30 M | 15 min |
| same, TD3 (3 seeds) | 0.34 / 0.45 / 0.56 M | 15–35 min |
| same, γ = 0.995 (DDPG and TD3) | unstable, not reached | – |
| same, UTD 4, TD3 | 0.24 M | 45 min |
| **same, UTD 4, DDPG (defaults)** | **0.20 M** (seed 1: 0.29 M) | 24 min |

What made the difference, and where it comes from:

* **Learning during the episode** (1 s segments instead of 64 × 8 s per update phase): the policy changes
  every 800 transitions instead of every 51 k. Classic off-policy RL updates every step; the segments keep
  the rollout on-device.
* **Higher update-to-data ratio with a layer-normalised critic** (UTD 4; LayerNorm before every hidden ReLU,
  no affine parameters, critic only, so the firmware actor is unchanged). Literature: REDQ (Chen et al.
  2021), DroQ (Hiraoka et al. 2022), RLPD (Ball et al. 2023) and BRO (Nauman et al. 2024) show that
  normalised critics keep Q bounded at UTD ≫ 1; UTD 1–20 is common there.
* **Zero-initialised actor output** (feature/uz_m4inverter_4machines_rl `--actor-output-zero`): the first
  actor commands exactly 0 A instead of a random offset that drives the cart into the end stop.
* **Updates capped at the buffer size** (4machines `Trainer.learn`): no over-training on the first few
  hundred transitions.
* Kept: γ 0.99 (horizon ≈ 1 s at 100 Hz; Rosner's best DQN agents used 0.976–0.997, 4machines 0.95 at
  10 kHz; 0.995 was unstable here), n-step 5, batch 256, Adam 1e-4 / 1e-3, τ 0.005 (the usual DDPG/TD3
  values, Lillicrap et al. 2016 / Fujimoto et al. 2018; 4machines uses the same learning rates and τ),
  actor 6-64-64-1 (firmware), critic 256-256.

For comparison: Rosner trained DQN (5 discrete currents up to ±3.5–4 A, 2×128 ReLU, batch 64, γ 0.98–0.997)
in MATLAB with 450–750 agents × 938 episodes × 10 s per hyperparameter study and reported that only
2–42 % of the agents learnt; the on-bench C DQN of the master thesis never swung up.
The bench trainer (`train_uz.py scratch`) uses the same critic layer norm, zero actor output and the
update cap.

`Trainer` (in `train_sim.py`) exposes `on_update` callbacks and `latest_actor_layers()` (thread-safe numpy
copy) for live views. Song exploration: the `.bin` files of `applications/pt1/music/convert_music.py`
(int16 interleaved direct/quadrature, 10 kHz), any audio file (decoded with the same converter, needs ffmpeg)
or `demo` (synthetic melody, no files needed). As on the RL branch the song *replaces* the gaussian noise:
noise = σ · direct[every 100th frame], the position carries over between episodes.

## Evaluate

```sh
.venv/bin/python applications/pendulum/evaluate_sim.py applications/pendulum/checkpoints/sim_pretrained --plants 256
.venv/bin/python applications/pendulum/evaluate_sim.py CKPT --dr-scale 0.5 --csv traces.csv --json metrics.json
.venv/bin/python applications/pendulum/evaluate_sim.py CSV_DIR --actor-csv      # firmware CSVs only
```

Success = no termination, |θ| < 0.2 rad and |x| < 5 cm during the last 2 s of the episode.

## Pretrained actor

`checkpoints/sim_pretrained/` (v2, gentle): trained with the defaults (`train_sim.py`, seed 0: DDPG, UTD 4,
LN critic, 8 plants, 1 s segments, 5-step returns, σ 0.5→0.1, full domain randomisation, speed limit);
best evaluation after 40 iterations = 0.20 M transitions, ~22 min on 4 cores.

| evaluation (`evaluate_sim.py`, 256 plants, perturbed start) | success | swing-up time | max \|x\| | max \|ẋ\| | terminated |
|---|---|---|---|---|---|
| full domain randomisation (`--dr-scale 1.0`) | 96.1 % | 1.49 s | 0.27 m | 1.5 m/s | 3.5 % |
| half ranges (`--dr-scale 0.5`) | 99.6 % | 1.43 s | 0.26 m | 1.5 m/s | 0.4 % |
| nominal plant (fake bench, `deploy --fake`) | yes | 1.40 s | 0.25 m | – | – |

`checkpoints/sim_pretrained_v1_fast/` is the first actor (no speed limit: 1.3 M transitions, swing-up
0.8–1.1 s, up to 4 m/s, |x| up to 0.33 m). It violates the speed limit, i.e. with the current parameters its
episodes end with termination 5; kept for comparison in simulation only.

Watch the first real swing-ups with a hand on Stop (Rosner observed that the real bench travels further than
the simulation).

`checkpoints/sim_pretrained/`: `agent.npz/.json` (full DDPG state, can be resumed / fine-tuned on the UZ),
`layer{1,2,3}_{weights,bias}.csv` + `manifest.json` (uz_nn), `actor_block.bin` (block-transfer payload),
`eval_dr*.json`, `train_config.json`.

### Export layout (firmware)

* `layerN_weights.csv` = `W[in, out].flatten()` row-major (uz_nn: `out = in(1×n_in) · W(n_in×n_out) + b`),
  `layerN_bias.csv` = `b[out]`; activations ReLU, ReLU, tanh.
* `actor_block.bin` = little-endian float32, per layer weights then bias, layer 1 first:
  6·64+64 + 64·64+64 + 64·1+1 = 4673 floats = 18692 bytes (block transfer target 4). Byte-identical
  to `applications/pt1/block_transfer.parameters_payload` (tested).

## Watch mode

Watch one simulated bench in real time in the browser (MuJoCo Studio) and, optionally, live in the
UZ DataViewer as if it were an UltraZohm. Code: `watch.py`, `pendulum/live_viewer.py`,
`pendulum/dataviewer_bridge.py`; tests: `tests/test_watch.py`, `tests/test_dataviewer_bridge.py`.

```bash
# trained actor, no training
.venv/bin/python -m applications.pendulum.watch --checkpoint applications/pendulum/checkpoints/sim_pretrained
# untrained / zero actor, with exploration noise as in training, randomised plant per episode
.venv/bin/python -m applications.pendulum.watch --random-actor --noise-sigma 0.3 --randomize
.venv/bin/python -m applications.pendulum.watch --zero-actor --song demo --noise-sigma 0.3
# options: --http-port 8080 --no-viewer --no-dataviewer --dataviewer-port 11000 --catalog-port 11001
#          --speed 1.0 (x real time) --duration S --song <file.bin|audio|demo>
```

* Browser: `http://localhost:8080` (forward the port in VS Code / ssh). Panel "Pendulum on cart - watch":
  episode, return, actor version, noise sigma, buttons *Push pendulum*, *New episode*,
  *Randomised episode*, plots of x, theta, action, iq and reward.
* DataViewer: the simulator is a fake UZ device on TCP `11000`; `http://localhost:11001/` serves
  `channel-mapping.json`, `profile.json` and `dataviewer-workspace.zip`. In the DataViewer use
  *Browse for ultrazohm_sw* with the extracted workspace, device `<host>:11000`, Connect.
  CLI alternative:
  `ultrazohm_cli serve --device 127.0.0.1:11000 --channel-mapping channel-mapping.json --profile profile.json`.
  Geometry: 20 channels x 15 samples (1324-byte frames, what `ultrazohm_cli` on this branch accepts),
  one sample per 10 ms agent step. Signals use the bench names (`JSO_pd_x`, `JSO_pd_theta`,
  `JSO_pd_action`, `JSO_pd_actor`, `JSO_pd_noise`, `JSO_pd_iq`, ...) plus `JSO_reward`/`JSO_return`.
  Commands: *Stop* = actor off (iq = 0), *Enable System* + *Enable Control* = actor on;
  send fields `DDPG-Noise` (sigma, < 0 = back to the training noise), `PD-Push` (kick in rad/s),
  `PD-Iq-Max` (A); `My_Button_1` push, `My_Button_2` new episode, `My_Button_3` randomised episode.

From training code, `watch.start()` is non-blocking (viewer and simulation in daemon threads); the
caller's thread keeps training:

```python
from applications.pendulum import watch
handle = watch.start(P, lambda: agent, noise=noise.Gaussian(0.3), randomize=True)  # agent: latest DDPG
...            # training loop rebinds `agent`; the provider is polled every 0.5 s
handle.check() # raises if the watch thread died
handle.stop()
```

The provider may return a `DDPG` agent, a list of `(W[in, out], b)` layers or a callable
`obs -> action`. The watched plant is a separate `CpuPlant`; it does not feed the replay buffer.

During simulation training: `train_sim.py --watch [--dataviewer]` calls `watch.start()` with the
latest agent and the training noise, so the browser (and optionally the DataViewer) shows the
current actor while the vectorised training keeps running.

## Real bench (UZ)

Host training on the real pendulum, like `applications/pt1` on `feature/uz_m4inverter_4machines_rl`:
the R5 runs the episodes (catch/reset, actor at 100 Hz, exploration noise, terminations), the host
uploads the actor, reads the continuous 10 kHz JavaScope recording, validates every episode and learns.
Interfaces: `CONTRACT.md` sections 4-7. Every command accepts `--fake` (simulated firmware + MuJoCo plant,
`pendulum/fake_uz.py`) for dry runs without hardware.

Files: `pendulum/uz_bench.py` (Bench: modes, arming, uploads, episodes, validation, transitions),
`pendulum/fake_uz.py` (firmware stand-in incl. fault injection), `train_uz.py`, `bringup.py`.

### Bring-up commands (power stage off first)

```bash
.venv/bin/python applications/pendulum/bringup.py check-cart        # move the cart by hand end to end: x vs x_motor
.venv/bin/python applications/pendulum/bringup.py check-pendulum    # swing by hand: angle, direction, hanging = pi
.venv/bin/python applications/pendulum/bringup.py zero --x --theta  # cart at the middle mark, pendulum hanging at rest
.venv/bin/python applications/pendulum/bringup.py offset            # motor uncoupled: electrical encoder offset
.venv/bin/python applications/pendulum/bringup.py speed --rpm 100 --duration 2   # current/speed loop (cart moves!)
.venv/bin/python applications/pendulum/bringup.py home              # optional auto-home at the left stop, then catch
.venv/bin/python applications/pendulum/bringup.py catch --duration 20            # non-RL: x = 0, pendulum hanging
.venv/bin/python applications/pendulum/bringup.py sysid-pendulum    # free swing -> inertia / damping suggestion
.venv/bin/python applications/pendulum/bringup.py idle
```

Add `--fake --yes` to rehearse any of them without hardware.

### The three end modes

```bash
# 1. transfer a sim-trained actor, evaluation only (each episode: x = 0 hanging -> swing up -> hold at x = 0)
.venv/bin/python applications/pendulum/train_uz.py deploy --checkpoint applications/pendulum/checkpoints/<sim run> --episodes 10
.venv/bin/python applications/pendulum/train_uz.py deploy --checkpoint ... --loop --episodes 50   # PD-Run 3, back to back

# 2. continue training from a checkpoint on the real pendulum (critic warm-up, smaller noise)
.venv/bin/python applications/pendulum/train_uz.py finetune --checkpoint ... --episodes 100 \
    [--seed-replay <run>/latest/replay.npz] [--exploration song --song my.mp3]

# 3. train from scratch on the real pendulum
.venv/bin/python applications/pendulum/train_uz.py scratch --episodes 300 --noise-sigma 0.3 --noise-final 0.05

# dry run of any mode (in-process fake, as fast as possible, no viewers)
.venv/bin/python applications/pendulum/train_uz.py scratch --fake --episodes 4 --steps 200
```

### "Fake real" bench: `--fake-live`

Rehearses the bench end to end without hardware. `--fake-live` starts `pendulum/fake_device.py` as a
subprocess: the firmware emulation on the MuJoCo plant (ISR-rate physics, the firmware's catch controller and
RESET/SETTLE sequencer), paced to real time and served over the real wire protocols: JavaScope on TCP 11000
(40 channels x 15 samples at 10 kHz, command IDs from this checkout's `javascope.h`) and block transfer on
TCP 11002. Everything else is the real path: `ultrazohm_cli` acquisition and continuous recording, block upload
of the actor, ISR-gap and observation checks, and the DataViewer with `--viewer`. The emulated bench is shown
in MuJoCo Studio at http://localhost:8080.

```bash
# full training from scratch, DataViewer live plots + MuJoCo in the browser
.venv/bin/python applications/pendulum/train_uz.py scratch --fake-live --viewer --episodes 300
# fine-tune / deploy the sim-trained actor the same way
.venv/bin/python applications/pendulum/train_uz.py finetune --fake-live --viewer --checkpoint applications/pendulum/checkpoints/sim_pretrained --episodes 50
.venv/bin/python applications/pendulum/train_uz.py deploy --fake-live --viewer --checkpoint applications/pendulum/checkpoints/sim_pretrained --loop --episodes 20
# bring-up modes too (session options go before the subcommand)
.venv/bin/python applications/pendulum/bringup.py --fake-live --yes catch --duration 20
# the fake on its own, for the DataViewer / ultrazohm_cli by hand (device 127.0.0.1:11000)
.venv/bin/python -m applications.pendulum.pendulum.fake_device
```

Options: `--fake-randomize` (sampled plant instead of nominal), `--no-mujoco`, `--http-port 8080`,
`--fake-port 11000`, `--block-port 11002`, `--fake-speed 1.0`. The fake's output is in `<run>/fake_device.log`.
Timing is that of the bench: one 8 s episode plus about 8 s for the catch controller to bring the cart to
x = 0 with the pendulum at rest, i.e. about 17 s per episode (3-4 episodes per minute).

Trips: a young actor that saturates at +-6 A reaches the soft limit at 4-5 m/s; after the x-limit termination
the cart coasts / brakes past the hard limit (0.43 m) and the platform trips, exactly as the firmware would.
The episode is kept (it ended validly), the trainer stops the platform and waits until the cart is back
inside the limits (in the fake an emulated operator pushes it back, on the bench you do), then re-arms.
Every episode gets at least `--min-gradient-steps` (1000, about 2 s on the CPU, during the next episode)
updates, otherwise the 13-step episodes of a saturated actor never move it out of saturation.

Common options: `--device 192.168.1.233:1000`, `--endpoint 127.0.0.1:19740`, `--flash` (build and program through
`ultrazohm_cli flash`), `--viewer` (DataViewer `gui --live` attached to the acquisition), `--iq-max`, `--steps`.
Exploration: `--exploration gaussian` (default) or `song` with `--song FILE` (converted with
`applications/pt1/music/convert_music.py`, needs ffmpeg, block-uploaded as RL-Explore 1000), `--song-bin FILE`
(int16 PCM from the converter) or `--song-index n` (baked song, RL-Explore 4+n). As on the RL branch the song
replaces the Gaussian noise; sigma decays geometrically from `--noise-sigma` to `--noise-final`.

Training loop (async): after episode k the update thread of episode k-1 is joined, episode k enters the replay
buffer, the actor is uploaded (block transfer target 4, fallback NN send fields with NN-Target 4), episode k+1
starts and the thread trains on the buffer including episode k (`--utd` updates per transition,
`--sync-training` to disable). `finetune` starts with `--critic-warmup-episodes` (default 3) critic-only updates.

### Episode validation

An episode is rejected (not learned, counted as failed) on:

* a gap in the 16-bit ISR counter `JSO_pd_isr` over all rows (lost JavaScope frames)
* `JSO_pd_sample` not 1..N contiguous, or an agent step not lasting exactly 100 ISRs (only the last step of a
  terminated episode may be shorter)
* logged sigma != commanded `DDPG-Noise` (training) or any noise in an evaluation episode
* actions outside [-1, 1] or `action != clip(actor + noise)`
* observations that do not match `obs.observe()` of the logged x / x_dot / theta / theta_dot (tolerance 2e-3)

s' of the last step comes from the first row after RUN; the firmware's `JSO_pd_term` (1 x limit, 2 theta_dot
limit) decides `done`, the reward comes from `pendulum/reward.py`. A trip (platform error, term 4) is recovered with
Stop + re-arm; `--max-failed-episodes` ends the run.

Output (`applications/pendulum/runs/uz_<mode>_<time>/`): `settings.json`, `profile.json` (40-channel mapping),
`progress.jsonl` (per episode: return, steps, termination, sigma, timings, learner metrics; eval rows),
`latest/agent.{npz,json}` + `latest/replay.npz`, `best/agent.*` (best evaluation return), `summary.json`.
Checkpoints are `pendulum.ddpg.save_checkpoint` files: sim and bench checkpoints are interchangeable.

### CLI notes

The `ultrazohm_cli` on this branch is header-driven: 40 JavaScope channels, 32 send fields and 12 buttons from the
generated `javascope.h`. The scripts address send fields by name (`PD-Mode`, `PD-Run`, `DDPG-Noise`, ...) and map
the 40 contract channels through the acquisition profile. The DataViewer GUI still shows only buttons 1-8; buttons
9-12 (start / abort episode, NN upload begin / finish) are pressed by the scripts.

Tests: `.venv/bin/python -m pytest applications/pendulum/tests/test_uz_bench.py applications/pendulum/tests/test_fake_uz.py applications/pendulum/tests/test_train_uz.py applications/pendulum/tests/test_bringup.py`

## Firmware & bring-up

Step-by-step bench procedure, channel mapping and sign checks: [BRINGUP.md](BRINGUP.md).

* Logic (hardware independent, ceedling tests in `vitis/software/Baremetal/test/uz/uz_pendulum/`):
  `vitis/software/Baremetal/src/uz/uz_pendulum/` — `uz_pendulum_params.h` (mirror of `pendulum_params.json`,
  checked by `tests/test_params_sync.py`), `uz_pendulum_estimation` (encoder counters, x / theta / speeds),
  `uz_pendulum_control` (observation, catch, speed PI, auto-home, safety), `uz_pendulum_rl` (episode sequencer,
  Gaussian / song exploration), `uz_pendulum` (PD-Mode 0..7, rotor alignment, offset handling).
* Glue: `src/sw/pendulum_app.c` (A1 currents with offset calibration, D4 encoders, FOC on D1, offset
  identification with `uz_encoder_offset_estimation`, send fields / buttons), called from `isr.c` after the
  platform-state blocks; `ipc_ARM.c` dispatches 32 send fields and 12 buttons; `javascope.c` maps the 40
  contract channels; the JavaScope status word carries the platform state (bits 31:30, `javascope_status.h`).
* Actor: `uz_exported_actor/examples/pendulum_ddpg/` (6-64-64-1), upload target 4 (`uz_actor_pt1_replay` upload
  machinery, block target in `uz_actor_block_targets.c`), adapter `uz_actor_pendulum.c`.
* Compile switches (`uz_global_configuration.h`): `UZ_PENDULUM 1U` (0U = plain wizard template),
  `UZ_PT1_REPLAY` follows `UZ_PENDULUM` (the pendulum uses its upload machinery; the PT1/PMSM example sequencers
  of the RL branch are compiled but never started), `UZ_MUSIC_SONGS_GENERATED 0U` (songs can be loaded at runtime).
* Unit tests: `docker run --rm -u $(id -u):$(id -g) -e HOME=/tmp -v $PWD:/w -w /w/vitis/software/Baremetal
  uz-dev-local:latest ceedling test:path[test/uz/uz_pendulum]` (ceedling 1.2.2 from the dev container).
