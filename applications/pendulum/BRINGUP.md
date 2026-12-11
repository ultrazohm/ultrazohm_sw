# Pendulum bench: bring-up (feature/pendulum26)

Firmware: `vitis/software/Baremetal/src/uz/uz_pendulum/` (hardware-independent logic, unit tested),
`src/sw/pendulum_app.c` (ADC, encoders, FOC, offset identification), interface in `CONTRACT.md`.
Host helper: `applications/pendulum/bringup.py` (every step below has a command; `--fake` runs it against the
simulated firmware). The DataViewer shows the 40 contract channels by default (`JSO_pd_*`).

## 0. Hardware and build

| Slot | Card | Use |
|---|---|---|
| A1 | LTC2311 (analog_ltc2311_16) | phase currents, phase voltages, DC link of the D1 inverter |
| D1 | uz_d_inverter_adapter | 3-phase inverter, Heidrive HMD06 (3 pole pairs), PWM 10 kHz, dead time 1 us |
| D4 | uz_d_incremental_encoder rev04 | ch1 motor (256 lines), ch2 cart (Festo EGC-M1, 500 lines / 5 mm), ch3 pendulum (Kuebler 5000 lines) |

Wizard configuration: `project_wizard/user_configurations/pendulum26.pw.json`
(`applications/pendulum/hardware/pendulum_wizard.py config|tcl|software`). Encoder driver settings that the
firmware relies on (they must appear in the generated `hw_init/d4_adapter_init.c`):

| channel | line_number_per_turn_mech | drive_pole_pair | why |
|---|---|---|---|
| d4_1 motor | 256 | **1** | the IP core only provides `theta_el` if lines % pole pairs == 0 (256 % 3 != 0 would assert); the firmware computes the electrical angle (x3) itself |
| d4_2 cart | 500 | 1 | counter modulo 2000 = one 5 mm period |
| d4_3 pendulum | 5000 | 1 | counter modulo 20000 = one revolution |

### A1 channel mapping (as Branch_iemdc_d1)

The wizard names the eight LTC2311 channels `adc_ltc2311_a1_ch0..7` = card inputs ADC_A1..A4, ADC_B5..B8
(`data[0] = ADC_A1 ... data[4] = ADC_B5` in the iemdc `adc.c`). Conversion raw/65536 x 10 (wizard) then:

| quantity | card input | wizard channel | scale |
|---|---|---|---|
| I_U | ADC_A4 | ch3 | x12.5 A |
| I_V | ADC_A3 | ch2 | x12.5 A |
| I_W | ADC_A2 | ch1 | x12.5 A |
| I_DC | ADC_B5 | ch4 | x12.5 A |
| U_U / U_V / U_W | ADC_B8 / B7 / B6 | ch7 / ch6 / ch5 | x12 V (not used by the control) |
| U_DC | ADC_A1 | ch0 | x12 V |

Phase-current offsets are averaged over the first 0.5 s in idle state (power stage off): `JSO_pd_calibrated`
becomes 1. No powered mode runs before that, and none while U_DC < 10 V.

## 1. Safety first

* Power stage: PWM_EN of the inverter and the gate outputs are only enabled in **control state** while a mode
  drives the motor; otherwise tristate. An assertion tristates the PWM and drops PWM_EN.
* Trips (`ultrazohm_state_machine_set_stop`): |I_phase| > 10 A, U_DC > 60 V, inverter FAULT/OC (active low),
  |x| > 0.43 m (not during auto-home), |x - x_motor| > 20 mm (belt slip / wrong encoder sign or scale).
* RL episodes: |x| > 0.35 m or |theta_dot| > 20 rad/s terminate (iq = 0 for one agent step, then catch).
* Keep a hand on the external stop. Start every powered step with the cart in the middle.
* Stop (GUI) aborts episodes; the platform returns to idle.

## 2. Check the cart encoders (power off) — PD-Mode 2

`bringup.py check-cart` or: PD-Mode = 2, move the cart by hand from end to end.

* `JSO_pd_x` (linear encoder) and `JSO_pd_x_motor` (motor encoder, 78 mm/rev) must agree within a few mm over the
  whole stroke. Moving the cart **to the right** must increase both.
  * `x` decreases -> `UZ_PENDULUM_CART_ENCODER_DIR -1.0f` in `uz_pendulum_params.h`.
  * `x_motor` decreases -> `UZ_PENDULUM_MOTOR_DIR -1.0f`.
  * The two differ by a constant factor -> check the feed (78 mm/rev) and the D4 line counts.
* `JSO_pd_glitches` must stay 0 (impossible counter jumps). Bit 1 of `JSO_pd_index_flags` shows the cart index.

## 3. Check the pendulum encoder (power off) — PD-Mode 3

`bringup.py check-pendulum` or: PD-Mode = 3.

* At power-up the pendulum is taken as hanging (theta = pi). Let it hang still and press **My_Button_2**
  (`zero_theta`) to re-zero.
* Turn the pendulum by hand so that the bob moves **to the right** (+x): theta must go from pi towards pi/2
  (sin theta > 0). Otherwise `UZ_PENDULUM_THETA_DIR -1.0f`. Upright reads 0, wrap at +-pi.
* `bringup.py sysid-pendulum`: free swing of the hanging pendulum -> damping and inertia for `pendulum_params.json`.

## 4. Zero the cart — My_Button_1 (or auto-home, step 7)

Place the cart exactly at the middle mark, PD-Mode 0/2/3, press **My_Button_1** (`zero_x`): x = x_motor = 0.
`bringup.py zero --x --theta` does both zeros. Without zeroing, x = 0 is the power-up position.

## 5. Electrical encoder offset — PD-Mode 1 (motor uncoupled, on the bench)

`bringup.py offset`. Sequence (`JSO_pd_offset_id_state`): 1 align (2 A on the d axis at theta_el = 0, 1 s) ->
2 spin with 1.5 A until the motor index is found -> 3 flux-based estimation with `uz_encoder_offset_estimation`
(2 A, target 300 rad/s electrical = 955 rpm; progress in `JSO_pd_offset_id_progress`) -> 4 done (5 failed).
The result is published in `JSO_pd_theta_offset` (index frame) only when finished.

* Keep the result: send field **PD-Offset** after every boot, or set `UZ_PENDULUM_THETA_OFFSET_INDEX_RAD` in
  `uz_pendulum_params.h`. It refers to the motor index and is applied as soon as the index has been passed.
* Without a known offset, every powered mode first aligns the rotor (d-axis current at theta_el = 0 for 1 s,
  the cart may move up to ~13 mm) and uses that offset.
* If the motor does not turn in state 2 or runs away: `UZ_PENDULUM_MOTOR_ELEC_DIR -1.0f` (count direction vs
  phase sequence).

## 6. Current and speed loop — PD-Mode 4 (belt coupled: the cart moves!)

`bringup.py speed --rpm 100 --duration 1`. PD-n-Ref [rpm] -> PI (Kp 0.0207/kt, Ki 0.207/kt) -> iq (|iq| <= 4 A).
Watch `JSO_pd_n_ref`, `JSO_pd_n_motor`, `JSO_pd_iq` vs `JSO_pd_iq_ref`, `JSO_pd_id` ~ 0. 100 rpm = 0.13 m/s:
one second travels 13 cm. Positive rpm must move the cart to +x if `UZ_PENDULUM_MOTOR_DIR` is right.
Current loop: Kp 3.767 / 4.733 V/A, Ki 1810 V/(A s) (Branch_iemdc_d1, 10 kHz), linear decoupling, SVM 1/sqrt(3).

## 7. Auto-home (optional) — PD-Mode 5

`bringup.py home`. Pushes towards -x at 0.05 m/s with |iq| <= PD-Home-Iq (1 A); when the cart stalls at the left
end stop for 0.3 s, x := -stroke/2 = -0.425 m, then the mode switches to CATCH (readback `JSO_pd_mode` = 6) and
moves to x = 0. 30 s timeout -> IDLE. The hard position limit is inactive while pushing.
Check that the stroke (`mechanics.stroke_m` = 0.85 m) is right before relying on it.

## 8. Non-RL catch — PD-Mode 6

`bringup.py catch`. Cart to PD-x-Ref (default 0, clamped to +-0.35 m) while the hanging pendulum is damped
(stable equilibrium):

    v_ref = sat(Kp_pos (x_ref - x), 0.4 m/s) + K_angle sin(theta)      Kp_pos = PD-Kp-Pos [1/s], K_angle = PD-K-Angle [m/s]
    iq    = sat(8 (v_ref - x_dot) + 40 int(v_ref - x_dot), 4 A)       (cart velocity from the linear encoder)

Sign check: deflect the pendulum by hand: the cart must follow the bob (move towards it) and the swing must decay
faster than without control. If it grows, set PD-K-Angle negative (and fix `UZ_PENDULUM_THETA_DIR`).
Units on this branch are SI (CONTRACT.md lists rpm-based units for PD-Kp-Pos / PD-K-Angle; the firmware uses
(m/s)/m and m/s).

## 9. RL — PD-Mode 7

* Upload the actor: block transfer target 4 (4673 floats, `export.block_payload`) or the send fields
  NN-Target 4 + My_Button_11/12. `JSO_nn_update_expected` = 4673; episodes wait in SETTLE until a complete
  parameter set is present (zero weights at boot).
* `train_uz.py` drives everything (deploy / finetune / scratch). Manually: PD-Mode 7, Enable System + Enable
  Control, then PD-Run = 2 (one evaluation episode), 1 (one training episode with DDPG-Noise / RL-Explore), or
  3 (evaluation episodes back to back until My_Button_10 / PD-Run = 0). PD-Run is only accepted in PD-Mode 7 and
  control state. My_Button_9 repeats the last PD-Run request.
* Sequencer (`JSO_pd_seq`): 1 RESET (catch to x = 0) -> 2 SETTLE (|x| < 5 mm, |x_dot| < 5 mm/s,
  |theta - pi| < 0.03, |theta_dot| < 0.05 for 0.5 s) -> 3 RUN (agent every 100th ISR, `JSO_pd_sample` 1..800,
  iq = a x PD-Iq-Max, default 6 A) -> 4 DONE / 5 TERMINATED (`JSO_pd_term` 1 x limit, 2 theta_dot) -> RESET.
  The first row after RUN has `JSO_pd_sample` = 0 and its x/x_dot/theta/theta_dot are the final state.
* Exploration (training only): RL-Explore 0 Gaussian (xorshift32 + Box-Muller, RL-Seed), 4+n firmware song n,
  1000 song loaded with block target 16; the song advances every ISR and the agent takes every 100th frame,
  noise = DDPG-Noise x song.

## Send fields and buttons

| field | name | | field | name |
|---|---|---|---|---|
| 1 | PD-Mode | | 21-25 | NN-Layer, NN-Type, NN-Index, NN-Value, NN-Target |
| 2 | PD-x-Ref [m] | | 26 | DDPG-Noise |
| 3 | PD-n-Ref [rpm] | | 27 | PD-Run |
| 4 | PD-Iq-Max [A] (<= 8) | | 28 | RL-Seed |
| 5 | PD-Kp-Pos [1/s] | | 29 | PD-Episode-Steps |
| 6 | PD-K-Angle [m/s] | | 30 | RL-Explore |
| 7 | PD-Offset [rad, index frame] | | 32 | RL-Song-Time (unused by the pendulum) |
| 8 | PD-Home-Iq [A] | | | |

Buttons: 1 zero_x, 2 zero_theta, 9 pd_start, 10 pd_abort, 11 nn_begin, 12 nn_finish (3-8 unused).
Additional selectable channels: `JSO_pd_idc`, `JSO_pd_index_flags` (bit0 motor, bit1 cart, bit2 pendulum index,
bit3 offset valid, bit4 x zeroed), `JSO_pd_stop`, `JSO_pd_glitches`, `JSO_pd_offset_id_state`,
`JSO_pd_offset_id_progress`, `JSO_pd_calibrated`, `JSO_pd_home_state`.

## Open hardware questions

* Inverter FAULT_L1 was commented out on the old pendulum branch (spurious?). The firmware checks all FAULT/OC
  bits; if L1 trips without reason, exclude it in `pendulum_app_inverter_fault()`.
* The pendulum encoder index was intermittent on Rosner's bench. The firmware does not need it (angle is zeroed
  hanging) and absorbs the counter reset at the first index.
* Stroke (0.85 m) and the 0.43 m hard limit assume the EGC-70 travel; measure.
* Current sensor polarity/scale of the D1 card: check `JSO_pd_ia/ib/ic` sum ~ 0 and `JSO_pd_iq` follows
  `JSO_pd_iq_ref` in step 6.
