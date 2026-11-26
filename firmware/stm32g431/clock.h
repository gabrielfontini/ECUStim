#pragma once
#include <stdbool.h>

/* 170 MHz system clock (boost mode), HSI48 + CRS for USB.
 * Returns true if the 8 MHz crystal is used, false on HSI16 fallback. */
bool clock_init(void);
