"""Select independent loopback listeners for the local Morph Web service."""

from contextlib import ExitStack
import errno
import socket
import subprocess


HOST = "127.0.0.1"
WEB_PORT = 38271
RELAY_PORT = 38281
FALLBACK_START = {"port": WEB_PORT, "relay": RELAY_PORT, "fastcgi": 38291}


def _reserve(sockets, port):
    probe = sockets.enter_context(socket.socket(socket.AF_INET, socket.SOCK_STREAM))
    probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        probe.bind((HOST, port))
        probe.listen(1)
    except OSError as error:
        if error.errno != errno.EADDRINUSE:
            raise
        return None
    return probe.getsockname()[1]


def select_ports(preferred):
    """Keep available preferences before allocating any replacements."""
    with ExitStack() as sockets:
        selected = {}
        for component, port in preferred.items():
            if type(port) is not int or not 1 <= port <= 65535:
                raise ValueError(f"Invalid {component} port")
            selected[component] = _reserve(sockets, port)
        for component, port in selected.items():
            if port is not None:
                continue
            first = FALLBACK_START[component]
            for candidate in range(first, first + 10):
                available = _reserve(sockets, candidate)
                if available is not None:
                    break
            else:
                available = _reserve(sockets, 0)
                if available is None:
                    raise RuntimeError(f"No available port for {component}")
            selected[component] = available
        return selected


def start_on_free_ports(preferred, launch):
    """Retry a lost bind race only after the failed launch has cleaned up."""
    ports = select_ports(preferred)
    for attempt in range(3):
        try:
            return launch(ports)
        except (RuntimeError, subprocess.CalledProcessError, OSError):
            if attempt == 2:
                raise
            replacement = select_ports(ports)
            if replacement == ports:
                raise
            ports = replacement
