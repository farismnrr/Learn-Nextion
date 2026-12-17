"""Write synthetic .HMI files in Nextion Editor's on-disk layout (tests only).

Page CRCs are written as 0: the harness parser does not verify them, and the
real editor is never asked to open these files.
"""

from __future__ import annotations

import struct

NX4827T043 = 0xca296eb1


def _prop(b: bytes) -> bytes:
    return struct.pack("<I", len(b)) + b


def _int_bytes(v: int) -> bytes:
    if 0 <= v < 0x100:
        return bytes([v])
    if 0 <= v < 0x10000:
        return struct.pack("<H", v)
    return struct.pack("<i", v)


def component(attrs: dict, events: dict | None = None) -> bytes:
    items = []
    for k, v in attrs.items():
        name = k.encode("ascii").ljust(16, b"\x00")
        val = v.encode("cp1252") if isinstance(v, str) else _int_bytes(int(v))
        items.append(name + val)
    out = _prop(f"att-{len(items)}".encode()) + b"".join(_prop(i) for i in items)
    for group, code in (events or {}).items():
        lines = code.split("\n")
        out += _prop(f"{group}-{len(lines)}".encode()) + b"".join(_prop(l.encode("cp1252")) for l in lines)
    return out + _prop(b"")


def page(name: str, comps: list[bytes], locked: bool = False) -> bytes:
    table = b""
    body = b""
    base = len(comps) * 12
    for c in comps:
        table += struct.pack("<III", base + len(body), len(c), 0)
        body += c
    data = table + body
    hdr = struct.pack("<IIIII?bbb16s16s", 0, 56 + len(data), 56, len(comps), 0, locked, 0, 33, 0,
                      name.encode().ljust(16, b"\x00"), b"\x00" * 16)
    return hdr + data


def build(path: str, pages: list[tuple[str, list[bytes]]], program: str, model_crc: int = NX4827T043,
          deleted_entry: bool = False) -> str:
    blobs: list[tuple[str, bytes, bool]] = [("Program.s", program.encode("cp1252"), False)]
    for i, (name, comps) in enumerate(pages):
        blobs.append((f"{i}.pa", page(name, comps), False))
    if deleted_entry:
        blobs.append(("99.pa", b"\x00" * 8, True))
    main = b"\x00" * 16 + struct.pack("<I", model_crc) + b"\x00" * 92
    blobs.append(("main.HMI", main, False))
    header_len = 4 + 28 * len(blobs)
    offset = header_len
    table = struct.pack("<I", len(blobs))
    data = b""
    for name, blob, deleted in blobs:
        table += struct.pack("<16sII?3x", name.encode().ljust(16, b"\x00"), offset, len(blob), deleted)
        data += blob
        offset += len(blob)
    with open(path, "wb") as f:
        f.write(table + data)
    return path


def sample_project(path: str) -> str:
    """Two pages, typical components and event code."""
    p0 = [
        component({"type": 121, "id": 0, "objname": "page0", "x": 0, "y": 0, "w": 480, "h": 272},
                  {"codesloadend": "t0.txt=\"ready\"\nprinth 65 00"}),
        component({"type": 116, "id": 1, "objname": "t0", "vscope": 0, "x": 10, "y": 20, "w": 200, "h": 40,
                   "txt": "Temperature"}),
        component({"type": 98, "id": 2, "objname": "b0", "x": 10, "y": 80, "w": 100, "h": 50, "txt": "Next"},
                  {"codesup": "page page1"}),
        component({"type": 54, "id": 3, "objname": "n0", "x": 220, "y": 20, "w": 80, "h": 40, "val": 25}),
    ]
    p1 = [
        component({"type": 121, "id": 0, "objname": "page1", "x": 0, "y": 0, "w": 480, "h": 272}),
        component({"type": 52, "id": 1, "objname": "va0", "sta": 1, "txt": "secret"}),
        component({"type": 51, "id": 2, "objname": "tm0", "tim": 500, "en": 1},
                  {"codestimer": "n1.val++\nif(n1.val>100)\n{\n  n1.val=0\n}"}),
        component({"type": 54, "id": 3, "objname": "n1", "x": 5, "y": 5, "w": 60, "h": 30, "val": 0}),
    ]
    program = "int sys0=0,sys1=0,sys2=0\nbaud=115200\ndim=80\nprinth 00 00 00 ff ff ff 88 ff ff ff\npage 0"
    return build(path, [("page0", p0), ("page1", p1)], program, deleted_entry=True)
