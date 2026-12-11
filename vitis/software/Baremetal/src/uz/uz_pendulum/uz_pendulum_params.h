/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_PENDULUM_PARAMS_H
#define UZ_PENDULUM_PARAMS_H

/* Mirror of applications/pendulum/pendulum_params.json (feature/pendulum26).
 * applications/pendulum/tests/test_params_sync.py checks every define tagged "json:" against the JSON file.
 * Change both files together. Defines without a tag are firmware-only settings. */

/* mechanics */
#define UZ_PENDULUM_PULLEY_DIAMETER_M 0.02483f   /* json: mechanics.pulley_diameter_m */
#define UZ_PENDULUM_FEED_M_PER_REV 0.078f        /* json: mechanics.feed_m_per_rev */
#define UZ_PENDULUM_STROKE_M 0.85f               /* json: mechanics.stroke_m */

/* motor */
#define UZ_PENDULUM_POLE_PAIRS 3.0f              /* json: motor.pole_pairs */
#define UZ_PENDULUM_R_OHM 0.543f                 /* json: motor.R_ohm */
#define UZ_PENDULUM_LD_H 0.00113f                /* json: motor.Ld_H */
#define UZ_PENDULUM_LQ_H 0.00142f                /* json: motor.Lq_H */
#define UZ_PENDULUM_PSI_PM_VS 0.0169f            /* json: motor.psi_pm_Vs */
#define UZ_PENDULUM_J_KGM2 1.48e-5f              /* json: motor.J_kgm2 */
#define UZ_PENDULUM_KT_NM_PER_A 0.076f           /* json: motor.kt_Nm_per_A */
#define UZ_PENDULUM_MOTOR_ENCODER_LINES 256.0f   /* json: motor.encoder_lines */

/* encoders (D4 rev04) */
#define UZ_PENDULUM_CART_COUNTS_PER_PERIOD 2000.0f /* json: encoders.cart_counts_per_period */
#define UZ_PENDULUM_CART_PERIOD_M 0.005f           /* json: encoders.cart_period_m */
#define UZ_PENDULUM_PENDULUM_COUNTS_PER_REV 20000.0f /* json: encoders.pendulum_counts_per_rev */
#define UZ_PENDULUM_MOTOR_COUNTS_PER_REV (4.0f * UZ_PENDULUM_MOTOR_ENCODER_LINES)

/* timing */
#define UZ_PENDULUM_ISR_HZ 10000.0f              /* json: timing.isr_hz */
#define UZ_PENDULUM_AGENT_HZ 100.0f              /* json: timing.agent_hz */
#define UZ_PENDULUM_ISR_PER_AGENT_STEP 100U      /* json: timing.isr_per_agent_step */

/* limits */
#define UZ_PENDULUM_X_SOFT_M 0.35f               /* json: limits.x_soft_m */
#define UZ_PENDULUM_X_HARD_M 0.43f               /* json: limits.x_hard_m */
#define UZ_PENDULUM_THETA_DOT_MAX 20.0f          /* json: limits.theta_dot_max_rad_s */
#define UZ_PENDULUM_X_DOT_MAX 1.5f               /* json: limits.x_dot_max_m_s */
#define UZ_PENDULUM_BRAKE_DECEL 15.0f            /* json: limits.brake_decel_m_s2 */
#define UZ_PENDULUM_IQ_RL_MAX_A 6.0f             /* json: limits.iq_rl_max_A */
#define UZ_PENDULUM_IQ_RL_LIMIT_A 8.0f           /* upper bound of PD-Iq-Max (trip at 10 A) */
#define UZ_PENDULUM_IQ_CATCH_MAX_A 4.0f          /* json: limits.iq_catch_max_A */
#define UZ_PENDULUM_HOME_CURRENT_A 1.0f          /* json: limits.home_current_A */
#define UZ_PENDULUM_PHASE_CURRENT_TRIP_A 10.0f   /* json: limits.phase_current_trip_A */
#define UZ_PENDULUM_DC_LINK_TRIP_V 60.0f         /* json: limits.dc_link_trip_V */

/* episode */
#define UZ_PENDULUM_EPISODE_STEPS 800U           /* json: episode.steps */

/* observation */
#define UZ_PENDULUM_OBS_DIM 6U
#define UZ_PENDULUM_X_SCALE_M 0.35f              /* json: observation.x_scale_m */
#define UZ_PENDULUM_X_DOT_SCALE 3.0f             /* json: observation.x_dot_scale_m_per_s */
#define UZ_PENDULUM_THETA_DOT_SCALE 15.0f        /* json: observation.theta_dot_scale_rad_s */

/* network (6-64-64-1) */
#define UZ_PENDULUM_ACTOR_IN 6U                  /* json: network.actor_layers[0] */
#define UZ_PENDULUM_ACTOR_HIDDEN 64U             /* json: network.actor_layers[1] */
#define UZ_PENDULUM_ACTOR_OUT 1U                 /* json: network.actor_layers[3] */

/* exploration */
#define UZ_PENDULUM_EXPLORE_GAUSSIAN 0U          /* json: exploration.modes.gaussian */
#define UZ_PENDULUM_EXPLORE_SONG_FIRST 4U        /* json: exploration.modes.song_baked_first */
#define UZ_PENDULUM_EXPLORE_SONG_LOADED 1000U    /* json: exploration.modes.song_loaded */

/* block transfer */
#define UZ_PENDULUM_BLOCK_TARGET_ACTOR 4U        /* json: block_transfer.actor_target */

/* ---- firmware-only settings ---- */

/* Sign conventions (contract: +x right, positive iq_cart accelerates the cart to +x, theta=0 upright).
 * Set during bring-up (applications/pendulum/BRINGUP.md, steps 2/3). */
#define UZ_PENDULUM_CART_ENCODER_DIR 1.0f        /* +1: increasing D4 ch2 count = +x */
#define UZ_PENDULUM_MOTOR_DIR 1.0f               /* +1: positive motor rotation (encoder ch1 counting) = +x, and iq_motor = DIR * iq_cart */
#define UZ_PENDULUM_THETA_DIR 1.0f               /* +1: increasing D4 ch3 count = increasing theta */
#define UZ_PENDULUM_MOTOR_ELEC_DIR 1.0f          /* +1: increasing D4 ch1 count = positive electrical rotation (positive iq_motor) */

/* Electrical encoder offset of the motor in the index frame [rad] (result of PD-Mode 1). NAN = unknown:
 * the firmware aligns the rotor (d-axis current at theta_el = 0) before the first powered mode. */
#define UZ_PENDULUM_THETA_OFFSET_INDEX_RAD (NAN)
#define UZ_PENDULUM_ALIGN_CURRENT_A 2.0f
#define UZ_PENDULUM_ALIGN_TIME_S 1.0f

/* Encoder counter glitch thresholds (counts per ISR that are physically impossible) */
#define UZ_PENDULUM_MOTOR_GLITCH_COUNTS 100U     /* 1024 counts/rev: 100 counts/0.1 ms = 58600 rpm */
#define UZ_PENDULUM_CART_GLITCH_COUNTS 600U      /* 2.5 um/count: 600 counts/0.1 ms = 15 m/s */
#define UZ_PENDULUM_PENDULUM_GLITCH_COUNTS 300U  /* 3.14e-4 rad/count: 300 counts/0.1 ms = 940 rad/s */
#define UZ_PENDULUM_MOTOR_SPEED_WINDOW 50U       /* 5 ms window for the motor speed (1 count = 11.7 rpm) */
#define UZ_PENDULUM_MOTOR_SPEED_LP_HZ 100.0f

/* Estimation */
#define UZ_PENDULUM_SPEED_WINDOW 10U             /* finite-difference window in ISRs (1 ms) */
#define UZ_PENDULUM_SPEED_LP_HZ 200.0f           /* first-order low pass after the difference (old branches: 200 Hz) */
#define UZ_PENDULUM_PLAUSIBILITY_M 0.02f         /* |x - x_motor| above this with power on -> stop */

/* Catch controller (non-RL): x [m] -P-> v_ref [m/s] -PI-> iq_cart [A], plus pendulum damping */
#define UZ_PENDULUM_CATCH_KP_POS 4.0f            /* (m/s)/m, default of send field PD-Kp-Pos (given in rpm/m on the GUI) */
#define UZ_PENDULUM_CATCH_V_MAX 0.4f             /* m/s speed reference limit */
#define UZ_PENDULUM_CATCH_KP_V 8.0f              /* A/(m/s) */
#define UZ_PENDULUM_CATCH_KI_V 40.0f             /* A/m */
#define UZ_PENDULUM_CATCH_K_ANGLE 0.3f           /* m/s per unit sin(theta), default of PD-K-Angle (rpm on the GUI) */

/* Speed mode (bring-up): motor speed PI, rpm -> iq (uz_SpeedControl gains 0.0207 / 0.207 Nm/(rad/s) divided by kt) */
#define UZ_PENDULUM_SPEED_KP (0.0207f / UZ_PENDULUM_KT_NM_PER_A) /* A per rad/s */
#define UZ_PENDULUM_SPEED_KI (0.207f / UZ_PENDULUM_KT_NM_PER_A)  /* A per rad */
#define UZ_PENDULUM_SPEED_RPM_MAX 1500.0f

/* Auto-home */
#define UZ_PENDULUM_HOME_SPEED 0.05f             /* m/s target speed towards -x */
#define UZ_PENDULUM_HOME_STALL_SPEED 0.005f      /* below this ... */
#define UZ_PENDULUM_HOME_STALL_TIME_S 0.3f       /* ... for this long while pushing = end stop */
#define UZ_PENDULUM_HOME_TIMEOUT_S 30.0f

/* Settle criteria before an episode (contract section 5) */
#define UZ_PENDULUM_SETTLE_X_M 0.005f
#define UZ_PENDULUM_SETTLE_X_DOT 0.005f
#define UZ_PENDULUM_SETTLE_THETA 0.03f
#define UZ_PENDULUM_SETTLE_THETA_DOT 0.05f
#define UZ_PENDULUM_SETTLE_TIME_S 0.5f
#define UZ_PENDULUM_RESET_TIMEOUT_S 60.0f        /* RESET/SETTLE longer than this -> abort (pendulum does not calm down) */

#endif // UZ_PENDULUM_PARAMS_H
