"""Pictures for the small screen the console draws inside the dispenser: the V7 display's.

    ../../../../agent-harness/.venv/bin/python make_mini.py      # needs Pillow; writes mini/*.webp

The console draws the texts, bars and buttons itself; what is a picture on the display (the
background with the logo, the art in the circle) is shrunk here, once, from ../../../assets.
"""

import pathlib

from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
ASSETS = HERE.parents[2] / "assets"
OUT = HERE / "mini"
ARTS = ("ready", "paused", "quota", "weighing", "complete", "alert", "pending")


def save(name, source, size):
    img = Image.open(ASSETS / source).convert("RGB").resize(size, Image.LANCZOS)
    img.save(OUT / name, "WEBP", quality=72, method=6)
    print(name, (OUT / name).stat().st_size)


OUT.mkdir(exist_ok=True)
for theme, prefix in (("dark", ""), ("light", "light_")):
    save(f"{theme}-bg.webp", f"{prefix}bg.png", (640, 384))
    save(f"{theme}-orb.webp", f"{prefix}fill_000.png", (284, 304))
    for art in ARTS:
        save(f"{theme}-{art}.webp", f"{prefix}art_{art}.png", (284, 304))
