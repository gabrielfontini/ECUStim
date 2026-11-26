#include "pwm_calc.h"

#include <math.h>

#define DIV16_MIN   16u      /* 1.0  */
#define DIV16_MAX   4095u    /* 255 + 15/16 */
#define PERIOD_MAX  65535u   /* TOP + 1; keeps CC = TOP + 1 (100 %) in 16 bits */

bool pwm_calc(uint32_t sys_hz, double freq_hz, pwm_timing_t *out)
{
    if (!out || sys_hz == 0 || !(freq_hz > 0.0)) {
        return false;
    }

    const double cycles = (double)sys_hz / freq_hz;  /* = DIV * (TOP + 1) */

    double d = ceil(cycles * 16.0 / (double)PERIOD_MAX);
    uint32_t div16 = d < (double)DIV16_MIN ? DIV16_MIN : (uint32_t)d;
    if (d > (double)DIV16_MAX) {
        return false;  /* too slow for this clock */
    }

    double period = cycles * 16.0 / (double)div16;
    if (period > (double)PERIOD_MAX) {
        period = (double)PERIOD_MAX;
    }
    uint32_t top_p1 = (uint32_t)llround(period);
    if (top_p1 < 2) {
        return false;  /* too fast for this clock */
    }

    out->div_int   = (uint8_t)(div16 >> 4);
    out->div_frac  = (uint8_t)(div16 & 0x0Fu);
    out->top       = (uint16_t)(top_p1 - 1u);
    out->actual_hz = (double)sys_hz * 16.0 / ((double)div16 * (double)top_p1);
    return true;
}

uint32_t pwm_level(const pwm_timing_t *t, double duty_pct)
{
    const uint32_t top_p1 = (uint32_t)t->top + 1u;
    if (!(duty_pct > 0.0)) {
        return 0;
    }
    if (duty_pct >= 100.0) {
        return top_p1;
    }
    uint32_t level = (uint32_t)llround(duty_pct / 100.0 * (double)top_p1);
    return level > top_p1 ? top_p1 : level;
}
