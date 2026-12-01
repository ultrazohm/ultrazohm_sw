#include "../uz_global_configuration.h"
#if UZ_DDPG_AGENT_MAX_INSTANCES > 0U

#include "uz_ddpg_agent.h"
#include "../uz_HAL.h"
#include "../uz_matrix/uz_matrix.h"
#include "../uz_nn/uz_nn.h"

#include <stdbool.h>

struct uz_ddpg_agent_t
{
    bool is_ready;
    uz_nn_t *network;
    struct uz_matrix_t input_matrix;
    float *input_data;
    uint32_t number_of_inputs;
    uint32_t number_of_outputs;
    float action_min;
    float action_max;
};

static uint32_t instance_counter = 0U;
static uz_ddpg_agent_t instances[UZ_DDPG_AGENT_MAX_INSTANCES] = {0};

static uz_ddpg_agent_t *uz_ddpg_agent_allocation(void);

static uz_ddpg_agent_t *uz_ddpg_agent_allocation(void)
{
    uz_assert(instance_counter < UZ_DDPG_AGENT_MAX_INSTANCES);
    uz_ddpg_agent_t *self = &instances[instance_counter];
    uz_assert_false(self->is_ready);
    instance_counter++;
    self->is_ready = true;
    return (self);
}

static float clamp_action(uz_ddpg_agent_t *self, float action)
{
    if (action > self->action_max)
    {
        return self->action_max;
    }
    if (action < self->action_min)
    {
        return self->action_min;
    }
    return action;
}

uz_ddpg_agent_t *uz_ddpg_agent_init(struct uz_ddpg_agent_config config)
{
    uz_assert_not_NULL(config.layers);
    uz_assert(config.number_of_layers > 1U);
    uz_assert(config.number_of_inputs > 0U);
    uz_assert(config.number_of_outputs > 0U);
    uz_assert(config.action_max >= config.action_min);
    uz_assert(config.layers[0].number_of_inputs == config.number_of_inputs);
    uz_assert(config.layers[config.number_of_layers - 1U].length_of_output == config.number_of_outputs);

    uz_ddpg_agent_t *self = uz_ddpg_agent_allocation();
    self->action_min = config.action_min;
    self->action_max = config.action_max;
    self->number_of_inputs = config.number_of_inputs;
    self->number_of_outputs = config.number_of_outputs;
    self->input_data = config.input_data;
    for (uint32_t i = 0U; i < self->number_of_inputs; i++)
    {
        self->input_data[i] = 0.0f;
    }
    uz_matrix_init(&self->input_matrix, self->input_data, self->number_of_inputs, 1U, self->number_of_inputs);
    self->network = uz_nn_init(config.layers, config.number_of_layers);
    return (self);
}

void uz_ddpg_agent_step(uz_ddpg_agent_t *self, const float *inputs, float *outputs)
{
    uz_assert_not_NULL(self);
    uz_assert(self->is_ready);
    uz_assert_not_NULL(inputs);
    uz_assert_not_NULL(outputs);
    for (uint32_t i = 0U; i < self->number_of_inputs; i++)
    {
        self->input_data[i] = inputs[i];
    }
    uz_nn_ff(self->network, &self->input_matrix);

    uz_matrix_t *actor_output = uz_nn_get_output_data(self->network);
    for (uint32_t i = 0U; i < self->number_of_outputs; i++)
    {
        const float action = uz_matrix_get_element_zero_based(actor_output, 0U, i);
        outputs[i] = clamp_action(self, action);
    }
}

#endif
