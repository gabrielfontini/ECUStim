"""High-level driver for the ECUStim instrument."""

from __future__ import annotations

import json
import re
from typing import Any, Dict, List, Optional

from .transport import ECUStimConnectionError, SerialTransport, SimTransport, Transport

# USB product strings: the RP2040 board (crank/cam, PWM, edge measurement)
# and the STM32G431 function-generator board.
PRODUCT_STIM = "ECUStim"
PRODUCT_AFG = "ECUStim-AFG"
USB_PRODUCTS = (PRODUCT_STIM, PRODUCT_AFG)

_ERR_RE = re.compile(r'^ERR (-?\d+),"(.*)"$')


class ECUStimError(Exception):
    """The instrument rejected a command (SCPI error code + message)."""

    def __init__(self, code: int, message: str, command: str = ""):
        self.code = code
        self.message = message
        self.command = command
        where = f" (in: {command})" if command else ""
        super().__init__(f"ECUStim error {code}: {message}{where}")


def list_devices() -> List[Dict[str, str]]:
    """ECUStim boards on USB: [{"port", "product", "serial"}], found by product string."""
    try:
        from serial.tools import list_ports
    except ImportError:  # pragma: no cover
        return []
    devs = [
        {"port": p.device, "product": p.product or "", "serial": p.serial_number or ""}
        for p in list_ports.comports()
        if (p.product or "") in USB_PRODUCTS
    ]
    return sorted(devs, key=lambda d: d["port"])


def find_ports(product: Optional[str] = None) -> List[str]:
    """Serial ports of ECUStim boards, optionally only one product."""
    return [d["port"] for d in list_devices() if product is None or d["product"] == product]


def _num(v: float) -> str:
    """Formats a number the firmware's strtod understands."""
    return repr(float(v)) if not float(v).is_integer() else str(int(v))


class ECUStim:
    """One instrument. Every method maps to documented protocol commands."""

    def __init__(self, transport: Transport, timeout: float = 1.0):
        self._t = transport
        self.timeout = timeout

    # ------------------------------------------------------------ lifecycle
    @classmethod
    def open(
        cls, port: Optional[str] = None, timeout: float = 1.0, product: Optional[str] = None
    ) -> "ECUStim":
        """Opens a device.

        port: None (auto-detect), a serial device ("/dev/ttyACM0", "COM5"),
        "sim" (bundled simulator) or "sim:/path/to/ecustim_sim".
        product: with auto-detect, only consider this board ("ECUStim" or "ECUStim-AFG").
        """
        if port is None:
            ports = find_ports(product)
            if not ports:
                what = product or "ECUStim"
                raise ECUStimConnectionError(
                    f"no {what} board found on USB (use --port, or --port sim for the simulator)"
                )
            port = ports[0]
        if port == "sim":
            transport: Transport = SimTransport()
        elif port.startswith("sim:"):
            transport = SimTransport(port[4:])
        else:
            transport = SerialTransport(port)
        return cls(transport, timeout=timeout)

    @property
    def port(self) -> str:
        return getattr(self._t, "port", "?")

    def close(self) -> None:
        self._t.close()

    def __enter__(self) -> "ECUStim":
        return self

    def __exit__(self, *exc: Any) -> None:
        self.close()

    # ------------------------------------------------------------ raw access
    def raw(self, line: str, timeout: Optional[float] = None) -> str:
        """Sends one line and returns the reply line unchanged (no error check)."""
        self._t.send_line(line)
        return self._t.read_line(self.timeout if timeout is None else timeout)

    def query(self, line: str, timeout: Optional[float] = None) -> str:
        """Sends one line, raises ECUStimError if any part failed, returns the reply."""
        reply = self.raw(line, timeout)
        for part in reply.split(";"):
            m = _ERR_RE.match(part.strip())
            if m:
                raise ECUStimError(int(m.group(1)), m.group(2), line)
        return reply

    def command(self, line: str) -> None:
        """Sends set command(s); every part must answer OK."""
        reply = self.query(line)
        if any(part != "OK" for part in reply.split(";")):
            raise ECUStimError(-200, f"unexpected reply {reply!r}", line)

    # ------------------------------------------------------------ high level
    def idn(self) -> Dict[str, str]:
        manufacturer, model, serial, fw = self.query("*IDN?").split(",", 3)
        return {"manufacturer": manufacturer, "model": model, "serial": serial, "fw": fw}

    def status(self) -> Dict[str, Any]:
        return json.loads(self.query("STAT?"))

    def limits(self) -> Dict[str, Any]:
        return json.loads(self.query("SYST:LIM?"))

    def reset(self) -> None:
        """*RST: everything back to boot defaults (all outputs OFF)."""
        self.command("*RST")

    def output(self, on: bool) -> None:
        """Global output switch. Nothing leaves the pins while it is OFF."""
        self.command(f"OUTP {'ON' if on else 'OFF'}")

    def stop(self) -> None:
        """Safe stop: global output OFF (channel settings are kept)."""
        self.command("OUTP OFF")

    def pwm(
        self,
        ch: int,
        *,
        freq: Optional[float] = None,
        duty: Optional[float] = None,
        on: Optional[bool] = None,
        invert: Optional[bool] = None,
    ) -> None:
        """Configures a PWM channel in a single protocol line."""
        parts = []
        if freq is not None:
            parts.append(f"FREQ {_num(freq)}")
        if duty is not None:
            parts.append(f"DUTY {_num(duty)}")
        if invert is not None:
            parts.append(f"POL {'INV' if invert else 'NORM'}")
        if on is not None:
            parts.append(f"STAT {'ON' if on else 'OFF'}")
        if not parts:
            return
        self.command(f"PWM{int(ch)}:" + ";".join(parts))

    # ------------------------------------------------------------ trigger wheel
    def crank(
        self,
        *,
        pattern: Optional[str] = None,
        rpm: Optional[float] = None,
        on: Optional[bool] = None,
        jitter: Optional[float] = None,
        drop: Optional[int] = None,
        invert: Optional[bool] = None,
    ) -> None:
        """Crank signal. pattern: missing-tooth wheel such as "60-2", "36-1", "12".
        jitter: +-percent random timing noise. drop: tooth number forced missing (0 = none)."""
        parts = []
        if pattern is not None:
            parts.append(f"PATT {pattern}")
        if rpm is not None:
            parts.append(f"RPM {_num(rpm)}")
        if jitter is not None:
            parts.append(f"JITT {_num(jitter)}")
        if drop is not None:
            parts.append(f"DROP {int(drop)}")
        if invert is not None:
            parts.append(f"POL {'INV' if invert else 'NORM'}")
        if on is not None:
            parts.append(f"STAT {'ON' if on else 'OFF'}")
        if parts:
            self.command("CRANK:" + ";".join(parts))

    def ramp(self, target_rpm: float, seconds: float) -> None:
        """Linear RPM ramp from the current RPM."""
        self.command(f"CRANK:RAMP {_num(target_rpm)},{_num(seconds)}")

    def ramping(self) -> bool:
        return self.query("CRANK:RAMP?") == "1"

    def cam(
        self,
        *,
        on: Optional[bool] = None,
        teeth: Optional[int] = None,
        width: Optional[float] = None,
        phase: Optional[float] = None,
        invert: Optional[bool] = None,
    ) -> None:
        """Cam signal: `teeth` pulses per 720 deg, `width` and `phase` in degrees."""
        parts = []
        if teeth is not None:
            parts.append(f"TEETH {int(teeth)}")
        if width is not None:
            parts.append(f"WIDTH {_num(width)}")
        if phase is not None:
            parts.append(f"PHASE {_num(phase)}")
        if invert is not None:
            parts.append(f"POL {'INV' if invert else 'NORM'}")
        if on is not None:
            parts.append(f"STAT {'ON' if on else 'OFF'}")
        if parts:
            self.command("CAM:" + ";".join(parts))

    # ------------------------------------------------------------ measurement
    MEAS_SOURCES = ("CRANK", "CAM", "PWM1", "PWM2", "PWM3", "PWM4", "IN1", "IN2")

    def measure(self, source: str, ms: int = 500) -> Dict[str, Any]:
        """Counts rising edges on an output (internal loopback) or input for `ms`.
        Returns edges, freq (Hz), period_min_us, period_max_us, overflow."""
        reply = self.query(f"MEAS:EDG? {source.upper()},{int(ms)}", timeout=self.timeout + ms / 1000.0)
        return json.loads(reply)

    # ------------------------------------------------------------ function generator
    FUNC_SHAPES = ("SIN", "SQU", "TRI", "RAMP", "DC")

    def func(
        self,
        *,
        shape: Optional[str] = None,
        freq: Optional[float] = None,
        vpp: Optional[float] = None,
        offset: Optional[float] = None,
        duty: Optional[float] = None,
        on: Optional[bool] = None,
    ) -> None:
        """Function generator (ECUStim-AFG). shape: SIN, SQU, TRI, RAMP, DC.
        When shape, freq, vpp and offset are all given they are applied atomically."""
        parts = []
        if None not in (shape, freq, vpp, offset):
            parts.append(f"APPL {shape},{_num(freq)},{_num(vpp)},{_num(offset)}")
        else:
            if shape is not None:
                parts.append(f"SHAP {shape}")
            if freq is not None:
                parts.append(f"FREQ {_num(freq)}")
            # order so that levels stay valid while moving: shrink first, then move
            if vpp is not None:
                parts.append(f"VPP {_num(vpp)}")
            if offset is not None:
                parts.append(f"OFFS {_num(offset)}")
        if duty is not None:
            parts.append(f"DUTY {_num(duty)}")
        if on is not None:
            parts.append(f"STAT {'ON' if on else 'OFF'}")
        if parts:
            self.command("FUNC:" + ";".join(parts))

    def func_measure(self, ms: int = 500) -> Dict[str, Any]:
        """The generator measures its own output (ADC read-back).
        Returns vmin, vmax, vpp, mean (volts) and freq (Hz, 0 if not periodic)."""
        reply = self.query(f"FUNC:MEAS? {int(ms)}", timeout=self.timeout + ms / 1000.0)
        return json.loads(reply)

    def enter_bootloader(self) -> None:
        """Outputs off, then the board reboots into its USB bootloader (RP2040: UF2 /
        picotool; STM32G431: ST DFU, flash with dfu-util). The connection is lost."""
        self.command("SYST:BOOT")
        self.close()

    def watchdog(self, ms: int) -> None:
        """Communication watchdog: outputs go OFF if silent for `ms` (0 = off)."""
        self.command(f"SYST:WDOG {int(ms)}")
