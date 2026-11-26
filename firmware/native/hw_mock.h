#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "func.h"
#include "ecustim_limits.h"
#include "pwm_calc.h"
#include "trigger.h"

#define MOCK_SYS_CLOCK_HZ 125000000u

typedef struct {
    bool         active;
    bool         inverted;
    uint32_t     level;
    pwm_timing_t timing;
    unsigned     applies;  /* how many times this channel was (re)applied */
} mock_pwm_t;

typedef struct {
    bool          running;
    bool          crank_inv;
    bool          cam_inv;
    double        rpm;
    double        jitter_pct;
    unsigned      loads;
    trig_engine_t engine;  /* the real engine, so tests can pull PIO words */
} mock_trig_t;

typedef struct {
    bool          active;
    unsigned      loads;
    func_wave_t   wave;
    func_engine_t engine;  /* the real DDS engine, so tests can pull samples */
} mock_func_t;

#define MOCK_FUNC_VREF 3.3

extern mock_func_t g_mock_func;

/* Index 1..ECUSTIM_PWM_CHANNELS */
extern mock_pwm_t  g_mock_pwm[ECUSTIM_PWM_CHANNELS + 1];
extern mock_trig_t g_mock_trig;

/* When true, every hardware change is logged to stderr (used by the simulator). */
extern bool g_mock_verbose;
