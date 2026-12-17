"""Nextion serial instruction set: encoding commands and decoding device replies.

Pure functions only (no I/O) so everything here is unit-testable.
Reference: https://nextion.tech/instruction-set/ (Return Codes section).
"""

from __future__ import annotations

import struct

TERM = b"\xff\xff\xff"
CONNECT_CMD = "connect"
ENCODING = "iso-8859-1"

RETURN_CODES = {
    0x00: "invalid_instruction",
    0x01: "success",
    0x02: "invalid_component_id",
    0x03: "invalid_page_id",
    0x04: "invalid_picture_id",
    0x05: "invalid_font_id",
    0x06: "invalid_file_operation",
    0x09: "invalid_crc",
    0x11: "invalid_baud_rate",
    0x12: "invalid_waveform_id_or_channel",
    0x1A: "invalid_variable_name_or_attribute",
    0x1B: "invalid_variable_operation",
    0x1C: "assignment_failed",
    0x1D: "eeprom_operation_failed",
    0x1E: "invalid_quantity_of_parameters",
    0x1F: "io_operation_failed",
    0x20: "escape_character_invalid",
    0x23: "variable_name_too_long",
    0x24: "serial_buffer_overflow",
}

# Event frames: code -> (name, fixed payload length or None for variable length)
EVENT_FRAMES = {
    0x65: ("touch", 3),
    0x66: ("page", 1),
    0x67: ("touch_xy", 5),
    0x68: ("touch_xy_sleep", 5),
    0x70: ("string", None),
    0x71: ("number", 4),
    0x86: ("auto_sleep", 0),
    0x87: ("auto_wake", 0),
    0x88: ("ready", 0),
    0x89: ("sd_upgrade", 0),
    0xFD: ("transparent_done", 0),
    0xFE: ("transparent_ready", 0),
}

UPLOAD_ACK = 0x05
UPLOAD_SKIP = 0x08
BAUD_RATES = [9600, 115200, 19200, 38400, 57600, 230400, 250000, 256000, 512000, 921600, 4800, 2400]


class ProtocolError(RuntimeError):
    """Device answered with an error return code or a malformed frame."""


def encode(cmd: str, encoding: str = ENCODING) -> bytes:
    """Encode one instruction with its 0xFF 0xFF 0xFF terminator."""
    if "\xff" in cmd:
        raise ValueError("Instruction must not contain 0xFF")
    return cmd.encode(encoding) + TERM


def quote(text: str) -> str:
    """Quote a string literal for Nextion (``t0.txt="..."``)."""
    escaped = text.replace("\\", "\\\\").replace('"', '\\"').replace("\r\n", "\\r").replace("\n", "\\r")
    return f'"{escaped}"'


def assign(target: str, value) -> str:
    """Build an assignment. Ints stay numeric, everything else is quoted text."""
    if isinstance(value, bool):
        value = int(value)
    if isinstance(value, int):
        return f"{target}={value}"
    return f"{target}={quote(str(value))}"


def parse_value(raw: str):
    """CLI helper: '123' -> 123, '"abc"' -> 'abc', other -> 'other' (string)."""
    s = raw.strip()
    if len(s) >= 2 and s[0] == s[-1] == '"':
        return s[1:-1]
    try:
        return int(s, 0)
    except ValueError:
        return raw


def split_frames(buf: bytes) -> tuple[list[bytes], bytes]:
    """Split a byte stream into complete frames (terminator stripped).

    Fixed-length frames (0x71 number, 0x65 touch, ...) are cut by length, so
    payloads containing 0xFF (e.g. -1 as int32) are handled correctly.
    Returns (frames, leftover_bytes).
    """
    frames = []
    i = 0
    n = len(buf)
    while i < n:
        code = buf[i]
        spec = EVENT_FRAMES.get(code)
        if spec is not None and spec[1] is not None:
            end = i + 1 + spec[1]
            if end + 3 > n:
                break
            if buf[end:end + 3] != TERM:
                # Not a well-formed fixed frame: fall back to terminator scan.
                j = buf.find(TERM, i)
                if j < 0:
                    break
                frames.append(buf[i:j])
                i = j + 3
                continue
            frames.append(buf[i:end])
            i = end + 3
            continue
        j = buf.find(TERM, i)
        if j < 0:
            break
        frames.append(buf[i:j])
        i = j + 3
    return frames, buf[i:]


def decode_frame(frame: bytes, encoding: str = ENCODING) -> dict:
    """Turn one frame (without terminator) into a structured dict."""
    if not frame:
        return {"kind": "empty"}
    code = frame[0]
    payload = frame[1:]
    if frame.startswith(b"comok"):
        return {"kind": "connect", **parse_comok(frame.decode(encoding, errors="replace"))}
    if frame == b"\x00\x00\x00":
        return {"kind": "startup"}
    if code in EVENT_FRAMES:
        name, length = EVENT_FRAMES[code]
        if length is not None and len(payload) != length:
            return {"kind": "unknown", "hex": frame.hex()}
        if name == "touch":
            return {"kind": name, "page": payload[0], "component": payload[1],
                    "action": "press" if payload[2] else "release"}
        if name == "page":
            return {"kind": name, "page": payload[0]}
        if name in ("touch_xy", "touch_xy_sleep"):
            x, y = struct.unpack(">HH", payload[:4])
            return {"kind": name, "x": x, "y": y, "action": "press" if payload[4] else "release"}
        if name == "string":
            return {"kind": name, "value": payload.decode(encoding, errors="replace")}
        if name == "number":
            return {"kind": name, "value": struct.unpack("<i", payload)[0]}
        return {"kind": name}
    if len(frame) == 1 and code in RETURN_CODES:
        return {"kind": "return", "code": code, "status": RETURN_CODES[code],
                "ok": code == 0x01}
    return {"kind": "unknown", "hex": frame.hex()}


def parse_comok(text: str) -> dict:
    """Parse ``comok 1,30614-0,NX4827T043_011R,142,61488,D264B8204F0E1828,16777216``."""
    body = text[len("comok"):].strip()
    parts = body.split(",")
    keys = ["touch", "reserved", "model", "firmware", "mcu", "serial", "flash_size"]
    out = {k: (parts[i] if i < len(parts) else None) for i, k in enumerate(keys)}
    out["raw"] = text
    out["touch"] = out["touch"] == "1" if out["touch"] is not None else None
    for k in ("firmware", "mcu", "flash_size"):
        if out[k] is not None and out[k].isdigit():
            out[k] = int(out[k])
    return out


def upload_command(file_size: int, baud: int, resume: bool = True) -> str:
    """``whmi-wris`` (v1.2, supports skip/resume) or ``whmi-wri`` (v1.0)."""
    if file_size <= 0:
        raise ValueError("TFT file is empty")
    return f"whmi-{'wris' if resume else 'wri'} {file_size},{baud},1"


def check_return(frame: dict) -> None:
    """Raise ProtocolError if a decoded frame is an error return code."""
    if frame.get("kind") == "return" and not frame.get("ok"):
        raise ProtocolError(f"Device returned 0x{frame['code']:02x} ({frame['status']})")
