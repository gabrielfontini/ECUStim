/*
 * ECUStim - PWM timing calculation (portable, unit-tested on the host).
 *
 * Models the RP2040 PWM slice: an 8.4 fractional clock divider feeding a
 * 16-bit counter that wraps at TOP. Period = (TOP + 1) * DIV system clocks.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t  div_int;    /* 1..255 */
    uint8_t  div_frac;   /* 0..15 (sixteenths) */
    uint16_t top;        /* counter wrap value, <= 65534 so 100 % duty fits */
    double   actual_hz;  /* frequency really produced */
} pwm_timing_t;

/* Finds the smallest divider (= best duty resolution) for freq_hz.
 * Returns false if the frequency cannot be produced from sys_hz. */
bool pwm_calc(uint32_t sys_hz, double freq_hz, pwm_timing_t *out);

/* Compare level for a duty cycle in percent (0..100). */
uint32_t pwm_level(const pwm_timing_t *t, double duty_pct);
