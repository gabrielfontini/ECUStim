"""Unit tests with a fake transport (no firmware, no hardware)."""

from typing import Dict, List

import pytest

from ecustim import ECUStim, ECUStimError
from ecustim.transport import ECUStimConnectionError


class FakeTransport:
    port = "fake"

    def __init__(self, replies: Dict[str, str]):
        self.replies = replies
        self.sent: List[str] = []
        self.closed = False

    def send_line(self, line: str) -> None:
        self.sent.append(line)

    def read_line(self, timeout: float) -> str:
        line = self.sent[-1]
        if line not in self.replies:
            raise ECUStimConnectionError("no reply")
        return self.replies[line]

    def close(self) -> None:
        self.closed = True


def test_pwm_builds_single_line():
    t = FakeTransport({"PWM1:FREQ 1000;DUTY 12.5;POL INV;STAT ON": "OK;OK;OK;OK"})
    ECUStim(t).pwm(1, freq=1000, duty=12.5, invert=True, on=True)
    assert t.sent == ["PWM1:FREQ 1000;DUTY 12.5;POL INV;STAT ON"]


def test_pwm_nothing_to_do_sends_nothing():
    t = FakeTransport({})
    ECUStim(t).pwm(1)
    assert t.sent == []


def test_error_reply_raises_with_code():
    t = FakeTransport({"PWM1:FREQ 5": 'ERR -222,"Data out of range"'})
    with pytest.raises(ECUStimError) as ei:
        ECUStim(t).pwm(1, freq=5)
    assert ei.value.code == -222
    assert ei.value.message == "Data out of range"
    assert ei.value.command == "PWM1:FREQ 5"


def test_error_in_later_segment_raises():
    t = FakeTransport({"PWM1:FREQ 100;DUTY 200": 'OK;ERR -222,"Data out of range"'})
    with pytest.raises(ECUStimError):
        ECUStim(t).pwm(1, freq=100, duty=200)


def test_idn_parsing():
    t = FakeTransport({"*IDN?": "ECUStim,ECUStim-RP2040,E66038B713849D31,0.1.0"})
    assert ECUStim(t).idn() == {
        "manufacturer": "ECUStim",
        "model": "ECUStim-RP2040",
        "serial": "E66038B713849D31",
        "fw": "0.1.0",
    }


def test_context_manager_closes():
    t = FakeTransport({})
    with ECUStim(t):
        pass
    assert t.closed
