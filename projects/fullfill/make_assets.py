"""Compose the picture set for the FullFill V6 HMI from the design package.

    python -I make_assets.py <extracted fullfill_nextion_v6 folder>
    python -I make_assets.py <render_light.js output folder> --light

Writes assets/*.png (light ones prefixed light_). Picture IDs are assigned by
build_hmi.py; the firmware (NextionTheme.h, DARK_THEME) depends on several of them.
"""

import math
import pathlib
import sys

from PIL import Image, ImageDraw

SRC = pathlib.Path(sys.argv[1])
OUT = pathlib.Path(__file__).resolve().parent / "assets"
ART = (476, 84, 760, 388)  # art box: 284 x 304
WIFI = (724, 30, 758, 62)
BTN_NO, BTN_YES = (48, 343, 222, 408), (238, 343, 440, 408)
TOGGLE = (652, 18, 708, 74)  # light/dark switch, left of the wifi icon
LIGHT = "--light" in sys.argv
PREFIX = "light_" if LIGHT else ""
if LIGHT:
    INK, ALERT, RED = (20, 24, 28), (183, 121, 31), (208, 68, 73)
    OFF_GRAY, NO, NO_DOWN = (150, 158, 166), (227, 232, 235), (205, 213, 219)
    YES, YES_DOWN = (14, 147, 174), (10, 118, 140)
else:
    INK, ALERT, RED = (245, 247, 250), (230, 186, 107), (228, 109, 112)
    OFF_GRAY, NO, NO_DOWN = (96, 102, 108), (27, 31, 36), (48, 55, 63)
    YES, YES_DOWN = (96, 213, 239), (66, 170, 194)
S = 4  # supersampling


def load(name):
    return Image.open(SRC / name).convert("RGB")


def save(img, name):
    OUT.mkdir(exist_ok=True)
    img.save(OUT / f"{PREFIX}{name}.png", optimize=True)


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


bg = load("01_ready_background.png")
save(bg, "bg")

# ── orb art (cropped with its exact background, so it covers what was there) ──
ready = bg.crop(ART)
save(ready, "art_ready")
save(load("04_pause_background.png").crop(ART), "art_paused")
for name in ("quota", "weighing", "complete"):
    save(load(f"fill_frames/art_{name}.png"), f"art_{name}")
for pct in range(0, 101, 5):
    save(load(f"fill_frames/fill_{pct:03d}.png"), f"fill_{pct:03d}")

cx, cy = 622 - ART[0], 236 - ART[1]  # orb centre inside the art box


def icon_alert(d):
    line(d, [(cx, cy - 34), (cx, cy + 10)], ALERT, 10)
    d.ellipse(xy(cx - 6, cy + 27, cx + 6, cy + 39), fill=ALERT)


def icon_pending(d):
    d.ellipse(xy(cx - 42, cy - 42, cx + 42, cy + 42), outline=INK, width=5 * S)
    line(d, [(cx, cy - 24), (cx, cy), (cx + 18, cy + 11)], ALERT, 6)


def wifi_arcs(d, x, y, step, width, color, levels=3):
    for i in range(1, levels + 1):
        r = step * i
        d.arc(xy(x - r, y - r, x + r, y + r), 225, 315, fill=color, width=width * S)
    d.ellipse(xy(x - width, y - width, x + width, y + width), fill=color)


def icon_wifi_down(d):
    wifi_arcs(d, cx, cy + 28, 22, 6, INK)
    line(d, [(cx - 36, cy - 34), (cx + 36, cy + 34)], RED, 7)


save(overlay(ready, icon_alert), "art_alert")
save(overlay(ready, icon_pending), "art_pending")
save(overlay(ready, icon_wifi_down), "art_wifi_down")

# ── header wifi icon ─────────────────────────────────────────────────────
save(load("01_ready.png").crop(WIFI), "wifi_on")


def small_wifi_off(d):
    wifi_arcs(d, 17, 23, 5, 2, OFF_GRAY)
    line(d, [(8, 8), (26, 25)], RED, 2)


save(overlay(bg.crop(WIFI), small_wifi_off), "wifi_off")

# ── confirm buttons, pre-composited so the rounded corners blend ─────────
for name, box, fill in (("btn_no", BTN_NO, NO), ("btn_no_down", BTN_NO, NO_DOWN),
                        ("btn_yes", BTN_YES, YES), ("btn_yes_down", BTN_YES, YES_DOWN)):
    base = bg.crop(box)
    w, h = base.size
    save(overlay(base, lambda d: d.rounded_rectangle(xy(0, 0, w - 1, h - 1), radius=7 * S, fill=fill)), name)

save(bg.crop((0, 0, 8, 8)), "px1")  # the editor rejects 1x1 pictures


# ── theme switch: shows what a tap will give (sun in dark, moon in light) ──
def icon_theme(d):
    cx, cy = 28, 28
    d.ellipse(xy(2, 2, 54, 54), fill=NO)
    if LIGHT:  # crescent
        d.ellipse(xy(cx - 11, cy - 11, cx + 11, cy + 11), fill=INK)
        d.ellipse(xy(cx - 3, cy - 15, cx + 17, cy + 5), fill=NO)
    else:  # sun
        d.ellipse(xy(cx - 6, cy - 6, cx + 6, cy + 6), fill=INK)
        for i in range(8):
            a = math.radians(45 * i)
            line(d, [(cx + 10 * math.cos(a), cy + 10 * math.sin(a)),
                     (cx + 14 * math.cos(a), cy + 14 * math.sin(a))], INK, 2)


save(overlay(bg.crop(TOGGLE), icon_theme), "toggle")
print(len(list(OUT.glob("*.png"))), "pictures in", OUT)
