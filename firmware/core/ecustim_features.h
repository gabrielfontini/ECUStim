/*
 * ECUStim - compile-time feature selection.
 *
 * The same core runs on several boards; each target enables only what its
 * hardware can do (set with -DECUSTIM_HAS_xxx=0/1 in the target's build).
 * The PC build (unit tests + simulator) enables everything.
 */
#pragma once

#ifndef ECUSTIM_HAS_PWM
#define ECUSTIM_HAS_PWM  1   /* PWM channels            (RP2040) */
#endif
#ifndef ECUSTIM_HAS_TRIG
#define ECUSTIM_HAS_TRIG 1   /* crank/cam trigger wheel (RP2040) */
#endif
#ifndef ECUSTIM_HAS_MEAS
#define ECUSTIM_HAS_MEAS 1   /* edge measurement        (RP2040) */
#endif
#ifndef ECUSTIM_HAS_FUNC
#define ECUSTIM_HAS_FUNC 0   /* DAC function generator  (STM32G431) */
#endif
