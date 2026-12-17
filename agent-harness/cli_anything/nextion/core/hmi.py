"""Read-only parser for Nextion Editor project files (.HMI).

The .HMI format is undocumented. Layout (little-endian), as reverse-engineered
by the community (see Nextion2Text by Max Zuidberg) and verified against
Nextion Editor 1.68 files:

    u32 entry_count
    entry_count x { char name[16]; u32 start; u32 size; u8 deleted; u8 pad[3] }

Entries: ``main.HMI`` (project header; model CRC at +16), ``Program.s``
(power-on script), ``<n>.pa`` (pages), ``<n>.i`` / ``<n>.is`` (images).

Page entry:
    header  { u32 crc; u32 size; u32 header_size(=56); u32 n_obj; u32 password;
              u8 locked; u8 ?; u8 version; u8 ?; char name[16]; u8 reserved[16] }
    n_obj x { u32 offset; u32 size; u32 ? }    # offset relative to header end
    objects: sequence of { u32 len; u8 data[len] }, grouped as
             "<group>-<count>" followed by <count> items.
             group "att": items are char name[16] + value bytes
             group "codes*": items are lines of event code

This module never writes .HMI files: page headers carry a CRC whose algorithm
is not known, so the real Nextion Editor stays the only writer/compiler.
"""

from __future__ import annotations

import os
import struct
from dataclasses import dataclass, field

ENCODING = "cp1252"

ENTRY_FMT = "<16sII?3x"
ENTRY_SIZE = struct.calcsize(ENTRY_FMT)  # 28
PAGE_HDR_FMT = "<IIIII?bbb16s16s"
PAGE_HDR_SIZE = struct.calcsize(PAGE_HDR_FMT)  # 56
OBJ_HDR_FMT = "<III"
OBJ_HDR_SIZE = struct.calcsize(OBJ_HDR_FMT)  # 12

COMPONENT_TYPES = {
    121: "Page", 52: "Variable", 54: "Number", 59: "XFloat", 116: "Text",
    55: "Scrolling Text", 112: "Picture", 113: "Crop Picture", 58: "QR Code",
    106: "Progress Bar", 122: "Gauge", 0: "Waveform", 1: "Slider",
    98: "Button", 53: "Dual-state Button", 56: "Checkbox", 57: "Radio",
    67: "Switch", 61: "Combo Box", 68: "Text Select", 62: "SLText",
    4: "Audio", 60: "External Picture", 2: "Gmov", 3: "Video",
    66: "Data Record", 63: "File Stream", 65: "File Browser",
    109: "Hotspot", 51: "Timer", 5: "TouchCap",
}

EVENTS = {
    "codesload": "preinit",
    "codesloadend": "postinit",
    "codesdown": "press",
    "codesup": "release",
    "codesunload": "exit",
    "codestimer": "timer",
    "codesplayend": "play_end",
}

# Attributes stored as text. Everything else of <= 4 bytes is an integer.
STRING_ATTRS = {"objname", "txt", "path", "dir", "filter"}

MODELS = {
    0xf59677a7: ("NX3224T024_011", 'Nextion 2.4" Basic 320x240'),
    0x1443383b: ("NX3224T028_011", 'Nextion 2.8" Basic 320x240'),
    0x6d494da9: ("NX4024T032_011", 'Nextion 3.2" Basic 400x240'),
    0xb23bc018: ("NX4832T035_011", 'Nextion 3.5" Basic 480x320'),
    0xca296eb1: ("NX4827T043_011", 'Nextion 4.3" Basic 480x272'),
    0x87ad3ae3: ("NX8048T050_011", 'Nextion 5.0" Basic 800x480'),
    0x081fbdcc: ("NX8048T070_011", 'Nextion 7.0" Basic 800x480'),
    0x5b49c1bc: ("NX3224F024_011", 'Nextion 2.4" Discovery 240x320'),
    0xba9c8e20: ("NX3224F028_011", 'Nextion 2.8" Discovery 240x320'),
    0x1ce47603: ("NX4832F035_011", 'Nextion 3.5" Discovery 320x480'),
    0x5c7e9301: ("NX3224K024_011", 'Nextion 2.4" Enhanced 320x240'),
    0xbdabdc9d: ("NX3224K028_011", 'Nextion 2.8" Enhanced 320x240'),
    0xc4a1a90f: ("NX4024K032_011", 'Nextion 3.2" Enhanced 400x240'),
    0x1bd324be: ("NX4832K035_011", 'Nextion 3.5" Enhanced 480x320'),
    0x63c18a17: ("NX4827K043_011", 'Nextion 4.3" Enhanced 480x272'),
    0x2e45de45: ("NX8048K050_011", 'Nextion 5.0" Enhanced 800x480'),
    0xa1f7596a: ("NX8048K070_011", 'Nextion 7.0" Enhanced 800x480'),
    0x181169da: ("NX4827P043_011", 'Nextion 4.3" Intelligent 480x272'),
    0x55953d88: ("NX8048P050_011", 'Nextion 5.0" Intelligent 800x480'),
    0xda27baa7: ("NX8048P070_011", 'Nextion 7.0" Intelligent 800x480'),
    0xc43473c2: ("NX1060P070_011", 'Nextion 7.0" Intelligent 1024x600'),
    0x4fc44fa0: ("NX1060P101_011", 'Nextion 10.1" Intelligent 1024x600'),
    0x9aa696a7: ("TJC3224T022_011", 'TJC 2.2" Basic 320x240'),
    0xea4c3169: ("TJC3224T024_011", 'TJC 2.4" Basic 320x240'),
    0x0b997ef5: ("TJC3224T028_011", 'TJC 2.8" Basic 320x240'),
    0x72930b67: ("TJC4024T032_011", 'TJC 3.2" Basic 400x240'),
    0xade186d6: ("TJC4832T035_011", 'TJC 3.5" Basic 480x320'),
    0xd5f3287f: ("TJC4827T043_011", 'TJC 4.3" Basic 480x272'),
    0x98777c2d: ("TJC8048T050_011", 'TJC 5.0" Basic 800x480'),
    0x17c5fb02: ("TJC8048T070_011", 'TJC 7.0" Basic 800x480'),
    0x334e7201: ("TJC3224K022_011", 'TJC 2.2" Enhanced 320x240'),
    0x43a4d5cf: ("TJC3224K024_011", 'TJC 2.4" Enhanced 320x240'),
    0xa2719a53: ("TJC3224K028_011", 'TJC 2.8" Enhanced 320x240'),
    0xdb7befc1: ("TJC4024K032_011", 'TJC 3.2" Enhanced 400x240'),
    0x04096270: ("TJC4832K035_011", 'TJC 3.5" Enhanced 480x320'),
    0x7c1bccd9: ("TJC4827K043_011", 'TJC 4.3" Enhanced 480x272'),
    0x319f988b: ("TJC8048K050_011", 'TJC 5.0" Enhanced 800x480'),
    0xbe2d1fa4: ("TJC8048K070_011", 'TJC 7.0" Enhanced 800x480'),
}


class HMIError(ValueError):
    """Raised when a file is not a readable .HMI project."""


@dataclass
class Entry:
    name: str
    start: int
    size: int
    deleted: bool


@dataclass
class Component:
    attributes: dict
    events: dict = field(default_factory=dict)

    @property
    def name(self) -> str:
        return str(self.attributes.get("objname", ""))

    @property
    def id(self) -> int:
        return int(self.attributes.get("id", -1))

    @property
    def type_code(self) -> int:
        return int(self.attributes.get("type", -1))

    @property
    def type_name(self) -> str:
        t = self.type_code
        name = COMPONENT_TYPES.get(t, f"Unknown({t})")
        if t == 52:
            name = "Variable (string)" if self.attributes.get("sta") == 1 else "Variable (int32)"
        return name

    def summary(self) -> dict:
        a = self.attributes
        out = {"id": self.id, "name": self.name, "type": self.type_name}
        for key in ("x", "y", "w", "h", "vscope", "txt", "val", "pic", "font", "tim", "en"):
            if key in a:
                out[key] = a[key]
        out["events"] = sorted(self.events)
        return out

    def to_dict(self) -> dict:
        return {
            "id": self.id,
            "name": self.name,
            "type": self.type_name,
            "type_code": self.type_code,
            "attributes": {k: _jsonable(v) for k, v in self.attributes.items()},
            "events": dict(self.events),
        }


@dataclass
class Page:
    index: int
    entry: str
    name: str
    locked: bool
    version: int
    components: list[Component]

    def component(self, ref: str) -> Component:
        for c in self.components:
            if c.name == ref or str(c.id) == str(ref):
                return c
        raise HMIError(f"Component '{ref}' not found on page '{self.name}'. "
                       f"Known: {', '.join(c.name for c in self.components)}")

    def summary(self) -> dict:
        return {
            "index": self.index,
            "name": self.name,
            "components": len(self.components) - 1,  # page object itself excluded
            "locked": self.locked,
        }


@dataclass
class HMIProject:
    path: str
    size: int
    entries: list[Entry]
    model_crc: int | None
    program_s: str
    pages: list[Page]

    @property
    def model(self) -> str:
        return MODELS.get(self.model_crc, ("unknown", "unknown"))[0]

    @property
    def model_desc(self) -> str:
        if self.model_crc is None:
            return "unknown"
        return MODELS.get(self.model_crc, (None, f"unknown model 0x{self.model_crc:08x}"))[1]

    def page(self, ref: str) -> Page:
        for p in self.pages:
            if p.name == ref or str(p.index) == str(ref):
                return p
        raise HMIError(f"Page '{ref}' not found. Known: {', '.join(p.name for p in self.pages)}")

    def info(self) -> dict:
        kinds: dict[str, int] = {}
        for e in self.entries:
            ext = e.name.rsplit(".", 1)[-1] if "." in e.name else e.name
            kinds[ext] = kinds.get(ext, 0) + 1
        return {
            "path": self.path,
            "file_size": self.size,
            "model": self.model,
            "model_desc": self.model_desc,
            "model_crc": f"0x{self.model_crc:08x}" if self.model_crc is not None else None,
            "pages": len(self.pages),
            "components": sum(len(p.components) - 1 for p in self.pages),
            "images": kinds.get("i", 0),
            "entries": kinds,
            "program_s_lines": len(self.program_s.splitlines()),
        }


def _jsonable(v):
    if isinstance(v, bytes):
        return v.hex()
    return v


def _decode_text(b: bytes) -> str:
    return b.rstrip(b"\x00").decode(ENCODING, errors="replace")


def _split_props(raw: bytes) -> list[bytes]:
    props, i = [], 0
    while i + 4 <= len(raw):
        (n,) = struct.unpack_from("<I", raw, i)
        i += 4
        if i + n > len(raw):
            raise HMIError(f"Truncated property at offset {i - 4} (len {n})")
        props.append(raw[i:i + n])
        i += n
    while props and not props[-1]:
        props.pop()
    return props


def parse_component(raw: bytes) -> Component:
    props = _split_props(raw)
    groups: dict[str, list[bytes]] = {}
    i = 0
    while i < len(props):
        head = props[i]
        try:
            name, count = head.rsplit(b"-", 1)
            count = int(count)
        except ValueError as exc:
            raise HMIError(f"Bad property group header {head[:24]!r}") from exc
        groups[name.decode("ascii", errors="replace")] = props[i + 1:i + 1 + count]
        i += 1 + count

    attrs: dict = {}
    for item in groups.get("att", []):
        key = item[:16].rstrip(b"\x00").decode("ascii", errors="replace")
        val = item[16:]
        if key in STRING_ATTRS or len(val) > 4:
            attrs[key] = _decode_text(val)
        else:
            attrs[key] = int.from_bytes(val, "little", signed=False) if val else 0
    events = {}
    for gname, lines in groups.items():
        if gname.startswith("codes"):
            code = "\n".join(_decode_text(l) for l in lines)
            if code.strip():
                events[EVENTS.get(gname, gname)] = code
    return Component(attributes=attrs, events=events)


def load(path: str) -> HMIProject:
    """Parse a .HMI file. Raises HMIError on anything that does not look like one."""
    if not os.path.isfile(path):
        raise HMIError(f"HMI file not found: {path}")
    with open(path, "rb") as f:
        raw = f.read()
    if len(raw) < 4 + ENTRY_SIZE:
        raise HMIError(f"File too small to be an HMI project: {path}")
    (count,) = struct.unpack_from("<I", raw, 0)
    if count == 0 or 4 + count * ENTRY_SIZE > len(raw):
        raise HMIError(f"Not an HMI project (bad entry count {count}): {path}")

    entries = []
    for n in range(count):
        name, start, size, deleted = struct.unpack_from(ENTRY_FMT, raw, 4 + n * ENTRY_SIZE)
        e = Entry(_decode_text(name), start, size, bool(deleted))
        if not e.deleted:
            if e.start + e.size > len(raw):
                raise HMIError(f"Entry {e.name} points past end of file")
            entries.append(e)
    names = {e.name for e in entries}
    if "main.HMI" not in names:
        raise HMIError(f"Not an HMI project (no main.HMI entry): {path}")

    model_crc = None
    program_s = ""
    pages: list[Page] = []
    for e in entries:
        if e.name == "main.HMI":
            (model_crc,) = struct.unpack_from("<I", raw, e.start + 16)
        elif e.name == "Program.s":
            program_s = _decode_text(raw[e.start:e.start + e.size])
        elif e.name.endswith(".pa"):
            pages.append(_parse_page(raw, e))
    pages.sort(key=lambda p: p.index)
    return HMIProject(path=os.path.abspath(path), size=len(raw), entries=entries,
                      model_crc=model_crc, program_s=program_s, pages=pages)


def _parse_page(raw: bytes, e: Entry) -> Page:
    hdr = struct.unpack_from(PAGE_HDR_FMT, raw, e.start)
    _crc, _size, hdr_size, n_obj, _pw, locked, _a, version, _b, name, _r = hdr
    if hdr_size != PAGE_HDR_SIZE:
        raise HMIError(f"Page {e.name}: unexpected header size {hdr_size}")
    body = e.start + PAGE_HDR_SIZE
    comps = []
    for k in range(n_obj):
        off, size, _ = struct.unpack_from(OBJ_HDR_FMT, raw, body + k * OBJ_HDR_SIZE)
        start = body + off
        comps.append(parse_component(raw[start:start + size]))
    comps.sort(key=lambda c: c.id)
    try:
        index = int(e.name.split(".")[0])
    except ValueError:
        index = len(comps)
    return Page(index=index, entry=e.name, name=_decode_text(name),
                locked=bool(locked), version=version, components=comps)


def all_code(project: HMIProject) -> list[dict]:
    """Every non-empty code block: Program.s plus each component event."""
    out = []
    if project.program_s.strip():
        out.append({"page": None, "component": "Program.s", "event": "program", "code": project.program_s})
    for p in project.pages:
        for c in p.components:
            for ev, code in c.events.items():
                out.append({"page": p.name, "component": c.name, "event": ev, "code": code})
    return out


def search_code(project: HMIProject, needle: str, ignore_case: bool = True) -> list[dict]:
    hits = []
    n = needle.lower() if ignore_case else needle
    for block in all_code(project):
        for lineno, line in enumerate(block["code"].splitlines(), 1):
            hay = line.lower() if ignore_case else line
            if n in hay:
                hits.append({"page": block["page"], "component": block["component"],
                             "event": block["event"], "line": lineno, "text": line})
    return hits


def export_text(project: HMIProject) -> str:
    """Human/diff-friendly text dump of the whole project (like Nextion2Text)."""
    info = project.info()
    lines = [f"// {os.path.basename(project.path)} — {info['model_desc']}",
             f"// pages: {info['pages']}  components: {info['components']}  images: {info['images']}",
             "", "Program.s", "-" * 9]
    lines += project.program_s.rstrip().splitlines() or ["(empty)"]
    for p in project.pages:
        lines += ["", f"Page {p.index}: {p.name}", "=" * (len(p.name) + 8)]
        for c in p.components:
            a = c.attributes
            geo = ""
            if all(k in a for k in ("x", "y", "w", "h")):
                geo = f" @({a['x']},{a['y']}) {a['w']}x{a['h']}"
            lines.append(f"[{c.id}] {c.type_name} {c.name}{geo}")
            for key in ("txt", "val", "tim", "en", "vscope", "pic"):
                if key in a and c.type_code != 121:
                    lines.append(f"    {key} = {a[key]!r}")
            for ev, code in c.events.items():
                lines.append(f"    on {ev}:")
                lines += [f"        {l}" for l in code.splitlines()]
    return "\n".join(lines) + "\n"
