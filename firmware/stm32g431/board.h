/*
 * ECUStim-AFG - WeAct STM32G431 Core Board pin map.
 *
 *   PA4   DAC1_OUT1   waveform output (0 V .. VDDA, buffered, 12 bit)
 *   PA5   DAC1_OUT2   reserved: DC offset for the +-10 V front-end
 *   PA0   ADC1_IN1    reserved: output read-back through a divider
 *   PA11/PA12         USB (native, on the USB-C connector)
 *   PC6               on-board LED: lit while the output is active
 *   PC13              on-board KEY (unused)
 *   PB8               BOOT0 (do not use)
 *
 * Crystal: 8 MHz HSE -> PLL -> 170 MHz.
 */
#pragma once

#define BOARD_HSE_HZ    8000000u
#define BOARD_LED_PORT  GPIOC
#define BOARD_LED_PIN   6u
