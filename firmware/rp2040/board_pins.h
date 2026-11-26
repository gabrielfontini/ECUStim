/*
 * ECUStim - RP2040 pin map.
 *
 * Each PWM channel uses its own PWM slice (channel A of slices 1..4), so all
 * channels can run at independent frequencies.
 *
 *   PWM1 -> GPIO2  (slice 1 A)
 *   PWM2 -> GPIO4  (slice 2 A)
 *   PWM3 -> GPIO6  (slice 3 A)
 *   PWM4 -> GPIO8  (slice 4 A)
 *
 * Trigger wheel (PIO0, consecutive pins):
 *   CRANK -> GPIO10
 *   CAM   -> GPIO11
 *
 * Measurement inputs (3.3 V logic, internal pull-up):
 *   IN1   -> GPIO20
 *   IN2   -> GPIO21
 *
 * Reserved for upcoming releases:
 *   GPIO12..15 analog outputs (PWM + RC filter + op-amp)
 */
#pragma once

#define ECUSTIM_PWM_PINS { 2, 4, 6, 8 }

#define ECUSTIM_CRANK_PIN 10
#define ECUSTIM_CAM_PIN   11   /* must be CRANK_PIN + 1 */

#define ECUSTIM_IN1_PIN   20
#define ECUSTIM_IN2_PIN   21

/* "Output active" indicator. Raspberry Pi Pico: on-board LED (GPIO25).
 * Override with -DECUSTIM_LED_PIN=<n>, or -DECUSTIM_NO_LED for none. */
#if !defined(ECUSTIM_LED_PIN) && !defined(ECUSTIM_NO_LED) && defined(PICO_DEFAULT_LED_PIN)
#define ECUSTIM_LED_PIN PICO_DEFAULT_LED_PIN
#endif
