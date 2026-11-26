/*
 * ECUStim - crank/cam trigger-wheel generator (portable, unit-tested on PC).
 *
 * One 4-stroke engine cycle (720 deg = 2 crank revolutions) is described as
 * a table of segments: "hold these pin levels for this many angle units".
 * At run time the engine converts each segment into exact system-clock
 * cycles for the current RPM and hands it to the PIO state machine as one
 * 32-bit word:
 *
 *     bits [1:0]  pin levels (bit0 = crank, bit1 = cam)
 *     bits [31:2] hold time - TRIG_PIO_OVERHEAD, in system clock cycles
 *
 * A fractional accumulator carries the rounding remainder from segment to
 * segment, so the average RPM is exact - no drift over long runs.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define TRIG_UNITS_PER_DEG    100u
#define TRIG_UNITS_PER_REV    36000u
#define TRIG_UNITS_PER_CYCLE  72000u     /* 720 deg */
#define TRIG_MAX_SEGS         1024u
#define TRIG_PIO_OVERHEAD     3u         /* fixed cycles per word in the PIO program */
#define TRIG_HOLD_MAX         0x3FFFFFFFu

#define TRIG_PIN_CRANK        1u
#define TRIG_PIN_CAM          2u

/* Time-critical code goes to RAM on the RP2040 (no flash cache misses). */
#if defined(ECUSTIM_RP2040)
#define TRIG_RAMFUNC __attribute__((section(".time_critical.trig")))
#else
#define TRIG_RAMFUNC
#endif

typedef struct {
    uint16_t teeth;      /* N: tooth positions per revolution, missing ones included */
    uint16_t missing;    /* M: consecutive missing teeth at the end of the wheel */
    uint16_t drop;       /* fault injection: tooth 1..N forced missing, 0 = none */
    bool     cam;        /* cam output enabled */
    uint16_t cam_teeth;  /* cam pulses per 720 deg, evenly spaced */
    uint32_t cam_width;  /* pulse width, angle units */
    uint32_t cam_phase;  /* first pulse start, angle units from crank tooth 1 */
} trig_cfg_t;

typedef struct {
    uint32_t len;   /* angle units */
    uint8_t  pins;  /* TRIG_PIN_* */
} trig_seg_t;

/* Tooth 1 is the first tooth after the gap and starts at crank angle 0.
 * Each tooth is high for the first half of its pitch.
 * Returns the number of segments written to out, or 0 if cfg is invalid. */
uint16_t trig_build(const trig_cfg_t *cfg, trig_seg_t *out, uint16_t max);

typedef struct {
    trig_seg_t        seg[2][TRIG_MAX_SEGS];  /* double buffer: active + pending */
    uint16_t          nseg[2];
    volatile uint8_t  active;
    volatile bool     pending;
    uint16_t          idx;
    uint32_t          frac;                   /* Q16 remainder carried between segments */
    volatile uint32_t q16;                    /* system clock cycles per angle unit, Q16.16 */
    volatile uint32_t jitter_q16;             /* +- fraction of each segment, Q16 */
    uint32_t          rng;
} trig_engine_t;

void trig_engine_init(trig_engine_t *e);

/* Loads a new table. While running it is swapped in at the next 720 deg
 * boundary, so the ECU never sees a half-old, half-new wheel. */
void trig_engine_load(trig_engine_t *e, const trig_seg_t *segs, uint16_t n, bool running);

bool trig_engine_set_rpm(trig_engine_t *e, uint32_t sys_hz, double rpm);
void trig_engine_set_jitter(trig_engine_t *e, double pct);
void trig_engine_rewind(trig_engine_t *e);

/* Next PIO word. Called from the FIFO interrupt. */
uint32_t trig_engine_next_word(trig_engine_t *e);

static inline uint32_t trig_word_cycles(uint32_t w)
{
    return (w >> 2) + TRIG_PIO_OVERHEAD;
}

static inline uint8_t trig_word_pins(uint32_t w)
{
    return (uint8_t)(w & 3u);
}
