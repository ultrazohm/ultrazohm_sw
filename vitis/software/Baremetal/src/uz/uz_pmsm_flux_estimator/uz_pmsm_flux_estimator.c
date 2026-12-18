#include "../uz_global_configuration.h"
#include "uz_pmsm_flux_estimator.h"
#if UZ_PMSM_FLUX_ESTIMATOR_MAX_INSTANCES > 0U

#include <float.h>
#include <math.h>
#include <stdint.h>
#include "../uz_HAL.h"
#include "../uz_math_constants.h"
#include "../uz_pos_to_speed_pll/uz_pos_to_speed_pll.h"

struct axis_state {
	float filter_state_Vs;
	float previous_voltage_V;
};

struct uz_pmsm_flux_estimator_t {
	uz_pmsm_flux_estimator_config_t config;
	uz_pos_to_speed_pll_t* pll;
	float cutoff_rad_per_sec;
	float effective_resistance_Ohm;
	float decay;
	float input_weight_seconds;
	float nyquist_rad_per_sec;
	struct axis_state alpha;
	struct axis_state beta;
	uint32_t required_samples;
	uint32_t plausible_samples;
	bool first_sample;
	bool seed_pll;
};

static uz_pmsm_flux_estimator_t estimator_instances[UZ_PMSM_FLUX_ESTIMATOR_MAX_INSTANCES] = {0};
static uint32_t instance_count = 0U;

// Bound each generated binary32 operation outwards, including its rounding.
static float upper_bound(float magnitude) {
	const float bound = nextafterf(magnitude, INFINITY);
	uz_assert(isfinite(bound));
	return bound;
}

static uz_pmsm_flux_estimator_t* allocate_estimator(void) {
	uz_pmsm_flux_estimator_t* self = &estimator_instances[instance_count];
	instance_count++;
	return self;
}

// Reject an underflowed proof operand even when the target flushes subnormals.
static float upper_normal_bound(float magnitude) {
	uz_assert(magnitude >= FLT_MIN);
	return upper_bound(magnitude);
}

static void validate_pll(const uz_pmsm_flux_estimator_config_t settings, float nyquist_rad_per_sec) {
	const float kp_per_sec = settings.pll_kp;
	const float ki_per_sec2 = settings.pll_ki;
	const float period_seconds = settings.sampling_time_seconds;
	uz_assert((kp_per_sec >= FLT_MIN) && (ki_per_sec2 >= FLT_MIN) && (period_seconds >= FLT_MIN));
	const float integral_rate_per_sec = ki_per_sec2 * period_seconds;
	uz_assert(kp_per_sec > upper_normal_bound(integral_rate_per_sec));
	// At FLT_MIN, use zero as a lower bound independently of flush-to-zero.
	float lower_rate_per_sec = 0.0f;
	if (integral_rate_per_sec > FLT_MIN) {
		lower_rate_per_sec = nextafterf(integral_rate_per_sec, 0.0f);
	}
	const float proportional = upper_normal_bound(kp_per_sec * period_seconds);
	const float gap_per_sec = upper_normal_bound(kp_per_sec - lower_rate_per_sec);
	const float remainder = upper_normal_bound(gap_per_sec * period_seconds);
	uz_assert(upper_bound(proportional + remainder) < 4.0f);

	// |sin(input)*cos(pred) - cos(input)*sin(pred)| <= 2.
	const float increment_rad_per_sec = upper_bound(upper_bound(2.0f * ki_per_sec2) * period_seconds);
	const float hidden_rad_per_sec = upper_bound(nyquist_rad_per_sec + increment_rad_per_sec);
	// One further update occurs before an out-of-band exported speed is rejected.
	uz_assert((hidden_rad_per_sec + increment_rad_per_sec) < FLT_MAX);
	const float rate_rad_per_sec = upper_bound(upper_bound(2.0f * kp_per_sec) + hidden_rad_per_sec);
	const float turn_rad = 2.0f * UZ_PIf;
	const float angle_rad = upper_bound(upper_bound(rate_rad_per_sec * period_seconds) + turn_rad);
	// Bound the generated floor, multiply, subtract and final addition for either sign.
	const float turns = ceilf(upper_bound(angle_rad / turn_rad));
	const float multiple_rad = upper_bound(turns * turn_rad);
	uz_assert((upper_bound(angle_rad + multiple_rad) + turn_rad) < FLT_MAX);
}

uz_pmsm_flux_estimator_t* uz_pmsm_flux_estimator_init(uz_pmsm_flux_estimator_config_t settings) {
	const float period_seconds = settings.sampling_time_seconds;
	uz_assert(isfinite(period_seconds) && (period_seconds > 0.0f));
	uz_assert(isfinite(settings.R_ph_Ohm) && (settings.R_ph_Ohm >= 0.0f));
	uz_assert(isfinite(settings.Lq_Henry) && (settings.Lq_Henry > 0.0f));
	uz_assert((settings.cutoff_frequency_Hz > 0.0f) && (settings.cutoff_frequency_Hz < (0.5f / period_seconds)));
	uz_assert(isfinite(settings.pll_kp) && (settings.pll_kp > 0.0f));
	uz_assert(isfinite(settings.pll_ki) && (settings.pll_ki > 0.0f));
	uz_assert(isfinite(settings.minimum_flux_magnitude_Vs) && (settings.minimum_flux_magnitude_Vs > 0.0f));
	uz_assert((settings.maximum_pll_phase_error_rad > 0.0f) && (settings.maximum_pll_phase_error_rad < UZ_PIf));
	uz_assert(isfinite(settings.acquisition_time_seconds) && (settings.acquisition_time_seconds >= 0.0f));

	const float nyquist_rad_per_sec = UZ_PIf / period_seconds;
	uz_assert(isfinite(nyquist_rad_per_sec));
	uz_assert((settings.minimum_omega_el_rad_per_sec > 0.0f) && (settings.minimum_omega_el_rad_per_sec < nyquist_rad_per_sec));
	validate_pll(settings, nyquist_rad_per_sec);
	const float cutoff_rad_per_sec = 2.0f * UZ_PIf * settings.cutoff_frequency_Hz;
	const float normalized_cutoff = cutoff_rad_per_sec * period_seconds;
	const float decay = (2.0f - normalized_cutoff) / (2.0f + normalized_cutoff);
	const float input_weight_seconds = period_seconds / (2.0f + normalized_cutoff);
	const float effective_resistance_Ohm = settings.R_ph_Ohm - (cutoff_rad_per_sec * settings.Lq_Henry);
	uz_assert(isfinite(cutoff_rad_per_sec) && isfinite(effective_resistance_Ohm));
	uz_assert((fabsf(decay) < 1.0f) && isfinite(input_weight_seconds) && (input_weight_seconds > 0.0f));
	const float samples = ceilf(settings.acquisition_time_seconds / period_seconds);
	uz_assert((samples >= 0.0f) && (samples < 0x1p32f));

	uz_assert(instance_count < UZ_PMSM_FLUX_ESTIMATOR_MAX_INSTANCES);
	const struct uz_pos_to_speed_pll_config_t pll_config = {
		.machine_polepairs = 1.0f, .kp_pll = settings.pll_kp, .ki_pll = settings.pll_ki, .sampling_time_in_seconds = period_seconds
	};
	uz_pos_to_speed_pll_t* pll = uz_pos_to_speed_pll_init(pll_config);
	uz_pmsm_flux_estimator_t* self = allocate_estimator();
	self->config = settings;
	self->pll = pll;
	self->cutoff_rad_per_sec = cutoff_rad_per_sec;
	self->decay = decay;
	self->input_weight_seconds = input_weight_seconds;
	self->effective_resistance_Ohm = effective_resistance_Ohm;
	self->nyquist_rad_per_sec = nyquist_rad_per_sec;
	// CSV31 approved: ceilf gives an integral count in [0, 2^32).
	self->required_samples = (uint32_t)samples;
	uz_pmsm_flux_estimator_reset(self);
	return self;
}

static void reset_pll(uz_pmsm_flux_estimator_t* self) {
	uz_pos_to_speed_pll_reset(self->pll, 0.0f, 0.0f);
	self->seed_pll = true;
	self->plausible_samples = 0U;
}

void uz_pmsm_flux_estimator_reset(uz_pmsm_flux_estimator_t* self) {
	uz_assert_not_NULL(self);
	self->alpha = (struct axis_state){0};
	self->beta = (struct axis_state){0};
	self->first_sample = true;
	reset_pll(self);
}

// Raw and phase-corrected atan2 angles are within one turn of the target interval.
static float wrap_angle(float input_rad) {
	float angle_rad = input_rad;
	const float turn_rad = 2.0f * UZ_PIf;
	if (angle_rad < 0.0f) {
		angle_rad += turn_rad;
	}
	if (angle_rad >= turn_rad) {
		angle_rad -= turn_rad;
	}
	return angle_rad;
}

static float phase_error(float raw_rad, float prediction_rad) {
	float error_rad = raw_rad - prediction_rad;
	if (error_rad >= UZ_PIf) {
		error_rad -= 2.0f * UZ_PIf;
	} else if (error_rad < -UZ_PIf) {
		error_rad += 2.0f * UZ_PIf;
	} else {
		// Already in the signed interval.
	}
	return error_rad;
}

static void track_flux(uz_pmsm_flux_estimator_t* self, uz_pmsm_flux_estimator_output_t* out) {
	const float raw_rad = wrap_angle(atan2f(out->flux_alphabeta_Vs.beta, out->flux_alphabeta_Vs.alpha));
	if (self->seed_pll) {
		uz_pos_to_speed_pll_reset(self->pll, raw_rad, 0.0f);
		self->seed_pll = false;
	}
	const float prediction_rad = uz_pos_to_speed_pll_get_position_rad(self->pll);
	if (isfinite(prediction_rad) != 0) {
		const float error_rad = phase_error(raw_rad, prediction_rad);
		uz_pos_to_speed_pll_step(self->pll, raw_rad);
		const float speed_rad_per_sec = uz_pos_to_speed_pll_get_omega_el_si(self->pll);
		if (isfinite(uz_pos_to_speed_pll_get_position_rad(self->pll)) && (fabsf(speed_rad_per_sec) < self->nyquist_rad_per_sec)) {
			out->theta_raw_el_rad = raw_rad;
			out->theta_el_rad = raw_rad;
			out->pll_phase_error_rad = error_rad;
			out->omega_el_rad_per_sec = speed_rad_per_sec;
			const bool above_minimum = fabsf(speed_rad_per_sec) >= self->config.minimum_omega_el_rad_per_sec;
			if (above_minimum) {
				const float lead_rad = copysignf(atan2f(self->cutoff_rad_per_sec, fabsf(speed_rad_per_sec)), speed_rad_per_sec);
				out->theta_el_rad = wrap_angle(raw_rad - lead_rad);
			}
			if (above_minimum && (fabsf(error_rad) <= self->config.maximum_pll_phase_error_rad)) {
				if (self->plausible_samples < self->required_samples) {
					self->plausible_samples++;
				}
				out->is_valid = self->plausible_samples >= self->required_samples;
			} else {
				self->plausible_samples = 0U;
			}
		} else {
			reset_pll(self);
		}
	} else {
		reset_pll(self);
	}
}

struct axis_sample {
	struct axis_state old;
	float voltage_V;
	float current_A;
	float inductive_flux_Vs;
};

static struct axis_state filter_axis(const uz_pmsm_flux_estimator_t* self, struct axis_sample sample) {
	const float effective_voltage_V = sample.voltage_V - (self->effective_resistance_Ohm * sample.current_A);
	struct axis_state next = { .filter_state_Vs = sample.inductive_flux_Vs, .previous_voltage_V = effective_voltage_V };
	if (!self->first_sample) {
		next.filter_state_Vs = (self->decay * sample.old.filter_state_Vs) + (self->input_weight_seconds * (effective_voltage_V + sample.old.previous_voltage_V));
	}
	return next;
}

uz_pmsm_flux_estimator_output_t uz_pmsm_flux_estimator_step(uz_pmsm_flux_estimator_t* self,
		uz_3ph_alphabeta_t voltage_V, uz_3ph_alphabeta_t current_A) {
	uz_assert_not_NULL(self);
	uz_pmsm_flux_estimator_output_t out = {0};
	const float inductive_alpha_Vs = self->config.Lq_Henry * current_A.alpha;
	const float inductive_beta_Vs = self->config.Lq_Henry * current_A.beta;
	const struct axis_state alpha = filter_axis(self,
			(struct axis_sample){self->alpha, voltage_V.alpha, current_A.alpha, inductive_alpha_Vs});
	const struct axis_state beta = filter_axis(self,
			(struct axis_sample){self->beta, voltage_V.beta, current_A.beta, inductive_beta_Vs});
	if (!self->first_sample) {
		out.flux_alphabeta_Vs.alpha = alpha.filter_state_Vs - inductive_alpha_Vs;
		out.flux_alphabeta_Vs.beta = beta.filter_state_Vs - inductive_beta_Vs;
		out.flux_magnitude_Vs = hypotf(out.flux_alphabeta_Vs.alpha, out.flux_alphabeta_Vs.beta);
	}
	if (isfinite(alpha.previous_voltage_V) && isfinite(beta.previous_voltage_V) && isfinite(alpha.filter_state_Vs) && isfinite(beta.filter_state_Vs)
			&& isfinite(out.flux_magnitude_Vs)) {
		self->alpha = alpha;
		self->beta = beta;
		if (out.flux_magnitude_Vs >= self->config.minimum_flux_magnitude_Vs) {
			track_flux(self, &out);
		} else {
			self->plausible_samples = 0U;
			self->seed_pll = true;
		}
		self->first_sample = false;
	} else {
		uz_pmsm_flux_estimator_reset(self);
		out = (uz_pmsm_flux_estimator_output_t){0};
	}
	return out;
}

#endif
