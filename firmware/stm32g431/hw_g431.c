/*
 * ECUStim-AFG - STM32G431 hardware layer.
 *
 * Function generator: TIM6 update (exactly 1 MHz from 170 MHz) triggers
 * DAC1 channel 1; DMA1 channel 1 feeds it from a circular 512-sample
 * buffer. The half/complete interrupts refill the half that just played
 * with the next samples from the DDS engine (core/func.c).
 */
#include <stdio.h>

#include "stm32g4xx.h"

#include "board.h"
#include "ecustim_limits.h"
#include "errors.h"
#include "hw.h"

#define VREFINT_CAL     (*(const uint16_t *)0x1FFF75AAUL)  /* raw at VDDA = 3.0 V */
#define DMAREQ_DAC1_CH1 6u
#define FUNC_BUF        512u

static volatile uint32_t s_ms;
static double   s_vdda = 3.3;
static uint32_t s_func_fs = 1000000u;

static uint32_t      s_buf[FUNC_BUF];
static func_engine_t s_eng;
static bool          s_running;

/* ------------------------------------------------------------- system */

void SysTick_Handler(void)
{
    s_ms++;
}

uint32_t hw_millis(void)
{
    return s_ms;
}

uint32_t hw_sys_clock_hz(void)
{
    return SystemCoreClock;
}

void hw_serial_number(char *buf, size_t len)
{
    const volatile uint32_t *uid = (const volatile uint32_t *)UID_BASE;
    snprintf(buf, len, "%08lX%08lX%08lX", (unsigned long)uid[2], (unsigned long)uid[1],
             (unsigned long)uid[0]);
}

static void led(bool on)
{
    if (on) {
        BOARD_LED_PORT->BSRR = 1u << BOARD_LED_PIN;
    } else {
        BOARD_LED_PORT->BRR = 1u << BOARD_LED_PIN;
    }
}

static void delay_cycles(uint32_t n)
{
    for (volatile uint32_t i = 0; i < n; i++) {
    }
}

/* VDDA is the DAC reference. Measure it against the factory-calibrated
 * internal reference so that "1 Vpp" really is 1 Vpp. */
static void measure_vdda(void)
{
    RCC->AHB2ENR |= RCC_AHB2ENR_ADC12EN;
    (void)RCC->AHB2ENR;
    ADC12_COMMON->CCR = (3u << ADC_CCR_CKMODE_Pos) | ADC_CCR_VREFEN;  /* HCLK/4 */

    ADC1->CR &= ~ADC_CR_DEEPPWD;
    ADC1->CR |= ADC_CR_ADVREGEN;
    delay_cycles(20000);                       /* >= 20 us regulator start-up */
    ADC1->CR &= ~ADC_CR_ADCALDIF;
    ADC1->CR |= ADC_CR_ADCAL;
    while (ADC1->CR & ADC_CR_ADCAL) {
    }
    delay_cycles(100);
    ADC1->ISR = ADC_ISR_ADRDY;
    ADC1->CR |= ADC_CR_ADEN;
    while (!(ADC1->ISR & ADC_ISR_ADRDY)) {
    }

    ADC1->SMPR2 = 7u << ADC_SMPR2_SMP18_Pos;   /* 640.5 cycles: VREFINT needs >= 4 us */
    ADC1->SQR1  = 18u << ADC_SQR1_SQ1_Pos;     /* one conversion of channel 18 (VREFINT) */

    uint32_t sum = 0;
    for (int i = 0; i < 32; i++) {
        ADC1->CR |= ADC_CR_ADSTART;
        while (!(ADC1->ISR & ADC_ISR_EOC)) {
        }
        sum += ADC1->DR;
    }
    const double raw  = sum / 32.0;
    const double vdda = 3.0 * (double)VREFINT_CAL / raw;
    if (vdda > 2.9 && vdda < 3.6) {
        s_vdda = vdda;
    }
}

/* ADC2 channel 17 is on PA4, the DAC output pin itself: the generator can
 * measure what it really outputs. Continuous conversion at exactly
 * HCLK/4 / 25 cycles = 1.7 MS/s, written by DMA into a circular buffer
 * so no sample is ever lost (the DDS interrupt cannot cause gaps), and the
 * sample index is the time base: crystal-accurate, no jitter. */
#define RB_N           2048u
#define DMAREQ_ADC2    36u
#define RB_CYCLES      25u    /* 12.5 sampling + 12.5 conversion */

static uint16_t s_rb[RB_N];

static void readback_init(void)
{
    ADC2->CR &= ~ADC_CR_DEEPPWD;
    ADC2->CR |= ADC_CR_ADVREGEN;
    delay_cycles(20000);
    ADC2->CR &= ~ADC_CR_ADCALDIF;
    ADC2->CR |= ADC_CR_ADCAL;
    while (ADC2->CR & ADC_CR_ADCAL) {
    }
    delay_cycles(100);
    ADC2->ISR = ADC_ISR_ADRDY;
    ADC2->CR |= ADC_CR_ADEN;
    while (!(ADC2->ISR & ADC_ISR_ADRDY)) {
    }
    ADC2->SMPR2 = 2u << ADC_SMPR2_SMP17_Pos;    /* 12.5 cycles */
    ADC2->SQR1  = 17u << ADC_SQR1_SQ1_Pos;
    ADC2->CFGR  = ADC_CFGR_CONT | ADC_CFGR_OVRMOD | ADC_CFGR_DMAEN | ADC_CFGR_DMACFG;
}

int hw_func_measure(uint32_t window_ms, func_meas_t *r, void (*poll)(void *ctx), void *ctx)
{
    const double   fs_adc = (double)SystemCoreClock / 4.0 / (double)RB_CYCLES;
    const uint32_t total  = (uint32_t)(fs_adc * window_ms / 1000.0);
    const uint32_t half   = total / 2u;
    const uint32_t poll_every = (uint32_t)(fs_adc / 1000.0);  /* ~1 ms */
    /* Skip 2 ms first: after a change the DMA buffer still plays up to
     * 512 us of the previous waveform. */
    uint32_t skip = (uint32_t)(fs_adc * 0.002);

    uint32_t mn = 4095, mx = 0, n = 0, rises = 0;
    uint64_t sum = 0;
    uint64_t t_first = 0, t_last = 0;            /* crossing times, samples in Q16 */
    bool     overrun = false;
    uint32_t lo = 0, mid = 0;
    bool     have_thr = false, periodic = false, armed = false;
    uint32_t prev = 0;

    /* DMA1 channel 2: ADC2 -> s_rb, circular, polled (no interrupt) */
    DMA1_Channel2->CCR   = 0;
    DMA1_Channel2->CPAR  = (uint32_t)&ADC2->DR;
    DMA1_Channel2->CMAR  = (uint32_t)s_rb;
    DMA1_Channel2->CNDTR = RB_N;
    DMAMUX1_Channel1->CCR = DMAREQ_ADC2;
    DMA1->IFCR = DMA_IFCR_CGIF2;
    DMA1_Channel2->CCR = DMA_CCR_MINC | DMA_CCR_CIRC | DMA_CCR_PSIZE_0 | DMA_CCR_MSIZE_0 |
                         DMA_CCR_PL_0 | DMA_CCR_EN;
    ADC2->ISR = ADC_ISR_EOC | ADC_ISR_OVR;
    ADC2->CR |= ADC_CR_ADSTART;

    uint32_t rd = 0;
    while (n < total) {
        const uint32_t wr = RB_N - DMA1_Channel2->CNDTR;
        if ((wr + RB_N - rd) % RB_N > RB_N - 64u) {
            overrun = true;  /* processing fell behind the ADC */
        }
        while (rd != wr && n < total) {
            const uint32_t v = s_rb[rd];
            rd = (rd + 1u) % RB_N;
            if (skip) {
                skip--;
                continue;
            }

            sum += v;
            if (v < mn) mn = v;
            if (v > mx) mx = v;

            if (!have_thr && n >= half) {
                have_thr = true;
                /* below ~100 mV p-p it is DC plus noise: a scope ground lead alone
                 * can add ~55 mV p-p, so do not report a frequency for that */
                if (mx - mn >= 124u) {
                    periodic = true;
                    lo  = mn + (mx - mn) * 3u / 10u;
                    mid = mn + (mx - mn) / 2u;
                }
            }
            if (periodic) {
                if (!armed && v < lo) {
                    armed = true;
                } else if (armed && v >= mid) {
                    /* linear interpolation between the two samples around mid,
                     * in integer Q16 (hardware divider, no soft-float here) */
                    const uint32_t frac = (v != prev) ? ((mid - prev) << 16) / (v - prev) : 0u;
                    const uint64_t t = ((uint64_t)(n - 1u) << 16) + frac;
                    if (rises == 0) {
                        t_first = t;
                    }
                    t_last = t;
                    rises++;
                    armed = false;
                }
            }
            prev = v;
            n++;
            if (n % poll_every == 0) {
                IWDG->KR = 0xAAAA;
                if (poll) {
                    poll(ctx);
                }
            }
        }
    }
    ADC2->CR |= ADC_CR_ADSTP;
    while (ADC2->CR & ADC_CR_ADSTART) {
    }
    DMA1_Channel2->CCR = 0;

    const double lsb = s_vdda / 4095.0;
    r->samples  = n;
    r->window_s = window_ms / 1000.0;
    r->vmin     = mn * lsb;
    r->vmax     = mx * lsb;
    r->mean     = n ? (double)sum / n * lsb : 0.0;
    r->freq_hz  = (rises >= 2 && t_last > t_first && !overrun)
                      ? (double)(rises - 1u) * fs_adc * 65536.0 / (double)(t_last - t_first)
                      : 0.0;
    return ECU_OK;
}

/* ------------------------------------------------------------ DAC / DMA */

void DMA1_Channel1_IRQHandler(void)
{
    const uint32_t isr = DMA1->ISR;
    if (isr & DMA_ISR_HTIF1) {
        DMA1->IFCR = DMA_IFCR_CHTIF1;
        func_engine_fill(&s_eng, s_buf, FUNC_BUF / 2u);
    }
    if (isr & DMA_ISR_TCIF1) {
        DMA1->IFCR = DMA_IFCR_CTCIF1;
        func_engine_fill(&s_eng, s_buf + FUNC_BUF / 2u, FUNC_BUF / 2u);
    }
}

/* DAC channel 1 in software mode, driving 0 V. */
static void dac_idle(void)
{
    DAC1->CR = 0;
    while (DAC1->CR & DAC_CR_EN1) {
    }
    DAC1->CR = DAC_CR_EN1;
    while (!(DAC1->SR & DAC_SR_DAC1RDY)) {
    }
    DAC1->DHR12R1 = 0;
}

static void func_start(void)
{
    func_engine_fill(&s_eng, s_buf, FUNC_BUF);

    /* DAC: triggered by TIM6 TRGO, data from DMA */
    DAC1->CR = 0;
    DAC1->CR = DAC_CR_DMAEN1 | (7u << DAC_CR_TSEL1_Pos) | DAC_CR_TEN1;
    DAC1->CR |= DAC_CR_EN1;
    while (!(DAC1->SR & DAC_SR_DAC1RDY)) {
    }

    DMA1_Channel1->CCR   = 0;
    DMA1_Channel1->CPAR  = (uint32_t)&DAC1->DHR12R1;
    DMA1_Channel1->CMAR  = (uint32_t)s_buf;
    DMA1_Channel1->CNDTR = FUNC_BUF;
    DMAMUX1_Channel0->CCR = DMAREQ_DAC1_CH1;
    DMA1->IFCR = DMA_IFCR_CGIF1;
    DMA1_Channel1->CCR = DMA_CCR_MINC | DMA_CCR_CIRC | DMA_CCR_DIR |
                         DMA_CCR_PSIZE_1 | DMA_CCR_MSIZE_1 |      /* 32-bit both sides */
                         DMA_CCR_HTIE | DMA_CCR_TCIE | DMA_CCR_PL_1 | DMA_CCR_EN;

    TIM6->CNT = 0;
    TIM6->CR1 |= TIM_CR1_CEN;
    s_running = true;
    led(true);
}

static void func_stop(void)
{
    TIM6->CR1 &= ~TIM_CR1_CEN;
    DMA1_Channel1->CCR = 0;
    DMA1->IFCR = DMA_IFCR_CGIF1;
    NVIC_ClearPendingIRQ(DMA1_Channel1_IRQn);
    dac_idle();
    s_running = false;
    led(false);
}

void hw_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_DMA1EN | RCC_AHB1ENR_DMAMUX1EN;
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOAEN | RCC_AHB2ENR_GPIOCEN | RCC_AHB2ENR_DAC1EN;
    RCC->APB1ENR1 |= RCC_APB1ENR1_TIM6EN;
    (void)RCC->APB1ENR1;

    /* LED */
    BOARD_LED_PORT->MODER = (BOARD_LED_PORT->MODER & ~(3u << (2 * BOARD_LED_PIN))) |
                            (1u << (2 * BOARD_LED_PIN));
    led(false);

    /* PA4/PA5 analog (DAC outputs) */
    GPIOA->MODER |= (3u << (2 * 4)) | (3u << (2 * 5));

    measure_vdda();
    readback_init();

    /* DAC interface must be told the AHB clock is above 160 MHz */
    DAC1->MCR = DAC_MCR_HFSEL_1;
    dac_idle();

    /* TIM6 -> TRGO at exactly 1 MHz */
    s_func_fs = 1000000u;
    TIM6->CR1 = 0;
    TIM6->PSC = 0;
    TIM6->ARR = SystemCoreClock / s_func_fs - 1u;
    TIM6->CR2 = TIM_CR2_MMS_1;  /* update event -> TRGO */
    TIM6->EGR = TIM_EGR_UG;

    NVIC_SetPriority(DMA1_Channel1_IRQn, 0);
    NVIC_EnableIRQ(DMA1_Channel1_IRQn);

    func_engine_init(&s_eng);
    s_running = false;
}

/* ----------------------------------------------------- function generator */

void hw_func_range(double *vmin, double *vmax)
{
    *vmin = 0.0;
    *vmax = s_vdda;
}

double hw_func_vref(void)
{
    return s_vdda;
}

double hw_func_sample_rate(void)
{
    return (double)SystemCoreClock / (double)(TIM6->ARR + 1u);
}

void hw_func_load(const func_wave_t *w)
{
    func_engine_load(&s_eng, w);
}

void hw_func_enable(bool active)
{
    if (active && !s_running) {
        func_start();
    } else if (!active && s_running) {
        func_stop();
    }
}

/* ------------------------------------------------------------ bootloader */

#define BOOT_MAGIC    0xB007DF11u
#define SYSMEM_BASE   0x1FFF0000u  /* STM32G4 system memory: ST USB DFU bootloader */

__attribute__((section(".noinit"))) static volatile uint32_t s_boot_magic;

void hw_enter_bootloader(void)
{
    /* Reset first so every peripheral is back to its reset state, then jump
     * from the very start of main() (hw_boot_check). */
    s_boot_magic = BOOT_MAGIC;
    NVIC_SystemReset();
}

void hw_boot_check(void)
{
    if (s_boot_magic != BOOT_MAGIC) {
        return;
    }
    s_boot_magic = 0;
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    (void)RCC->APB2ENR;
    SYSCFG->MEMRMP = SYSCFG_MEMRMP_MEM_MODE_0;  /* system memory at 0x00000000 */
    const uint32_t sp    = *(const volatile uint32_t *)SYSMEM_BASE;
    const uint32_t entry = *(const volatile uint32_t *)(SYSMEM_BASE + 4u);
    __set_MSP(sp);
    ((void (*)(void))entry)();
    for (;;) {
    }
}
