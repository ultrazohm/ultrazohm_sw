#ifndef UZ_REALTIME_MONITOR_CORE_H
#define UZ_REALTIME_MONITOR_CORE_H

#include <stdint.h>
#include <stdbool.h>
#include "../uz_error_code/uz_error_code.h"

/**
 * @file uz_realtime_monitor_core.h
 * @brief Decision core of the real-time monitor: counters, thresholds and the trip decision.
 *
 * Pure C without hardware access, so it is unit-tested with Ceedling. The R5 glue in
 * uz_realtime_monitor.c feeds it once per control interrupt. See the realtime_monitor docs.
 */

/**
 * @brief Thresholds of the real-time monitor
 */
typedef struct {
    uint32_t period_cycles;             ///< Control period in CPU cycles. An ISR_Control run of at least this length is an overrun.
    uint32_t main_loop_timeout_periods; ///< Control periods without a main-loop iteration that trip the monitor. 0: check off.
    uint32_t overrun_trip_count;        ///< Consecutive overruns that trip the monitor. 0: count only.
} uz_realtime_monitor_config_t;

/**
 * @brief State of the real-time monitor (uz_realtime_monitor_status_t.state)
 */
typedef enum {
    UZ_REALTIME_MONITOR_STATE_OK = 0,     ///< Armed, no trip since the last re-arm
    UZ_REALTIME_MONITOR_STATE_TRIPPED = 1 ///< Tripped, counting only until the next re-arm
} uz_realtime_monitor_state_t;

/**
 * @brief Result of one evaluation
 */
typedef enum {
    UZ_REALTIME_MONITOR_ACTION_NONE = 0, ///< Nothing to do
    UZ_REALTIME_MONITOR_ACTION_TRIP = 1  ///< Go to the safe state, reason in uz_realtime_monitor_status_t.error_code
} uz_realtime_monitor_action_t;

/**
 * @brief Measurements of one control interrupt
 */
typedef struct {
    uint32_t heartbeat;   ///< Main-loop counter, one increment per main-loop iteration
    uint32_t isr_cycles;  ///< Run time of the ISR_Control that just ended, CPU cycles
    uint32_t free_cycles; ///< Time between the end of the previous ISR_Control and the start of this one, CPU cycles. UINT32_MAX if unknown.
} uz_realtime_monitor_sample_t;

/**
 * @brief Status of the real-time monitor. All fields are uint32_t so that XCP and the debugger read them without a type description.
 */
typedef struct {
    uint32_t state;             ///< uz_realtime_monitor_state_t
    uint32_t error_code;        ///< uz_error_code_t of the trip since the last re-arm, UZ_ERROR_NONE if none
    uint32_t trip_count;        ///< Trips since initialization
    uint32_t overrun_count;     ///< ISR_Control runs of at least one control period since initialization
    uint32_t isr_cycles_last;   ///< Run time of the last ISR_Control, CPU cycles
    uint32_t isr_cycles_max;    ///< Longest run time since the last re-arm, CPU cycles
    uint32_t free_cycles_min;   ///< Shortest time between two ISR_Control runs since the last re-arm, CPU cycles. UINT32_MAX until measured.
    uint32_t main_loop_gap_max; ///< Most control periods in a row without a main-loop iteration since the last re-arm
} uz_realtime_monitor_status_t;

/**
 * @brief Monitor object. Treat the members as private; read uz_realtime_monitor_status_t through the R5 glue.
 */
typedef struct {
    uz_realtime_monitor_config_t config;
    uz_realtime_monitor_status_t status;
    uint32_t last_heartbeat;
    bool heartbeat_seen;  ///< The main loop ran at least once: the main-loop check is active
    uint32_t gap;         ///< Control periods since the heartbeat last changed
    uint32_t overrun_run; ///< Consecutive overruns
    bool is_ready;
} uz_realtime_monitor_core_t;

/**
 * @brief Initializes the monitor in the state OK with all statistics cleared.
 *
 * @param self Monitor object
 * @param config Thresholds, period_cycles must be greater than zero
 * @param heartbeat Current value of the main-loop counter. The main-loop check starts with the first change.
 */
void uz_realtime_monitor_core_init(uz_realtime_monitor_core_t *self, uz_realtime_monitor_config_t config, uint32_t heartbeat);

/**
 * @brief Evaluates one control interrupt: updates the statistics and decides whether to trip.
 *
 * Trips at most once until the next re-arm. ISR overruns trip in every state of the main loop,
 * main-loop starvation only after the main loop ran once.
 *
 * @param self Monitor object
 * @param sample Measurements of the control interrupt that just ended
 * @return UZ_REALTIME_MONITOR_ACTION_TRIP once when a threshold is reached, otherwise UZ_REALTIME_MONITOR_ACTION_NONE
 */
uz_realtime_monitor_action_t uz_realtime_monitor_core_evaluate(uz_realtime_monitor_core_t *self, uz_realtime_monitor_sample_t sample);

/**
 * @brief Returns the monitor to the state OK and clears the per-arm statistics (maxima, minima, error code).
 *
 * @param self Monitor object
 */
void uz_realtime_monitor_core_rearm(uz_realtime_monitor_core_t *self);

/**
 * @brief Converts a time in milliseconds to control periods, rounded to the nearest period, at least one.
 *
 * @param milliseconds Time, 0 returns 0 (check off)
 * @param period_s Control period in seconds, greater than zero
 * @return Number of control periods
 */
uint32_t uz_realtime_monitor_core_ms_to_periods(uint32_t milliseconds, float period_s);

#endif // UZ_REALTIME_MONITOR_CORE_H
