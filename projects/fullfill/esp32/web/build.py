"""Build the console page the board serves: web/src and the artwork, gzipped into src/web_page.h.

PlatformIO runs this before every build (extra_scripts). By hand:

    python3 web/build.py                    # regenerate src/web_page.h
    python3 web/build.py --html page.html   # the plain page, for the tests

The logo and the scenes come from the fullfill_device_console design package
(the scenes are redrawn by art/character.py). Everything is inlined: in
access-point mode there is no internet.
"""

import base64
import gzip
import hashlib
import json
import pathlib
import re
import sys

try:
    Import("env")  # noqa: F821 - provided by PlatformIO
    WEB = pathlib.Path(env["PROJECT_DIR"]) / "web"  # noqa: F821
except NameError:
    WEB = pathlib.Path(__file__).resolve().parent

PARTS = {"CSS": "console.css", "JS": "console.js"}
# The scene of each state, drawn by art/character.py from the design package.
THEMES = ("dark", "light")
ARTWORK = {"LOGO_DARK": "logo-dark.png", "LOGO_LIGHT": "logo-light.png"}


def fill(page, key, value):
    mark = "{{" + key + "}}"
    assert page.count(mark) == 1, f"{mark} must appear once"
    return page.replace(mark, value)


def _group_end(svg, start):
    """Index just past the </g> that closes the <g ...> starting at `start`."""
    depth = 0
    for m in re.finditer(r"<g\b[^>]*>|</g>", svg[start:]):
        depth += 1 if m.group(0) != "</g>" else -1
        if depth == 0:
            return start + m.end()
    raise AssertionError("unbalanced <g>")


def tag(svg, key):
    """Prepares a scene for the page: marks the parts the page moves and sets the tumbler's figures.

    The page moves the stream and the water level while pouring, the lit channel (the slot, its
    light and tap dot, the tumbler), and the clock on the small screen. A scene that no longer
    has these parts fails the build, so a redrawn one cannot silently lose them.
    """
    def put(pattern, replacement, count=1):
        nonlocal svg
        svg, n = re.subn(pattern, replacement, svg)
        assert n == count, f"{key}: {pattern!r} matched {n} times, not {count}"

    # which channel is lit: the three labels and lights, the ring, the slot box, the tap dots
    labels = re.findall(r'<text x="(?:183|250|317)" y="181"', svg)
    assert len(labels) == 3, key
    for i, x in enumerate((183, 250, 317)):
        put(rf'<text (x="{x}" y="181")', rf'<text class="ch-label" data-i="{i}" \1')
        put(rf'<circle (cx="{x}" cy="213" r="3.1")', rf'<circle class="ch-led" data-i="{i}" \1')
    for i, x in enumerate((164, 231, 298)):
        put(rf'<circle (cx="{x}" cy="276" r="2.6")', rf'<circle class="ch-dot" data-i="{i}" \1')
    put(r'<circle (cx="250" cy="213" r="6")', r'<circle class="ch-ring" \1')
    put(r'<rect (x="221" y="259" width="58" height="154" rx="7")', r'<rect class="ch-box" \1', count=2)
    # the tumbler in the bay moves with the lit slot
    m = re.search(r'<g transform="translate\(233 478\) scale\(0.78\)">', svg)
    if m:
        end = _group_end(svg, m.start())
        svg = svg[:m.start()] + '<g class="slot">' + svg[m.start():end] + "</g>" + svg[end:]

    # The small screen is the display's: the page draws it (console.js), from the same snapshot the
    # display is driven by. The design's own drawing of it is dropped.
    put(r'(<svg width="116" height="69.6" viewBox="0 0 800 480" x="192" y="66">).*?</svg>', r'\1<g class="mini"/></svg>')

    if key in ("dispensing", "pause"):
        put(r'<rect (x="-15" y="[\d.-]+" width="30" height="[\d.]+" rx="3" fill="url\(#water\)")', r'<rect class="lvl-rect" \1')
        put(r'(class="lvl-rect"[^>]*/>)<path (d="M-15 [^"]*")', r'\1<path class="lvl-wave" \2')
    if key == "dispensing":
        # the design's stream (three bare shapes) becomes a tapering jet that runs into the tumbler
        put(r'<path d="M233 330C231 344 235 355 233 369"[^>]*/><path d="M233 331V369"[^>]*/><circle cx="233" cy="368" r="2"[^>]*/></svg>$',
            JET + "</svg>")
    return svg


# One jet from the tap into the tumbler and what it does there. Everything is at the middle slot;
# the page moves the group to the lit slot and puts the water line where the level is.
JET = (
    '<g class="slot"><g class="jet">'
    '<defs><linearGradient id="jetfill" x1="0" y1="0" x2="0" y2="1">'
    '<stop offset="0" stop-color="#E4FAFF"/><stop offset="1" stop-color="#76D3EC"/></linearGradient></defs>'
    '<path class="stream" d="M230.6 331H235.4C235 345 234.3 358 233.9 369H232.1C231.7 358 231 345 230.6 331Z" fill="url(#jetfill)"/>'
    '<path class="shine" d="M232 332C232 346 232.2 358 232.5 368" fill="none" stroke="#FFFFFF" stroke-opacity=".8" stroke-width=".9" stroke-linecap="round"/>'
    '<line class="inflow" x1="233" y1="369" x2="233" y2="440" stroke="#9BE4F5" stroke-width="2.6" stroke-linecap="round" opacity=".9"/>'
    '<g class="bubbles"><circle cx="229.5" cy="0" r="1.1"/><circle cx="236.5" cy="0" r="0.9"/><circle cx="233.5" cy="0" r="1.3"/></g>'
    '<ellipse class="foam" cx="233" cy="440" rx="5" ry="1.5" fill="#EAFBFF"/>'
    '<circle class="spray a" cx="233" cy="440" r="1" fill="#EAFBFF"/><circle class="spray b" cx="233" cy="440" r="0.8" fill="#EAFBFF"/>'
    '</g></g>'
)


def scenes():
    """{theme: {state key: svg}}: one scene is mounted at a time, so their gradient ids never meet."""
    out = {}
    for theme in THEMES:
        out[theme] = {}
        for file in sorted((WEB / "art" / "scenes" / theme).glob("*.svg")):
            key = file.stem.split("-", 1)[1]
            out[theme][key] = tag(file.read_text().strip(), key)
    # inside a script tag, "<" must not start a tag or a comment
    return json.dumps(out, separators=(",", ":")).replace("<", "\\u003c")


def mini():
    """What the small screen draws that is a picture on the display: {theme: {name: data URI}} and the QR."""
    out = {}
    for theme in THEMES:
        out[theme] = {
            f.stem.split("-", 1)[1]: "data:image/webp;base64," + base64.b64encode(f.read_bytes()).decode()
            for f in sorted((WEB / "art" / "mini").glob(f"{theme}-*.webp"))
        }
    out["qr"] = json.loads((WEB / "art" / "qr.json").read_text())["rows"]
    return json.dumps(out, separators=(",", ":"))


def assemble():
    page = (WEB / "src" / "index.html").read_text()
    for key, name in PARTS.items():
        page = fill(page, key, (WEB / "src" / name).read_text())
    page = fill(page, "SCENES", scenes())
    page = fill(page, "MINI", mini())
    for key, name in ARTWORK.items():
        page = fill(page, key, base64.b64encode((WEB / name).read_bytes()).decode())
    return page


def write_header(page):
    data = gzip.compress(page.encode(), 9, mtime=0)  # no timestamp: same input, same bytes
    rows = ",\n".join(",".join(map(str, data[i:i + 24])) for i in range(0, len(data), 24))
    header = f"""#pragma once
#include <Arduino.h>

// Generated by web/build.py from web/src: edit those files, not this one.
constexpr char WEB_PAGE_ETAG[] = "\\"{hashlib.sha256(data).hexdigest()[:16]}\\"";
const uint8_t WEB_PAGE_GZ[] PROGMEM = {{
{rows}}};
"""
    target = WEB.parent / "src" / "web_page.h"
    if not target.exists() or target.read_text() != header:  # leave it alone so nothing rebuilds
        target.write_text(header)
    print(f"web_page.h: {len(page)} bytes of page, {len(data)} gzipped")


if "--html" in sys.argv:
    pathlib.Path(sys.argv[sys.argv.index("--html") + 1]).write_text(assemble())
else:
    write_header(assemble())
