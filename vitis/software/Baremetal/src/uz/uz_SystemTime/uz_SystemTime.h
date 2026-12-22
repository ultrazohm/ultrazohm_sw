#ifndef UZ_SYSTEMTIME_H_
#define UZ_SYSTEMTIME_H_

#include <stdint.h>
#include <stdbool.h>

void uz_SystemTime_init();
void uz_SystemTime_ISR_Tic(); // start the stopwatch
void uz_SystemTime_ISR_Toc(); // stop the stopwatch

/**
 * @brief Checks if ISR_Control leaves the main loop enough time to run. Call it in ISR_Control after uz_SystemTime_ISR_Tic().
 *        ISR_Control has to leave the main loop UZ_ISR_MIN_MAIN_LOOP_TIME_US (uz_global_configuration.h) of every ISR period.
 *
 * @param isr_period_s Calculated period of ISR_Control in seconds, e.g., Global_Data.av.isr_samplerate_s
 * @return true if the measured execution time of ISR_Control left the main loop less than this time in each of the last 10 cycles, false otherwise
 */
bool uz_SystemTime_IsrStarvesMainLoop(float isr_period_s);

/**
 * @brief Prints one line with the execution time of ISR_Control after uz_SystemTime_IsrStarvesMainLoop() started to return true, at most one line every 5 s. Call it in the main loop, not in the ISR.
 */
void uz_SystemTime_PrintIsrStarvation(void);

// Getter functions
float uz_SystemTime_GetIsrPeriodInUs();
float uz_SystemTime_GetIsrExectionTimeInUs();
uint64_t uz_SystemTime_GetInterruptCounter();
uint64_t uz_SystemTime_GetIsrStartTicks(void); // timer value at the start of the current (or last) ISR, in ticks of UZ_AXI_TIMER_CLOCK_FREQ
uint64_t uz_SystemTime_GetUptimeInUs();
unsigned int uz_SystemTime_GetUptimeInMs();
unsigned int uz_SystemTime_GetUptimeInSec();
unsigned int uz_SystemTime_GetUptimeInMin();
float uz_SystemTime_GetGlobalTimeInSec();

#endif