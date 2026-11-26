/*
 * ECUStim - SCPI-style text protocol.
 *
 * One input line -> exactly one reply line (or none for an empty line).
 * Commands are separated by ';'. Set commands answer "OK", queries answer
 * their value, the first error stops the line and answers
 *     ERR <code>,"<message>"
 * See docs/protocol.md for the full reference.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "instrument.h"

void scpi_process_line(instrument_t *in, uint32_t now_ms, const char *line,
                       char *out, size_t out_len);

void scpi_format_error(int code, char *out, size_t out_len);
