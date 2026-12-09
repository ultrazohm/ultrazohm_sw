> **This file is the PT1 documentation of `feature/jax_prototype`, kept for reference.**
> On `feature/uz_m4inverter_4machines_rl` the PT1 demo actors are compiled into the
> firmware but not wired to a button or control mode, and the send-field and button
> numbers differ. The PT1 scripts (`record_pt1_*.py`, `evaluate_pt1.py`,
> `compare_pt1_logs.py`, `profile_pt1_upload.py`) and the PMSM section below do not apply
> to this branch's firmware. See [README.md](README.md).

# PT1 hardware recordings and comparison

With this branch's `UZ_PT1_REPLAY=1` firmware running at 10 kHz, close other
device clients and enter the repository development environment with `./uz_developer shell`
(after `./uz_developer setup`), or use `./uz venv` for published packages.
From the repository root, record the actors independently:

```sh
python applications/pt1/record_pt1_dqn.py --output artifacts/pt1-dqn
python applications/pt1/record_pt1_ddpg.py --output artifacts/pt1-ddpg
```

Each output directory must be new. The scripts select the PT1 channels and record
only the requested actor. Logs are in its `recording/` subdirectory, with native
Parquet/CSV, command audit and session metadata. A timeout fails the run and
retains accepted data. Acquisition cleanup sends Stop and finalizes recordings.
Use `--device IP:PORT` to override the board address.

Compare an existing recording separately after running the Ceedling PT1 export tests:

```sh
python applications/pt1/compare_pt1_logs.py dqn artifacts/pt1-dqn/recording/data.parquet
python applications/pt1/compare_pt1_logs.py ddpg artifacts/pt1-ddpg/recording/data.parquet
```

Use `--expected PATH` for a different Ceedling CSV. Comparison uses the controller
sample index, checks all 3,000 replay samples and returns a nonzero exit status
on missing samples or numerical mismatches.

To prepare a Data Viewer script that overlays one hardware recording and its
Ceedling reference:

```sh
python applications/pt1/load_pt1_logs.py dqn artifacts/pt1-dqn/recording/data.parquet --output artifacts/pt1-dqn-view
```

Open `artifacts/pt1-dqn-view/pt1_dqn_comparison.uzscript` in Data Viewer.
It clears the viewer session and loads prepared copies of both logs, with their
sample indices converted to seconds at 10 kHz. It overlays output, reference,
action and reward, plus DQN action index and Q values. Use `ddpg` for DDPG.
The generator runs in the CLI environment and leaves the source logs intact.

## Runtime parameter upload prototype

Build and load this branch's updated PT1 firmware before using this feature.
The network architecture, activations, observations, and action mapping stay
compiled into the firmware. The uploader changes weights and biases in RAM.
Firmware builds currently initialize all PT1 weights and biases to zero for
upload testing. Ceedling builds load the trained CSV values for reference tests.
A firmware restart returns the PT1 networks to zero parameters.

The trained exports available in this checkout are:

- DQN: `vitis/software/Baremetal/src/uz/uz_exported_actor/examples/pt1_dqn/`
- DDPG: `vitis/software/Baremetal/src/uz/uz_exported_actor/examples/pt1_ddpg/`

From the repository root, enter the checkout's CLI environment and upload
the bundled DQN export:

```sh
./uz venv dev
python applications/pt1/update_parameters_prototype.py dqn
```

Use `ddpg` for the bundled DDPG export. To upload a custom export, pass its directory:

```sh
python applications/pt1/update_parameters_prototype.py dqn path/to/export
python applications/pt1/update_parameters_prototype.py ddpg path/to/export
```

The directory must contain each layer's `layerN_weights.csv` and
`layerN_bias.csv`, numbered from 1. CSV values use the exporter storage order.
Use `--device IP:PORT` for another board address. Close other acquisition clients.
The script opens its own acquisition service, uploads once, and closes it.
It prints elapsed time from sending Stop through firmware confirmation of the
completed update. Acquisition startup, CSV loading, and feedback channel setup
are outside that measurement.

For a timed burst upload, close the CLI, Data Viewer, and any other clients
connected to the board, then run:

```sh
python applications/pt1/update_parameters_prototype_fast.py ddpg
```

The fast uploader gets the firmware mapping from the CLI and then opens its
own JavaScope TCP connection. It sends 32 parameters per burst by default and
waits for the R5 to confirm each burst before sending the next. Use
`--burst-size 16` or `--burst-size 48` to compare throughput. The reported time
runs from sending Stop through firmware confirmation, including feedback
channel assignment and excluding mapping generation, CSV loading, and TCP
connection setup. The controller remains stopped after the update.

For an existing acquisition service, import the helper:

```python
from ultrazohm_cli import Client
from update_parameters_prototype import (
    network_info, read_parameters_from_csv, uz_nn_update_weights,
)

uz = Client()
parameters = read_parameters_from_csv("path/to/export")
info = network_info("dqn")
try:
    uz_nn_update_weights(uz, parameters, info)
finally:
    uz.close()
```

Place the calling script alongside the helper, or add this application directory
to its Python module search path. `info` contains the target and each layer's
input and neuron counts. Custom parameters must have exactly those dimensions.
Fast and slow recording must be idle while the helper assigns feedback channels.

The helper sends Stop, selects the target, and presses **Enable-Parameter-Update**
(MyButton7). The firmware stops inference and accepts ordered writes.
Each parameter uses these send fields, in order:

| Field | Caption | Value |
|---|---|---|
| 2 | NN-Layer | Zero-based layer index |
| 3 | NN-Type | 0 for weights, 1 for bias |
| 4 | NN-Index | Zero-based index within the flattened array |
| 5 | NN-Value | Float32 value, written immediately |
| 6 | NN-Target | 1 DQN or 2 DDPG, selected before enabling updates |

Send all weights and then all biases for each layer, advancing from layer 0.
The helper paces commands at 2 ms intervals and checks the accepted count every
32 parameters. The default pacing takes about 10 seconds for DQN, plus host
and feedback overhead. It presses **Finish-Parameter-Update** (MyButton8) only after all
entries arrived, then waits for completion. The controller remains stopped.
Select PT1-DQN, PT1-DDPG, or Manual-Mode explicitly to run with the new parameters.

Feedback channels are `nn_update_active`, `nn_update_received`,
`nn_update_error`, `nn_update_target`, and `nn_update_expected`.
The helper selects them into the last five JavaScope slots (36–40 with `JS_CHANNELS` 40). The indicator beside MyButton7 shows
update mode. Error codes are 0 OK, 1 invalid selector, 2 missing/out-of-order
fields or parameters, 3 non-finite value, 4 incomplete upload, and 5 aborted.
Errors remain visible until a new valid upload begins.

Writes modify the active arrays directly. Stop, disconnect, or interruption can
leave a partial parameter set. The affected network remains blocked until a full
upload succeeds or the firmware restarts. Beginning another upload restarts its
count at zero. This prototype uses ordered counts and paced sends, with no
checksum or rollback. It does not verify every received value by reading it back.

## Host DQN and DDPG training

`train_pt1_live.py` is the single training entry point for the PT1 actors and
the PMSM DDPG current controller (see below).
Python learns on the host while the actor **and simulated PT1 plant** execute at
10 kHz on R5. Select the actor with `--algorithm dqn` (default) or
`--algorithm ddpg`. Both use observations `[y, reference]`, reward
`-(reference - next_y)^2`, gamma 0.99, batch size 32 and 32-32 ReLU hidden
layers, matching the bundled exports:

| | DQN | DDPG |
|---|---|---|
| Uploaded network | 2→32→32→3 Q network | 2→32→32→1 actor, tanh output in [-1, 1] |
| Host-only network | target Q network | critic `[y, reference, action]`→32→32→1, actor/critic targets |
| Optimizer | Adam 1e-4, Huber loss, gradient clip 10 | Adam 1e-3 (actor and critic), MSE critic loss, no clipping |
| Target update | copy every 10 gradient updates | Polyak, tau 0.005, every gradient update |
| Exploration on R5 | epsilon-greedy, 1 → 0.05 over the first 10% of rounds | Gaussian action noise, constant `--noise-sigma` (default 0.1), clipped to [-1, 1] |
| Send field | 7 `DQN-Epsilon` | 8 `DDPG-Noise` |
| Start button | MyButton4 PT1-DQN | MyButton5 PT1-DDPG |

DQN follows `workshop_vv_dqn:workshop/train_pt1.py`. DDPG follows the
`pt1_workshop_ddpg` settings recorded in
`uz_exported_actor/examples/pt1_ddpg/selection.json`. The small PyTorch loops
(`pt1_learner.py`) replace SB3's host `env.step()` loop; there is no host action
command on each control tick. CPU-only PyTorch is sufficient; SB3, Gymnasium and
JAX are not required.

The script runs in three configurations (add `--algorithm ddpg` to any):

| Command | Flashes board | DataViewer |
|---|---|---|
| `python applications/pt1/train_pt1_live.py` | yes (CLI `flash`, JTAG) | live plots |
| `... train_pt1_live.py --no-viewer` | yes | none, CLI-only |
| `... train_pt1_live.py --no-flash --no-viewer` | no, uses deployed firmware | none, CLI-only |

`--no-flash` connects directly to the `UZ_PT1_REPLAY=1`, `UZ_PT1_TRAINING=1`
firmware already running on the board; Vitis/XSCT and JTAG are then not needed.
`--no-viewer` neither requires nor starts DataViewer and exits once training and
evaluation complete. Without flags, Vitis/XSCT, JTAG, Ethernet and this
checkout's training-enabled firmware configuration are required. Close other
applications connected to the board and free port 19740 (and 19741 for the
viewer).

Build/install this checkout's CLI and DataViewer, including the `gui --live`
startup option, then run from the repository root:

```sh
./uz_developer build linux_wheels
./uz_developer shell
python -m pip install -r applications/pt1/requirements.txt
python applications/pt1/train_pt1_live.py
```

If the environment has no pip, use `uv pip install --python "$(command -v python)" -r applications/pt1/requirements.txt`.
The developer shell uses its persistent cached environment, not `.venv`.
`pytest` is an optional additional dependency for the tests.
The launcher defaults to 20 rounds and `192.168.1.233:1000`. Options include
`--device IP:PORT`, `--xsct /path/to/Vitis/bin/xsct`, `--rounds N`,
`--gradient-steps N`, `--seed N`, `--algorithm dqn|ddpg|pmsm_ddpg`, `--noise-sigma S`
(DDPG and PMSM DDPG only), `--endpoint HOST:PORT`,
`--viewer-endpoint HOST:PORT`, `--no-viewer`, `--no-flash`, and
`--output NEW_DIRECTORY`. By default it creates a timestamped
`artifacts/pt1-live-ALGORITHM-*` directory.

### Training loop and data contract

Each round uploads the current network (Q network or actor), sets the
exploration send field, records six 500-step episodes, stops, and performs
3,000 gradient updates on the host. This matches the DDPG export's one gradient
step per collected transition. Collection uses the existing six fixed references
and zero initial plant state. Unlike the workshop's randomly sampled references,
this deliberately reuses the firmware replay schedule. The replay buffer retains
100,000 transitions. R5 draws exploration from a deterministic xorshift32 stream
that persists across rounds (seed 1 at firmware restart); DDPG noise uses a
Box-Muller transform of the same stream. `--seed` seeds host initialization and
replay sampling only. Epsilon and noise sigma default to zero at boot, accept
values in [0, 1], and can only be changed while the actor is stopped.

On R5 the explored command replaces the greedy command before the plant step,
so `action_value` (and for DQN `action_index`) is always the action actually
applied. A DQN transition contains the pre-action `y` and reference, selected
action index, reward, `next_y`, episode/step, epsilon and ISR number. A DDPG
transition contains the applied continuous `action_value` and `noise_sigma`
instead of the action index and epsilon. The 500-step time limit
marks an episode end, as in the workshop; the learner bootstraps from the
explicit final observation and never from the following reset. This contract is
specific to the PT1 simulation; a physical plant needs next-state/reward
sampling on the following ISR and a separate termination definition.

The full `uz_SystemTime_GetInterruptCounter()` value is logged as
`JSO_pt1_isr_0` … `JSO_pt1_isr_3`, least-significant 16-bit limb first:
`isr = limb0 + (limb1 << 16) + (limb2 << 32) + (limb3 << 48)`.
Each limb is exact in JavaScope's float32 protocol. The trainer rejects incomplete,
duplicate, reordered or skipped ISR data before adding anything to replay.
All 3,000 rows must arrive without decimation.

### Live view, uploads and outputs

With DataViewer, six live plots show y/reference/next_y, action value (and DQN
action index), reward, epsilon or noise sigma, episode/step counters, and upload
progress. Here y is the actual simulated plant
output; next_y is its value after the action. The 15-second live view is set up
once, then scrolls through all rounds and the final evaluation. The script does
not reset your axes or plot assignments between rounds. Channels stay fixed,
including all five upload feedback signals, so uploads do not clear the live
history. The redundant replay sample index and done flag are reconstructed from episode/step counters for learning; they are
not separate columns in the native log. The launcher presses PT1-DQN or
PT1-DDPG automatically.

The trainer uses 0.2 ms pacing between parameter commands, retaining firmware
count checks every 32 parameters. Single hardware uploads of 1,251 DQN parameters
completed in 4.351 seconds at 0.5 ms and 2.335 seconds at 0.1 ms; 0.2 ms has not
been measured separately. These are single-run measurements, not throughput
guarantees. The standalone paced uploader still defaults to 2 ms; use
`--command-interval 0.0002` to select the same pacing as the trainer.

To measure upload costs through the existing service after training completes:

```sh
python applications/pt1/profile_pt1_upload.py artifacts/YOUR_RUN/export
```

This uploads the supplied DQN weights three times each at 0.1 and 0.2 ms, alternating
settings, without reflashing or changing channels. The service must remain
connected with all five upload feedback signals assigned and recording idle.
Use `--intervals-ms`, `--repeats`, and `--output` to customize the measurement.
It saves raw JSONL and CSV timings under `artifacts/pt1-upload-timing-*`.
Timings separate startup commands/delays, begin confirmation, parameter API
calls, actual pacing sleeps, receipt checks, and finish confirmation. These are
host wall-clock measurements; API calls include service/transport overhead, and
feedback checks include polling sleeps. Acquisition startup, CSV loading,
parameter validation, and channel assignment are outside the measured interval.

The output contains `network.pt` (the uploaded Q network or actor), for DDPG
also `critic.pt`, CSV `export/`, per-round `progress.jsonl` (DQN `loss`, DDPG
`critic_loss`/`actor_loss`), `settings.json`, and (with the viewer)
`dataviewer.log`. **One native `data.parquet` records the
entire run**, including uploads, collection, host-learning pauses, and evaluation.
It lives in the CLI session directory; `recording.json` in the run directory
points to its durable `data.recording.json` handle. Logging starts before the
first upload and is finalized after evaluation (or on error/interruption).
`progress.jsonl` identifies each round's half-open `[start, stop)` sample range
in that same recording. Filter `JSO_pt1_actor == 1` within each range to select
its 3,000 training transitions. Reward and loss summaries print in the terminal.

After training the final weights are uploaded and exploration is disabled. The
launcher automatically runs six 500-step evaluation episodes with no gradient
updates or replay buffer additions. `evaluation.json` contains the evaluation
range in the same recording, per-episode return, tracking RMSE (reference versus
next_y), and final output. No separate evaluation Parquet file is created.
Evaluation failure is reported as a failed run; the continuous recording remains
available with the samples accepted before the failure.

After evaluation the controller stays stopped. With DataViewer, the viewer and
acquisition stay open until you close the viewer or press Ctrl-C in the
terminal; `--exit-after-training` closes both immediately. With `--no-viewer`
the script exits after evaluation. Cleanup stops the device and finalizes recordings on failure
or interruption too. This workflow trains against the R5 simulated PT1 plant.

### Evaluate the saved agent on the host

```sh
python applications/pt1/evaluate_pt1.py artifacts/YOUR_RUN/network.pt
```

The algorithm comes from `settings.json` beside the checkpoint (runs without one
are DQN); pass `--algorithm ddpg` to override. This opens no hardware connection. It loads the saved weights into the same
network and runs greedy actions (no exploration) in a float32 Python PT1 simulation
with the firmware's six references, 500 steps per episode and reset to zero.
It prints episode return, tracking RMSE and final output, and creates
`host_evaluation.csv` beside the checkpoint. Use `--output PATH` for another new
CSV filename. Existing output files are not overwritten. Only NumPy and PyTorch
are required; neither SB3 nor the CLI package is needed for host evaluation.
Host and R5 floating-point inference may differ slightly, especially at action
ties; this evaluates the simulated task, not hardware timing or transport.

## Host PMSM DDPG/TD3 training (IEMDC current controller, Beckhoff AM8141)

`--algorithm pmsm_ddpg` trains a dq current controller on the R5 software PMSM
(`uz_pmsm_swmodel`) with the same host/R5 split: R5 runs actor and plant at
10 kHz, the host learns. The firmware actor
(`uz_exported_actor/examples/pmsm_ddpg`) matches the 9-observation DDPG of
`ultrazohm_sw` branch `Branch_iemdc_d1` (`sw/isr.c`, `select_DDPG_1`,
`NN_9_INPUT_1_64`). The controller structure is the IEMDC one; the simulated
machine and the normalization constants are those of the Beckhoff AM8141
(`pmsm_ddpg_config.h`, `PMSM_DDPG_*`):

| | IEMDC reference | here |
|---|---|---|
| Observations | `(i_ref-i)/4.2` (d, q), integral × 10000, `i/4.2`, `n/3000`, previous limited `v/(48/√3)` | same order, normalized to the AM8141: `(i_ref-i)/8`, `i/8`, `n/1000` |
| Integral | forward Euler of the normalized error, `ts` = 1e-4 s, held while `ext_clamping` | identical (`advance`) |
| Network | 9 → 64 ReLU → 2, `tanh` added after the IP core | 9 → 64 ReLU → 2 tanh (`uz_nn`) |
| Action | `tanh × U_max`, `U_max = 48/√3` | identical |
| Limiter | `uz_CurrentControl_SpaceVector_Limitation(v, 48 V, 1/√3, ω_el, i_actual)` | axis-priority limiter of `uz_exported_actor`, same rule (d priority if sign ω = sign i_q, 0.95 clamp, measured current) |
| Delay | command applied by the next PWM period | one actuator-delay step |
| Machine | IEMDC: R 0.543 Ω, Ld 1.13 mH, Lq 1.42 mH, ψ 16.9 mVs, p 3, 4.2 A rated, 3000 rpm | Beckhoff AM8141: R 0.45 Ω, Ld = Lq 1.75 mH, ψ 42 mVs, p 4, 8 A rated, 12 A max, 1000 rpm, 48 V; swmodel, Heun, 4× oversampling, fixed speed |

`test/uz/uz_exported_actor/test_pmsm_ddpg_reference.c` runs a transcription of
the reference ISR beside the actor (with this repository's
`uz_CurrentControl_SpaceVector_Limitation`, its constants switched to the
AM8141) on the same plant and checks
observations, requested/limited voltages, clamping and the delay at every ISR,
covering both limiter priority axes and both clamping states.

The reference branch contains no training code, so these are design choices:

- **Batches.** Training: 30 episodes × 100 ISRs (10 ms), each with a random
  speed in [0, 1000] rpm and two random setpoints (`i_d` in [-8, 0] A,
  `i_q` in [-8, 8] A, |i| ≤ 12 A), switching after 50 ISRs, zero initial
  state. Evaluation: the 22 IEMDC automatic setpoints scaled by 8/4.2 (each
  followed by the next) at 500 rpm, greedy. Episode layout and Heun/4× follow the PMSM TD3 export.
- **Reward** (host side): `weighted_l1_post` with weights [1, 1],
  `-(|i_d,ref - i_d,next| + |i_q,ref - i_q,next|) / 8`, computed from the
  logged observations. The last ISR of each episode has no logged successor and
  is dropped; episode ends are truncations (bootstrapped).
- **Learner** (`pmsm_learner.py`): critic 11 → 64 → 64 → 1, Adam 1e-3 for
  actor and critic, gamma 0.95, tau 0.005, batch 32, constant Gaussian noise
  `--noise-sigma` (default 0.1) added to the tanh action on R5 and clipped to
  [-1, 1].
- **TD3** (`--algorithm pmsm_td3`, `PMSMTD3Learner`): same firmware actor,
  collection, reward and upload (NN-Target 3); only the host update differs.
  Twin critics 11 → 64 → 64 → 1 with the minimum of both target critics in the
  target, target policy smoothing N(0, 0.2) clipped to ±0.5 (next action
  clipped to [-1, 1]), actor and all targets updated every 2nd critic update,
  tau 0.005, gamma 0.95, batch 32, Adam 1e-3, exploration `--noise-sigma`
  default 0.3 (hyperparameters of `examples/pmsm_td3/configuration.json`).
  Saves `network.pt`, `critic.pt` and `critic2.pt`.
- **Overcurrent termination** (`--overcurrent-termination`, off by default, both
  PMSM algorithms): the host writes 1 to send field 10 `PMSM-Terminate` before
  each training batch (0 before evaluation). R5 then flags the ISR whose measured
  |i_dq| exceeds `PMSM_DDPG_MAX_CURRENT_A` (12 A) with `JSO_pmsm_terminated` = 1 and
  starts the next episode (new speed and setpoints, reset plant and controller)
  at the following ISR. A batch keeps its 3,000-ISR budget, so it holds more than
  30 episodes when episodes end early; the last one may be truncated. The host
  marks the transition into the overcurrent ISR terminal (no bootstrap) and adds
  `--overcurrent-penalty` (default -1, must be <= 0) to its reward. Rewards are
  negative, so a small penalty can make ending an episode early look cheaper than
  tracking (continuing costs up to about Σγᵏ·|e| = 20·|e| per-step error);
  watch `overcurrent_terminations`, and use a larger magnitude if it does not drop.
  `progress.jsonl` reports `episodes` and `overcurrent_terminations` per round.
  Evaluation never terminates.

Per round the host uploads the actor (NN-Target 3, 770 parameters), sets send
field 8 `DDPG-Noise`, writes 1 to send field 9 `PMSM-Run` (2 starts an
evaluation batch), records 3,000 ISRs, and performs `--gradient-steps` updates.
Recorded channels (27, slots 1–27):

- Training contract: `JSO_pmsm_sample` (1-based, 0 while idle),
  `JSO_pmsm_obs_0..8`, `JSO_pmsm_action_d/q` (after noise, before scaling),
  `JSO_pmsm_noise_sigma`, `JSO_pmsm_isr` (low 16 bits of the ISR counter, used
  to reject gaps), `JSO_pmsm_episode_step` (ISR index within the episode) and
  `JSO_pmsm_terminated` (overcurrent ended the episode at this ISR).
- Controller references and actual values of the same ISR: `JSO_pmsm_id_ref/iq_ref`
  (A), `JSO_pmsm_id/iq` (measured currents the controller acted on, A),
  `JSO_pmsm_vd_cmd/vq_cmd` (limited command, V), `JSO_pmsm_vd/vq` (voltage applied
  in this interval, i.e. the previous command, V), `JSO_pmsm_saturated` (limiter
  clamped, integral held), `JSO_pmsm_speed_rpm` and `JSO_pmsm_mode`.

The trainer rejects a batch whose references and actual values disagree with the
observations or the one-step delay. They are in the run's native recording and
CSVs, and the live view plots id/iq against their references and the voltages.
`evaluation.json` lists per-episode setpoints, return, mean absolute error and
final error in A.

```sh
python applications/pt1/train_pt1_live.py --algorithm pmsm_ddpg --rounds 40
python applications/pt1/train_pt1_live.py --algorithm pmsm_td3 --rounds 40
python applications/pt1/train_pt1_live.py --algorithm pmsm_td3 --rounds 40 --overcurrent-termination --overcurrent-penalty -1
```

The upload prototype also accepts the target: `update_parameters_prototype.py
pmsm_ddpg DIRECTORY` with `layer1/2_{weights,bias}.csv` (the trainer's `export/`).

## JavaScope channel count

`JS_CHANNELS` in `vitis/software/shared/APU_RPU_shared.h` sets the streaming slots
per sample (40). R5 selects slot n with command ID 200 + n, the A53 TCP frame is
`4 + (JS_CHANNELS + 2) * 15 * 4` bytes (2,524 with 40 channels), and
`ultrazohm_cli` reads the count from the headers (1 to 64 supported). Firmware,
CLI and DataViewer of the same checkout must be used together; rebuild the wheels
(`./uz_developer build linux_wheels`) and flash both cores after changing it. The
legacy Java JavaScope still decodes 20 channels only.

## Firmware modes

Select modes in `uz_global_configuration.h` or with compiler definitions:

- `UZ_PT1_REPLAY=0`, `UZ_PT1_TRAINING=0`: normal ADC/encoder and control ISR.
- `UZ_PT1_REPLAY=1`, `UZ_PT1_TRAINING=0`: deterministic PT1 DQN/DDPG replay, PMSM DDPG on the software PMSM, and parameter uploads.
- `UZ_PT1_REPLAY=1`, `UZ_PT1_TRAINING=1`: PT1 replay with host-training exploration and transition telemetry (current default).

Training requires replay; invalid combinations fail preprocessing. JavaScope IDs
remain stable across modes; disabled telemetry slots retain their zero values.
