#include "uz_realtime_monitor.h"
#include "../uz_HAL.h"
#include "../../include/uz_platform_state_machine.h"
#include "xparameters.h"

#if UZ_REALTIME_MONITOR_ENABLE

_Static_assert(UZ_REALTIME_MONITOR_ISR_MISSING_MS <= 4000U, "UZ_REALTIME_MONITOR_ISR_MISSING_MS must fit the 32-bit cycle counter (8 s at 500 MHz)");

#define CPU_CYCLES_PER_MS (XPAR_CPU_CORTEXR5_0_CPU_CLK_FREQ_HZ / 1000U)

volatile uz_realtime_monitor_status_t uz_realtime_monitor_status = {.free_cycles_min = UINT32_MAX};

#if UZ_REALTIME_MONITOR_TEST_HOOKS
volatile uint32_t uz_realtime_monitor_test_isr_load_cycles = 0U;
volatile bool uz_realtime_monitor_test_block_main_loop = false;
#endif

// Written by the main loop, read by the ISR
static volatile uint32_t main_loop_heartbeat = 0U;
static volatile bool rearm_requested = false;

// Written by the ISR, read by the main loop
static volatile uint32_t isr_entry_count = 0U;

// ISR only after initialization
static uz_realtime_monitor_core_t core = {0};
static uint32_t entry_cycles = 0U;
static uint32_t previous_exit_cycles = 0U;
static bool previous_exit_valid = false;

// Main loop only
static uint32_t isr_missing_cycles = 0U;
static uint32_t isr_entry_count_seen = 0U;
static uint32_t isr_last_seen_cycles = 0U;
static uint32_t reported_state = UZ_REALTIME_MONITOR_STATE_OK;

static bool is_ready = false;

static uint32_t read_cycle_counter(void);
static void start_cycle_counter(void);
static void publish_status(void);
static void check_control_interrupt_missing(uint32_t now_cycles);
static void report_state_change_on_uart(void);
static const char *error_code_name(uint32_t code);
#if UZ_REALTIME_MONITOR_TEST_HOOKS
static void busy_wait_cycles(uint32_t cycles);
#endif

void uz_realtime_monitor_init(float isr_period_s) {
    uz_assert(isr_period_s > 0.0f);
    uz_assert_false(is_ready);
    const float cpu_clock_hz = (float)XPAR_CPU_CORTEXR5_0_CPU_CLK_FREQ_HZ;
    const float period_cycles_f = cpu_clock_hz * isr_period_s;
    uz_assert(period_cycles_f < 2.0e9f); // the 32-bit cycle counter wraps after 8.6 s, periods above 4 s are not supported
    const uz_realtime_monitor_config_t config = {
        .period_cycles = (uint32_t)period_cycles_f,
        .main_loop_timeout_periods = uz_realtime_monitor_core_ms_to_periods(UZ_REALTIME_MONITOR_MAIN_LOOP_TIMEOUT_MS, isr_period_s),
        .overrun_trip_count = UZ_REALTIME_MONITOR_OVERRUN_TRIP_COUNT};
    uz_realtime_monitor_core_init(&core, config, main_loop_heartbeat);
    isr_missing_cycles = CPU_CYCLES_PER_MS * UZ_REALTIME_MONITOR_ISR_MISSING_MS;
    start_cycle_counter();
    isr_last_seen_cycles = read_cycle_counter();
    publish_status();
    is_ready = true;
}

void uz_realtime_monitor_print_configuration(void) {
    uz_assert(is_ready);
    uz_printf("RPU: Real-time monitor: on. Error state after %u ms without main loop (%u periods), %u consecutive ISR overruns (period %u cycles), %u ms without control interrupt\r\n",
              UZ_REALTIME_MONITOR_MAIN_LOOP_TIMEOUT_MS, core.config.main_loop_timeout_periods, UZ_REALTIME_MONITOR_OVERRUN_TRIP_COUNT,
              core.config.period_cycles, UZ_REALTIME_MONITOR_ISR_MISSING_MS);
}

void uz_realtime_monitor_isr_enter(void) {
    entry_cycles = read_cycle_counter();
    isr_entry_count++;
}

void uz_realtime_monitor_isr_exit(void) {
    uz_assert(is_ready); // call uz_realtime_monitor_init() in main.c after uz_SystemTime_init()
#if UZ_REALTIME_MONITOR_TEST_HOOKS
    busy_wait_cycles(uz_realtime_monitor_test_isr_load_cycles);
#endif
    const uint32_t exit_cycles = read_cycle_counter();
    if (rearm_requested) {
        uz_realtime_monitor_core_rearm(&core);
        rearm_requested = false;
    }
    uz_realtime_monitor_sample_t sample = {
        .heartbeat = main_loop_heartbeat,
        .isr_cycles = exit_cycles - entry_cycles,
        .free_cycles = UINT32_MAX};
    if (previous_exit_valid) {
        sample.free_cycles = entry_cycles - previous_exit_cycles;
    }
    previous_exit_cycles = exit_cycles;
    previous_exit_valid = true;
    const uz_realtime_monitor_action_t action = uz_realtime_monitor_core_evaluate(&core, sample);
    if (action == UZ_REALTIME_MONITOR_ACTION_TRIP) {
        ultrazohm_state_machine_request_error(core.status.error_code); // outputs off in this cycle, user control code skipped from the next one
    }
    publish_status();
}

void uz_realtime_monitor_main_loop_tick(void) {
    uz_assert(is_ready);
#if UZ_REALTIME_MONITOR_TEST_HOOKS
    while (uz_realtime_monitor_test_block_main_loop) {
        // bench test: the main loop hangs until the flag is cleared with the debugger
    }
#endif
    main_loop_heartbeat++;
    check_control_interrupt_missing(read_cycle_counter());
    report_state_change_on_uart();
}

void uz_realtime_monitor_rearm(void) {
    uz_assert(is_ready);
    rearm_requested = true; // the ISR owns the monitor state and applies the request at its next run
}

static void check_control_interrupt_missing(uint32_t now_cycles) {
    const uint32_t count = isr_entry_count;
    const platform_state_t state = ultrazohm_state_machine_get_state();
    const bool outputs_on = (state == running_state) || (state == control_state);
    if ((count != isr_entry_count_seen) || (!outputs_on)) {
        isr_entry_count_seen = count;
        isr_last_seen_cycles = now_cycles;
    } else if ((isr_missing_cycles != 0U) && ((now_cycles - isr_last_seen_cycles) >= isr_missing_cycles)) {
        ultrazohm_state_machine_request_error(UZ_ERROR_RT_CONTROL_INTERRUPT_MISSING); // outputs off before the slow print
        uz_printf("RPU: Real-time monitor: no control interrupt for %u ms while the outputs were on, error state (error code 0x%x)\r\n",
                  UZ_REALTIME_MONITOR_ISR_MISSING_MS, UZ_ERROR_RT_CONTROL_INTERRUPT_MISSING);
    } else {
        // waiting for the next control interrupt
    }
}

static void report_state_change_on_uart(void) {
    const uint32_t state = uz_realtime_monitor_status.state;
    if (state != reported_state) {
        if (state == UZ_REALTIME_MONITOR_STATE_TRIPPED) {
            const uint32_t code = uz_realtime_monitor_status.error_code;
            uz_printf("RPU: Real-time monitor: %s (error code 0x%x), outputs off. ISR_Control max %u of %u cycles, main loop gap max %u periods\r\n",
                      error_code_name(code), code, uz_realtime_monitor_status.isr_cycles_max, core.config.period_cycles,
                      uz_realtime_monitor_status.main_loop_gap_max);
        } else {
            uz_printf("RPU: Real-time monitor: re-armed\r\n");
        }
        reported_state = state;
    }
}

static const char *error_code_name(uint32_t code) {
    const char *name = "error";
    switch (code) {
    case UZ_ERROR_RT_MAIN_LOOP_STARVED:
        name = "main loop starved";
        break;
    case UZ_ERROR_RT_ISR_OVERRUN:
        name = "ISR overrun";
        break;
    case UZ_ERROR_RT_CONTROL_INTERRUPT_MISSING:
        name = "control interrupt missing";
        break;
    default:
        break;
    }
    return (name);
}

static void publish_status(void) {
    uz_realtime_monitor_status.state = core.status.state;
    uz_realtime_monitor_status.error_code = core.status.error_code;
    uz_realtime_monitor_status.trip_count = core.status.trip_count;
    uz_realtime_monitor_status.overrun_count = core.status.overrun_count;
    uz_realtime_monitor_status.isr_cycles_last = core.status.isr_cycles_last;
    uz_realtime_monitor_status.isr_cycles_max = core.status.isr_cycles_max;
    uz_realtime_monitor_status.free_cycles_min = core.status.free_cycles_min;
    uz_realtime_monitor_status.main_loop_gap_max = core.status.main_loop_gap_max;
}

// PMCCNTR of the Cortex-R5 performance monitor: one count per CPU cycle, read in one instruction without a bus access
static uint32_t read_cycle_counter(void) {
    uint32_t cycles = 0U;
    __asm__ volatile("mrc p15, 0, %0, c9, c13, 0" : "=r"(cycles));
    return (cycles);
}

// PMCR: E (bit 0) enables the counters, D (bit 3) cleared counts every cycle instead of every 64th. Only sets bits, so other users of the PMU keep working.
static void start_cycle_counter(void) {
    uint32_t pmcr = 0U;
    __asm__ volatile("mrc p15, 0, %0, c9, c12, 0" : "=r"(pmcr));
    pmcr = (pmcr | 0x1U) & ~0x8U;
    __asm__ volatile("mcr p15, 0, %0, c9, c12, 0" ::"r"(pmcr));
    const uint32_t cycle_counter_enable = 0x80000000U; // PMCNTENSET bit 31: cycle counter
    __asm__ volatile("mcr p15, 0, %0, c9, c12, 1" ::"r"(cycle_counter_enable));
    __asm__ volatile("isb" ::: "memory");
}

#if UZ_REALTIME_MONITOR_TEST_HOOKS
static void busy_wait_cycles(uint32_t cycles) {
    const uint32_t start = read_cycle_counter();
    while ((read_cycle_counter() - start) < cycles) {
        // bench test: artificial ISR load
    }
}
#endif

#else // UZ_REALTIME_MONITOR_ENABLE == 0: the hooks are empty

volatile uz_realtime_monitor_status_t uz_realtime_monitor_status = {.free_cycles_min = UINT32_MAX};

void uz_realtime_monitor_init(float isr_period_s) {
    (void)isr_period_s;
}

void uz_realtime_monitor_print_configuration(void) {
    uz_printf("RPU: Real-time monitor: off (UZ_REALTIME_MONITOR_ENABLE 0)\r\n");
}

void uz_realtime_monitor_isr_enter(void) {
}

void uz_realtime_monitor_isr_exit(void) {
}

void uz_realtime_monitor_main_loop_tick(void) {
}

void uz_realtime_monitor_rearm(void) {
}

#endif // UZ_REALTIME_MONITOR_ENABLE
