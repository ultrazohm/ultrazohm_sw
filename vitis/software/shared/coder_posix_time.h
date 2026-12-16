#ifndef UZ_CODER_POSIX_TIME_H
#define UZ_CODER_POSIX_TIME_H

#ifdef __cplusplus
extern "C" {
#endif

/* Monotonic time interface used by Simulink-generated tic and toc. */
typedef struct coderTimespec_tag {
    double tv_sec;
    double tv_nsec;
} coderTimespec;

int coderInitTimeFunctions(double *frequency);
int coderTimeClockGettimeMonotonic(coderTimespec *timestamp, double frequency);

#ifdef __cplusplus
}
#endif

#endif
