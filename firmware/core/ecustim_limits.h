/*
 * ECUStim - hard limits.
 *
 * These are compile-time on purpose: no command sent over USB (by a human,
 * a script or an AI agent) can push the instrument beyond them.
 */
#pragma once

/* PWM generator */
#define ECUSTIM_PWM_CHANNELS          4
#define ECUSTIM_PWM_FREQ_MIN_HZ       10.0
#define ECUSTIM_PWM_FREQ_MAX_HZ       1000000.0
#define ECUSTIM_PWM_FREQ_DEFAULT_HZ   1000.0
#define ECUSTIM_PWM_DUTY_DEFAULT_PCT  50.0

/* Crank / cam trigger-wheel generator */
#define ECUSTIM_CRANK_RPM_MIN         10.0
#define ECUSTIM_CRANK_RPM_MAX         20000.0
#define ECUSTIM_CRANK_RPM_DEFAULT     1000.0
#define ECUSTIM_CRANK_TEETH_MAX       180
#define ECUSTIM_CAM_TEETH_MAX         36
#define ECUSTIM_JITTER_MAX_PCT        20.0
#define ECUSTIM_RAMP_MAX_S            3600.0

/* Edge measurement */
#define ECUSTIM_MEAS_MAX_MS           2000u
#define ECUSTIM_MEAS_MAX_EDGES        100000u

/* Function generator (DAC) */
#ifndef ECUSTIM_FUNC_FS_HZ
#define ECUSTIM_FUNC_FS_HZ            1000000.0   /* DAC sample rate */
#endif
#ifndef ECUSTIM_FUNC_FREQ_MAX_HZ
#define ECUSTIM_FUNC_FREQ_MAX_HZ      100000.0    /* >= 10 samples per period */
#endif
#define ECUSTIM_FUNC_FREQ_MIN_HZ      0.01
#define ECUSTIM_FUNC_FREQ_DEFAULT_HZ  1000.0
#define ECUSTIM_FUNC_VPP_DEFAULT      1.0

/* Communication watchdog: 0 = disabled, otherwise outputs are switched off
 * when no command arrives for this many milliseconds. */
#define ECUSTIM_WDOG_MAX_MS           60000u

/* Protocol buffers */
#define SCPI_LINE_MAX                 160   /* max chars in one input line */
#define SCPI_OUT_MAX                  1536  /* max chars in one reply line */
#define SCPI_PREFIX_MAX               64
