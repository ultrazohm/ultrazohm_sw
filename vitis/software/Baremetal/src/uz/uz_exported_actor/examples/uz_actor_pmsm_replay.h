/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_ACTOR_PMSM_REPLAY_H
#define UZ_ACTOR_PMSM_REPLAY_H

#include "../../uz_global_configuration.h"
#include "pmsm_ddpg/pmsm_ddpg_config.h"
#include <stdbool.h>
#include <stdint.h>

/* Episode sequencer for the PMSM current-control actor (pmsm_ddpg_config).
 *
 * One start command runs exactly one episode against either the software model
 * (uz_pmsm_swmodel) or the real DUT. The sequencer is pure logic: the ISR passes the
 * measurements in and applies the returned command, PWM release and stop request. The
 * DUT is only released while an episode runs; in every other state it is tristated.
 *
 * Step j of an episode with N steps (same timing on both plants):
 *   j = 0        observe, compute command 0, DUT still tristated (model not advanced)
 *   0 < j < N-1  DUT released: command j-1 is applied during this interval, command j computed
 *   j = N-1      observe only, DUT tristated again (last logged sample)
 * The command of step j is written to the PWM in ISR j and switches in interval j+1, so the
 * PWM update is the actor's one-step delay and the block is never released with duty cycle 0.
 *
 * The episode layout below is shared with the host trainer (applications/pt1/pmsm_learner.py). */

#define UZ_ACTOR_PMSM_OBSERVATIONS 9U            /**< Inputs of the actor network */
#define UZ_ACTOR_PMSM_STEPS_PER_EPISODE 100U     /**< Control steps of a short episode */
#define UZ_ACTOR_PMSM_SETPOINT_STEPS 50U         /**< Short episode: control steps per reference */
#define UZ_ACTOR_PMSM_SWEEP_REFERENCES 100U      /**< Sweep episode: references per speed */
#define UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS 1000U /**< Sweep episode: 0.1 s per reference at 10 kHz */
#define UZ_ACTOR_PMSM_SWEEP_STEPS (UZ_ACTOR_PMSM_SWEEP_REFERENCES * UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS)
#define UZ_ACTOR_PMSM_MELODY_NOTES 102U          /**< Notes and rests of the exploration melody */
#define UZ_ACTOR_PMSM_MELODY_EIGHTHS 256U        /**< Length of the melody: 32 bars of eight eighth notes */
#define UZ_ACTOR_PMSM_MELODY_EIGHTH_STEPS 2000U  /**< Control steps of an eighth note: 0.2 s at 10 kHz, 150 quarter notes per minute */
#define UZ_ACTOR_PMSM_MELODY_PAUSE_STEPS 300U    /**< Silent end of every note, separates repeated notes */
#define UZ_ACTOR_PMSM_MELODY_STEPS (UZ_ACTOR_PMSM_MELODY_EIGHTHS * UZ_ACTOR_PMSM_MELODY_EIGHTH_STEPS) /**< Warm-up episode: the melody once */
/* Song as exploration signal: an episode of run mode 5 has a length set by the host, and the song goes on
 * where the previous episode ended. */
#define UZ_ACTOR_PMSM_SONG_EPISODE_DEFAULT_S 30.0f /**< Length of a song episode after boot */
#define UZ_ACTOR_PMSM_SONG_EPISODE_MIN_S 1.0f      /**< Shortest song episode */
#define UZ_ACTOR_PMSM_SONG_EPISODE_MAX_S 600.0f    /**< Longest song episode */
#define UZ_ACTOR_PMSM_EVALUATION_SETPOINTS 22U   /**< Entries of the evaluation setpoint table */

#define UZ_ACTOR_PMSM_REFERENCE_LIMIT_A 2.0f /**< Largest range of the references: uniform in +/- this value on each axis */
/* Any phase current above this value ends the episode and stops the platform
 * (software model: amplitude of the dq current). Lower it for the bench test of the trip path. */
#ifndef UZ_ACTOR_PMSM_TRIP_CURRENT_A
#define UZ_ACTOR_PMSM_TRIP_CURRENT_A 5.0f
#endif
#define UZ_ACTOR_PMSM_PHASE_SUM_LIMIT_A 1.0f     /**< Real plant: limit of |i_a + i_b + i_c| */
#define UZ_ACTOR_PMSM_PHASE_SUM_SAMPLES 5U       /**< Real plant: consecutive ISRs above the sum limit that trip */
#define UZ_ACTOR_PMSM_SPEED_TOLERANCE_RPM 30.0f  /**< Real plant: allowed speed deviation at the start */
#define UZ_ACTOR_PMSM_START_CURRENT_LIMIT_A 0.5f /**< Real plant: largest phase current at the start */
/* Free shaft (real plant with the prime mover disabled): the torque of the DUT sets the speed. Above the soft
 * limit a q reference that accelerates the shaft further is mirrored, above the limit the episode ends. Both
 * stay below the safe operating region of both machines (3000 rpm, dut.c and prime_mover.c). They are set by the
 * DC link: a braking DUT charges it, and on the 4-machine bench with the same inverter (about 6.5 mF, nothing
 * absorbs the energy) a brake that starts above about 850 rpm reached the DC-link limit. A reference that is drawn
 * above the soft limit is mirrored at once; one that is already applied moves to its mirror image along the
 * inclined sine (uz_inclined_sine_jerk_free), without a step. The transition is short because the DUT accelerates
 * the shaft further during its first half: at 2 A by about 140 rpm (calculated with the inertia of both machines). */
#define UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM 600.0f  /**< Free shaft: speed from which the q reference only brakes */
#define UZ_ACTOR_PMSM_FREE_SHAFT_MIRROR_STEPS 250U      /**< Free shaft: control steps of the transition to the mirrored q reference (0.025 s) */
#define UZ_ACTOR_PMSM_FREE_SHAFT_SPEED_LIMIT_RPM 800.0f /**< Free shaft: speed that ends the episode */
#define UZ_ACTOR_PMSM_MIN_DC_VOLTAGE_V 40.0f     /**< Real plant: no start and no command below this DC-link voltage */
/* A braking DUT feeds the DC link. With the prime mover the energy circulates; on a free shaft it charges the
 * DC link. The limit stays below the safe operating region of both machines (60 V, dut.c and prime_mover.c). */
#define UZ_ACTOR_PMSM_MAX_DC_VOLTAGE_V 51.0f     /**< Real plant: DC-link voltage above which the episode trips */

/* Software model: speed deviation of the bench. The torque of the DUT disturbs the speed loop of
 * the prime mover, so the speed moves by some ten rpm at every reference step. With the deviation
 * n in rpm and the q current iq in A:
 *   dn/dt = GAIN * iq - DAMPING * n - z,   dz/dt = STIFFNESS * n
 * Calculated, not measured: GAIN = 30 / pi * 1.5 * p * Psi_PM / J with the DUT of dut.c, DAMPING = Kp / J and
 * STIFFNESS = Ki / J with the speed controller of prime_mover.c, J = 3.06e-4 kg m^2 of both rotors. Coupling and
 * torque sensor add inertia. A gain of 0 keeps the speed of the model constant. */
#ifndef UZ_ACTOR_PMSM_SPEED_DEVIATION_GAIN_RPM_PER_AS
#define UZ_ACTOR_PMSM_SPEED_DEVIATION_GAIN_RPM_PER_AS 7864.0f
#endif
#define UZ_ACTOR_PMSM_SPEED_DEVIATION_DAMPING_PER_S 196.0f        /**< Proportional action of the speed controller */
#define UZ_ACTOR_PMSM_SPEED_DEVIATION_STIFFNESS_PER_S2 4902.0f    /**< Integral action of the speed controller */

/**
 * @brief Run mode of an episode. The numeric value is written to the send field PMSM-Run.
 */
enum uz_actor_pmsm_replay_mode {
	UZ_PMSM_REPLAY_IDLE = 0,            /**< No episode; as a command it aborts the running episode */
	UZ_PMSM_REPLAY_TRAINING = 1,        /**< Short episode: 100 steps, two random references, exploration noise */
	UZ_PMSM_REPLAY_EVALUATION = 2,      /**< Short episode without noise on two consecutive table setpoints */
	UZ_PMSM_REPLAY_SWEEP_TRAINING = 3,  /**< 100 random references of 0.1 s each, exploration noise */
	UZ_PMSM_REPLAY_SWEEP_EVALUATION = 4, /**< 100 table setpoints (the table repeats) of 0.1 s each without noise */
	UZ_PMSM_REPLAY_SWEEP_WARMUP = 5     /**< As sweep training, but as long as the exploration melody (UZ_ACTOR_PMSM_MELODY_STEPS) or, with a song, as set with uz_actor_pmsm_replay_set_song_episode_time */
};

/**
 * @brief Exploration signal of training episodes. The numeric value is written to the send field RL-Explore.
 */
enum uz_actor_pmsm_replay_exploration {
	UZ_PMSM_REPLAY_EXPLORE_GAUSSIAN = 0,    /**< Independent Gaussian noise on both axes in every step */
	UZ_PMSM_REPLAY_EXPLORE_MELODY_LOW = 1,  /**< Rotating voltage vector that plays Jingle Bells, G2 to A3 */
	UZ_PMSM_REPLAY_EXPLORE_MELODY = 2,      /**< The same one octave higher, G3 to A4 */
	UZ_PMSM_REPLAY_EXPLORE_MELODY_HIGH = 3, /**< The same two octaves higher, G4 to A5 */
	UZ_PMSM_REPLAY_EXPLORE_SONG = 4,        /**< Song of uz_music_song_catalog as voltage vector; RL-Explore is 4 + index of the song */
	UZ_PMSM_REPLAY_EXPLORE_LOADED_SONG = 1000 /**< RL-Explore value for the song that was loaded at runtime, whatever its index is */
};

/**
 * @brief Plant the actor works on. It is selected by the control mode of the ISR.
 */
enum uz_actor_pmsm_replay_plant {
	UZ_PMSM_REPLAY_PLANT_NONE = 0,    /**< No RL control mode is selected */
	UZ_PMSM_REPLAY_PLANT_SWMODEL = 1, /**< uz_pmsm_swmodel with imposed speed and the speed deviation of the bench */
	UZ_PMSM_REPLAY_PLANT_REAL = 2     /**< Real DUT, driven through the inverter */
};

/**
 * @brief State of the sequencer.
 */
enum uz_actor_pmsm_replay_state {
	UZ_PMSM_REPLAY_STATE_IDLE = 0,    /**< No episode since initialization */
	UZ_PMSM_REPLAY_STATE_RUN = 1,     /**< An episode is running */
	UZ_PMSM_REPLAY_STATE_DONE = 2,    /**< The last episode completed, or ended at the speed limit of the free shaft */
	UZ_PMSM_REPLAY_STATE_TRIPPED = 3, /**< Overcurrent, phase-current sum or DC-link overvoltage; the platform stop was requested */
	UZ_PMSM_REPLAY_STATE_ABORTED = 4  /**< Host abort, platform left control state, or DC-link undervoltage */
};

/**
 * @brief Reason why the last start command was not accepted.
 */
enum uz_actor_pmsm_replay_reject {
	UZ_PMSM_REPLAY_REJECT_NONE = 0,        /**< The last start command was accepted */
	UZ_PMSM_REPLAY_REJECT_MODE = 1,        /**< The PMSM-Run value is not a run mode */
	UZ_PMSM_REPLAY_REJECT_BUSY = 2,        /**< An episode is running */
	UZ_PMSM_REPLAY_REJECT_NOT_ENABLED = 3, /**< Platform not in control state, no RL control mode, DUT inverter disabled, or evaluation without prime mover */
	UZ_PMSM_REPLAY_REJECT_PARAMETERS = 4,  /**< Upload active or no complete actor upload yet */
	UZ_PMSM_REPLAY_REJECT_SPEED = 5,       /**< Speed reference not finite, speed not settled, or free shaft above its soft speed limit */
	UZ_PMSM_REPLAY_REJECT_CURRENT = 6,     /**< DUT currents not near zero */
	UZ_PMSM_REPLAY_REJECT_DC_VOLTAGE = 7   /**< DC-link voltage too low */
};

/**
 * @brief Reason why an episode was terminated in an ISR. Logged with the terminal sample.
 */
enum uz_actor_pmsm_replay_termination {
	UZ_PMSM_REPLAY_NOT_TERMINATED = 0, /**< The episode continues or ended normally */
	UZ_PMSM_REPLAY_OVERCURRENT = 1,    /**< A current exceeded UZ_ACTOR_PMSM_TRIP_CURRENT_A */
	UZ_PMSM_REPLAY_PHASE_SUM = 2,      /**< The phase currents did not sum to zero */
	UZ_PMSM_REPLAY_SPEED_LIMIT = 3,    /**< Free shaft above UZ_ACTOR_PMSM_FREE_SHAFT_SPEED_LIMIT_RPM; ends the episode without a platform stop */
	UZ_PMSM_REPLAY_DC_OVERVOLTAGE = 4  /**< Real plant: DC link above UZ_ACTOR_PMSM_MAX_DC_VOLTAGE_V; platform stop like an overcurrent */
};

/**
 * @brief Inputs of one control interval. The measurements are ignored for the software model.
 */
struct uz_actor_pmsm_replay_inputs {
	enum uz_actor_pmsm_replay_plant plant; /**< Plant selected by the control mode */
	bool control_state;                    /**< Platform is in control state */
	bool inverter_enabled;                 /**< Real plant: gate-driver enable of the DUT inverter */
	bool prime_mover_enabled;              /**< Real plant: the prime mover holds the speed; false is a free shaft (training episodes only, start below UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM) */
	float speed_reference_rpm;             /**< Speed the DUT is to have in rpm; mean speed of the software model */
	float current_dq_A[2];                 /**< Measured DUT currents in the dq-frame in A */
	float current_abc_A[3];                /**< Measured DUT phase currents in A */
	float speed_rpm;                       /**< Measured mechanical speed in rpm */
	float dc_voltage_V;                    /**< Measured DC-link voltage in V */
};

/**
 * @brief Outputs of one control interval. They only matter for the real plant.
 */
struct uz_actor_pmsm_replay_outputs {
	bool release_pwm;      /**< DUT PWM switches during this interval; false means tristate */
	bool command_valid;    /**< voltage_dq_V has to be modulated in this ISR */
	bool stop_platform;    /**< Request the platform stop: trip or DC-link undervoltage */
	float voltage_dq_V[2]; /**< Limited actor command of this ISR in the dq-frame in V */
};

/**
 * @brief Telemetry of the sequencer, one value set per ISR. All members are float for JavaScope.
 */
struct uz_actor_pmsm_replay_signals {
	float sample;                                  /**< 1-based sample index within the running episode; 0 while no episode runs */
	float observation[UZ_ACTOR_PMSM_OBSERVATIONS]; /**< Observations the actor acted on */
	float action[2];                               /**< tanh action after exploration noise, before scaling and limitation */
	float noise_sigma;                             /**< Exploration noise of this sample; 0 without exploration */
	float mode;                                    /**< enum uz_actor_pmsm_replay_mode of the running episode */
	float reference_A[2];                          /**< id and iq setpoints in A */
	float current_A[2];                            /**< id and iq the actor acted on in A */
	float command_V[2];                            /**< Limited voltage command of this ISR in V */
	float applied_voltage_V[2];                    /**< Command of the previous ISR in V, applied in this interval while released */
	float saturated;                               /**< 1 if the space-vector limiter clamped (integral held) */
	float speed_rpm;                               /**< Speed the actor acted on in rpm */
	float episode_step;                            /**< ISR index within the episode, 0 at its first ISR */
	float terminated;                              /**< enum uz_actor_pmsm_replay_termination of this ISR */
	float current_abc_A[3];                        /**< DUT phase currents in A; 0 for the software model */
	float dc_voltage_V;                            /**< DC-link voltage in V; 0 for the software model */
	float plant;                                   /**< enum uz_actor_pmsm_replay_plant */
	float state;                                   /**< enum uz_actor_pmsm_replay_state after this ISR */
	float reject;                                  /**< enum uz_actor_pmsm_replay_reject of the last start command */
};

/* Read-only to consumers; writable storage is required by JavaScope. */
extern struct uz_actor_pmsm_replay_signals uz_actor_pmsm_replay_signals;

/**
 * @brief Initializes the actor and the software model. Call it once before the first step.
 *
 * @param control_frequency_hz Frequency of the ISR in Hz. Must match PMSM_DDPG_CONTROL_FREQUENCY_HZ.
 */
void uz_actor_pmsm_replay_init(float control_frequency_hz);

/**
 * @brief Requests one episode or aborts the running one.
 *
 * A start request is evaluated in the next uz_actor_pmsm_replay_step with the measurements
 * of that ISR. A refused request is reported in uz_actor_pmsm_replay_signals.reject.
 *
 * @param mode Value of enum uz_actor_pmsm_replay_mode as received from the host; UZ_PMSM_REPLAY_IDLE aborts.
 */
void uz_actor_pmsm_replay_start(float mode);

/**
 * @brief Aborts the running episode and drops a pending start request. The next step tristates the DUT.
 */
void uz_actor_pmsm_replay_stop(void);

/**
 * @brief Reports whether an episode is running.
 *
 * @return true while an episode runs.
 */
bool uz_actor_pmsm_replay_is_active(void);

/**
 * @brief Seeds the generator of references and exploration noise and restarts the evaluation table.
 *
 * Ignored while an episode runs and for values that are not an integer from 1 to 16777215.
 *
 * @param seed Seed as received from the host.
 */
void uz_actor_pmsm_replay_set_seed(float seed);

/**
 * @brief Sets the gain of the integrated-error observations of the actor (pmsm_ddpg_set_integral_gain).
 *
 * 1 after boot: the sum of the normalized error, as in the IEMDC reference. 1e-4 is its time integral, 0
 * switches the two observations off. Applies to training and evaluation episodes.
 * Ignored while an episode runs and for values outside of 0 to PMSM_DDPG_INTEGRAL_GAIN_MAX.
 *
 * @param gain Observation per sum of the normalized error.
 */
void uz_actor_pmsm_replay_set_integral_gain(float gain);

/**
 * @brief Selects references without jumps for all run modes (send field RL-No-Jump).
 *
 * 0 after boot: the references change in steps. 1: every change of the id and iq reference, also the first one
 * from 0 A, the one to 0 A at the end of the episode and the one to the mirror image on a free shaft, follows the
 * inclined sine (uz_inclined_sine_jerk_free) within half the duration of a setpoint: 0.05 s in sweep and song
 * episodes, 2.5 ms in short episodes. The one to the mirror image takes at most
 * UZ_ACTOR_PMSM_FREE_SHAFT_MIRROR_STEPS. A transition that is replaced before its end goes on from the present
 * reference. Trips and the speed limit of the free shaft still switch the DUT off at once.
 * Ignored while an episode runs and for values other than 0 and 1.
 *
 * @param no_jump 0 or 1 as received from the host.
 */
void uz_actor_pmsm_replay_set_no_jump(float no_jump);

/**
 * @brief Stops using a song of the catalog, because it is about to be replaced.
 *
 * If this song is the selected exploration signal, the selection falls back to Gaussian noise and the host has
 * to select the song again. Call it only while no episode runs.
 *
 * @param index Index of the song in uz_music_song_catalog.
 */
void uz_actor_pmsm_replay_release_song(uint32_t index);

#if UZ_PT1_TRAINING == 1U
/**
 * @brief Sets the standard deviation of the Gaussian action noise of training episodes.
 *
 * Ignored while an episode runs and for values outside of 0 to 1.
 *
 * @param sigma Standard deviation relative to the action range.
 */
void uz_actor_pmsm_replay_set_noise_sigma(float sigma);

/**
 * @brief Sets the range of the random references of training episodes.
 *
 * Training references are drawn uniformly in +/- this value on each axis. The range is
 * UZ_ACTOR_PMSM_REFERENCE_LIMIT_A after boot; evaluation episodes always use the setpoint table.
 * Ignored while an episode runs and for values outside of 0 (excluded) to UZ_ACTOR_PMSM_REFERENCE_LIMIT_A.
 *
 * @param limit_A Reference range in A.
 */
void uz_actor_pmsm_replay_set_reference_limit(float limit_A);

/**
 * @brief Selects the exploration signal of training episodes.
 *
 * Gaussian noise after boot. The melody adds a voltage vector of the amplitude noise sigma that rotates in the
 * dq frame with the frequency of the current note. It starts with every episode: a sweep training episode plays
 * its first 10 s, a warm-up episode all of it.
 * A value of 4 + n selects song n of uz_music_song_catalog: its two channels, scaled with the noise sigma, are
 * added to the d and q voltage. The song goes on where the last episode stopped and starts again after its end;
 * selecting another song starts that one at its beginning. The value 1000 selects the song that the host
 * loaded at runtime (the last song of the catalog); it is ignored while no song is loaded.
 * Ignored while an episode runs and for values that are neither an enum uz_actor_pmsm_replay_exploration nor a
 * song of the catalog.
 *
 * @param exploration Selector as received from the host.
 */
void uz_actor_pmsm_replay_set_exploration(float exploration);

/**
 * @brief Sets the length of training episodes of run mode 5 that explore with a song.
 *
 * UZ_ACTOR_PMSM_SONG_EPISODE_DEFAULT_S after boot. Ignored while an episode runs and for values outside of
 * UZ_ACTOR_PMSM_SONG_EPISODE_MIN_S to UZ_ACTOR_PMSM_SONG_EPISODE_MAX_S.
 *
 * @param seconds Length of the episode in seconds.
 */
void uz_actor_pmsm_replay_set_song_episode_time(float seconds);
#endif

/**
 * @brief Advances the sequencer by one control interval. Call it once in every ISR.
 *
 * @param inputs Plant selection and measurements of this ISR.
 * @return Command, PWM release and stop request for this ISR.
 */
struct uz_actor_pmsm_replay_outputs uz_actor_pmsm_replay_step(struct uz_actor_pmsm_replay_inputs inputs);

#endif
