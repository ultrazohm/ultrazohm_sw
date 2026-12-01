#ifndef UZ_DDPG_AGENT_H
#define UZ_DDPG_AGENT_H

#include <stdint.h>
#include "../uz_nn/uz_nn.h"

/**
 * @brief Object definition for a DDPG (continuous-action) policy agent.
 */
typedef struct uz_ddpg_agent_t uz_ddpg_agent_t;

/**
 * @brief Configuration struct for uz_ddpg_agent.
 *
 * The caller owns the network layer configuration (and the weight/bias/output
 * buffers it points to, exactly as uz_nn requires). The actor output is a
 * vector of number_of_outputs scalars, each clamped to [action_min,
 * action_max]. The network architecture is fully flexible per agent instance.
 */
struct uz_ddpg_agent_config
{
    struct uz_nn_layer_config *layers; /**< Array of length number_of_layers, forwarded to uz_nn_init. First layer must have number_of_inputs network inputs; the output layer must have number_of_outputs neurons. */
    uint32_t number_of_layers;         /**< Number of layers (hidden + output), see uz_nn_init. */
    uint32_t number_of_inputs;         /**< Number of network inputs (observation dimension). */
    uint32_t number_of_outputs;        /**< Number of network outputs (action dimension). */
    float *input_data;                 /**< Caller-owned buffer of number_of_inputs floats used as the network input. */
    float action_min;                  /**< Lower clamp bound for each actor output. */
    float action_max;                  /**< Upper clamp bound for each actor output. */
};

/**
 * @brief Initialize a DDPG agent instance from a static instance pool.
 *
 * @param config Configuration struct
 * @return uz_ddpg_agent_t* Pointer to the initialized instance
 */
uz_ddpg_agent_t *uz_ddpg_agent_init(struct uz_ddpg_agent_config config);

/**
 * @brief Run one forward pass and write the clamped actor actions.
 *
 * @param self Pointer to agent instance
 * @param inputs Array of number_of_inputs observation values
 * @param outputs Array of number_of_outputs, filled with the clamped actions
 */
void uz_ddpg_agent_step(uz_ddpg_agent_t *self, const float *inputs, float *outputs);

#endif
