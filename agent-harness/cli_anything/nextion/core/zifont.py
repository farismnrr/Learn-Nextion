"""Nextion .zi font files: render a TrueType font into ZI v6 (as written by
Nextion Editor 1.6x), and decode .zi glyphs back to pixels for verification.

Format reference: hagronnestad/nextion-font-editor "ZI version 5/6" spec,
checked against fonts produced by the real Font Generator.

Glyph data: 0x03 marker, then row-major 3-bit alpha pixels, run-length coded:
    00 0nnnnn  n transparent          00 1nnnnn  n opaque
    01 0nnnnn  n transparent + 1 opaque
    01 1nnnnn  n transparent + 2 opaque
    10 nnnccc  n transparent + 1 pixel of alpha c
    11 cccddd  two pixels of alpha c, d
"""

from __future__ import annotations

import struct

MAGIC = b"\x04\xff\x00\x0a"
HEADER_SIZE = 0x2C
CODEPAGES = {"iso-8859-1": 0x03, "ascii": 0x01}


def encode_glyph(px: list[int]) -> bytes:
    """Encode a list of 3-bit alpha values (0..7) in row-major order."""
    out = bytearray([0x03])
    i, n = 0, len(px)
    while i < n:
        v = px[i]
        j = i
        while j < n and px[j] == v:
            j += 1
        run = j - i
        if v == 0:
            # transparent run; try to merge 1-2 following opaque pixels
            while run > 31:
                out.append(31)
                run -= 31
            k = 0
            while k < 2 and j + k < n and px[j + k] == 7 and (j + k == j or px[j] == 7):
                k += 1
            if k and run:
                out.append(0x40 | (0x20 if k == 2 else 0) | run)
                i = j + k
                continue
            if run <= 7 and j < n and 0 < px[j] < 7:
                out.append(0x80 | (run << 3) | px[j])
                i = j + 1
                continue
            out.append(run)
            i = j
        elif v == 7:
            while run > 31:
                out.append(0x20 | 31)
                run -= 31
            if run == 1 and j < n:
                out.append(0xC0 | (7 << 3) | px[j])
                i = j + 1
                continue
            out.append(0x20 | run)
            i = j
        else:
            if i + 1 < n:
                out.append(0xC0 | (v << 3) | px[i + 1])
                i += 2
            else:
                out.append(0x80 | v)  # zero transparent + one alpha pixel
                i += 1
    return bytes(out)


def decode_glyph(data: bytes) -> list[int]:
    if not data:
        return []
    if data[0] == 0x01:  # black & white glyph
        px = []
        for b in data[1:]:
            m, n = b >> 6, b & 0x1F
            if m == 0:
                px += [7 if b & 0x20 else 0] * n
            elif m == 1:
                px += [0] * n + [7] * (2 if b & 0x20 else 1)
            elif m == 2:
                px += [0] * n + [7] * (4 if b & 0x20 else 3)
            else:
                px += [0] * ((b >> 3) & 7) + [7] * (b & 7)
        return px
    if data[0] != 0x03:
        raise ValueError(f"unknown glyph encoding 0x{data[0]:02x}")
    px: list[int] = []
    for b in data[1:]:
        m = b >> 6
        if m == 0:
            px += [7 if b & 0x20 else 0] * (b & 0x1F)
        elif m == 1:
            px += [0] * (b & 0x1F) + [7] * (2 if b & 0x20 else 1)
        elif m == 2:
            px += [0] * ((b >> 3) & 7) + [b & 7]
        else:
            px += [(b >> 3) & 7, b & 7]
    return px


def build_zi(name: str, height: int, glyphs: list[tuple[int, int, list[int]]],
             encoding: str = "iso-8859-1") -> bytes:
    """glyphs: [(codepoint, width, pixels[width*height])] for 0x20..0xFF in order."""
    count = len(glyphs)
    enc_name = encoding.encode("ascii")
    fname = name.encode("ascii")
    names = fname + enc_name
    index = bytearray()
    data = bytearray()
    offset = count * 10
    for cp, width, px in glyphs:
        if len(px) != width * height:
            raise ValueError(f"glyph {cp:#x}: {len(px)} pixels, expected {width * height}")
        g = encode_glyph(px)
        index += struct.pack("<HBBB", cp, width, 0, 0) + offset.to_bytes(3, "little") + struct.pack("<H", len(g))
        data += g
        offset += len(g)
    body = names + index + data
    hdr = bytearray(MAGIC)
    hdr += bytes([CODEPAGES[encoding], 0x01, 0x00, height, 0x00, 0x00, 0x20, 0xFF])
    hdr += struct.pack("<I", count)
    hdr += bytes([0x06, len(names), 0x00, 0x00])
    hdr += struct.pack("<I", len(body))
    hdr += struct.pack("<I", HEADER_SIZE)
    hdr += bytes([0xFF, 0x00, 0x01, 0x01])
    hdr += struct.pack("<I", len(fname))
    hdr += struct.pack("<I", count)
    hdr += b"\x00" * 4
    assert len(hdr) == HEADER_SIZE
    return bytes(hdr + body)


def read_zi(blob: bytes) -> dict:
    """Parse header + character map; returns glyphs as {codepoint: (width, pixels)}."""
    if blob[:4] != MAGIC:
        raise ValueError("not a .zi font")
    height = blob[7]
    (count,) = struct.unpack_from("<I", blob, 12)
    name_len = blob[0x11]
    fname_len = struct.unpack_from("<I", blob, 0x20)[0]
    names = blob[HEADER_SIZE:HEADER_SIZE + name_len].decode("ascii", "replace")
    cmap = HEADER_SIZE + name_len
    glyphs = {}
    for i in range(count):
        e = blob[cmap + i * 10: cmap + i * 10 + 10]
        cp, w, kl, kr = struct.unpack_from("<HBBB", e, 0)
        off = int.from_bytes(e[5:8], "little")
        (ln,) = struct.unpack_from("<H", e, 8)
        glyphs[cp] = (w + kl + kr, decode_glyph(blob[cmap + off: cmap + off + ln]))
    return {"name": names[:fname_len], "encoding": names[fname_len:], "height": height,
            "count": count, "version": blob[0x10], "glyphs": glyphs}


def render_ttf(ttf_path: str, height: int, name: str | None = None, encoding: str = "iso-8859-1",
               size_px: int | None = None, extra: dict | None = None) -> bytes:
    """Rasterize a TrueType/OpenType font to a .zi of the given pixel height.

    ``extra`` redraws single characters as small text on the same baseline:
    ``{"~": (ttf_path, " ml", 34, 0.7)}`` makes "~" a lighter unit suffix that
    follows a number of any width.
    """
    try:
        from PIL import Image, ImageDraw, ImageFont
    except ImportError as exc:
        raise RuntimeError("Pillow is required to generate fonts: pip install pillow") from exc

    # largest point size whose ascent+descent fits the cell height
    size = size_px or height
    font = ImageFont.truetype(ttf_path, size)
    while size > 4:
        font = ImageFont.truetype(ttf_path, size)
        asc, desc = font.getmetrics()
        if asc + desc <= height:
            break
        size -= 1
    asc, desc = font.getmetrics()
    top = (height - (asc + desc)) // 2
    glyphs = []
    for cp in range(0x20, 0x100):
        ch = bytes([cp]).decode("latin-1")
        printable = cp < 0x7F or cp >= 0xA0
        text, face, fill = ch, font, 255
        if extra and ch in extra:
            path, text, small, opacity = extra[ch]
            face, fill = ImageFont.truetype(path, small), round(255 * opacity)
        width = max(1, round(face.getlength(text))) if printable else max(1, height // 4)
        img = Image.new("L", (width, height), 0)
        if printable and text != " ":
            ImageDraw.Draw(img).text((0, top + asc), text, font=face, fill=fill, anchor="ls")
        px = [v >> 5 for v in img.getdata()]
        glyphs.append((cp, width, px))
    return build_zi(name or f"font_{height}", height, glyphs, encoding)
