/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_PENDULUM_RL_H
#define UZ_PENDULUM_RL_H

#include <stdbool.h>
#include <stdint.h>
#include "uz_pendulum_control.h"
#include "../uz_music_player/uz_music_player.h"

/* RL episode sequencer of the pendulum (applications/pendulum/CONTRACT.md section 5), called every ISR in PD-Mode 7.
 *
 * IDLE --start--> RESET (catch to x=0, hanging) <--> SETTLE (criteria held 0.5 s) --actor ready--> RUN
 * RUN: every 100th ISR observe -> actor -> exploration noise -> clip -> iq_cart = a * iq_max, pd_sample 1..N.
 * Every agent step lasts exactly 100 ISRs (a terminated last step may be shorter).
 * RUN ends with DONE (N steps) or TERMINATED (|x| > 0.35 m or |theta_dot| > 20 rad/s). The first row after the last
 * RUN row has pd_sample = 0, the termination code and seq DONE/TERMINATED; its logged state is s_{k+1}. The final state
 * is held for one agent step (TERMINATED: iq = 0), then the sequencer resets (catch) and either starts the next
 * episode (deploy loop) or returns to IDLE, which keeps catching at x = 0.
 */

enum uz_pendulum_seq {
	UZ_PENDULUM_SEQ_IDLE = 0,
	UZ_PENDULUM_SEQ_RESET = 1,
	UZ_PENDULUM_SEQ_SETTLE = 2,
	UZ_PENDULUM_SEQ_RUN = 3,
	UZ_PENDULUM_SEQ_DONE = 4,
	UZ_PENDULUM_SEQ_TERMINATED = 5,
	UZ_PENDULUM_SEQ_ABORTED = 6
};

enum uz_pendulum_term {
	UZ_PENDULUM_TERM_NONE = 0,
	UZ_PENDULUM_TERM_X_LIMIT = 1,
	UZ_PENDULUM_TERM_THETA_DOT = 2,
	UZ_PENDULUM_TERM_ABORTED = 3,
	UZ_PENDULUM_TERM_TRIP = 4,
	UZ_PENDULUM_TERM_SPEED = 5
};

enum uz_pendulum_run {
	UZ_PENDULUM_RUN_ABORT = 0,
	UZ_PENDULUM_RUN_TRAIN = 1,
	UZ_PENDULUM_RUN_EVAL = 2,
	UZ_PENDULUM_RUN_DEPLOY = 3
};

/* Published to JavaScope (writable float storage). Agent-step values are held for the 100 ISRs of a step. */
struct uz_pendulum_rl_signals {
	float sample;
	float episode;
	float obs[6];
	float action;
	float actor;
	float noise;
	float sigma;
	float seq;
	float term;
};

typedef float (*uz_pendulum_actor_fn)(void *context, const float obs[6]);
typedef bool (*uz_pendulum_actor_ready_fn)(void *context);
typedef void (*uz_pendulum_actor_reset_fn)(void *context);

struct uz_pendulum_rl {
	enum uz_pendulum_seq seq;
	enum uz_pendulum_run run;
	bool pending;              /* an episode is requested and starts after the reset */
	uint32_t tick;             /* ISR within RUN / hold */
	uint32_t step;             /* agent step within the episode */
	uint32_t episode_steps;
	uint32_t episode;
	float a_prev;
	float iq_hold;
	float settle_time;
	float reset_time;
	float dt;
	float iq_max;
	/* exploration */
	float sigma;
	uint32_t random_state;
	bool song;                 /* song exploration selected */
	bool song_selected;
	uint32_t song_index;
	struct uz_music_player song_player;
	struct uz_music_player_frame song_frame;
	/* actor */
	uz_pendulum_actor_fn actor;
	uz_pendulum_actor_ready_fn actor_ready;
	uz_pendulum_actor_reset_fn actor_reset;
	void *actor_context;
	struct uz_pendulum_rl_signals signals;
};

void uz_pendulum_rl_init(struct uz_pendulum_rl *self, float isr_dt, uz_pendulum_actor_fn actor, uz_pendulum_actor_ready_fn ready,
                         uz_pendulum_actor_reset_fn reset, void *context);
/* PD-Run. Training/evaluation/deploy requests are accepted while no episode runs; 0 aborts. Returns true if accepted. */
bool uz_pendulum_rl_request(struct uz_pendulum_rl *self, float run);
void uz_pendulum_rl_abort(struct uz_pendulum_rl *self, enum uz_pendulum_term reason);
/* Leave RL mode (mode change or power off): stop immediately, back to IDLE. */
void uz_pendulum_rl_stop(struct uz_pendulum_rl *self);
/* One ISR in PD-Mode 7 with power on. Returns iq_cart. */
float uz_pendulum_rl_step(struct uz_pendulum_rl *self, const struct uz_pendulum_state *state, struct uz_pendulum_catch *catch_controller);
bool uz_pendulum_rl_is_running(const struct uz_pendulum_rl *self); /* actor in use (RUN) */
bool uz_pendulum_rl_is_busy(const struct uz_pendulum_rl *self);    /* any episode activity (pending, RESET..TERMINATED) */

/* Settings, ignored while RUN. */
void uz_pendulum_rl_set_noise_sigma(struct uz_pendulum_rl *self, float sigma);   /* 0..1 */
void uz_pendulum_rl_set_seed(struct uz_pendulum_rl *self, float seed);           /* integer >= 1 */
void uz_pendulum_rl_set_exploration(struct uz_pendulum_rl *self, float value);   /* 0 gaussian, 4+n song n, 1000 loaded song */
void uz_pendulum_rl_set_episode_steps(struct uz_pendulum_rl *self, float steps); /* 1..100000 */
void uz_pendulum_rl_set_iq_max(struct uz_pendulum_rl *self, float iq_max);       /* 0 < iq_max <= UZ_PENDULUM_IQ_RL_LIMIT_A (default limits.iq_rl_max_A) */
/* Called before the song with `index` is overwritten (block transfer of a new song). */
void uz_pendulum_rl_release_song(struct uz_pendulum_rl *self, uint32_t index);

/* Settle criteria of the reset phase (exposed for the unit tests). */
bool uz_pendulum_rl_is_settled(const struct uz_pendulum_state *state);
/* Standard normal sample of the sequencer's xorshift32 stream (exposed for the unit tests). */
float uz_pendulum_rl_random_normal(struct uz_pendulum_rl *self);

#endif // UZ_PENDULUM_RL_H
