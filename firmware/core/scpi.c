#include "scpi.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "errors.h"
#include "ecustim_features.h"
#include "hw.h"
#include "ecustim_limits.h"
#include "version.h"

#define MAYBE_UNUSED __attribute__((unused))

/* ------------------------------------------------------------------------ */
/* Errors                                                                   */
/* ------------------------------------------------------------------------ */

const char *ecu_err_str(int code)
{
    switch (code) {
    case ECU_OK:                    return "No error";
    case ECU_ERR_SYNTAX:            return "Syntax error";
    case ECU_ERR_DATA_TYPE:         return "Data type error";
    case ECU_ERR_PARAM_NOT_ALLOWED: return "Parameter not allowed";
    case ECU_ERR_MISSING_PARAM:     return "Missing parameter";
    case ECU_ERR_UNDEF_HEADER:      return "Undefined header";
    case ECU_ERR_SUFFIX_RANGE:      return "Header suffix out of range";
    case ECU_ERR_EXEC:              return "Execution error";
    case ECU_ERR_SETTINGS_CONFLICT: return "Settings conflict";
    case ECU_ERR_HW_MISSING:        return "Hardware missing";
    case ECU_ERR_OUT_OF_RANGE:      return "Data out of range";
    case ECU_ERR_INPUT_OVERRUN:     return "Input buffer overrun";
    default:                        return "Unknown error";
    }
}

void scpi_format_error(int code, char *out, size_t out_len)
{
    if (out_len) {
        snprintf(out, out_len, "ERR %d,\"%s\"", code, ecu_err_str(code));
    }
}

/* ------------------------------------------------------------------------ */
/* Small helpers                                                            */
/* ------------------------------------------------------------------------ */

typedef struct {
    char  *buf;
    size_t len;
    size_t pos;
    bool   overflow;
} sb_t;

static void sb_printf(sb_t *sb, const char *fmt, ...)
{
    if (sb->overflow) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(sb->buf + sb->pos, sb->len - sb->pos, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sb->len - sb->pos) {
        sb->overflow = true;
        return;
    }
    sb->pos += (size_t)n;
}

/* Fixed 4-decimal formatting with trailing zeros stripped. Avoids %g, whose
 * behaviour differs between libc implementations (newlib-nano vs glibc). */
static void fmt_num(double v, char *buf, size_t len)
{
    snprintf(buf, len, "%.4f", v);
    char *dot = strchr(buf, '.');
    if (!dot) {
        return;
    }
    char *end = buf + strlen(buf) - 1;
    while (end > dot && *end == '0') {
        *end-- = '\0';
    }
    if (end == dot) {
        *end = '\0';
    }
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) {
        s++;
    }
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) {
        *--end = '\0';
    }
    return s;
}

static bool word_ieq(const char *a, const char *b)
{
    while (*a && *b) {
        if (toupper((unsigned char)*a) != toupper((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool span_ieq(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (toupper((unsigned char)a[i]) != toupper((unsigned char)b[i])) {
            return false;
        }
    }
    return true;
}

/*
 * SCPI keyword match. In a pattern node the upper-case letters are the short
 * form ("FREQuency" accepts FREQ or FREQUENCY, any case). A trailing '#'
 * means a mandatory numeric suffix ("PWM#" accepts PWM1, pwm4, ...).
 */
static bool kw_match(const char *pat, size_t plen, const char *tok, size_t tlen, int *suffix)
{
    bool has_num = plen > 0 && pat[plen - 1] == '#';
    if (has_num) {
        plen--;
        size_t i = tlen;
        while (i > 0 && isdigit((unsigned char)tok[i - 1])) {
            i--;
        }
        size_t ndig = tlen - i;
        if (ndig == 0) {
            return false;
        }
        if (ndig > 3) {
            *suffix = 1000;  /* certainly out of range */
        } else {
            int v = 0;
            for (size_t k = i; k < tlen; k++) {
                v = v * 10 + (tok[k] - '0');
            }
            *suffix = v;
        }
        tlen = i;
    }

    size_t short_len = 0;
    while (short_len < plen && isupper((unsigned char)pat[short_len])) {
        short_len++;
    }
    if (tlen == short_len) {
        return span_ieq(pat, tok, short_len);
    }
    if (tlen == plen) {
        return span_ieq(pat, tok, plen);
    }
    return false;
}

/* ------------------------------------------------------------------------ */
/* Command execution context and argument parsing                           */
/* ------------------------------------------------------------------------ */

typedef struct {
    instrument_t *inst;
    int           ch;      /* numeric header suffix, 0 if none */
    const char   *arg;     /* NULL if no parameter */
    bool          query;
    char         *out;
    size_t        out_len;
} exec_t;

static int reply(exec_t *e, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(e->out, e->out_len, fmt, ap);
    va_end(ap);
    return (n < 0 || (size_t)n >= e->out_len) ? ECU_ERR_EXEC : ECU_OK;
}

static int reply_num(exec_t *e, double v)
{
    char num[32];
    fmt_num(v, num, sizeof num);
    return reply(e, "%s", num);
}

static int parse_double(const char *s, double *v);

static int arg_double(const exec_t *e, double *v)
{
    if (!e->arg) {
        return ECU_ERR_MISSING_PARAM;
    }
    return parse_double(e->arg, v);
}

static int arg_bool(const exec_t *e, bool *v)
{
    if (!e->arg) {
        return ECU_ERR_MISSING_PARAM;
    }
    if (word_ieq(e->arg, "ON") || word_ieq(e->arg, "1")) {
        *v = true;
    } else if (word_ieq(e->arg, "OFF") || word_ieq(e->arg, "0")) {
        *v = false;
    } else {
        return ECU_ERR_DATA_TYPE;
    }
    return ECU_OK;
}

/* Splits "a,b,c" into trimmed parts (copied into buf). Returns the count. */
MAYBE_UNUSED static int arg_split(const exec_t *e, char *buf, size_t len, char **parts, int max)
{
    if (!e->arg || strlen(e->arg) >= len) {
        return 0;
    }
    strcpy(buf, e->arg);
    int n = 0;
    char *p = buf;
    while (p && n < max) {
        char *comma = strchr(p, ',');
        if (comma) {
            *comma = '\0';
        }
        parts[n++] = trim(p);
        p = comma ? comma + 1 : NULL;
    }
    return p ? max + 1 : n;  /* max + 1 = too many parameters */
}

static int parse_double(const char *s, double *v)
{
    char *end;
    double d = strtod(s, &end);
    if (end == s) {
        return ECU_ERR_DATA_TYPE;
    }
    while (isspace((unsigned char)*end)) {
        end++;
    }
    if (*end) {
        return ECU_ERR_DATA_TYPE;
    }
    *v = d;
    return ECU_OK;
}

/* Non-negative integer parameter. */
MAYBE_UNUSED static int arg_uint(const exec_t *e, uint32_t *v)
{
    double d;
    if (!e->arg) {
        return ECU_ERR_MISSING_PARAM;
    }
    int r = parse_double(e->arg, &d);
    if (r) {
        return r;
    }
    if (isnan(d) || d < 0.0 || d > 1e6) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    if (d != floor(d)) {
        return ECU_ERR_DATA_TYPE;
    }
    *v = (uint32_t)d;
    return ECU_OK;
}

MAYBE_UNUSED static int arg_polarity(const exec_t *e, bool *inv)
{
    if (!e->arg) {
        return ECU_ERR_MISSING_PARAM;
    }
    size_t n = strlen(e->arg);
    int dummy;
    if (kw_match("NORMal", 6, e->arg, n, &dummy)) {
        *inv = false;
        return ECU_OK;
    }
    if (kw_match("INVerted", 8, e->arg, n, &dummy)) {
        *inv = true;
        return ECU_OK;
    }
    return ECU_ERR_DATA_TYPE;
}

#if ECUSTIM_HAS_PWM
static bool pwm_ch_ok(const exec_t *e)
{
    return e->ch >= 1 && e->ch <= ECUSTIM_PWM_CHANNELS;
}
#endif

/* ------------------------------------------------------------------------ */
/* Handlers                                                                 */
/* ------------------------------------------------------------------------ */

static int h_output(exec_t *e)
{
    if (e->query) {
        return reply(e, "%d", e->inst->output ? 1 : 0);
    }
    bool on;
    int r = arg_bool(e, &on);
    return r ? r : inst_set_output(e->inst, on);
}

#if ECUSTIM_HAS_PWM
static int h_pwm_freq(exec_t *e)
{
    if (!pwm_ch_ok(e)) {
        return ECU_ERR_SUFFIX_RANGE;
    }
    if (e->query) {
        return reply_num(e, inst_pwm(e->inst, e->ch)->freq_hz);
    }
    double hz;
    int r = arg_double(e, &hz);
    return r ? r : inst_pwm_set_freq(e->inst, e->ch, hz);
}

/* Frequency really produced after divider/TOP quantisation. */
static int h_pwm_freq_act(exec_t *e)
{
    if (!pwm_ch_ok(e)) {
        return ECU_ERR_SUFFIX_RANGE;
    }
    return reply_num(e, inst_pwm(e->inst, e->ch)->timing.actual_hz);
}

static int h_pwm_duty(exec_t *e)
{
    if (!pwm_ch_ok(e)) {
        return ECU_ERR_SUFFIX_RANGE;
    }
    if (e->query) {
        return reply_num(e, inst_pwm(e->inst, e->ch)->duty_pct);
    }
    double pct;
    int r = arg_double(e, &pct);
    return r ? r : inst_pwm_set_duty(e->inst, e->ch, pct);
}

static int h_pwm_state(exec_t *e)
{
    if (!pwm_ch_ok(e)) {
        return ECU_ERR_SUFFIX_RANGE;
    }
    if (e->query) {
        return reply(e, "%d", inst_pwm(e->inst, e->ch)->enabled ? 1 : 0);
    }
    bool on;
    int r = arg_bool(e, &on);
    return r ? r : inst_pwm_set_enabled(e->inst, e->ch, on);
}

static int h_pwm_pol(exec_t *e)
{
    if (!pwm_ch_ok(e)) {
        return ECU_ERR_SUFFIX_RANGE;
    }
    if (e->query) {
        return reply(e, "%s", inst_pwm(e->inst, e->ch)->inverted ? "INV" : "NORM");
    }
    bool inv;
    int r = arg_polarity(e, &inv);
    return r ? r : inst_pwm_set_inverted(e->inst, e->ch, inv);
}

#endif /* ECUSTIM_HAS_PWM */

#if ECUSTIM_HAS_TRIG
/* ---- crank ---- */

static int h_crank_state(exec_t *e)
{
    if (e->query) {
        return reply(e, "%d", e->inst->trig.enabled ? 1 : 0);
    }
    bool on;
    int r = arg_bool(e, &on);
    return r ? r : inst_crank_set_enabled(e->inst, on);
}

/* "60-2", "36-1", "12" (no missing tooth). Quotes are optional. */
static int h_crank_pattern(exec_t *e)
{
    const trig_cfg_t *c = &e->inst->trig.cfg;
    if (e->query) {
        return reply(e, "%u-%u", (unsigned)c->teeth, (unsigned)c->missing);
    }
    if (!e->arg) {
        return ECU_ERR_MISSING_PARAM;
    }
    char buf[24];
    size_t n = strlen(e->arg);
    if (n >= sizeof buf) {
        return ECU_ERR_DATA_TYPE;
    }
    strcpy(buf, e->arg);
    char *p = buf;
    if ((*p == '"' || *p == '\'') && n >= 2 && buf[n - 1] == *p) {
        buf[n - 1] = '\0';
        p++;
    }
    if (!isdigit((unsigned char)*p)) {
        return ECU_ERR_DATA_TYPE;
    }
    char *end;
    unsigned long teeth = strtoul(p, &end, 10);
    unsigned long missing = 0;
    if (*end == '-') {
        char *m = end + 1;
        if (!isdigit((unsigned char)*m)) {
            return ECU_ERR_DATA_TYPE;
        }
        missing = strtoul(m, &end, 10);
    }
    if (*end) {
        return ECU_ERR_DATA_TYPE;
    }
    if (teeth > 100000 || missing > 100000) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    return inst_crank_set_pattern(e->inst, (uint32_t)teeth, (uint32_t)missing);
}

static int h_crank_rpm(exec_t *e)
{
    if (e->query) {
        return reply_num(e, e->inst->trig.rpm);
    }
    double rpm;
    int r = arg_double(e, &rpm);
    return r ? r : inst_crank_set_rpm(e->inst, rpm);
}

/* CRANK:RAMP <target rpm>,<seconds>    CRANK:RAMP? -> 1 while ramping */
static int h_crank_ramp(exec_t *e)
{
    if (e->query) {
        return reply(e, "%d", e->inst->trig.ramping ? 1 : 0);
    }
    if (!e->arg) {
        return ECU_ERR_MISSING_PARAM;
    }
    char buf[SCPI_LINE_MAX + 1];
    char *parts[2];
    int n = arg_split(e, buf, sizeof buf, parts, 2);
    if (n < 2) {
        return ECU_ERR_MISSING_PARAM;
    }
    if (n > 2) {
        return ECU_ERR_PARAM_NOT_ALLOWED;
    }
    double target, seconds;
    int r = parse_double(parts[0], &target);
    if (!r) {
        r = parse_double(parts[1], &seconds);
    }
    return r ? r : inst_crank_ramp(e->inst, target, seconds);
}

static int h_crank_jitter(exec_t *e)
{
    if (e->query) {
        return reply_num(e, e->inst->trig.jitter_pct);
    }
    double pct;
    int r = arg_double(e, &pct);
    return r ? r : inst_crank_set_jitter(e->inst, pct);
}

static int h_crank_drop(exec_t *e)
{
    if (e->query) {
        return reply(e, "%u", (unsigned)e->inst->trig.cfg.drop);
    }
    uint32_t tooth;
    int r = arg_uint(e, &tooth);
    return r ? r : inst_crank_set_drop(e->inst, tooth);
}

static int h_crank_pol(exec_t *e)
{
    if (e->query) {
        return reply(e, "%s", e->inst->trig.crank_inv ? "INV" : "NORM");
    }
    bool inv;
    int r = arg_polarity(e, &inv);
    return r ? r : inst_crank_set_inverted(e->inst, inv);
}

/* ---- cam ---- */

static int h_cam_state(exec_t *e)
{
    if (e->query) {
        return reply(e, "%d", e->inst->trig.cfg.cam ? 1 : 0);
    }
    bool on;
    int r = arg_bool(e, &on);
    return r ? r : inst_cam_set_enabled(e->inst, on);
}

static int h_cam_teeth(exec_t *e)
{
    if (e->query) {
        return reply(e, "%u", (unsigned)e->inst->trig.cfg.cam_teeth);
    }
    uint32_t n;
    int r = arg_uint(e, &n);
    return r ? r : inst_cam_set_teeth(e->inst, n);
}

static int h_cam_width(exec_t *e)
{
    if (e->query) {
        return reply_num(e, e->inst->trig.cfg.cam_width / (double)TRIG_UNITS_PER_DEG);
    }
    double deg;
    int r = arg_double(e, &deg);
    return r ? r : inst_cam_set_width(e->inst, deg);
}

static int h_cam_phase(exec_t *e)
{
    if (e->query) {
        return reply_num(e, e->inst->trig.cfg.cam_phase / (double)TRIG_UNITS_PER_DEG);
    }
    double deg;
    int r = arg_double(e, &deg);
    return r ? r : inst_cam_set_phase(e->inst, deg);
}

static int h_cam_pol(exec_t *e)
{
    if (e->query) {
        return reply(e, "%s", e->inst->trig.cam_inv ? "INV" : "NORM");
    }
    bool inv;
    int r = arg_polarity(e, &inv);
    return r ? r : inst_cam_set_inverted(e->inst, inv);
}

#endif /* ECUSTIM_HAS_TRIG */

#if ECUSTIM_HAS_MEAS
/* ---- measurement ---- */

static const char *const k_meas_names[MEAS_SRC_COUNT] = {
    "CRANK", "CAM", "PWM1", "PWM2", "PWM3", "PWM4", "IN1", "IN2",
};

static void meas_poll(void *ctx)
{
    instrument_t *in = (instrument_t *)ctx;
    uint32_t now = hw_millis();
    inst_touch(in, now);  /* the host is waiting for us: not a dead link */
    inst_tick(in, now);
}

/* MEAS:EDGes? <source>,<window ms> */
static int h_meas_edges(exec_t *e)
{
    if (!e->arg) {
        return ECU_ERR_MISSING_PARAM;
    }
    char buf[SCPI_LINE_MAX + 1];
    char *parts[2];
    int n = arg_split(e, buf, sizeof buf, parts, 2);
    if (n < 2) {
        return ECU_ERR_MISSING_PARAM;
    }
    if (n > 2) {
        return ECU_ERR_PARAM_NOT_ALLOWED;
    }
    int src = -1;
    for (int i = 0; i < MEAS_SRC_COUNT; i++) {
        if (word_ieq(parts[0], k_meas_names[i])) {
            src = i;
        }
    }
    if (src < 0) {
        return ECU_ERR_DATA_TYPE;
    }
    double ms;
    int r = parse_double(parts[1], &ms);
    if (r) {
        return r;
    }
    if (isnan(ms) || ms < 1.0 || ms > (double)ECUSTIM_MEAS_MAX_MS) {
        return ECU_ERR_OUT_OF_RANGE;
    }

    meas_result_t m;
    r = hw_meas_edges((meas_src_t)src, (uint32_t)ms, &m, meas_poll, e->inst);
    if (r) {
        return r;
    }
    char f[32];
    double freq = (m.edges >= 2 && m.span_us) ? (m.edges - 1) * 1e6 / (double)m.span_us : 0.0;
    fmt_num(freq, f, sizeof f);
    return reply(e,
                 "{\"src\":\"%s\",\"window_ms\":%lu,\"edges\":%lu,\"freq\":%s,"
                 "\"period_min_us\":%lu,\"period_max_us\":%lu,\"overflow\":%s}",
                 k_meas_names[src], (unsigned long)ms, (unsigned long)m.edges, f,
                 (unsigned long)m.period_min_us, (unsigned long)m.period_max_us,
                 m.overflow ? "true" : "false");
}

#endif /* ECUSTIM_HAS_MEAS */

#if ECUSTIM_HAS_FUNC
/* ---- function generator ---- */

static int parse_shape(const char *s, func_shape_t *shape)
{
    static const char *const pats[FUNC_SHAPE_COUNT] = {
        "SINusoid", "SQUare", "TRIangle", "RAMP", "DC",
    };
    size_t n = strlen(s);
    int dummy;
    for (int i = 0; i < FUNC_SHAPE_COUNT; i++) {
        if (kw_match(pats[i], strlen(pats[i]), s, n, &dummy)) {
            *shape = (func_shape_t)i;
            return ECU_OK;
        }
    }
    return ECU_ERR_DATA_TYPE;
}

static int h_func_state(exec_t *e)
{
    if (e->query) {
        return reply(e, "%d", e->inst->func.enabled ? 1 : 0);
    }
    bool on;
    int r = arg_bool(e, &on);
    return r ? r : inst_func_set_enabled(e->inst, on);
}

static int h_func_shape(exec_t *e)
{
    if (e->query) {
        return reply(e, "%s", func_shape_name(e->inst->func.shape));
    }
    if (!e->arg) {
        return ECU_ERR_MISSING_PARAM;
    }
    func_shape_t s;
    int r = parse_shape(e->arg, &s);
    return r ? r : inst_func_set_shape(e->inst, s);
}

static int h_func_freq(exec_t *e)
{
    if (e->query) {
        return reply_num(e, e->inst->func.freq_hz);
    }
    double v;
    int r = arg_double(e, &v);
    return r ? r : inst_func_set_freq(e->inst, v);
}

static int h_func_vpp(exec_t *e)
{
    if (e->query) {
        return reply_num(e, e->inst->func.vpp);
    }
    double v;
    int r = arg_double(e, &v);
    return r ? r : inst_func_set_vpp(e->inst, v);
}

static int h_func_offset(exec_t *e)
{
    if (e->query) {
        return reply_num(e, e->inst->func.offset_v);
    }
    double v;
    int r = arg_double(e, &v);
    return r ? r : inst_func_set_offset(e->inst, v);
}

static int h_func_duty(exec_t *e)
{
    if (e->query) {
        return reply_num(e, e->inst->func.duty_pct);
    }
    double v;
    int r = arg_double(e, &v);
    return r ? r : inst_func_set_duty(e->inst, v);
}

/* FUNC:APPLy <shape>,<Hz>,<Vpp>,<offset V> */
static int h_func_apply(exec_t *e)
{
    if (e->query) {
        const func_state_t *f = &e->inst->func;
        char fr[32], vpp[32], off[32];
        fmt_num(f->freq_hz, fr, sizeof fr);
        fmt_num(f->vpp, vpp, sizeof vpp);
        fmt_num(f->offset_v, off, sizeof off);
        return reply(e, "%s,%s,%s,%s", func_shape_name(f->shape), fr, vpp, off);
    }
    if (!e->arg) {
        return ECU_ERR_MISSING_PARAM;
    }
    char buf[SCPI_LINE_MAX + 1];
    char *parts[4];
    int n = arg_split(e, buf, sizeof buf, parts, 4);
    if (n < 4) {
        return ECU_ERR_MISSING_PARAM;
    }
    if (n > 4) {
        return ECU_ERR_PARAM_NOT_ALLOWED;
    }
    func_shape_t s;
    double hz, vpp, off;
    int r = parse_shape(parts[0], &s);
    if (!r) r = parse_double(parts[1], &hz);
    if (!r) r = parse_double(parts[2], &vpp);
    if (!r) r = parse_double(parts[3], &off);
    return r ? r : inst_func_apply(e->inst, s, hz, vpp, off);
}
static void func_meas_poll(void *ctx)
{
    instrument_t *in = (instrument_t *)ctx;
    uint32_t now = hw_millis();
    inst_touch(in, now);
    inst_tick(in, now);
}

/* FUNC:MEASure? <window ms>: the instrument measures its own output. */
static int h_func_measure(exec_t *e)
{
    double ms;
    int r = arg_double(e, &ms);
    if (r) {
        return r;
    }
    if (isnan(ms) || ms < 1.0 || ms > (double)ECUSTIM_MEAS_MAX_MS) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    func_meas_t m;
    r = hw_func_measure((uint32_t)ms, &m, func_meas_poll, e->inst);
    if (r) {
        return r;
    }
    char vmin[32], vmax[32], vpp[32], mean[32], f[32];
    fmt_num(m.vmin, vmin, sizeof vmin);
    fmt_num(m.vmax, vmax, sizeof vmax);
    fmt_num(m.vmax - m.vmin, vpp, sizeof vpp);
    fmt_num(m.mean, mean, sizeof mean);
    fmt_num(m.freq_hz, f, sizeof f);
    return reply(e,
                 "{\"window_ms\":%lu,\"samples\":%lu,\"vmin\":%s,\"vmax\":%s,\"vpp\":%s,"
                 "\"mean\":%s,\"freq\":%s}",
                 (unsigned long)ms, (unsigned long)m.samples, vmin, vmax, vpp, mean, f);
}
#endif /* ECUSTIM_HAS_FUNC */

static int h_wdog(exec_t *e)
{
    if (e->query) {
        return reply(e, "%lu", (unsigned long)e->inst->wdog_ms);
    }
    double ms;
    int r = arg_double(e, &ms);
    if (r) {
        return r;
    }
    if (isnan(ms) || ms < 0.0 || ms > (double)ECUSTIM_WDOG_MAX_MS) {
        return ECU_ERR_OUT_OF_RANGE;
    }
    return inst_set_wdog(e->inst, (uint32_t)ms);
}

/* SYST:BOOT: outputs off, then (after this reply is sent) reboot into the
 * USB bootloader so new firmware can be loaded without touching the board. */
static int h_bootloader(exec_t *e)
{
    if (e->arg) {
        return ECU_ERR_PARAM_NOT_ALLOWED;
    }
    (void)inst_set_output(e->inst, false);
    e->inst->bootloader_req = true;
    return ECU_OK;
}

static int h_version(exec_t *e)
{
    return reply(e, "%s", ECUSTIM_FW_VERSION);
}

static int h_limits(exec_t *e)
{
    sb_t sb = { e->out, e->out_len, 0, false };
    char a[32], b[32], c[32];
    sb_printf(&sb, "{");
#if ECUSTIM_HAS_PWM
    fmt_num(ECUSTIM_PWM_FREQ_MIN_HZ, a, sizeof a);
    fmt_num(ECUSTIM_PWM_FREQ_MAX_HZ, b, sizeof b);
    sb_printf(&sb, "\"pwm_channels\":%d,\"pwm_freq_min\":%s,\"pwm_freq_max\":%s,"
                   "\"pwm_duty_min\":0,\"pwm_duty_max\":100,",
              ECUSTIM_PWM_CHANNELS, a, b);
#endif
#if ECUSTIM_HAS_TRIG
    fmt_num(ECUSTIM_CRANK_RPM_MIN, a, sizeof a);
    fmt_num(ECUSTIM_CRANK_RPM_MAX, b, sizeof b);
    fmt_num(ECUSTIM_JITTER_MAX_PCT, c, sizeof c);
    sb_printf(&sb, "\"crank_rpm_min\":%s,\"crank_rpm_max\":%s,\"crank_teeth_max\":%d,"
                   "\"cam_teeth_max\":%d,\"jitter_max\":%s,\"ramp_max_s\":%d,",
              a, b, ECUSTIM_CRANK_TEETH_MAX, ECUSTIM_CAM_TEETH_MAX, c, (int)ECUSTIM_RAMP_MAX_S);
#endif
#if ECUSTIM_HAS_MEAS
    sb_printf(&sb, "\"meas_max_ms\":%lu,", (unsigned long)ECUSTIM_MEAS_MAX_MS);
#endif
#if ECUSTIM_HAS_FUNC
    {
        double vmin, vmax;
        char d[32], f[32];
        hw_func_range(&vmin, &vmax);
        fmt_num(ECUSTIM_FUNC_FREQ_MIN_HZ, a, sizeof a);
        fmt_num(ECUSTIM_FUNC_FREQ_MAX_HZ, b, sizeof b);
        fmt_num(vmin, c, sizeof c);
        fmt_num(vmax, d, sizeof d);
        fmt_num(hw_func_sample_rate(), f, sizeof f);
        sb_printf(&sb, "\"func_freq_min\":%s,\"func_freq_max\":%s,\"func_vmin\":%s,"
                       "\"func_vmax\":%s,\"func_sample_rate\":%s,",
                  a, b, c, d, f);
    }
#endif
    sb_printf(&sb, "\"wdog_max_ms\":%lu}", (unsigned long)ECUSTIM_WDOG_MAX_MS);
    return sb.overflow ? ECU_ERR_EXEC : ECU_OK;
}

static int h_status(exec_t *e)
{
    const instrument_t *in = e->inst;
    sb_t sb = { e->out, e->out_len, 0, false };
    sb_printf(&sb, "{\"outp\":%s,\"wdog_ms\":%lu,\"wdog_trip\":%s",
              in->output ? "true" : "false", (unsigned long)in->wdog_ms,
              in->wdog_tripped ? "true" : "false");
#if ECUSTIM_HAS_PWM
    sb_printf(&sb, ",\"pwm\":[");
    for (int ch = 1; ch <= ECUSTIM_PWM_CHANNELS; ch++) {
        const pwm_chan_t *c = inst_pwm(in, ch);
        char f[32], fa[32], d[32];
        fmt_num(c->freq_hz, f, sizeof f);
        fmt_num(c->timing.actual_hz, fa, sizeof fa);
        fmt_num(c->duty_pct, d, sizeof d);
        sb_printf(&sb,
                  "%s{\"ch\":%d,\"on\":%s,\"active\":%s,\"freq\":%s,\"freq_act\":%s,"
                  "\"duty\":%s,\"pol\":\"%s\"}",
                  ch > 1 ? "," : "", ch, c->enabled ? "true" : "false",
                  inst_pwm_active(in, ch) ? "true" : "false", f, fa, d,
                  c->inverted ? "INV" : "NORM");
    }
    sb_printf(&sb, "]");
#endif
#if ECUSTIM_HAS_TRIG
    {
        const trig_state_t *t = &in->trig;
        char rpm[32], tgt[32], jit[32], cw[32], cp[32];
        fmt_num(t->rpm, rpm, sizeof rpm);
        fmt_num(t->rpm_target, tgt, sizeof tgt);
        fmt_num(t->jitter_pct, jit, sizeof jit);
        fmt_num(t->cfg.cam_width / (double)TRIG_UNITS_PER_DEG, cw, sizeof cw);
        fmt_num(t->cfg.cam_phase / (double)TRIG_UNITS_PER_DEG, cp, sizeof cp);
        sb_printf(&sb,
                  ",\"crank\":{\"on\":%s,\"active\":%s,\"pattern\":\"%u-%u\",\"rpm\":%s,"
                  "\"rpm_target\":%s,\"ramping\":%s,\"jitter\":%s,\"drop\":%u,\"pol\":\"%s\"}",
                  t->enabled ? "true" : "false", inst_trig_active(in) ? "true" : "false",
                  (unsigned)t->cfg.teeth, (unsigned)t->cfg.missing, rpm, tgt,
                  t->ramping ? "true" : "false", jit, (unsigned)t->cfg.drop,
                  t->crank_inv ? "INV" : "NORM");
        sb_printf(&sb,
                  ",\"cam\":{\"on\":%s,\"teeth\":%u,\"width\":%s,\"phase\":%s,\"pol\":\"%s\"}",
                  t->cfg.cam ? "true" : "false", (unsigned)t->cfg.cam_teeth, cw, cp,
                  t->cam_inv ? "INV" : "NORM");
    }
#endif
#if ECUSTIM_HAS_FUNC
    {
        const func_state_t *f = &in->func;
        char fr[32], vpp[32], off[32], du[32];
        fmt_num(f->freq_hz, fr, sizeof fr);
        fmt_num(f->vpp, vpp, sizeof vpp);
        fmt_num(f->offset_v, off, sizeof off);
        fmt_num(f->duty_pct, du, sizeof du);
        sb_printf(&sb,
                  ",\"func\":{\"on\":%s,\"active\":%s,\"shape\":\"%s\",\"freq\":%s,\"vpp\":%s,"
                  "\"offset\":%s,\"duty\":%s}",
                  f->enabled ? "true" : "false", inst_func_active(in) ? "true" : "false",
                  func_shape_name(f->shape), fr, vpp, off, du);
    }
#endif
    sb_printf(&sb, "}");
    return sb.overflow ? ECU_ERR_EXEC : ECU_OK;
}

static int h_help(exec_t *e);

/* ------------------------------------------------------------------------ */
/* Command table                                                            */
/* ------------------------------------------------------------------------ */

#define F_SET   1u
#define F_QUERY 2u
#define F_QARGS 4u  /* query takes parameters */

typedef struct {
    const char *pattern;
    uint8_t     flags;
    int       (*fn)(exec_t *e);
} cmd_t;

static const cmd_t k_cmds[] = {
    { "OUTPut",                F_SET | F_QUERY,   h_output        },
#if ECUSTIM_HAS_PWM
    { "PWM#:FREQuency",        F_SET | F_QUERY,   h_pwm_freq      },
    { "PWM#:FREQuency:ACTual", F_QUERY,           h_pwm_freq_act  },
    { "PWM#:DUTYcycle",        F_SET | F_QUERY,   h_pwm_duty      },
    { "PWM#:STATe",            F_SET | F_QUERY,   h_pwm_state     },
    { "PWM#:POLarity",         F_SET | F_QUERY,   h_pwm_pol       },
#endif
#if ECUSTIM_HAS_TRIG
    { "CRANK:STATe",           F_SET | F_QUERY,   h_crank_state   },
    { "CRANK:PATTern",         F_SET | F_QUERY,   h_crank_pattern },
    { "CRANK:RPM",             F_SET | F_QUERY,   h_crank_rpm     },
    { "CRANK:RAMP",            F_SET | F_QUERY,   h_crank_ramp    },
    { "CRANK:JITTer",          F_SET | F_QUERY,   h_crank_jitter  },
    { "CRANK:DROP",            F_SET | F_QUERY,   h_crank_drop    },
    { "CRANK:POLarity",        F_SET | F_QUERY,   h_crank_pol     },
    { "CAM:STATe",             F_SET | F_QUERY,   h_cam_state     },
    { "CAM:TEETH",             F_SET | F_QUERY,   h_cam_teeth     },
    { "CAM:WIDTh",             F_SET | F_QUERY,   h_cam_width     },
    { "CAM:PHASe",             F_SET | F_QUERY,   h_cam_phase     },
    { "CAM:POLarity",          F_SET | F_QUERY,   h_cam_pol       },
#endif
#if ECUSTIM_HAS_MEAS
    { "MEASure:EDGes",         F_QUERY | F_QARGS, h_meas_edges    },
#endif
#if ECUSTIM_HAS_FUNC
    { "FUNCtion:STATe",        F_SET | F_QUERY,   h_func_state    },
    { "FUNCtion:SHAPe",        F_SET | F_QUERY,   h_func_shape    },
    { "FUNCtion:FREQuency",    F_SET | F_QUERY,   h_func_freq     },
    { "FUNCtion:VPP",          F_SET | F_QUERY,   h_func_vpp      },
    { "FUNCtion:OFFSet",       F_SET | F_QUERY,   h_func_offset   },
    { "FUNCtion:DUTYcycle",    F_SET | F_QUERY,   h_func_duty     },
    { "FUNCtion:APPLy",        F_SET | F_QUERY,   h_func_apply    },
    { "FUNCtion:MEASure",      F_QUERY | F_QARGS, h_func_measure  },
#endif
    { "SYSTem:WDOG",           F_SET | F_QUERY,   h_wdog          },
    { "SYSTem:LIMits",         F_QUERY,           h_limits        },
    { "SYSTem:BOOTloader",     F_SET,             h_bootloader    },
    { "SYSTem:VERSion",        F_QUERY,           h_version       },
    { "STATus",                F_QUERY,           h_status        },
    { "HELP",                  F_QUERY,           h_help          },
};
#define N_CMDS (sizeof k_cmds / sizeof k_cmds[0])

static int h_help(exec_t *e)
{
    sb_t sb = { e->out, e->out_len, 0, false };
    sb_printf(&sb, "*IDN?,*RST,*OPC?");
    for (size_t i = 0; i < N_CMDS; i++) {
        const char *q = (k_cmds[i].flags & F_SET) ? "[?]" : "?";
        sb_printf(&sb, ",%s%s", k_cmds[i].pattern, q);
    }
    return sb.overflow ? ECU_ERR_EXEC : ECU_OK;
}

/* Matches a ':'-separated header against one pattern. */
static bool match_header(const char *pattern, char *const *nodes, int nnodes, int *suffix)
{
    int idx = 0;
    const char *p = pattern;
    *suffix = 0;
    while (*p) {
        const char *colon = strchr(p, ':');
        size_t plen = colon ? (size_t)(colon - p) : strlen(p);
        if (idx >= nnodes) {
            return false;
        }
        int s = 0;
        if (!kw_match(p, plen, nodes[idx], strlen(nodes[idx]), &s)) {
            return false;
        }
        if (s) {
            *suffix = s;
        }
        idx++;
        p += plen;
        if (*p == ':') {
            p++;
        }
    }
    return idx == nnodes;
}

#define MAX_NODES 4

/* Looks up a header (without '?'). Returns the command or NULL. */
static const cmd_t *lookup(const char *header, int *suffix, int *err)
{
    char buf[SCPI_PREFIX_MAX * 2];
    if (strlen(header) >= sizeof buf) {
        *err = ECU_ERR_SYNTAX;
        return NULL;
    }
    strcpy(buf, header);

    char *nodes[MAX_NODES];
    int n = 0;
    char *p = buf;
    for (;;) {
        char *colon = strchr(p, ':');
        if (colon) {
            *colon = '\0';
        }
        if (*p == '\0' || n == MAX_NODES) {
            *err = ECU_ERR_SYNTAX;
            return NULL;
        }
        nodes[n++] = p;
        if (!colon) {
            break;
        }
        p = colon + 1;
    }

    for (size_t i = 0; i < N_CMDS; i++) {
        if (match_header(k_cmds[i].pattern, nodes, n, suffix)) {
            return &k_cmds[i];
        }
    }
    *err = ECU_ERR_UNDEF_HEADER;
    return NULL;
}

static int exec_common(instrument_t *in, const char *hdr, bool query, const char *arg,
                       char *out, size_t out_len)
{
    if (arg) {
        return ECU_ERR_PARAM_NOT_ALLOWED;
    }
    if (word_ieq(hdr, "*IDN") && query) {
        char sn[32];
        hw_serial_number(sn, sizeof sn);
        snprintf(out, out_len, "%s,%s,%s,%s", ECUSTIM_MANUFACTURER, ECUSTIM_MODEL, sn,
                 ECUSTIM_FW_VERSION);
        return ECU_OK;
    }
    if (word_ieq(hdr, "*RST") && !query) {
        inst_reset(in);
        snprintf(out, out_len, "OK");
        return ECU_OK;
    }
    if (word_ieq(hdr, "*OPC") && query) {
        snprintf(out, out_len, "1");
        return ECU_OK;
    }
    return ECU_ERR_UNDEF_HEADER;
}

/*
 * Executes one ';'-separated command. `prefix` carries the SCPI implied path
 * between commands of the same line: after "PWM2:FREQ 100", a following
 * "DUTY 30" means "PWM2:DUTY 30". A leading ':' forces the root. If the
 * implied path does not resolve, the header is retried from the root, so
 * "PWM1:FREQ 100;PWM2:FREQ 200" also works.
 */
static int exec_segment(instrument_t *in, char *seg, char *prefix, size_t prefix_len,
                        char *out, size_t out_len)
{
    char *hdr = seg;
    char *arg = NULL;
    char *sp = hdr;
    while (*sp && !isspace((unsigned char)*sp)) {
        sp++;
    }
    if (*sp) {
        *sp = '\0';
        arg = trim(sp + 1);
        if (*arg == '\0') {
            arg = NULL;
        }
    }

    size_t hlen = strlen(hdr);
    bool query = hlen > 0 && hdr[hlen - 1] == '?';
    if (query) {
        hdr[--hlen] = '\0';
    }
    if (hlen == 0) {
        return ECU_ERR_SYNTAX;
    }

    if (hdr[0] == '*') {
        return exec_common(in, hdr, query, arg, out, out_len);
    }

    const char *candidates[2];
    char implied[SCPI_PREFIX_MAX * 2];
    int ncand = 0;
    if (hdr[0] == ':') {
        candidates[ncand++] = hdr + 1;
    } else {
        if (prefix[0]) {
            int n = snprintf(implied, sizeof implied, "%s:%s", prefix, hdr);
            if (n > 0 && (size_t)n < sizeof implied) {
                candidates[ncand++] = implied;
            }
        }
        candidates[ncand++] = hdr;
    }

    const cmd_t *cmd = NULL;
    const char *resolved = NULL;
    int suffix = 0;
    int err = ECU_ERR_UNDEF_HEADER;
    for (int i = 0; i < ncand && !cmd; i++) {
        int e2 = ECU_ERR_UNDEF_HEADER;
        cmd = lookup(candidates[i], &suffix, &e2);
        if (cmd) {
            resolved = candidates[i];
        } else if (i == ncand - 1) {
            err = e2;
        }
    }
    if (!cmd) {
        return err;
    }

    /* Update the implied path: everything before the last ':' */
    const char *last = strrchr(resolved, ':');
    size_t plen = last ? (size_t)(last - resolved) : 0;
    if (plen >= prefix_len) {
        plen = 0;
    }
    memmove(prefix, resolved, plen);
    prefix[plen] = '\0';

    if (query && !(cmd->flags & F_QUERY)) {
        return ECU_ERR_UNDEF_HEADER;
    }
    if (!query && !(cmd->flags & F_SET)) {
        return ECU_ERR_UNDEF_HEADER;
    }
    if (query && arg && !(cmd->flags & F_QARGS)) {
        return ECU_ERR_PARAM_NOT_ALLOWED;
    }

    exec_t e = { in, suffix, arg, query, out, out_len };
    out[0] = '\0';
    int r = cmd->fn(&e);
    if (r == ECU_OK && !query) {
        snprintf(out, out_len, "OK");
    }
    return r;
}

void scpi_process_line(instrument_t *in, uint32_t now_ms, const char *line,
                       char *out, size_t out_len)
{
    if (!out_len) {
        return;
    }
    out[0] = '\0';
    inst_touch(in, now_ms);

    size_t n = strlen(line);
    if (n > SCPI_LINE_MAX) {
        scpi_format_error(ECU_ERR_INPUT_OVERRUN, out, out_len);
        return;
    }
    char buf[SCPI_LINE_MAX + 1];
    memcpy(buf, line, n + 1);

    char prefix[SCPI_PREFIX_MAX] = "";
    size_t pos = 0;
    bool any = false;
    char *seg = buf;
    while (seg) {
        char *semi = strchr(seg, ';');
        if (semi) {
            *semi = '\0';
        }
        char *s = trim(seg);
        if (*s) {
            if (any) {
                if (pos + 2 >= out_len) {
                    return;
                }
                out[pos++] = ';';
                out[pos] = '\0';
            }
            int r = exec_segment(in, s, prefix, sizeof prefix, out + pos, out_len - pos);
            if (r != ECU_OK) {
                scpi_format_error(r, out + pos, out_len - pos);
                return;
            }
            pos += strlen(out + pos);
            any = true;
        }
        seg = semi ? semi + 1 : NULL;
    }
}
