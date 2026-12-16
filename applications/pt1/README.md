# RL current control on the deskbench (AM8141 DUT, AM8142 prime mover)

Host training of a DDPG or TD3 current controller for the DUT (Beckhoff AM8141, inverter D1).
The actor runs in the R5 ISR at 10 kHz and drives the DUT inverter; the host learns. The prime
mover (AM8142, inverter D2) holds the speed or is off (free shaft). **This switches real
inverters; read "Safety" first.**

FOC, step response, frequency sweep, duty mode and the CIL are unchanged. RL is an additional
DUT backend, selected with one new button. The design is described in `instructions.md` in the
repository root; it was written for the 4-machine bench, where the trainer was developed.

The actor is the 9-observation controller of `Branch_iemdc_d1` (`NN_9_INPUT_1_64`),
normalized to the AM8141 (8 A, 1000 rpm, 48 V / √3); `README_pt1.md` has the comparison
table. `README_pt1.md` is the PT1 documentation of `feature/jax_prototype`; the PT1 demo
is not wired in this branch's firmware, and its scripts refuse to press a button whose
label in `javascope.h` is not the one they expect.

## Safety

Nothing of this has run on the deskbench yet. Check the direction of rotation first: the trainer
assumes that the DUT turns at −1 × the speed of the prime mover. The start of an episode with
prime mover is refused if that is wrong.

- The firmware only protects while the R5 runs. If the R5 hangs without an assertion, both
  inverters keep their last duty cycles. **Set a current limit on the 48 V supply before every
  run.**
- Between the episodes the DUT inverter stays enabled and its PWM is tristated. The DUT is
  switched off by PWM tristate, never by duty cycle 0: duty cycle 0 is low side on and
  short-circuits the spinning machine (about 19 A at 900 rpm).
- A phase current above 5 A (`UZ_ACTOR_PMSM_TRIP_CURRENT_A`), or phase currents that do
  not sum to zero (above 1 A in 5 consecutive ISRs), tristates the DUT in the detecting ISR and
  stops the platform: both inverters tristated and disabled, the prime mover coasts. The
  host then trains, uploads and re-arms by itself, without a retry limit unless
  `--max-failed-episodes` is given. A real current-sensor fault is retried the same way.
- A DC-link voltage below 40 V during an episode stops the platform and ends the run; above
  51 V the episode trips.
- The safe operating region of both machines (`dut.c`, `prime_mover.c`) stays active. A
  violation switches both inverters off and ends the run.
- An assertion tristates all PWM blocks and switches off the gate enables of both inverters
  before the platform enters the error state. The host does not clear an error state.
- Training from scratch trips many times at first. Lower the trip level for a first test of the
  trip and re-arm path (compile with `-DUZ_ACTOR_PMSM_TRIP_CURRENT_A=0.5f`).
- These thresholds are untested on this bench and may need tuning to sensor noise and
  offsets: start speed tolerance 30 rpm (host: 20 rpm for 0.2 s), start current 0.5 A,
  phase-current sum 1 A (`uz_actor_pmsm_replay.h`, `pmsm_bench.py`).

## Firmware interface

40 JavaScope channels, 32 send fields and 11 buttons. The Java JavaScope does not work
with this firmware; use `ultrazohm_cli` and `ultrazohm_dataviewer gui --live` from this
checkout.

| | |
|---|---|
| Send field 1 `speed_ref_prime_mover` | speed reference of the prime mover in rpm; the firmware ramps it with 1000 rpm/s |
| Send field 7 `RL-PM-Enable` | RL backend: 1 switches the prime mover on, at the speed the shaft has; 0 switches it off (free shaft). Cleared by every platform stop. Status word bit 13 reports that it is on |
| Send field 8 `RL-No-Jump` | 1: the id and iq references follow the inclined sine instead of steps; 0 (after boot): steps. Host option `--no-jump` |
| Send fields 21–25 `NN-Layer`, `NN-Type`, `NN-Index`, `NN-Value`, `NN-Target` | weight upload |
| Send field 26 `DDPG-Noise` | exploration noise sigma, relative to the voltage range |
| Send field 27 `PMSM-Run` | 1 short training, 2 short evaluation, 3 sweep training, 4 sweep evaluation, 0 abort |
| Send field 28 `RL-Seed` | seed of references and noise on the R5; restarts the evaluation table |
| Send field 29 `RL-Ref-Limit` | range of the random training references in A, 0 < value ≤ 2 (2 after boot); evaluation is not affected |
| Send field 30 `RL-Explore` | exploration signal of training episodes: 0 Gaussian noise (after boot), 1 / 2 / 3 melody in the low / middle / high octave, 4 + n song n of the firmware |
| Send field 31 `RL-Int-Gain` | gain of the integrated-error observations 1 and 3: observation = gain × sum of the normalized error over the control steps, 0 ≤ value ≤ 1. 1 (after boot) is the plain sum of the IEMDC firmware, 1e-4 the time integral, 0 switches them off. Host option `--integrator-gain` |
| Send field 32 `RL-Song-Time` | length in seconds of a training episode of run mode 5 that explores with a song, 1 to 600 (30 after boot). Host option `--episode-seconds` |
| Button 9 `rl_real` | selects the RL backend for the DUT, accepted in idle only |
| Button 10 `nn_begin`, button 11 `nn_finish` | weight upload; begin is refused while an episode runs |

One `PMSM-Run` command runs one episode. A start is accepted only in control state with the RL
backend, after a completed weight upload, with the DUT speed within 30 rpm of minus the speed
reference of the prime mover, the DUT currents below 0.5 A and the DC link above 40 V.
`JSO_pmsm_reject` reports why a start was refused.

Step j of an episode with N steps:

- j = 0: the actor computes the first command; the DUT is still tristated.
- 0 < j < N-1: the DUT is released; command j-1 is applied during this interval.
- j = N-1: last logged sample; the DUT is tristated again.

Episodes: short = 100 ISRs with two references (switch after 50), sweep = 100 references of
1000 ISRs (0.1 s) each. Training references are uniform in ±2 A on each axis, or in the smaller range
that the host sets with `RL-Ref-Limit`; evaluation uses the 22 IEMDC setpoints scaled by 2/4.2.

Sweep training from random weights (no `--checkpoint`) needs no short-mode run first:

- **Warm-up** (`--warmup-episodes`, default 3): before pass 1 the board runs the
  `--warmup-controller` instead of the actor, and the host actor and critic learn from that
  data. `zero` (default): a network of zeros, so the board applies the exploration signal
  alone; at standstill only, because zero voltage short-circuits a turning machine. `p`: a P
  current controller (d error to d voltage, q error to q voltage, 5.8333 V/A; no
  integral part, decoupling or back-EMF term) with the exploration signal on top, at random
  speeds of `--sweep-speeds`; it trips at ±900 rpm. More warm-up episodes made the first
  pass worse in the one comparison (5 against 20, P controller).
- **Pass 1** runs the speeds in order of increasing magnitude, so that the actor meets the
  back-EMF step by step after the warm-up at standstill. Later passes use a random order.
- **Speed schedule** (`--speed-schedule`): the speeds of the episodes of a pass in exactly the
  given order, the same in every pass; a speed may occur twice. Example:
  `--speed-schedule=0,0,100,200,-100,-200,300,-300,500,-500` with `--warmup-episodes 0
  --actor-output-zero` runs standstill first with the actor that commands 0 V, then standstill
  with the first trained actor, then the speeds step by step. It replaces `--sweep-speeds`;
  the evaluation runs each speed of the schedule once.
- **Actor learning rate** (`--actor-learning-rate`, default 1e-4, critic 1e-3): with 1e-3 the
  first actors after the warm-up tripped for dozens of episodes, because the critic has only
  seen the warm-up actions by then. An actor that started as the P controller was broken by
  its first updates in the same way; that option was removed.
- **Reference range** (`--reference-step`, default 0.5 A): pass n draws its references in
  ± n × 0.5 A, at most ± 2 A, so the full range needs 4 passes. The warm-up uses ± 0.5 A.
  A pass is evaluated only once the range is ± 2 A, and after the last pass.
- **Noise** (`--noise-sigma`, `--noise-final`): falls geometrically over the episodes of the
  run, 0.06 → 0.02.
- **Exploration signal** (`--exploration`, default `gaussian`): `melody` replaces the noise by a
  voltage vector of the amplitude sigma that rotates in the dq frame with the notes of
  Jingle Bells (verse and chorus, 32 bars, 150 quarter notes per minute, 51.2 s). No Gaussian
  noise is added. With the melody every warm-up and training episode uses run mode 5 and is
  as long as the song instead of 10 s. The warm-up episodes take the low (G2 to A3), middle
  (G3 to A4) and high (G4 to A5) octave in turn, the training episodes the one of
  `--melody-octave` (default middle). The
  host trains after every episode with `--gradient-steps` minibatches (default 5000 with the
  melody, 1000 otherwise); evaluation episodes stay 10 s. The low octave drives the most
  current (about 1.9 A at 98 Hz with sigma 0.1 on the 4-machine bench). The tone
  is exact at standstill; at speed the phase currents carry it shifted by the electrical
  frequency.

- **Reward** (`--reward`, default `l1`): `sigmoid` is r_σ of the thesis (eq. 5.18 to 5.20):
  per axis the logistic function of −ln(19)·(2|e|/b_bad − 1), i.e. 0.95 at zero error and
  0.05 at b_bad (`--reward-bad`, default 0.1 of the rated current = 0.8 A). The trip penalty
  is unchanged. A checkpoint can only be continued with the reward it was trained with.
  One short simulator comparison (3 speeds, 2 passes): the same number of trips in pass 1
  as with `l1` (32 against 34).

With `--checkpoint` the defaults are no warm-up and the full reference range; the noise
decays as above. Simulator run `v6_sweep_warmup_refrange` (model, 5 speeds, 4 passes): no trip
in the warm-up, 26 of 46 training episodes tripped, evaluation without a trip after pass 3
(0.06 / 0.12 A).

Recorded channels (slots 1–35; slots 36–40 are the upload feedback):

- Training contract: `JSO_pmsm_sample` (1-based, 0 while no episode runs),
  `JSO_pmsm_obs_0..8`, `JSO_pmsm_action_d/q` (after noise, before scaling),
  `JSO_pmsm_noise_sigma`, `JSO_pmsm_isr` (low 16 bits of the ISR counter),
  `JSO_pmsm_episode_step`, `JSO_pmsm_terminated` (1 overcurrent, 2 phase-current sum).
- References and actual values of the same ISR: `JSO_pmsm_id_ref/iq_ref`,
  `JSO_pmsm_id/iq`, `JSO_pmsm_vd_cmd/vq_cmd` (limited command), `JSO_pmsm_vd/vq`
  (previous command), `JSO_pmsm_saturated`, `JSO_pmsm_speed_rpm`, `JSO_pmsm_mode`.
- Bench: `JSO_pmsm_ia/ib/ic`, `JSO_pmsm_v_dc`, `JSO_pmsm_plant` (2 real, 0 another DUT backend),
  `JSO_pmsm_state` (1 run, 2 done, 3 tripped, 4 aborted), `JSO_platform_state`
  (0 idle, 1 running, 2 control, 3 error), `JSO_pmsm_reject`.

## Training

```sh
# 1. speed sweep from random weights
python applications/pt1/train_pt1_live.py --mode sweep --passes 4 --actor-output-zero
# 2. continue the training of run 1
python applications/pt1/train_pt1_live.py --mode sweep --passes 1 --checkpoint artifacts/RUN1
# 3. apply only: upload the actor of run 1 and evaluate it, no training
python applications/pt1/train_pt1_live.py --mode sweep --evaluate-only --checkpoint artifacts/RUN1
# an externally trained actor (layer CSVs), evaluation only
python applications/pt1/train_pt1_live.py --evaluate-only --actor-csv DIRECTORY
```

The same options run without a board against a simulated bench (firmware sources compiled for
the PC, simulated machines): `artifacts/simulator/tools/build.sh`, then
`python artifacts/simulator/tools/fast_sim.py --mode sweep ...`.

`--algorithm pmsm_td3` selects TD3.

The launcher uses the firmware running on the board (`--device`, default
`192.168.1.233:1000`). `--flash` builds the firmware and programs the board first through
the CLI (`ultrazohm_cli flash`: Vitis/XSCT and JTAG, nothing is written to persistent
flash). The CLI's `generate` and `build` were run on this branch with Vitis 2022.2;
`flash` needs the board and is not tested. `--no-viewer` runs without DataViewer. The
launcher owns one acquisition service: close other board clients first.

Procedure per episode: upload the weights, set the noise, arm (`rl_real`, Enable System, Enable
Control), switch the prime mover on, set its speed reference, wait until the speed has settled,
`PMSM-Run`, read the recording until the episode ended, train.

- **Manual arming** (`--manual-arm`): the trainer still opens the DataViewer, assigns the
  channels, uploads the weights and runs the episodes, but it does not select the
  backend or enable anything. You do that in the DataViewer: `rl_real` in idle, **Enable
  System**, **Enable Control**, `RL-PM-Enable` = 1. The last step starts the training. After a
  trip the platform is idle again and the trainer waits for you to arm again (up to an hour).
- **Short mode** (`--rounds N`): per round up to 30 episodes at speeds uniform in
  ±500 rpm, then `--gradient-steps` updates (default 3000) and an upload. A trip ends the
  round early; training uses what was collected.
- **Sweep mode** (`--passes N`): DUT speeds -900, -800, …, 900 rpm (`--sweep-speeds`
  for another list), in a new random order every pass, one episode per speed,
  `--gradient-steps` updates (default 1000) and an upload after every episode, tripped
  or not. With 10 000 updates per episode the second pass on the software model ended in a
  chattering actor that tripped. A tripped speed is repeated with new references and does not count. Both
  directions and standstill are in the list because the actor only works at speeds it was
  trained at, and the DUT turns against the prime mover on the bench. Speeds are DUT
  speeds (`JSO_pmsm_speed_rpm`); the reference of the prime mover gets the opposite sign.
- **Best actor of a sweep training**: the actor is evaluated after every pass, and before
  the first one when the run starts from a checkpoint. A pass that did not improve the
  evaluation (fewer trips, then smaller mean current error) is undone: actor and critics go back to
  the best ones (`best/` in the run directory), the replay buffer keeps its data. The run
  ends with the best actor on the board, in `network.pt` and in `export/`;
  `evaluation.json` is its evaluation and names it in `evaluated`; `evaluations.jsonl`
  holds all of them. On the bench a further
  pass had turned an actor without trips into one that tripped.
- **Speed changes**: the host sends the new speed reference once; the firmware ramps it with
  1000 rpm/s (`speed_ref_ramp.c`). While the prime mover is off the ramp follows the shaft, so
  switching it on takes over a turning shaft without a step.
- **Update limit**: a training call never runs more updates than there are transitions in
  the replay buffer. The first tripped episodes hold a few dozen transitions; thousands of
  updates on those make the critic diverge (see "What to expect").
- **References without jumps** (`--no-jump`, also for `train_song.py`; off by default): every
  change of the id and iq reference follows the inclined sine (`uz_inclined_sine_jerk_free`)
  over half the duration of a setpoint, then the setpoint is held: 50 ms + 50 ms in sweep mode
  and with songs, 2.5 ms + 2.5 ms in short mode. It applies to training and evaluation. An
  episode starts at 0 A and ends at 0 A: its last transition ends with the last sample, so in
  sweep mode the last setpoint is not held. The change to the mirror image on a free shaft
  starts from the present reference and takes at most 25 ms. Only the reference is smooth: the voltage of an untrained
  actor and the exploration signal still make current steps, and a trip still switches off at
  once. The mean errors are not comparable with those of an evaluation in steps.
- **Reward**: `-(|i_d,ref - i_d,next| + |i_q,ref - i_q,next|) / 8 A` from the next
  observation. The transition into a tripped ISR is terminal and gets
  `--overcurrent-penalty` (default -30). The worst sustained reward inside the 5 A limit
  is about -1.4 per step, i.e. -28 discounted with gamma 0.95; a weaker penalty pays the
  agent for tripping.
- **Exploration**: `--noise-sigma` (default 0.03 in short mode, 0.8 V rms per axis; 0.1 tripped
  an actor from the software model five times in a row on the 4-machine bench).
  The 0.3 that `feature/jax_prototype` uses for TD3 trips the 5 A limit on noise alone.
- **Learners** (`pmsm_learner.py`): actor 9 → 64 ReLU → 2 tanh, critic 11 → 64 → 64 → 1,
  Adam (actor 1e-4, critic 1e-3), gamma 0.95, tau 0.005, batch 32 in short mode and 256 in sweep mode (`--batch-size`; 256 in short
  mode from random weights diverged on the software model). TD3 adds twin critics, target policy
  smoothing N(0, 0.2) clipped to ±0.5 and delayed actor updates.
- **Replay buffer**: all recorded transitions. `--replay-size` defaults to the size of the
  planned training (warm-up plus passes × episodes, a tenth on top for tripped episodes, at
  least 2 million; 84 bytes per transition), so nothing is overwritten during a run. A sweep
  episode adds 100 000 transitions, an episode with the melody 512 000.
- **Checkpoint**: `--checkpoint RUN` loads actor, critics and the newest 500 000 replay
  transitions (`replay.npz`, 45 MB, written at the end of a run, also a failed one) from
  the run directory of a previous run of the same algorithm. An actor alone is refused:
  the first updates of an untrained critic would pull it away from its policy. The replay
  transitions matter in the same way: without them the first updates of a continued run
  fit the first new episode alone.
- **Checks of a checkpoint**: the launcher refuses a checkpoint
  whose run has no `evaluation.json`, tripped in its evaluation, or had the voltage
  limiter active in more than 20 % of the ISRs of an evaluation episode (the actor
  chatters between the voltage limits there). `--force` overrides.
- **Apply only** (`--evaluate-only`): no training, no exploration noise. Uploads the actor
  of `--checkpoint` or `--actor-csv` and runs the evaluation of `--mode`.
- **External actor** (`--actor-csv DIR`, with `--evaluate-only`): a 9-64-2 actor as layer
  CSVs in `uz_nn` order, named `layer1`/`layer2` (this trainer's `export/`) or
  `ac_layer1`/`ac_layer_out` (IEMDC), each with `_weights.csv` and `_bias.csv`. The actor
  must have been trained with the normalization of `pmsm_ddpg_config.h` (8 A, 1000 rpm,
  48/√3 V). The IEMDC code uses 4.2 A and 3000 rpm: for such an actor change
  `PMSM_DDPG_RATED_CURRENT_A` and `PMSM_DDPG_RATED_SPEED_RPM` and rebuild the firmware.

The trainer rejects an episode whose sample index or ISR counter has a gap, or whose
logged references and actual values disagree with the observations or the one-step delay.

Outputs in the run directory (`--output`, default
`artifacts/pmsm-live-ALGORITHM-TIMESTAMP`): `progress.jsonl` (one line per training
call), `network.pt`, `critic.pt` (`critic2.pt` for TD3), `replay.npz`,
`export/layerN_{weights,bias}.csv`,
`evaluation.json`, `settings.json` and the acquisition directory with one continuous
10 kHz recording (about 1.7 MB/s, 6 GB per hour).

Every run ends with a greedy evaluation of the final weights:
short mode runs the 22 table setpoint pairs at 500 rpm, sweep mode one table episode per
speed. `evaluation.json` lists per episode the trips, the mean absolute error, `limited`
(fraction of ISRs with the voltage limiter active) and `sign_flips` (fraction of ISRs in
which an action changes sign); the summary holds the worst episode. A tracking actor has
both near 0; near 1 it chatters between the voltage limits. The
short evaluation only covers 500 rpm.

At the end of a run, also after an error or Ctrl-C, the host stops the
platform; the firmware clears the speed reference and `RL-PM-Enable`.

`update_parameters_prototype.py pmsm_ddpg DIRECTORY` uploads `layer1/2_{weights,bias}.csv`
(the trainer's `export/`) without training.

## What to expect

This section and the studies below were made for the 4-machine bench (AM8141 as prime mover,
same DUT type and same inverter); none of it was repeated on the deskbench. "Model" is the
software model `uz_pmsm_swmodel` with the sequencer compiled for the PC, "real" the DUT of that
bench, "simulated real plant" the simulated bench of `artifacts/simulator/tools`. The table
comes from the model and the learners of this directory, from random weights, one seed per row.

| Mode | Algorithm | Trips until training ran clean | Tracking |
|---|---|---|---|
| short, 200 rounds | DDPG | 13 tripped rounds, none after round 20 | evaluation: no trip, 0.06 / 0.06 A mean error (d / q) |
| short, 200 rounds | TD3 | 26 tripped rounds, none after round 26 | evaluation: no trip, 0.07 / 0.04 A |
| sweep, 1 pass | TD3 | 34 tripped episodes for the 10 speeds | evaluation: 2 trips in 10 episodes, 0.62 / 0.35 A |
| sweep, 1 pass | DDPG | 38 tripped episodes, 9 of 10 speeds done when the test was stopped | – |

- The default of 20 rounds is too few for a run from scratch; plan for 100 or more.
- Without the update limit the same tests were clearly worse: short mode needed 49 (DDPG)
  and 42 (TD3) tripped rounds, and sweep mode completed no speed in 100 attempts while
  the critic loss grew into the millions.
- The real DUT is not the model. From scratch, expect at least as many trips there, each
  one a platform stop with the prime mover coasting down.
- Starting from a software-model checkpoint avoided the trips in the one test of that
  path: TD3, 60 rounds on the model (26 tripped rounds, evaluation without trip), then 10
  rounds on a simulated DUT with 10 % more resistance and
  14 % more inductance ran without a trip. That test went through the real
  `ultrazohm_cli` service against a device simulator built from the firmware sources; the
  simulated DUT has ideal sensors and no inverter dead time.

### Actor output layer at zero (`--actor-output-zero`)

Implemented from the list below. A randomly initialized actor does not command 0 V at zero
input: every layer has random biases, the hidden layer passes its positive ones on, and the
output layer turns them into an offset. With seed 1 that is −0.08 / +0.21 of the range
(−2.2 V / +5.7 V); over 200 seeds the offset per axis has a median of 1.8 V and exceeds 4.9 V
in one seed of ten. At standstill 2.8 V of constant voltage reach the 5 A trip, so about half
of the seeds trip from the initialization alone. The recording `Z_real_song_no_warmup` shows
it: the first episode holds about +8 V on q against a negative q reference and trips after
17 steps.

`--actor-output-zero` sets the weights and the bias of the output layer to zero and leaves
the hidden layer random. The first actor then commands exactly 0 V for every input. It still
trains: the gradient of an output weight is the critic's slope times the hidden activation
it is attached to, and neither depends on the weight itself, so the first update moves the
output weights; from the second update on the hidden layer learns too. (A network of zeros in
both layers, as the warm-up uses on the board, could only learn its output bias.)

What it does not do: after the first round of updates the actor follows the critic's slope,
and the critic has seen one episode by then. Runs with a one-song warm-up tripped about 19
times after the warm-up with offsets of −7 to −24 V, which came from the updates and not
from the initialization.

### Start of training: what was tried (simulator, 2026-12-08)

Simulated real plant, Gaussian noise, `--speed-schedule=0,0,100,200,-100,-200,300,-300,500,-500`
once, no warm-up, seeds 1 and 2. Trips over the ten episodes:

| Start | Trips (seed 1 / 2) | Where |
|---|---|---|
| random actor | 23 / 45 | first episode: the initial offset |
| `--actor-output-zero` | 16 / 16 | from the second episode on: the first trained actor |
| P controller as actor (removed again) | 18 / 17 | the same |
| `--actor-output-zero --trips-per-update 10` | 100 / 130 | in blocks of ten: the same actor trips again |
| `--actor-output-zero --critic-only-episodes 1` | 21 / 43 | the third episode: the first trained actor |
| `--actor-output-zero --critic-only-episodes 3` | 29 / 35 | the fifth episode: the first trained actor |

The trips follow the first updates of the actor, wherever they are placed. Exploration alone
never tripped: every episode in which the board applied only the exploration signal completed.

### Trip study: the scale of the integrated-error inputs (simulator, 2026-12-08)

Tools: `artifacts/simulator/tools/fast_sim.py` runs the trainer against the firmware library
in one process without real time (a 10 s episode in well under a second), and
`trip_study.py` adds experimental host-side options to it. Simulated real plant, Gaussian
noise, 10 s episodes, `--actor-output-zero`, no warm-up, unless stated.

**Cause.** Observations 1 and 3 are the running sums of the normalized current errors. While
nobody tracks the references (zero actor, first episodes, every first visit of a new speed)
they wind up: 99 % of their values lie within ± 300 to 600 on the simulator and ± 800 to 1000
in the first episodes on the machine (`X`, `Y`, `Z3`), against ± 11 under a good controller
(`X`, evaluation) and at most ± 0.3 for the other seven observations. The networks are
trained on these raw values.

**Evidence.** Dividing the two observations by a constant on the host removes most trips of
both kinds. The scale is folded into the uploaded first layer, so the board computes the same
function and no firmware change is needed.

| Schedule 0,0,100,200,−100,−200,300,−300,500,−500 once | Trips per run (seeds) | Mean |
|---|---|---|
| unscaled | 23, 8, 16, 22, 5, 17, 32, 9 | 16.5 |
| ÷ 30 | 11, 3, 3 | 5.7 |
| ÷ 100 | 2, 2, 3 | 2.3 |
| ÷ 300 | 2, 3, 1 | 2.0 |
| ÷ 1000 | 0, 1, 0, 0, 0, 4, 1, 0 | 0.8 |

After the first update the unscaled actor commands 0.93 to 1.0 of the range on average over
the replay states (the data holds 0.05); scaled it commands 0.03 to 0.10. Scaling only the
critic's input gives 2.2 trips (five seeds, schedule 0,0,100), only the actor's 15.2, both
0.4, unscaled 11.8: the critic is the part that needs it.

| 4 passes, reference range 0.5 → 2 A | Trips per run | Final evaluation |
|---|---|---|
| 5 speeds, unscaled | 90, 42, 12, 17 | one run trips at 3 of 5 speeds; others 0.04 to 0.18 A |
| 5 speeds, ÷ 1000 | 0, 1, 2, 0 | no trip, 0.02 A, no chatter in all four |
| 5 speeds, ÷ 10000 | 0, 1, 0 | no trip, 0.02 to 0.04 A |
| 19 speeds (± 900 rpm), unscaled | 69, 32, 61 | one run trips at 3 of 19 speeds |
| 19 speeds, ÷ 1000 | 0, 1, 0 | no trip at 19 speeds, 0.02 to 0.03 A |
| software model, unscaled | 51, 14, 29 | one run trips at 5 of 5 speeds |
| software model, ÷ 1000 | 16, 1, 1 | no trip, 0.02 to 0.27 A |
| ÷ 1000 without `--actor-output-zero` | 22, 77, 53 | two of three chatter |

**What did not help** (schedule 0,0,100, three seeds, unscaled 13.7 trips): actor learning rate
1e-5 (13.3) and 1e-6 (8.3), 100 updates per episode (23.0), TD3 (9.0), noise 0.2 (14.7),
references of ± 0.02 A in the first episode (8.0).

**Melody with episodes of the length of the song** is less robust also with the scaling: 6 and
2 trips with good final actors in two runs, but one seed collapses in pass 2 (the same seed
unscaled too) with hundreds of trips after 7 samples. Each trip is followed by 5000 updates
there; with 200 updates after a tripped episode all three seeds finish without a trip in the
evaluation (26, 21, 4 trips, 0.02 to 0.12 A).

Limits: simulator only (ideal prime mover, plant 0.56 Ω / 2 mH); the scaling exists only as
`--x-int-scale` of `trip_study.py`, not in the trainer.

### Integrator gain in the firmware (`--integrator-gain`, simulator, 2026-12-09)

The IEMDC firmware, `uz_rlcc` (`feature/PCIM24_Hoerner_Testbench_increFilter`) and the Simulink
training models all integrate the normalized error with `ts` and multiply the result by `1/ts`
on the way into the network. The network therefore sees the plain sum of the error: 10,000
after one second of rated-current error. The thesis (Sec. 5.1) describes λᵢ = 1/f_c, i.e. the
time integral, which is 1 in that case.

The gain is now a runtime value of the actor (`pmsm_ddpg_set_integral_gain`, send field 31
`RL-Int-Gain`, host option `--integrator-gain`): observation = gain × sum. 1 is the previous
behaviour and the value after boot, 1e-4 the thesis, 0 switches both observations off. The
gain is stored with the run, and a checkpoint can only be used with the gain it was trained
with.

Same setups as in the trip study above (zero output layer, no warm-up, Gaussian noise unless
stated), trips per run during training:

| Setup | gain 1 | gain 1e-4 | gain 0 |
|---|---|---|---|
| Schedule 0, 0, ±100, ±200, ±300, ±500 rpm once, 8 seeds | 16, 8, 16, 22, 5, 18, 25, 9 | 0 in all 8 | 0 in all 8 |
| 4 passes, 5 speeds to ±600 rpm, 4 seeds | 90, 42, 12, 17 | 0, 1, 0, 0 | 0, 0, 0, 0 |
| 4 passes, 19 speeds to ±900 rpm, 3 seeds | 69, 32, 61 | 0, 0, 0 | 0, 0, 0 |
| 4 passes, software model plant, 3 seeds | 51, 14, 29 | 4, 1, 1 | 6, 1, 1 |
| 4 passes, melody with song-length episodes, 3 seeds | one seed collapses | 5, 3, 6 | 0, 3, 0 |

(The gain 1 column of the 4-pass rows is from the study above.) No final evaluation tripped
with gain 1e-4 or 0; mean errors 0.01 to 0.05 A, except model plant seed 1 (0.15 / 0.09 A at
1e-4, 0.07 / 0.20 A at 0) and melody seed 3 at 1e-4 (0.12 A, action sign flips in 94 % of the
steps).

The zero output layer is needed in addition. The same setups with a randomly initialized
output layer (no `--actor-output-zero`), trips per run:

| Setup | gain 1 | gain 1e-4 | gain 0 |
|---|---|---|---|
| Schedule once, 8 seeds | 29, 45, 21, 64, 23, 33, 17, 34 | 14, 9, 26, 12, 21, 14, 3, 8 | 9, 7, 31, 10, 9, 22, 2, 2 |
| 4 passes, 5 speeds, 4 seeds | 69, 33, 71, 252 | 32, 9, 42, 14 | 26, 16, 33, 13 |
| 4 passes, 19 speeds, 3 seeds | not run | 47, 14, 138 | 25, 13, 27 |
| 4 passes, software model plant, 3 seeds | not run | 25, 21, 24 | 25, 22, 19 |
| 4 passes, melody, 3 seeds | not run | 23, 8, 10 | 16, 17, 8 |

Most of these trips come before the first complete episode (typically 6 to 24 attempts). The
final actors are also worse: after 4 passes on 5 speeds the mean errors are 0.19 to 1.4 A
(0.02 to 0.05 A with the zero output layer), and about half of the runs end chattering.

Gain 0 is as accurate as 1e-4 here because the simulated plant matches its nominal parameters
and has no inverter nonlinearity; the thesis reports a persistent steady-state error on the
test bench without the integrated error. The simulator cannot show that.

### Training on a free shaft (simulator, 2026-12-09)

Simulator only (`trip_study.py --x-free-shaft J,C,V`): no prime mover, the shaft follows the
torque of the DUT. All episodes start at standstill (`--speed-schedule 0,0,...`); the firmware
is unchanged, because the speed is only checked at the start of an episode.

- Inertia 1.08e-4 kg m² (rotor of the AM8141, `deskbench_control.c`). For comparison, the
  speed deviation model identified on the bench (5200 rpm/s per A, torque constant
  0.252 Nm/A) gives 4.6e-4 kg m² for both machines with the coupling.
- Friction is assumed, not measured: 0.02 Nm Coulomb, 2e-5 Nm s/rad viscous.
- 1 A of q current accelerates the rotor by 22,000 rpm/s, so the shaft reaches the voltage
  limit (about 1600 rpm) within a reference step: the speed range is covered without a bench,
  and a part of every episode runs with the limiter active.

Trips per run during training (zero output layer unless stated), and the final actor evaluated
on the simulator with a prime mover at -600, -300, 0, 300, 600 rpm:

| Setup | gain 1 | gain 1e-4 | gain 0 |
|---|---|---|---|
| 10 episodes, 8 seeds | 20, 30, 40, 15, 27, 13, 18, 11 | 0 in all 8 | 0 in all 8 |
| 4 passes of 5 episodes, 4 seeds | 38, 69, 19, 114 | 0, 0, 0, 0 | 0, 0, 1, 0 |
| 4 passes of 19 episodes, 3 seeds | not run | 0, 0, 5 | 0, 0, 0 |
| 4 passes of 5, melody, 3 seeds | not run | 8, 1, 14 | 1, 4, 3 |
| 4 passes of 5, inertia 4.6e-4 (both machines), 4 seeds | not run | 1, 0, 0, 2 | 1, 1, 0, 0 |
| 4 passes of 5, random output layer, 4 seeds | not run | 6, 30, 41, 9 | 4, 39, 25, 20 |

Fixed-speed evaluation with the zero output layer and gain 1e-4 or 0: no trip in any run,
mean errors 0.02 to 0.07 A (melody up to 0.15 A), no chatter except one melody run. That is
the accuracy of training on the simulated bench. With gain 1 three of eight 10-episode runs
and two of four 4-pass runs trip in that evaluation; with a random output layer three of
eight.

### Free-shaft training on the bench (`--free-shaft`)

Sweep mode. Training and warm-up episodes run without prime mover; evaluation
episodes always run with it, at the speeds of `--sweep-speeds`.

- Host, per training episode: the prime mover brings the shaft to standstill, is switched off
  (`RL-PM-Enable` = 0), the episode starts. Before the next episode it is switched on again at
  the speed the shaft has, and ramped to standstill. Not with `--manual-arm`.
- Firmware (`deskbench.c`): while `RL-PM-Enable` is 0 the speed controller is disabled and the
  inverter of the prime mover is off.
- `--catch-to-standstill=false`: the prime mover is not used during the training at all. An
  episode starts with the speed that the one before left, as soon as the shaft has coasted below
  540 rpm. With `true` (default) the host stops the shaft before every episode, as described
  above.
- Firmware, sequencer: an episode with the prime mover off is a free-shaft episode.
  It starts only as a training episode and only below the soft speed limit (600 rpm); the
  host decides whether it stops the shaft before. Above 600 rpm a q
  reference that accelerates the shaft is mirrored, so tracking it brakes: a reference drawn
  above that speed is mirrored at once, one that is already applied moves to its mirror image
  within 0.025 s along the inclined sine (`uz_inclined_sine_jerk_free`), without a step. A
  reference that is drawn during the transition ends it. Above 800 rpm
  the episode ends with termination code 3: the DUT is tristated, the platform stays in
  control state, and the host stores the episode without trip and without penalty. The safe
  operating region of both machines ends at 3000 rpm.
- Firmware, DC link (with and without prime mover): above 51 V the episode trips
  with termination code 4, with platform stop like an overcurrent. The host re-arms and
  repeats the episode, but the transition gets no penalty and is not terminal for the critic.
  Reason: a braking DUT charges the DC link of a free shaft. The first run
  on the 4-machine bench (`F1_real_free_shaft2`) ended in its error state at 52 V, when the mirrored
  reference braked the shaft from 1005 rpm with 1.3 A.
- The speed limits are those of the 4-machine bench, which has the same inverter; there they
  were 1000 and 1300 rpm at first. In `F2_real_free_shaft_melody_high2` all
  60 attempts of pass 3 (range 1.5 A) then tripped on the DC link: the DC link holds about
  6.5 mF and only a standing load of about 2 W drains it, so 0.94 J lift it from 48 to 51 V,
  and a brake from about 1050 to 500 rpm returns 0.9 J. No brake that started between 600 and
  850 rpm tripped; passes 1 and 2 stayed below 910 rpm and 49.8 V. Hence 600 and 800 rpm.
- A pass has `--free-shaft-episodes` training episodes (default 5), all from standstill.
  `--sweep-speeds` only sets the speeds of the evaluation (default -900 to 900 rpm in steps of
  100). With `--speed-schedule` its length sets the number of episodes instead.

Simulator (free shaft with the inertia of both machines, 4.6e-4 kg m², friction assumed; zero
output layer, no warm-up, 4 passes), trips per run during training and the evaluation with
prime mover:

| Setup | gain 1 | gain 1e-4 | gain 0 |
|---|---|---|---|
| 5 episodes per pass, 4 seeds | 20, 20, 15, 39 | 0, 0, 0, 0 | 0, 0, 0, 0 |
| 19 episodes per pass, 3 seeds | not run | 0, 0, 0 | 0, 0, 0 |
| 5 per pass, rotor inertia only (1.08e-4), 4 seeds | not run | 0, 0, 0, 0 | not run |
| 5 per pass, melody, 3 seeds | not run | 0, 0, 3 | 0, 2, 0 |

With gain 1e-4 or 0 no evaluation tripped; mean errors 0.01 to 0.03 A, no chatter except one
melody run. With gain 1 two of four evaluations trip. The shaft stays below about 1000 rpm
(99th percentile 970 to 1150 rpm); the speed limit ended an episode in 3 of the 24 runs with
gain 1e-4 or 0 (1 to 7 episodes, all with the melody).

### Songs as exploration signal (`--exploration song`)

Instead of the notes of Jingle Bells, the exploration signal can be a song stored as PCM in
the firmware.

- `uz_music_player` (firmware) plays a song one frame per control interval and only hands out
  the samples, scaled to -1 to 1. A frame has two channels: the song, and the song with every
  frequency shifted by a quarter period. As d and q voltage the pair is a vector that rotates
  with the momentary pitch of the song and has its loudness as length: the generalization of
  the rotating vector of the melody, and two uncorrelated signals for the two actions. A later
  playback on the prime mover would use the first channel alone as d-axis voltage; that is
  not implemented.
- Sequencer: `RL-Explore` 4 + n selects song n. Its channels times the noise sigma are added
  to the d and q action. Training episodes (run mode 5) are `--episode-seconds` long
  (`RL-Song-Time`). The song goes on where the last episode stopped, also after a trip, and
  starts again after its end.
- Host tool `music/convert_music.py`: ffmpeg decodes every audio file of `music/audio/` (or the
  songs of a manifest, `--manifest`) to 10 kHz mono, with a high-pass at 180 Hz (below the corner frequency of the machine the
  current is the voltage over the resistance, so bass would trip), a low-pass at 4 kHz and level
  normalization. It adds the quadrature channel and writes into `src/uz/uz_music_player/`: the
  samples of song N as `uz_music_song_data_N.bin`, `uz_music_song_data.S` that links them into
  the read-only data (a C array of this size takes the compiler minutes), the table of the songs
  `uz_music_song_data.inc` and `uz_music_song_data.json` for the trainer. The name of a song is
  the name of its file without extension (`--song last_christmas`). It prints the d-axis current
  that each song drives at sigma 0.06. 20 kB per second of song and channel: 5 minutes are 12 MB.
- The files in `music/audio/` are the songs of a build. `UZ_MUSIC_SONGS_GENERATED 1U` in
  `uz_global_configuration.h` compiles them in; with 0U (as committed) the firmware has no
  songs. Audio sources and the generated data are not in the repository. Ten songs of 38 minutes
  in total are 92 MB in the firmware image, which the JTAG download has to transfer at every
  `--flash`.

```
python applications/pt1/music/convert_music.py            # all files of music/audio
python applications/pt1/music/convert_music.py --demo     # with a synthetic demo song
# set UZ_MUSIC_SONGS_GENERATED to 1U, then train with --flash:
... train_pt1_live.py ... --exploration song [--song NAME] [--episode-seconds 30]
```

If the firmware on the board has no songs, it ignores the selection and keeps its previous
exploration signal. The episodes then do not have the requested length and the trainer stops
with an error at the first one (unless that length happens to be 51.2 s after a melody run).

### Block transfer from the host to the R5 (`block_transfer.py`)

The send fields carry one float per command and at most one command per control interval,
without acknowledgement: 770 actor parameters take 1.9 s, and a song would take hours. The
block transfer is a second path for bulk data. Not yet run on the board: see "State" below.

```
host                         A53 (FreeRTOS)                         R5 (Baremetal)
block_transfer.py  --TCP-->  sw/block_transfer.c                    uz_block_transfer (background loop)
 port 1001                    payload -> data area in the DDR  -->   CRC-32, then the target takes it
 header, payload              request -> shared OCM            -->   reply -> shared OCM
          <-- status --       reply <--                              targets: actor parameters, song
```

- **Protocol** (`vitis/software/shared/uz_block_transfer_shared.h`): the host sends magic,
  target, length, CRC-32 and the payload, and gets a status back. The A53 asks the R5 with
  BEGIN whether the target takes a block of this length now, writes the payload into the data
  area, and hands it over with COMMIT. The R5 computes the CRC-32 over what it reads from the
  memory, so a wrong cache handling between the processors shows as a CRC error, not as wrong
  data. A sequence number matches requests and replies.
- **Memory**: request and reply are small structs in the shared OCM (offset 0x1000 in the banks
  of the user data). The data area is the top 32 MiB of the DDR range of the R5, 0x46000000 to
  0x47FFFFFF; the R5 linker script now ends below it (96 MiB instead of 128 MiB). Its first
  64 KiB take actor parameters, the rest the song (up to about 14 minutes), so that parameter
  uploads do not overwrite a song that is being played.
- **R5**: `block_transfer_step()` runs in the background loop of `main.c`, never in the control
  interrupt. Cache invalidation is done in pieces of 4 KiB, because the BSP masks the interrupts
  during it. A block is refused with "busy" while an episode or an upload through the send
  fields runs, and no episode starts while a block is on its way (the start is rejected with
  reason 4, as during an upload through the send fields). A block that is not committed within
  30 s is dropped.
- **Targets** (`uz_actor_block_targets.c`): targets 1 to 3 replace all parameters of an actor
  at once (same numbers and order as the upload through the send fields; refused unless the
  count fits and all values are finite). Target 16 is a song: it is played from the data area
  and becomes the last song of the catalog; `RL-Explore` 1000 selects it.
- **A53**: one more thread, `block_transfer_thread`, with a TCP server on port 1001. The
  JavaScope connection and its protocol are unchanged.
- **Trainer**: `--weight-upload block` sends the actor as one block instead of through the send
  fields (default: `fields`). `--exploration song --song-file FILE` converts an audio file and
  loads it at the start of the run; the firmware does not have to contain any song.

```
python applications/pt1/block_transfer.py --device 192.168.1.233 --silence 30   # check and speed
python applications/pt1/block_transfer.py --device 192.168.1.233 --song music/audio/my_song.mp3
... train_pt1_live.py ... --weight-upload block --exploration song --song-file music/audio/my_song.mp3
```

`train_song.py` wraps this for a song from a link or a file:

```
python applications/pt1/train_song.py --url URL --name my_song --episodes 10 --flash --output artifacts/bench/RUN
python applications/pt1/train_song.py --file music/audio/my_song.mp3 --episodes 10 --dry-run
```

With `--url` it downloads the audio track with yt-dlp (through `uvx`) as
`music/audio/NAME.mp3`, unless that file is already there. It converts the song, refuses one
that is longer than the song memory of the board (837 s) and divides it into `--episodes`
episodes of equal length over `--passes` passes (default 2), so that the training plays the
song once. Then it starts `train_pt1_live.py` with the free-shaft settings that ran on the
bench, `--song-file` and `--weight-upload block`; further options are passed on and override
these. Use links only for audio that you are allowed to download.

State: unit tests of the R5 side (protocol, targets), of the host side (against a stand-in
server) and the trainer path on the simulator, where the shim plays the A53 and the R5 code is
the real one. There, a training with `--weight-upload block` gives bit-identical results to one
with `fields`. Both firmware images build. The A53 server and the cache handling between the
processors have not run on hardware.

Measured on the bench (2026-12-09): both checks pass, i.e. the R5 computes the CRC-32 that the
host sent. An upload of the 770 parameters of the PMSM actor takes 34 ms (1.9 s through the
send fields). A training with `--weight-upload block` and `--song-file`
(`G1_real_song_block3`) matches the one with the baked song and the upload through the send
fields (`F3_real_free_shaft_wham3`): no trip, evaluation 0.03 / 0.10 A against 0.04 / 0.09 A,
and 1.9 s less between two episodes. Songs load at 0.31 MB/s, about 36 s for a song of 4.6
minutes: 95 % of that is the transfer, not the check on the R5. The cause is the JavaScope
stream task of the A53, which does not block while a client is connected and has a higher
priority than the lwIP thread: without a client on port 1000 the same transfer runs at
4.25 MB/s. See `freertos_bsp_tcp.md`.

### JAX backend of the host learner (`--backend jax`)

`--backend {torch,jax}` selects the toolchain of the host learner; the default `torch` is
`pmsm_learner.py` as before. `jax` is `pmsm_learner_jax.py`, an independent copy of the DDPG
and TD3 learners: same networks, losses, Adam steps, target updates and hyperparameters. It
needs `jax` in addition (`requirements-jax.txt`); without it the PyTorch path runs as before,
JAX is only imported when the backend is selected. `train_song.py` passes the option on.

```sh
uv pip install --python .venv/bin/python -r applications/pt1/requirements-jax.txt
python applications/pt1/train_pt1_live.py --backend jax --mode sweep ...
```

What differs:

- **One compiled loop per training call.** All updates of a call, including the drawing of the
  minibatches, run as one `jax.lax.fori_loop` inside `jax.jit`. The number of updates and the
  fill level of the replay buffer are run-time values, so a growing buffer or a shorter
  training call after a trip does not compile again. Compiled once per process: per algorithm,
  batch size and `train_actor` (critic-only episodes are a second function).
- **Replay buffer.** It stays the NumPy ring buffer of the trainer. The compiled loop draws from
  a copy inside JAX (`ReplayMirror`, one array of capacity x 22 float32) that receives only the
  transitions added since the last call. A NumPy array handed to a compiled function is copied
  in full on every call (0.1 s for 1.5 million transitions, as much as 400 updates take);
  the copy costs the memory of the buffer a second time (176 MB for 2 million transitions).
- **Random numbers.** The networks start from the PyTorch initialization, so a seed gives both
  backends the same first actor. The minibatches and the TD3 target noise come from a JAX key
  that is drawn from the trainer's generator once per call. After the first update the runs of
  the two backends differ, including the order of the speeds from pass 2 on.
- **One thread.** JAX sizes its thread pool to the CPUs the process may use at the moment its
  backend starts, and has no option for it. With that pool an update takes 0.43 to 0.48 ms on
  about 1.5 cores; with one thread it takes 0.25 ms, because the matrices are too small to
  share. `pmsm_learner_jax.py` therefore limits its own thread to one CPU while it starts the
  JAX backend (`start_backend_single_threaded`) and removes the limit right after, so the rest
  of the trainer is not confined. This works where the operating system has CPU affinity
  (Linux); elsewhere the learner runs with the pool, at the slower rate. The PyTorch path is
  limited the usual way, with `torch.set_num_threads(1)`.

What is the same: episode validation, rewards and metrics (the NumPy functions of
`pmsm_learner.py`), the trainer, the bench procedures, both upload paths, `BestActor`, the
export and the checkpoint files. `learner.policy` (and `.actor`, `.critic`) of the JAX learner
are PyTorch networks that are refreshed from the JAX parameters on every access, so everything
that takes the PyTorch actor works on them; they are read-only. A run directory holds the same
`network.pt`, `critic.pt` (`critic2.pt`) and `export/` as with PyTorch. `settings.json`
records the backend, and `--checkpoint` refuses to continue a run with the other one;
`--evaluate-only` takes a checkpoint of either. As with PyTorch, the Adam moments are not
part of a checkpoint.

Equivalence: with the same starting weights, minibatches and target noise, five updates give
the same actor, critics and target networks as PyTorch within 6e-8 (float32 rounding;
`test_pmsm_learner_jax.py`).

Measured (2026-12-09, this PC, batch 256, replay of 1.5 to 1.9 million transitions that grows
by 100,000 between the calls, one process at `nice 19` on cores 20-31, no other job; best of
5 calls, PyTorch best of 2), milliseconds per update:

| updates per call | DDPG PyTorch | DDPG JAX | TD3 PyTorch | TD3 JAX |
|---|---|---|---|---|
| 1000 | 1.87 | 0.26 | 2.00 | 0.34 |
| 2784 | 1.79 | 0.25 | 2.04 | 0.34 |
| 5000 | 1.83 | 0.25 | 1.99 | 0.33 |

So 7 times as fast for DDPG and 6 times for TD3, on one core each (CPU time / wall time 1.00).
The remaining time is the arithmetic of the updates, not call overhead. These numbers need the
backend started with one thread, as the module does. With the thread pool that JAX starts by
default an update takes 0.43 to 0.48 ms (DDPG; measured again on 2026-12-09 with the limit
removed: 2,784 updates in 1.2 s) and 0.55 to 0.64 ms (TD3), on about 1.5 cores. The first training call of a process compiles the loop: 0.8 s including
the first copy of 1.5 million transitions; the first critic-only call another 0.5 to 0.8 s.
Later calls do not compile again (checked in the tests through the cache of the compiled
function).

Simulator (`fast_sim`, firmware code in the loop, 2026-12-09): two passes over -300, 0 and
300 rpm from `--actor-output-zero` with `--integrator-gain 1e-4`, seeds 1 to 5; the free-shaft
runs with `--weight-upload block`, seeds 1 to 3. Trips of all training episodes, and trips and
mean current error (d / q, mean over the seeds) of the final evaluation:

| run | backend | training trips | evaluation trips | evaluation error in A |
|---|---|---|---|---|
| DDPG | PyTorch | 1 | 0 | 0.126 / 0.126 |
| DDPG | JAX | 0 | 0 | 0.132 / 0.112 |
| TD3 | PyTorch | 4 | 0 | 0.168 / 0.171 |
| TD3 | JAX | 4 | 0 | 0.154 / 0.212 |
| DDPG, free shaft | PyTorch | 0 | 0 | 0.018 / 0.012 |
| DDPG, free shaft | JAX | 0 | 0 | 0.018 / 0.016 |

The runs are not bit-identical (other random numbers after the first update). The spread
between the seeds is larger than the difference between the backends: 0.03 to 0.31 A (d) with
PyTorch and 0.04 to 0.37 A with JAX for DDPG. Seed 5 of DDPG ends in both backends with an
actor whose action changes its sign in every step at all three speeds (`sign_flips` 1.0); all other runs
are at 0.05 or below. A JAX run directory was continued with `--backend jax --checkpoint` (it loaded the
networks and 500,000 replay transitions; its first evaluation gave the numbers of the saved
actor) and evaluated with `--evaluate-only` in both backends, with identical results.

Limits: CPU only (a GPU was not tried and the installed wheel has no CUDA). The experimental
options of `trip_study.py` that replace `learner.actor` (`--x-int-scale-actor`,
`--x-int-scale-critic`) work with PyTorch only. Not run on the bench.

### Host updates during the episode (`--async-training`)

Without the option the host trains between two episodes; with the block upload that training
is about 92 % of the pause (4.9 s of 5.3 s for 2,784 updates). With `--async-training` (sweep
mode) the updates run in a background thread while the next episode is recorded:

1. the episode has ended: wait for the background updates (normally long finished) and store
   the data of the episode;
2. upload the actor and start the next episode;
3. start the updates on the buffer as it is now.

Nothing changes the buffer or the networks while the updates run, so the result does not
depend on timing and needs no locks. The price is that the actor on the board is one episode
behind the data: the updates during episode k+1 use the data up to episode k, and their actor
runs in episode k+2. Two places train as without the option: after the first episode (the
buffer is empty while it runs), and before every evaluation, so that the evaluated actor has
seen all data. The updates of the background thread use a random generator of their own, so a
run with the option is not sample-identical to one without.

## Further improvements (not implemented)

Ideas for the warm-up, noted on 2026-12-08. Background: at standstill the warm-up only
contains actions within ± sigma (± 0.1 of the range, ± 2.8 V), and with the melody only on the
circle of that radius. The first actors after the warm-up command 0.25 to 0.9 of the range as
a constant offset and trip within 9 to 16 steps (recording `Y_real_sweep_fullsong`).

- **Amplitude per octave** (host only): sigma 0.1 / 0.2 / 0.4 for the low / middle / high
  octave drives about the same current (about 2 A, calculated) and covers three rings of
  actions instead of one.
- **Gaussian warm-up with its own, larger sigma** (host only): about 0.15 fills the disc up to
  roughly 0.45 without tripping at standstill (calculated).
- **Uniform noise or a fourth, higher octave** (firmware): ± 0.3 per axis evenly, or a ring at
  about 0.8 from 784 Hz upward.
- **Short voltage pulses that stop before the current gets high** (firmware): the only way to
  show the critic what a large sustained offset does without a trip.
- **Smaller actor steps at the start** (host only): fewer actor updates per episode or a
  learning rate that ramps up over the first episodes, so that the actor moves only a little
  between two episodes and the new data covers where it went.
- **Sample recent data more often** (host only): a tripped episode adds about ten transitions
  to hundreds of thousands, so uniform sampling hardly sees it.

## Installation

Firmware, CLI and DataViewer of the same checkout must be used together. This branch has
no `uz_developer`; install the host tools into one environment from the repository root.
The DataViewer package brings the CLI of this checkout, which is built from source and
needs a Rust toolchain (`cargo`) on the `PATH`:

```sh
uv venv .venv --python 3.12
# CPU build of PyTorch: the networks are tiny, and the default wheel pulls several GB of CUDA libraries.
uv pip install --python .venv/bin/python torch --index-url https://download.pytorch.org/whl/cpu
uv pip install --python .venv/bin/python ./ultrazohm_dataviewer -r applications/pt1/requirements.txt
```

`--backend jax` needs one more package (CPU wheel):

```sh
uv pip install --python .venv/bin/python -r applications/pt1/requirements-jax.txt
```

Reinstall after changing `javascope.h` or the CLI sources. An older `ultrazohm_cli` on the
`PATH` (for example a `uv tool` install) does not accept the 40-channel firmware.

## Tests

```sh
# host: learners, episode validation, bench procedures against a simulated board
uv pip install --python .venv/bin/python pytest
.venv/bin/python -m pytest applications/pt1
# firmware: sequencer, actor, software model (Ceedling, in vitis/software/Baremetal)
ceedling test:test_pmsm_replay test:test_uz_exported_actor test:test_uz_pmsm_swmodel
```
