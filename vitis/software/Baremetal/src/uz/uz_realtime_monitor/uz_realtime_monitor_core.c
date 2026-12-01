#include "uz_realtime_monitor_core.h"
#include "../uz_HAL.h"
#include <math.h>

static void count_isr_run(uz_realtime_monitor_core_t *self, uz_realtime_monitor_sample_t sample);
static void count_main_loop_gap(uz_realtime_monitor_core_t *self, uint32_t heartbeat);
static uz_realtime_monitor_action_t trip(uz_realtime_monitor_core_t *self, uz_error_code_t code);

void uz_realtime_monitor_core_init(uz_realtime_monitor_core_t *self, uz_realtime_monitor_config_t config, uint32_t heartbeat) {
    uz_assert_not_NULL(self);
    uz_assert(config.period_cycles > 0U);
    self->config = config;
    self->status.state = UZ_REALTIME_MONITOR_STATE_OK;
    self->status.error_code = UZ_ERROR_NONE;
    self->status.trip_count = 0U;
    self->status.overrun_count = 0U;
    self->status.isr_cycles_last = 0U;
    self->status.isr_cycles_max = 0U;
    self->status.free_cycles_min = UINT32_MAX;
    self->status.main_loop_gap_max = 0U;
    self->last_heartbeat = heartbeat;
    self->heartbeat_seen = false;
    self->gap = 0U;
    self->overrun_run = 0U;
    self->is_ready = true;
}

uz_realtime_monitor_action_t uz_realtime_monitor_core_evaluate(uz_realtime_monitor_core_t *self, uz_realtime_monitor_sample_t sample) {
    uz_assert_not_NULL(self);
    uz_assert(self->is_ready);
    uz_realtime_monitor_action_t action = UZ_REALTIME_MONITOR_ACTION_NONE;
    count_isr_run(self, sample);
    count_main_loop_gap(self, sample.heartbeat);
    if (self->status.state == UZ_REALTIME_MONITOR_STATE_OK) {
        const bool overrun_limit_on = (self->config.overrun_trip_count != 0U);
        const bool main_loop_limit_on = (self->config.main_loop_timeout_periods != 0U);
        if (overrun_limit_on && (self->overrun_run >= self->config.overrun_trip_count)) {
            action = trip(self, UZ_ERROR_RT_ISR_OVERRUN); // the control timing itself is broken
        } else if (main_loop_limit_on && (self->gap >= self->config.main_loop_timeout_periods)) {
            action = trip(self, UZ_ERROR_RT_MAIN_LOOP_STARVED); // STOP and the GUI are not served
        } else {
            // within limits
        }
    }
    return (action);
}

void uz_realtime_monitor_core_rearm(uz_realtime_monitor_core_t *self) {
    uz_assert_not_NULL(self);
    uz_assert(self->is_ready);
    self->status.state = UZ_REALTIME_MONITOR_STATE_OK;
    self->status.error_code = UZ_ERROR_NONE;
    self->status.isr_cycles_max = 0U;
    self->status.free_cycles_min = UINT32_MAX;
    self->status.main_loop_gap_max = 0U;
    self->gap = 0U;
    self->overrun_run = 0U;
}

uint32_t uz_realtime_monitor_core_ms_to_periods(uint32_t milliseconds, float period_s) {
    uz_assert(period_s > 0.0f);
    uint32_t periods = 0U;
    if (milliseconds != 0U) {
        const float milliseconds_f = (float)milliseconds;
        const float periods_f = roundf((milliseconds_f * 1.0e-3f) / period_s);
        uz_assert(periods_f < 4.0e9f);
        periods = (uint32_t)periods_f;
        if (periods == 0U) {
            periods = 1U;
        }
    }
    return (periods);
}

static void count_isr_run(uz_realtime_monitor_core_t *self, uz_realtime_monitor_sample_t sample) {
    self->status.isr_cycles_last = sample.isr_cycles;
    if (sample.isr_cycles > self->status.isr_cycles_max) {
        self->status.isr_cycles_max = sample.isr_cycles;
    }
    if (sample.free_cycles < self->status.free_cycles_min) {
        self->status.free_cycles_min = sample.free_cycles;
    }
    if (sample.isr_cycles >= self->config.period_cycles) {
        self->status.overrun_count++;
        self->overrun_run++;
    } else {
        self->overrun_run = 0U;
    }
}

static void count_main_loop_gap(uz_realtime_monitor_core_t *self, uint32_t heartbeat) {
    if (heartbeat != self->last_heartbeat) {
        self->last_heartbeat = heartbeat;
        self->heartbeat_seen = true;
        self->gap = 0U;
    } else if (self->heartbeat_seen) {
        if (self->gap < UINT32_MAX) {
            self->gap++;
        }
        if (self->gap > self->status.main_loop_gap_max) {
            self->status.main_loop_gap_max = self->gap;
        }
    } else {
        // the main loop has not run yet (start-up): no main-loop check
    }
}

static uz_realtime_monitor_action_t trip(uz_realtime_monitor_core_t *self, uz_error_code_t code) {
    self->status.state = UZ_REALTIME_MONITOR_STATE_TRIPPED;
    self->status.error_code = code;
    self->status.trip_count++;
    return (UZ_REALTIME_MONITOR_ACTION_TRIP);
}
