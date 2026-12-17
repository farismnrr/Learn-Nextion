"""Integrity checksums Nextion Editor 1.68 verifies when loading an .HMI.

Algorithms from newmatik/nextion-hmi-writer, section-checksum.md (MIT License,
Copyright (c) 2026 Newmatik GmbH), verified here against editor-authored files.

All use the CRC-32/MPEG-2 polynomial with initial state 0xFFFFFFFF, but the
editor's byte kernel runs four table rounds per input byte.
"""

from __future__ import annotations

import struct

POLY = 0x04C11DB7


def _entry(v: int) -> int:
    for _ in range(8):
        v = ((v << 1) & 0xFFFFFFFF) ^ (POLY if v & 0x80000000 else 0)
    return v


TABLE = tuple(_entry(i << 24) for i in range(256))


def update(state: int, data: bytes) -> int:
    for value in data:
        state ^= value
        for _ in range(4):
            state = ((state << 8) & 0xFFFFFFFF) ^ TABLE[state >> 24]
    return state


def update_words(state: int, data: bytes) -> int:
    if len(data) % 4:
        raise ValueError("word input must be 4-byte aligned")
    for (value,) in struct.iter_unpack("<I", data):
        state ^= value
        for _ in range(4):
            state = ((state << 8) & 0xFFFFFFFF) ^ TABLE[state >> 24]
    return state


def page_checksum(page: bytes) -> int:
    """Checksum stored at offset 0 of an N.pa section."""
    (count,) = struct.unpack_from("<I", page, 12)
    state = update(0xFFFFFFFF, page[4:])
    state = update(state, struct.pack("<I", len(page)))
    state = update(state, struct.pack("<I", count))
    return update(state, b"\x00\x4f")


def main_checksum(main: bytes) -> int:
    """Checksum stored at offset 0 of the main.HMI manifest."""
    state = update(0xFFFFFFFF, main[4:])
    state = update(state, main[16:20])
    state = update(state, main[4:8])
    state = update(state, main[10:11])
    return update(state, main[14:15])


def directory_checksum(directory: bytes) -> int:
    """Checksum written after `u32 count + count*28 records` (both copies)."""
    return update_words(0xFFFFFFFF, directory + b"ADEC")
