"""A Nextion display emulator on a pseudo-terminal, for tests.

Exposes ``.port`` (e.g. /dev/pts/5) that pyserial — and the installed CLI in a
subprocess — can open like a real USB-serial adapter. It implements the parts
of the instruction set the harness uses, with real return codes.
"""

from __future__ import annotations

import os
import re
import select
import struct
import termios
import threading
import tty

TERM = b"\xff\xff\xff"
COMOK = b"comok 1,30614-0,NX4827T043_011R,142,61488,D264B8204F0E1828,16777216"

_SPEEDS = {getattr(termios, f"B{b}"): b for b in (2400, 4800, 9600, 19200, 38400, 57600, 115200, 230400)
           if hasattr(termios, f"B{b}")}


class FakeNextion:
    def __init__(self, baud: int | None = None, skip_to: int | None = None):
        self.master, self.slave = os.openpty()
        tty.setraw(self.slave)
        self.port = os.ttyname(self.slave)
        self.baud = baud  # if set, only answer when the host uses this speed
        self.skip_to = skip_to
        self.pages = {"page0": 0, "page1": 1, "main": 2}
        self.page = 0
        self.bkcmd = 2
        self.attrs: dict = {"t0.txt": "hello", "n0.val": 5, "dim": 100, "sleep": 0}
        self.commands: list[str] = []
        self.upload: dict | None = None
        self.uploaded = bytearray()
        self._buf = b""
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)

    # ── control ──
    def start(self):
        self._thread.start()
        return self

    def stop(self):
        self._stop.set()
        self._thread.join(timeout=2)
        for fd in (self.master, self.slave):
            try:
                os.close(fd)
            except OSError:
                pass

    def __enter__(self):
        return self.start()

    def __exit__(self, *exc):
        self.stop()

    def emit(self, data: bytes):
        os.write(self.master, data)

    def touch(self, page: int, comp: int, press: bool = True):
        self.emit(bytes([0x65, page, comp, 1 if press else 0]) + TERM)

    # ── internals ──
    def _host_baud(self) -> int | None:
        try:
            attrs = termios.tcgetattr(self.slave)
        except termios.error:
            return None
        return _SPEEDS.get(attrs[5])

    def _run(self):
        while not self._stop.is_set():
            r, _, _ = select.select([self.master], [], [], 0.05)
            if not r:
                continue
            try:
                data = os.read(self.master, 65536)
            except OSError:
                return
            if self.upload is not None:
                self._on_upload_data(data)
                continue
            self._buf += data
            while TERM in self._buf:
                raw, self._buf = self._buf.split(TERM, 1)
                if self.baud is not None and self._host_baud() != self.baud:
                    continue  # wrong speed: a real display would see garbage
                self._handle(raw.decode("iso-8859-1"))
                if self.upload is not None:
                    leftover, self._buf = self._buf, b""
                    if leftover:
                        self._on_upload_data(leftover)
                    break

    def _reply(self, code: int):
        self.emit(bytes([code]) + TERM)

    def _ok(self):
        if self.bkcmd in (1, 3):
            self._reply(0x01)

    def _err(self, code: int):
        if self.bkcmd in (2, 3):
            self._reply(code)

    def _handle(self, cmd: str):
        if not cmd:
            return
        self.commands.append(cmd)
        if cmd == "connect":
            self.emit(COMOK + TERM)
            return
        if cmd == "sendme":
            self.emit(bytes([0x66, self.page]) + TERM)
            return
        if cmd == "rest":
            self.page = 0
            self.emit(b"\x00\x00\x00" + TERM + b"\x88" + TERM)
            return
        if cmd.startswith("whmi-wri"):
            m = re.match(r"whmi-wris? (\d+),(\d+),", cmd)
            self.upload = {"size": int(m.group(1)), "baud": int(m.group(2)), "chunk_end": 4096,
                           "first": True, "pos": 0}
            self.uploaded = bytearray()
            self._reply_raw(b"\x05")
            return
        if cmd.startswith("get "):
            key = self._key(cmd[4:].strip())
            if key not in self.attrs:
                self._err(0x1A)
                return
            v = self.attrs[key]
            if isinstance(v, int):
                self.emit(b"\x71" + struct.pack("<i", v) + TERM)
            else:
                self.emit(b"\x70" + v.encode("iso-8859-1") + TERM)
            return
        if cmd.startswith("page "):
            ref = cmd[5:].strip()
            idx = self.pages.get(ref, int(ref) if ref.isdigit() else None)
            if idx is None or idx not in self.pages.values():
                self._err(0x03)
                return
            self.page = idx
            self._ok()
            return
        m = re.match(r"^([A-Za-z_][\w.]*)=(.*)$", cmd, re.S)
        if m:
            target, value = m.group(1), m.group(2)
            if target == "bkcmd":
                self.bkcmd = int(value)
                return
            key = self._key(target)
            if key in ("dims",):
                key = "dim"
            if key not in self.attrs:
                self._err(0x1A)
                return
            if value.startswith('"') and value.endswith('"'):
                text = value[1:-1].replace('\\"', '"').replace("\\r", "\n").replace("\\\\", "\\")
                if not isinstance(self.attrs[key], str):
                    self._err(0x1B)
                    return
                self.attrs[key] = text
            else:
                try:
                    self.attrs[key] = int(value)
                except ValueError:
                    self._err(0x1B)
                    return
            self._ok()
            return
        self._err(0x00)

    def _key(self, expr: str) -> str:
        # page-qualified names (page1.t0.txt) resolve to the same component here
        parts = expr.split(".")
        if len(parts) == 3:
            parts = parts[1:]
        return ".".join(parts)

    def _reply_raw(self, b: bytes):
        self.emit(b)

    def _on_upload_data(self, data: bytes):
        u = self.upload
        self.uploaded += data
        u["pos"] += len(data)
        size = u["size"]
        while u["pos"] >= u["chunk_end"] or (u["pos"] >= size and u["chunk_end"] > size - 1):
            if u["first"] and self.skip_to:
                u["first"] = False
                self._reply_raw(b"\x08" + struct.pack("<I", self.skip_to))
                u["pos"] = self.skip_to
                u["chunk_end"] = self.skip_to + 4096
            else:
                u["first"] = False
                self._reply_raw(b"\x05")
                u["chunk_end"] += 4096
            if u["pos"] >= size:
                self.upload = None
                break
