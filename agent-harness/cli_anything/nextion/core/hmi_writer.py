"""Write Nextion Editor projects (.HMI) from Python: pages, components, fonts.

Produces the on-disk layout of Nextion Editor 1.68 (file format 0x21): entry
table, main.HMI (resource list), Program.s, N.zi fonts and N.pa pages. Attribute
sets and value widths per component type are copied from editor-made files.

All integrity checks the editor applies on load are reproduced: page and
main.HMI checksums, the entry-table checksum, its mirror at 0x80000 and the
fixed markers (see checksum.py).
"""

from __future__ import annotations

import struct
from . import checksum
from . import hmi as hmi_mod

EDITOR_VERSION = b"\x01\x44\x21\x00"  # 1.68, file format 0x21
TABLE_RESERVED = 0x700000  # data region starts here, like files saved by 1.68
TABLE_MIRROR = 0x80000  # byte-identical copy of the entry table + checksum
MARKERS = ((0x380000, b"\xff\xff\xff\xff"), (0x6FFFF8, b"ver21234"))

# Series-specific bytes, read from editor-made projects: the last byte of the
# editor version, the 4 bytes after the page name, and two config values in
# main.HMI. Intelligent (P) values come from an NX8048P050_011 project.
BASIC_PROFILE = {"series": 0, "page_tail": b"\x01\x44\x02\x03", "cfg32": 2, "cfg61": 3}
INTELLIGENT_PROFILE = {"series": 3, "page_tail": b"\x01\x44\x01\x00", "cfg32": 1, "cfg61": 2}

# (name, byte width) — "s" = text. Order matters: it is the editor's order.
_COMMON = [("type", 1), ("id", 1), ("objname", "s"), ("vscope", 1), ("drag", 1), ("sendkey", 1),
           ("aph", 1), ("movex", 2), ("movey", 2), ("x", 2), ("y", 2), ("w", 2), ("h", 2),
           ("endx", 2), ("endy", 2), ("effect", 1), ("first", 1), ("time", 2), ("lockobj", 1),
           ("groupid0", 4), ("groupid1", 4)]
_TEXTISH = [("sta", 1), ("style", 1), ("key", 1), ("borderc", 2), ("borderw", 1), ("font", 1),
            ("bco", 2), ("picc", 2), ("pic", 2), ("pco", 2), ("xcen", 1), ("ycen", 1)]

TEMPLATES = {
    "page": (121, _COMMON + [("up", 1), ("down", 1), ("left", 1), ("right", 1), ("sta", 1),
                             ("bco", 2), ("pic", 2)],
             ["codesload", "codesloadend", "codesdown", "codesup", "codesunload"]),
    "text": (116, _COMMON + _TEXTISH + [("pw", 1), ("txt", "s"), ("txt_maxl", 2), ("isbr", 1),
                                        ("spax", 1), ("spay", 1)],
             ["codesdown", "codesup"]),
    "number": (54, _COMMON + _TEXTISH + [("val", 4), ("lenth", 1), ("format", 1), ("isbr", 1),
                                         ("spax", 1), ("spay", 1)],
               ["codesdown", "codesup"]),
    "button": (98, _COMMON + [("sta", 1), ("style", 1), ("borderc", 2), ("borderw", 1), ("font", 1),
                              ("pic", 2), ("picc", 2), ("bco", 2), ("pic2", 2), ("picc2", 2),
                              ("bco2", 2), ("pco", 2), ("pco2", 2), ("xcen", 1), ("ycen", 1),
                              ("val", 1), ("txt", "s"), ("txt_maxl", 2), ("isbr", 1), ("spax", 1),
                              ("spay", 1)],
               ["codesdown", "codesup"]),
    "variable": (52, [("type", 1), ("id", 1), ("objname", "s"), ("vscope", 1), ("lockobj", 1),
                      ("groupid0", 4), ("groupid1", 4), ("sta", 1), ("txt", "s"), ("txt_maxl", 2),
                      ("val", 4)], []),
    "timer": (51, [("type", 1), ("id", 1), ("objname", "s"), ("vscope", 1), ("lockobj", 1),
                   ("groupid0", 4), ("groupid1", 4), ("tim", 2), ("en", 1)],
              ["codestimer"]),
    "picture": (112, _COMMON + [("pic", 2)], ["codesdown", "codesup"]),
    "progress": (106, _COMMON + [("sta", 1), ("dez", 1), ("val", 1), ("dis", 1), ("bco", 2),
                                 ("bpic", 2), ("pco", 2), ("ppic", 2)],
                 ["codesdown", "codesup"]),
}

DEFAULTS = {
    "vscope": 0, "drag": 0, "sendkey": 0, "aph": 127, "movex": 0, "movey": 0, "effect": 0,
    "first": 0, "time": 300, "lockobj": 0, "groupid0": 0, "groupid1": 0,
    "up": 255, "down": 255, "left": 255, "right": 255,
    "sta": 1, "style": 0, "key": 255, "borderc": 0, "borderw": 0, "font": 0,
    "bco": 0, "picc": 65535, "pic": 65535, "pic2": 65535, "picc2": 65535, "pco": 65535,
    "bco2": 0, "pco2": 65535, "xcen": 1, "ycen": 1, "pw": 0, "txt": "", "isbr": 0,
    "spax": 0, "spay": 0, "val": 0, "lenth": 0, "format": 0, "tim": 400, "en": 0,
    "dez": 0, "dis": 100, "bpic": 65535, "ppic": 65535,
}

EVENT_ALIASES = {"preinit": "codesload", "postinit": "codesloadend", "press": "codesdown",
                 "release": "codesup", "exit": "codesunload", "timer": "codestimer"}


def rgb565(hex_color: str) -> int:
    """'#1A1F27' -> RGB565 int used by bco/pco attributes."""
    h = hex_color.lstrip("#")
    r, g, b = int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def _prop(b: bytes) -> bytes:
    return struct.pack("<I", len(b)) + b


class Component:
    def __init__(self, kind: str, name: str, cid: int, attrs: dict, events: dict):
        if kind not in TEMPLATES:
            raise ValueError(f"Unsupported component kind '{kind}'. Known: {', '.join(TEMPLATES)}")
        if not name.isidentifier() or len(name) > 14:
            raise ValueError(f"Bad object name '{name}' (identifier, max 14 chars)")
        self.kind, self.name, self.id = kind, name, cid
        self.attrs = dict(attrs)
        self.events = {EVENT_ALIASES.get(k, k): v for k, v in events.items()}
        unknown = set(self.events) - set(TEMPLATES[kind][2])
        if unknown:
            raise ValueError(f"{name}: events {unknown} not valid for {kind}")
        if "x" in dict(TEMPLATES[kind][1]):
            missing = [k for k in ("x", "y", "w", "h") if k not in self.attrs]
            if missing:
                raise ValueError(f"{name}: missing {', '.join(missing)}")

    def to_bytes(self) -> bytes:
        type_code, layout, groups = TEMPLATES[self.kind]
        a = {**DEFAULTS, **self.attrs, "type": type_code, "id": self.id, "objname": self.name}
        if "x" in dict(layout):
            for k in ("x", "y", "w", "h"):
                if k not in a:
                    raise ValueError(f"{self.name}: missing {k}")
            a["endx"] = a["x"] + a["w"] - 1
            a["endy"] = a["y"] + a["h"] - 1
        if "txt_maxl" in dict(layout):
            a.setdefault("txt_maxl", max(10, len(a.get("txt", ""))))
            if len(a["txt"]) > a["txt_maxl"]:
                raise ValueError(f"{self.name}: txt longer than txt_maxl")
        items = []
        for key, width in layout:
            v = a[key]
            if width == "s":
                val = str(v).encode(hmi_mod.ENCODING)
            else:
                val = int(v).to_bytes(width, "little", signed=int(v) < 0)
            items.append(key.encode().ljust(16, b"\x00") + val)
        out = _prop(f"att-{len(items)}".encode()) + b"".join(_prop(i) for i in items)
        for g in groups:
            code = self.events.get(g, "")
            lines = code.split("\n") if code else []
            out += _prop(f"{g}-{len(lines)}".encode()) + b"".join(_prop(l.encode(hmi_mod.ENCODING)) for l in lines)
        return out + _prop(b"")


class Page:
    def __init__(self, project: "Project", name: str, bco: int, events: dict | None = None):
        self.project = project
        self.name = name
        self.components: list[Component] = [
            Component("page", name, 0, {"x": 0, "y": 0, "w": project.width, "h": project.height,
                                        "bco": bco}, events or {})]

    def add(self, kind: str, name: str, events: dict | None = None, **attrs) -> Component:
        if any(c.name == name for c in self.components):
            raise ValueError(f"Duplicate component name '{name}' on page '{self.name}'")
        if len(self.components) >= 250:
            raise ValueError("Too many components on one page (max 250)")
        c = Component(kind, name, len(self.components), attrs, events or {})
        self.components.append(c)
        return c

    def to_bytes(self) -> bytes:
        blobs = [c.to_bytes() for c in self.components]
        table, body, off = b"", b"", len(blobs) * 12
        for b in blobs:
            table += struct.pack("<III", off + len(body), len(b), 0)
            body += b
        data = table + body
        hdr_tail = struct.pack("<IIII?bbb16s", 56 + len(data), 56, len(blobs), 0, False, 0x4F, 0x21, 0,
                               self.name.encode().ljust(16, b"\x00"))
        hdr_tail += self.project.profile["page_tail"] + b"\x00" * 12
        page = b"\x00" * 4 + hdr_tail + data
        return struct.pack("<I", checksum.page_checksum(page)) + page[4:]


class Project:
    def __init__(self, model: str, program: str):
        crc = next((k for k, v in hmi_mod.MODELS.items() if v[0] == model), None)
        if crc is None:
            raise ValueError(f"Unknown model '{model}'. Known: {', '.join(v[0] for v in hmi_mod.MODELS.values())}")
        desc = hmi_mod.MODELS[crc][1]
        w, h = desc.rsplit(" ", 1)[1].split("x")
        self.model, self.model_crc = model, crc
        self.width, self.height = int(w), int(h)
        self.program = program
        self.profile = INTELLIGENT_PROFILE if "Intelligent" in desc else BASIC_PROFILE
        self.fonts: list[bytes] = []
        self.pictures: list[tuple[bytes, bytes]] = []
        self.pages: list[Page] = []

    def add_font(self, zi: bytes) -> int:
        self.fonts.append(zi)
        return len(self.fonts) - 1

    def add_picture(self, source: bytes, preview: bytes) -> int:
        """Register a picture from the editor's two sections (N.is and N.i).

        The N.i codec is undocumented, so sections come from a project the
        editor imported the PNGs into (see extract_pictures).
        """
        if source[1:4] != b"\x64\x01\x01" or preview[1:3] != b"\x64\x01":
            raise ValueError("Not a picture section pair (N.is, N.i)")
        self.pictures.append((source, preview))
        return len(self.pictures) - 1

    def add_page(self, name: str, bco: int = 0, events: dict | None = None) -> Page:
        if any(p.name == name for p in self.pages):
            raise ValueError(f"Duplicate page '{name}'")
        p = Page(self, name, bco, events)
        self.pages.append(p)
        return p

    def _main(self, resources: list[tuple[str, str]]) -> bytes:
        body = bytearray(92)
        body[0:4] = b"\x60\x00\x00\x00"
        body[4:8] = EDITOR_VERSION[:3] + bytes([self.profile["series"]])
        body[8:12] = b"\x00\x03\x4f\x00"
        body[12:16] = struct.pack("<I", self.model_crc)
        body[20:24] = struct.pack("<I", 0x60)
        body[24:28] = struct.pack("<I", len(resources))
        body[32:36] = struct.pack("<I", self.profile["cfg32"])
        body[61] = self.profile["cfg61"]
        for kind, name in resources:
            body += kind.encode().ljust(8, b"\x00") + name.encode().ljust(8, b"\x00")
        main = b"\x00" * 4 + bytes(body)
        return struct.pack("<I", checksum.main_checksum(main)) + main[4:]

    def to_bytes(self) -> bytes:
        if not self.pages:
            raise ValueError("Project has no pages")
        blobs: list[tuple[str, bytes]] = [("Program.s", self.program.replace("\n", "\r\n").encode(hmi_mod.ENCODING))]
        resources = []
        for i, (source, preview) in enumerate(self.pictures):
            blobs.append((f"{i}.is", source))
            blobs.append((f"{i}.i", preview))
            resources.append(("i", f"{i}.i"))
        for i, f in enumerate(self.fonts):
            blobs.append((f"{i}.zi", f))
            resources.append(("zi", f"{i}.zi"))
        for i, p in enumerate(self.pages):
            blobs.append((f"{i}.pa", p.to_bytes()))
            resources.append(("pa", f"{i}.pa"))
        blobs.append(("main.HMI", self._main(resources)))
        table = struct.pack("<I", len(blobs))
        data = b""
        offset = TABLE_RESERVED
        for name, blob in blobs:
            table += struct.pack("<16sII?3x", name.encode().ljust(16, b"\x00"), offset, len(blob), False)
            data += blob
            offset += len(blob)
        table += struct.pack("<I", checksum.directory_checksum(table))
        head = bytearray(TABLE_RESERVED)
        head[0:len(table)] = table
        head[TABLE_MIRROR:TABLE_MIRROR + len(table)] = table
        for off, marker in MARKERS:
            head[off:off + len(marker)] = marker
        return bytes(head) + data

    def save(self, path: str) -> dict:
        raw = self.to_bytes()
        with open(path, "wb") as f:
            f.write(raw)
        return {"path": path, "size": len(raw), "pages": len(self.pages), "fonts": len(self.fonts),
                "pictures": len(self.pictures),
                "components": sum(len(p.components) - 1 for p in self.pages), "model": self.model}


def extract_pictures(path: str) -> list[tuple[bytes, bytes]]:
    """(N.is, N.i) section pairs of a project, ordered by picture ID."""
    with open(path, "rb") as f:
        raw = f.read()
    (count,) = struct.unpack_from("<I", raw, 0)
    found: dict[str, bytes] = {}
    for i in range(count):
        name, start, size, deleted = struct.unpack_from("<16sII?", raw, 4 + i * 28)
        name = name.rstrip(b"\0").decode("latin-1")
        if not deleted and name.endswith((".is", ".i")):
            found[name] = raw[start:start + size]
    ids = sorted(int(n[:-3]) for n in found if n.endswith(".is"))
    return [(found[f"{i}.is"], found[f"{i}.i"]) for i in ids]
