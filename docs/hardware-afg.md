# ECUStim-AFG hardware: WeAct STM32G431 + ±10 V front-end

## Stage 1: no extra parts (works today)

The STM32G431 DAC drives **PA4** directly: **0 V … VDDA (~3.3 V)**, 12 bits, 1 MS/s, buffered output. Connect a scope probe to PA4 and GND.

Optional: an RC low-pass (1 kΩ + 1 nF to GND, fc ≈ 160 kHz) right at PA4 smooths the DAC staircase on fast waveforms.

| Pin | Function |
|---|---|
| PA4 | waveform output (DAC1_OUT1); also read back by ADC2_IN17 for `FUNC:MEAS?` |
| PA5 | reserved: DC offset for the ±10 V front-end (DAC1_OUT2) |
| PA0 | reserved: read-back of the ±10 V output through a divider (ADC1_IN1) |
| PC6 | on-board LED, lit while the output is active |
| USB-C | native USB (CDC); the board shows up as `ECUStim-AFG` |

Measured on a WeAct STM32G431 Core Board with the instrument's own ADC read-back (`FUNC:MEAS? 500`):

| Set (shape, Hz, Vpp, offset) | Vpp measured | Frequency measured |
|---|---|---|
| SIN 1000, 3, 1.65 | 3.006 (+0.2 %) | 999.9999 Hz (−0.1 ppm) |
| SIN 1234.5678, 2, 1.65 | 2.005 (+0.3 %) | 1234.5676 Hz (−0.2 ppm) |
| SIN 50000, 2, 1.65 | 2.006 (+0.3 %) | 50000.0002 Hz |
| SIN 100000, 2, 1.65 | 1.994 | 100000.0007 Hz |
| TRI 2000, 2.5, 1.6 | 2.504 (+0.2 %) | 1999.9999 Hz |
| SQU 1000, 3, 1.65 | 3.008 | 1000.0000 Hz |

At 100 kHz each period has only 10 samples, so the DAC never lands exactly on the peak: sin(72°) = 0.951 of full amplitude. An analog reconstruction filter fixes that.

## Stage 2: ±10 V front-end (planned)

```
USB 5V ─► B0512S (isolated 5 V → ±12 V) ─► LC filter (10 µH + 47 µF per rail) ─► ±12 V

PA4 (wave) ───1k──┬──10k──┬───────────── (+)
                 1nF      68k               NE5532 A ──┬──51Ω──┬──► OUTPUT (BNC)
                 GND      GND          ┌── (−)          │       │
PA5 (offset) ─1k──┬──10k───────────────┤                │   1N5817 ×2 to the rails
                 1nF                   └──68k ‖ 12pF────┘
                 GND

OUTPUT ──100k──┬── PA0 (ADC read-back)
3V3 ─────30k───┤
               43k
               GND
```

- The stage is a difference amplifier with a gain of about 6.2: **Vout ≈ 6.2 × (PA4 − PA5)**. PA5, a second 12-bit DAC, sets the DC offset digitally.
- The 1k + 1nF inputs and the 12 pF across the 68k form the reconstruction filter (~150 kHz).
- The divider maps ±10.5 V to 0–3.3 V, so the firmware can calibrate gain and offset and verify the output in volts.
- Expected performance with an NE5532: up to **~20 Vpp**. Full amplitude reaches ~140 kHz, limited by the 9 V/µs slew rate; smaller signals reach ~1 MHz.
- **Never** connect the ±10 V output back to an MCU pin. Use only the 100k divider.

### Parts

| Part | Qty |
|---|---|
| WeAct STM32G431 Core Board | 1 |
| NE5532 (or TL082) | 1 |
| B0512S 5 V → ±12 V isolated DC-DC | 1 |
| 10 µH inductor | 2 |
| BNC panel jack | 2 |
| 1N5817 | 2 |
| Resistors (1 % metal film): 1k ×2, 10k ×2, 68k ×2, 51 Ω, 100k, 30k, 43k | |
| Capacitors: 1 nF ×2, 12 pF, 100 nF ×4, 47 µF ×2, 10 µF ×2 | |

## Stage 3: up to ~1 MHz (planned)

On the STM32G4, **DAC3 channel 1 (15 MS/s, internal)** can be routed into **OPAMP1** (RM0440: the non-inverting input selects DAC3_CH1), whose output is on **PA2**. This is the path for sine waves up to ~1 MHz.
