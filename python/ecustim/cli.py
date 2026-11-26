"""ecustim - command-line control of the ECUStim instrument.

Designed to be used by people *and* by AI coding agents from a terminal:
every command accepts --json for machine-readable output, and the exit code
tells what happened (0 ok, 1 instrument rejected the command, 2 connection).
"""

from __future__ import annotations

import argparse
import json
import sys
import time
from typing import Any, Dict, List, Optional

from . import __version__
from .device import PRODUCT_AFG, PRODUCT_STIM, ECUStim, ECUStimError, list_devices
from .transport import ECUStimConnectionError

EXIT_OK = 0
EXIT_INSTRUMENT = 1
EXIT_CONNECTION = 2


def _fmt(v: float) -> str:
    return f"{v:.10g}"


def _onoff(v: bool) -> str:
    return "on" if v else "off"


def _print_status(st: Dict[str, Any]) -> None:
    outp = "ON" if st["outp"] else "OFF"
    wd = f"{st['wdog_ms']} ms" if st["wdog_ms"] else "off"
    trip = "  (WATCHDOG TRIPPED - outputs were switched off)" if st["wdog_trip"] else ""
    print(f"output: {outp}   watchdog: {wd}{trip}\n")

    if "func" in st:
        f = st["func"]
        duty = f"  duty {_fmt(f['duty'])} %" if f["shape"] == "SQU" else ""
        print(f"FUNC  {_onoff(f['on']):<4} active: {'yes' if f['active'] else 'no ':<4} "
              f"{f['shape']:<4} {_fmt(f['freq'])} Hz  {_fmt(f['vpp'])} Vpp  offset {_fmt(f['offset'])} V{duty}")
    if "crank" not in st:
        return

    cr, cam = st["crank"], st["cam"]
    ramp = f" -> {_fmt(cr['rpm_target'])} (ramping)" if cr["ramping"] else ""
    faults = []
    if cr["jitter"]:
        faults.append(f"jitter +-{_fmt(cr['jitter'])} %")
    if cr["drop"]:
        faults.append(f"tooth {cr['drop']} dropped")
    print(f"CRANK {_onoff(cr['on']):<4} active: {'yes' if cr['active'] else 'no ':<4} "
          f"{cr['pattern']:>6}  {_fmt(cr['rpm'])} rpm{ramp}  pol {cr['pol']}"
          + (f"  FAULTS: {', '.join(faults)}" if faults else ""))
    print(f"CAM   {_onoff(cam['on']):<4} {cam['teeth']} pulse(s)/720 deg  width {_fmt(cam['width'])} deg  "
          f"phase {_fmt(cam['phase'])} deg  pol {cam['pol']}\n")

    print(f"{'CH':<5}{'STATE':<7}{'ACTIVE':<8}{'FREQ (Hz)':>12}{'ACTUAL (Hz)':>14}{'DUTY (%)':>10}  POL")
    for c in st["pwm"]:
        print(
            f"PWM{c['ch']:<1} {_onoff(c['on']):<7}{'yes' if c['active'] else 'no':<8}"
            f"{_fmt(c['freq']):>12}{_fmt(c['freq_act']):>14}{c['duty']:>10g}  {c['pol']}"
        )


def _hint(st: Dict[str, Any], cmd: str, ch: Optional[int]) -> Optional[str]:
    if st["outp"]:
        return None
    if cmd == "func":
        on = st.get("func", {}).get("on", False)
    elif cmd == "pwm" and ch:
        on = st["pwm"][ch - 1]["on"]
    else:
        on = st.get("crank", {}).get("on", False)
    if cmd in ("pwm", "crank", "cam", "ramp", "func") and on:
        return "configured but the global output is OFF: run 'ecustim output on' to drive the pins"
    return None


def _crank_rpm_from_edges(st: Dict[str, Any], m: Dict[str, Any]) -> Optional[float]:
    teeth, missing = (int(x) for x in st["crank"]["pattern"].split("-"))
    present = teeth - missing - (1 if st["crank"]["drop"] else 0)
    if present <= 0 or not m["window_ms"]:
        return None
    return m["edges"] / present * 60.0 / (m["window_ms"] / 1000.0)


def _product_for(args: argparse.Namespace) -> Optional[str]:
    """Which board to auto-detect: --dev, else the one that has the feature."""
    if args.dev:
        return PRODUCT_AFG if args.dev == "afg" else PRODUCT_STIM
    if args.cmd == "func" or (args.cmd == "measure" and args.source == "FUNC"):
        return PRODUCT_AFG
    if args.cmd in ("pwm", "crank", "cam", "ramp", "measure"):
        return PRODUCT_STIM
    return None


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="ecustim",
        description="Control an ECUStim ECU stimulator / signal generator over USB.",
        epilog="Examples:\n"
        "  ecustim status\n"
        "  ecustim crank --pattern 60-2 --rpm 3000 --on\n"
        "  ecustim cam --on --teeth 1 --width 20 --phase 0\n"
        "  ecustim output on\n"
        "  ecustim ramp 6000 10 --wait\n"
        "  ecustim measure crank --ms 1000\n"
        "  ecustim pwm 1 --freq 1000 --duty 25 --on\n"
        "  ecustim func --shape sin --freq 1000 --vpp 2 --offset 1.65 --on\n"
        "  ecustim measure func --ms 500\n"
        "  ecustim stop\n"
        "  ecustim --port sim status        # no hardware: built-in simulator",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    p.add_argument("--port", help="serial port, 'sim' or 'sim:<path>' (default: auto-detect)")
    p.add_argument("--json", action="store_true", help="machine-readable JSON output")
    p.add_argument("--timeout", type=float, default=1.0, help="reply timeout in seconds")
    p.add_argument("--dev", choices=["stim", "afg"],
                   help="which board to auto-detect: stim (RP2040) or afg (STM32G431). "
                        "Default: chosen by the command")
    p.add_argument("--version", action="version", version=f"ecustim {__version__}")

    sub = p.add_subparsers(dest="cmd", required=True, metavar="COMMAND")

    sub.add_parser("list", help="list ECUStim devices found on USB")
    sub.add_parser("idn", help="identify the instrument")
    sub.add_parser("status", help="show every generator and the output state")
    sub.add_parser("limits", help="show the hard limits compiled into the firmware")
    sub.add_parser("reset", help="back to boot defaults (everything OFF)")
    sub.add_parser("stop", help="SAFE STOP: switch the global output OFF")

    o = sub.add_parser("output", help="global output switch")
    o.add_argument("state", choices=["on", "off"])

    def onoff(sp: argparse.ArgumentParser, what: str) -> None:
        g = sp.add_mutually_exclusive_group()
        g.add_argument("--on", dest="on", action="store_true", default=None, help=f"enable {what}")
        g.add_argument("--off", dest="on", action="store_false", help=f"disable {what}")

    def polarity(sp: argparse.ArgumentParser) -> None:
        g = sp.add_mutually_exclusive_group()
        g.add_argument("--invert", dest="invert", action="store_true", default=None,
                       help="inverted polarity (idle high)")
        g.add_argument("--normal", dest="invert", action="store_false",
                       help="normal polarity (idle low)")

    w = sub.add_parser("pwm", help="configure a PWM channel")
    w.add_argument("ch", type=int, help="channel number (1..4)")
    w.add_argument("--freq", type=float, help="frequency in Hz")
    w.add_argument("--duty", type=float, help="duty cycle in percent (0..100)")
    onoff(w, "the channel")
    polarity(w)

    c = sub.add_parser("crank", help="configure the crank (trigger wheel) signal")
    c.add_argument("--pattern", help='missing-tooth wheel, e.g. "60-2", "36-1", "12"')
    c.add_argument("--rpm", type=float, help="engine speed (stops a running ramp)")
    c.add_argument("--jitter", type=float, help="fault: +- percent random timing noise (0 = off)")
    c.add_argument("--drop", type=int, help="fault: tooth number forced missing (0 = none)")
    onoff(c, "the crank/cam generator")
    polarity(c)

    r = sub.add_parser("ramp", help="ramp the RPM linearly to TARGET in SECONDS")
    r.add_argument("target", type=float, help="target rpm")
    r.add_argument("seconds", type=float, help="ramp duration in seconds")
    r.add_argument("--wait", action="store_true", help="block until the ramp is finished")

    m = sub.add_parser("cam", help="configure the cam signal (synchronised to the crank)")
    m.add_argument("--teeth", type=int, help="pulses per 720 deg")
    m.add_argument("--width", type=float, help="pulse width in degrees")
    m.add_argument("--phase", type=float, help="first pulse start, degrees after crank tooth 1")
    onoff(m, "the cam output")
    polarity(m)

    fn = sub.add_parser("func", help="function generator (ECUStim-AFG board)")
    fn.add_argument("--shape", type=str.upper, choices=["SIN", "SQU", "TRI", "RAMP", "DC"])
    fn.add_argument("--freq", type=float, help="frequency in Hz")
    fn.add_argument("--vpp", type=float, help="amplitude, volts peak-to-peak")
    fn.add_argument("--offset", type=float, help="centre voltage (DC level)")
    fn.add_argument("--duty", type=float, help="square duty cycle in percent")
    onoff(fn, "the generator")

    me = sub.add_parser("measure", help="edges on an output/input (stim), or the generator output (FUNC)")
    me.add_argument("source", type=str.upper, choices=list(ECUStim.MEAS_SOURCES) + ["FUNC"])
    me.add_argument("--ms", type=int, default=500, help="measurement window in ms (max 2000)")

    sub.add_parser("bootloader", help="reboot the board into its USB bootloader (firmware update)")

    wd = sub.add_parser("watchdog", help="communication watchdog in ms (0 = disabled)")
    wd.add_argument("ms", type=int)

    rw = sub.add_parser("raw", help="send raw protocol lines and print the replies")
    rw.add_argument("lines", nargs="+", metavar="LINE")

    return p


def _run(args: argparse.Namespace, out: Dict[str, Any]) -> None:
    if args.cmd == "list":
        devs = list_devices()
        out["devices"] = devs
        out["ports"] = [d["port"] for d in devs]
        if not args.json:
            for d in devs:
                print(f"{d['port']:<16} {d['product']:<12} {d['serial']}")
            if not devs:
                print("no ECUStim board found on USB")
        return

    with ECUStim.open(args.port, timeout=args.timeout, product=_product_for(args)) as dev:
        out["port"] = dev.port

        if args.cmd == "idn":
            out["idn"] = dev.idn()
            if not args.json:
                i = out["idn"]
                print(f"{i['manufacturer']} {i['model']}  fw {i['fw']}  serial {i['serial']}  ({dev.port})")
            return

        if args.cmd == "limits":
            out["limits"] = dev.limits()
            if not args.json:
                for k, v in out["limits"].items():
                    print(f"{k:<16} {v}")
            return

        if args.cmd == "measure" and args.source == "FUNC":
            m = dev.func_measure(args.ms)
            out["measure"] = m
            if not args.json:
                print(f"FUNC output: {_fmt(m['vpp'])} Vpp  ({_fmt(m['vmin'])} .. {_fmt(m['vmax'])} V)  "
                      f"mean {_fmt(m['mean'])} V  freq {_fmt(m['freq'])} Hz  [{m['samples']} samples]")
            return

        if args.cmd == "measure":
            m = dev.measure(args.source, args.ms)
            out["measure"] = m
            if args.source == "CRANK":
                rpm = _crank_rpm_from_edges(dev.status(), m)
                if rpm is not None:
                    out["measure"]["rpm_estimate"] = round(rpm, 1)
            if not args.json:
                print(f"{m['src']}: {m['edges']} rising edges in {m['window_ms']} ms  "
                      f"freq {_fmt(m['freq'])} Hz  period {m['period_min_us']}..{m['period_max_us']} us"
                      + (f"  ~{out['measure']['rpm_estimate']:g} rpm" if "rpm_estimate" in out["measure"] else "")
                      + ("  OVERFLOW: signal too fast, use a shorter window" if m["overflow"] else ""))
            return

        if args.cmd == "bootloader":
            dev.enter_bootloader()
            if not args.json:
                print("rebooting into the USB bootloader: RP2040 -> picotool/UF2, "
                      "STM32G431 -> dfu-util -a 0 -s 0x08000000:leave -D ecustim_afg.bin")
            return

        if args.cmd == "raw":
            replies: List[str] = [dev.raw(line) for line in args.lines]
            out["replies"] = replies
            if not args.json:
                print("\n".join(replies))
            if any(part.strip().startswith("ERR") for r in replies for part in r.split(";")):
                out["ok"] = False
            return

        if args.cmd == "reset":
            dev.reset()
        elif args.cmd == "stop":
            dev.stop()
        elif args.cmd == "output":
            dev.output(args.state == "on")
        elif args.cmd == "watchdog":
            dev.watchdog(args.ms)
        elif args.cmd == "pwm":
            dev.pwm(args.ch, freq=args.freq, duty=args.duty, on=args.on, invert=args.invert)
        elif args.cmd == "crank":
            dev.crank(pattern=args.pattern, rpm=args.rpm, on=args.on, jitter=args.jitter,
                      drop=args.drop, invert=args.invert)
        elif args.cmd == "cam":
            dev.cam(on=args.on, teeth=args.teeth, width=args.width, phase=args.phase,
                    invert=args.invert)
        elif args.cmd == "func":
            dev.func(shape=args.shape, freq=args.freq, vpp=args.vpp, offset=args.offset,
                     duty=args.duty, on=args.on)
        elif args.cmd == "ramp":
            dev.ramp(args.target, args.seconds)
            if args.wait:
                deadline = time.monotonic() + args.seconds + 2.0
                while dev.ramping() and time.monotonic() < deadline:
                    time.sleep(0.05)

        st = dev.status()
        out["status"] = st
        hint = _hint(st, args.cmd, getattr(args, "ch", None))
        if hint:
            out["hint"] = hint
        if not args.json:
            _print_status(st)
            if hint:
                print(f"\nhint: {hint}")


def main(argv: Optional[List[str]] = None) -> int:
    args = build_parser().parse_args(argv)
    out: Dict[str, Any] = {"ok": True}
    code = EXIT_OK
    try:
        _run(args, out)
        if not out["ok"]:
            code = EXIT_INSTRUMENT
    except ECUStimError as exc:
        out = {"ok": False, "error": {"code": exc.code, "message": exc.message, "command": exc.command}}
        code = EXIT_INSTRUMENT
        if not args.json:
            print(f"error: {exc}", file=sys.stderr)
    except ECUStimConnectionError as exc:
        out = {"ok": False, "error": {"code": None, "message": str(exc)}}
        code = EXIT_CONNECTION
        if not args.json:
            print(f"connection error: {exc}", file=sys.stderr)
    if args.json:
        print(json.dumps(out))
    return code


if __name__ == "__main__":  # pragma: no cover
    sys.exit(main())
