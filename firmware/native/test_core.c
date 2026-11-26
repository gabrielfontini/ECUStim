/*
 * Unit tests for the portable firmware core (pwm_calc, instrument, scpi).
 * Runs on the PC: no hardware needed.
 */
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#include "errors.h"
#include "hw.h"
#include "hw_mock.h"
#include "instrument.h"
#include "pwm_calc.h"
#include "scpi.h"

static int g_run, g_fail;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        g_run++;                                                                       \
        if (!(cond)) {                                                                 \
            g_fail++;                                                                  \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);   \
        }                                                                              \
    } while (0)

#define CHECK_STR(actual, expected)                                                    \
    do {                                                                               \
        g_run++;                                                                       \
        const char *a_ = (actual), *e_ = (expected);                                   \
        if (strcmp(a_, e_) != 0) {                                                     \
            g_fail++;                                                                  \
            fprintf(stderr, "%s:%d: expected \"%s\", got \"%s\"\n", __FILE__, __LINE__, \
                    e_, a_);                                                           \
        }                                                                              \
    } while (0)

#define CHECK_PREFIX(actual, prefix)                                                   \
    do {                                                                               \
        g_run++;                                                                       \
        const char *a_ = (actual), *p_ = (prefix);                                     \
        if (strncmp(a_, p_, strlen(p_)) != 0) {                                        \
            g_fail++;                                                                  \
            fprintf(stderr, "%s:%d: expected prefix \"%s\", got \"%s\"\n", __FILE__,    \
                    __LINE__, p_, a_);                                                 \
        }                                                                              \
    } while (0)

static instrument_t g_in;
static uint32_t g_now;

static const char *cmd(const char *line)
{
    static char out[SCPI_OUT_MAX];
    scpi_process_line(&g_in, g_now, line, out, sizeof out);
    return out;
}

static void fresh(void)
{
    hw_init();
    inst_init(&g_in);
    g_now = 1000;
}

/* ---------------------------------------------------------------- pwm_calc */

static void test_pwm_calc(void)
{
    const double freqs[] = { 10, 50, 100, 1000, 6000, 20000, 100000, 1000000 };
    for (size_t i = 0; i < sizeof freqs / sizeof freqs[0]; i++) {
        pwm_timing_t t;
        CHECK(pwm_calc(MOCK_SYS_CLOCK_HZ, freqs[i], &t));
        CHECK(fabs(t.actual_hz - freqs[i]) / freqs[i] < 0.001);
        CHECK(t.div_int >= 1);
        CHECK(t.top <= 65534);
    }

    pwm_timing_t t;
    /* 1 kHz from 125 MHz: no divider needed, full 16-bit-ish resolution */
    CHECK(pwm_calc(MOCK_SYS_CLOCK_HZ, 1000, &t));
    CHECK(t.div_int == 1 && t.div_frac == 15);
    CHECK(t.actual_hz > 999.99 && t.actual_hz < 1000.01);

    /* Limits of what the hardware can do */
    CHECK(!pwm_calc(MOCK_SYS_CLOCK_HZ, 5, &t));        /* too slow */
    CHECK(!pwm_calc(MOCK_SYS_CLOCK_HZ, 100e6, &t));    /* too fast */
    CHECK(!pwm_calc(MOCK_SYS_CLOCK_HZ, 0, &t));
    CHECK(!pwm_calc(MOCK_SYS_CLOCK_HZ, -1, &t));

    /* Duty levels */
    CHECK(pwm_calc(MOCK_SYS_CLOCK_HZ, 1000, &t));
    uint32_t top_p1 = (uint32_t)t.top + 1;
    CHECK(pwm_level(&t, 0) == 0);
    CHECK(pwm_level(&t, 100) == top_p1);
    CHECK(pwm_level(&t, 150) == top_p1);
    CHECK(pwm_level(&t, -5) == 0);
    uint32_t q = pwm_level(&t, 25);
    CHECK(q >= top_p1 / 4 - 1 && q <= top_p1 / 4 + 1);
}

/* ------------------------------------------------------------------ basics */

static void test_idn_and_help(void)
{
    fresh();
    CHECK_STR(cmd("*IDN?"), "ECUStim,ECUStim-RP2040,SIM0000000000001,0.3.0");
    CHECK_STR(cmd("*idn?"), "ECUStim,ECUStim-RP2040,SIM0000000000001,0.3.0");
    CHECK_STR(cmd("*OPC?"), "1");
    CHECK_STR(cmd("SYST:VERS?"), "0.3.0");
    CHECK_PREFIX(cmd("HELP?"), "*IDN?,*RST,*OPC?,OUTPut[?],PWM#:FREQuency[?]");
    CHECK_STR(cmd("OUTP ON"), "OK");
    CHECK_STR(cmd("SYST:BOOT 1"), "ERR -108,\"Parameter not allowed\"");
    CHECK(!g_in.bootloader_req);
    CHECK_STR(cmd("SYST:BOOTLOADER"), "OK");
    CHECK(g_in.bootloader_req);
    CHECK_STR(cmd("OUTP?"), "0");                   /* outputs off before rebooting */
    CHECK_STR(cmd("SYST:BOOT?"), "ERR -113,\"Undefined header\"");
    CHECK_STR(cmd(""), "");
    CHECK_STR(cmd("   "), "");
}

static void test_boot_state_is_safe(void)
{
    fresh();
    CHECK_STR(cmd("OUTP?"), "0");
    for (int ch = 1; ch <= ECUSTIM_PWM_CHANNELS; ch++) {
        CHECK(!g_mock_pwm[ch].active);
        CHECK(!g_in.pwm[ch - 1].enabled);
    }
}

static void test_pwm_set_and_query(void)
{
    fresh();
    CHECK_STR(cmd("PWM1:FREQ 2000"), "OK");
    CHECK_STR(cmd("PWM1:FREQ?"), "2000");
    CHECK_STR(cmd("pwm1:frequency 2500"), "OK");      /* long form, lower case */
    CHECK_STR(cmd("PWM1:FREQuency?"), "2500");
    CHECK_STR(cmd("PWM1:DUTY 25"), "OK");
    CHECK_STR(cmd("PWM1:DUTY?"), "25");
    CHECK_STR(cmd("PWM1:DUTYCYCLE 12.5"), "OK");
    CHECK_STR(cmd("PWM1:DUTY?"), "12.5");
    CHECK_STR(cmd("PWM1:STAT?"), "0");
    CHECK_STR(cmd("PWM1:STAT ON"), "OK");
    CHECK_STR(cmd("PWM1:STATE?"), "1");
    CHECK_STR(cmd("PWM1:POL?"), "NORM");
    CHECK_STR(cmd("PWM1:POL INV"), "OK");
    CHECK_STR(cmd("PWM1:POLARITY?"), "INV");
    CHECK_STR(cmd("PWM1:POL normal"), "OK");
    CHECK_STR(cmd("PWM1:POL?"), "NORM");
    CHECK_STR(cmd("PWM1:FREQ 1000"), "OK");
    CHECK_STR(cmd("PWM1:FREQ?"), "1000");                    /* what was asked */
    CHECK_STR(cmd("PWM1:FREQ:ACT?"), "1000.002");           /* what comes out */
    CHECK_STR(cmd("PWM1:FREQ:ACT 5"), "ERR -113,\"Undefined header\"");
    CHECK_STR(cmd("PWM4:FREQ 1e5"), "OK");
    CHECK_STR(cmd("PWM4:FREQ?"), "100000");
}

static void test_output_gating(void)
{
    fresh();
    CHECK_STR(cmd("PWM2:FREQ 500;DUTY 40;STAT ON"), "OK;OK;OK");
    CHECK(!g_mock_pwm[2].active);                 /* OUTP still OFF */
    CHECK_STR(cmd("OUTP ON"), "OK");
    CHECK(g_mock_pwm[2].active);
    CHECK(!g_mock_pwm[1].active);                 /* channel 1 never enabled */
    CHECK(fabs(g_mock_pwm[2].timing.actual_hz - 500) < 0.01);
    uint32_t top_p1 = (uint32_t)g_mock_pwm[2].timing.top + 1;
    CHECK(g_mock_pwm[2].level == (uint32_t)lround(0.40 * top_p1));
    CHECK_STR(cmd("OUTP OFF"), "OK");
    CHECK(!g_mock_pwm[2].active);
    CHECK_STR(cmd("OUTPUT 1"), "OK");
    CHECK(g_mock_pwm[2].active);
    CHECK_STR(cmd("PWM2:STAT 0"), "OK");
    CHECK(!g_mock_pwm[2].active);
}

static void test_reset(void)
{
    fresh();
    CHECK_STR(cmd("PWM3:FREQ 300;DUTY 10;STAT ON;:OUTP ON;:SYST:WDOG 500"), "OK;OK;OK;OK;OK");
    CHECK(g_mock_pwm[3].active);
    CHECK_STR(cmd("*RST"), "OK");
    CHECK(!g_mock_pwm[3].active);
    CHECK_STR(cmd("OUTP?"), "0");
    CHECK_STR(cmd("PWM3:FREQ?"), "1000");
    CHECK_STR(cmd("PWM3:DUTY?"), "50");
    CHECK_STR(cmd("SYST:WDOG?"), "0");
}

/* --------------------------------------------------------- implied paths */

static void test_implied_path(void)
{
    fresh();
    CHECK_STR(cmd("PWM2:FREQ 100;DUTY 30"), "OK;OK");
    CHECK_STR(cmd("PWM2:DUTY?"), "30");
    CHECK_STR(cmd("PWM1:DUTY 10;PWM2:DUTY 20"), "OK;OK");   /* root fallback */
    CHECK_STR(cmd("PWM1:DUTY?;PWM2:DUTY?"), "10;20");
    CHECK_STR(cmd("PWM1:STAT ON;:OUTP ON"), "OK;OK");
    CHECK_STR(cmd("PWM1:STAT ON;OUTP ON"), "OK;OK");         /* root fallback */
    CHECK_STR(cmd("*RST;OUTP?"), "OK;0");
    CHECK_STR(cmd(";;OUTP?;;"), "0");
}

/* ------------------------------------------------------------------ errors */

static void test_errors(void)
{
    fresh();
    CHECK_STR(cmd("PWM1:FREQ 5"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("PWM1:FREQ 2000000"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("PWM1:FREQ nan"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("PWM1:FREQ inf"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("PWM1:DUTY 101"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("PWM1:DUTY -1"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("PWM1:FREQ abc"), "ERR -104,\"Data type error\"");
    CHECK_STR(cmd("PWM1:FREQ 100Hz"), "ERR -104,\"Data type error\"");
    CHECK_STR(cmd("PWM1:FREQ"), "ERR -109,\"Missing parameter\"");
    CHECK_STR(cmd("PWM1:FREQ? 100"), "ERR -108,\"Parameter not allowed\"");
    CHECK_STR(cmd("PWM9:FREQ 100"), "ERR -114,\"Header suffix out of range\"");
    CHECK_STR(cmd("PWM0:FREQ 100"), "ERR -114,\"Header suffix out of range\"");
    CHECK_STR(cmd("PWM12345:FREQ 100"), "ERR -114,\"Header suffix out of range\"");
    CHECK_STR(cmd("PWM:FREQ 100"), "ERR -113,\"Undefined header\"");
    CHECK_STR(cmd("FOO"), "ERR -113,\"Undefined header\"");
    CHECK_STR(cmd("PWM1:FRE 100"), "ERR -113,\"Undefined header\"");
    CHECK_STR(cmd("STAT"), "ERR -113,\"Undefined header\"");   /* query only */
    CHECK_STR(cmd("*IDN"), "ERR -113,\"Undefined header\"");
    CHECK_STR(cmd("OUTP maybe"), "ERR -104,\"Data type error\"");
    CHECK_STR(cmd("PWM1::FREQ 100"), "ERR -102,\"Syntax error\"");
    CHECK_STR(cmd("?"), "ERR -102,\"Syntax error\"");
    CHECK_STR(cmd("SYST:WDOG 999999"), "ERR -222,\"Data out of range\"");

    /* The first error stops the line; earlier commands already ran */
    CHECK_STR(cmd("PWM1:DUTY 33;PWM1:FREQ 1;PWM1:DUTY 44"), "OK;ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("PWM1:DUTY?"), "33");

    /* Failed set keeps the previous value */
    CHECK_STR(cmd("PWM1:FREQ 1234"), "OK");
    CHECK_STR(cmd("PWM1:FREQ 0"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("PWM1:FREQ?"), "1234");

    /* Input too long */
    char longline[SCPI_LINE_MAX + 20];
    memset(longline, 'A', sizeof longline - 1);
    longline[sizeof longline - 1] = '\0';
    CHECK_STR(cmd(longline), "ERR -363,\"Input buffer overrun\"");
}

/* ---------------------------------------------------------------- watchdog */

static void test_watchdog(void)
{
    fresh();
    CHECK_STR(cmd("PWM1:STAT ON;:OUTP ON;:SYST:WDOG 100"), "OK;OK;OK");
    CHECK(g_mock_pwm[1].active);

    g_now += 50;
    inst_tick(&g_in, g_now);
    CHECK(g_mock_pwm[1].active);

    CHECK_STR(cmd("OUTP?"), "1");                 /* heartbeat */
    g_now += 90;
    inst_tick(&g_in, g_now);
    CHECK(g_mock_pwm[1].active);

    g_now += 200;
    inst_tick(&g_in, g_now);
    CHECK(!g_mock_pwm[1].active);                 /* tripped */
    CHECK(g_in.wdog_tripped);
    CHECK_STR(cmd("OUTP?"), "0");

    CHECK_STR(cmd("OUTP ON"), "OK");              /* explicit re-arm */
    CHECK(g_mock_pwm[1].active);
    CHECK(!g_in.wdog_tripped);

    /* Disabled watchdog never trips */
    CHECK_STR(cmd("SYST:WDOG 0"), "OK");
    g_now += 1000000;
    inst_tick(&g_in, g_now);
    CHECK(g_mock_pwm[1].active);

    /* Timer wrap-around safe */
    fresh();
    g_now = 0xFFFFFFF0u;
    CHECK_STR(cmd("PWM1:STAT ON;:OUTP ON;:SYST:WDOG 100"), "OK;OK;OK");
    g_now += 50;  /* wraps */
    inst_tick(&g_in, g_now);
    CHECK(g_mock_pwm[1].active);
}

/* ------------------------------------------------------------------ status */

static void test_status_json(void)
{
    fresh();
    CHECK_STR(cmd("PWM1:FREQ 6000;DUTY 50;STAT ON;:OUTP ON"), "OK;OK;OK;OK");
    const char *s = cmd("STAT?");
    CHECK_PREFIX(s, "{\"outp\":true,\"wdog_ms\":0,\"wdog_trip\":false,\"pwm\":[");
    CHECK(strstr(s, "{\"ch\":1,\"on\":true,\"active\":true,\"freq\":6000,\"freq_act\":6000.096,"
                    "\"duty\":50,\"pol\":\"NORM\"}"));
    CHECK(strstr(s, "{\"ch\":4,\"on\":false,\"active\":false,\"freq\":1000,\"freq_act\":1000.002,"
                    "\"duty\":50,\"pol\":\"NORM\"}"));
    CHECK(s[strlen(s) - 1] == '}');

    CHECK_STR(cmd("SYST:LIM?"),
              "{\"pwm_channels\":4,\"pwm_freq_min\":10,\"pwm_freq_max\":1000000,"
              "\"pwm_duty_min\":0,\"pwm_duty_max\":100,\"crank_rpm_min\":10,\"crank_rpm_max\":20000,"
              "\"crank_teeth_max\":180,\"cam_teeth_max\":36,\"jitter_max\":20,\"ramp_max_s\":3600,"
              "\"meas_max_ms\":2000,\"func_freq_min\":0.01,\"func_freq_max\":100000,\"func_vmin\":0,"
              "\"func_vmax\":3.3,\"func_sample_rate\":1000000,\"wdog_max_ms\":60000}");
}

/* ----------------------------------------------------------- trigger wheel */

static trig_seg_t g_segs[TRIG_MAX_SEGS];

typedef struct {
    uint32_t total, crank_rises, cam_rises, crank_high, cam_high, longest_low;
} wheel_stats_t;

static wheel_stats_t wheel_stats(const trig_seg_t *s, uint16_t n)
{
    wheel_stats_t w = { 0 };
    for (uint16_t i = 0; i < n; i++) {
        const uint8_t prev = s[(i + n - 1) % n].pins;  /* wraps: the wheel is a loop */
        w.total += s[i].len;
        if ((s[i].pins & TRIG_PIN_CRANK) && !(prev & TRIG_PIN_CRANK)) w.crank_rises++;
        if ((s[i].pins & TRIG_PIN_CAM) && !(prev & TRIG_PIN_CAM)) w.cam_rises++;
        if (s[i].pins & TRIG_PIN_CRANK) w.crank_high += s[i].len;
        if (s[i].pins & TRIG_PIN_CAM) w.cam_high += s[i].len;
        if (!(s[i].pins & TRIG_PIN_CRANK) && s[i].len > w.longest_low) w.longest_low = s[i].len;
    }
    return w;
}

static void test_trig_build(void)
{
    trig_cfg_t c = { .teeth = 60, .missing = 2, .cam_teeth = 1, .cam_width = 2000 };
    uint16_t n = trig_build(&c, g_segs, TRIG_MAX_SEGS);
    wheel_stats_t w = wheel_stats(g_segs, n);
    CHECK(n == 232);                      /* 58 teeth x (high + low) x 2 revs */
    CHECK(w.total == TRIG_UNITS_PER_CYCLE);
    CHECK(w.crank_rises == 116);
    CHECK(w.crank_high == 116 * 300);     /* 3 deg high per 6 deg tooth */
    CHECK(w.longest_low == 1500);         /* gap: half tooth + 2 missing = 15 deg */
    CHECK(w.cam_rises == 0);
    CHECK(g_segs[0].pins == TRIG_PIN_CRANK && g_segs[0].len == 300);  /* tooth 1 at 0 deg */

    /* 36-1 + one 20 deg cam pulse at 90 deg */
    c = (trig_cfg_t){ .teeth = 36, .missing = 1, .cam = true, .cam_teeth = 1,
                      .cam_width = 2000, .cam_phase = 9000 };
    n = trig_build(&c, g_segs, TRIG_MAX_SEGS);
    w = wheel_stats(g_segs, n);
    CHECK(w.total == TRIG_UNITS_PER_CYCLE);
    CHECK(w.crank_rises == 70);
    CHECK(w.cam_rises == 1);
    CHECK(w.cam_high == 2000);
    CHECK(w.longest_low == 1500);         /* gap: half tooth 5 deg + 1 missing 10 deg */

    /* cam pulse wrapping across 720 -> 0 */
    c.cam_phase = 71000;
    n = trig_build(&c, g_segs, TRIG_MAX_SEGS);
    w = wheel_stats(g_segs, n);
    CHECK(w.cam_rises == 1 && w.cam_high == 2000 && w.total == TRIG_UNITS_PER_CYCLE);

    /* 4 cam teeth */
    c.cam_teeth = 4;
    c.cam_phase = 0;
    n = trig_build(&c, g_segs, TRIG_MAX_SEGS);
    w = wheel_stats(g_segs, n);
    CHECK(w.cam_rises == 4 && w.cam_high == 8000);

    /* dropped tooth (fault injection) */
    c = (trig_cfg_t){ .teeth = 60, .missing = 2, .drop = 5, .cam_teeth = 1, .cam_width = 1 };
    n = trig_build(&c, g_segs, TRIG_MAX_SEGS);
    w = wheel_stats(g_segs, n);
    CHECK(w.crank_rises == 114);

    /* pitch that is not a whole number of units: still exactly 720 deg */
    c = (trig_cfg_t){ .teeth = 7, .missing = 0, .cam_teeth = 1, .cam_width = 1 };
    n = trig_build(&c, g_segs, TRIG_MAX_SEGS);
    w = wheel_stats(g_segs, n);
    CHECK(w.total == TRIG_UNITS_PER_CYCLE && w.crank_rises == 14);

    /* biggest wheel fits */
    c = (trig_cfg_t){ .teeth = ECUSTIM_CRANK_TEETH_MAX, .missing = 0, .cam = true,
                      .cam_teeth = ECUSTIM_CAM_TEETH_MAX, .cam_width = 100 };
    n = trig_build(&c, g_segs, TRIG_MAX_SEGS);
    CHECK(n > 0);
    CHECK(wheel_stats(g_segs, n).total == TRIG_UNITS_PER_CYCLE);

    /* invalid configurations */
    c = (trig_cfg_t){ .teeth = 60, .missing = 60, .cam_teeth = 1, .cam_width = 1 };
    CHECK(trig_build(&c, g_segs, TRIG_MAX_SEGS) == 0);
    c = (trig_cfg_t){ .teeth = 0, .cam_teeth = 1, .cam_width = 1 };
    CHECK(trig_build(&c, g_segs, TRIG_MAX_SEGS) == 0);
    c = (trig_cfg_t){ .teeth = 60, .missing = 2, .cam = true, .cam_teeth = 2, .cam_width = 36000 };
    CHECK(trig_build(&c, g_segs, TRIG_MAX_SEGS) == 0);   /* cam pulses would overlap */
    c = (trig_cfg_t){ .teeth = 60, .missing = 2, .cam_teeth = 1, .cam_width = 1 };
    CHECK(trig_build(&c, g_segs, 10) == 0);              /* does not fit */
}

static uint64_t engine_cycles(trig_engine_t *e, uint32_t words)
{
    uint64_t sum = 0;
    for (uint32_t i = 0; i < words; i++) {
        sum += trig_word_cycles(trig_engine_next_word(e));
    }
    return sum;
}

static trig_engine_t g_eng;

static void test_trig_engine(void)
{
    trig_cfg_t c = { .teeth = 60, .missing = 2, .cam_teeth = 1, .cam_width = 1 };
    uint16_t n = trig_build(&c, g_segs, TRIG_MAX_SEGS);
    trig_engine_init(&g_eng);
    trig_engine_load(&g_eng, g_segs, n, false);

    /* 3000 rpm: one 720 deg cycle = 40 ms = 5 000 000 cycles at 125 MHz */
    CHECK(trig_engine_set_rpm(&g_eng, MOCK_SYS_CLOCK_HZ, 3000));
    int64_t one = (int64_t)engine_cycles(&g_eng, n);
    CHECK(one >= 4999999 && one <= 5000001);
    /* No drift over many cycles: the remainder is carried. What is left is
     * the Q16 quantisation of cycles-per-unit: < 1 ppm, far below the
     * crystal's own tolerance (~30 ppm). */
    double hundred = (double)engine_cycles(&g_eng, (uint32_t)n * 100u);
    CHECK(fabs(hundred - 5e8) / 5e8 < 1e-6);

    /* Awkward RPM, still exact on average */
    CHECK(trig_engine_set_rpm(&g_eng, MOCK_SYS_CLOCK_HZ, 7777));
    trig_engine_rewind(&g_eng);
    double expect = 125e6 * 120.0 / 7777.0 * 1000.0;
    double got = (double)engine_cycles(&g_eng, (uint32_t)n * 1000u);
    CHECK(fabs(got - expect) / expect < 1e-6);

    /* Pins follow the table */
    trig_engine_rewind(&g_eng);
    for (uint16_t i = 0; i < n; i++) {
        CHECK(trig_word_pins(trig_engine_next_word(&g_eng)) == g_segs[i].pins);
    }

    /* Limits of the RPM range are representable */
    CHECK(trig_engine_set_rpm(&g_eng, MOCK_SYS_CLOCK_HZ, ECUSTIM_CRANK_RPM_MIN));
    CHECK(trig_engine_set_rpm(&g_eng, MOCK_SYS_CLOCK_HZ, ECUSTIM_CRANK_RPM_MAX));
    CHECK(!trig_engine_set_rpm(&g_eng, MOCK_SYS_CLOCK_HZ, 0));
    CHECK(!trig_engine_set_rpm(&g_eng, MOCK_SYS_CLOCK_HZ, 1));  /* would overflow Q16 */

    /* 20 000 rpm: the shortest segment still has plenty of cycles */
    trig_engine_rewind(&g_eng);
    uint32_t shortest = UINT32_MAX;
    for (uint16_t i = 0; i < n; i++) {
        uint32_t cyc = trig_word_cycles(trig_engine_next_word(&g_eng));
        if (cyc < shortest) shortest = cyc;
    }
    CHECK(shortest > 3000);

    /* Jitter: individual segments move, the average stays put */
    CHECK(trig_engine_set_rpm(&g_eng, MOCK_SYS_CLOCK_HZ, 3000));
    trig_engine_set_jitter(&g_eng, 5.0);
    trig_engine_rewind(&g_eng);
    uint32_t base = trig_word_cycles(trig_engine_next_word(&g_eng));
    bool moved = false;
    for (int k = 0; k < 50; k++) {
        trig_engine_rewind(&g_eng);
        uint32_t cyc = trig_word_cycles(trig_engine_next_word(&g_eng));
        if (cyc != base) moved = true;
        CHECK(cyc > 20833 * 0.949 && cyc < 20833 * 1.051);  /* 3 deg at 3000 rpm +-5 % */
    }
    CHECK(moved);
    trig_engine_rewind(&g_eng);
    double avg = (double)engine_cycles(&g_eng, (uint32_t)n * 200u) / 200.0;
    CHECK(fabs(avg - 5e6) / 5e6 < 0.002);
    trig_engine_set_jitter(&g_eng, 0);

    /* Table swap happens only at the 720 deg boundary */
    trig_engine_rewind(&g_eng);
    for (int i = 0; i < 10; i++) {
        (void)trig_engine_next_word(&g_eng);
    }
    trig_cfg_t c2 = { .teeth = 36, .missing = 1, .cam_teeth = 1, .cam_width = 1 };
    static trig_seg_t segs2[TRIG_MAX_SEGS];
    uint16_t n2 = trig_build(&c2, segs2, TRIG_MAX_SEGS);
    trig_engine_load(&g_eng, segs2, n2, true);
    bool old_ok = true;
    for (uint16_t i = 10; i < n; i++) {
        if (trig_word_pins(trig_engine_next_word(&g_eng)) != g_segs[i].pins) old_ok = false;
    }
    CHECK(old_ok);                                   /* finished the old cycle */
    CHECK(g_eng.idx == 0);
    uint64_t newcycle = engine_cycles(&g_eng, n2);    /* then the new wheel */
    CHECK(newcycle >= 4999999 && newcycle <= 5000001);
    CHECK(g_eng.nseg[g_eng.active] == n2);
}

static void test_scpi_crank(void)
{
    fresh();
    CHECK_STR(cmd("CRANK:PATT?"), "60-2");
    CHECK_STR(cmd("CRANK:RPM?"), "1000");
    CHECK_STR(cmd("CRANK:STAT?;:CAM:STAT?"), "0;0");
    CHECK(!g_mock_trig.running);

    CHECK_STR(cmd("CRANK:PATT 36-1;RPM 3000;STAT ON"), "OK;OK;OK");
    CHECK(!g_mock_trig.running);                     /* OUTP still OFF */
    CHECK_STR(cmd("OUTP ON"), "OK");
    CHECK(g_mock_trig.running);
    CHECK(g_mock_trig.rpm == 3000);
    CHECK_STR(cmd("CRANK:PATTERN?"), "36-1");
    CHECK_STR(cmd("crank:pattern \"24-1\""), "OK");
    CHECK_STR(cmd("CRANK:PATT?"), "24-1");
    CHECK_STR(cmd("CRANK:PATT '12'"), "OK");
    CHECK_STR(cmd("CRANK:PATT?"), "12-0");
    CHECK_STR(cmd("OUTP OFF"), "OK");
    CHECK(!g_mock_trig.running);

    CHECK_STR(cmd("CRANK:PATT 60-60"), "ERR -221,\"Settings conflict\"");
    CHECK_STR(cmd("CRANK:PATT 0"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("CRANK:PATT 200-1"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("CRANK:PATT abc"), "ERR -104,\"Data type error\"");
    CHECK_STR(cmd("CRANK:PATT 60-"), "ERR -104,\"Data type error\"");
    CHECK_STR(cmd("CRANK:PATT?"), "12-0");           /* unchanged after errors */
    CHECK_STR(cmd("CRANK:RPM 5"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("CRANK:RPM 30000"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("CRANK:JITT 5"), "OK");
    CHECK(g_mock_trig.jitter_pct == 5);
    CHECK_STR(cmd("CRANK:JITT 25"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("CRANK:POL INV"), "OK");
    CHECK(g_mock_trig.crank_inv);
    CHECK_STR(cmd("CRANK:POL?"), "INV");
}

static void test_scpi_ramp(void)
{
    fresh();
    g_now = 10000;
    CHECK_STR(cmd("CRANK:RPM 1000;RAMP 3000,2"), "OK;OK");
    CHECK_STR(cmd("CRANK:RAMP?"), "1");
    inst_tick(&g_in, 11000);                          /* halfway */
    CHECK(fabs(g_in.trig.rpm - 2000) < 0.5);
    CHECK(fabs(g_mock_trig.rpm - 2000) < 0.5);
    inst_tick(&g_in, 12500);                          /* past the end */
    CHECK(g_in.trig.rpm == 3000 && !g_in.trig.ramping);
    CHECK_STR(cmd("CRANK:RAMP?"), "0");

    /* ramp down, then a direct RPM command cancels it */
    g_now = 20000;
    CHECK_STR(cmd("CRANK:RAMP 1000, 10"), "OK");
    inst_tick(&g_in, 25000);
    CHECK(fabs(g_in.trig.rpm - 2000) < 0.5);
    CHECK_STR(cmd("CRANK:RPM 800"), "OK");
    inst_tick(&g_in, 26000);
    CHECK(g_in.trig.rpm == 800 && !g_in.trig.ramping);

    CHECK_STR(cmd("CRANK:RAMP 3000,0"), "OK");        /* 0 s = jump */
    CHECK(g_in.trig.rpm == 3000);
    CHECK_STR(cmd("CRANK:RAMP 3000"), "ERR -109,\"Missing parameter\"");
    CHECK_STR(cmd("CRANK:RAMP 3000,1,2"), "ERR -108,\"Parameter not allowed\"");
    CHECK_STR(cmd("CRANK:RAMP 30000,1"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("CRANK:RAMP 3000,-1"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("CRANK:RAMP x,1"), "ERR -104,\"Data type error\"");
}

static void test_scpi_faults_and_cam(void)
{
    fresh();
    CHECK_STR(cmd("CRANK:DROP 5"), "OK");
    CHECK_STR(cmd("CRANK:DROP?"), "5");
    CHECK_STR(cmd("CRANK:DROP 61"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("CRANK:DROP 2.5"), "ERR -104,\"Data type error\"");
    CHECK_STR(cmd("CRANK:PATT 36-1"), "OK");
    CHECK_STR(cmd("CRANK:DROP?"), "5");               /* tooth 5 still exists */
    CHECK_STR(cmd("CRANK:PATT 4-1"), "OK");
    CHECK_STR(cmd("CRANK:DROP?"), "0");               /* it does not any more */
    CHECK_STR(cmd("CRANK:DROP 0"), "OK");

    CHECK_STR(cmd("CRANK:PATT 60-2;:CAM:STAT ON;TEETH 1;WIDTH 30;PHASE 90"), "OK;OK;OK;OK;OK");
    CHECK_STR(cmd("CAM:STAT?;TEETH?;WIDT?;PHAS?"), "1;1;30;90");
    CHECK_STR(cmd("CAM:PHASE 720"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("CAM:TEETH 2;WIDTH 400"), "OK;ERR -221,\"Settings conflict\"");
    CHECK_STR(cmd("CAM:WIDTH?"), "30");
    CHECK_STR(cmd("CAM:TEETH 0"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("CAM:POL INV"), "OK");
    CHECK(g_mock_trig.cam_inv);

    /* the loaded table really has the cam pulses */
    trig_engine_t *e = &g_mock_trig.engine;
    wheel_stats_t w = wheel_stats(e->seg[e->active], e->nseg[e->active]);
    CHECK(w.cam_rises == 2 && w.cam_high == 6000 && w.total == TRIG_UNITS_PER_CYCLE);
}

static void test_trig_safety(void)
{
    fresh();
    CHECK_STR(cmd("CRANK:STAT ON;:OUTP ON;:SYST:WDOG 100"), "OK;OK;OK");
    CHECK(g_mock_trig.running);
    g_now += 500;
    inst_tick(&g_in, g_now);
    CHECK(!g_mock_trig.running);                      /* watchdog stops the crank too */
    CHECK_STR(cmd("OUTP ON"), "OK");
    CHECK(g_mock_trig.running);
    CHECK_STR(cmd("*RST"), "OK");
    CHECK(!g_mock_trig.running);
    CHECK_STR(cmd("CRANK:PATT?;RPM?;STAT?"), "60-2;1000;0");

    /* measurement: parameters on a query, no hardware on the PC */
    CHECK_STR(cmd("MEAS:EDG? CRANK,100"), "ERR -241,\"Hardware missing\"");
    CHECK_STR(cmd("MEASURE:EDGES? pwm1,100"), "ERR -241,\"Hardware missing\"");
    CHECK_STR(cmd("MEAS:EDG? FOO,100"), "ERR -104,\"Data type error\"");
    CHECK_STR(cmd("MEAS:EDG? CRANK"), "ERR -109,\"Missing parameter\"");
    CHECK_STR(cmd("MEAS:EDG? CRANK,0"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("MEAS:EDG? CRANK,99999"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("MEAS:EDG CRANK,100"), "ERR -113,\"Undefined header\"");

    const char *s = cmd("STAT?");
    CHECK(strstr(s, "\"crank\":{\"on\":false,\"active\":false,\"pattern\":\"60-2\",\"rpm\":1000,"
                    "\"rpm_target\":1000,\"ramping\":false,\"jitter\":0,\"drop\":0,\"pol\":\"NORM\"}"));
    CHECK(strstr(s, "\"cam\":{\"on\":false,\"teeth\":1,\"width\":20,\"phase\":0,\"pol\":\"NORM\"}"));
}

/* -------------------------------------------------------- function generator */

static uint32_t g_dds[20000];

static void test_func_engine(void)
{
    func_engine_t e;
    func_engine_init(&e);
    const double fs = 1e6, vref = 3.3;

    /* 1 kHz sine, 2 Vpp around 1.65 V: exactly 1000 samples per period */
    func_wave_t w = func_wave_make(FUNC_SIN, 1000, 2.0, 1.65, 50, fs, vref);
    func_engine_load(&e, &w);
    func_engine_fill(&e, g_dds, 10000);
    uint32_t mn = 4095, mx = 0, up = 0;
    double sum = 0;
    for (int i = 0; i < 10000; i++) {
        if (g_dds[i] < mn) mn = g_dds[i];
        if (g_dds[i] > mx) mx = g_dds[i];
        sum += g_dds[i];
        if (i > 0 && g_dds[i - 1] < 2048 && g_dds[i] >= 2048) up++;
    }
    CHECK(abs((int)mx - 3288) <= 2);          /* (1.65 + 1) / 3.3 * 4095 */
    CHECK(abs((int)mn - 806) <= 2);           /* (1.65 - 1) / 3.3 * 4095 */
    CHECK(fabs(sum / 10000 - 2047.5) < 2);
    CHECK(up == 9);                           /* 10 periods; the one at sample 0 has no "before" */

    /* sine purity: compare with the ideal curve */
    double err = 0;
    for (int i = 0; i < 1000; i++) {
        double ideal = 2047.5 + 1240.9 * sin(2 * M_PI * i / 1000.0);
        double d = fabs((double)g_dds[i] - ideal);
        if (d > err) err = d;
    }
    CHECK(err < 2.5);                         /* within ~2 LSB everywhere */

    /* frequency resolution: fs / 2^32 */
    w = func_wave_make(FUNC_SIN, 1234.5678, 1, 1.65, 50, fs, vref);
    CHECK(fabs(w.tw * fs / 4294967296.0 - 1234.5678) < 0.00024);

    /* square, 25 % duty */
    w = func_wave_make(FUNC_SQUARE, 1000, 3.3, 1.65, 25, fs, vref);
    func_engine_load(&e, &w);
    func_engine_fill(&e, g_dds, 20000);
    uint32_t high = 0;
    for (int i = 0; i < 20000; i++) {
        CHECK(g_dds[i] == 0 || g_dds[i] == 4095);
        if (g_dds[i] == 4095) high++;
    }
    CHECK(abs((int)high - 5000) <= 20);

    /* triangle and ramp hit both ends */
    w = func_wave_make(FUNC_TRIANGLE, 1000, 3.3, 1.65, 50, fs, vref);
    func_engine_load(&e, &w);
    func_engine_fill(&e, g_dds, 2000);
    mn = 4095; mx = 0;
    for (int i = 0; i < 2000; i++) {
        if (g_dds[i] < mn) mn = g_dds[i];
        if (g_dds[i] > mx) mx = g_dds[i];
        if (i > 0) CHECK(abs((int)g_dds[i] - (int)g_dds[i - 1]) <= 9);  /* 2 x 4095 / 1000 */
    }
    CHECK(mn <= 4 && mx >= 4091);

    w = func_wave_make(FUNC_RAMP, 1000, 3.3, 1.65, 50, fs, vref);
    func_engine_load(&e, &w);
    func_engine_fill(&e, g_dds, 1000);
    int drops = 0;
    for (int i = 1; i < 1000; i++) {
        if (g_dds[i] < g_dds[i - 1]) drops++;
    }
    CHECK(drops <= 1);                        /* rises, then one reset */

    /* DC */
    w = func_wave_make(FUNC_DC, 1000, 2, 1.0, 50, fs, vref);
    func_engine_load(&e, &w);
    func_engine_fill(&e, g_dds, 100);
    CHECK(g_dds[0] == 1241 && g_dds[99] == 1241);

    /* phase-continuous frequency change: no jump at the switch */
    w = func_wave_make(FUNC_SIN, 1000, 3.0, 1.65, 50, fs, vref);
    func_engine_load(&e, &w);
    func_engine_fill(&e, g_dds, 250);
    w = func_wave_make(FUNC_SIN, 2000, 3.0, 1.65, 50, fs, vref);
    func_engine_load(&e, &w);
    func_engine_fill(&e, g_dds + 250, 10);
    /* a discontinuity would jump up to ~3700 codes; the steepest normal step
     * of a 3 Vpp, 2 kHz sine at 1 MS/s is 1861 * 2 pi * 2000 / 1e6 = ~23 */
    CHECK(abs((int)g_dds[250] - (int)g_dds[249]) <= 24);
}

static void test_scpi_func(void)
{
    fresh();
    CHECK_STR(cmd("FUNC:SHAP?;FREQ?;VPP?;OFFS?;STAT?"), "SIN;1000;1;1.65;0");
    CHECK(!g_mock_func.active);

    CHECK_STR(cmd("FUNC:SHAP SQU;FREQ 5000;VPP 3;DUTY 25"), "OK;OK;OK;OK");
    CHECK_STR(cmd("FUNC:SHAPE?"), "SQU");
    CHECK_STR(cmd("FUNCTION:SHAPE sinusoid"), "OK");
    CHECK_STR(cmd("FUNC:SHAP?"), "SIN");
    CHECK_STR(cmd("FUNC:SHAP triangle"), "OK");
    CHECK_STR(cmd("FUNC:SHAP noise"), "ERR -104,\"Data type error\"");

    /* levels must fit the output range */
    CHECK_STR(cmd("FUNC:VPP 3.3;OFFS 1.65"), "OK;OK");
    CHECK_STR(cmd("FUNC:OFFS 1"), "ERR -221,\"Settings conflict\"");   /* would go below 0 V */
    CHECK_STR(cmd("FUNC:OFFS?"), "1.65");
    CHECK_STR(cmd("FUNC:VPP 4"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("FUNC:FREQ 200000"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("FUNC:FREQ 0.001"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("FUNC:DUTY 101"), "ERR -222,\"Data out of range\"");

    CHECK_STR(cmd("FUNC:APPL RAMP,2000,1,1"), "OK");
    CHECK_STR(cmd("FUNC:APPL?"), "RAMP,2000,1,1");
    CHECK_STR(cmd("FUNC:APPL SIN,1000"), "ERR -109,\"Missing parameter\"");
    CHECK_STR(cmd("FUNC:APPL FOO,1,1,1"), "ERR -104,\"Data type error\"");
    CHECK_STR(cmd("FUNC:APPL SIN,1000,3,3"), "ERR -221,\"Settings conflict\"");
    CHECK_STR(cmd("FUNC:APPL?"), "RAMP,2000,1,1");                     /* unchanged */
    CHECK_STR(cmd("FUNC:APPL DC,1,0,3.3"), "OK");                       /* DC ignores Vpp */

    /* the hardware got the right wave */
    CHECK_STR(cmd("FUNC:APPL SIN,1000,2,1.65"), "OK");
    CHECK(g_mock_func.wave.shape == FUNC_SIN);
    CHECK(abs(g_mock_func.wave.amp - 1241) <= 1);
    CHECK(abs(g_mock_func.wave.mid - 2048) <= 1);

    /* gating and safety */
    CHECK_STR(cmd("FUNC:STAT ON"), "OK");
    CHECK(!g_mock_func.active);
    CHECK_STR(cmd("OUTP ON"), "OK");
    CHECK(g_mock_func.active);
    CHECK_STR(cmd("SYST:WDOG 100"), "OK");
    g_now += 500;
    inst_tick(&g_in, g_now);
    CHECK(!g_mock_func.active);
    CHECK_STR(cmd("OUTP ON"), "OK");
    CHECK(g_mock_func.active);
    CHECK_STR(cmd("*RST"), "OK");
    CHECK(!g_mock_func.active);
    CHECK_STR(cmd("FUNC:APPL?"), "SIN,1000,1,1.65");

    CHECK_STR(cmd("FUNC:MEAS? 100"), "ERR -241,\"Hardware missing\"");
    CHECK_STR(cmd("FUNC:MEAS? 0"), "ERR -222,\"Data out of range\"");
    CHECK_STR(cmd("FUNC:MEAS?"), "ERR -109,\"Missing parameter\"");

    const char *s = cmd("STAT?");
    CHECK(strstr(s, ",\"func\":{\"on\":false,\"active\":false,\"shape\":\"SIN\",\"freq\":1000,"
                    "\"vpp\":1,\"offset\":1.65,\"duty\":50}}"));
}

int main(void)
{
    test_pwm_calc();
    test_idn_and_help();
    test_boot_state_is_safe();
    test_pwm_set_and_query();
    test_output_gating();
    test_reset();
    test_implied_path();
    test_errors();
    test_watchdog();
    test_status_json();
    test_trig_build();
    test_trig_engine();
    test_scpi_crank();
    test_scpi_ramp();
    test_scpi_faults_and_cam();
    test_trig_safety();
    test_func_engine();
    test_scpi_func();

    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail ? 1 : 0;
}
