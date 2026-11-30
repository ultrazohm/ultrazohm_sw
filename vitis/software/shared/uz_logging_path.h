/******************************************************************************
 * uz_logging_path.h
 *
 * ONE switch for the data logging path of both processors. It lives in the
 * shared folder, so the R5 (Baremetal) and the A53 (FreeRTOS) application
 * always agree as long as both are rebuilt and flashed together.
 *
 *   UZ_LOGGING_PATH_JAVASCOPE  JavaScope: R5 JavaScope_update() -> OCM -> A53
 *                              TCP server -> JavaScope GUI
 *   UZ_LOGGING_PATH_XCP        XCP ("Option Z"): XCPlite engine on the R5 ->
 *                              OCM -> A53 UDP gateway -> CANape / xcp_poll.py
 *
 * Change UZ_LOGGING_PATH below, then rebuild and flash BOTH applications.
 * The R5 publishes its setting in the OCM at boot (APU_RPU_shared.h); the A53
 * prints a warning on the serial console if the two builds disagree.
 *
 * The switches the code uses are derived from this value:
 *   UZ_XCP_ENABLE (below)   : the XCP code of both applications
 *   FreeRTOS/defines.h      : LOGGING_PATH_JAVASCOPE, LOGGING_PATH_XCP_R5_GATEWAY
 ******************************************************************************/
#ifndef UZ_LOGGING_PATH_H_
#define UZ_LOGGING_PATH_H_

#define UZ_LOGGING_PATH_JAVASCOPE 1
#define UZ_LOGGING_PATH_XCP       2

/* <<< select the logging path here >>> */
#define UZ_LOGGING_PATH UZ_LOGGING_PATH_XCP

#if (UZ_LOGGING_PATH != UZ_LOGGING_PATH_JAVASCOPE) && (UZ_LOGGING_PATH != UZ_LOGGING_PATH_XCP)
#error "uz_logging_path.h: UZ_LOGGING_PATH must be UZ_LOGGING_PATH_JAVASCOPE or UZ_LOGGING_PATH_XCP"
#endif

/* 1 in an XCP build. Each XCP source file compiles only with UZ_XCP_ENABLE 1
 * (R5: uz/uz_xcp and third_party/xcplite, A53: sw/xcp_gateway, shared:
 * uz_ocmRing.c, uz_xcp_frame.c and uz_xcp_ocm.c), so a JavaScope build does not
 * contain the XCP code. The unit tests (TEST) always compile it, as
 * uz_global_configuration.h enables every module for the tests. */
#if (UZ_LOGGING_PATH == UZ_LOGGING_PATH_XCP) || defined(TEST)
#define UZ_XCP_ENABLE 1
#else
#define UZ_XCP_ENABLE 0
#endif

#endif /* UZ_LOGGING_PATH_H_ */
