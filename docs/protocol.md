# ECUStim protocol reference (v0.3)

ECUStim boards appear as USB CDC serial ports. The baud rate does not matter. The same protocol and core firmware run on two boards:

| USB product | Board | Command groups |
|---|---|---|
| `ECUStim` | Raspberry Pi Pico (RP2040) | `PWM`, `CRANK`, `CAM`, `MEAS` |
| `ECUStim-AFG` | WeAct STM32G431 | `FUNC` (function generator) |

The common commands (`*IDN?`, `*RST`, `OUTP`, `SYST:*`, `STAT?`, `HELP?`) exist on both boards. A command that a board does not support answers `-113`. `HELP?` lists the commands that a board does support. The protocol is plain ASCII text, organised by lines, in the style of SCPI.

## Framing

- Every command line ends with `\n` (a `\r` alone also works).
- The instrument sends **exactly one reply line** per non-empty input line. An empty line gets no reply, but it still counts as a heartbeat for the watchdog.
- Maximum input line length: 160 characters. A longer line is rejected with `-363`.
- Keywords are case-insensitive and accept the **short** form (the uppercase letters) or the **long** form: `FREQ` = `FREQuency` = `frequency`.

## Replies

| Situation | Reply |
|---|---|
| set command succeeded | `OK` |
| query | the value, e.g. `1000`, `1`, `NORM`, or JSON |
| error | `ERR <code>,"<message>"` |

Several commands on one line are separated by `;`. Their replies are joined with `;` in the same order:

```text
> PWM1:FREQ 1000;DUTY 25;STAT ON
< OK;OK;OK
```

The **first error stops the line**. Commands before it have already executed:

```text
> PWM1:DUTY 33;PWM1:FREQ 1;PWM1:DUTY 44
< OK;ERR -222,"Data out of range"
```

### Implied path

As in SCPI, a command without a leading `:` continues the path of the previous command on the same line. `PWM2:FREQ 100;DUTY 30` therefore means `PWM2:DUTY 30`. A leading `:` restarts from the root (`PWM2:STAT ON;:OUTP ON`). If the implied path does not resolve, ECUStim tries the command from the root, so `PWM1:FREQ 100;PWM2:FREQ 200` and `PWM1:STAT ON;OUTP ON` also work.

## Numbers and booleans

- Numbers use C `strtod` syntax: `1000`, `12.5`, `1e5`. Units and suffixes (`1kHz`) are **not** accepted.
- Booleans: `ON`, `OFF`, `1`, `0`. Boolean queries return `1` or `0`.

## Commands

### Common

| Command | Reply | Description |
|---|---|---|
| `*IDN?` | `ECUStim,ECUStim-RP2040,<serial>,<fw>` | identification |
| `*RST` | `OK` | everything back to boot defaults: all OFF, 1 kHz, 50 %, watchdog off |
| `*OPC?` | `1` | operation complete (commands run synchronously) |
| `HELP?` | comma-separated list | every command, `[?]` = set and query, `?` = query only |

### Output

| Command | Description |
|---|---|
| `OUTPut ON\|OFF` | global output switch. A channel drives its pin only when **OUTP is ON and the channel's STAT is ON**. OFF at boot |
| `OUTPut?` | `1` / `0` |

### PWM channels: `PWM<n>`, n = 1..4

| Command | Range | Description |
|---|---|---|
| `PWM<n>:FREQuency <Hz>` | 10 – 1 000 000 | requested frequency |
| `PWM<n>:FREQuency?` | | requested frequency |
| `PWM<n>:FREQuency:ACTual?` | | frequency actually generated, after the hardware divider/TOP quantisation |
| `PWM<n>:DUTYcycle <pct>` | 0 – 100 | duty cycle in percent |
| `PWM<n>:DUTYcycle?` | | |
| `PWM<n>:STATe ON\|OFF` | | channel enable |
| `PWM<n>:STATe?` | | `1` / `0` |
| `PWM<n>:POLarity NORMal\|INVerted` | | `NORM`: idle low. `INV`: idle high, use it with inverting transistor stages |
| `PWM<n>:POLarity?` | | `NORM` / `INV` |

When a channel is not driving, its pin stays at the **0 % duty level**: low for `NORM`, high for `INV`.

Each channel uses its own hardware PWM slice, so all channels run at independent frequencies.

### Crank: trigger-wheel generator

The crank and cam signals come from one PIO state machine. Every edge lands on an exact system-clock cycle (8 ns at 125 MHz). Speed changes keep the average RPM exact, with the remainder carried from tooth to tooth (< 1 ppm, far below the crystal's tolerance). Geometry changes (pattern, cam, faults) are applied at the next 720° boundary, so the ECU never sees half of an old wheel and half of a new one.

| Command | Range | Description |
|---|---|---|
| `CRANK:STATe ON\|OFF` / `?` | | crank/cam generator enable. It drives only while `OUTP` is ON |
| `CRANK:PATTern <N>[-<M>]` / `?` | N 1–180, M < N | missing-tooth wheel: `60-2`, `36-1`, `24-1`, `12`… N positions, the last M missing. Quotes are optional |
| `CRANK:RPM <rpm>` / `?` | 10 – 20 000 | engine speed. Setting it cancels a running ramp. The query returns the current value, which follows the ramp |
| `CRANK:RAMP <rpm>,<s>` | 0 – 3600 s | linear ramp from the current RPM. `0` s jumps straight to the target |
| `CRANK:RAMP?` | | `1` while a ramp is running |
| `CRANK:JITTer <pct>` / `?` | 0 – 20 | **fault:** random ±pct timing noise on every segment, with zero mean |
| `CRANK:DROP <tooth>` / `?` | 0 – N | **fault:** this tooth (1 = first after the gap) is forced missing. `0` = none |
| `CRANK:POLarity NORM\|INV` / `?` | | `INV` for inverting output stages |

Wheel geometry: tooth 1 is the first tooth after the gap and starts at crank angle 0°. Each tooth is high for the first half of its pitch. One engine cycle is 720° (two crank revolutions).

### Cam

| Command | Range | Description |
|---|---|---|
| `CAM:STATe ON\|OFF` / `?` | | cam output (GPIO11), synchronised to the crank |
| `CAM:TEETH <n>` / `?` | 1 – 36 | pulses per 720°, evenly spaced |
| `CAM:WIDTh <deg>` / `?` | 0.01 – < 720/n | pulse width |
| `CAM:PHASe <deg>` / `?` | 0 – < 720 | start of the first pulse, in degrees after crank tooth 1. Use it to simulate **cam/crank desync** |
| `CAM:POLarity NORM\|INV` / `?` | | |

Example: VW-style 60-2 with a cam half-moon:

```text
> CRANK:PATT 60-2;RPM 850;STAT ON;:CAM:STAT ON;TEETH 1;WIDTH 180;PHASE 0;:OUTP ON
< OK;OK;OK;OK;OK;OK;OK;OK
```

### Measurement

| Command | Description |
|---|---|
| `MEASure:EDGes? <src>,<ms>` | counts rising edges for 1 – 2000 ms. `<src>`: `CRANK`, `CAM`, `PWM1`…`PWM4` (the outputs, through an internal loopback in the pad input buffer, no wiring needed) or `IN1`/`IN2` (GPIO20/21, 3.3 V, pull-up) |

```text
> MEAS:EDG? CRANK,1000
< {"src":"CRANK","window_ms":1000,"edges":2899,"freq":2899.9981,"period_min_us":313,"period_max_us":1000,"overflow":false}
```

`freq` is computed from the first to the last edge in the window, so it is accurate. `period_min_us` and `period_max_us` come from interrupt timestamps, which can be up to ~20 µs late. Use them to spot the gap, not to measure timing precisely; the **generated** signal itself is exact to the clock cycle. The instrument stops counting after 100 000 edges (`overflow:true`), so the edge counter is meant for signals up to ~50 kHz. The PC simulator answers `-241`.

### Function generator: `FUNC` (ECUStim-AFG)

Waveforms are made by DDS: a 32-bit phase accumulator feeds a 12-bit DAC at 1 MS/s.

- Frequency resolution: 0.00023 Hz.
- Frequency changes are phase-continuous.
- Frequency accuracy comes from the crystal.
- Amplitudes are scaled to the **measured** VDDA, read against the factory-calibrated internal reference, so `1 Vpp` really is 1 Vpp.

| Command | Range | Description |
|---|---|---|
| `FUNCtion:STATe ON\|OFF` / `?` | | generator enable. It drives only while `OUTP` is ON; otherwise the output sits at ~0 V |
| `FUNCtion:SHAPe SIN\|SQUare\|TRIangle\|RAMP\|DC` / `?` | | waveform |
| `FUNCtion:FREQuency <Hz>` / `?` | 0.01 – 100 000 | |
| `FUNCtion:VPP <V>` / `?` | 0 – range | peak-to-peak amplitude |
| `FUNCtion:OFFSet <V>` / `?` | within range | centre voltage. For `DC` it is the output level |
| `FUNCtion:DUTYcycle <pct>` / `?` | 0 – 100 | square only |
| `FUNCtion:APPLy <shape>,<Hz>,<Vpp>,<offset>` / `?` | | sets all four in one validated step |
| `FUNCtion:MEASure? <ms>` | 1 – 2000 | **the generator measures its own output** through ADC read-back and returns JSON with `vmin`, `vmax`, `vpp`, `mean` and `freq` |

The output range is `SYST:LIM?` → `func_vmin` … `func_vmax` (0 V … VDDA for the bare board). A setting that would clip, meaning offset ± Vpp/2 outside the range, is rejected with `-221`:

```text
> FUNC:APPL SIN,1000,2,1.65;STAT ON;:OUTP ON
< OK;OK;OK
> FUNC:MEAS? 500
< {"window_ms":500,"samples":850000,"vmin":0.6476,"vmax":2.6543,"vpp":2.0067,"mean":1.6501,"freq":999.9997}
```

How `FUNC:MEAS?` works:
- It samples at 1.7 MS/s through DMA, so no samples are lost, and uses the sample index as its time base.
- It sets its thresholds from the first half of the window and times rising crossings with interpolation in the second half.
- The window therefore has to hold **at least ~3 periods**, and the signal has to be **at least ~0.1 Vpp**, for `freq` to be reported; otherwise `freq` is `0`.
- `vpp` is computed as max − min, so it includes noise. With a scope ground lead connected, expect a few tens of mV more than the true amplitude.
- The first 2 ms are discarded, because the output may still be switching to a new waveform.
- The PC simulator answers `-241`.

### System

| Command | Description |
|---|---|
| `SYSTem:WDOG <ms>` | communication watchdog, 0 – 60000 ms, `0` = disabled (default). While OUTP is ON, if no line arrives for `<ms>`, the instrument switches OUTP OFF and sets `wdog_trip` in `STAT?`. Only an explicit `OUTP ON` turns the outputs back on |
| `SYSTem:WDOG?` | current value |
| `SYSTem:LIMits?` | JSON with the hard limits compiled into the firmware |
| `SYSTem:BOOTloader` | switches the outputs off, answers `OK`, then reboots into the USB bootloader for a firmware update: RP2040 → `picotool`/UF2, STM32G431 → ST DFU (`dfu-util -a 0 -s 0x08000000:leave -D ecustim_afg.bin`) |
| `SYSTem:VERSion?` | firmware version |
| `STATus?` | full state as one JSON line (below) |

```json
{"outp":true,"wdog_ms":0,"wdog_trip":false,"pwm":[
  {"ch":1,"on":true,"active":true,"freq":6000,"freq_act":6000.096,"duty":50,"pol":"NORM"}, ...]}
```

The JSON also contains `"crank":{…}` and `"cam":{…}` objects with the fields of the commands above. `active` means the pins are really driving: `outp && on`.

## Error codes

The codes come from the SCPI-99 standard error list.

| Code | Message | Typical cause |
|---|---|---|
| -102 | Syntax error | empty header node (`PWM1::FREQ`), a lone `?` |
| -104 | Data type error | `PWM1:FREQ abc`, `PWM1:FREQ 100Hz`, `OUTP maybe` |
| -108 | Parameter not allowed | parameter on a query (`PWM1:FREQ? 5`) |
| -109 | Missing parameter | `PWM1:FREQ` |
| -113 | Undefined header | unknown command, or set/query form not supported |
| -114 | Header suffix out of range | `PWM9:FREQ 100` |
| -200 | Execution error | internal: the reply does not fit, or the hardware cannot produce the value |
| -221 | Settings conflict | valid values that do not work together: `CRANK:PATT 60-60`, cam pulses that would overlap |
| -222 | Data out of range | outside the hard limits (`SYST:LIM?`) |
| -241 | Hardware missing | measurement on the PC simulator |
| -363 | Input buffer overrun | line longer than 160 characters |

## Safety model

1. At boot, after `*RST` and after a hardware watchdog reset, every output is **OFF**.
2. The limits are compile-time constants (`firmware/core/ecustim_limits.h`). No command can change them.
3. The firmware's hardware watchdog reboots the chip if the main loop hangs, and the outputs come back OFF.
4. The optional communication watchdog switches the outputs off if the host goes silent. It is meant for daemons and long unattended tests.
