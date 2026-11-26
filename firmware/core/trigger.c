#include "trigger.h"

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "ecustim_limits.h"

/* ------------------------------------------------------------------------ */
/* Table builder                                                            */
/* ------------------------------------------------------------------------ */

#define TRIG_MAX_EDGES (4u * ECUSTIM_CRANK_TEETH_MAX + 2u * ECUSTIM_CAM_TEETH_MAX + 4u)

/* Static scratch: keeps this off the (small) MCU stack. Not re-entrant. */
static uint32_t s_edges[TRIG_MAX_EDGES];

/* Start of tooth position i (0-based), rounded to the nearest unit. */
static uint32_t tooth_pos(uint32_t i, uint32_t n)
{
    return (uint32_t)(((uint64_t)i * TRIG_UNITS_PER_REV * 2u + n) / (2u * n));
}

static uint32_t tooth_mid(uint32_t i, uint32_t n)
{
    return (tooth_pos(i, n) + tooth_pos(i + 1u, n)) / 2u;
}

static bool tooth_present(const trig_cfg_t *c, uint32_t i)
{
    return i < (uint32_t)(c->teeth - c->missing) && (c->drop == 0 || i + 1u != c->drop);
}

static bool crank_level(const trig_cfg_t *c, uint32_t a)
{
    const uint32_t n  = c->teeth;
    const uint32_t ar = a % TRIG_UNITS_PER_REV;
    uint32_t i = (uint32_t)((uint64_t)ar * n / TRIG_UNITS_PER_REV);
    if (i >= n) {
        i = n - 1u;
    }
    while (i + 1u < n && tooth_pos(i + 1u, n) <= ar) {
        i++;
    }
    while (i > 0 && tooth_pos(i, n) > ar) {
        i--;
    }
    return tooth_present(c, i) && ar < tooth_mid(i, n);
}

static uint32_t cam_start(const trig_cfg_t *c, uint32_t k)
{
    const uint32_t t = c->cam_teeth;
    uint32_t off = (uint32_t)(((uint64_t)k * TRIG_UNITS_PER_CYCLE * 2u + t) / (2u * t));
    return (c->cam_phase + off) % TRIG_UNITS_PER_CYCLE;
}

static bool cam_level(const trig_cfg_t *c, uint32_t a)
{
    if (!c->cam) {
        return false;
    }
    for (uint32_t k = 0; k < c->cam_teeth; k++) {
        uint32_t d = (a + TRIG_UNITS_PER_CYCLE - cam_start(c, k)) % TRIG_UNITS_PER_CYCLE;
        if (d < c->cam_width) {
            return true;
        }
    }
    return false;
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static bool cfg_valid(const trig_cfg_t *c)
{
    if (c->teeth < 1 || c->teeth > ECUSTIM_CRANK_TEETH_MAX) {
        return false;
    }
    if (c->missing >= c->teeth || c->drop > c->teeth) {
        return false;
    }
    if (c->cam) {
        if (c->cam_teeth < 1 || c->cam_teeth > ECUSTIM_CAM_TEETH_MAX) {
            return false;
        }
        if (c->cam_width < 1 || c->cam_width >= TRIG_UNITS_PER_CYCLE / c->cam_teeth) {
            return false;
        }
        if (c->cam_phase >= TRIG_UNITS_PER_CYCLE) {
            return false;
        }
    }
    return true;
}

uint16_t trig_build(const trig_cfg_t *cfg, trig_seg_t *out, uint16_t max)
{
    if (!cfg_valid(cfg) || max == 0) {
        return 0;
    }

    uint32_t ne = 0;
    s_edges[ne++] = 0;
    for (uint32_t r = 0; r < 2; r++) {
        for (uint32_t i = 0; i < cfg->teeth; i++) {
            s_edges[ne++] = r * TRIG_UNITS_PER_REV + tooth_pos(i, cfg->teeth);
            s_edges[ne++] = r * TRIG_UNITS_PER_REV + tooth_mid(i, cfg->teeth);
        }
    }
    if (cfg->cam) {
        for (uint32_t k = 0; k < cfg->cam_teeth; k++) {
            uint32_t s = cam_start(cfg, k);
            s_edges[ne++] = s;
            s_edges[ne++] = (s + cfg->cam_width) % TRIG_UNITS_PER_CYCLE;
        }
    }
    qsort(s_edges, ne, sizeof s_edges[0], cmp_u32);

    uint16_t n = 0;
    for (uint32_t j = 0; j < ne; j++) {
        const uint32_t a = s_edges[j];
        uint32_t next = TRIG_UNITS_PER_CYCLE;
        for (uint32_t k = j + 1; k < ne; k++) {
            if (s_edges[k] != a) {
                next = s_edges[k];
                break;
            }
        }
        if (j > 0 && s_edges[j - 1] == a) {
            continue;  /* duplicate edge */
        }
        const uint32_t len = next - a;
        if (len == 0) {
            continue;
        }
        const uint8_t pins = (uint8_t)((crank_level(cfg, a) ? TRIG_PIN_CRANK : 0u) |
                                       (cam_level(cfg, a) ? TRIG_PIN_CAM : 0u));
        if (n > 0 && out[n - 1].pins == pins) {
            out[n - 1].len += len;  /* no edge here (missing tooth, ...) */
        } else {
            if (n == max) {
                return 0;
            }
            out[n].len  = len;
            out[n].pins = pins;
            n++;
        }
    }
    return n;
}

/* ------------------------------------------------------------------------ */
/* Run-time engine                                                          */
/* ------------------------------------------------------------------------ */

void trig_engine_init(trig_engine_t *e)
{
    memset(e, 0, sizeof *e);
    e->rng = 0x2545F491u;
}

void trig_engine_rewind(trig_engine_t *e)
{
    if (e->pending) {
        e->active  = (uint8_t)(e->active ^ 1u);
        e->pending = false;
    }
    e->idx  = 0;
    e->frac = 0;
}

void trig_engine_load(trig_engine_t *e, const trig_seg_t *segs, uint16_t n, bool running)
{
    if (n > TRIG_MAX_SEGS) {
        n = TRIG_MAX_SEGS;
    }
    if (!running) {
        memcpy(e->seg[0], segs, n * sizeof segs[0]);
        e->nseg[0] = n;
        e->active  = 0;
        e->pending = false;
        e->idx     = 0;
        e->frac    = 0;
        return;
    }
    /* The interrupt only swaps when `pending` is set, and it cannot run in
     * the middle of this function's critical part on a single core, so the
     * inactive table can be rewritten safely after clearing the flag. */
    e->pending = false;
    atomic_signal_fence(memory_order_seq_cst);
    const uint8_t inactive = (uint8_t)(e->active ^ 1u);
    memcpy(e->seg[inactive], segs, n * sizeof segs[0]);
    e->nseg[inactive] = n;
    atomic_signal_fence(memory_order_seq_cst);
    e->pending = true;
}

bool trig_engine_set_rpm(trig_engine_t *e, uint32_t sys_hz, double rpm)
{
    if (!(rpm > 0.0)) {
        return false;
    }
    /* cycles per unit = sys_hz / (rpm / 60 * units_per_rev) */
    double q = (double)sys_hz * 60.0 * 65536.0 / (rpm * (double)TRIG_UNITS_PER_REV);
    if (q < 1.0 || q >= 4294967295.0) {
        return false;
    }
    e->q16 = (uint32_t)llround(q);
    return true;
}

void trig_engine_set_jitter(trig_engine_t *e, double pct)
{
    if (!(pct > 0.0)) {
        e->jitter_q16 = 0;
        return;
    }
    e->jitter_q16 = (uint32_t)llround(pct / 100.0 * 65536.0);
}

TRIG_RAMFUNC uint32_t trig_engine_next_word(trig_engine_t *e)
{
    if (e->idx == 0 && e->pending) {
        e->active  = (uint8_t)(e->active ^ 1u);
        e->pending = false;
    }
    const uint8_t a = e->active;
    if (e->nseg[a] == 0) {
        return 1000u << 2;  /* nothing loaded: pins low */
    }
    const trig_seg_t *s = &e->seg[a][e->idx];

    uint64_t acc = (uint64_t)s->len * e->q16 + e->frac;
    e->frac = (uint32_t)(acc & 0xFFFFu);
    uint64_t cyc = acc >> 16;

    const uint32_t jit = e->jitter_q16;
    if (jit) {
        uint32_t x = e->rng;  /* xorshift32 */
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        e->rng = x;
        const int32_t r = (int32_t)(((uint64_t)x * (2u * jit + 1u)) >> 32) - (int32_t)jit;
        const int64_t prod = (int64_t)cyc * r;
        const int64_t d = prod >= 0 ? (int64_t)((uint64_t)prod >> 16) : -(int64_t)((uint64_t)(-prod) >> 16);
        const int64_t c2 = (int64_t)cyc + d;
        cyc = c2 > 0 ? (uint64_t)c2 : 0u;
    }

    if (cyc < TRIG_PIO_OVERHEAD) {
        cyc = TRIG_PIO_OVERHEAD;
    }
    uint64_t hold = cyc - TRIG_PIO_OVERHEAD;
    if (hold > TRIG_HOLD_MAX) {
        hold = TRIG_HOLD_MAX;
    }

    if (++e->idx >= e->nseg[a]) {
        e->idx = 0;
    }
    return ((uint32_t)hold << 2) | (s->pins & 3u);
}
