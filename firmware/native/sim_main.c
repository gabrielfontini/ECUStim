/*
 * ECUStim simulator: the real firmware core running on a PC.
 *
 * Speaks the exact same protocol over stdin/stdout, so the Python tools,
 * the CLI and AI agents can be developed and tested without hardware:
 *
 *     $ ./ecustim_sim
 *     *IDN?
 *     ECUStim,ECUStim-RP2040,SIM0000000000001,0.1.0
 *
 * Set ECUSTIM_SIM_VERBOSE=1 to log every simulated pin change to stderr.
 * Note: the communication watchdog is evaluated when a line arrives.
 */
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "errors.h"
#include "hw.h"
#include "hw_mock.h"
#include "instrument.h"
#include "ecustim_limits.h"
#include "scpi.h"

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

int main(void)
{
    const char *v = getenv("ECUSTIM_SIM_VERBOSE");
    g_mock_verbose = v && *v && strcmp(v, "0") != 0;

    static instrument_t inst;
    static char line[4096];
    static char out[SCPI_OUT_MAX];

    hw_init();
    inst_init(&inst);

    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = '\0';
        uint32_t now = now_ms();
        inst_tick(&inst, now);
        scpi_process_line(&inst, now, line, out, sizeof out);
        if (out[0]) {
            puts(out);
            fflush(stdout);
        }
    }
    return 0;
}
