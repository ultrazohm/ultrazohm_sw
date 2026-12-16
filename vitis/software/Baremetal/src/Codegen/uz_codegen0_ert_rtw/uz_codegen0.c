/*
 * Academic License - for use in teaching, academic research, and meeting
 * course requirements at degree granting institutions only.  Not for
 * government, commercial, or other organizational use.
 *
 * File: uz_codegen0.c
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

#include "uz_codegen0.h"
#include "coder_posix_time.h"
#include <stdint.h>
#include <stdbool.h>
#include <math.h>
#include <string.h>

extern void rt_invd2x2(const double u[4], double y[4]);
extern double rt_roundd(double u);
extern double rt_hypotd(double u0, double u1);

/* Forward declaration for local functions */
static void tic(double *tstart_tv_sec, double *tstart_tv_nsec, DW *rtDW);
static double norm(const double x[3]);
static double toc(double tstart_tv_sec, double tstart_tv_nsec, DW *rtDW);
static double xnrm2(int32_t n, const double x[9], int32_t ix0, DW *rtDW);
static void xgemv(int32_t m, int32_t n, const double A[9], int32_t ia0, const
                  double x[9], int32_t ix0, double y[3], DW *rtDW);
static void xgerc(int32_t m, int32_t n, double alpha1, int32_t ix0, const double
                  y[3], double A[9], int32_t ia0, DW *rtDW);
static double KWIKfactor(const double Ac[75], const int32_t iC[25], int32_t nA,
  const double Linv[9], double RLinv[9], double D[9], double H[9], int32_t n, DW
  *rtDW);
static void DropConstraint(int32_t kDrop, bool iA[25], int32_t *nA, int32_t iC
  [25]);
static void qpkwik(const double f[3], const double Ac[75], const double b[25],
                   bool iA[25], int32_t maxiter, double FeasTol, double x[3],
                   double lambda[25], int32_t *status, DW *rtDW);
void rt_invd2x2(const double u[4], double y[4])
{
  if (fabs(u[1]) > fabs(u[0])) {
    double r;
    double t;
    r = u[0] / u[1];
    t = 1.0 / (r * u[3] - u[2]);
    y[0] = u[3] / u[1] * t;
    y[1] = -t;
    y[2] = -u[2] / u[1] * t;
    y[3] = r * t;
  } else {
    double r;
    double t;
    r = u[1] / u[0];
    t = 1.0 / (u[3] - r * u[2]);
    y[0] = u[3] / u[0] * t;
    y[1] = -r * t;
    y[2] = -u[2] / u[0] * t;
    y[3] = t;
  }
}

/* Function for MATLAB Function: '<S1>/MATLAB Function' */
static void tic(double *tstart_tv_sec, double *tstart_tv_nsec, DW *rtDW)
{
  coderTimespec origTimespec;
  if (!rtDW->freq_not_empty) {
    rtDW->freq_not_empty = true;
    coderInitTimeFunctions(&rtDW->freq);
  }

  coderTimeClockGettimeMonotonic(&origTimespec, rtDW->freq);
  *tstart_tv_sec = origTimespec.tv_sec;
  *tstart_tv_nsec = origTimespec.tv_nsec;
}

double rt_roundd(double u)
{
  double y;
  if (fabs(u) < 4.503599627370496E+15) {
    if (u >= 0.5) {
      y = floor(u + 0.5);
    } else if (u > -0.5) {
      y = 0.0;
    } else {
      y = ceil(u - 0.5);
    }
  } else {
    y = u;
  }

  return y;
}

/* Function for MATLAB Function: '<S1>/MATLAB Function' */
static double norm(const double x[3])
{
  double absxk;
  double scale;
  double t;
  double y;
  scale = 3.312168642111238E-170;
  absxk = fabs(x[0]);
  if (absxk > 3.312168642111238E-170) {
    y = 1.0;
    scale = absxk;
  } else {
    t = absxk / 3.312168642111238E-170;
    y = t * t;
  }

  absxk = fabs(x[1]);
  if (absxk > scale) {
    t = scale / absxk;
    y = y * t * t + 1.0;
    scale = absxk;
  } else {
    t = absxk / scale;
    y += t * t;
  }

  absxk = fabs(x[2]);
  if (absxk > scale) {
    t = scale / absxk;
    y = y * t * t + 1.0;
    scale = absxk;
  } else {
    t = absxk / scale;
    y += t * t;
  }

  return scale * sqrt(y);
}

/* Function for MATLAB Function: '<S1>/MATLAB Function' */
static double toc(double tstart_tv_sec, double tstart_tv_nsec, DW *rtDW)
{
  coderTimespec origTimespec;
  if (!rtDW->freq_not_empty) {
    rtDW->freq_not_empty = true;
    coderInitTimeFunctions(&rtDW->freq);
  }

  coderTimeClockGettimeMonotonic(&origTimespec, rtDW->freq);
  return (origTimespec.tv_nsec - tstart_tv_nsec) / 1.0E+9 + (origTimespec.tv_sec
    - tstart_tv_sec);
}

/* Function for MATLAB Function: '<S1>/MATLAB Function' */
static double xnrm2(int32_t n, const double x[9], int32_t ix0, DW *rtDW)
{
  double y;
  int32_t k;
  int32_t kend;
  y = 0.0;
  if (n >= 1) {
    if (n == 1) {
      y = fabs(x[ix0 - 1]);
    } else {
      rtDW->scale = 3.312168642111238E-170;
      kend = ix0 + n;
      for (k = ix0; k < kend; k++) {
        rtDW->absxk = fabs(x[k - 1]);
        if (rtDW->absxk > rtDW->scale) {
          rtDW->t_c = rtDW->scale / rtDW->absxk;
          y = y * rtDW->t_c * rtDW->t_c + 1.0;
          rtDW->scale = rtDW->absxk;
        } else {
          rtDW->t_c = rtDW->absxk / rtDW->scale;
          y += rtDW->t_c * rtDW->t_c;
        }
      }

      y = rtDW->scale * sqrt(y);
    }
  }

  return y;
}

double rt_hypotd(double u0, double u1)
{
  double a;
  double b;
  double y;
  a = fabs(u0);
  b = fabs(u1);
  if (a < b) {
    a /= b;
    y = sqrt(a * a + 1.0) * b;
  } else if (a > b) {
    b /= a;
    y = sqrt(b * b + 1.0) * a;
  } else {
    y = a * 1.4142135623730951;
  }

  return y;
}

/* Function for MATLAB Function: '<S1>/MATLAB Function' */
static void xgemv(int32_t m, int32_t n, const double A[9], int32_t ia0, const
                  double x[9], int32_t ix0, double y[3], DW *rtDW)
{
  int32_t b;
  int32_t b_iy;
  int32_t d;
  int32_t ia;
  if ((m != 0) && (n != 0)) {
    if (n - 1 >= 0) {
      memset(&y[0], 0, (uint32_t)n * sizeof(double));
    }

    b = (n - 1) * 3 + ia0;
    for (b_iy = ia0; b_iy <= b; b_iy += 3) {
      rtDW->c = 0.0;
      d = b_iy + m;
      for (ia = b_iy; ia < d; ia++) {
        rtDW->c += x[((ix0 + ia) - b_iy) - 1] * A[ia - 1];
      }

      ia = (b_iy - ia0) / 3;
      y[ia] += rtDW->c;
    }
  }
}

/* Function for MATLAB Function: '<S1>/MATLAB Function' */
static void xgerc(int32_t m, int32_t n, double alpha1, int32_t ix0, const double
                  y[3], double A[9], int32_t ia0, DW *rtDW)
{
  int32_t b;
  int32_t ijA;
  int32_t j;
  int32_t jA;
  if (alpha1 != 0.0) {
    jA = ia0;
    for (j = 0; j < n; j++) {
      rtDW->temp = y[j];
      if (rtDW->temp != 0.0) {
        rtDW->temp *= alpha1;
        b = m + jA;
        for (ijA = jA; ijA < b; ijA++) {
          A[ijA - 1] += A[((ix0 + ijA) - jA) - 1] * rtDW->temp;
        }
      }

      jA += 3;
    }
  }
}

/* Function for MATLAB Function: '<S1>/MATLAB Function' */
static double KWIKfactor(const double Ac[75], const int32_t iC[25], int32_t nA,
  const double Linv[9], double RLinv[9], double D[9], double H[9], int32_t n, DW
  *rtDW)
{
  double factorStatus;
  int32_t b_coltop;
  int32_t b_lastv;
  int32_t coltop;
  int32_t exitg1;
  int32_t ii;
  int32_t k_i;
  int32_t knt;
  int32_t qY;
  factorStatus = 1.0;
  memset(&RLinv[0], 0, 9U * sizeof(double));
  for (k_i = 0; k_i < nA; k_i++) {
    b_lastv = iC[k_i];
    rtDW->RLinv_b = 0.0;
    rtDW->xnorm = 0.0;
    rtDW->RLinv_p = 0.0;
    for (b_coltop = 0; b_coltop < 3; b_coltop++) {
      rtDW->d = Ac[(25 * b_coltop + b_lastv) - 1];
      rtDW->RLinv_b += Linv[3 * b_coltop] * rtDW->d;
      rtDW->xnorm += Linv[3 * b_coltop + 1] * rtDW->d;
      rtDW->RLinv_p += Linv[3 * b_coltop + 2] * rtDW->d;
    }

    RLinv[3 * k_i + 2] = rtDW->RLinv_p;
    RLinv[3 * k_i + 1] = rtDW->xnorm;
    RLinv[3 * k_i] = rtDW->RLinv_b;
  }

  memcpy(&rtDW->A[0], &RLinv[0], 9U * sizeof(double));
  rtDW->work[0] = 0.0;
  rtDW->work[1] = 0.0;
  rtDW->work[2] = 0.0;
  for (k_i = 0; k_i < 3; k_i++) {
    ii = k_i * 3 + k_i;
    if (k_i + 1 < 3) {
      rtDW->RLinv_b = rtDW->A[ii];
      b_lastv = ii + 2;
      rtDW->tau[k_i] = 0.0;
      rtDW->xnorm = xnrm2(2 - k_i, rtDW->A, ii + 2, rtDW);
      if (rtDW->xnorm != 0.0) {
        rtDW->xnorm = rt_hypotd(rtDW->A[ii], rtDW->xnorm);
        if (rtDW->A[ii] >= 0.0) {
          rtDW->xnorm = -rtDW->xnorm;
        }

        if (fabs(rtDW->xnorm) < 1.0020841800044864E-292) {
          knt = 0;
          coltop = (ii - k_i) + 3;
          do {
            knt++;
            for (b_coltop = b_lastv; b_coltop <= coltop; b_coltop++) {
              rtDW->A[b_coltop - 1] *= 9.9792015476736E+291;
            }

            rtDW->xnorm *= 9.9792015476736E+291;
            rtDW->RLinv_b *= 9.9792015476736E+291;
          } while ((fabs(rtDW->xnorm) < 1.0020841800044864E-292) && (knt < 20));

          rtDW->xnorm = rt_hypotd(rtDW->RLinv_b, xnrm2(2 - k_i, rtDW->A, ii + 2,
            rtDW));
          if (rtDW->RLinv_b >= 0.0) {
            rtDW->xnorm = -rtDW->xnorm;
          }

          rtDW->tau[k_i] = (rtDW->xnorm - rtDW->RLinv_b) / rtDW->xnorm;
          rtDW->RLinv_b = 1.0 / (rtDW->RLinv_b - rtDW->xnorm);
          for (b_coltop = b_lastv; b_coltop <= coltop; b_coltop++) {
            rtDW->A[b_coltop - 1] *= rtDW->RLinv_b;
          }

          for (b_lastv = 0; b_lastv < knt; b_lastv++) {
            rtDW->xnorm *= 1.0020841800044864E-292;
          }

          rtDW->RLinv_b = rtDW->xnorm;
        } else {
          rtDW->tau[k_i] = (rtDW->xnorm - rtDW->A[ii]) / rtDW->xnorm;
          rtDW->RLinv_b = 1.0 / (rtDW->A[ii] - rtDW->xnorm);
          b_coltop = (ii - k_i) + 3;
          for (knt = b_lastv; knt <= b_coltop; knt++) {
            rtDW->A[knt - 1] *= rtDW->RLinv_b;
          }

          rtDW->RLinv_b = rtDW->xnorm;
        }
      }

      rtDW->A[ii] = rtDW->RLinv_b;
      rtDW->xnorm = rtDW->A[ii];
      rtDW->A[ii] = 1.0;
      if (rtDW->tau[k_i] != 0.0) {
        b_lastv = 3 - k_i;
        knt = (ii - k_i) + 2;
        while ((b_lastv > 0) && (rtDW->A[knt] == 0.0)) {
          b_lastv--;
          knt--;
        }

        knt = 2 - k_i;
        while (knt > 0) {
          b_coltop = ((knt - 1) * 3 + ii) + 3;
          coltop = b_coltop;
          do {
            exitg1 = 0;
            if (coltop + 1 <= b_coltop + b_lastv) {
              if (rtDW->A[coltop] != 0.0) {
                exitg1 = 1;
              } else {
                coltop++;
              }
            } else {
              knt--;
              exitg1 = 2;
            }
          } while (exitg1 == 0);

          if (exitg1 == 1) {
            break;
          }
        }
      } else {
        b_lastv = 0;
        knt = 0;
      }

      if (b_lastv > 0) {
        xgemv(b_lastv, knt, rtDW->A, ii + 4, rtDW->A, ii + 1, rtDW->work, rtDW);
        xgerc(b_lastv, knt, -rtDW->tau[k_i], ii + 1, rtDW->work, rtDW->A, ii + 4,
              rtDW);
      }

      rtDW->A[ii] = rtDW->xnorm;
    } else {
      rtDW->tau[2] = 0.0;
    }
  }

  for (k_i = 0; k_i < 3; k_i++) {
    for (ii = 0; ii <= k_i; ii++) {
      rtDW->R[ii + 3 * k_i] = rtDW->A[3 * k_i + ii];
    }

    for (ii = k_i + 2; ii < 4; ii++) {
      rtDW->R[(ii + 3 * k_i) - 1] = 0.0;
    }

    rtDW->work[k_i] = 0.0;
  }

  for (k_i = 2; k_i >= 0; k_i--) {
    b_lastv = k_i * 3 + k_i;
    if (k_i + 1 < 3) {
      rtDW->A[b_lastv] = 1.0;
      if (rtDW->tau[k_i] != 0.0) {
        knt = 3 - k_i;
        b_coltop = (b_lastv - k_i) + 2;
        while ((knt > 0) && (rtDW->A[b_coltop] == 0.0)) {
          knt--;
          b_coltop--;
        }

        b_coltop = 2 - k_i;
        while (b_coltop > 0) {
          coltop = ((b_coltop - 1) * 3 + b_lastv) + 3;
          ii = coltop;
          do {
            exitg1 = 0;
            if (ii + 1 <= coltop + knt) {
              if (rtDW->A[ii] != 0.0) {
                exitg1 = 1;
              } else {
                ii++;
              }
            } else {
              b_coltop--;
              exitg1 = 2;
            }
          } while (exitg1 == 0);

          if (exitg1 == 1) {
            break;
          }
        }
      } else {
        knt = 0;
        b_coltop = 0;
      }

      if (knt > 0) {
        xgemv(knt, b_coltop, rtDW->A, b_lastv + 4, rtDW->A, b_lastv + 1,
              rtDW->work, rtDW);
        xgerc(knt, b_coltop, -rtDW->tau[k_i], b_lastv + 1, rtDW->work, rtDW->A,
              b_lastv + 4, rtDW);
      }

      b_coltop = (b_lastv - k_i) + 3;
      for (knt = b_lastv + 2; knt <= b_coltop; knt++) {
        rtDW->A[knt - 1] *= -rtDW->tau[k_i];
      }
    }

    rtDW->A[b_lastv] = 1.0 - rtDW->tau[k_i];
    for (knt = 0; knt < k_i; knt++) {
      rtDW->A[(b_lastv - knt) - 1] = 0.0;
    }
  }

  for (k_i = 0; k_i < 3; k_i++) {
    rtDW->Q[3 * k_i] = rtDW->A[3 * k_i];
    b_lastv = 3 * k_i + 1;
    rtDW->Q[b_lastv] = rtDW->A[b_lastv];
    b_lastv = 3 * k_i + 2;
    rtDW->Q[b_lastv] = rtDW->A[b_lastv];
  }

  k_i = 0;
  do {
    exitg1 = 0;
    if (k_i <= nA - 1) {
      if (fabs(rtDW->R[3 * k_i + k_i]) < 1.0E-12) {
        factorStatus = -2.0;
        exitg1 = 1;
      } else {
        k_i++;
      }
    } else {
      for (k_i = 0; k_i < n; k_i++) {
        for (ii = 0; ii < n; ii++) {
          rtDW->TL[k_i + 3 * ii] = (Linv[3 * k_i + 1] * rtDW->Q[3 * ii + 1] +
            Linv[3 * k_i] * rtDW->Q[3 * ii]) + Linv[3 * k_i + 2] * rtDW->Q[3 *
            ii + 2];
        }
      }

      memset(&RLinv[0], 0, 9U * sizeof(double));
      for (k_i = nA; k_i >= 1; k_i--) {
        b_coltop = (k_i - 1) * 3;
        knt = (k_i + b_coltop) - 1;
        RLinv[knt] = 1.0;
        for (ii = k_i; ii <= nA; ii++) {
          coltop = ((ii - 1) * 3 + k_i) - 1;
          RLinv[coltop] /= rtDW->R[knt];
        }

        if (k_i > 1) {
          for (ii = 0; ii <= k_i - 2; ii++) {
            for (b_lastv = k_i; b_lastv <= nA; b_lastv++) {
              knt = (b_lastv - 1) * 3;
              coltop = knt + ii;
              RLinv[coltop] -= RLinv[(knt + k_i) - 1] * rtDW->R[b_coltop + ii];
            }
          }
        }
      }

      for (k_i = 0; k_i < n; k_i++) {
        if (k_i + 1 <= n) {
          if (nA > 2147483646) {
            qY = INT32_MAX;
          } else {
            qY = nA + 1;
          }
        }

        for (ii = k_i + 1; ii <= n; ii++) {
          b_coltop = (ii - 1) * 3 + k_i;
          H[b_coltop] = 0.0;
          for (b_lastv = qY; b_lastv <= n; b_lastv++) {
            knt = (b_lastv - 1) * 3;
            H[b_coltop] -= rtDW->TL[(knt + ii) - 1] * rtDW->TL[knt + k_i];
          }

          H[(ii + 3 * k_i) - 1] = H[b_coltop];
        }
      }

      for (k_i = 0; k_i < nA; k_i++) {
        for (ii = 0; ii < n; ii++) {
          b_coltop = 3 * k_i + ii;
          D[b_coltop] = 0.0;
          for (b_lastv = k_i + 1; b_lastv <= nA; b_lastv++) {
            knt = (b_lastv - 1) * 3;
            D[b_coltop] += rtDW->TL[knt + ii] * RLinv[knt + k_i];
          }
        }
      }

      exitg1 = 1;
    }
  } while (exitg1 == 0);

  return factorStatus;
}

/* Function for MATLAB Function: '<S1>/MATLAB Function' */
static void DropConstraint(int32_t kDrop, bool iA[25], int32_t *nA, int32_t iC
  [25])
{
  int32_t i;
  if (kDrop > 0) {
    iA[iC[kDrop - 1] - 1] = false;
    if (kDrop < *nA) {
      int32_t b;
      if (*nA < -2147483647) {
        i = INT32_MIN;
      } else {
        i = *nA - 1;
      }

      b = i + 1;
      for (i = kDrop; i < b; i++) {
        iC[i - 1] = iC[i];
      }
    }

    iC[*nA - 1] = 0;
    if (*nA < -2147483647) {
      *nA = INT32_MIN;
    } else {
      (*nA)--;
    }
  }
}

/* Function for MATLAB Function: '<S1>/MATLAB Function' */
static void qpkwik(const double f[3], const double Ac[75], const double b[25],
                   bool iA[25], int32_t maxiter, double FeasTol, double x[3],
                   double lambda[25], int32_t *status, DW *rtDW)
{
  int32_t U_tmp;
  int32_t i;
  int32_t iC;
  int32_t tmp;
  bool ColdReset;
  bool DualFeasible;
  bool cTolComputed;
  static const double d[9] = { 0.7071067811865475, 0.0, 0.0, 0.0,
    0.7071067811865475, 0.0, 0.0, 0.0, 6.7108864E+7 };

  static const double Hinv[9] = { 0.4999999999999999, 0.0, 0.0, 0.0,
    0.4999999999999999, 0.0, 0.0, 0.0, 4.503599627370496E+15 };

  int32_t exitg1;
  int32_t exitg3;
  bool guard1;
  bool guard2;
  tic(&rtDW->stopwatch_TimerSeed_tv_sec, &rtDW->stopwatch_TimerSeed_tv_nsec,
      rtDW);
  x[0] = 0.0;
  x[1] = 0.0;
  x[2] = 0.0;
  *status = 1;
  rtDW->r[0] = 0.0;
  rtDW->r[1] = 0.0;
  rtDW->r[2] = 0.0;
  rtDW->rMin = 0.0;
  cTolComputed = false;
  for (i = 0; i < 25; i++) {
    lambda[i] = 0.0;
    rtDW->cTol[i] = 1.0;
    rtDW->iC[i] = 0;
  }

  rtDW->nA = 0;
  for (rtDW->tmp = 0; rtDW->tmp < 25; rtDW->tmp++) {
    if (iA[rtDW->tmp]) {
      rtDW->nA++;
      rtDW->iC[rtDW->nA - 1] = rtDW->tmp + 1;
    }
  }

  guard1 = false;
  if (rtDW->nA > 0) {
    for (i = 0; i < 6; i++) {
      rtDW->Opt[i] = 0.0;
    }

    rtDW->Rhs[0] = f[0];
    rtDW->Rhs[3] = 0.0;
    rtDW->Rhs[1] = f[1];
    rtDW->Rhs[4] = 0.0;
    rtDW->Rhs[2] = f[2];
    rtDW->Rhs[5] = 0.0;
    DualFeasible = false;
    rtDW->tmp = (int32_t)rt_roundd(0.3 * (double)rtDW->nA);
    if (rtDW->tmp <= 5) {
      rtDW->tmp = 5;
    }

    ColdReset = false;
    do {
      exitg3 = 0;
      if (!DualFeasible && (rtDW->nA > 0) && (*status <= maxiter)) {
        toc(rtDW->stopwatch_TimerSeed_tv_sec, rtDW->stopwatch_TimerSeed_tv_nsec,
            rtDW);
        rtDW->Xnorm0 = KWIKfactor(Ac, rtDW->iC, rtDW->nA, d, rtDW->RLinv,
          rtDW->D, rtDW->H, 3, rtDW);
        if (rtDW->Xnorm0 < 0.0) {
          if (ColdReset) {
            *status = -2;
            exitg3 = 2;
          } else {
            rtDW->nA = 0;
            memset(&rtDW->iC[0], 0, 25U * sizeof(int32_t));
            for (i = 0; i < 25; i++) {
              iA[i] = false;
            }

            ColdReset = true;
          }
        } else {
          for (i = 0; i < rtDW->nA; i++) {
            if (i + 1 > 2147483644) {
              iC = INT32_MAX;
            } else {
              iC = i + 4;
            }

            rtDW->Rhs[iC - 1] = b[rtDW->iC[i] - 1];
            for (rtDW->iSave = i + 1; rtDW->iSave <= rtDW->nA; rtDW->iSave++) {
              U_tmp = (3 * i + rtDW->iSave) - 1;
              rtDW->U[U_tmp] = 0.0;
              for (iC = 0; iC < rtDW->nA; iC++) {
                rtDW->U[U_tmp] += rtDW->RLinv[(3 * iC + rtDW->iSave) - 1] *
                  rtDW->RLinv[3 * iC + i];
              }

              rtDW->U[i + 3 * (rtDW->iSave - 1)] = rtDW->U[U_tmp];
            }
          }

          for (i = 0; i < 3; i++) {
            rtDW->Opt[i] = (rtDW->H[i + 3] * rtDW->Rhs[1] + rtDW->H[i] *
                            rtDW->Rhs[0]) + rtDW->H[i + 6] * rtDW->Rhs[2];
            for (rtDW->iSave = 0; rtDW->iSave < rtDW->nA; rtDW->iSave++) {
              if (rtDW->iSave + 1 > 2147483644) {
                iC = INT32_MAX;
              } else {
                iC = rtDW->iSave + 4;
              }

              rtDW->Opt[i] += rtDW->D[3 * rtDW->iSave + i] * rtDW->Rhs[iC - 1];
            }
          }

          for (i = 0; i < rtDW->nA; i++) {
            if (i + 1 > 2147483644) {
              iC = INT32_MAX;
            } else {
              iC = i + 4;
            }

            rtDW->Opt[iC - 1] = (rtDW->D[3 * i + 1] * rtDW->Rhs[1] + rtDW->D[3 *
                                 i] * rtDW->Rhs[0]) + rtDW->D[3 * i + 2] *
              rtDW->Rhs[2];
            if (i + 1 > 2147483644) {
              iC = INT32_MAX;
              U_tmp = INT32_MAX;
            } else {
              iC = i + 4;
              U_tmp = i + 4;
            }

            for (rtDW->iSave = 0; rtDW->iSave < rtDW->nA; rtDW->iSave++) {
              if (rtDW->iSave + 1 > 2147483644) {
                tmp = INT32_MAX;
              } else {
                tmp = rtDW->iSave + 4;
              }

              rtDW->Opt[iC - 1] = rtDW->U[3 * rtDW->iSave + i] * rtDW->Rhs[tmp -
                1] + rtDW->Opt[U_tmp - 1];
            }
          }

          rtDW->Xnorm0 = -1.0E-12;
          i = -1;
          for (rtDW->iSave = 0; rtDW->iSave < rtDW->nA; rtDW->iSave++) {
            if (rtDW->iSave + 1 > 2147483644) {
              iC = INT32_MAX;
            } else {
              iC = rtDW->iSave + 4;
            }

            lambda[rtDW->iC[rtDW->iSave] - 1] = rtDW->Opt[iC - 1];
            if (rtDW->iSave + 1 > 2147483644) {
              iC = INT32_MAX;
            } else {
              iC = rtDW->iSave + 4;
            }

            if ((rtDW->Opt[iC - 1] < rtDW->Xnorm0) && (rtDW->iSave + 1 <=
                 rtDW->nA)) {
              i = rtDW->iSave;
              if (rtDW->iSave + 1 > 2147483644) {
                iC = INT32_MAX;
              } else {
                iC = rtDW->iSave + 4;
              }

              rtDW->Xnorm0 = rtDW->Opt[iC - 1];
            }
          }

          if (i + 1 <= 0) {
            DualFeasible = true;
            x[0] = rtDW->Opt[0];
            x[1] = rtDW->Opt[1];
            x[2] = rtDW->Opt[2];
          } else {
            if (*status > 2147483646) {
              *status = INT32_MAX;
            } else {
              (*status)++;
            }

            if (*status > rtDW->tmp) {
              rtDW->nA = 0;
              memset(&rtDW->iC[0], 0, 25U * sizeof(int32_t));
              for (i = 0; i < 25; i++) {
                iA[i] = false;
              }

              ColdReset = true;
            } else {
              lambda[rtDW->iC[i] - 1] = 0.0;
              DropConstraint(i + 1, iA, &rtDW->nA, rtDW->iC);
            }
          }
        }
      } else {
        if (rtDW->nA <= 0) {
          memset(&lambda[0], 0, 25U * sizeof(double));
          rtDW->Xnorm0 = f[1];
          rtDW->cMin = f[0];
          rtDW->z_idx_0 = f[2];
          for (rtDW->tmp = 0; rtDW->tmp < 3; rtDW->tmp++) {
            x[rtDW->tmp] = (-Hinv[rtDW->tmp + 3] * rtDW->Xnorm0 + -Hinv
                            [rtDW->tmp] * rtDW->cMin) + -Hinv[rtDW->tmp + 6] *
              rtDW->z_idx_0;
          }
        }

        exitg3 = 1;
      }
    } while (exitg3 == 0);

    if (exitg3 == 1) {
      guard1 = true;
    }
  } else {
    rtDW->Xnorm0 = f[1];
    rtDW->cMin = f[0];
    rtDW->z_idx_0 = f[2];
    for (rtDW->tmp = 0; rtDW->tmp < 3; rtDW->tmp++) {
      x[rtDW->tmp] = (-Hinv[rtDW->tmp + 3] * rtDW->Xnorm0 + -Hinv[rtDW->tmp] *
                      rtDW->cMin) + -Hinv[rtDW->tmp + 6] * rtDW->z_idx_0;
    }

    guard1 = true;
  }

  if (guard1) {
    rtDW->Xnorm0 = norm(x);
    while (*status <= maxiter) {
      toc(rtDW->stopwatch_TimerSeed_tv_sec, rtDW->stopwatch_TimerSeed_tv_nsec,
          rtDW);
      rtDW->cMin = -FeasTol;
      rtDW->tmp = -1;
      for (i = 0; i < 25; i++) {
        if (!cTolComputed) {
          rtDW->cVal = fabs(Ac[i] * x[0]);
          rtDW->z_idx_0 = fabs(Ac[i + 25] * x[1]);
          rtDW->z_idx_1 = fabs(Ac[i + 50] * x[2]);
          if (rtDW->cVal < rtDW->z_idx_0) {
            rtDW->cVal = rtDW->z_idx_0;
          }

          if (rtDW->cVal < rtDW->z_idx_1) {
            rtDW->cVal = rtDW->z_idx_1;
          }

          rtDW->cTol[i] = fmax(rtDW->cTol[i], rtDW->cVal);
        }

        if (!iA[i]) {
          rtDW->cVal = (((Ac[i + 25] * x[1] + Ac[i] * x[0]) + Ac[i + 50] * x[2])
                        - b[i]) / rtDW->cTol[i];
          if (rtDW->cVal < rtDW->cMin) {
            rtDW->cMin = rtDW->cVal;
            rtDW->tmp = i;
          }
        }
      }

      cTolComputed = true;
      if (rtDW->tmp + 1 <= 0) {
        break;
      } else if (*status == maxiter) {
        *status = 0;
        break;
      } else {
        do {
          exitg1 = 0;
          if ((rtDW->tmp + 1 > 0) && (*status < maxiter)) {
            guard2 = false;
            if (rtDW->nA == 0) {
              rtDW->z_idx_0 = 0.0;
              rtDW->z_idx_1 = 0.0;
              rtDW->z_idx_2 = 0.0;
              for (iC = 0; iC < 3; iC++) {
                rtDW->cMin = Ac[25 * iC + rtDW->tmp];
                rtDW->z_idx_0 += Hinv[3 * iC] * rtDW->cMin;
                rtDW->z_idx_1 += Hinv[3 * iC + 1] * rtDW->cMin;
                rtDW->z_idx_2 += Hinv[3 * iC + 2] * rtDW->cMin;
              }

              guard2 = true;
            } else {
              rtDW->cMin = KWIKfactor(Ac, rtDW->iC, rtDW->nA, d, rtDW->RLinv,
                rtDW->D, rtDW->H, 3, rtDW);
              if (rtDW->cMin <= 0.0) {
                *status = -2;
                exitg1 = 1;
              } else {
                for (iC = 0; iC < 9; iC++) {
                  rtDW->U[iC] = -rtDW->H[iC];
                }

                rtDW->z_idx_0 = 0.0;
                rtDW->z_idx_1 = 0.0;
                rtDW->z_idx_2 = 0.0;
                for (iC = 0; iC < 3; iC++) {
                  rtDW->cMin = Ac[25 * iC + rtDW->tmp];
                  rtDW->z_idx_0 += rtDW->U[3 * iC] * rtDW->cMin;
                  rtDW->z_idx_1 += rtDW->U[3 * iC + 1] * rtDW->cMin;
                  rtDW->z_idx_2 += rtDW->U[3 * iC + 2] * rtDW->cMin;
                }

                for (i = 0; i < rtDW->nA; i++) {
                  rtDW->r[i] = (rtDW->D[3 * i + 1] * Ac[rtDW->tmp + 25] +
                                rtDW->D[3 * i] * Ac[rtDW->tmp]) + rtDW->D[3 * i
                    + 2] * Ac[rtDW->tmp + 50];
                }

                guard2 = true;
              }
            }

            if (guard2) {
              i = 0;
              rtDW->cMin = 0.0;
              DualFeasible = true;
              ColdReset = true;
              if (rtDW->nA > 0) {
                rtDW->iSave = 0;
                while (rtDW->iSave <= rtDW->nA - 1) {
                  if (rtDW->r[rtDW->iSave] >= 1.0E-12) {
                    ColdReset = false;
                    break;
                  } else {
                    rtDW->iSave++;
                  }
                }
              }

              if ((rtDW->nA != 0) && !ColdReset) {
                for (rtDW->iSave = 0; rtDW->iSave < rtDW->nA; rtDW->iSave++) {
                  rtDW->cVal = rtDW->r[rtDW->iSave];
                  if (rtDW->cVal > 1.0E-12) {
                    rtDW->cVal = lambda[rtDW->iC[rtDW->iSave] - 1] / rtDW->cVal;
                    if ((i == 0) || (rtDW->cVal < rtDW->rMin)) {
                      rtDW->rMin = rtDW->cVal;
                      i = rtDW->iSave + 1;
                    }
                  }
                }

                if (i > 0) {
                  rtDW->cMin = rtDW->rMin;
                  DualFeasible = false;
                }
              }

              rtDW->cVal = Ac[rtDW->tmp + 25];
              rtDW->t = Ac[rtDW->tmp + 50];
              rtDW->z = (rtDW->cVal * rtDW->z_idx_1 + rtDW->z_idx_0 * Ac
                         [rtDW->tmp]) + rtDW->t * rtDW->z_idx_2;
              if (rtDW->z <= 0.0) {
                rtDW->cVal = 0.0;
                ColdReset = true;
              } else {
                rtDW->cVal = (b[rtDW->tmp] - ((rtDW->cVal * x[1] + Ac[rtDW->tmp]
                  * x[0]) + rtDW->t * x[2])) / rtDW->z;
                ColdReset = false;
              }

              if (DualFeasible && ColdReset) {
                *status = -1;
                exitg1 = 1;
              } else {
                if (ColdReset) {
                  rtDW->t = rtDW->cMin;
                } else if (DualFeasible) {
                  rtDW->t = rtDW->cVal;
                } else {
                  rtDW->t = fmin(rtDW->cMin, rtDW->cVal);
                }

                for (rtDW->iSave = 0; rtDW->iSave < rtDW->nA; rtDW->iSave++) {
                  iC = rtDW->iC[rtDW->iSave];
                  lambda[iC - 1] -= rtDW->t * rtDW->r[rtDW->iSave];
                  if ((iC <= 25) && (lambda[iC - 1] < 0.0)) {
                    lambda[iC - 1] = 0.0;
                  }
                }

                lambda[rtDW->tmp] += rtDW->t;
                frexp(1.0, &rtDW->exponent);
                if (fabs(rtDW->t - rtDW->cMin) < 2.220446049250313E-16) {
                  DropConstraint(i, iA, &rtDW->nA, rtDW->iC);
                }

                if (!ColdReset) {
                  x[0] += rtDW->t * rtDW->z_idx_0;
                  x[1] += rtDW->t * rtDW->z_idx_1;
                  x[2] += rtDW->t * rtDW->z_idx_2;
                  frexp(1.0, &rtDW->b_exponent);
                  if (fabs(rtDW->t - rtDW->cVal) < 2.220446049250313E-16) {
                    if (rtDW->nA == 3) {
                      *status = -1;
                      exitg1 = 1;
                    } else {
                      if (rtDW->nA > 2147483646) {
                        rtDW->nA = INT32_MAX;
                      } else {
                        rtDW->nA++;
                      }

                      rtDW->iC[rtDW->nA - 1] = rtDW->tmp + 1;
                      i = rtDW->nA - 1;
                      while (i + 1 > 1) {
                        iC = rtDW->iC[i - 1];
                        if (rtDW->iC[i] > iC) {
                          break;
                        } else {
                          rtDW->iSave = rtDW->iC[i];
                          rtDW->iC[i] = iC;
                          rtDW->iC[i - 1] = rtDW->iSave;
                          i--;
                        }
                      }

                      iA[rtDW->tmp] = true;
                      rtDW->tmp = -1;
                      (*status)++;
                    }
                  } else {
                    (*status)++;
                  }
                } else {
                  (*status)++;
                }
              }
            }
          } else {
            rtDW->cMin = norm(x);
            if (fabs(rtDW->cMin - rtDW->Xnorm0) > 0.001) {
              rtDW->Xnorm0 = rtDW->cMin;
              for (rtDW->tmp = 0; rtDW->tmp < 25; rtDW->tmp++) {
                rtDW->cTol[rtDW->tmp] = fmax(fabs(b[rtDW->tmp]), 1.0);
              }

              cTolComputed = false;
            }

            exitg1 = 2;
          }
        } while (exitg1 == 0);

        if (exitg1 == 1) {
          break;
        }
      }
    }
  }
}

/* Model step function */
void uz_codegen0_step(RT_MODEL *const rtM)
{
  DW *rtDW = rtM->dwork;
  ExtU *rtU = (ExtU *) rtM->inputs;
  ExtY *rtY = (ExtY *) rtM->outputs;
  static const int8_t tmp[25] = { 0, 0, 0, 0, 0, 0, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };

  /* Sum: '<S2>/Sum' incorporates:
   *  Inport: '<Root>/A_d'
   *  Inport: '<Root>/B_d'
   *  Inport: '<Root>/e_d'
   *  Inport: '<Root>/i_dq'
   *  Inport: '<Root>/u_dq_1k'
   *  Product: '<S2>/Matrix Multiply'
   *  Product: '<S2>/Matrix Multiply1'
   *  Sum: '<S4>/Minus1'
   */
  rtDW->rtb_Minus1_idx_0 = ((rtU->A_d[0] * rtU->i_dq[0] + rtU->i_dq[1] *
    rtU->A_d[2]) + (rtU->B_d[0] * rtU->u_dq_1k[0] + rtU->u_dq_1k[1] * rtU->B_d[2]))
    + rtU->e_d[0];
  rtDW->rtb_Minus1_idx_1 = ((rtU->i_dq[0] * rtU->A_d[1] + rtU->i_dq[1] *
    rtU->A_d[3]) + (rtU->u_dq_1k[0] * rtU->B_d[1] + rtU->u_dq_1k[1] * rtU->B_d[3]))
    + rtU->e_d[1];

  /* Product: '<S4>/Matrix Multiply' incorporates:
   *  Inport: '<Root>/A_d'
   *  Product: '<S4>/Matrix Multiply4'
   *  Sum: '<S4>/Minus1'
   */
  rtDW->rtb_MatrixMultiply4_idx_0 = rtU->A_d[0] * rtDW->rtb_Minus1_idx_0 +
    rtU->A_d[2] * rtDW->rtb_Minus1_idx_1;
  rtDW->rtb_MatrixMultiply4_idx_1 = rtU->A_d[1] * rtDW->rtb_Minus1_idx_0 +
    rtU->A_d[3] * rtDW->rtb_Minus1_idx_1;

  /* Sum: '<S4>/Add' incorporates:
   *  Inport: '<Root>/e_d'
   *  Product: '<S4>/Matrix Multiply4'
   */
  rtDW->Add[0] = rtDW->rtb_MatrixMultiply4_idx_0 + rtU->e_d[0];
  rtDW->Add[1] = rtDW->rtb_MatrixMultiply4_idx_1 + rtU->e_d[1];

  /* MATLAB Function: '<S5>/Ellipsis_Linearization' incorporates:
   *  Concatenate: '<S5>/Matrix Concatenate1'
   *  Concatenate: '<S5>/Matrix Concatenate2'
   *  Inport: '<Root>/B_d'
   *  Sum: '<S4>/Add'
   */
  for (rtDW->i = 0; rtDW->i < 25; rtDW->i++) {
    rtDW->MatrixConcatenate2[rtDW->i + 50] = tmp[rtDW->i];
  }

  rtDW->MatrixMultiply2[0] = rtU->B_d[0];
  rtDW->MatrixMultiply2[1] = rtU->B_d[2];
  rtDW->m_idx_0 = 0.0;
  rtDW->MatrixMultiply2[2] = rtU->B_d[1];
  rtDW->MatrixMultiply2[3] = rtU->B_d[3];
  rtDW->m_idx_1 = 0.0;
  rtDW->rtb_Add_k = 0.0;
  for (rtDW->i = 0; rtDW->i < 2; rtDW->i++) {
    /* Sum: '<S4>/Add' */
    rtDW->rtb_Add_c = rtDW->Add[rtDW->i];
    rtDW->m_idx_0_tmp = rtDW->i << 1;
    rtDW->m_idx_0 += rtDW->MatrixMultiply2[rtDW->m_idx_0_tmp] * 2.0 *
      rtDW->rtb_Add_c;
    rtDW->m_idx_1 += rtDW->MatrixMultiply2[rtDW->m_idx_0_tmp + 1] * 2.0 *
      rtDW->rtb_Add_c;
    rtDW->a = rtU->B_d[rtDW->m_idx_0_tmp];
    rtDW->eps_0_c = rtU->B_d[rtDW->m_idx_0_tmp + 1];
    rtDW->N[rtDW->m_idx_0_tmp] = rtDW->MatrixMultiply2[0] * rtDW->a +
      rtDW->MatrixMultiply2[2] * rtDW->eps_0_c;
    rtDW->N[rtDW->m_idx_0_tmp + 1] = rtDW->MatrixMultiply2[1] * rtDW->a +
      rtDW->MatrixMultiply2[3] * rtDW->eps_0_c;
    rtDW->rtb_Add_k += rtDW->rtb_Add_c * rtDW->rtb_Add_c;
  }

  rtDW->Gain = rtDW->N[2] * rtDW->N[2];
  rtDW->rtb_Add_c = rtDW->Gain - rtDW->N[0] * rtDW->N[3];
  rtDW->ab = sqrt(((rtDW->m_idx_1 * rtDW->m_idx_1 * rtDW->N[0] + rtDW->m_idx_0 *
                    rtDW->m_idx_0 * rtDW->N[3]) - 2.0 * rtDW->N[2] *
                   rtDW->m_idx_0 * rtDW->m_idx_1) + (rtDW->rtb_Add_k - rtU->i_sg
    * rtU->i_sg) * 4.0 * rtDW->rtb_Add_c) * (-1.4142135623730951 /
    (rtDW->rtb_Add_c * 4.0));
  rtDW->a = rtDW->N[0] - rtDW->N[3];
  rtDW->rtb_Add_k = rtDW->Gain * 4.0;
  rtDW->Gain = sqrt(rtDW->a * rtDW->a + rtDW->rtb_Add_k);
  rtDW->eps_0_c = rtDW->N[0] + rtDW->N[3];
  rtDW->a = sqrt(rtDW->eps_0_c + rtDW->Gain) * rtDW->ab;
  rtDW->ab *= sqrt(rtDW->eps_0_c - rtDW->Gain);
  rtDW->Gain = 0.5 / rtDW->rtb_Add_c;
  rtDW->Add[0] = (rtDW->N[3] * rtDW->m_idx_0 - rtDW->N[2] * rtDW->m_idx_1) *
    rtDW->Gain;
  rtDW->Add[1] = (rtDW->N[0] * rtDW->m_idx_1 - rtDW->N[2] * rtDW->m_idx_0) *
    rtDW->Gain;
  if (rtDW->N[2] == 0.0) {
    if (rtDW->N[0] > rtDW->N[3]) {
      rtDW->eps_0_c = 1.5707963267948966;
    } else {
      rtDW->eps_0_c = 0.0;
    }
  } else {
    rtDW->Gain = rtDW->N[3] - rtDW->N[0];
    rtDW->eps_0_c = atan(-2.0 * rtDW->N[2] / (sqrt(rtDW->Gain * rtDW->Gain +
      rtDW->rtb_Add_k) + rtDW->Gain));
  }

  rtDW->Gain = cos(rtDW->eps_0_c);
  rtDW->eps_0_c = sin(rtDW->eps_0_c);
  rtDW->m_idx_0 = rtDW->a * rtDW->Gain + rtDW->Add[0];
  rtDW->m_idx_1 = rtDW->a * rtDW->eps_0_c + rtDW->Add[1];
  rtDW->rtb_Add_k = rtDW->Add[0];
  rtDW->rtb_Add_c = rtDW->Add[1];
  for (rtDW->i = 0; rtDW->i < 12; rtDW->i++) {
    rtDW->eps = ((double)rtDW->i + 1.0) / 12.0 * 2.0 * 3.141592653589793;
    rtDW->v_k_idx_1 = rtDW->a * cos(rtDW->eps);
    rtDW->a_idx_1 = rtDW->ab * sin(rtDW->eps);
    rtDW->eps = (rtDW->Gain * rtDW->v_k_idx_1 + -rtDW->eps_0_c * rtDW->a_idx_1)
      + rtDW->rtb_Add_k;
    rtDW->v_k_idx_1 = (rtDW->eps_0_c * rtDW->v_k_idx_1 + rtDW->Gain *
                       rtDW->a_idx_1) + rtDW->rtb_Add_c;
    rtDW->G[rtDW->i] = rtDW->v_k_idx_1 - rtDW->m_idx_1;
    rtDW->G[rtDW->i + 12] = rtDW->eps - rtDW->m_idx_0;
    rtDW->MatrixConcatenate1[rtDW->i + 6] = rtDW->eps * rtDW->m_idx_1 -
      rtDW->m_idx_0 * rtDW->v_k_idx_1;
    rtDW->m_idx_0 = rtDW->eps;
    rtDW->m_idx_1 = rtDW->v_k_idx_1;
  }

  /* End of MATLAB Function: '<S5>/Ellipsis_Linearization' */

  /* Product: '<S2>/Product' */
  rtDW->eps_0_c = rtU->omega_el * rtU->sampling_duration;

  /* Sum: '<S2>/Sum1' */
  rtDW->a = rtU->eps_el + rtDW->eps_0_c;

  /* Trigonometry: '<S7>/Cos' */
  rtDW->ab = cos(rtDW->a);

  /* Trigonometry: '<S7>/Sin' */
  rtDW->Gain = sin(rtDW->a);

  /* Product: '<S4>/Matrix Multiply1' */
  rt_invd2x2(rtU->B_d, rtDW->N);

  /* Sum: '<S2>/Sum2' */
  rtDW->a += rtDW->eps_0_c;

  /* Trigonometry: '<S8>/Cos' */
  rtDW->eps_0_c = cos(rtDW->a);

  /* Trigonometry: '<S8>/Sin' */
  rtDW->a = sin(rtDW->a);

  /* Product: '<S5>/Matrix Multiply1' incorporates:
   *  Gain: '<S8>/Gain'
   *  Reshape: '<S8>/Reshape'
   */
  rtDW->eps_0[0] = rtDW->eps_0_c;
  rtDW->eps_0[2] = -rtDW->a;
  rtDW->eps_0[1] = rtDW->a;
  rtDW->eps_0[3] = rtDW->eps_0_c;
  for (rtDW->i = 0; rtDW->i < 2; rtDW->i++) {
    /* Product: '<S4>/Matrix Multiply2' incorporates:
     *  Inport: '<Root>/A_d'
     *  Product: '<S5>/Matrix Multiply1'
     */
    rtDW->m_idx_0_tmp = rtDW->i << 1;
    rtDW->a = rtU->A_d[rtDW->m_idx_0_tmp];
    rtDW->eps_0_c = rtU->A_d[rtDW->m_idx_0_tmp + 1];
    rtDW->MatrixMultiply2[rtDW->m_idx_0_tmp] = rtDW->N[0] * rtDW->a + rtDW->N[2]
      * rtDW->eps_0_c;
    rtDW->MatrixMultiply2[rtDW->m_idx_0_tmp + 1] = rtDW->N[1] * rtDW->a +
      rtDW->N[3] * rtDW->eps_0_c;

    /* Product: '<S5>/Matrix Multiply1' incorporates:
     *  Constant: '<S1>/G_h_ab'
     */
    for (rtDW->i_f = 0; rtDW->i_f < 6; rtDW->i_f++) {
      rtDW->MatrixMultiply1[rtDW->i_f + 6 * rtDW->i] = 0.0;
    }

    for (rtDW->i_f = 0; rtDW->i_f < 2; rtDW->i_f++) {
      rtDW->a = rtDW->eps_0[rtDW->m_idx_0_tmp + rtDW->i_f];
      for (rtDW->i1 = 0; rtDW->i1 < 6; rtDW->i1++) {
        rtDW->rtb_MatrixMultiply1_tmp = 6 * rtDW->i + rtDW->i1;
        rtDW->MatrixMultiply1[rtDW->rtb_MatrixMultiply1_tmp] +=
          rtConstP.G_h_ab_Value[6 * rtDW->i_f + rtDW->i1] * rtDW->a;
      }
    }
  }

  /* Product: '<S5>/Matrix Multiply' incorporates:
   *  Gain: '<S7>/Gain'
   *  Reshape: '<S7>/Reshape'
   */
  rtDW->eps_0[0] = rtDW->ab;
  rtDW->eps_0[2] = -rtDW->Gain;
  rtDW->eps_0[1] = rtDW->Gain;
  rtDW->eps_0[3] = rtDW->ab;
  for (rtDW->i = 0; rtDW->i < 2; rtDW->i++) {
    /* Sum: '<S4>/Minus' incorporates:
     *  Constant: '<S4>/Constant'
     *  Inport: '<Root>/B_d'
     *  Product: '<S4>/Matrix Multiply2'
     *  Product: '<S4>/Matrix Multiply3'
     */
    rtDW->m_idx_0 = rtDW->MatrixMultiply2[rtDW->i + 2];
    rtDW->m_idx_1 = rtDW->MatrixMultiply2[rtDW->i];
    rtDW->N[rtDW->i] = rtConstP.Constant_Value[rtDW->i] - (rtDW->m_idx_0 *
      rtU->B_d[1] + rtDW->m_idx_1 * rtU->B_d[0]);
    rtDW->N[rtDW->i + 2] = rtConstP.Constant_Value[rtDW->i + 2] - (rtDW->m_idx_0
      * rtU->B_d[3] + rtDW->m_idx_1 * rtU->B_d[2]);

    /* Product: '<S5>/Matrix Multiply' incorporates:
     *  Constant: '<S1>/G_h_ab'
     */
    for (rtDW->m_idx_0_tmp = 0; rtDW->m_idx_0_tmp < 6; rtDW->m_idx_0_tmp++) {
      rtDW->dv3[rtDW->m_idx_0_tmp + 6 * rtDW->i] = 0.0;
    }

    for (rtDW->m_idx_0_tmp = 0; rtDW->m_idx_0_tmp < 2; rtDW->m_idx_0_tmp++) {
      rtDW->a = rtDW->eps_0[(rtDW->i << 1) + rtDW->m_idx_0_tmp];
      for (rtDW->i_f = 0; rtDW->i_f < 6; rtDW->i_f++) {
        rtDW->i1 = 6 * rtDW->i + rtDW->i_f;
        rtDW->dv3[rtDW->i1] += rtConstP.G_h_ab_Value[6 * rtDW->m_idx_0_tmp +
          rtDW->i_f] * rtDW->a;
      }
    }

    /* Product: '<S5>/Matrix Multiply2' */
    for (rtDW->m_idx_0_tmp = 0; rtDW->m_idx_0_tmp < 6; rtDW->m_idx_0_tmp++) {
      rtDW->rtb_MatrixMultiply1_m[rtDW->m_idx_0_tmp + 6 * rtDW->i] = 0.0;
    }
  }

  for (rtDW->i = 0; rtDW->i < 2; rtDW->i++) {
    /* Product: '<S5>/Matrix Multiply2' incorporates:
     *  Product: '<S5>/Matrix Multiply1'
     */
    for (rtDW->m_idx_0_tmp = 0; rtDW->m_idx_0_tmp < 2; rtDW->m_idx_0_tmp++) {
      rtDW->a = rtDW->N[(rtDW->i << 1) + rtDW->m_idx_0_tmp];
      for (rtDW->i_f = 0; rtDW->i_f < 6; rtDW->i_f++) {
        rtDW->rtb_MatrixMultiply1_tmp = 6 * rtDW->i + rtDW->i_f;
        rtDW->rtb_MatrixMultiply1_m[rtDW->rtb_MatrixMultiply1_tmp] +=
          rtDW->MatrixMultiply1[6 * rtDW->m_idx_0_tmp + rtDW->i_f] * rtDW->a;
      }
    }

    /* Concatenate: '<S5>/Matrix Concatenate' incorporates:
     *  Constant: '<S5>/Constant'
     */
    for (rtDW->m_idx_0_tmp = 0; rtDW->m_idx_0_tmp < 6; rtDW->m_idx_0_tmp++) {
      rtDW->dv1[rtDW->m_idx_0_tmp + 25 * rtDW->i] = rtDW->dv3[6 * rtDW->i +
        rtDW->m_idx_0_tmp];
    }

    memcpy(&rtDW->dv1[rtDW->i * 25 + 6], &rtDW->G[rtDW->i * 12], 12U * sizeof
           (double));
    for (rtDW->m_idx_0_tmp = 0; rtDW->m_idx_0_tmp < 6; rtDW->m_idx_0_tmp++) {
      rtDW->dv1[(rtDW->m_idx_0_tmp + 25 * rtDW->i) + 18] =
        rtDW->rtb_MatrixMultiply1_m[6 * rtDW->i + rtDW->m_idx_0_tmp];
    }

    rtDW->dv1[25 * rtDW->i + 24] = 0.0;
  }

  /* Concatenate: '<S5>/Matrix Concatenate' incorporates:
   *  Concatenate: '<S5>/Matrix Concatenate2'
   */
  memcpy(&rtDW->MatrixConcatenate2[0], &rtDW->dv1[0], 50U * sizeof(double));

  /* Sum: '<S4>/Minus1' incorporates:
   *  Inport: '<Root>/e_d'
   *  Product: '<S4>/Matrix Multiply4'
   */
  rtDW->rtb_Minus1_idx_0 = (rtDW->rtb_Minus1_idx_0 -
    rtDW->rtb_MatrixMultiply4_idx_0) - rtU->e_d[0];
  rtDW->rtb_Minus1_idx_1 = (rtDW->rtb_Minus1_idx_1 -
    rtDW->rtb_MatrixMultiply4_idx_1) - rtU->e_d[1];

  /* Product: '<S4>/Matrix Multiply4' incorporates:
   *  Product: '<S4>/Matrix Multiply2'
   */
  rtDW->rtb_MatrixMultiply4_idx_0 = rtDW->MatrixMultiply2[0] *
    rtDW->rtb_Minus1_idx_0 + rtDW->MatrixMultiply2[2] * rtDW->rtb_Minus1_idx_1;
  rtDW->rtb_Minus1_idx_0 = rtDW->MatrixMultiply2[1] * rtDW->rtb_Minus1_idx_0 +
    rtDW->MatrixMultiply2[3] * rtDW->rtb_Minus1_idx_1;
  for (rtDW->i = 0; rtDW->i < 6; rtDW->i++) {
    /* Gain: '<S5>/Gain' */
    rtDW->rtb_Minus1_idx_1 = 0.5773502691896258 * rtU->u_DC;

    /* Sum: '<S5>/Minus' incorporates:
     *  Concatenate: '<S5>/Matrix Concatenate1'
     *  Product: '<S5>/Matrix Multiply1'
     *  Product: '<S5>/Matrix Multiply3'
     *  Reshape: '<S5>/Reshape'
     */
    rtDW->MatrixConcatenate1[rtDW->i + 18] = rtDW->rtb_Minus1_idx_1 -
      (rtDW->MatrixMultiply1[rtDW->i + 6] * rtDW->rtb_Minus1_idx_0 +
       rtDW->MatrixMultiply1[rtDW->i] * rtDW->rtb_MatrixMultiply4_idx_0);

    /* SignalConversion generated from: '<S5>/Matrix Concatenate1' incorporates:
     *  Concatenate: '<S5>/Matrix Concatenate1'
     *  Reshape: '<S5>/Reshape'
     *  Sum: '<S5>/Minus'
     */
    rtDW->MatrixConcatenate1[rtDW->i] = rtDW->rtb_Minus1_idx_1;
  }

  /* Constant: '<S5>/Zero' incorporates:
   *  Concatenate: '<S5>/Matrix Concatenate1'
   */
  rtDW->MatrixConcatenate1[24] = 0.0;

  /* MATLAB Function: '<S1>/MATLAB Function' incorporates:
   *  Concatenate: '<S5>/Matrix Concatenate1'
   *  Concatenate: '<S5>/Matrix Concatenate2'
   *  Constant: '<S1>/c_slack'
   *  Inport: '<Root>/u_dq_cand'
   */
  rtDW->dv4[0] = -2.0 * rtU->u_dq_cand[0];
  rtDW->dv4[1] = -2.0 * rtU->u_dq_cand[1];
  rtDW->dv4[2] = 10000.0;
  for (rtDW->i = 0; rtDW->i < 75; rtDW->i++) {
    rtDW->dv[rtDW->i] = -rtDW->MatrixConcatenate2[rtDW->i];
  }

  for (rtDW->i = 0; rtDW->i < 25; rtDW->i++) {
    rtDW->dv2[rtDW->i] = -rtDW->MatrixConcatenate1[rtDW->i];
  }

  qpkwik(rtDW->dv4, rtDW->dv, rtDW->dv2, rtDW->iA, 200, 1.0E-6, rtDW->x,
         rtDW->lam, &rtDW->i, rtDW);

  /* Outport: '<Root>/u_dq_S' incorporates:
   *  MATLAB Function: '<S1>/MATLAB Function'
   */
  rtY->u_dq_S[0] = rtDW->x[0];
  rtY->u_dq_S[1] = rtDW->x[1];

  /* Outport: '<Root>/slack' incorporates:
   *  MATLAB Function: '<S1>/MATLAB Function'
   */
  rtY->slack = rtDW->x[2];
}

/* Model initialize function */
void uz_codegen0_initialize(RT_MODEL *const rtM)
{
  DW *rtDW = rtM->dwork;
  ExtU *rtU = (ExtU *) rtM->inputs;
  ExtY *rtY = (ExtY *) rtM->outputs;

  /* Registration code */

  /* states (dwork) */
  (void) memset((void *)rtDW, 0,
                sizeof(DW));

  /* external inputs */
  (void)memset(rtU, 0, sizeof(ExtU));

  /* external outputs */
  (void)memset(rtY, 0, sizeof(ExtY));

  {
    int32_t i;

    /* SystemInitialize for MATLAB Function: '<S1>/MATLAB Function' */
    rtDW->freq_not_empty = false;
    for (i = 0; i < 25; i++) {
      rtDW->iA[i] = false;
    }

    /* End of SystemInitialize for MATLAB Function: '<S1>/MATLAB Function' */
  }
}

/*
 * File trailer for generated code.
 *
 * [EOF]
 */
