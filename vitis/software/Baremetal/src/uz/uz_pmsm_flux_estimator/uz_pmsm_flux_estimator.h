#pragma once

#include <stdbool.h>
#include "../uz_Transformation/uz_Transformation.h"

/** Opaque active-flux estimator with one privately owned PLL. */
typedef struct uz_pmsm_flux_estimator_t uz_pmsm_flux_estimator_t;

/** Immutable configuration. All values must be finite. */
typedef struct uz_pmsm_flux_estimator_config_t {
	float R_ph_Ohm;                    /**< Nonnegative stator phase resistance. */
	float Lq_Henry;                    /**< Positive q-axis inductance. */
	float sampling_time_seconds;       /**< Constant interval between aligned input samples. */
	float cutoff_frequency_Hz;         /**< Positive filter cutoff below Nyquist. */
	float pll_kp;                      /**< Positive proportional PLL gain (1/s). */
	float pll_ki;                      /**< Positive integral PLL gain (1/s^2). */
	float minimum_omega_el_rad_per_sec; /**< Positive speed threshold below Nyquist. */
	float minimum_flux_magnitude_Vs;   /**< Positive flux threshold for PLL acquisition. */
	float maximum_pll_phase_error_rad; /**< Allowed absolute phase error, strictly between zero and pi. */
	float acquisition_time_seconds;    /**< Nonnegative consecutive plausible-sample dwell. */
} uz_pmsm_flux_estimator_config_t;

/** Electrical estimates for the current sample. is_valid indicates internal plausibility;
 * an independent rotor reference is required to verify angle and speed accuracy. */
typedef struct uz_pmsm_flux_estimator_output_t {
	uz_3ph_alphabeta_t flux_alphabeta_Vs; /**< Filtered active flux, with zero gamma. */
	float flux_magnitude_Vs;              /**< Magnitude of filtered active flux. */
	float theta_raw_el_rad;               /**< Raw flux angle in [0, 2*pi). */
	float theta_el_rad;                   /**< Phase-corrected angle, or raw angle at low speed. */
	float omega_el_rad_per_sec;           /**< Signed pre-update integral speed exported by the PLL. */
	float pll_phase_error_rad;            /**< Raw angle minus pre-step prediction, wrapped to [-pi, pi). */
	bool is_valid;                        /**< All plausibility conditions met for the configured dwell. */
} uz_pmsm_flux_estimator_output_t;

/**
 * @brief Validate the configuration and allocate an estimator and a PLL.
 * @param settings Motor, filter, PLL and acquisition settings.
 * @return Initialized estimator handle.
 */
uz_pmsm_flux_estimator_t* uz_pmsm_flux_estimator_init(uz_pmsm_flux_estimator_config_t settings);

/**
 * @brief Process one time-aligned voltage/current sample. Input gamma is ignored.
 * @param self Initialized estimator.
 * @param voltage_V Applied stator voltage in the stationary frame.
 * @param current_A Stator current in the same frame.
 * @return Finite diagnostics. First sample and filter faults return zero and invalid.
 */
uz_pmsm_flux_estimator_output_t uz_pmsm_flux_estimator_step(uz_pmsm_flux_estimator_t* self,
		uz_3ph_alphabeta_t voltage_V, uz_3ph_alphabeta_t current_A);

/**
 * @brief Clear filter, PLL and acquisition history. Call after a known sample gap.
 * @param self Initialized estimator. Configuration and allocated instances are retained.
 */
void uz_pmsm_flux_estimator_reset(uz_pmsm_flux_estimator_t* self);
