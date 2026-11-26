/*
 * ECUStim-AFG firmware - STM32G431 entry point.
 *
 * Native USB CDC (TinyUSB) <-> line-based SCPI protocol <-> instrument.
 * Same core, same protocol and same PC tools as the RP2040 ECUStim.
 */
#include <string.h>

#include "stm32g4xx.h"
#include "tusb.h"

#include "clock.h"
#include "ecustim_limits.h"
#include "errors.h"
#include "hw.h"
#include "instrument.h"
#include "scpi.h"

static instrument_t s_inst;
static char s_line[SCPI_LINE_MAX + 1];
static char s_out[SCPI_OUT_MAX];

void USB_HP_IRQHandler(void)    { tud_int_handler(0); }
void USB_LP_IRQHandler(void)    { tud_int_handler(0); }
void USBWakeUp_IRQHandler(void) { tud_int_handler(0); }

/* Independent watchdog: ~0.5 s. If the firmware hangs the chip resets and
 * the output comes back OFF. */
static void iwdg_init(void)
{
    DBGMCU->APB1FZR1 |= DBGMCU_APB1FZR1_DBG_IWDG_STOP;  /* pause while debugging */
    IWDG->KR  = 0xCCCC;
    IWDG->KR  = 0x5555;
    IWDG->PR  = 3;      /* LSI 32 kHz / 32 = 1 kHz */
    IWDG->RLR = 500;
    while (IWDG->SR) {
    }
    IWDG->KR = 0xAAAA;
}

static void iwdg_kick(void)
{
    IWDG->KR = 0xAAAA;
}

static void send_line(const char *s)
{
    size_t n = strlen(s);
    uint32_t guard = 0;
    while (n && tud_cdc_connected() && guard < 100000u) {
        uint32_t w = tud_cdc_write(s, (uint32_t)n);
        s += w;
        n -= w;
        if (!w) {
            tud_cdc_write_flush();
            tud_task();
            iwdg_kick();
            guard++;
        }
    }
    tud_cdc_write_str("\r\n");
    tud_cdc_write_flush();
}

void hw_boot_check(void);

/* The ST bootloader starts the application by jumping to it after a DFU
 * download, leaving clocks and USB configured. One software reset gives
 * every peripheral its reset state; the RAM flag stops it from looping. */
#define CLEAN_MAGIC 0xC1EA57A7u
__attribute__((section(".noinit"))) static volatile uint32_t s_clean_start;

static void ensure_clean_start(void)
{
    if (s_clean_start == CLEAN_MAGIC) {
        s_clean_start = 0;
        return;
    }
    s_clean_start = CLEAN_MAGIC;
    NVIC_SystemReset();
}

int main(void)
{
    hw_boot_check();      /* SYST:BOOT -> reset -> jump to the ST DFU bootloader */
    ensure_clean_start(); /* after a bootloader jump: reset once */
    clock_init();
    SysTick_Config(SystemCoreClock / 1000u);

    hw_init();          /* output at 0 V */
    inst_init(&s_inst); /* everything OFF */

    RCC->APB1ENR1 |= RCC_APB1ENR1_USBEN;
    (void)RCC->APB1ENR1;
    NVIC_SetPriority(USB_HP_IRQn, 2);
    NVIC_SetPriority(USB_LP_IRQn, 2);
    NVIC_SetPriority(USBWakeUp_IRQn, 2);
    tud_init(0);

    iwdg_init();

    size_t n = 0;
    bool overflow = false;

    for (;;) {
        iwdg_kick();
        tud_task();

        while (tud_cdc_available()) {
            char c;
            if (tud_cdc_read(&c, 1) != 1) {
                break;
            }
            const uint32_t now = hw_millis();
            if (c == '\n' || c == '\r') {
                if (overflow) {
                    inst_touch(&s_inst, now);
                    scpi_format_error(ECU_ERR_INPUT_OVERRUN, s_out, sizeof s_out);
                    send_line(s_out);
                } else if (n > 0) {
                    s_line[n] = '\0';
                    scpi_process_line(&s_inst, now, s_line, s_out, sizeof s_out);
                    if (s_out[0]) {
                        send_line(s_out);
                    }
                    if (s_inst.bootloader_req) {
                        const uint32_t t0 = hw_millis();
                        while (hw_millis() - t0 < 100u) {  /* let the reply leave over USB */
                            tud_task();
                            iwdg_kick();
                        }
                        hw_enter_bootloader();
                    }
                }
                n = 0;
                overflow = false;
            } else if (n < SCPI_LINE_MAX) {
                s_line[n++] = c;
            } else {
                overflow = true;
            }
        }

        inst_tick(&s_inst, hw_millis());
    }
}
