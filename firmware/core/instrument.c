#include "instrument.h"

#include <math.h>
#include <string.h>

#include "errors.h"
#include "hw.h"

#if ECUSTIM_HAS_TRIG
/* Scratch for table builds: static so it stays off the MCU stack. */
static trig_seg_t s_segs[TRIG_MAX_SEGS];
#endif

/* ------------------------------------------------------------------ PWM */
#if ECUSTIM_HAS_PWM

static bool ch_valid(int ch)
{
    return ch >= 1 && ch <= ECUSTIM_PWM_CHANNELS;
}

bool inst_pwm_active(const instrument_t *in, int ch)
{
    return ch_valid(ch) && in->output && in->pwm[ch - 1].enabled;
}

static void apply_pwm(instrument_t *in, int ch)
{
    const pwm_chan_t *c = &in->pwm[ch - 1];
    hw_pwm_apply(ch, inst_pwm_active(in, ch), &c->timing,
                 pwm_level(&c->timing, c->duty_pct), c->inverted);
}

#endif /* ECUSTIM_HAS_PWM */

/* -------------------------------------------------------------- trigger */
#if ECUSTIM_HAS_TRIG

bool inst_trig_active(const instrument_t *in)
{
    return in->output && in->trig.enabled;
}

static void apply_trig(instrument_t *in)
{
    hw_trig_enable(inst_trig_active(in), in->trig.crank_inv, in->trig.cam_inv);
}

/* Validates cfg by building it; loads it into the generator on success. */
static int trig_load_cfg(instrument_t *in, const trig_cfg_t *cfg)
{
    uint16_t n = trig_build(cfg, s_segs, TRIG_MAX_SEGS);
    if (n == 0) {
        return ECU_ERR_SETTINGS_CONFLICT;
    }
    in->trig.cfg = *cfg;
    hw_trig_load(s_segs, n);
    return ECU_OK;
}

#endif /* ECUSTIM_HAS_TRIG */

/* ----------------------------------------------------------------- func */
#if ECUSTIM_HAS_FUNC

bool inst_func_active(const instrument_t *in)
{
    return in->output && in->func.enabled;
}

static void apply_func(instrument_t *in)
{
    hw_func_enable(inst_func_active(in));
}

/* Checks that a state fits the output range, then loads it. */
static int func_load_state(instrument_t *in, const func_state_t *f)
{
    double vmin, vmax;
    hw_func_range(&vmin, &vmax);
    const double eps = 1e-9;
    const double half = (f->shape == FUNC_DC) ? 0.0 : f->vpp / 2.0;
    if (f->offset_v - half < vmin - eps || f->offset_v + half > vmax + eps) {
        return ECU_ERR_SETTINGS_CONFLICT;  /* would clip */
    }
    const func_wave_t w = func_wave_make(f->shape, f->freq_hz, f->vpp, f->offset_v - vmin,
                                         f->duty_pct, hw_func_sample_rate(), hw_func_vref());
    in->func = *f;
    hw_func_load(&w);
    return ECU_OK;
}

#endif /* ECUSTIM_HAS_FUNC */

static void apply_all(instrument_t *in)
{
#if ECUSTIM_HAS_PWM
    for (int ch = 1; ch <= ECUSTIM_PWM_CHANNELS; ch++) {
        apply_pwm(in, ch);
    }
#endif
#if ECUSTIM_HAS_TRIG
    apply_trig(in);
#endif
#if ECUSTIM_HAS_FUNC
    apply_func(in);
#endif
}

/* ---------------------------------------------------------------- reset */

void inst_reset(instrument_t *in)
{
    memset(in, 0, sizeof *in);
#if ECUSTIM_HAS_PWM
    const uint32_t sys_hz = hw_sys_clock_hz();
    for (int i = 0; i < ECUSTIM_PWM_CHANNELS; i++) {
        pwm_chan_t *c = &in->pwm[i];
        c->freq_hz  = ECUSTIM_PWM_FREQ_DEFAULT_HZ;
        c->duty_pct = ECUSTIM_PWM_DUTY_DEFAULT_PCT;
        (void)pwm_calc(sys_hz, c->freq_hz, &c->timing);
    }
#endif

#if ECUSTIM_HAS_TRIG
    trig_state_t *t = &in->trig;
    t->rpm = t->rpm_target = ECUSTIM_CRANK_RPM_DEFAULT;
    const trig_cfg_t def = {
        .teeth     = 60,
        .missing   = 2,
        .drop      = 0,
        .cam       = false,
        .cam_teeth = 1,
        .cam_width = 20u * TRIG_UNITS_PER_DEG,
        .cam_phase = 0,
    };
    hw_trig_enable(false, false, false);
    (void)hw_trig_set_rpm(t->rpm);
    hw_trig_set_jitter(0.0);
    (void)trig_load_cfg(in, &def);
#endif

#if ECUSTIM_HAS_FUNC
    double vmin, vmax;
    hw_func_range(&vmin, &vmax);
    const func_state_t f = {
        .enabled  = false,
        .shape    = FUNC_SIN,
        .freq_hz  = ECUSTIM_FUNC_FREQ_DEFAULT_HZ,
        .vpp      = ECUSTIM_FUNC_VPP_DEFAULT,
        .offset_v = (vmin + vmax) / 2.0,
        .duty_pct = 50.0,
    };
    hw_func_enable(false);
    (void)func_load_state(in, &f);
#endif

    apply_all(in);
}

void inst_init(instrument_t *in)
{
    inst_reset(in);
}

int inst_set_output(instrument_t *in, bool on)
{
    in->output = on;
    if (on) {
        in->wdog_tripped = false;
    }
    apply_all(in);
    return ECU_OK;
}

/* ---------------------------------------------------------- PWM setters */
#if ECUSTIM_HAS_PWM

int inst_pwm_set_freq(instrument_t *in, int ch, double hz)
{
    if (!ch_valid(ch)) {
        return ECU_ERR_SUFFIX_RANGE;
    }
    if (isnan(hz) || hz < ECUSTIM_PWM_FREQ_MIN_HZ || hz > ECUSTIM_PWM_FREQ_MAX_HZ) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    pwm_timing_t t;
    if (!pwm_calc(hw_sys_clock_hz(), hz, &t)) {
        return ECU_ERR_EXEC;
    }
    pwm_chan_t *c = &in->pwm[ch - 1];
    c->freq_hz = hz;
    c->timing  = t;
    apply_pwm(in, ch);
    return ECU_OK;
}

int inst_pwm_set_duty(instrument_t *in, int ch, double pct)
{
    if (!ch_valid(ch)) {
        return ECU_ERR_SUFFIX_RANGE;
    }
    if (isnan(pct) || pct < 0.0 || pct > 100.0) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    in->pwm[ch - 1].duty_pct = pct;
    apply_pwm(in, ch);
    return ECU_OK;
}

int inst_pwm_set_enabled(instrument_t *in, int ch, bool on)
{
    if (!ch_valid(ch)) {
        return ECU_ERR_SUFFIX_RANGE;
    }
    in->pwm[ch - 1].enabled = on;
    apply_pwm(in, ch);
    return ECU_OK;
}

int inst_pwm_set_inverted(instrument_t *in, int ch, bool inv)
{
    if (!ch_valid(ch)) {
        return ECU_ERR_SUFFIX_RANGE;
    }
    in->pwm[ch - 1].inverted = inv;
    apply_pwm(in, ch);
    return ECU_OK;
}

const pwm_chan_t *inst_pwm(const instrument_t *in, int ch)
{
    return ch_valid(ch) ? &in->pwm[ch - 1] : NULL;
}

#endif /* ECUSTIM_HAS_PWM */

/* -------------------------------------------------------- crank setters */
#if ECUSTIM_HAS_TRIG

int inst_crank_set_enabled(instrument_t *in, bool on)
{
    in->trig.enabled = on;
    apply_trig(in);
    return ECU_OK;
}

int inst_crank_set_pattern(instrument_t *in, uint32_t teeth, uint32_t missing)
{
    if (teeth < 1 || teeth > ECUSTIM_CRANK_TEETH_MAX) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    if (missing >= teeth) {
        return ECU_ERR_SETTINGS_CONFLICT;
    }
    trig_cfg_t c = in->trig.cfg;
    c.teeth   = (uint16_t)teeth;
    c.missing = (uint16_t)missing;
    if (c.drop > c.teeth) {
        c.drop = 0;  /* the dropped tooth no longer exists */
    }
    return trig_load_cfg(in, &c);
}

static int set_rpm_now(instrument_t *in, double rpm)
{
    if (!hw_trig_set_rpm(rpm)) {
        return ECU_ERR_EXEC;
    }
    in->trig.rpm = rpm;
    return ECU_OK;
}

static bool rpm_valid(double rpm)
{
    return !isnan(rpm) && rpm >= ECUSTIM_CRANK_RPM_MIN && rpm <= ECUSTIM_CRANK_RPM_MAX;
}

int inst_crank_set_rpm(instrument_t *in, double rpm)
{
    if (!rpm_valid(rpm)) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    in->trig.ramping    = false;
    in->trig.rpm_target = rpm;
    return set_rpm_now(in, rpm);
}

int inst_crank_ramp(instrument_t *in, double target_rpm, double seconds)
{
    if (!rpm_valid(target_rpm)) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    if (isnan(seconds) || seconds < 0.0 || seconds > ECUSTIM_RAMP_MAX_S) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    uint32_t ms = (uint32_t)llround(seconds * 1000.0);
    if (ms == 0) {
        return inst_crank_set_rpm(in, target_rpm);
    }
    trig_state_t *t = &in->trig;
    t->ramp_from  = t->rpm;
    t->rpm_target = target_rpm;
    t->ramp_t0_ms = in->last_cmd_ms;
    t->ramp_ms    = ms;
    t->ramping    = true;
    return ECU_OK;
}

int inst_crank_set_jitter(instrument_t *in, double pct)
{
    if (isnan(pct) || pct < 0.0 || pct > ECUSTIM_JITTER_MAX_PCT) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    in->trig.jitter_pct = pct;
    hw_trig_set_jitter(pct);
    return ECU_OK;
}

int inst_crank_set_drop(instrument_t *in, uint32_t tooth)
{
    if (tooth > in->trig.cfg.teeth) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    trig_cfg_t c = in->trig.cfg;
    c.drop = (uint16_t)tooth;
    return trig_load_cfg(in, &c);
}

int inst_crank_set_inverted(instrument_t *in, bool inv)
{
    in->trig.crank_inv = inv;
    apply_trig(in);
    return ECU_OK;
}

int inst_cam_set_enabled(instrument_t *in, bool on)
{
    trig_cfg_t c = in->trig.cfg;
    c.cam = on;
    return trig_load_cfg(in, &c);
}

int inst_cam_set_teeth(instrument_t *in, uint32_t teeth)
{
    if (teeth < 1 || teeth > ECUSTIM_CAM_TEETH_MAX) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    trig_cfg_t c = in->trig.cfg;
    c.cam_teeth = (uint16_t)teeth;
    if (c.cam_width >= TRIG_UNITS_PER_CYCLE / c.cam_teeth) {
        return ECU_ERR_SETTINGS_CONFLICT;  /* pulses would overlap */
    }
    return trig_load_cfg(in, &c);
}

int inst_cam_set_width(instrument_t *in, double deg)
{
    if (isnan(deg) || deg < 0.01 || deg >= 720.0) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    trig_cfg_t c = in->trig.cfg;
    c.cam_width = (uint32_t)llround(deg * TRIG_UNITS_PER_DEG);
    if (c.cam_width < 1 || c.cam_width >= TRIG_UNITS_PER_CYCLE / c.cam_teeth) {
        return ECU_ERR_SETTINGS_CONFLICT;
    }
    return trig_load_cfg(in, &c);
}

int inst_cam_set_phase(instrument_t *in, double deg)
{
    if (isnan(deg) || deg < 0.0 || deg >= 720.0) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    trig_cfg_t c = in->trig.cfg;
    c.cam_phase = (uint32_t)llround(deg * TRIG_UNITS_PER_DEG) % TRIG_UNITS_PER_CYCLE;
    return trig_load_cfg(in, &c);
}

int inst_cam_set_inverted(instrument_t *in, bool inv)
{
    in->trig.cam_inv = inv;
    apply_trig(in);
    return ECU_OK;
}

#endif /* ECUSTIM_HAS_TRIG */

/* --------------------------------------------------------- func setters */
#if ECUSTIM_HAS_FUNC

int inst_func_set_enabled(instrument_t *in, bool on)
{
    in->func.enabled = on;
    apply_func(in);
    return ECU_OK;
}

int inst_func_set_shape(instrument_t *in, func_shape_t shape)
{
    if ((unsigned)shape >= FUNC_SHAPE_COUNT) {
        return ECU_ERR_DATA_TYPE;
    }
    func_state_t f = in->func;
    f.shape = shape;
    return func_load_state(in, &f);
}

static bool func_freq_valid(double hz)
{
    return !isnan(hz) && hz >= ECUSTIM_FUNC_FREQ_MIN_HZ && hz <= ECUSTIM_FUNC_FREQ_MAX_HZ;
}

int inst_func_set_freq(instrument_t *in, double hz)
{
    if (!func_freq_valid(hz)) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    func_state_t f = in->func;
    f.freq_hz = hz;
    return func_load_state(in, &f);
}

int inst_func_set_vpp(instrument_t *in, double vpp)
{
    double vmin, vmax;
    hw_func_range(&vmin, &vmax);
    if (isnan(vpp) || vpp < 0.0 || vpp > vmax - vmin + 1e-9) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    func_state_t f = in->func;
    f.vpp = vpp;
    return func_load_state(in, &f);
}

int inst_func_set_offset(instrument_t *in, double v)
{
    double vmin, vmax;
    hw_func_range(&vmin, &vmax);
    if (isnan(v) || v < vmin - 1e-9 || v > vmax + 1e-9) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    func_state_t f = in->func;
    f.offset_v = v;
    return func_load_state(in, &f);
}

int inst_func_set_duty(instrument_t *in, double pct)
{
    if (isnan(pct) || pct < 0.0 || pct > 100.0) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    func_state_t f = in->func;
    f.duty_pct = pct;
    return func_load_state(in, &f);
}

int inst_func_apply(instrument_t *in, func_shape_t shape, double hz, double vpp, double offset_v)
{
    double vmin, vmax;
    hw_func_range(&vmin, &vmax);
    if ((unsigned)shape >= FUNC_SHAPE_COUNT) {
        return ECU_ERR_DATA_TYPE;
    }
    if (!func_freq_valid(hz) || isnan(vpp) || vpp < 0.0 || vpp > vmax - vmin + 1e-9 ||
        isnan(offset_v) || offset_v < vmin - 1e-9 || offset_v > vmax + 1e-9) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    func_state_t f = in->func;
    f.shape    = shape;
    f.freq_hz  = hz;
    f.vpp      = vpp;
    f.offset_v = offset_v;
    return func_load_state(in, &f);
}

#endif /* ECUSTIM_HAS_FUNC */

/* -------------------------------------------------------------- system */

int inst_set_wdog(instrument_t *in, uint32_t ms)
{
    if (ms > ECUSTIM_WDOG_MAX_MS) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    in->wdog_ms = ms;
    return ECU_OK;
}

void inst_touch(instrument_t *in, uint32_t now_ms)
{
    in->last_cmd_ms = now_ms;
}

static void tick_ramp(instrument_t *in, uint32_t now_ms)
{
#if !ECUSTIM_HAS_TRIG
    (void)in;
    (void)now_ms;
#else
    trig_state_t *t = &in->trig;
    if (!t->ramping) {
        return;
    }
    const uint32_t el = now_ms - t->ramp_t0_ms;
    double rpm;
    if (el >= t->ramp_ms) {
        rpm = t->rpm_target;
        t->ramping = false;
    } else {
        rpm = t->ramp_from + (t->rpm_target - t->ramp_from) * ((double)el / (double)t->ramp_ms);
    }
    if (rpm != t->rpm) {
        (void)set_rpm_now(in, rpm);
    }
#endif
}

void inst_tick(instrument_t *in, uint32_t now_ms)
{
    tick_ramp(in, now_ms);

    if (in->wdog_ms == 0 || !in->output) {
        return;
    }
    if ((uint32_t)(now_ms - in->last_cmd_ms) > in->wdog_ms) {
        in->output       = false;
        in->wdog_tripped = true;
        apply_all(in);
    }
}
