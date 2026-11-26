"""ECUStim - open-source, AI-agent-ready ECU stimulator / signal generator."""

from .device import ECUStim, ECUStimError, find_ports, list_devices
from .transport import ECUStimConnectionError, SerialTransport, SimTransport, Transport

__all__ = [
    "ECUStim",
    "ECUStimError",
    "ECUStimConnectionError",
    "find_ports",
    "list_devices",
    "SerialTransport",
    "SimTransport",
    "Transport",
]
__version__ = "0.3.0"
