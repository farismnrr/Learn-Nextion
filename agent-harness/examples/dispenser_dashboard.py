"""Generate a clean, minimalist water-dispenser dashboard for a 5" Nextion (800x480).

    python examples/dispenser_dashboard.py --fonts <dir with Inter-*.ttf> -o Dispenser_5in.HMI

Pages
  home  — three temperature cards (Hot / Normal / Cold), volume chips, tank + filter
          status, and a Dispense button.
  pour  — live poured volume with a Stop button.

MCU protocol (display -> MCU, raw bytes)
  55 02 <mode> FF FF FF            mode selected   (0 hot, 1 normal, 2 cold)
  55 03 <ml lo> <ml hi> FF FF FF   volume selected (250 / 500 / 1000)
  55 01 <mode> <ml lo> <ml hi> FF FF FF   start dispensing
  55 00 FF FF FF                   stop (user pressed Stop)

MCU -> display (Nextion instructions)
  home.tHot.txt="86°"  home.tNorm.txt="27°"  home.tCold.txt="7°"
  home.tStatus.txt="Ready"   home.tTank.txt="Tank 72%"   home.tFilter.txt="Filter 86%"
  pour.nMl.val=180            page home   (when finished)
"""

from __future__ import annotations

import argparse
import os

from cli_anything.nextion.core import zifont
from cli_anything.nextion.core.hmi_writer import Project, rgb565

# ── palette ──────────────────────────────────────────────────────────────
BG = rgb565("#0E1116")
CARD = rgb565("#171B22")
CARD_SEL = rgb565("#222936")
TEXT = rgb565("#E8ECF1")
MUTED = rgb565("#7D8794")
LIGHT = rgb565("#E8ECF1")
LIGHT_DN = rgb565("#C3CAD3")
HOT = rgb565("#FF7A45")
NORM = rgb565("#B4C0CE")
COLD = rgb565("#46B8FF")
OK = rgb565("#3DDC97")

F_SMALL, F_MED, F_BIG = 0, 1, 2

MODES = [  # key, label, default temp, accent
    ("Hot", "Hot", "85°", HOT),
    ("Norm", "Normal", "25°", NORM),
    ("Cold", "Cold", "8°", COLD),
]
VOLUMES = [(250, "250 ml"), (500, "500 ml"), (1000, "1 L")]
DEFAULT_MODE, DEFAULT_ML = 2, 250

PROGRAM = """//Power-on init
int sys0=0,sys1=0,sys2=0
baud=9600
dim=100
recmod=0
printh 00 00 00 ff ff ff 88 ff ff ff
page 0"""


def selection_code() -> str:
    """Timer event: repaint cards and chips from vMode / vVol, then stop."""
    lines = ["tmSel.en=0"]
    for i, (key, _label, _t, accent) in enumerate(MODES):
        sel = [f"c{key}.bco={CARD_SEL}", f"l{key}.bco={CARD_SEL}", f"t{key}.bco={CARD_SEL}",
               f"l{key}.pco={TEXT}", f"u{key}.bco={accent}"]
        off = [f"c{key}.bco={CARD}", f"l{key}.bco={CARD}", f"t{key}.bco={CARD}",
               f"l{key}.pco={MUTED}", f"u{key}.bco={CARD}"]
        lines += [f"if(vMode.val=={i})", "{"] + [f"  {s}" for s in sel] + ["}else", "{"] + \
                 [f"  {s}" for s in off] + ["}"]
    for ml, _txt in VOLUMES:
        lines += [f"if(vVol.val=={ml})", "{", f"  b{ml}.bco={LIGHT}", f"  b{ml}.pco={BG}", "}else", "{",
                  f"  b{ml}.bco={CARD}", f"  b{ml}.pco={MUTED}", "}"]
    return "\n".join(lines)


def build(font_dir: str) -> Project:
    p = Project("NX8048T050_011", PROGRAM)
    p.add_font(zifont.render_ttf(os.path.join(font_dir, "Inter-Regular.ttf"), 24, "Inter_24"))
    p.add_font(zifont.render_ttf(os.path.join(font_dir, "Inter-Medium.ttf"), 32, "Inter_Medium_32"))
    p.add_font(zifont.render_ttf(os.path.join(font_dir, "Inter-Light.ttf"), 80, "Inter_Light_80"))

    # ── home ─────────────────────────────────────────────────────────────
    home = p.add_page("home", bco=BG, events={"postinit": "tmSel.en=1"})
    text = dict(sta=1, style=0, borderw=0)
    home.add("text", "tBrand", x=32, y=22, w=360, h=40, font=F_MED, bco=BG, pco=TEXT, xcen=0,
             txt="Dispenser", txt_maxl=20, **text)
    home.add("text", "tStatus", x=448, y=28, w=320, h=32, font=F_SMALL, bco=BG, pco=OK, xcen=2,
             txt="Ready", txt_maxl=24, vscope=1, **text)

    card_w, card_h, gap, y0 = 232, 208, 20, 88
    for i, (key, label, temp, accent) in enumerate(MODES):
        x = 32 + i * (card_w + gap)
        tap = {"release": f"vMode.val={i}\nprinth 55 02\nprints vMode.val,1\nprinth ff ff ff\ntmSel.en=1"}
        child = {"release": f"click c{key},0"}
        on = i == DEFAULT_MODE  # stored state = power-on state, so the editor shows it too
        bg = CARD_SEL if on else CARD
        home.add("text", f"c{key}", x=x, y=y0, w=card_w, h=card_h, bco=bg, pco=TEXT, txt="",
                 events=tap, **text)
        home.add("text", f"l{key}", x=x + 24, y=y0 + 22, w=card_w - 48, h=32, font=F_SMALL,
                 bco=bg, pco=TEXT if on else MUTED, xcen=0, txt=label, txt_maxl=12, events=child, **text)
        home.add("text", f"t{key}", x=x + 20, y=y0 + 70, w=card_w - 40, h=84, font=F_BIG,
                 bco=bg, pco=accent, xcen=0, txt=temp, txt_maxl=8, vscope=1, events=child, **text)
        home.add("text", f"u{key}", x=x + 24, y=y0 + card_h - 28, w=48, h=4,
                 bco=accent if on else CARD, txt="", events=child, **text)

    for j, (ml, label) in enumerate(VOLUMES):
        on = ml == DEFAULT_ML
        home.add("button", f"b{ml}", x=32 + j * 164, y=320, w=148, h=56, font=F_SMALL, style=0,
                 borderw=0, bco=LIGHT if on else CARD, bco2=CARD_SEL, pco=BG if on else MUTED, pco2=TEXT, txt=label, txt_maxl=10,
                 events={"release": f"vVol.val={ml}\nvVolTxt.txt=\"{label}\"\nprinth 55 03\n"
                                    f"prints vVol.val,2\nprinth ff ff ff\ntmSel.en=1"})
    home.add("text", "tTank", x=32, y=410, w=230, h=32, font=F_SMALL, bco=BG, pco=MUTED, xcen=0,
             txt="Tank 72%", txt_maxl=20, vscope=1, **text)
    home.add("text", "tFilter", x=262, y=410, w=246, h=32, font=F_SMALL, bco=BG, pco=MUTED, xcen=0,
             txt="Filter 86%", txt_maxl=20, vscope=1, **text)
    home.add("button", "bGo", x=532, y=320, w=236, h=122, font=F_MED, style=0, borderw=0,
             bco=LIGHT, bco2=LIGHT_DN, pco=BG, pco2=BG, txt="Dispense", txt_maxl=12,
             events={"release": "page pour"})

    home.add("variable", "vMode", vscope=1, sta=0, val=DEFAULT_MODE, txt="", txt_maxl=10)
    home.add("variable", "vVol", vscope=1, sta=0, val=DEFAULT_ML, txt="", txt_maxl=10)
    home.add("variable", "vVolTxt", vscope=1, sta=1, txt="250 ml", txt_maxl=10)
    home.add("timer", "tmSel", tim=50, en=1, events={"timer": selection_code()})

    # ── pour ─────────────────────────────────────────────────────────────
    names = "\n".join(
        [f"if(home.vMode.val=={i})\n{{\n  tMode.txt=\"{label} water\"\n  nMl.pco={accent}\n}}"
         for i, (_k, label, _t, accent) in enumerate(MODES)])
    pour = p.add_page("pour", bco=BG, events={
        "preinit": f"{names}\ntTarget.txt=\"of \"+home.vVolTxt.txt\nnMl.val=0",
        "postinit": "printh 55 01\nprints home.vMode.val,1\nprints home.vVol.val,2\nprinth ff ff ff",
    })
    pour.add("text", "tMode", x=0, y=86, w=800, h=36, font=F_SMALL, bco=BG, pco=MUTED, txt="Cold water",
             txt_maxl=20, **text)
    pour.add("number", "nMl", x=0, y=150, w=800, h=90, font=F_BIG, bco=BG, pco=COLD, val=0,
             sta=1, style=0, borderw=0)
    pour.add("text", "tTarget", x=0, y=246, w=800, h=36, font=F_SMALL, bco=BG, pco=MUTED,
             txt="of 250 ml", txt_maxl=20, **text)
    pour.add("button", "bStop", x=300, y=346, w=200, h=72, font=F_MED, style=0, borderw=0,
             bco=CARD, bco2=CARD_SEL, pco=TEXT, pco2=TEXT, txt="Stop", txt_maxl=8,
             events={"release": "printh 55 00 ff ff ff\npage home"})
    return p


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--fonts", required=True, help="Folder containing Inter-Regular/Medium/Light.ttf")
    ap.add_argument("-o", "--output", default="Dispenser_5in.HMI")
    args = ap.parse_args()
    print(build(args.fonts).save(args.output))


if __name__ == "__main__":
    main()
