/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "uz_pendulum_rl.h"
#include "uz_pendulum_params.h"
#include "../uz_music_player/uz_music_song_catalog.h"
#include <math.h>
#include <string.h>

#define UZ_PENDULUM_RL_MAX_EPISODE_STEPS 100000U

static bool uz_pendulum_rl_is_integer(float value, float low, float high) {
	return (isfinite(value) != 0) && (value >= low) && (value <= high) && (floorf(value) == value);
}

void uz_pendulum_rl_init(struct uz_pendulum_rl *self, float isr_dt, uz_pendulum_actor_fn actor, uz_pendulum_actor_ready_fn ready,
                         uz_pendulum_actor_reset_fn reset, void *context) {
	memset(self, 0, sizeof(*self));
	self->dt = isr_dt;
	self->episode_steps = UZ_PENDULUM_EPISODE_STEPS;
	self->iq_max = UZ_PENDULUM_IQ_RL_MAX_A;
	self->random_state = 1U;
	self->actor = actor;
	self->actor_ready = ready;
	self->actor_reset = reset;
	self->actor_context = context;
}

static uint32_t uz_pendulum_rl_random_uint32(struct uz_pendulum_rl *self) {
	uint32_t x = self->random_state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	self->random_state = x;
	return x;
}

float uz_pendulum_rl_random_normal(struct uz_pendulum_rl *self) {
	/* Box-Muller from the xorshift32 stream, as uz_actor_pmsm_replay (half-step offset excludes logf(0)). */
	const float u1 = ((float)(uz_pendulum_rl_random_uint32(self) >> 8) + 0.5f) * (1.0f / 16777216.0f);
	const float u2 = ((float)(uz_pendulum_rl_random_uint32(self) >> 8) + 0.5f) * (1.0f / 16777216.0f);
	return sqrtf(-2.0f * logf(u1)) * cosf(6.28318530718f * u2);
}

bool uz_pendulum_rl_is_settled(const struct uz_pendulum_state *state) {
	const float theta_error = fabsf(fabsf(state->theta) - 3.14159265358979f); /* distance from hanging */
	return (fabsf(state->x) < UZ_PENDULUM_SETTLE_X_M) && (fabsf(state->x_dot) < UZ_PENDULUM_SETTLE_X_DOT) &&
	       (theta_error < UZ_PENDULUM_SETTLE_THETA) && (fabsf(state->theta_dot) < UZ_PENDULUM_SETTLE_THETA_DOT);
}

bool uz_pendulum_rl_is_running(const struct uz_pendulum_rl *self) {
	return self->seq == UZ_PENDULUM_SEQ_RUN;
}

bool uz_pendulum_rl_is_busy(const struct uz_pendulum_rl *self) {
	return self->pending || ((self->seq != UZ_PENDULUM_SEQ_IDLE) && (self->seq != UZ_PENDULUM_SEQ_ABORTED));
}

static void uz_pendulum_rl_publish_seq(struct uz_pendulum_rl *self) {
	self->signals.seq = (float)self->seq;
}

static void uz_pendulum_rl_clear_step_signals(struct uz_pendulum_rl *self) {
	self->signals.sample = 0.0f;
	for (uint32_t i = 0U; i < 6U; i++) {
		self->signals.obs[i] = 0.0f;
	}
	self->signals.action = 0.0f;
	self->signals.actor = 0.0f;
	self->signals.noise = 0.0f;
	self->signals.sigma = 0.0f;
}

static void uz_pendulum_rl_enter(struct uz_pendulum_rl *self, enum uz_pendulum_seq seq) {
	self->seq = seq;
	self->tick = 0U;
	if (seq == UZ_PENDULUM_SEQ_ABORTED) {
		self->signals.sample = 0.0f; /* the row after the last RUN row has pd_sample = 0 */
	}
	if ((seq == UZ_PENDULUM_SEQ_RESET) || (seq == UZ_PENDULUM_SEQ_IDLE)) {
		uz_pendulum_rl_clear_step_signals(self);
		self->settle_time = 0.0f;
		if (seq == UZ_PENDULUM_SEQ_IDLE) {
			self->reset_time = 0.0f;
		}
	}
	uz_pendulum_rl_publish_seq(self);
}

bool uz_pendulum_rl_request(struct uz_pendulum_rl *self, float run) {
	bool accepted = false;
	if (uz_pendulum_rl_is_integer(run, 0.0f, 0.0f)) {
		uz_pendulum_rl_abort(self, UZ_PENDULUM_TERM_ABORTED);
		accepted = true;
	} else if (uz_pendulum_rl_is_integer(run, 1.0f, 3.0f) && (self->seq != UZ_PENDULUM_SEQ_RUN) && !self->pending) {
		self->run = (enum uz_pendulum_run)(uint32_t)run;
		self->pending = true;
		self->reset_time = 0.0f;
		self->signals.term = (float)UZ_PENDULUM_TERM_NONE;
		if ((self->seq == UZ_PENDULUM_SEQ_IDLE) || (self->seq == UZ_PENDULUM_SEQ_ABORTED)) {
			uz_pendulum_rl_enter(self, UZ_PENDULUM_SEQ_RESET);
		}
		accepted = true;
	} else {
		/* invalid or busy */
	}
	return accepted;
}

void uz_pendulum_rl_abort(struct uz_pendulum_rl *self, enum uz_pendulum_term reason) {
	const bool was_active = uz_pendulum_rl_is_busy(self);
	self->pending = false;
	self->run = UZ_PENDULUM_RUN_ABORT;
	self->iq_hold = 0.0f;
	if (was_active) {
		self->signals.term = (float)reason;
		uz_pendulum_rl_enter(self, UZ_PENDULUM_SEQ_ABORTED);
	}
}

void uz_pendulum_rl_stop(struct uz_pendulum_rl *self) {
	self->pending = false;
	self->run = UZ_PENDULUM_RUN_ABORT;
	self->iq_hold = 0.0f;
	uz_pendulum_rl_enter(self, UZ_PENDULUM_SEQ_IDLE);
}

static bool uz_pendulum_rl_training(const struct uz_pendulum_rl *self) {
	return self->run == UZ_PENDULUM_RUN_TRAIN;
}

static float uz_pendulum_rl_noise(struct uz_pendulum_rl *self) {
	float noise = 0.0f;
	if (uz_pendulum_rl_training(self) && (self->sigma > 0.0f)) {
		if (self->song) {
			noise = self->sigma * self->song_frame.direct;
		} else {
			noise = self->sigma * uz_pendulum_rl_random_normal(self);
		}
	}
	return noise;
}

static float uz_pendulum_rl_clip(float value) {
	return fmaxf(-1.0f, fminf(1.0f, value));
}

/* One agent step: observation -> actor -> noise -> clip -> held current. */
static void uz_pendulum_rl_agent_step(struct uz_pendulum_rl *self, const struct uz_pendulum_state *state) {
	float obs[6];
	uz_pendulum_observe(state, self->a_prev, obs);
	float actor = self->actor(self->actor_context, obs);
	if (isfinite(actor) == 0) {
		actor = 0.0f;
	}
	actor = uz_pendulum_rl_clip(actor);
	const float noise = uz_pendulum_rl_noise(self);
	const float action = uz_pendulum_rl_clip(actor + noise);
	self->step++;
	self->iq_hold = action * self->iq_max;
	self->a_prev = action;
	self->signals.sample = (float)self->step;
	for (uint32_t i = 0U; i < 6U; i++) {
		self->signals.obs[i] = obs[i];
	}
	self->signals.action = action;
	self->signals.actor = actor;
	self->signals.noise = noise;
	self->signals.sigma = uz_pendulum_rl_training(self) ? self->sigma : 0.0f;
}

/* First row after the last RUN row: pd_sample = 0, termination code; the logged state (x, x_dot, theta,
 * theta_dot) of this row is s_{k+1} after the last action. The observation of s_{k+1} is published as well. */
static void uz_pendulum_rl_final_row(struct uz_pendulum_rl *self, const struct uz_pendulum_state *state, enum uz_pendulum_seq seq,
                                     enum uz_pendulum_term term) {
	float obs[6];
	uz_pendulum_observe(state, self->a_prev, obs);
	self->signals.sample = 0.0f;
	for (uint32_t i = 0U; i < 6U; i++) {
		self->signals.obs[i] = obs[i];
	}
	self->signals.action = 0.0f;
	self->signals.actor = 0.0f;
	self->signals.noise = 0.0f;
	self->signals.term = (float)term;
	self->iq_hold = 0.0f;
	uz_pendulum_rl_enter(self, seq);
}

/* Cart too fast, or moving outwards too fast to stop before x_soft with UZ_PENDULUM_BRAKE_DECEL. */
static bool uz_pendulum_rl_speed_limit(const struct uz_pendulum_state *state) {
	if (fabsf(state->x_dot) > UZ_PENDULUM_X_DOT_MAX) {
		return true;
	}
	bool outward = (state->x * state->x_dot) > 0.0f;
	float stop = fabsf(state->x) + (state->x_dot * state->x_dot) / (2.0f * UZ_PENDULUM_BRAKE_DECEL);
	return outward && (stop > UZ_PENDULUM_X_SOFT_M);
}

static void uz_pendulum_rl_start_run(struct uz_pendulum_rl *self) {
	self->pending = false;
	self->step = 0U;
	self->a_prev = 0.0f;
	self->iq_hold = 0.0f;
	self->episode++;
	self->signals.episode = (float)self->episode;
	self->signals.term = (float)UZ_PENDULUM_TERM_NONE;
	if (self->actor_reset != NULL) {
		self->actor_reset(self->actor_context);
	}
	uz_pendulum_rl_enter(self, UZ_PENDULUM_SEQ_RUN);
}

static float uz_pendulum_rl_step_run(struct uz_pendulum_rl *self, const struct uz_pendulum_state *state) {
	if (self->song && self->song_selected && uz_pendulum_rl_training(self)) {
		/* The song advances every ISR; the agent uses the current frame every 100th ISR (decimation 100). */
		self->song_frame = uz_music_player_step(&self->song_player);
	}
	if (fabsf(state->x) > UZ_PENDULUM_X_SOFT_M) {
		uz_pendulum_rl_final_row(self, state, UZ_PENDULUM_SEQ_TERMINATED, UZ_PENDULUM_TERM_X_LIMIT);
	} else if (fabsf(state->theta_dot) > UZ_PENDULUM_THETA_DOT_MAX) {
		uz_pendulum_rl_final_row(self, state, UZ_PENDULUM_SEQ_TERMINATED, UZ_PENDULUM_TERM_THETA_DOT);
	} else if (((self->tick % UZ_PENDULUM_ISR_PER_AGENT_STEP) == 0U) && (self->step > 0U) && uz_pendulum_rl_speed_limit(state)) {
		/* checked at agent steps like the simulation (x_dot is a filtered estimate) */
		uz_pendulum_rl_final_row(self, state, UZ_PENDULUM_SEQ_TERMINATED, UZ_PENDULUM_TERM_SPEED);
	} else if ((self->tick % UZ_PENDULUM_ISR_PER_AGENT_STEP) == 0U) {
		if (self->step >= self->episode_steps) {
			uz_pendulum_rl_final_row(self, state, UZ_PENDULUM_SEQ_DONE, UZ_PENDULUM_TERM_NONE);
		} else {
			uz_pendulum_rl_agent_step(self, state);
			self->tick++;
		}
	} else {
		self->tick++;
	}
	return self->iq_hold;
}

float uz_pendulum_rl_step(struct uz_pendulum_rl *self, const struct uz_pendulum_state *state, struct uz_pendulum_catch *catch_controller) {
	float iq = 0.0f;
	switch (self->seq) {
	case UZ_PENDULUM_SEQ_RUN:
		iq = uz_pendulum_rl_step_run(self, state);
		if (self->seq != UZ_PENDULUM_SEQ_RUN) {
			uz_pendulum_catch_reset(catch_controller);
		}
		break;
	case UZ_PENDULUM_SEQ_DONE:
	case UZ_PENDULUM_SEQ_TERMINATED:
		/* Hold the final row for one agent step. DONE keeps the cart controlled, TERMINATED coasts (iq = 0). */
		if (self->seq == UZ_PENDULUM_SEQ_DONE) {
			iq = uz_pendulum_catch_step(catch_controller, state, 0.0f);
		}
		self->tick++;
		if (self->tick >= UZ_PENDULUM_ISR_PER_AGENT_STEP) {
			if (self->run == UZ_PENDULUM_RUN_DEPLOY) {
				self->pending = true;
			}
			uz_pendulum_rl_enter(self, UZ_PENDULUM_SEQ_RESET);
		}
		break;
	case UZ_PENDULUM_SEQ_RESET:
	case UZ_PENDULUM_SEQ_SETTLE:
		iq = uz_pendulum_catch_step(catch_controller, state, 0.0f);
		self->reset_time += self->dt;
		if (uz_pendulum_rl_is_settled(state)) {
			if (self->seq == UZ_PENDULUM_SEQ_RESET) {
				uz_pendulum_rl_enter(self, UZ_PENDULUM_SEQ_SETTLE);
			}
			self->settle_time += self->dt;
		} else {
			self->settle_time = 0.0f;
			if (self->seq == UZ_PENDULUM_SEQ_SETTLE) {
				uz_pendulum_rl_enter(self, UZ_PENDULUM_SEQ_RESET);
			}
		}
		if (self->settle_time >= UZ_PENDULUM_SETTLE_TIME_S) {
			if (!self->pending) {
				uz_pendulum_rl_enter(self, UZ_PENDULUM_SEQ_IDLE);
			} else if ((self->actor_ready == NULL) || self->actor_ready(self->actor_context)) {
				uz_pendulum_rl_start_run(self);
			} else {
				/* Wait settled until the actor parameters are complete (upload in progress). */
			}
		} else if (self->pending && (self->reset_time > UZ_PENDULUM_RESET_TIMEOUT_S)) {
			uz_pendulum_rl_abort(self, UZ_PENDULUM_TERM_ABORTED);
		} else {
			/* resetting */
		}
		break;
	case UZ_PENDULUM_SEQ_IDLE:
	case UZ_PENDULUM_SEQ_ABORTED:
	default:
		/* Hold the cart at x = 0 with the pendulum hanging. */
		iq = uz_pendulum_catch_step(catch_controller, state, 0.0f);
		break;
	}
	return iq;
}

void uz_pendulum_rl_set_noise_sigma(struct uz_pendulum_rl *self, float sigma) {
	if ((self->seq != UZ_PENDULUM_SEQ_RUN) && (isfinite(sigma) != 0) && (sigma >= 0.0f) && (sigma <= 1.0f)) {
		self->sigma = sigma;
	}
}

void uz_pendulum_rl_set_seed(struct uz_pendulum_rl *self, float seed) {
	if ((self->seq != UZ_PENDULUM_SEQ_RUN) && uz_pendulum_rl_is_integer(seed, 1.0f, 16777216.0f)) {
		self->random_state = (uint32_t)seed;
	}
}

void uz_pendulum_rl_set_exploration(struct uz_pendulum_rl *self, float value) {
	if (self->seq == UZ_PENDULUM_SEQ_RUN) {
		return;
	}
	const uint32_t songs = uz_music_song_catalog_count();
	float requested = value;
	if (uz_pendulum_rl_is_integer(value, (float)UZ_PENDULUM_EXPLORE_SONG_LOADED, (float)UZ_PENDULUM_EXPLORE_SONG_LOADED)) {
		/* The loaded song is the last one of the catalog; without one the request is ignored. */
		requested = (songs > uz_music_song_catalog_firmware_count()) ? (float)(UZ_PENDULUM_EXPLORE_SONG_FIRST + songs - 1U) : -1.0f;
	}
	if (uz_pendulum_rl_is_integer(requested, 0.0f, 0.0f)) {
		self->song = false;
	} else if ((songs > 0U) &&
	           uz_pendulum_rl_is_integer(requested, (float)UZ_PENDULUM_EXPLORE_SONG_FIRST, (float)(UZ_PENDULUM_EXPLORE_SONG_FIRST + songs - 1U))) {
		const uint32_t index = (uint32_t)requested - UZ_PENDULUM_EXPLORE_SONG_FIRST;
		if ((!self->song_selected) || (index != self->song_index)) {
			/* Another song starts at its beginning; the selected one goes on where it stopped. */
			uz_music_player_init(&self->song_player, uz_music_song_catalog_get(index));
			self->song_selected = true;
			self->song_index = index;
			self->song_frame.direct = 0.0f;
			self->song_frame.quadrature = 0.0f;
		}
		self->song = true;
	} else {
		/* invalid selector: ignored */
	}
}

void uz_pendulum_rl_release_song(struct uz_pendulum_rl *self, uint32_t index) {
	if ((self->seq != UZ_PENDULUM_SEQ_RUN) && self->song_selected && (self->song_index == index)) {
		self->song_selected = false;
		self->song = false;
	}
}

void uz_pendulum_rl_set_episode_steps(struct uz_pendulum_rl *self, float steps) {
	if ((self->seq != UZ_PENDULUM_SEQ_RUN) && uz_pendulum_rl_is_integer(steps, 1.0f, (float)UZ_PENDULUM_RL_MAX_EPISODE_STEPS)) {
		self->episode_steps = (uint32_t)steps;
	}
}

void uz_pendulum_rl_set_iq_max(struct uz_pendulum_rl *self, float iq_max) {
	if ((self->seq != UZ_PENDULUM_SEQ_RUN) && (isfinite(iq_max) != 0) && (iq_max > 0.0f) && (iq_max <= UZ_PENDULUM_IQ_RL_LIMIT_A)) {
		self->iq_max = iq_max;
	}
}
