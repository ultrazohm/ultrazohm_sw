#ifndef UZ_ERROR_CODE_H
#define UZ_ERROR_CODE_H

/**
 * @file uz_error_code.h
 * @brief Error codes of the UltraZohm: what caused the error state.
 *
 * Schema: a 16-bit code, high byte = category, low byte = cause within the category.
 *
 * - The code names the cause, not the reaction. Today every code leads to the error state
 *   (outputs off, see the R5 state machine docs). A module that knows more (which phase, which card,
 *   the measured value) keeps that in its own status; the code only identifies the cause.
 * - ``UZ_ERROR_NONE`` means no error.
 * - 0x01xx is raised by the platform. 0x02xx to 0x05xx are reserved for the application error handling
 *   of issue #132 and the hardware supervision of issue #43; the platform does not raise them yet.
 * - 0x8000 and above are free for user applications (``UZ_ERROR_USER_BASE``).
 * - JavaScope transports the code as ``float`` (``JSSD_FLOAT_Error_Code``), which is exact below 2^24,
 *   so 16-bit codes are safe. XCP reads the code as ``uint32_t``.
 */
typedef enum {
    UZ_ERROR_NONE = 0x0000U,

    // 0x01xx: software and real-time, raised by the platform
    UZ_ERROR_RT_MAIN_LOOP_STARVED = 0x0101U,         // no main-loop iteration for UZ_REALTIME_MONITOR_MAIN_LOOP_TIMEOUT_MS
    UZ_ERROR_RT_ISR_OVERRUN = 0x0102U,               // ISR_Control took a full control period, UZ_REALTIME_MONITOR_OVERRUN_TRIP_COUNT times in a row
    UZ_ERROR_RT_CONTROL_INTERRUPT_MISSING = 0x0103U, // no control interrupt for UZ_REALTIME_MONITOR_ISR_MISSING_MS while the outputs were on
    UZ_ERROR_SW_SET_ERROR = 0x0110U,                 // ultrazohm_state_machine_set_error(true) was called (assertion callback, My_Button_1)

    // 0x02xx: electrical limits (application, issue #132)
    UZ_ERROR_EL_OVERCURRENT = 0x0201U,
    UZ_ERROR_EL_DC_LINK_OVERVOLTAGE = 0x0202U,
    UZ_ERROR_EL_DC_LINK_UNDERVOLTAGE = 0x0203U,
    UZ_ERROR_EL_OVERTEMPERATURE = 0x0204U, // power stage
    UZ_ERROR_EL_PHASE_LOSS = 0x0205U,
    UZ_ERROR_EL_GROUND_FAULT = 0x0206U,
    UZ_ERROR_EL_GATE_DRIVER_FAULT = 0x0207U,

    // 0x03xx: mechanical limits (application, issue #132)
    UZ_ERROR_MECH_OVERSPEED = 0x0301U,
    UZ_ERROR_MECH_OVERTORQUE = 0x0302U,
    UZ_ERROR_MECH_OVERTEMPERATURE = 0x0303U, // machine
    UZ_ERROR_MECH_POSITION_SENSOR = 0x0304U, // encoder or resolver lost or implausible

    // 0x04xx: measurement and communication (application, issue #132)
    UZ_ERROR_IO_ADC = 0x0401U,
    UZ_ERROR_IO_SENSOR_INTERFACE = 0x0402U,
    UZ_ERROR_IO_HOST_COMMUNICATION_LOST = 0x0403U,

    // 0x05xx: hardware supervision (watchdog and PL safety master, issue #43)
    UZ_ERROR_HW_WATCHDOG = 0x0501U,
    UZ_ERROR_HW_ADAPTER_CARD_PROTECTION = 0x0502U,

    // 0x80xx to 0xFFxx: user applications
    UZ_ERROR_USER_BASE = 0x8000U
} uz_error_code_t;

#endif // UZ_ERROR_CODE_H
