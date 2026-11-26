# Instructions for AI agents

This file is for AI coding agents (Claude Code, Codex, Cursor, …) working on this repository or driving an ECUStim instrument.

## Driving the instrument

ECUStim generates real electrical signals that may be wired to an ECU or other hardware. Follow these rules:

1. **Use the simulator unless the user said real hardware is connected.** Run `ecustim --port sim ...`. Build it first if needed (see "Building and testing" below).
2. **Check before you act:** run `ecustim --json status` and `ecustim --json limits`. Never try to get around a limit. If the user asks for something beyond the limits, tell them.
3. **Configure first, then enable.** Set up the generators (`ecustim crank ...`, `ecustim cam ...`, `ecustim pwm ...`), and only then run `ecustim output on`. Nothing drives its pins while the global output is OFF.
4. **Always finish with `ecustim stop`**, including after errors and when the task is interrupted.
5. Use `--json` and check the exit code: `0` ok, `1` the instrument rejected the command (look at `error.code`), `2` connection problem. Read `hint` fields.
6. Confirm with the user before switching outputs on when they have not said what is connected to them.
7. For long unattended runs, enable the communication watchdog (`ecustim watchdog 2000`), so the outputs switch off if your process dies. While it is enabled, you must keep sending commands (for example `ecustim status`).
8. **Verify instead of assuming.** On real hardware, `ecustim --json measure crank --ms 1000` counts the instrument's own output edges and returns `rpm_estimate`. On the simulator, measurement answers error `-241`, which is expected.
9. **Function generator (ECUStim-AFG board):** after `ecustim func ... --on` and `ecustim output on`, check the result with `ecustim --json measure func --ms 500`, which returns measured `vpp`, `mean` and `freq`. Report measured values, not only the ones you set.
10. Fault injection (`--jitter`, `--drop`, cam `--phase`) is meant to make an ECU lose sync. Say clearly in your report which faults were active, and clear them with `--jitter 0 --drop 0` when you finish.

Quick reference:

```bash
ecustim --json status
ecustim --json crank --pattern 60-2 --rpm 3000 --on
ecustim --json cam --on --teeth 1 --width 20 --phase 0
ecustim --json output on
ecustim --json ramp 6000 5 --wait
ecustim --json measure crank --ms 1000
ecustim --json pwm 1 --freq 1000 --duty 25 --on
ecustim --json func --shape sin --freq 1000 --vpp 2 --offset 1.65 --on   # AFG board
ecustim --json measure func --ms 500                                      # AFG board
ecustim --json raw 'CRANK:RPM 2000;JITT 2' 'STAT?'
ecustim stop
```

Protocol reference: `docs/protocol.md`.

## Working on the code

- `firmware/core/` is portable C11 with **no hardware includes**. Hardware access goes only through `hw.h`.
- Features are selected per board with `ECUSTIM_HAS_PWM/TRIG/MEAS/FUNC` (`core/ecustim_features.h`). The PC build enables all of them, so every feature is unit-tested.
- Every protocol change needs: a unit test in `firmware/native/test_core.c`, an update to `docs/protocol.md`, and Python support where it makes sense.
- Hard limits live in `firmware/core/ecustim_limits.h`. Do not loosen them without the maintainer's explicit approval.
- Outputs must stay OFF at boot and after `*RST`. Tests enforce this.

### Building and testing

```bash
# core unit tests + simulator (PC)
cmake -S firmware/native -B firmware/build-native && cmake --build firmware/build-native
ctest --test-dir firmware/build-native --output-on-failure

# python
pip install -e "./python[dev]" && pytest python/tests

# firmware (needs Pico SDK 2.x)
cmake -S firmware -B firmware/build -G Ninja && cmake --build firmware/build

# function generator firmware (STM32G431)
cmake -S firmware/stm32g431 -B firmware/build-g431 -G Ninja && cmake --build firmware/build-g431
# update over USB: reboot into the ST DFU bootloader, flash (only alt 0 = internal flash,
# never option bytes or OTP), and the board comes back by itself
ecustim --dev afg bootloader && dfu-util -a 0 -s 0x08000000:leave -D firmware/build-g431/ecustim_afg.bin
```
