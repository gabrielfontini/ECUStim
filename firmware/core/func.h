/*
 * ECUStim - DDS function generator engine (portable, unit-tested on PC).
 *
 * Direct digital synthesis: a 32-bit phase accumulator advances by a tuning
 * word every DAC sample. The waveform value is computed from the phase
 * (sine from an interpolated table, triangle/ramp/square arithmetically) and
 * scaled to 12-bit DAC codes. Frequency resolution = fs / 2^32
 * (0.00023 Hz at 1 MS/s) and frequency changes are phase-continuous.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    FUNC_SIN = 0,
    FUNC_SQUARE,
    FUNC_TRIANGLE,
    FUNC_RAMP,
    FUNC_DC,
    FUNC_SHAPE_COUNT
} func_shape_t;

#define FUNC_DAC_MAX 4095

/* Everything the sample loop needs, in integer form. */
typedef struct {
    uint8_t  shape;
    uint32_t tw;          /* tuning word: phase increment per sample */
    int32_t  amp;         /* half peak-to-peak, DAC codes */
    int32_t  mid;         /* centre (offset), DAC codes */
    uint32_t duty_phase;  /* square: high while phase < duty_phase */
} func_wave_t;

typedef struct {
    func_wave_t       cur;
    func_wave_t       next;
    volatile bool     pending;
    uint32_t          phase;
} func_engine_t;

void func_engine_init(func_engine_t *e);

/* Converts engineering units to a wave. vref = DAC full-scale voltage. */
func_wave_t func_wave_make(func_shape_t shape, double freq_hz, double vpp, double offset_v,
                           double duty_pct, double fs_hz, double vref);

/* Queues a new wave; applied at the start of the next fill (glitch-free,
 * phase-continuous). */
void func_engine_load(func_engine_t *e, const func_wave_t *w);

/* Produces n DAC codes. Called from the DMA interrupt: integer only. */
void func_engine_fill(func_engine_t *e, uint32_t *dst, uint32_t n);

/* Single sample from a phase, for tests. */
int32_t func_sample(const func_wave_t *w, uint32_t phase);

const char *func_shape_name(func_shape_t s);
