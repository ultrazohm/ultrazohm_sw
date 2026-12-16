> Design notes of the 4-machine bench (`feature/uz_m4inverter_4machines_rl`). The deskbench has no
> software model on the board and another arming procedure: `applications/pt1/README.md`.

- Start a new branch feature/uz_m4inverter_4machines_rl from this branch: https://github.com/ultrazohm/ultrazohm_sw/tree/feature/uz_m4inverter_4machines
- Use the implementation from here https://github.com/ultrazohm/ultrazohm_sw/tree/feature/jax_prototype

Idea
----

- Using the software pmsm model https://ultrazohm.org/software/control/uz_pmsm_swmodel/uz_pmsm_swmodel.html as the plant
- Train a continuous DDPG/TD3 agent where training happens on a host machine with python and the actor interacts with the software model on the arm r5 of the ultrazohm
- Use the dataviewer and the script to automate the training
- Check if there are any differences between the RL current control implementation of jax_prototype and https://github.com/ultrazohm/ultrazohm_sw/tree/Branch_iemdc_d1
- Training has two modes: One where short episodes are used like on the jax branch
- We use the Beckhoff machine
- One where we have different rotational speeds [0 100 200 300 400 500 600 700 800 900] and random reference currents within +/- 2 A where for each rotational speed, we have 20 difference reference currents, each applied for 0.5s
- One rotational speed is one episode. so we go to one speed with the PM speed controlled and the DUT controlled by RL but the controller is turned of (tristate). Then, RL controller is enabled with tristate off and the current references are applied. then episode ends after the 20 reference currents and tristate is on again for DUT, training pauses, PM goes to the new speed, repeat for next episode.
- How many full passes for all speeds has to be defineable with number of episodes
- If the phase current is above 5 A, DUT enters tristate, episode ends and a penalty is given for the reward -> failed episode starts again

Design
------

Scope
- Branch `feature/uz_m4inverter_4machines_rl` from `feature/uz_m4inverter_4machines` (abe4067f5). No merge of `feature/jax_prototype` (9c30b58c4); the RL pieces are copied and adapted. Vivado design, xsa and wizard files are not touched.
- FOC for all four machines stays exactly as it is. The only functional addition is: the DUT M2 can be controlled by the RL actor instead of FOC, against either the real machine or the software model (same idea as `select_CIL` / `select_Real` on Branch_iemdc_d1, with `uz_pmsm_swmodel` instead of the FPGA model).
- RL applies to M2 only, with M1 as speed-controlled PM. M3/M4 stay tristated during RL runs.

Port list
- Copy from jax: `vitis/software/Baremetal/src/uz/uz_exported_actor/` (actor, `examples/uz_actor_pmsm_*`, `examples/pmsm_ddpg/`, and the PT1 files `uz_actor_pt1_replay.*`, `uz_actor_pt1_example.*`, `examples/pt1_dqn/`, `examples/pt1_ddpg/` because the weight-upload state machine lives in `uz_actor_pt1_replay.c`; the PT1 demo is not wired to any button or field), `uz_pmsm_swmodel/` (Heun), `uz_integrator/` (`uz_integrator_heun`), their unit tests, `applications/pt1/`, `ultrazohm_cli/`, `ultrazohm_dataviewer/`.
- Do not copy jax `uz_PMSM_config` (it changes `struct uz_PMSM_t` and would break `uz_pmsm_control` and `deskbench_control.c`). Add `uz_PMSM_config_assert_model` to the M4 version instead.
- Adapt by hand: `sw/isr.c`, `main.c`, `sw/ipc_ARM.c`, `sw/javascope.c`, `include/javascope.h`, `globalData.h`, `uz/uz_global_configuration.h` (`UZ_NN_MAX_INSTANCES`, `UZ_NN_LAYER_MAX_INSTANCES`, `UZ_PMSM_SWMODEL_MAX_INSTANCES`, `UZ_PT1_REPLAY`/`UZ_PT1_TRAINING` as compile switches only), `hw_init/uz_rpu_assert_configuration.c`.
- New glue module `sw/deskbench_rl.c` / `include/deskbench_rl.h` (next to `deskbench_control.c`): reads the M2 measurements, steps the sequencer, drives the M2 PWM block and requests the platform stop. `isr.c` only gets the two control-mode cases and one call.
- Not ported from jax: the `#if UZ_PT1_REPLAY` branch in `isr.c` that skips ADC and PWM, the PWM disable in `main.c`, the idle lock in the platform state machine.

Protocol
- 40 JavaScope channels: jax changes to `shared/APU_RPU_shared.h` (`JS_CHANNELS 40`), FreeRTOS `main.h` and `sw/ethernet.c`; `ipc_ARM.c` selects channels with the generic range 201..200+JS_CHANNELS instead of 20 hard-coded cases. The Java JavaScope does not work with this firmware; the bench is operated with `ultrazohm_cli` / `ultrazohm_dataviewer gui --live` built from this branch.
- Send fields 1-20 and buttons 1-8 keep their M4 meaning. New entries are appended to `gui_button_mapping` after `Error_Reset` (ids stay below 201):
  - `Set_Send_Field_21..32`: NN-Layer, NN-Type, NN-Index, NN-Value, NN-Target, DDPG-Noise, PMSM-Run, RL-Seed, RL-Ref-Limit, RL-Explore, RL-Int-Gain, RL-Song-Time (29 to 32 are appended after `My_Button_12`). `snd_fld[]` grows accordingly.
  - `My_Button_9..12`: rl_real, rl_swmodel (control mode, idle only, like buttons 5-8), nn_begin, nn_finish (jax buttons 7/8).
  - `PMSM-Terminate` is dropped: overcurrent termination is always on.
- `ultrazohm_cli`: read the number of send fields and buttons from `javascope.h` instead of requiring exactly 20 and 8 (`header_mapping.rs`, `service.rs`); status feedback bits stay for buttons 1-8. Dataviewer live panel shows the extra buttons.
- Channel plan: slots 1-27 as on jax (sample, 9 observations, 2 actions, noise_sigma, isr, episode_step, terminated, references, currents, commands, applied voltage, saturated, speed, mode), slots 28-35 new (M2 phase currents a/b/c, V_dc, plant, sequencer state, platform state, reason why the last start was refused), slots 36-40 upload feedback.

Control modes (firmware)
- Two new entries in `enum control_mode_t`, handled next to the existing modes in `isr.c`:
  - `control_mode_m12_rl` ("real"): M1 FOC with speed control as today. `m2_dut_control` stays disabled, but `uz_pmsm_control_sample_duty` still runs for M2 every ISR, so the angle, i_dq, speed and the safe-operating-region check stay exactly as in FOC. M2 duty cycles come from the actor instead.
  - `control_mode_rl_swmodel` ("model"): actor against `uz_pmsm_swmodel`. All four PWM blocks stay tristated in every state.
- In both RL modes the running state releases no PWM block. In `control_mode_m12_rl` the M1 block is released in the second ISR of the control state (when its registers hold a FOC duty cycle), the M2 block only while an episode runs. Existing modes are unchanged.
- Real-plant actuation mirrors Branch_iemdc_d1: observation from `m2_actual_data` (i_dq, speed) -> actor -> `actor.limited` (not `actor.applied`: the PWM update is the one-step delay) -> `uz_Space_Vector_Modulation(v, V_dc measured, theta_el_advanced)` -> `pwm_2L_1` duty cycles.
- Actor contract unchanged from jax: 9 observations, 9-64-2 network, normalisation 8 A / 1000 rpm / 48/sqrt(3) V, axis-priority limiter, integrators and voltage history reset at every episode start.
- Software model parameters: the AM8141 values of the motor database (`docs/source/software/control/uz_pmsm/available_machines.csv` on jax): R 0.51 Ohm, Ld = Lq 1.75 mH, psi 0.042 Vs, p 4. Against jax only the resistance changes (`PMSM_DDPG_RESISTANCE_OHM` 0.45 -> 0.51, also in `pmsm_ddpg/manifest.json` and the README). The FOC configuration of the real machines in `deskbench_control.c` (0.51 Ohm / 2 mH) is not touched.

Episode sequencer (firmware, one episode per start command)
- `uz_actor_pmsm_replay.c`, rewritten as pure logic (inputs: plant, platform state, measurements; outputs: command, PWM release, stop request). States: idle -> run -> done, tripped or aborted. The DUT is tristated in every state except run.
- Start (`PMSM-Run`: 1 short training, 2 evaluation, 3 sweep training, 4 sweep evaluation, 5 sweep warm-up, 0 abort) is accepted only if: platform in control state, an RL control mode selected, a completed actor upload since boot (zero weights would command zero voltage), no upload active, and on the real plant the M2 inverter enabled, |n - m1_n_ref| within 30 rpm, M2 phase currents below 0.5 A and V_dc above 40 V. A refused start reports its reason in channel slot 35.
- PM speed is set by the host through the existing send field 1 (`m1_n_ref`) on both plants. On the real plant M1 FOC tracks it; in the model it is the mean speed: the model adds the speed deviation that the DUT torque causes on the bench (second-order response to iq, identified on bench recordings).
- References are drawn on the R5 (xorshift32, seed from `RL-Seed`): i_d and i_q each uniform in [-2, 2] A, or in the smaller range set with `RL-Ref-Limit` (training episodes only).
- Sweep training from random weights: 3 warm-up episodes with a network of zeros on the board at standstill (exploration signal alone; host networks learn from its data), pass 1 in order of increasing speed, reference range ±0.5 A growing by 0.5 A per pass, noise falling geometrically over the run, actor learning rate 1e-4.
- Free-shaft training (`--free-shaft`, real plant): training episodes run with M1 disabled and tristated from standstill; the sequencer mirrors accelerating q references above 600 rpm and ends the episode at 800 rpm without a platform stop. Evaluation always uses the prime mover.
- Integrated-error observations are scaled by `RL-Int-Gain` (`--integrator-gain`): 1 plain sum (IEMDC), 1e-4 time integral (thesis), 0 off.
- Songs as exploration signal (`--exploration song`): `uz_music_player` plays PCM generated by `applications/pt1/music/convert_music.py`; the two channels (song and its quadrature) are added to the d and q action, episodes have a set length and the song continues over episodes.
- Block transfer from the host to the R5 (`applications/pt1/block_transfer.py`, `shared/uz_block_transfer_shared.h`): TCP port 1001 on the A53, payload into the top 32 MiB of the R5 DDR range, request and reply in the shared OCM, CRC-32 checked on the R5 in the background loop. Targets: actor parameters (`--weight-upload block`) and a song loaded at runtime (`--song-file`).
- Exploration signal `RL-Explore`: Gaussian noise or Jingle Bells as a rotating voltage vector (three octaves). Run mode 5 is a sweep training episode of the length of the song (warm-up).
  - Short episode: 100 control steps, two references, switch after 50 steps.
  - Sweep episode: 100 references, 1000 steps (0.1 s) each.
  - Evaluation: no exploration noise; the IEMDC setpoint table scaled to 2 A.
- Episode start: the starting ISR writes the first actor duty cycle, the next ISR releases the M2 tristate. The M2 PWM block is never released while its duty cycle is still 0. The software model mirrors this: it is not advanced in the first interval.
- Evaluation episodes walk through the setpoint table: a short evaluation uses two consecutive entries and advances by one, writing `RL-Seed` restarts the table.
- Episode end: DUT tristate in the ISR of the last logged sample, platform stays in control state, PM keeps its speed.
- Overcurrent: any M2 phase current above 5 A (model: |i_dq| above 5 A). In the detecting ISR the M2 PWM block is tristated with `uz_PWM_SS_2L_set_tristate`, the sample is logged with terminated = 1, and `ultrazohm_state_machine_set_stop(true)` is called. The platform goes to idle: all inverters tristated, enables cleared, the PM coasts. Same path on both plants.
- Phase-current sum (real plant): |i_a + i_b + i_c| of M2 above 1 A in 5 consecutive ISRs, checked in `control_mode_m12_rl` while the platform is in control state. It takes the same path as an overcurrent and the host handles it the same way: penalty, training, retry. Outside an episode there is nothing to penalise; the host re-arms and starts again.
- DC-link undervoltage (real plant): V_dc below 40 V during an episode ends it with DUT tristate and platform stop, without termination flag. No command is issued in that ISR, so the modulator never sees the low voltage. The host ends the run.
- Leaving control state, changing the plant or `PMSM-Run` 0 aborts a running episode.
- Weight upload: jax protocol unchanged apart from the new field and button numbers. Begin is refused while an episode runs. It works in idle and in control state, so the PM keeps turning during an upload after a normal episode.

Safety requirements (real plant)
- Assert callback: tristate all four PWM blocks through `uz_PWM_SS_2L_set_tristate` before the existing `ultrazohm_state_machine_set_error(true)`; skip NULL handles and guard against re-entry.
- DUT off while the PM spins is always PWM tristate, never duty 0. Duty 0 is low side on and short-circuits the spinning machine (about 19 A at 900 rpm, above 5 A from about 150 rpm). With `m2_dut_control` disabled, `uz_pmsm_control_sample_duty` returns duty 0 for M2 outside an episode, so the tristate is the only thing that keeps the DUT current at zero.
- No episode start without plausible V_dc; `uz_Space_Vector_Modulation` asserts on V_dc <= 0.
- Episodes are bounded in firmware, so a lost host leaves the DUT tristated and the PM under FOC.
- Trip penalty no weaker than -r_max/(1-gamma) (about -30 with gamma 0.95), otherwise tripping pays off for the agent.
- A current limit is set on the 48 V supply before real-plant runs; the value is left to the operator.
- Not covered: an R5 hang without an assert leaves both inverters at their last duty cycles. The supply current limit is the only layer against that; the 2L PWM blocks have no gate enable in this bitstream.

Host training (`applications/pt1/train_pt1_live.py`, PMSM algorithms)
- The episode procedures and training loops are in `applications/pt1/pmsm_bench.py`, the learners in `pmsm_learner.py`; the launcher only offers the PMSM algorithms and uses the firmware running on the board; `--flash` builds and programs it first through the CLI. For that, `tcl_scripts/vitis_headless.tcl` and `vitis_incremental.tcl` are taken from develop.
- Options: `--algorithm {pmsm_ddpg,pmsm_td3}`, `--plant {swmodel,real}`, `--mode {short,sweep}`, `--rounds N` (short: batches), `--passes N` (sweep: full passes over the speeds; failed episodes are repeated and do not count), `--sweep-speeds` (DUT speeds, default -900..900 rpm in steps of 100), `--checkpoint PATH`, `--evaluate-only`, `--actor-csv DIR`, `--force`, `--gradient-steps` (per training call; default 3000 in short mode as on jax, 1000 in sweep mode; never more than the number of transitions in the replay buffer), `--replay-size` (default 6 million transitions), `--noise-sigma` (default 0.1 on the model and 0.03 on the real plant, for DDPG and TD3; jax uses 0.3 for TD3), `--overcurrent-penalty` (default -30), `--max-failed-episodes` (trips in a row; default 0 = no limit), `--seed`.
- One continuous 10 kHz recording per run, kept afterwards (channels cannot change while logging; about 1.7 MB/s, about 6 GB per hour).
- Common episode procedure: upload weights -> set noise -> set `m1_n_ref` -> wait until the speed has settled -> `PMSM-Run` -> read the recording until done or terminated -> build transitions.
- Short mode: speed uniform in [-500, 500] rpm per episode, drawn on the host. Up to 30 episodes per batch, then train and upload. A trip ends the batch early; training runs on what was collected.
- Sweep mode: DUT speeds [-900, -800, ..., 900] rpm in a new random order every pass, one speed per episode. Standstill and both directions are trained in every pass: an actor trained on 0..900 rpm in order chattered at 0 rpm and failed at negative speeds, and the DUT turns against the prime mover. Train and upload after every episode, failed or not. The number of gradient steps is limited to the transitions collected so far: with 10,000 steps on the few dozen transitions of the first tripped episodes the critic diverged in a test with the firmware actor and model in the loop. Default 1000 gradient steps per episode: 10,000 made the second pass unstable. The actor is evaluated after every pass (and before the first when starting from a checkpoint); a pass that did not improve the evaluation is undone and the run ends on the best actor. On the real plant `m1_n_ref` is ramped in 50 rpm steps. After a trip the same speed is repeated with new references, without a retry limit unless `--max-failed-episodes` is given.
- After a trip (platform is idle): train, upload, then re-arm: Enable System, M1/M2 enable buttons (they toggle, so only if the status bit is off; not needed in the model), Enable Control, set speed, wait, start.
- All recorded transitions are used. The replay buffer becomes a preallocated array instead of a deque; an episode is validated per episode (contiguous sample index and ISR counter inside the episode) instead of per fixed 3000-sample batch.
- Reward as on jax: -(|e_d| + |e_q|) / 8 A from the next observation, plus the penalty on the terminal transition.
- Start policy: random weights on either plant, or `--checkpoint` with the run directory of a swmodel run of the same algorithm (actor, critics and the newest 500,000 replay transitions; an actor alone is refused because an untrained critic would degrade it, and without the replay transitions the first updates of a continued run fit the first new episode alone). `--evaluate-only` applies a checkpoint, or an external actor from layer CSVs (`--actor-csv`), without training. With `--plant real` a checkpoint is refused unless its run finished the evaluation without a trip and with the voltage limiter active in at most 20 % of the ISRs of every episode (`--force` overrides). Every run ends with a greedy evaluation written to `evaluation.json` (short mode: the 22 table setpoints at 500 rpm; sweep mode: one table episode per speed); it lists trips, mean absolute error, limiter fraction and action sign-flip rate per episode.
- At the end of a run, also after an error, the host sets `m1_n_ref` back to 0 and stops the platform.

Verification
- Unit tests: ported actor/swmodel tests and new sequencer tests (reference timing, overcurrent and phase-current sum trip, tristate request and release order, start conditions) with Ceedling; learner tests with pytest; CLI tests with cargo.
- `ultrazohm_cli channel-mapping --repo .` accepts the extended header.
- Bench, in this order: (1) FOC regression in mode m12 with the 40-channel tools; (2) deliberate assert with the supply off, gates checked with the ILA; (3) swmodel short and sweep training from scratch, evaluation report; (4) real plant with the trip level lowered (e.g. 0.5 A) to test the trip and the re-arm sequence; (5) real plant at low speed with a swmodel checkpoint; (6) real plant from scratch.
