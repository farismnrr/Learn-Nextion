"""Talk to a real Nextion display over a serial port (pyserial).

The display itself is the backend: every command here is executed by the
Nextion firmware and its reply is decoded from the wire.
"""

from __future__ import annotations

import os
import time
from typing import Callable, Iterator

from . import protocol as P


class DeviceError(RuntimeError):
    """Serial/device level failure with an actionable message."""


def _open_serial(port: str, baud: int, timeout: float):
    try:
        import serial  # pyserial
    except ImportError as exc:  # pragma: no cover - dependency is in install_requires
        raise DeviceError("pyserial is not installed: pip install pyserial") from exc
    try:
        return serial.serial_for_url(port, baudrate=baud, timeout=timeout, write_timeout=5)
    except Exception as exc:
        hint = ""
        if port.upper().startswith("COM"):
            hint = (" — COM ports are Windows names. From WSL attach the USB adapter with "
                    "`usbipd attach --wsl --busid <id>` and use /dev/ttyUSB0, or run this CLI with Windows Python.")
        elif "Permission denied" in str(exc):
            hint = " — add yourself to the dialout group: sudo usermod -aG dialout $USER (then re-login)"
        raise DeviceError(f"Cannot open serial port {port} @ {baud}: {exc}{hint}") from exc


class NextionDevice:
    """A connected display. Use as a context manager."""

    def __init__(self, port: str, baud: int = 9600, timeout: float = 0.5,
                 encoding: str = P.ENCODING):
        if not port:
            raise DeviceError("No serial port given. Use --port or `session set --port <dev>` "
                              "(see `device ports`).")
        self.port = port
        self.baud = baud
        self.timeout = timeout
        self.encoding = encoding
        self._ser = None
        self._buf = b""
        self.pending_events: list[dict] = []

    # ── lifecycle ──────────────────────────────────────────────────────
    def open(self) -> "NextionDevice":
        self._ser = _open_serial(self.port, self.baud, self.timeout)
        return self

    def close(self) -> None:
        if self._ser is not None:
            self._ser.close()
            self._ser = None

    def __enter__(self):
        return self.open()

    def __exit__(self, *exc):
        self.close()

    @property
    def ser(self):
        if self._ser is None:
            raise DeviceError("Device is not open")
        return self._ser

    def set_baud(self, baud: int) -> None:
        self.baud = baud
        self.ser.baudrate = baud

    # ── raw I/O ────────────────────────────────────────────────────────
    def write(self, cmd: str) -> None:
        self.ser.write(P.encode(cmd, self.encoding))
        self.ser.flush()

    def _read_frames(self, deadline: float) -> list[dict]:
        out = []
        while time.monotonic() < deadline:
            waiting = self.ser.in_waiting
            chunk = self.ser.read(waiting or 1)
            if chunk:
                self._buf += chunk
                frames, self._buf = P.split_frames(self._buf)
                out.extend(P.decode_frame(f, self.encoding) for f in frames)
                if out:
                    return out
        return out

    def read_frame(self, timeout: float | None = None) -> dict | None:
        deadline = time.monotonic() + (self.timeout if timeout is None else timeout)
        frames = self._read_frames(deadline)
        if not frames:
            return None
        first, rest = frames[0], frames[1:]
        self.pending_events.extend(rest)
        return first

    def drain(self, duration: float = 0.05) -> list[dict]:
        """Read and return everything that arrives within `duration` seconds."""
        end = time.monotonic() + duration
        got = []
        while time.monotonic() < end:
            f = self.read_frame(timeout=max(0.0, end - time.monotonic()))
            if f is not None:
                got.append(f)
        got = self.pending_events + got
        self.pending_events = []
        return got

    def _wait_for(self, kinds: set[str], timeout: float) -> dict | None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            f = self.read_frame(timeout=deadline - time.monotonic())
            if f is None:
                return None
            if f["kind"] in kinds:
                return f
            self.pending_events.append(f)
        return None

    # ── high level commands ────────────────────────────────────────────
    def connect(self, timeout: float = 1.0) -> dict:
        """Handshake; returns model/firmware/serial info. Raises if no answer."""
        self.ser.reset_input_buffer()
        self._buf = b""
        self.ser.write(P.TERM)  # flush any half-received instruction on the display
        self.write(P.CONNECT_CMD)
        f = self._wait_for({"connect"}, timeout)
        if f is None:
            raise DeviceError(f"No Nextion answered `connect` on {self.port} @ {self.baud} baud. "
                              "Check wiring (TX↔RX), power, and baud (try `device detect`).")
        f.pop("kind", None)
        f["port"] = self.port
        f["baud"] = self.baud
        return f

    def send(self, cmd: str, expect_reply: bool = False, timeout: float | None = None) -> dict:
        """Send an instruction; collect whatever the display answers.

        Uses bkcmd=3 semantics if the project enabled it, otherwise only error
        codes (bkcmd=2, the default) come back. Raises ProtocolError on an
        error return code.
        """
        self.write(cmd)
        wait = self.timeout if timeout is None else timeout
        frames = self.drain(wait) if not expect_reply else []
        if expect_reply:
            f = self._wait_for({"string", "number", "page", "return"}, wait)
            if f is None:
                raise DeviceError(f"No reply to `{cmd}` within {wait}s")
            frames = [f] + self.drain(0.02)
        for f in frames:
            P.check_return(f)
        return {"command": cmd, "replies": frames}

    def get(self, expr: str, timeout: float | None = None):
        """``get t0.txt`` / ``get n0.val`` -> python str/int."""
        res = self.send(f"get {expr}", expect_reply=True, timeout=timeout)
        first = res["replies"][0]
        if first["kind"] not in ("string", "number"):
            raise P.ProtocolError(f"Unexpected reply to get {expr}: {first}")
        return first["value"]

    def set(self, target: str, value) -> dict:
        return self.send(P.assign(target, value))

    def current_page(self) -> int:
        res = self.send("sendme", expect_reply=True)
        f = res["replies"][0]
        if f["kind"] != "page":
            raise P.ProtocolError(f"Unexpected reply to sendme: {f}")
        return f["page"]

    def listen(self, seconds: float) -> Iterator[dict]:
        end = time.monotonic() + seconds
        while True:
            # frames that arrived in the same read as an earlier one queue up here
            while self.pending_events:
                yield self.pending_events.pop(0)
            if time.monotonic() >= end:
                break
            f = self.read_frame(timeout=min(0.2, max(0.0, end - time.monotonic())))
            if f is not None:
                yield f

    # ── firmware/TFT upload (protocol v1.2) ────────────────────────────
    def upload(self, tft_path: str, upload_baud: int | None = None,
               progress: Callable[[int, int], None] | None = None,
               chunk_size: int = 4096, ack_timeout: float = 5.0) -> dict:
        if not os.path.isfile(tft_path):
            raise DeviceError(f"TFT file not found: {tft_path}")
        size = os.path.getsize(tft_path)
        if size == 0:
            raise DeviceError(f"TFT file is empty: {tft_path}")
        upload_baud = upload_baud or self.baud
        info = self.connect()
        self.write(P.upload_command(size, upload_baud, resume=True))
        time.sleep(0.05)
        if upload_baud != self.baud:
            self.set_baud(upload_baud)
        if self._wait_byte({P.UPLOAD_ACK}, ack_timeout) is None:
            raise DeviceError("Display did not acknowledge upload start (no 0x05). "
                              "Is the baud supported by this model?")
        sent = 0
        skipped = 0
        started = time.monotonic()
        with open(tft_path, "rb") as f:
            while sent < size:
                f.seek(sent)
                chunk = f.read(chunk_size)
                self.ser.write(chunk)
                self.ser.flush()
                sent += len(chunk)
                ack = self._wait_byte({P.UPLOAD_ACK, P.UPLOAD_SKIP}, ack_timeout)
                if ack is None:
                    raise DeviceError(f"Upload stalled at {sent}/{size} bytes (no ack)")
                if ack == P.UPLOAD_SKIP:
                    offset = int.from_bytes(self._read_exact(4, ack_timeout), "little")
                    if offset > sent:
                        skipped += offset - sent
                        sent = offset
                if progress:
                    progress(min(sent, size), size)
        return {
            "file": os.path.abspath(tft_path),
            "size": size,
            "sent": size - skipped,
            "skipped": skipped,
            "upload_baud": upload_baud,
            "seconds": round(time.monotonic() - started, 2),
            "device": info,
        }

    def _read_exact(self, n: int, timeout: float) -> bytes:
        deadline = time.monotonic() + timeout
        out = self._buf[:n]
        self._buf = self._buf[n:]
        while len(out) < n and time.monotonic() < deadline:
            out += self.ser.read(n - len(out))
        if len(out) < n:
            raise DeviceError("Timed out reading upload offset")
        return out

    def _wait_byte(self, wanted: set[int], timeout: float) -> int | None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self._buf:
                b, self._buf = self._buf[0], self._buf[1:]
            else:
                c = self.ser.read(1)
                if not c:
                    continue
                b = c[0]
            if b in wanted:
                return b
        return None


def detect_baud(port: str, bauds: list[int] | None = None, timeout: float = 0.4) -> dict:
    """Try each baud rate until the display answers `connect`."""
    tried = []
    for baud in bauds or P.BAUD_RATES:
        tried.append(baud)
        try:
            with NextionDevice(port, baud, timeout=timeout) as dev:
                info = dev.connect(timeout=timeout + 30 * 10 / baud)
                info["tried"] = tried
                return info
        except DeviceError as exc:
            if "Cannot open serial port" in str(exc):
                raise
            continue
    raise DeviceError(f"No Nextion found on {port} (tried baud {', '.join(map(str, tried))})")
