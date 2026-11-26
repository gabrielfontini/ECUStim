/*
 * ECUStim - hardware abstraction.
 *
 * The core (instrument model + protocol) only talks to hardware through
 * these functions. rp2040/hw_rp2040.c implements them for the real board;
 * native/hw_mock.c implements them for unit tests and the PC simulator.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "func.h"
#include "pwm_calc.h"
#include "trigger.h"

void     hw_init(void);
uint32_t hw_sys_clock_hz(void);
uint32_t hw_millis(void);
void     hw_serial_number(char *buf, size_t len);
/* Reboots into the chip's USB bootloader (RP2040: UF2/picotool, STM32: DFU).
 * Does not return. */
void     hw_enter_bootloader(void);

/* ---- PWM ---------------------------------------------------------------
 * ch is 1-based. When active is false the pin must sit at its idle level,
 * which is the 0 % duty level: low for normal polarity, high if inverted. */
void hw_pwm_apply(int ch, bool active, const pwm_timing_t *t, uint32_t level, bool inverted);

/* ---- Trigger wheel (crank + cam) ---------------------------------------- */
void hw_trig_load(const trig_seg_t *segs, uint16_t n);
bool hw_trig_set_rpm(double rpm);
void hw_trig_set_jitter(double pct);
/* Starts/stops generation. Idle level is low (high when inverted). Calling
 * it again while already running only updates the polarity. */
void hw_trig_enable(bool active, bool crank_inv, bool cam_inv);

/* ---- Edge measurement ---------------------------------------------------- */
typedef enum {
    MEAS_SRC_CRANK = 0,
    MEAS_SRC_CAM,
    MEAS_SRC_PWM1,
    MEAS_SRC_PWM2,
    MEAS_SRC_PWM3,
    MEAS_SRC_PWM4,
    MEAS_SRC_IN1,
    MEAS_SRC_IN2,
    MEAS_SRC_COUNT
} meas_src_t;

typedef struct {
    uint32_t edges;          /* rising edges seen in the window */
    uint32_t span_us;        /* first to last edge */
    uint32_t period_min_us;  /* between consecutive rising edges */
    uint32_t period_max_us;
    bool     overflow;       /* hit ECUSTIM_MEAS_MAX_EDGES: signal too fast */
} meas_result_t;

/* Blocks for window_ms, calling poll(ctx) regularly so the instrument keeps
 * running (ramps, watchdogs). Returns an ECU_* code. */
int hw_meas_edges(meas_src_t src, uint32_t window_ms, meas_result_t *r,
                  void (*poll)(void *ctx), void *ctx);

/* ---- Function generator (DAC) ------------------------------------------- */
void   hw_func_range(double *vmin, double *vmax);  /* output voltage range */
double hw_func_vref(void);                         /* DAC full scale, volts */
double hw_func_sample_rate(void);
void   hw_func_load(const func_wave_t *w);         /* glitch-free update */
/* Starts/stops the waveform; when stopped the output sits at 0 V. */
void   hw_func_enable(bool active);

typedef struct {
    uint32_t samples;
    double   window_s;
    double   vmin, vmax, mean;  /* volts at the output */
    double   freq_hz;           /* 0 if no periodic signal was found */
} func_meas_t;

/* Samples the generator's own output for window_ms (ADC read-back),
 * calling poll(ctx) regularly. Returns an ECU_* code. */
int hw_func_measure(uint32_t window_ms, func_meas_t *r, void (*poll)(void *ctx), void *ctx);
