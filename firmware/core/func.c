#include "func.h"

#include <math.h>
#include <stdatomic.h>
#include <string.h>

#if defined(ECUSTIM_STM32)
#define FUNC_RAMFUNC __attribute__((section(".ramfunc")))
#else
#define FUNC_RAMFUNC
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SIN_BITS 10u
#define SIN_SIZE (1u << SIN_BITS)

/* One extra entry so interpolation never wraps. */
static int16_t s_sin[SIN_SIZE + 1];
static bool    s_sin_ready;

static void sin_init(void)
{
    if (s_sin_ready) {
        return;
    }
    for (uint32_t i = 0; i <= SIN_SIZE; i++) {
        s_sin[i] = (int16_t)lrint(32767.0 * sin(2.0 * M_PI * (double)i / (double)SIN_SIZE));
    }
    s_sin_ready = true;
}

void func_engine_init(func_engine_t *e)
{
    sin_init();
    memset(e, 0, sizeof *e);
}

static int32_t clamp_code(double v)
{
    if (!(v > 0.0)) {
        return 0;
    }
    if (v > (double)FUNC_DAC_MAX) {
        return FUNC_DAC_MAX;
    }
    return (int32_t)lrint(v);
}

func_wave_t func_wave_make(func_shape_t shape, double freq_hz, double vpp, double offset_v,
                           double duty_pct, double fs_hz, double vref)
{
    func_wave_t w;
    memset(&w, 0, sizeof w);
    w.shape = (uint8_t)shape;
    double tw = freq_hz / fs_hz * 4294967296.0;
    w.tw = (tw >= 4294967295.0) ? 0xFFFFFFFFu : (uint32_t)llround(tw > 0.0 ? tw : 0.0);
    const double per_volt = (double)FUNC_DAC_MAX / vref;
    w.mid = clamp_code(offset_v * per_volt);
    w.amp = (shape == FUNC_DC) ? 0 : (int32_t)lrint(vpp / 2.0 * per_volt);
    double d = duty_pct / 100.0 * 4294967296.0;
    w.duty_phase = d >= 4294967295.0 ? 0xFFFFFFFFu : (uint32_t)llround(d > 0.0 ? d : 0.0);
    return w;
}

void func_engine_load(func_engine_t *e, const func_wave_t *w)
{
    e->pending = false;
    atomic_signal_fence(memory_order_seq_cst);
    e->next = *w;
    atomic_signal_fence(memory_order_seq_cst);
    e->pending = true;
}

/* Waveform value in -32767..32767 for a phase. */
static inline int32_t shape_value(const func_wave_t *w, uint32_t phase)
{
    switch (w->shape) {
    case FUNC_SIN: {
        const uint32_t idx  = phase >> (32u - SIN_BITS);
        const int32_t  frac = (int32_t)((phase >> (16u - SIN_BITS)) & 0xFFFFu);
        const int32_t  a = s_sin[idx], b = s_sin[idx + 1u];
        return a + (((b - a) * frac) >> 16);
    }
    case FUNC_SQUARE:
        return phase < w->duty_phase ? 32767 : -32767;
    case FUNC_TRIANGLE: {
        /* rises over the first half, falls over the second; starts at -1 */
        const uint32_t p = phase < 0x80000000u ? phase : ~phase;
        return (int32_t)(p >> 15) - 32767;
    }
    case FUNC_RAMP:
        return (int32_t)(phase >> 16) - 32768;
    default:
        return 0;
    }
}

int32_t func_sample(const func_wave_t *w, uint32_t phase)
{
    int32_t v = w->mid + (int32_t)(((int64_t)w->amp * shape_value(w, phase)) / 32767);
    if (v < 0) {
        return 0;
    }
    return v > FUNC_DAC_MAX ? FUNC_DAC_MAX : v;
}

FUNC_RAMFUNC void func_engine_fill(func_engine_t *e, uint32_t *dst, uint32_t n)
{
    if (e->pending) {
        e->cur     = e->next;
        e->pending = false;
    }
    const func_wave_t w = e->cur;
    uint32_t phase = e->phase;
    for (uint32_t i = 0; i < n; i++) {
        int32_t v = w.mid + ((w.amp * shape_value(&w, phase)) >> 15);
        if (v < 0) {
            v = 0;
        } else if (v > FUNC_DAC_MAX) {
            v = FUNC_DAC_MAX;
        }
        dst[i] = (uint32_t)v;
        phase += w.tw;
    }
    e->phase = phase;
}

const char *func_shape_name(func_shape_t s)
{
    static const char *const names[FUNC_SHAPE_COUNT] = { "SIN", "SQU", "TRI", "RAMP", "DC" };
    return (unsigned)s < FUNC_SHAPE_COUNT ? names[s] : "?";
}
