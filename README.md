# ECUStim

**Open-source, AI-agent-ready ECU stimulator and function generator: RP2040 + STM32G431 · USB · SCPI.**

Generate **crank/cam trigger-wheel signals** (60-2, 36-1, 24-1, 12-1, any N-M), RPM ramps, injected faults and PWM to test ECUs, sensors and circuits on the bench. You control everything from your PC over USB: through a CLI, a Python library or a simple text protocol, so **AI coding agents like Claude Code can run hardware tests for you**.

> **Status:** v0.3. Crank/cam trigger wheels, RPM ramps, fault injection, PWM and edge measurement run on the **RP2040**. A **DDS function generator** (sine, square, triangle, ramp, DC) with **self-measurement** runs on the **STM32G431**. Everything has been tested on hardware. A ±10 V analog front-end, then a daemon, web UI and MCP server come next (see [Roadmap](#roadmap)).

## Two boards, one firmware core

| Board | USB name | What it does |
|---|---|---|
| Raspberry Pi Pico (RP2040) | `ECUStim` | crank/cam trigger wheels (PIO), 4× PWM, edge measurement |
| WeAct STM32G431 | `ECUStim-AFG` | function generator: 12-bit DAC, 1 MS/s DDS, ADC read-back |

Both boards run the **same portable C core**: protocol parser, safety model and instrument logic. Each board adds only a thin hardware layer and compiles only the features it has. The `ecustim` CLI finds both and sends each command to the board that supports it.

---

## Why ECUStim?

Benches for engine ECUs, dashboards and sensor modules need repeatable input signals. Tools such as Ardu-Stim work well when a human turns the knobs. ECUStim is built so that a **program or an AI agent** can drive the test from start to finish:

- **Text protocol in the SCPI style** (`PWM1:FREQ 1000`). Bench instruments use the same style, and a human or an LLM can read and write it.
- **One reply per line, plus JSON status.** Results are easy to check from scripts and agents.
- **Hard safety limits compiled into the firmware.** Outputs are **OFF at boot**, there is a global output switch and a communication watchdog. No command can exceed the limits.
- **A PC simulator of the real firmware core.** You can develop, test and run CI without hardware.
- **`AGENTS.md`** tells AI agents how to use the instrument safely.

## Features

- **Crank trigger wheel**, any `N-M` missing-tooth pattern up to 180 teeth, **10 – 20 000 rpm**. Generated on the RP2040 **PIO**, so every edge lands on an exact clock cycle (8 ns) and the RPM stays exact over long runs.
- **Cam signal** synchronised to the crank: 1–36 pulses per 720°, with adjustable width and phase.
- **RPM ramps**: `CRANK:RAMP 6000,10` sweeps smoothly from the current speed.
- **Fault injection** for ECU robustness tests: timing **jitter**, a **dropped tooth**, and **cam/crank desync** through the cam phase.
- **4 independent PWM channels**, 10 Hz – 1 MHz, for injector, coil, VSS or sensor simulation.
- **Edge measurement** on its own outputs through an internal loopback, so the instrument can check itself, or on 2 inputs for ECU outputs.
- **Safe by design**: outputs OFF at boot, a global output switch, compile-time limits, a communication watchdog and a hardware watchdog.

Measured on a Raspberry Pi Pico, counting its own output:

| Pattern | Set | Measured | Gap measured / expected |
|---|---|---|---|
| 60-2 | 3000 rpm | 2997.9 rpm | 1000 / 1000 µs |
| 36-1 | 6000 rpm | 5998.3 rpm | 555 / 556 µs |
| 12-1 | 1500 rpm | 1500.0 rpm | 6667 / 6667 µs |
| 60-2 | 15000 rpm | 14995.9 rpm | 200 / 200 µs |

### Function generator (STM32G431)

- **Sine, square (adjustable duty), triangle, ramp and DC.** DDS with a 32-bit phase accumulator gives 0.00023 Hz resolution and phase-continuous frequency changes, from 0.01 Hz to 100 kHz.
- **Amplitudes are right in volts.** The firmware measures the board's real VDDA against the factory-calibrated internal reference.
- **It checks itself.** `FUNC:MEAS?` reads back its own output pin with the ADC.

Measured by the board on its own output:

| Set | Vpp | Frequency |
|---|---|---|
| SIN 1000 Hz, 3 Vpp | 3.006 (+0.2 %) | 999.9999 Hz |
| SIN 1234.5678 Hz, 2 Vpp | 2.005 (+0.3 %) | 1234.5676 Hz |
| SIN 50 kHz, 2 Vpp | 2.006 (+0.3 %) | 50000.0002 Hz |
| SQU 1 kHz, 3 Vpp | 3.008 | 1000.0000 Hz |

Checked independently with a **Hantek 6074BE** oscilloscope, driven from Linux by the open-source [hantek6074be](https://github.com/gabrielfontini/hantek6074be) driver. The generator and the scope agree within the scope's accuracy:

![ECUStim-AFG waveforms captured by a Hantek 6074BE](docs/img/afg-hantek-captures.svg)

The 100 kHz sine shows the raw 1 MS/s DAC steps (10 samples per period). The analog front-end's reconstruction filter smooths them.

Bare board: 0–3.3 V on PA4. The ±10 V front-end and its parts list are in [`docs/hardware-afg.md`](docs/hardware-afg.md).

```bash
ecustim func --shape sin --freq 1000 --vpp 2 --offset 1.65 --on
ecustim output on
ecustim measure func --ms 500     # → 2.0067 Vpp, 999.9997 Hz
```

## Architecture

```text
 You / scripts / AI agents (Claude Code, ...)
        │
        ▼
  ecustim CLI ── Python library ── text protocol over USB CDC
                                        │
                                        ▼
                             ┌───────────────────────┐
                             │  RP2040 firmware      │
                             │  ┌─────────────────┐  │
                             │  │ SCPI parser     │  │  ◄── portable C core,
                             │  │ instrument model│  │      unit-tested on PC
                             │  │ safety limits   │  │      and runnable as a
                             │  └─────────────────┘  │      simulator
                             │   PIO (crank/cam)     │
                             │   PWM slices · inputs │
                             └──────────┬────────────┘
                                        ▼
                          output stage (Hall / open collector,
                          0–5 V analog*, VR*) ──► ECU crank/cam/sensor inputs
                                                        * roadmap
```

## Quick start

### 1. Flash the firmware

Download `ecustim.uf2` from the releases (or build it, see below). Hold **BOOTSEL** on the Raspberry Pi Pico, plug it in, and copy the file to the `RPI-RP2` drive.

### 2. Install the CLI

```bash
pip install -e ./python
ecustim list          # finds the device by its USB name "ECUStim"
ecustim idn
```

### 3. Spin an engine

```bash
ecustim crank --pattern 60-2 --rpm 850 --on      # crank on GPIO10
ecustim cam --on --teeth 1 --width 180           # cam on GPIO11
ecustim output on                                # global switch: pins start driving
ecustim ramp 6000 10 --wait                      # rev it up over 10 s
ecustim measure crank --ms 1000                  # check it: ~6000 rpm
ecustim crank --drop 10 --jitter 3               # inject faults: does the ECU keep sync?
ecustim stop                                     # safe stop: everything OFF
```

And PWM:

```bash
ecustim pwm 1 --freq 1000 --duty 25 --on   # channel 1 (GPIO2)
```

### No hardware? Use the simulator

```bash
cmake -S firmware/native -B firmware/build-native && cmake --build firmware/build-native
ecustim --port sim status
```

The simulator runs **the same C code as the firmware**, so everything you try in it also works on the board.

## Use it with AI agents

Every CLI command takes `--json` and returns a meaningful exit code (`0` ok, `1` the instrument rejected the command, `2` connection problem), so an agent can work in a closed loop:

```text
You:    Run a 60-2 wheel from 800 to 7000 rpm and verify, at every 1000 rpm
        step, that the measured crank frequency matches within 0.5 %.
Agent:  ecustim --json crank --pattern 60-2 --rpm 800 --on
        ecustim --json output on
        ecustim --json crank --rpm 1000 ; ecustim --json measure crank --ms 1000
        ...
        ecustim stop
        → table of set vs measured rpm, all within 0.1 %
```

Read [`AGENTS.md`](AGENTS.md) for the rules agents must follow (safe stop, limits, simulator first). An **MCP server** that exposes the instrument as native tools to AI assistants is on the roadmap.

## Python library

```python
from ecustim import ECUStim

with ECUStim.open() as dev:              # or ECUStim.open("sim")
    dev.pwm(1, freq=6000, duty=50, on=True)
    dev.output(True)
    print(dev.status()["pwm"][0]["freq_act"])   # 6000.096 (real hardware value)
    dev.stop()
```

## Protocol at a glance

| Command | Meaning |
|---|---|
| `*IDN?` | identification |
| `*RST` | reset to boot defaults (all OFF) |
| `OUTP ON\|OFF` | global output switch |
| `PWM<n>:FREQ <Hz>` / `?` | frequency (10 Hz – 1 MHz) |
| `PWM<n>:FREQ:ACT?` | frequency actually generated |
| `PWM<n>:DUTY <0..100>` / `?` | duty cycle (%) |
| `PWM<n>:STAT ON\|OFF` / `?` | channel enable |
| `PWM<n>:POL NORM\|INV` / `?` | polarity (idle low / idle high) |
| `CRANK:PATT 60-2` / `?` | trigger wheel (any N-M, N ≤ 180) |
| `CRANK:RPM <rpm>` / `?` | engine speed, 10 – 20 000 |
| `CRANK:RAMP <rpm>,<s>` | linear RPM ramp |
| `CRANK:JITT <pct>` · `CRANK:DROP <n>` | fault injection |
| `CRANK:STAT ON\|OFF` | crank/cam generator enable |
| `CAM:STAT` · `CAM:TEETH` · `CAM:WIDTH` · `CAM:PHASE` | cam signal |
| `MEAS:EDG? <src>,<ms>` | count edges on an output or input |
| `SYST:WDOG <ms>` / `?` | communication watchdog (0 = off) |
| `STAT?` | full state as JSON |
| `HELP?` | list of commands |

Chain commands on one line: `CRANK:PATT 36-1;RPM 3000;STAT ON;:OUTP ON` → `OK;OK;OK;OK`.
Full reference: [`docs/protocol.md`](docs/protocol.md).

## Hardware

Board: **Raspberry Pi Pico** (or another RP2040 board; see `firmware/rp2040/board_pins.h`).

| Signal | Pin | Notes |
|---|---|---|
| PWM1 | GPIO2 | independent PWM slice |
| PWM2 | GPIO4 | independent PWM slice |
| PWM3 | GPIO6 | independent PWM slice |
| PWM4 | GPIO8 | independent PWM slice |
| CRANK | GPIO10 | PIO0 |
| CAM | GPIO11 | PIO0 |
| IN1 / IN2 | GPIO20 / GPIO21 | measurement inputs, internal pull-up |
| Output-active LED | GPIO25 | on-board LED |

The pins are **3.3 V logic**. To drive ECU inputs, use an output stage, for example an NPN transistor (BC547 / S8050) as an open collector with a pull-up to 5 V or 12 V. If you use an inverting stage, select `POL INV`. Never connect the pins directly to 5 V or 12 V signals.

## Building

**Firmware** (Pico SDK 2.x):

```bash
cmake -S firmware -B firmware/build -G Ninja   # uses PICO_SDK_PATH, or the VS Code Pico extension's SDK
cmake --build firmware/build                   # → firmware/build/ecustim.uf2
```

**Function generator firmware** (STM32G431, ARM GCC; uses STM32CubeG4 + TinyUSB if installed, otherwise fetches them):

```bash
cmake -S firmware/stm32g431 -B firmware/build-g431 -G Ninja
cmake --build firmware/build-g431
st-flash --reset write firmware/build-g431/ecustim_afg.bin 0x08000000   # first time, with an ST-Link
```

**Firmware updates over USB, no buttons and no programmer.** `ecustim bootloader` switches the outputs off and reboots the board into its built-in USB bootloader:

```bash
ecustim --dev afg bootloader                                               # STM32G431 -> ST DFU
dfu-util -a 0 -s 0x08000000:leave -D firmware/build-g431/ecustim_afg.bin   # comes back by itself

ecustim --dev stim bootloader                                              # RP2040 -> BOOTSEL
picotool load -x firmware/build/ecustim.uf2                                # or copy the .uf2 to RPI-RP2
```

First flash without an ST-Link: hold **BOOT0**, press and release **RESET**, release **BOOT0**, then run the same `dfu-util` command. The `dfu-util` message `Error during download get_status` after `File downloaded successfully` is normal: the board resets while it answers.

**Tests** (no hardware needed):

```bash
cmake -S firmware/native -B firmware/build-native && cmake --build firmware/build-native
ctest --test-dir firmware/build-native --output-on-failure     # C core unit tests
pip install -e "./python[dev]" && pytest python/tests           # Python + simulator integration
```

## Roadmap

- [x] **v0.1**: 4 independent PWM channels, SCPI-style protocol, safety limits and watchdog, CLI, Python library, PC simulator, CI
- [x] **v0.2**: crank/cam generation on **PIO** (any N-M wheel), RPM ramps, fault injection (dropped tooth, jitter, cam desync), edge measurement
- [ ] **v0.2.x**: non-missing-tooth wheels (Nissan 360, Subaru 36-2-2-2, Honda…), arbitrary tooth masks, intermittent faults, PIO-based input capture
- [x] **v0.3**: **STM32G431 function generator** (DDS, 12-bit DAC, VDDA-calibrated amplitudes, ADC self-measurement), with the portable core shared by both boards
- [ ] **v0.3.x**: ±10 V front-end (NE5532, digital offset, calibrated read-back), DAC3 → OPAMP up to ~1 MHz, sweep, burst, arbitrary waveforms
- [ ] **v0.4**: local daemon, **web UI** and an **MCP server** for AI assistants
- [ ] **v0.4.x**: front-end PCB in KiCad: Hall/open-collector outputs, 0–5 V analog sensor simulation (TPS, MAP, CLT, IAT), VR (inductive) crank output
- [ ] **v0.5**: closed-loop HIL demo: ECUStim generates RPM and C3CAN (open-source USB-CAN adapter) reads the ECU's response over CAN

## Repository layout

```text
firmware/core/     portable C: protocol parser, instrument model, trigger-wheel engine, PWM math
firmware/rp2040/   RP2040 hardware layer (PWM, PIO program, edge capture) + main loop
firmware/stm32g431/ STM32G431 hardware layer (DAC/DMA DDS, ADC read-back, USB CDC) + main loop
firmware/native/   PC build: unit tests + simulator
python/            Python library + `ecustim` CLI
docs/              protocol reference
AGENTS.md          instructions for AI agents
```

## License

MIT © Gabriel Fontini Ferreira

---

<sub>Keywords: function generator, DDS, arbitrary waveform generator, STM32G4, DAC, ECU stimulator, engine simulator, crank trigger simulator, trigger wheel 36-1 60-2, cam signal generator, programmable PWM signal generator, RP2040, Raspberry Pi Pico, hardware-in-the-loop (HIL), SCPI instrument, automotive test bench, AI agent, Claude Code, MCP.</sub>
