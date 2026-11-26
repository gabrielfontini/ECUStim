#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "pico/unique_id.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/pwm.h"
#include "hardware/watchdog.h"

#include "board_pins.h"
#include "errors.h"
#include "hw.h"
#include "ecustim_limits.h"
#include "trigger.h"
#include "trigger_wheel.pio.h"

_Static_assert(ECUSTIM_CAM_PIN == ECUSTIM_CRANK_PIN + 1, "PIO needs consecutive crank/cam pins");

#define LED_MASK_TRIG (1u << 31)

static uint32_t s_active_mask;

static void led_update(void)
{
#ifdef ECUSTIM_LED_PIN
    gpio_put(ECUSTIM_LED_PIN, s_active_mask != 0);
#endif
}

/* ======================================================================== */
/* PWM                                                                      */
/* ======================================================================== */

static const uint8_t k_pwm_pins[ECUSTIM_PWM_CHANNELS] = ECUSTIM_PWM_PINS;
_Static_assert(sizeof k_pwm_pins == ECUSTIM_PWM_CHANNELS, "pin map / channel count mismatch");

void hw_pwm_apply(int ch, bool active, const pwm_timing_t *t, uint32_t level, bool inverted)
{
    if (ch < 1 || ch > ECUSTIM_PWM_CHANNELS) {
        return;
    }
    const uint pin   = k_pwm_pins[ch - 1];
    const uint slice = pwm_gpio_to_slice_num(pin);
    const uint chan  = pwm_gpio_to_channel(pin);

    if (active) {
        /* TOP and CC are double-buffered by the hardware, so changing them on
         * a running slice takes effect at the next wrap without glitches. */
        pwm_set_clkdiv_int_frac4(slice, t->div_int, t->div_frac);
        pwm_set_wrap(slice, t->top);
        pwm_set_chan_level(slice, chan, (uint16_t)level);
        pwm_set_output_polarity(slice, chan == PWM_CHAN_A && inverted,
                                chan == PWM_CHAN_B && inverted);
        pwm_set_enabled(slice, true);
        gpio_set_function(pin, GPIO_FUNC_PWM);
        s_active_mask |= 1u << (ch - 1);
    } else {
        /* Idle level == 0 % duty: low, or high when the channel is inverted. */
        gpio_put(pin, inverted);
        gpio_set_dir(pin, GPIO_OUT);
        gpio_set_function(pin, GPIO_FUNC_SIO);
        pwm_set_enabled(slice, false);
        s_active_mask &= ~(1u << (ch - 1));
    }
    led_update();
}

/* ======================================================================== */
/* Trigger wheel: PIO0 state machine fed by the TX-FIFO-not-full interrupt  */
/* ======================================================================== */

static trig_engine_t s_eng;
static PIO  s_pio = pio0;
static uint s_sm;
static uint s_offset;
static bool s_trig_running;

static void __time_critical_func(trig_isr)(void)
{
    while (!pio_sm_is_tx_fifo_full(s_pio, s_sm)) {
        pio_sm_put(s_pio, s_sm, trig_engine_next_word(&s_eng));
    }
}

static void trig_irq_source(bool on)
{
    pio_set_irq0_source_enabled(s_pio, pio_get_tx_fifo_not_full_interrupt_source(s_sm), on);
}

/* Stops the SM, empties FIFO + OSR and drives both pins to logic 0
 * (which the GPIO output override turns into high on inverted pins). */
static void trig_halt(void)
{
    trig_irq_source(false);
    pio_sm_set_enabled(s_pio, s_sm, false);
    pio_sm_clear_fifos(s_pio, s_sm);
    pio_sm_restart(s_pio, s_sm);
    pio_sm_exec(s_pio, s_sm, pio_encode_out(pio_null, 32));  /* drop stale OSR bits */
    pio_sm_exec(s_pio, s_sm, pio_encode_jmp(s_offset));
    pio_sm_set_pins_with_mask(s_pio, s_sm, 0, (1u << ECUSTIM_CRANK_PIN) | (1u << ECUSTIM_CAM_PIN));
}

static void trig_hw_init(void)
{
    trig_engine_init(&s_eng);
    s_sm     = (uint)pio_claim_unused_sm(s_pio, true);
    s_offset = pio_add_program(s_pio, &trigger_wheel_program);

    pio_gpio_init(s_pio, ECUSTIM_CRANK_PIN);
    pio_gpio_init(s_pio, ECUSTIM_CAM_PIN);
    pio_sm_set_consecutive_pindirs(s_pio, s_sm, ECUSTIM_CRANK_PIN, 2, true);

    pio_sm_config c = trigger_wheel_program_get_default_config(s_offset);
    sm_config_set_out_pins(&c, ECUSTIM_CRANK_PIN, 2);
    sm_config_set_set_pins(&c, ECUSTIM_CRANK_PIN, 2);
    sm_config_set_out_shift(&c, true /* right: pins first */, true /* autopull */, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);  /* 8-word buffer */
    sm_config_set_clkdiv_int_frac8(&c, 1, 0);
    pio_sm_init(s_pio, s_sm, s_offset, &c);
    trig_halt();

    irq_set_exclusive_handler(PIO0_IRQ_0, trig_isr);
    irq_set_priority(PIO0_IRQ_0, PICO_HIGHEST_IRQ_PRIORITY);
    irq_set_enabled(PIO0_IRQ_0, true);
    s_trig_running = false;
}

void hw_trig_load(const trig_seg_t *segs, uint16_t n)
{
    trig_engine_load(&s_eng, segs, n, s_trig_running);
}

bool hw_trig_set_rpm(double rpm)
{
    return trig_engine_set_rpm(&s_eng, clock_get_hz(clk_sys), rpm);
}

void hw_trig_set_jitter(double pct)
{
    trig_engine_set_jitter(&s_eng, pct);
}

void hw_trig_enable(bool active, bool crank_inv, bool cam_inv)
{
    gpio_set_outover(ECUSTIM_CRANK_PIN, crank_inv ? GPIO_OVERRIDE_INVERT : GPIO_OVERRIDE_NORMAL);
    gpio_set_outover(ECUSTIM_CAM_PIN, cam_inv ? GPIO_OVERRIDE_INVERT : GPIO_OVERRIDE_NORMAL);

    if (active && !s_trig_running) {
        trig_halt();
        trig_engine_rewind(&s_eng);
        while (!pio_sm_is_tx_fifo_full(s_pio, s_sm)) {
            pio_sm_put(s_pio, s_sm, trig_engine_next_word(&s_eng));
        }
        s_trig_running = true;
        trig_irq_source(true);
        pio_sm_set_enabled(s_pio, s_sm, true);
        s_active_mask |= LED_MASK_TRIG;
    } else if (!active && s_trig_running) {
        trig_halt();
        s_trig_running = false;
        s_active_mask &= ~LED_MASK_TRIG;
    }
    led_update();
}

/* ======================================================================== */
/* Edge measurement: GPIO rising-edge interrupt with microsecond timestamps */
/* ======================================================================== */

static volatile uint     m_pin;
static volatile bool     m_armed;
static volatile uint32_t m_edges, m_first, m_last, m_pmin, m_pmax;
static volatile bool     m_overflow;

static void meas_gpio_cb(uint gpio, uint32_t events)
{
    (void)events;
    if (!m_armed || gpio != m_pin) {
        return;
    }
    const uint32_t t = time_us_32();
    if (m_edges == 0) {
        m_first = t;
    } else {
        const uint32_t p = t - m_last;
        if (p < m_pmin) {
            m_pmin = p;
        }
        if (p > m_pmax) {
            m_pmax = p;
        }
    }
    m_last = t;
    if (++m_edges >= ECUSTIM_MEAS_MAX_EDGES) {
        m_overflow = true;
        m_armed    = false;
        gpio_set_irq_enabled(gpio, GPIO_IRQ_EDGE_RISE, false);
    }
}

static uint meas_pin(meas_src_t src)
{
    switch (src) {
    case MEAS_SRC_CRANK: return ECUSTIM_CRANK_PIN;
    case MEAS_SRC_CAM:   return ECUSTIM_CAM_PIN;
    case MEAS_SRC_PWM1:  return k_pwm_pins[0];
    case MEAS_SRC_PWM2:  return k_pwm_pins[1];
    case MEAS_SRC_PWM3:  return k_pwm_pins[2];
    case MEAS_SRC_PWM4:  return k_pwm_pins[3];
    case MEAS_SRC_IN1:   return ECUSTIM_IN1_PIN;
    case MEAS_SRC_IN2:   return ECUSTIM_IN2_PIN;
    default:             return 0xFFu;
    }
}

int hw_meas_edges(meas_src_t src, uint32_t window_ms, meas_result_t *r,
                  void (*poll)(void *ctx), void *ctx)
{
    const uint pin = meas_pin(src);
    if (pin == 0xFFu) {
        return ECU_ERR_EXEC;
    }

    /* The pad input buffer sees the pin level whatever peripheral drives
     * it, so outputs can be measured in place (internal loopback). */
    m_pin      = pin;
    m_edges    = 0;
    m_pmin     = UINT32_MAX;
    m_pmax     = 0;
    m_overflow = false;
    gpio_acknowledge_irq(pin, GPIO_IRQ_EDGE_RISE);
    m_armed = true;
    gpio_set_irq_enabled(pin, GPIO_IRQ_EDGE_RISE, true);

    const uint32_t t0 = to_ms_since_boot(get_absolute_time());
    while (m_armed && to_ms_since_boot(get_absolute_time()) - t0 < window_ms) {
        watchdog_update();
        if (poll) {
            poll(ctx);
        }
        sleep_us(200);
    }
    m_armed = false;
    gpio_set_irq_enabled(pin, GPIO_IRQ_EDGE_RISE, false);

    r->edges         = m_edges;
    r->span_us       = m_edges >= 2 ? m_last - m_first : 0;
    r->period_min_us = m_edges >= 2 ? m_pmin : 0;
    r->period_max_us = m_pmax;
    r->overflow      = m_overflow;
    return ECU_OK;
}

/* ======================================================================== */
/* System                                                                   */
/* ======================================================================== */

void hw_init(void)
{
    for (int i = 0; i < ECUSTIM_PWM_CHANNELS; i++) {
        gpio_init(k_pwm_pins[i]);
        gpio_put(k_pwm_pins[i], 0);
        gpio_set_dir(k_pwm_pins[i], GPIO_OUT);
    }

    const uint inputs[] = { ECUSTIM_IN1_PIN, ECUSTIM_IN2_PIN };
    for (size_t i = 0; i < sizeof inputs / sizeof inputs[0]; i++) {
        gpio_init(inputs[i]);
        gpio_set_dir(inputs[i], GPIO_IN);
        gpio_pull_up(inputs[i]);  /* ready for open-collector / optocoupler outputs */
    }

#ifdef ECUSTIM_LED_PIN
    gpio_init(ECUSTIM_LED_PIN);
    gpio_set_dir(ECUSTIM_LED_PIN, GPIO_OUT);
#endif
    s_active_mask = 0;
    led_update();

    trig_hw_init();
    gpio_set_irq_callback(meas_gpio_cb);
    irq_set_enabled(IO_IRQ_BANK0, true);
}

uint32_t hw_sys_clock_hz(void)
{
    return clock_get_hz(clk_sys);
}

uint32_t hw_millis(void)
{
    return to_ms_since_boot(get_absolute_time());
}

void hw_serial_number(char *buf, size_t len)
{
    pico_get_unique_board_id_string(buf, (uint)len);
}

void hw_enter_bootloader(void)
{
    reset_usb_boot(0, 0);  /* ROM: UF2 drive + picotool interface */
}
