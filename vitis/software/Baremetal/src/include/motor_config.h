#pragma once
/******************************************************************************
 * Motor / machine configuration
 *
 * Select the active machine by changing MOTOR_CONFIG_SELECT below.
 * To support a new machine, define a new MOTOR_CONFIG_<NAME> constant and
 * add a corresponding #if block with all required parameters.
 *
 * Parameters collected here are those that differ between machines:
 *   - Electrical nameplate (Rs, Rr, Lm, leakage inductances, pole pairs)
 *   - Mechanical (inertia J)
 *   - Rated operating point (Psi_rated, control current limit)
 *   - Protection and safe-operating-region limits
 *   - Control tuning (Speed PI gains, resonant gain scale, KF noise defaults)
 *   - U/f open-loop parameters (V/f ratio, boost, frequency limits)
 *
 * ALL electrical parameters are STAR-EQUIVALENT (per-phase, referred to neutral).
 * The firmware drives line-to-neutral voltages and measures line currents; the
 * Clarke/Park transforms and the observer operate in the star-equivalent domain.
 *
 *   Star-connected motor  — use nameplate values directly.
 *   Delta-connected motor — convert: R_star = R_delta / 3,  L_star = L_delta / 3.
 *
 *   If you use identify_motor_params.py to extract Rs/Lm/Rr from JavaScope logs
 *   the result is already star-equivalent regardless of motor connection.
 *
 *   Psi_rated (rotor flux at rated operating point):
 *     Psi_rated ≈ V_rated_line_to_line / (sqrt(3) * 2*pi * f_rated)
 *   This formula is the same for both star and delta motor connections because
 *   the inverter always presents line-to-neutral voltage to the star-equivalent model.
 *
 * Hardware-specific settings (PWM frequency, encoder resolution, deadtime,
 * IP instance counts) remain in uz_global_configuration.h.
 ******************************************************************************/

/* Inverter-temperature indication on the front-panel user LED. */
#define INVERTER_TEMPERATURE_USER_LED_ON_DEG_C       70.0f
#define INVERTER_TEMPERATURE_USER_LED_BLINK_DEG_C   100.0f
#define INVERTER_TEMPERATURE_USER_LED_BLINK_HALF_PERIOD_MS 500U

/* ===== Available configurations ===== */
#define MOTOR_CONFIG_LINDNER_3KW        1
#define MOTOR_CONFIG_SIEMENS_1LA7073    2   /* Siemens 1LA7073-4AB10-Z, 0.37 kW, delta 230V / star 400V */
#define MOTOR_CONFIG_SIEMENS_1C4164B    3

/* MOTOR_CONFIG_SELECT is defined by testbenchsetup.h. */
#ifndef MOTOR_CONFIG_SELECT
#error "Select a motor in testbenchsetup.h before including motor_config.h"
#endif

/* VA hardware protection limits are board-specific and independent of the IM under test. */

/* ============================================================
 * Lindner 3 kW IM — Wolfspeed adapter board testbed
 * ============================================================ */
#if (MOTOR_CONFIG_SELECT == MOTOR_CONFIG_LINDNER_3KW)

/* Electrical nameplate */
#define MOTOR_Rs_Ohm              2.1f
#define MOTOR_Rr_Ohm              2.4f
#define MOTOR_Lm_H                0.350f        /* magnetizing inductance */
#define MOTOR_Lsigma_s_H          8.5e-3f       /* stator leakage inductance */
#define MOTOR_Lsigma_r_H          8.5e-3f       /* rotor leakage — assumed equal to stator leakage */
#define MOTOR_PolePairs           1.0f

/* Mechanical */
#define MOTOR_J_kgm2              0.01f         /* rotor inertia [kg·m²] */

/* Rated operating point */
#define MOTOR_Psi_rated_Vs                0.85f   /* rated rotor flux magnitude [Vs] */
#define MOTOR_Control_current_max_A      10.0f   /* soft limit used by IM control and speed-loop output saturation */

/* Protection limits — hardware-level fault thresholds */
#define vdc_max_v                          700.0f
#define vdc_min_v                          40.0f
#define MOTOR_Protection_phase_max_A       20.0f   /* hard trip threshold checked against measured phase currents */
#define MOTOR_Speed_max_rpm               3300.0f

/* Safe operating region */
#define MOTOR_SOR_speed_upper_rpm          MOTOR_Speed_max_rpm
#define MOTOR_SOR_speed_lower_rpm         (-MOTOR_Speed_max_rpm)
#define MOTOR_SOR_i_d_upper_A             MOTOR_Control_current_max_A
#define MOTOR_SOR_i_d_lower_A             (-MOTOR_Control_current_max_A)
#define MOTOR_SOR_i_q_upper_A             MOTOR_Control_current_max_A
#define MOTOR_SOR_i_q_lower_A             (-MOTOR_Control_current_max_A)
#define MOTOR_SOR_i_abc_upper_A           MOTOR_Protection_phase_max_A
#define MOTOR_SOR_i_abc_lower_A           (-MOTOR_Protection_phase_max_A)
#define MOTOR_SOR_v_dc_upper_V            vdc_max_v
#define MOTOR_SOR_v_dc_lower_V            vdc_min_v
#define MOTOR_SOR_i_dc_upper_A            MOTOR_Protection_phase_max_A
#define MOTOR_SOR_i_dc_lower_A            (-MOTOR_Protection_phase_max_A)

/* Current PI gains — scaling factors applied on top of the symmetric-optimum base:
 *   kp_base = sigma_ls / (2*Ts),  ki_base = Rs / (2*Ts)
 * Reduce these factors if current overshoots; increase for faster response. */
#define MOTOR_Current_Kp_scale    0.1f
#define MOTOR_Current_Ki_scale    0.2f

/* Speed PI gains — re-tune for your load inertia and bandwidth requirement */
#define MOTOR_Speed_Kp            0.005f
#define MOTOR_Speed_Ki            0.05f

/* Resonant (6th harmonic) controller gain as a fraction of the current PI kp */
#define MOTOR_Resonant_gain_scale 0.3f

/* Default Kalman filter noise matrices (overridable at runtime via JavaScope SF9/SF7/SF8) */
#define MOTOR_KF_Q_i              1.0e-5f       /* process noise — stator current states */
#define MOTOR_KF_Q_psi            1.0e-7f       /* process noise — rotor flux states */
#define MOTOR_KF_R_i              5.0e-2f       /* measurement noise — stator current */

/* ADC current scaling for IM phase current channels on the Wolfspeed v1.1 board */
#define MOTOR_CURRENT_2_SI            0.0242f
//?#define DC_VOLTAGE_2_SI  								0.003764f

/* U/f open-loop parameters (all voltages in RMS line-to-line, nameplate convention) */
#define MOTOR_UF_ratio_V_per_Hz       8.0f      /* 400 V / 50 Hz — confirm rated voltage on nameplate */
#define MOTOR_UF_boost_voltage_V      5.0f
#define MOTOR_UF_max_voltage_V        400.0f    /* rated RMS L-L — caps voltage at any frequency */
#define MOTOR_UF_max_frequency_Hz     50.0f     /* rated frequency */
#define MOTOR_UF_frequency_ramp_Hz_per_s 5.0f  /* conservative ramp for commissioning */

/* Speed outlier-rejection gate defaults — see speed_ol_filter.h for full documentation. */
#define MOTOR_SPEED_OL_THR_SCALE      0.10f   /* window half-width as fraction of |y_prev| */
#define MOTOR_SPEED_OL_THR_MIN_RPM    100.0f  /* minimum window half-width [RPM] — must be >= 80 */

#endif /* MOTOR_CONFIG_SELECT == MOTOR_CONFIG_LINDNER_3KW */


/* ============================================================
 * Siemens 1LA7073-4AB10-Z  0.37 kW IM
 * Δ/Y: 230 V / 400 V,  50 Hz,  2 pole pairs
 * ============================================================
 *
 * Source: SINAMICS STARTER equivalent-circuit parameters (star-equivalent).
 *   Table 4 / English datasheet:  R1=7.05 Ω, R2=6.23 Ω, Lm=271 mH,
 *                                  L1σ=31.3 mH, L2σ=35.6 mH
 *   These are already star-equivalent values — use directly.
 *   (The German Tab. 15 lists delta-circuit values, which are ×3 larger.)
 *
 * Rated operating point:
 *   Rated line current (Δ at 230 V): 1.82 A (line current = Δ phase current × √3)
 *   Magnetising current I_μ: 1.26 A  (from STARTER table)
 *   Psi_rated = Lm × I_μ = 0.271 × 1.26 ≈ 0.341 Vs
 *     (preferred over voltage formula: large σLs = 62.7 mH causes
 *      significant stator-leakage voltage drop, making V_LL/√3·2πf inaccurate)
 *   id_ref = Psi_rated / Lm ≈ 1.26 A
 *
 * PI gains: run calc_pi_gains.py after setting MOTOR_CONFIG_SELECT = 2.
 * ============================================================ */
#if (MOTOR_CONFIG_SELECT == MOTOR_CONFIG_SIEMENS_1LA7073)

/* Low-voltage bench: 60 V DC link only. Limits U/f to 7 Hz (4.6 V/Hz * 7 Hz + 5 V = 37.2 V_LL,rms,
 * available at 60 V: 60 V / sqrt(2) = 42.4 V_LL,rms) and tightens the DC overvoltage trip.
 * Set to 0 for the full 230 V delta operating range. */
#define MOTOR_1LA7073_LOW_VOLTAGE_BENCH   1

/* Electrical nameplate — all STAR-EQUIVALENT (from STARTER Table 4) */
#define MOTOR_Rs_Ohm              7.05f
#define MOTOR_Rr_Ohm              6.23f
#define MOTOR_Lm_H                0.271f        /* magnetizing inductance */
#define MOTOR_Lsigma_s_H          31.3e-3f      /* stator leakage inductance */
#define MOTOR_Lsigma_r_H          35.6e-3f      /* rotor leakage inductance */
#define MOTOR_PolePairs           2.0f

/* Speed/position encoder at D5_2: 5000 lines (20000 increments). Verified with log
 * Log_2026-12-09_14-19-00: once-per-revolution speed ripple at 1.94 Hz vs. 38933 increments/s. */
#define MOTOR_ENCODER_LINES_PER_MECHANICAL_TURN   5000U

/* Mechanical */
#define MOTOR_J_kgm2              8.12e-4f      /* rotor inertia [kg·m²] (from datasheet) */

/* Rated operating point */
#define MOTOR_Psi_rated_Vs                0.341f  /* = Lm × I_mu = 0.271 × 1.26 A */
#define MOTOR_Control_current_max_A       6.0f    /* soft limit used by IM control and speed-loop output saturation */

/* Protection limits — hardware-level fault thresholds */
#if MOTOR_1LA7073_LOW_VOLTAGE_BENCH
#define vdc_max_v                          80.0f   /* 60 V lab supply */
#else
#define vdc_max_v                          400.0f
#endif
#define vdc_min_v                          40.0f
#define MOTOR_Protection_phase_max_A       6.0f    /* hard trip threshold checked against measured phase currents */
#define MOTOR_Speed_max_rpm               1800.0f /* 1.2× synchronous speed (1500 rpm) */

/* Safe operating region */
#define MOTOR_SOR_speed_upper_rpm          MOTOR_Speed_max_rpm
#define MOTOR_SOR_speed_lower_rpm         (-MOTOR_Speed_max_rpm)
#define MOTOR_SOR_i_d_upper_A             MOTOR_Control_current_max_A
#define MOTOR_SOR_i_d_lower_A             (-MOTOR_Control_current_max_A)
#define MOTOR_SOR_i_q_upper_A             MOTOR_Control_current_max_A
#define MOTOR_SOR_i_q_lower_A             (-MOTOR_Control_current_max_A)
#define MOTOR_SOR_i_abc_upper_A           MOTOR_Protection_phase_max_A
#define MOTOR_SOR_i_abc_lower_A           (-MOTOR_Protection_phase_max_A)
#define MOTOR_SOR_v_dc_upper_V            vdc_max_v
#define MOTOR_SOR_v_dc_lower_V            vdc_min_v
#define MOTOR_SOR_i_dc_upper_A            MOTOR_Protection_phase_max_A
#define MOTOR_SOR_i_dc_lower_A            (-MOTOR_Protection_phase_max_A)

/* Current PI gains — run calc_pi_gains.py for best values; conservative start */
#define MOTOR_Current_Kp_scale    0.1f
#define MOTOR_Current_Ki_scale    0.2f

/* Speed PI gains — run calc_pi_gains.py; start very conservatively */
#define MOTOR_Speed_Kp            0.001f
#define MOTOR_Speed_Ki            0.05f

/* Resonant (6th harmonic) controller gain as a fraction of the current PI kp */
#define MOTOR_Resonant_gain_scale 0.3f

/* Default Kalman filter noise matrices (overridable at runtime via JavaScope SF9/SF7/SF8) */
#define MOTOR_KF_Q_i              1.0e-1f       /* process noise — matches the proven current-filter implementation */
#define MOTOR_KF_Q_psi            1.0e-7f       /* process noise — rotor flux states */
#define MOTOR_KF_R_i              5.0e-2f       /* measurement noise — stator current */

/* ADC current scaling for IM phase current channels on the Wolfspeed v2.0 board */
#define MOTOR_CURRENT_2_SI            					0.03993f
#define DC_VOLTAGE_2_SI  								0.003764f

/* U/f open-loop parameters (all voltages in RMS line-to-line, nameplate convention)
 * Motor is delta-connected at 230 V / 50 Hz. */
#define MOTOR_UF_ratio_V_per_Hz       4.6f      /* 230 V / 50 Hz */
#define MOTOR_UF_boost_voltage_V      5.0f
#if MOTOR_1LA7073_LOW_VOLTAGE_BENCH
#define MOTOR_UF_max_voltage_V        37.2f     /* = 4.6 V/Hz * 7 Hz + 5 V boost, fits 60 V DC link */
#define MOTOR_UF_max_frequency_Hz     7.0f      /* frequency setpoint is clamped to this value */
#else
#define MOTOR_UF_max_voltage_V        225.0f    /* rated RMS L-L (delta at 230 V) */
#define MOTOR_UF_max_frequency_Hz     50.0f     /* rated frequency */
#endif
#define MOTOR_UF_frequency_ramp_Hz_per_s 5.0f  /* conservative ramp for commissioning */

/* Speed outlier-rejection gate defaults — see speed_ol_filter.h for full documentation. */
#define MOTOR_SPEED_OL_THR_SCALE      0.10f   /* window half-width as fraction of |y_prev| */
#define MOTOR_SPEED_OL_THR_MIN_RPM    100.0f  /* minimum window half-width [RPM] — must be >= 80 */

#endif /* MOTOR_CONFIG_SELECT == MOTOR_CONFIG_SIEMENS_1LA7073 */

#if (MOTOR_CONFIG_SELECT == MOTOR_CONFIG_SIEMENS_1C4164B)

/* From Calculations */
#define MOTOR_Rs_Ohm              178.5e-3f
#define MOTOR_Rr_Ohm              122.4e-3f
#define MOTOR_Lm_H                52.1e-3f       /* magnetizing inductance */
#define MOTOR_Lsigma_s_H          1.48e-3f      /* stator leakage inductance */
#define MOTOR_Lsigma_r_H          2.23e-3f      /* rotor leakage inductance */
#define MOTOR_PolePairs           2.0f

/* Speed/position encoder at D5_2: 1024 lines (4096 increments), verified with log 2611_2-5hz_uf. */
#define MOTOR_ENCODER_LINES_PER_MECHANICAL_TURN   1024U

/* Mechanical */
#define MOTOR_J_kgm2              0.0990      /* rotor inertia [kg·m²] (from datasheet) */

/* Rated operating point */
#define MOTOR_Psi_rated_Vs                1.0f    /* MOTOR_Lm_H* I_ma/I_D = 13.4A * sqrt(2) = 52.1e-3f* 19A */
#define MOTOR_Control_current_max_A      50.0f //50.0f

/* Protection limits — hardware-level fault thresholds */
#define vdc_max_v                          700.0f
#define vdc_min_v                          50.0f
#define MOTOR_Protection_phase_max_A       50.0f //50.0f   /* hard trip threshold checked against measured phase currents */
#define MOTOR_Speed_max_rpm               1800.0f  /* 1.2× synchronous speed (1500 rpm) */

/* Safe operating region */
#define MOTOR_SOR_speed_upper_rpm          MOTOR_Speed_max_rpm
#define MOTOR_SOR_speed_lower_rpm         (-MOTOR_Speed_max_rpm)
#define MOTOR_SOR_i_d_upper_A             MOTOR_Control_current_max_A
#define MOTOR_SOR_i_d_lower_A             (-MOTOR_Control_current_max_A)
#define MOTOR_SOR_i_q_upper_A             MOTOR_Control_current_max_A
#define MOTOR_SOR_i_q_lower_A             (-MOTOR_Control_current_max_A)
#define MOTOR_SOR_i_abc_upper_A           MOTOR_Protection_phase_max_A
#define MOTOR_SOR_i_abc_lower_A           (-MOTOR_Protection_phase_max_A)
#define MOTOR_SOR_v_dc_upper_V            vdc_max_v
#define MOTOR_SOR_v_dc_lower_V            vdc_min_v
#define MOTOR_SOR_i_dc_upper_A            MOTOR_Protection_phase_max_A
#define MOTOR_SOR_i_dc_lower_A            (-MOTOR_Protection_phase_max_A)

/* Current PI gains — run calc_pi_gains.py for best values; conservative start */
#define MOTOR_Current_Kp_scale    0.1f
#define MOTOR_Current_Ki_scale    0.2f

/* Speed PI gains — run calc_pi_gains.py; start very conservatively */
#define MOTOR_Speed_Kp            0.001f
#define MOTOR_Speed_Ki            0.05f

/* Resonant (6th harmonic) controller gain as a fraction of the current PI kp */
#define MOTOR_Resonant_gain_scale 0.3f

/* Default Kalman filter noise matrices (overridable at runtime via JavaScope SF9/SF7/SF8) */
#define MOTOR_KF_Q_i              1.0e-5f       /* process noise — stator current states */
#define MOTOR_KF_Q_psi            1.0e-7f       /* process noise — rotor flux states */
#define MOTOR_KF_R_i              5.0e-2f       /* measurement noise — stator current */

/* ADC current scaling for IM phase current channels on the Wolfspeed v2.0 board */
#define MOTOR_CURRENT_2_SI            					0.03993f
#define DC_VOLTAGE_2_SI  								0.003764f

/* U/f open-loop parameters (all voltages in RMS line-to-line, nameplate convention)
 * Motor is delta-connected at 230 V / 50 Hz. */
#define MOTOR_UF_ratio_V_per_Hz       8.0f      /* 400 V / 50 Hz */
#define MOTOR_UF_boost_voltage_V      1.0f
#define MOTOR_UF_max_voltage_V        399.0f    /* rated RMS L-L (star at 400 V, phase Voltage 230V) */
#define MOTOR_UF_max_frequency_Hz     50.0f     /* rated frequency */
#define MOTOR_UF_frequency_ramp_Hz_per_s 1.0f  /* commissioning ramp */


#endif /* MOTOR_CONFIG_SELECT == MOTOR_CONFIG_SIEMENS_1C4164B */

#if (MOTOR_CONFIG_SELECT != MOTOR_CONFIG_LINDNER_3KW) && \
    (MOTOR_CONFIG_SELECT != MOTOR_CONFIG_SIEMENS_1LA7073) && \
    (MOTOR_CONFIG_SELECT != MOTOR_CONFIG_SIEMENS_1C4164B)
#error "Unknown MOTOR_CONFIG_SELECT in motor_config.h"
#endif

/* Testbench defaults shared by all available motor configurations. */

#define MOTOR_CURRENT_OFFSET_SAMPLE_COUNT             	1000U
/** Number of raw DC-link voltage samples used by the moving-average filter. */
#define MOTOR_V_DC_MOVING_AVERAGE_LENGTH               10U
/** Maximum accepted standard deviation of each current channel during offset calibration. */
#define MOTOR_CURRENT_OFFSET_MAX_STDDEV_A              	0.05f
/** Encoder lines per mechanical turn, set per machine above; used by d5_adapter_init.c. */
#ifndef MOTOR_ENCODER_LINES_PER_MECHANICAL_TURN
#define MOTOR_ENCODER_LINES_PER_MECHANICAL_TURN        	1024U
#endif
/** Quadrature increments per mechanical turn: lines x 4 edges. */
#define MOTOR_ENCODER_INCREMENTS_PER_MECHANICAL_TURN  	(4U * MOTOR_ENCODER_LINES_PER_MECHANICAL_TURN)
/** Position-to-speed PLL running in parallel to the encoder IP speed (uz_pos_to_speed_pll).
 *  kp = 2*d*2*pi*fn, ki = (2*pi*fn)^2. Default from docs (pos_to_speed_pll.rst): d = 1, fn = 50 Hz
 *  -> kp = 628.3185, ki = 98696. */
#define MOTOR_Speed_PLL_natural_frequency_Hz           	50.0f
#define MOTOR_Speed_PLL_damping                        	1.0f
#define MOTOR_Speed_controller_torque_max_Nm          	8.0f
#define MOTOR_Minimum_observer_flux_Vs                 	0.02f
#define MOTOR_Maximum_slip_frequency_Hz                	20.0f
#define MOTOR_Maximum_flux_angle_step_rad              	0.25f
#define MOTOR_Maximum_phase_current_sum_A              	1.0f
#define MOTOR_Enable_voltage_vector_limiting           	true
#define MOTOR_Resonant_harmonic_order                  	6.0f
#define MOTOR_Resonant_antiwindup_gain                 	10.0f
#define MOTOR_Resonant_voltage_limit_V                 	100.0f
#define MOTOR_Setpoint_filter_i_dq_cutoff_Hz           	0.0f
#define MOTOR_Setpoint_filter_speed_cutoff_Hz          	0.0f
#define MOTOR_Speed_actual_filter_cutoff_Hz            	0.0f
#define MOTOR_Default_duty_cycle                       	0.5f
#define MOTOR_Default_i_d_reference_A                  	(MOTOR_Psi_rated_Vs / MOTOR_Lm_H)
#define MOTOR_Default_i_q_reference_A                  	0.0f
#define MOTOR_Default_u_f_frequency_Hz                 	0.0f
