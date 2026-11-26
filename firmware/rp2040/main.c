/*
 * ECUStim firmware - RP2040 entry point.
 *
 * USB CDC (virtual serial port) <-> line-based SCPI protocol <-> instrument.
 */
#include <stdio.h>

#include "pico/stdlib.h"
#include "hardware/watchdog.h"

#include "errors.h"
#include "hw.h"
#include "instrument.h"
#include "ecustim_limits.h"
#include "scpi.h"

/* Hardware watchdog: if the firmware ever hangs, the chip reboots and all
 * outputs come back OFF (boot state). */
#define HW_WATCHDOG_MS 500

static instrument_t s_inst;
static char s_line[SCPI_LINE_MAX + 1];
static char s_out[SCPI_OUT_MAX];

static void send_line(const char *s)
{
    fputs(s, stdout);
    fputs("\n", stdout);
    fflush(stdout);
}

int main(void)
{
    hw_init();          /* pins low before anything else */
    inst_init(&s_inst); /* all channels OFF, OUTP OFF */
    stdio_init_all();
    watchdog_enable(HW_WATCHDOG_MS, true);

    size_t n = 0;
    bool overflow = false;

    for (;;) {
        watchdog_update();

        int c = getchar_timeout_us(1000);
        uint32_t now = to_ms_since_boot(get_absolute_time());

        if (c != PICO_ERROR_TIMEOUT) {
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
                        sleep_ms(100);  /* let the reply leave over USB */
                        hw_enter_bootloader();
                    }
                }
                n = 0;
                overflow = false;
            } else if (n < SCPI_LINE_MAX) {
                s_line[n++] = (char)c;
            } else {
                overflow = true;
            }
        }

        inst_tick(&s_inst, now);
    }
}
