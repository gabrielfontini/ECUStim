# ecustim (Python)

Library and command-line tool for the [ECUStim](../README.md) instrument.

```bash
pip install -e ./python
ecustim list
ecustim status
ecustim crank --pattern 60-2 --rpm 3000 --on
ecustim output on
ecustim measure crank
ecustim stop
```

```python
from ecustim import ECUStim

with ECUStim.open() as dev:          # auto-detects the USB device
    dev.crank(pattern="60-2", rpm=3000, on=True)
    dev.output(True)
    dev.ramp(6000, 5)
    print(dev.measure("crank", 1000))
    print(dev.status())
    dev.stop()
```

Use `--port sim` (or `ECUStim.open("sim")`) to talk to the PC simulator
built from `firmware/native`.
