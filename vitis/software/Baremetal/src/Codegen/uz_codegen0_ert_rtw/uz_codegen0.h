/*
 * Academic License - for use in teaching, academic research, and meeting
 * course requirements at degree granting institutions only.  Not for
 * government, commercial, or other organizational use.
 *
 * File: uz_codegen0.h
 *
 * Code generated for Simulink model 'uz_codegen0'.
 *
 * Model version                  : 13.36
 * Simulink Coder version         : 26.2 (R2026b) 22-May-2026
 * C/C++ source code generated on : Wed Dec 16 13:46:44 2026
 *
 * Target selection: ert.tlc
 * Embedded hardware selection: ARM Compatible->ARM Cortex-R
 * Code generation objectives:
 *    1. Execution efficiency
 *    2. Traceability
 * Validation result: Passed (11), Warning (1), Error (0)
 */

#ifndef uz_codegen0_h_
#define uz_codegen0_h_
#ifndef uz_codegen0_COMMON_INCLUDES_
#define uz_codegen0_COMMON_INCLUDES_
#include <stdbool.h>
#include <stdint.h>
#include "complex_types.h"
#endif                                 /* uz_codegen0_COMMON_INCLUDES_ */

#include <string.h>

/* Forward declaration for rtModel */
typedef struct tag_RTM RT_MODEL;

/* Block signals and states (default storage) for system '<Root>' */
typedef struct {
  double MatrixConcatenate2[75];       /* '<S5>/Matrix Concatenate2' */
  double MatrixConcatenate1[25];       /* '<S5>/Matrix Concatenate1' */
  double MatrixMultiply1_DWORK4[4];    /* '<S4>/Matrix Multiply1' */
  double dv[75];
  double dv1[50];
  double lam[25];
  double dv2[25];
  double G[24];                        /* '<S5>/Ellipsis_Linearization' */
  double cTol[25];
  double MatrixMultiply1[12];          /* '<S5>/Matrix Multiply1' */
  double dv3[12];
  double rtb_MatrixMultiply1_m[12];
  double RLinv[9];
  double D[9];
  double H[9];
  double U[9];
  double TL[9];
  double Q[9];
  double R[9];
  double A[9];
  double Opt[6];
  double Rhs[6];
  double N[4];
  double MatrixMultiply2[4];           /* '<S4>/Matrix Multiply2' */
  double eps_0[4];
  double x[3];
  double dv4[3];
  double r[3];
  double tau[3];
  double work[3];
  double Add[2];                       /* '<S4>/Add' */
  double freq;                         /* '<S1>/MATLAB Function' */
  double ab;
  double a;
  double eps_0_c;
  double eps;
  double Gain;                         /* '<S8>/Gain' */
  double rtb_Add_k;
  double rtb_Add_c;
  double m_idx_1;
  double m_idx_0;
  double a_idx_1;
  double v_k_idx_1;
  double rtb_Minus1_idx_0;
  double rtb_MatrixMultiply4_idx_0;
  double rtb_Minus1_idx_1;
  double rtb_MatrixMultiply4_idx_1;
  double stopwatch_TimerSeed_tv_sec;
  double stopwatch_TimerSeed_tv_nsec;
  double rMin;
  double Xnorm0;
  double cMin;
  double cVal;
  double t;
  double z;
  double z_idx_0;
  double z_idx_1;
  double z_idx_2;
  double xnorm;
  double d;
  double RLinv_b;
  double RLinv_p;
  double scale;
  double absxk;
  double t_c;
  double temp;
  double c;
  int32_t iC[25];
  int32_t i;
  int32_t i_f;
  int32_t i1;
  int32_t m_idx_0_tmp;
  int32_t rtb_MatrixMultiply1_tmp;
  int32_t nA;
  int32_t tmp;
  int32_t iSave;
  int32_t exponent;
  int32_t b_exponent;
  bool iA[25];                         /* '<S1>/MATLAB Function' */
  bool freq_not_empty;                 /* '<S1>/MATLAB Function' */
} DW;

/* Constant parameters (default storage) */
typedef struct {
  /* Expression: [-sqrt(3)/2, 0, sqrt(3)/2, sqrt(3)/2, 0, -sqrt(3)/2; 0.5, 1, 0.5, -0.5, -1, -0.5]'
   * Referenced by: '<S1>/G_h_ab'
   */
  double G_h_ab_Value[12];

  /* Expression: eye(2)
   * Referenced by: '<S4>/Constant'
   */
  double Constant_Value[4];
} ConstP;

/* External inputs (root inport signals with default storage) */
typedef struct {
  double A_d[4];                       /* '<Root>/A_d' */
  double B_d[4];                       /* '<Root>/B_d' */
  double e_d[2];                       /* '<Root>/e_d' */
  double i_dq[2];                      /* '<Root>/i_dq' */
  double u_dq_1k[2];                   /* '<Root>/u_dq_1k' */
  double eps_el;                       /* '<Root>/eps_el' */
  double omega_el;                     /* '<Root>/omega_el' */
  double u_DC;                         /* '<Root>/u_DC' */
  double sampling_duration;            /* '<Root>/sampling_duration' */
  double i_sg;                         /* '<Root>/i_sg' */
  double u_dq_cand[2];                 /* '<Root>/u_dq_cand' */
} ExtU;

/* External outputs (root outports fed by signals with default storage) */
typedef struct {
  double u_dq_S[2];                    /* '<Root>/u_dq_S' */
  double slack;                        /* '<Root>/slack' */
} ExtY;

/* Real-time Model Data Structure */
struct tag_RTM {
  ExtU *inputs;
  ExtY *outputs;
  DW *dwork;
};

/* Constant parameters (default storage) */
extern const ConstP rtConstP;

/* Model entry point functions */
extern void uz_codegen0_initialize(RT_MODEL *const rtM);
extern void uz_codegen0_step(RT_MODEL *const rtM);

/*-
 * The generated code includes comments that allow you to trace directly
 * back to the appropriate location in the model.  The basic format
 * is <system>/block_name, where system is the system number (uniquely
 * assigned by Simulink) and block_name is the name of the block.
 *
 * Note that this particular code originates from a subsystem build,
 * and has its own system numbers different from the parent model.
 * Refer to the system hierarchy for this subsystem below, and use the
 * MATLAB hilite_system command to trace the generated code back
 * to the parent model.  For example,
 *
 * hilite_system('uz_codegen/uz_codegen0')    - opens subsystem uz_codegen/uz_codegen0
 * hilite_system('uz_codegen/uz_codegen0/Kp') - opens and selects block Kp
 *
 * Here is the system hierarchy for this model
 *
 * '<Root>' : 'uz_codegen'
 * '<S1>'   : 'uz_codegen/uz_codegen0'
 * '<S2>'   : 'uz_codegen/uz_codegen0/Digital_Ctrl_Delay_Compensation'
 * '<S3>'   : 'uz_codegen/uz_codegen0/MATLAB Function'
 * '<S4>'   : 'uz_codegen/uz_codegen0/Subsystem'
 * '<S5>'   : 'uz_codegen/uz_codegen0/Subsystem1'
 * '<S6>'   : 'uz_codegen/uz_codegen0/Subsystem1/Ellipsis_Linearization'
 * '<S7>'   : 'uz_codegen/uz_codegen0/Subsystem1/Q_ab_dq'
 * '<S8>'   : 'uz_codegen/uz_codegen0/Subsystem1/Q_ab_dq1'
 */
#endif                                 /* uz_codegen0_h_ */

/*
 * File trailer for generated code.
 *
 * [EOF]
 */
