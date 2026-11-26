"""Line-oriented transports: real USB serial port or the PC simulator."""

from __future__ import annotations

import os
import queue
import shutil
import subprocess
import threading
from pathlib import Path
from typing import Optional, Protocol


class ECUStimConnectionError(Exception):
    """The instrument could not be reached (port missing, timeout, simulator gone)."""


class Transport(Protocol):
    def send_line(self, line: str) -> None: ...

    def read_line(self, timeout: float) -> str: ...

    def close(self) -> None: ...


class SerialTransport:
    """USB CDC serial port. The baud rate is irrelevant for USB CDC."""

    def __init__(self, port: str):
        import serial  # imported lazily so the simulator works without pyserial

        try:
            self._ser = serial.Serial(port, 115200, timeout=0.1, write_timeout=1.0)
        except serial.SerialException as exc:
            raise ECUStimConnectionError(f"cannot open {port}: {exc}") from exc
        self.port = port
        self._buf = b""
        self._ser.reset_input_buffer()

    def send_line(self, line: str) -> None:
        self._ser.write(line.encode("ascii") + b"\n")
        self._ser.flush()

    def read_line(self, timeout: float) -> str:
        import time

        deadline = time.monotonic() + timeout
        while b"\n" not in self._buf:
            if time.monotonic() > deadline:
                raise ECUStimConnectionError(f"timeout waiting for reply on {self.port}")
            self._buf += self._ser.read(self._ser.in_waiting or 1)
        line, _, self._buf = self._buf.partition(b"\n")
        return line.decode("ascii", errors="replace").strip()

    def close(self) -> None:
        self._ser.close()


def default_sim_path() -> Optional[Path]:
    """Finds the simulator binary: $ECUSTIM_SIM, the repo build dir, or PATH."""
    env = os.environ.get("ECUSTIM_SIM")
    if env:
        return Path(env)
    repo_build = Path(__file__).resolve().parents[2] / "firmware" / "build-native" / "ecustim_sim"
    if repo_build.exists():
        return repo_build
    found = shutil.which("ecustim_sim")
    return Path(found) if found else None


class SimTransport:
    """Runs the firmware core simulator (firmware/native) as a subprocess."""

    def __init__(self, path: Optional[str] = None):
        sim = Path(path) if path else default_sim_path()
        if sim is None or not sim.exists():
            raise ECUStimConnectionError(
                "simulator not found: build it with "
                "'cmake -S firmware/native -B firmware/build-native && "
                "cmake --build firmware/build-native' or set ECUSTIM_SIM"
            )
        self.port = f"sim:{sim}"
        self._proc = subprocess.Popen(
            [str(sim)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
            bufsize=1,
        )
        self._lines: "queue.Queue[Optional[str]]" = queue.Queue()
        self._reader = threading.Thread(target=self._read_loop, daemon=True)
        self._reader.start()

    def _read_loop(self) -> None:
        assert self._proc.stdout is not None
        for line in self._proc.stdout:
            self._lines.put(line.strip())
        self._lines.put(None)

    def send_line(self, line: str) -> None:
        assert self._proc.stdin is not None
        try:
            self._proc.stdin.write(line + "\n")
            self._proc.stdin.flush()
        except BrokenPipeError as exc:
            raise ECUStimConnectionError("simulator exited") from exc

    def read_line(self, timeout: float) -> str:
        try:
            line = self._lines.get(timeout=timeout)
        except queue.Empty as exc:
            raise ECUStimConnectionError("timeout waiting for simulator reply") from exc
        if line is None:
            raise ECUStimConnectionError("simulator exited")
        return line

    def close(self) -> None:
        if self._proc.poll() is None:
            assert self._proc.stdin is not None
            self._proc.stdin.close()
            try:
                self._proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                self._proc.kill()
