"""Compose the picture set for the FullFill V7 (dual theme) HMI from the design package.

    python -I make_assets.py <extracted fullfill_nextion_v7_dual_theme folder>

Writes assets/*.png (light ones prefixed light_). Picture IDs are assigned by
build_hmi.py; the firmware (NextionTheme.h, DARK_THEME) depends on several of them.
"""

import pathlib
import sys

from PIL import Image, ImageDraw

SRC = pathlib.Path(sys.argv[1])
OUT = pathlib.Path(__file__).resolve().parent / "assets"
ART = (476, 84, 760, 388)  # art box: 284 x 304
WIFI = (724, 30, 758, 62)
BTN_NO, BTN_YES = (48, 343, 222, 408), (238, 343, 440, 408)
DRAWN_SWITCH = (506, 24, 612, 64)  # the design's two-icon switch: too small to hit, painted out
TOGGLE = (616, 8, 712, 80)  # one button instead, left of the wifi icon, centred on the logo
S = 4  # supersampling

THEMES = {
    "dark": dict(prefix="", tile=(32, 52, 61), bg=(8, 9, 11), ink=(245, 247, 250), accent=(96, 213, 239), alert=(230, 186, 107),
                 red=(228, 109, 112), off=(96, 102, 108), no=(27, 31, 36), no_down=(48, 55, 63),
                 yes=(96, 213, 239), yes_down=(66, 170, 194)),
    "light": dict(prefix="light_", tile=(210, 231, 241), bg=(245, 247, 250), ink=(21, 42, 59), accent=(8, 126, 164), alert=(183, 121, 31),
                  red=(208, 68, 73), off=(150, 163, 172), no=(223, 232, 238), no_down=(202, 215, 224),
                  yes=(8, 126, 164), yes_down=(6, 98, 128)),
}


def overlay(base, draw_fn):
    """Draw anti-aliased shapes (coordinates in base pixels) on top of base."""
    layer = Image.new("RGBA", (base.width * S, base.height * S), (0, 0, 0, 0))
    draw_fn(ImageDraw.Draw(layer))
    out = base.convert("RGBA")
    out.alpha_composite(layer.resize(base.size, Image.LANCZOS))
    return out.convert("RGB")


def xy(*v):
    return [n * S for n in v]


def line(d, pts, color, width=4):
    pts = [(x * S, y * S) for x, y in pts]
    d.line(pts, fill=color, width=width * S, joint="curve")
    r = width * S / 2
    for x, y in (pts[0], pts[-1]):
        d.ellipse([x - r, y - r, x + r, y + r], fill=color)


def wifi_arcs(d, x, y, step, width, color):
    for i in range(1, 4):
        r = step * i
        d.arc(xy(x - r, y - r, x + r, y + r), 225, 315, fill=color, width=width * S)
    d.ellipse(xy(x - width, y - width, x + width, y + width), fill=color)


def erase(img, box):
    """Fill the box by blending, row by row, the pixels on its left and right (a smooth glow)."""
    left, top, right, bottom = box
    for y in range(top, bottom):
        a, b = img.getpixel((left - 1, y)), img.getpixel((right, y))
        for x in range(left, right):
            t = (x - left + 1) / (right - left + 1)
            img.putpixel((x, y), tuple(round(m + (n - m) * t) for m, n in zip(a, b)))
    return img


def build(theme, c):
    def load(name):
        return Image.open(SRC / theme / name).convert("RGB")

    def save(img, name):
        img.save(OUT / f"{c['prefix']}{name}.png", optimize=True)

    bg = erase(load("01_ready_background.png"), DRAWN_SWITCH)
    save(bg, "bg")

    # ── orb art (cropped with its exact background, so it covers what was there) ──
    ready = bg.crop(ART)
    save(ready, "art_ready")
    save(load("04_pause_background.png").crop(ART), "art_paused")
    for name in ("quota", "weighing", "complete"):
        save(load(f"fill_frames/art_{name}.png"), f"art_{name}")
    for pct in range(0, 101, 5):
        save(load(f"fill_frames/fill_{pct:03d}.png"), f"fill_{pct:03d}")

    # The package has no error screens: same orb, dimmed like the other icon art, with our icon.
    cx, cy = 622 - ART[0], 236 - ART[1]
    dimmed = overlay(ready, lambda d: d.ellipse(xy(cx - 119, cy - 119, cx + 119, cy + 119), fill=(*c["bg"], 107)))

    def icon_alert(d):
        line(d, [(cx, cy - 36), (cx, cy + 10)], c["alert"], 8)
        d.ellipse(xy(cx - 5, cy + 28, cx + 5, cy + 38), fill=c["alert"])

    def icon_pending(d):
        d.ellipse(xy(cx - 44, cy - 44, cx + 44, cy + 44), outline=c["ink"], width=4 * S)
        line(d, [(cx, cy - 25), (cx, cy), (cx + 19, cy + 12)], c["accent"], 4)

    def icon_wifi_down(d):
        wifi_arcs(d, cx, cy + 28, 22, 4, c["ink"])
        line(d, [(cx - 36, cy - 34), (cx + 36, cy + 34)], c["red"], 5)

    save(overlay(dimmed, icon_alert), "art_alert")
    save(overlay(dimmed, icon_pending), "art_pending")
    save(overlay(dimmed, icon_wifi_down), "art_wifi_down")

    # ── header wifi icon ─────────────────────────────────────────────────
    save(load("01_ready.png").crop(WIFI), "wifi_on")

    def small_wifi_off(d):
        wifi_arcs(d, 17, 23, 5, 2, c["off"])
        line(d, [(8, 8), (26, 25)], c["red"], 2)

    save(overlay(bg.crop(WIFI), small_wifi_off), "wifi_off")

    # ── confirm buttons, pre-composited so the rounded corners blend ─────
    for name, box, fill in (("btn_no", BTN_NO, "no"), ("btn_no_down", BTN_NO, "no_down"),
                            ("btn_yes", BTN_YES, "yes"), ("btn_yes_down", BTN_YES, "yes_down")):
        base = bg.crop(box)
        w, h = base.size
        save(overlay(base, lambda d: d.rounded_rectangle(xy(0, 0, w - 1, h - 1), radius=6 * S, fill=c[fill])), name)

    # ── theme button: shows what a tap gives (sun in dark, moon in light) ──
    # The circle is as tall as the logo; the picture around it is the larger touch area.
    def icon_theme(d):
        x, y, ink = 48, 36, c["accent"]
        d.ellipse(xy(x - 19, y - 19, x + 19, y + 19), fill=c["tile"])
        if theme == "dark":
            d.ellipse(xy(x - 5.5, y - 5.5, x + 5.5, y + 5.5), outline=ink, width=round(2.5 * S))
            for dx, dy in ((1, 0), (0, 1), (-1, 0), (0, -1), (.7, .7), (-.7, .7), (-.7, -.7), (.7, -.7)):
                line(d, [(x + 9 * dx, y + 9 * dy), (x + 12 * dx, y + 12 * dy)], ink, 2)
        else:
            d.ellipse(xy(x - 10, y - 10, x + 10, y + 10), fill=ink)
            d.ellipse(xy(x - 3, y - 14, x + 15, y + 4), fill=c["tile"])

    save(overlay(bg.crop(TOGGLE), icon_theme), "theme_toggle")
    save(bg.crop((0, 0, 8, 8)), "px1")  # the editor rejects 1x1 pictures


OUT.mkdir(exist_ok=True)
for old in OUT.glob("*.png"):
    old.unlink()
for theme, colors in THEMES.items():
    build(theme, colors)

seen = {}
for path in sorted(OUT.glob("*.png")):
    image = Image.open(path).convert("RGB")
    seen.setdefault((image.size, image.tobytes()), []).append(path.stem)
print(len(list(OUT.glob("*.png"))), "pictures in", OUT)
print("identical:", [names for names in seen.values() if len(names) > 1] or "none")
