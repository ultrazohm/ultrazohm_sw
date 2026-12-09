/* Software-in-the-loop harness (local tool, not part of the firmware): the firmware actor, episode
 * sequencer and software model on the PC, driven over stdin/stdout by the host learner. */
#include <stdio.h>
#include <stdlib.h>
#include "uz_actor_pmsm_replay.h"
#include "uz_actor_pt1_replay.h"
#include "pmsm_ddpg_config.h"

static unsigned isr_counter = 0U;

static void write_parameter(unsigned layer, unsigned kind, unsigned index, float value) {
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_LAYER, (float)layer);
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TYPE, (float)kind);
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_INDEX, (float)index);
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_VALUE, value);
}

static void upload(void) {
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TARGET, 3.0f);
	uz_actor_pt1_update_begin();
	for (unsigned l = 0U; l < pmsm_ddpg_config.layer_count; ++l) {
		const struct uz_nn_layer_config *layer = &pmsm_ddpg_config.layers[l];
		for (unsigned kind = 0U; kind < 2U; ++kind) {
			const unsigned count = (kind == 0U) ? layer->length_of_weights : layer->length_of_bias;
			for (unsigned j = 0U; j < count; ++j) {
				float value = 0.0f;
				if (scanf("%f", &value) != 1) { exit(2); }
				write_parameter(l, kind, j, value);
			}
		}
	}
	uz_actor_pt1_update_finish();
	printf("UPLOAD %g %g %g\n", (double)uz_actor_pt1_update_status.error, (double)uz_actor_pt1_update_status.received,
	       (double)uz_actor_pt1_update_status.expected);
}

static void row(void) {
	const struct uz_actor_pmsm_replay_signals *s = &uz_actor_pmsm_replay_signals;
	printf("%.9g", (double)s->sample);
	for (unsigned i = 0U; i < 9U; ++i) { printf(",%.9g", (double)s->observation[i]); }
	printf(",%.9g,%.9g,%.9g,%u,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g\n",
	       (double)s->action[0], (double)s->action[1], (double)s->noise_sigma, isr_counter & 0xffffU,
	       (double)s->episode_step, (double)s->terminated, (double)s->reference_A[0], (double)s->reference_A[1],
	       (double)s->current_A[0], (double)s->current_A[1], (double)s->command_V[0], (double)s->command_V[1],
	       (double)s->applied_voltage_V[0], (double)s->applied_voltage_V[1], (double)s->saturated, (double)s->speed_rpm,
	       (double)s->mode, (double)s->current_abc_A[0], (double)s->current_abc_A[1], (double)s->current_abc_A[2],
	       (double)s->dc_voltage_V, (double)s->plant, (double)s->state, (double)s->reject);
}

static void run(float mode, float speed_rpm) {
	const struct uz_actor_pmsm_replay_inputs inputs = {
	        .plant = UZ_PMSM_REPLAY_PLANT_SWMODEL, .control_state = true, .speed_reference_rpm = speed_rpm};
	uz_actor_pmsm_replay_start(mode);
	do {
		(void)uz_actor_pmsm_replay_step(inputs);
		++isr_counter;
		if (uz_actor_pmsm_replay_signals.sample > 0.0f) { row(); }
	} while (uz_actor_pmsm_replay_is_active());
	printf("END %g\n", (double)uz_actor_pmsm_replay_signals.reject);
}

int main(void) {
	uz_actor_pt1_replay_init(10000.0f);
	uz_actor_pmsm_replay_init(10000.0f);
	char command = 0;
	while (scanf(" %c", &command) == 1) {
		float a = 0.0f;
		float b = 0.0f;
		if (command == 'U') {
			upload();
		} else if (command == 'N') {
			if (scanf("%f", &a) != 1) { return 2; }
			uz_actor_pmsm_replay_set_noise_sigma(a);
		} else if (command == 'S') {
			if (scanf("%f", &a) != 1) { return 2; }
			uz_actor_pmsm_replay_set_seed(a);
		} else if (command == 'R') {
			if (scanf("%f %f", &a, &b) != 2) { return 2; }
			run(a, b);
		} else {
			return 3;
		}
		fflush(stdout);
	}
	return 0;
}
