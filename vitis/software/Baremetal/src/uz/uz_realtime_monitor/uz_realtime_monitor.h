#ifndef UZ_REALTIME_MONITOR_H
#define UZ_REALTIME_MONITOR_H

#include <stdint.h>
#include <stdbool.h>
#include "../uz_global_configuration.h"
#include "uz_realtime_monitor_core.h"

/**
 * @file uz_realtime_monitor.h
 * @brief Real-time monitor of the R5: notices when ISR_Control leaves the main loop no time, overruns its
 * period, or stops, and requests the error state (outputs off). See the realtime_monitor docs.
 *
 * Single-instance module, R5 only. The hooks are called from uz_SystemTime_ISR_Tic() and
 * uz_SystemTime_ISR_Toc() (ISR) and from ultrazohm_state_machine_step() (main loop).
 * The ISR owns the monitor state; the main loop only writes a heartbeat and a re-arm request.
 */

// Defaults, set the switches in uz_global_configuration.h
#ifndef UZ_REALTIME_MONITOR_ENABLE
#define UZ_REALTIME_MONITOR_ENABLE 1U
#endif
#ifndef UZ_REALTIME_MONITOR_MAIN_LOOP_TIMEOUT_MS
#define UZ_REALTIME_MONITOR_MAIN_LOOP_TIMEOUT_MS 100U
#endif
#ifndef UZ_REALTIME_MONITOR_OVERRUN_TRIP_COUNT
#define UZ_REALTIME_MONITOR_OVERRUN_TRIP_COUNT 3U
#endif
#ifndef UZ_REALTIME_MONITOR_ISR_MISSING_MS
#define UZ_REALTIME_MONITOR_ISR_MISSING_MS 10U
#endif
#ifndef UZ_REALTIME_MONITOR_TEST_HOOKS
#define UZ_REALTIME_MONITOR_TEST_HOOKS 0U
#endif

/**
 * @brief Status of the monitor, published at the end of every ISR_Control. Read-only for everyone else.
 *
 * XCP measures it by this symbol name; the debugger shows it as a struct. The fields are described in uz_realtime_monitor_status_t.
 */
extern volatile uz_realtime_monitor_status_t uz_realtime_monitor_status;

#if UZ_REALTIME_MONITOR_TEST_HOOKS
/**
 * @brief Bench test only (UZ_REALTIME_MONITOR_TEST_HOOKS 1): busy-wait added at the end of every ISR_Control, CPU cycles. Write it with the debugger or XCP.
 */
extern volatile uint32_t uz_realtime_monitor_test_isr_load_cycles;
/**
 * @brief Bench test only (UZ_REALTIME_MONITOR_TEST_HOOKS 1): true makes the main loop hang until the flag is cleared again.
 */
extern volatile bool uz_realtime_monitor_test_block_main_loop;
#endif

/**
 * @brief Initializes the monitor and starts the CPU cycle counter. Call once in main.c after uz_SystemTime_init() and before the interrupts are enabled.
 *
 * @param isr_period_s Period of ISR_Control in seconds (Global_Data.av.isr_samplerate_s)
 */
void uz_realtime_monitor_init(float isr_period_s);

/**
 * @brief Prints the active thresholds to the UART. Call from main.c with the other start-up messages.
 */
void uz_realtime_monitor_print_configuration(void);

/**
 * @brief Stamps the start of ISR_Control. Called by uz_SystemTime_ISR_Tic(), first thing in the ISR.
 */
void uz_realtime_monitor_isr_enter(void);

/**
 * @brief Stamps the end of ISR_Control, evaluates the control period and requests the error state on a trip.
 * Called by uz_SystemTime_ISR_Toc(), last thing in the ISR.
 */
void uz_realtime_monitor_isr_exit(void);

/**
 * @brief Heartbeat of the main loop and check for a missing control interrupt. Called by ultrazohm_state_machine_step().
 *
 * Also prints one UART line when the monitor trips or is re-armed.
 */
void uz_realtime_monitor_main_loop_tick(void);

/**
 * @brief Asks the monitor to return to the state OK. Called by the state machine when it enters idle (after STOP).
 *
 * The ISR carries the request out at its next run; the statistics of the previous arm are cleared then.
 */
void uz_realtime_monitor_rearm(void);

#endif // UZ_REALTIME_MONITOR_H
