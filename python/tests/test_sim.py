"""Integration tests: Python library + CLI against the real firmware core,
compiled for the PC (firmware/native -> ecustim_sim)."""

import json

import pytest

from ecustim import ECUStim, ECUStimError, cli
from ecustim.transport import default_sim_path

pytestmark = pytest.mark.skipif(
    default_sim_path() is None, reason="simulator not built (firmware/build-native/ecustim_sim)"
)


@pytest.fixture
def dev():
    d = ECUStim.open("sim")
    yield d
    d.close()


def test_idn(dev):
    assert dev.idn()["model"] == "ECUStim-RP2040"


def test_boot_is_safe(dev):
    st = dev.status()
    assert st["outp"] is False
    assert not any(c["active"] for c in st["pwm"])


def test_pwm_and_output(dev):
    dev.pwm(2, freq=6000, duty=40, on=True)
    st = dev.status()
    assert st["pwm"][1]["on"] and not st["pwm"][1]["active"]
    dev.output(True)
    st = dev.status()
    assert st["pwm"][1]["active"]
    assert st["pwm"][1]["freq"] == 6000
    assert abs(st["pwm"][1]["freq_act"] - 6000) < 1
    dev.stop()
    assert not dev.status()["pwm"][1]["active"]


def test_limits_enforced(dev):
    lim = dev.limits()
    with pytest.raises(ECUStimError) as ei:
        dev.pwm(1, freq=lim["pwm_freq_max"] * 2)
    assert ei.value.code == -222


def test_cli_json(capsys):
    assert cli.main(["--port", "sim", "--json", "pwm", "1", "--freq", "500", "--on"]) == 0
    out = json.loads(capsys.readouterr().out)
    assert out["ok"] is True
    assert out["status"]["pwm"][0]["freq"] == 500
    assert "hint" in out  # output is still OFF


def test_cli_error_exit_code(capsys):
    assert cli.main(["--port", "sim", "--json", "pwm", "1", "--duty", "150"]) == 1
    out = json.loads(capsys.readouterr().out)
    assert out["ok"] is False
    assert out["error"]["code"] == -222


def test_cli_raw(capsys):
    assert cli.main(["--port", "sim", "raw", "PWM3:FREQ 250;DUTY 10", "PWM3:FREQ?"]) == 0
    assert capsys.readouterr().out.split() == ["OK;OK", "250"]


# ------------------------------------------------------------------ v0.2


def test_crank_and_cam(dev):
    dev.crank(pattern="36-1", rpm=4500, on=True)
    dev.cam(on=True, teeth=1, width=30, phase=90)
    st = dev.status()
    assert st["crank"]["pattern"] == "36-1"
    assert st["crank"]["rpm"] == 4500
    assert st["crank"]["on"] and not st["crank"]["active"]
    assert st["cam"] == {"on": True, "teeth": 1, "width": 30, "phase": 90, "pol": "NORM"}
    dev.output(True)
    assert dev.status()["crank"]["active"]
    dev.stop()


def test_crank_faults(dev):
    dev.crank(jitter=5, drop=7)
    st = dev.status()["crank"]
    assert st["jitter"] == 5 and st["drop"] == 7
    with pytest.raises(ECUStimError) as ei:
        dev.crank(pattern="60-60")
    assert ei.value.code == -221


def test_ramp_starts(dev):
    dev.crank(rpm=1000)
    dev.ramp(5000, 30)
    assert dev.ramping()
    st = dev.status()["crank"]
    assert st["ramping"] and st["rpm_target"] == 5000
    dev.crank(rpm=2000)  # a direct RPM cancels the ramp
    assert not dev.ramping()


def test_measure_not_on_pc(dev):
    with pytest.raises(ECUStimError) as ei:
        dev.measure("crank", 100)
    assert ei.value.code == -241


def test_cli_crank_hint(capsys):
    assert cli.main(["--port", "sim", "--json", "crank", "--pattern", "60-2", "--rpm", "3000", "--on"]) == 0
    out = json.loads(capsys.readouterr().out)
    assert out["status"]["crank"]["rpm"] == 3000
    assert "hint" in out


# ------------------------------------------------------------------ v0.3 (function generator)


def test_func(dev):
    dev.func(shape="TRI", freq=2000, vpp=1.5, offset=1.2, on=True)
    f = dev.status()["func"]
    assert (f["shape"], f["freq"], f["vpp"], f["offset"], f["on"], f["active"]) == (
        "TRI", 2000, 1.5, 1.2, True, False)
    dev.output(True)
    assert dev.status()["func"]["active"]
    dev.func(shape="SQU", duty=25)
    assert dev.status()["func"]["duty"] == 25
    dev.stop()


def test_func_clipping_rejected(dev):
    with pytest.raises(ECUStimError) as ei:
        dev.func(shape="SIN", freq=1000, vpp=3.0, offset=3.0)
    assert ei.value.code == -221


def test_func_measure_not_on_pc(dev):
    with pytest.raises(ECUStimError) as ei:
        dev.func_measure(100)
    assert ei.value.code == -241


def test_cli_func(capsys):
    assert cli.main(["--port", "sim", "--json", "func", "--shape", "sin", "--freq", "440",
                     "--vpp", "1", "--offset", "1.65", "--on"]) == 0
    out = json.loads(capsys.readouterr().out)
    assert out["status"]["func"]["freq"] == 440
    assert "hint" in out
