#include "hw_mock.h"

#include <stdio.h>
#include <string.h>

#include "errors.h"
#include "hw.h"

mock_pwm_t  g_mock_pwm[ECUSTIM_PWM_CHANNELS + 1];
mock_trig_t g_mock_trig;
mock_func_t g_mock_func;
bool g_mock_verbose;

void hw_init(void)
{
    memset(g_mock_pwm, 0, sizeof g_mock_pwm);
    memset(&g_mock_trig, 0, sizeof g_mock_trig);
    trig_engine_init(&g_mock_trig.engine);
    memset(&g_mock_func, 0, sizeof g_mock_func);
    func_engine_init(&g_mock_func.engine);
}

uint32_t hw_sys_clock_hz(void)
{
    return MOCK_SYS_CLOCK_HZ;
}

uint32_t hw_millis(void)
{
    return 0;
}

void hw_serial_number(char *buf, size_t len)
{
    snprintf(buf, len, "SIM0000000000001");
}

void hw_pwm_apply(int ch, bool active, const pwm_timing_t *t, uint32_t level, bool inverted)
{
    if (ch < 1 || ch > ECUSTIM_PWM_CHANNELS) {
        return;
    }
    mock_pwm_t *m = &g_mock_pwm[ch];
    m->active   = active;
    m->inverted = inverted;
    m->level    = level;
    m->timing   = *t;
    m->applies++;

    if (g_mock_verbose) {
        fprintf(stderr, "[hw] PWM%d %s f=%.4f Hz div=%u+%u/16 top=%u level=%u pol=%s\n", ch,
                active ? "ACTIVE" : "idle  ", t->actual_hz, t->div_int, t->div_frac, t->top,
                level, inverted ? "INV" : "NORM");
    }
}

void hw_trig_load(const trig_seg_t *segs, uint16_t n)
{
    trig_engine_load(&g_mock_trig.engine, segs, n, g_mock_trig.running);
    g_mock_trig.loads++;
    if (g_mock_verbose) {
        fprintf(stderr, "[hw] TRIG table loaded: %u segments\n", n);
    }
}

bool hw_trig_set_rpm(double rpm)
{
    if (!trig_engine_set_rpm(&g_mock_trig.engine, MOCK_SYS_CLOCK_HZ, rpm)) {
        return false;
    }
    if (g_mock_verbose && rpm != g_mock_trig.rpm) {
        fprintf(stderr, "[hw] TRIG rpm=%.2f\n", rpm);
    }
    g_mock_trig.rpm = rpm;
    return true;
}

void hw_trig_set_jitter(double pct)
{
    trig_engine_set_jitter(&g_mock_trig.engine, pct);
    g_mock_trig.jitter_pct = pct;
}

void hw_trig_enable(bool active, bool crank_inv, bool cam_inv)
{
    if (active && !g_mock_trig.running) {
        trig_engine_rewind(&g_mock_trig.engine);
    }
    if (g_mock_verbose && (active != g_mock_trig.running)) {
        fprintf(stderr, "[hw] TRIG %s\n", active ? "ACTIVE" : "idle");
    }
    g_mock_trig.running   = active;
    g_mock_trig.crank_inv = crank_inv;
    g_mock_trig.cam_inv   = cam_inv;
}

int hw_meas_edges(meas_src_t src, uint32_t window_ms, meas_result_t *r,
                  void (*poll)(void *ctx), void *ctx)
{
    (void)src;
    (void)window_ms;
    (void)r;
    (void)poll;
    (void)ctx;
    return ECU_ERR_HW_MISSING;  /* no pins to measure on a PC */
}

void hw_func_range(double *vmin, double *vmax)
{
    *vmin = 0.0;
    *vmax = MOCK_FUNC_VREF;
}

double hw_func_vref(void)
{
    return MOCK_FUNC_VREF;
}

double hw_func_sample_rate(void)
{
    return ECUSTIM_FUNC_FS_HZ;
}

void hw_func_load(const func_wave_t *w)
{
    g_mock_func.wave = *w;
    g_mock_func.loads++;
    func_engine_load(&g_mock_func.engine, w);
    if (g_mock_verbose) {
        fprintf(stderr, "[hw] FUNC shape=%s tw=%u amp=%d mid=%d\n",
                func_shape_name((func_shape_t)w->shape), w->tw, w->amp, w->mid);
    }
}

void hw_func_enable(bool active)
{
    if (g_mock_verbose && active != g_mock_func.active) {
        fprintf(stderr, "[hw] FUNC %s\n", active ? "ACTIVE" : "idle (0 V)");
    }
    g_mock_func.active = active;
}

int hw_func_measure(uint32_t window_ms, func_meas_t *r, void (*poll)(void *ctx), void *ctx)
{
    (void)window_ms;
    (void)r;
    (void)poll;
    (void)ctx;
    return ECU_ERR_HW_MISSING;  /* no ADC on a PC */
}

void hw_enter_bootloader(void)
{
    /* nothing to reboot on a PC */
}
