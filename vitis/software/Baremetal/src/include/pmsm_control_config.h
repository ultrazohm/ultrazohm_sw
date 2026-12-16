#ifndef PMSM_CONTROL_CONFIG_H
#define PMSM_CONTROL_CONFIG_H

#include "../uz/uz_global_configuration.h"

/* DDPG agent dimensions for PMSM current control */
#define PMSM_DDPG_NUMBER_OF_INPUTS 9U   /* [i_d, i_q, i_s, u_d_prev, u_q_prev, omega, u_dc, i_d_ref, i_q_ref] */
#define PMSM_DDPG_NUMBER_OF_OUTPUTS 2U  /* [u_d, u_q] normalized to [-1, 1] */
#define PMSM_DDPG_NUMBER_OF_LAYERS 5U
#define PMSM_DDPG_NEURONS_HIDDEN_LAYER 16U

/* Action scaling: u_dq = action * (u_dc / 2) */
#define PMSM_CONTROL_ACTION_MIN (-1.0f)
#define PMSM_CONTROL_ACTION_MAX 1.0f

/* Initial current reference in A */
#define PMSM_CONTROL_INITIAL_I_D_REF_A 0.0f
#define PMSM_CONTROL_INITIAL_I_Q_REF_A 0.0f

/* Reference randomization during learning */
#define PMSM_CONTROL_REFERENCE_RANDOMIZE_PROBABILITY 0.0025f

#define PMSM_CONTROL_EXPLORATION_NOISE_STDDEV 0.05f
#define PMSM_CONTROL_EXPLORATION_REVERSION 10.0f

#define PMSM_CONTROL_I_D_REF_MIN (-16.0f)
#define PMSM_CONTROL_I_D_REF_MAX 5.0f

#define PMSM_CONTROL_I_Q_REF_MIN (-16.0f)
#define PMSM_CONTROL_I_Q_REF_MAX 16.0f

#endif
