/*
 * ECUStim - instrument model.
 *
 * Holds the whole instrument state and is the only place that decides what
 * the outputs physically do. Safety rule: a generator drives its pins only
 * when the global output switch (OUTP) AND its own state are both ON.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ecustim_features.h"
#include "func.h"
#include "ecustim_limits.h"
#include "pwm_calc.h"
#include "trigger.h"

typedef struct {
    bool         enabled;
    bool         inverted;
    double       freq_hz;   /* requested */
    double       duty_pct;
    pwm_timing_t timing;    /* computed; timing.actual_hz is what comes out */
} pwm_chan_t;

typedef struct {
    bool       enabled;        /* CRANK:STAT */
    bool       crank_inv;
    bool       cam_inv;
    trig_cfg_t cfg;            /* wheel geometry, cam, injected faults */
    double     rpm;            /* current (follows the ramp) */
    double     rpm_target;
    bool       ramping;
    double     ramp_from;
    uint32_t   ramp_t0_ms;
    uint32_t   ramp_ms;
    double     jitter_pct;
} trig_state_t;

typedef struct {
    bool         enabled;      /* FUNC:STAT */
    func_shape_t shape;
    double       freq_hz;
    double       vpp;
    double       offset_v;
    double       duty_pct;     /* square only */
} func_state_t;

typedef struct {
    bool         output;          /* global output switch, OFF at boot */
    pwm_chan_t   pwm[ECUSTIM_PWM_CHANNELS];
    trig_state_t trig;
    func_state_t func;
    uint32_t     wdog_ms;         /* 0 = communication watchdog disabled */
    uint32_t     last_cmd_ms;
    bool         wdog_tripped;
    bool         bootloader_req;  /* SYST:BOOT: main loop reboots into the USB bootloader */
} instrument_t;

void inst_init(instrument_t *in);
void inst_reset(instrument_t *in);

int  inst_set_output(instrument_t *in, bool on);

#if ECUSTIM_HAS_PWM
int  inst_pwm_set_freq(instrument_t *in, int ch, double hz);
int  inst_pwm_set_duty(instrument_t *in, int ch, double pct);
int  inst_pwm_set_enabled(instrument_t *in, int ch, bool on);
int  inst_pwm_set_inverted(instrument_t *in, int ch, bool inv);
const pwm_chan_t *inst_pwm(const instrument_t *in, int ch);
bool inst_pwm_active(const instrument_t *in, int ch);
#endif

#if ECUSTIM_HAS_TRIG
int  inst_crank_set_enabled(instrument_t *in, bool on);
int  inst_crank_set_pattern(instrument_t *in, uint32_t teeth, uint32_t missing);
int  inst_crank_set_rpm(instrument_t *in, double rpm);
/* Linear ramp from the current RPM; starts at the last command's timestamp. */
int  inst_crank_ramp(instrument_t *in, double target_rpm, double seconds);
int  inst_crank_set_jitter(instrument_t *in, double pct);
int  inst_crank_set_drop(instrument_t *in, uint32_t tooth);
int  inst_crank_set_inverted(instrument_t *in, bool inv);
int  inst_cam_set_enabled(instrument_t *in, bool on);
int  inst_cam_set_teeth(instrument_t *in, uint32_t teeth);
int  inst_cam_set_width(instrument_t *in, double deg);
int  inst_cam_set_phase(instrument_t *in, double deg);
int  inst_cam_set_inverted(instrument_t *in, bool inv);
bool inst_trig_active(const instrument_t *in);
#endif

#if ECUSTIM_HAS_FUNC
int  inst_func_set_enabled(instrument_t *in, bool on);
int  inst_func_set_shape(instrument_t *in, func_shape_t shape);
int  inst_func_set_freq(instrument_t *in, double hz);
int  inst_func_set_vpp(instrument_t *in, double vpp);
int  inst_func_set_offset(instrument_t *in, double v);
int  inst_func_set_duty(instrument_t *in, double pct);
/* Shape, frequency, amplitude and offset in one atomic, validated step. */
int  inst_func_apply(instrument_t *in, func_shape_t shape, double hz, double vpp, double offset_v);
bool inst_func_active(const instrument_t *in);
#endif

int  inst_set_wdog(instrument_t *in, uint32_t ms);

/* Call on every received command (heartbeat). */
void inst_touch(instrument_t *in, uint32_t now_ms);
/* Call periodically (~1 ms) from the main loop: ramps and watchdog. */
void inst_tick(instrument_t *in, uint32_t now_ms);
