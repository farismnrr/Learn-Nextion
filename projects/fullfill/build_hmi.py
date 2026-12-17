"""FullFill V6 — Nextion 5" Intelligent (NX8048P050_011, 800x480).

    ../../agent-harness/.venv/bin/python build_hmi.py

Writes out/GUI_Fullfill_V6.HMI in the style of the fullfill_nextion_v6 design,
as a drop-in replacement for gui/GUI_Fullfill_Dark-theme-v0443.HMI: page order,
component names, picture IDs and button events match what FullFIll_Teensy
(branch prod_02_02_049) sends, so the firmware needs no change.

Pages: 0 page_ready, 1 page_confirm, 2 page_form_ii, 3 page_form_iii,
       4 page_from_iv (dispensing).

Light mode: the sun/moon button on page_ready flips the global `light`, stores it
in the display's EEPROM and sends "L" or "D" + LF. The HMI repaints itself, so
the MCU does not need to know: picture N has its light twin at N + 45, and a
timer moves whatever dark ID the MCU sends to that twin.

On the dispensing page the firmware only sends ProgBar01.val. A timer mirrors
that value into txtProgress and picks the matching water frame; it never
invents progress.
"""

import math
import pathlib

from cli_anything.nextion.core import zifont
from cli_anything.nextion.core.hmi_writer import Project, rgb565

HERE = pathlib.Path(__file__).resolve().parent

BG, CARD = rgb565("#08090B"), rgb565("#1B1F24")
TEXT, MUTED = rgb565("#F5F7FA"), rgb565("#A7B0B7")
GREEN, AMBER, CORAL = rgb565("#40D99A"), rgb565("#E6BA6B"), rgb565("#E46D70")

# Picture IDs. NextionTheme.h DARK_THEME fixes 0, 13, 15-22 and the dispensing
# code toggles p1 between 17 and 12; "px1" is an invisible filler.
PICTURES = {
    0: "bg", 1: "btn_no", 2: "btn_yes", 3: "px1", 4: "art_paused", 5: "btn_no_down", 6: "btn_yes_down",
    7: "px1", 8: "px1", 9: "px1", 10: "px1", 11: "px1", 12: "px1",
    13: "art_wifi_down", 14: "art_weighing", 15: "art_complete", 16: "art_ready", 17: "px1",
    18: "wifi_off", 19: "wifi_on", 20: "art_quota", 21: "art_alert", 22: "art_pending",
    **{23 + i: f"fill_{i * 5:03d}" for i in range(21)},
}
PIC_FILL_0 = 23
PIC_TOGGLE = 44
PICTURES[PIC_TOGGLE] = "toggle"
LIGHT = len(PICTURES)  # 45: offset from a dark picture to its light twin
PICTURES.update({i + LIGHT: f"light_{PICTURES[i]}" for i in range(LIGHT)})

LIGHT_COLOR = {BG: rgb565("#F4F6F7"), CARD: rgb565("#E3E8EB"), TEXT: rgb565("#14181C"),
               MUTED: rgb565("#5E6872"), GREEN: rgb565("#12A36D"), AMBER: rgb565("#B7791F"),
               CORAL: rgb565("#D04449")}

PROGRAM = """int sys0=0,sys1=0,sys2=0,light=0
baud=9600
dim=100
recmod=0
repo light,0
if(light!=1)
{
  light=0
}
printh 00 00 00 ff ff ff 88 ff ff ff
page 0"""


# Characters per line that keep every firmware message inside the 420 px column.
WRAP = {"txtMsg01": 34, "txtMsg02": 17, "txtMsg03": 41}


def word_wrap(obj, seen, limit):
    """Nextion's isbr breaks mid-word, so re-break new text at spaces."""
    return "\n".join([
        f"if({obj}.txt!={seen}.txt)",
        "{",
        '  vOut.txt=""',
        '  vLine.txt=""',
        "  vI.val=0",
        f'  spstr {obj}.txt,vWord.txt," ",vI.val',
        '  while(vWord.txt!="")',
        "  {",
        "    vTry.txt=vLine.txt",
        '    if(vTry.txt!="")',
        "    {",
        '      vTry.txt+=" "',
        "    }",
        "    vTry.txt+=vWord.txt",
        "    strlen vTry.txt,sys0",
        '    if(vLine.txt=="")',
        "    {",
        "      sys0=0",
        "    }",
        f"    if(sys0>{limit})",
        "    {",
        "      vOut.txt+=vLine.txt",
        r'      vOut.txt+="\r"',
        "      vLine.txt=vWord.txt",
        "    }else",
        "    {",
        "      vLine.txt=vTry.txt",
        "    }",
        "    vI.val++",
        f'    spstr {obj}.txt,vWord.txt," ",vI.val',
        "  }",
        "  vOut.txt+=vLine.txt",
        f"  {obj}.txt=vOut.txt",
        f"  {seen}.txt=vOut.txt",
        "}",
    ])


def if_light(light_lines, dark_lines):
    return "\n".join(["if(light==1)", "{", *("  " + l for l in light_lines), "}else", "{",
                      *("  " + l for l in dark_lines), "}"])


def follow_theme(objects):
    """Move picture IDs sent by the MCU to the twin of the current theme."""
    lines = []
    for obj in objects:
        lines += [if_light(
            [f"if({obj}.pic<{LIGHT})", "{", f"  {obj}.pic={obj}.pic+{LIGHT}", "}"],
            [f"if({obj}.pic>={LIGHT})", "{", f"  {obj}.pic={obj}.pic-{LIGHT}", "}"])]
    return "\n".join(lines)


def bar_colors(green, amber, coral):
    return [f"ProgBar01.pco={green}", "if(vLast.val<=75)", "{", f"  ProgBar01.pco={amber}", "}",
            "if(vLast.val<=50)", "{", f"  ProgBar01.pco={coral}", "}"]


def build() -> Project:
    p = Project("NX8048P050_011", PROGRAM)

    for i in range(len(PICTURES)):
        name = PICTURES[i]
        p.add_picture((HERE / "pictures" / f"{name}.is").read_bytes(), (HERE / "pictures" / f"{name}.i").read_bytes())

    def font(weight, px):
        return p.add_font(zifont.render_ttf(str(HERE / "fonts" / f"Lato-{weight}.ttf"), math.ceil(px * 1.2),
                                            f"Lato_{weight}_{px}", size_px=px))

    clock_font, body, label, heading, big = (font("Regular", 22), font("Regular", 23), font("Regular", 27),
                                             font("Regular", 48), font("Light", 108))

    themes = {}  # page name -> [(attribute, dark value, light value)]

    def themed(page, attr, dark, light):
        themes.setdefault(page.name, []).append((attr, dark, light))

    def text(page, name, x, y, w, h, fnt, color, maxl, txt="", xcen=0, ycen=1, wrap=0, vscope=1):
        themed(page, f"{name}.picc", 0, LIGHT)
        themed(page, f"{name}.pco", color, LIGHT_COLOR[color])
        # sta=0 crops the full-screen background, so text sits on the artwork without a box.
        page.add("text", name, x=x, y=y, w=w, h=h, font=fnt, pco=color, txt=txt, txt_maxl=maxl, sta=0, picc=0,
                 xcen=xcen, ycen=ycen, isbr=wrap, vscope=vscope, borderw=0)

    def picture(page, name, x, y, w, h, pic, vscope=1):
        page.add("picture", name, x=x, y=y, w=w, h=h, pic=pic, vscope=vscope)

    def new_page(name, vscope=1):
        page = p.add_page(name, bco=BG)
        picture(page, "mainBackground", 0, 0, 800, 480, 0, vscope=vscope)
        themed(page, "mainBackground.pic", 0, LIGHT)
        return page

    def header(page, clock=True):
        picture(page, "pWifi", 724, 30, 34, 32, 19)
        if clock:
            text(page, "txtPojokJamTgl", 440, 28, 274, 34, clock_font, MUTED, 30, xcen=2)

    # ── 0: ready ─────────────────────────────────────────────────────────
    page = new_page("page_ready")
    text(page, "txtAmPm", 48, 282, 80, 34, label, TEXT, 10)
    text(page, "txtHariTgl", 48, 96, 420, 40, label, MUTED, 40)
    text(page, "txtMsgJam", 48, 350, 420, 72, body, TEXT, 60, ycen=0, wrap=1)
    header(page, clock=False)
    text(page, "txtBoxJamTgl", 43, 146, 425, 132, big, TEXT, 30)
    page.add("picture", "pTheme", x=652, y=18, w=56, h=56, pic=PIC_TOGGLE, events={"press": "\n".join([
        if_light(["light=0", "printh 44 0A"], ["light=1", "printh 4C 0A"]),
        "wepo light,0",
        "page 0",  # reload so preinit repaints
    ])})
    themed(page, "pTheme.pic", PIC_TOGGLE, PIC_TOGGLE + LIGHT)

    # ── 1: pause confirmation ────────────────────────────────────────────
    page = new_page("page_confirm")
    picture(page, "pArt", 476, 84, 284, 304, 4, vscope=0)
    themed(page, "pArt.pic", 4, 4 + LIGHT)
    text(page, "txtMsg01", 48, 96, 420, 40, label, MUTED, 120, txt="Pengisian dijeda")
    text(page, "txtMsg02", 48, 158, 420, 124, heading, TEXT, 120, txt="Lanjutkan\r\npengisian?", ycen=0, wrap=1)
    button = dict(sta=2, style=0, borderw=0, font=label, txt_maxl=10)
    page.add("button", "btnConfirmNo", x=48, y=343, w=174, h=65, pic=1, pic2=5, pco=TEXT, pco2=TEXT, txt="Tidak",
             events={"press": "printh 30\nprinth 0A\npage 0"}, **button)
    page.add("button", "btnConfirmYes", x=238, y=343, w=202, h=65, pic=2, pic2=6, pco=BG, pco2=BG, txt="Ya",
             events={"press": "printh 31\nprinth 0A\npage 0"}, **button)
    for name, pic, pic2, color in (("btnConfirmNo", 1, 5, TEXT), ("btnConfirmYes", 2, 6, BG)):
        themed(page, f"{name}.pic", pic, pic + LIGHT)
        themed(page, f"{name}.pic2", pic2, pic2 + LIGHT)
        themed(page, f"{name}.pco", color, LIGHT_COLOR[color])
        themed(page, f"{name}.pco2", color, LIGHT_COLOR[color])
    header(page)

    # ── 2 and 3: status screens (label, headline, instruction, artwork) ──
    for name in ("page_form_ii", "page_form_iii"):
        page = new_page(name)
        text(page, "txtMsg01", 48, 58, 420, 78, label, MUTED, 150, ycen=2, wrap=1)
        text(page, "txtMsg02", 48, 152, 420, 180, heading, TEXT, 150, ycen=0, wrap=1)
        text(page, "txtMsg03", 48, 346, 420, 96, body, TEXT, 120, ycen=0, wrap=1)
        picture(page, "p1", 476, 84, 284, 304, 16)
        header(page)
        for var in ("vWord", "vLine", "vTry", "vOut"):
            page.add("variable", var, sta=1, txt="", txt_maxl=150)
        for var in ("vSeen1", "vSeen2", "vSeen3"):  # global like the texts, or a revisit would re-wrap them
            page.add("variable", var, sta=1, txt="", txt_maxl=150, vscope=1)
        page.add("variable", "vI", sta=0, val=0)
        page.add("timer", "tmWrap", tim=50, en=1, events={"timer": "\n".join(
            word_wrap(obj, f"vSeen{n}", limit) for n, (obj, limit) in enumerate(WRAP.items(), 1))})

    # ── 4: dispensing ────────────────────────────────────────────────────
    page = new_page("page_from_iv", vscope=0)
    picture(page, "p1", 0, 0, 8, 8, 17)  # the firmware toggles it 17/12 on each step; kept invisible
    picture(page, "pFill", 476, 84, 284, 304, PIC_FILL_0, vscope=0)
    themed(page, "pFill.pic", PIC_FILL_0, PIC_FILL_0 + LIGHT)
    text(page, "txtMsg01", 48, 60, 8, 8, clock_font, TEXT, 150)
    text(page, "txtMsg02", 48, 96, 420, 40, label, MUTED, 150, txt="Sedang Mengalirkan Air")
    text(page, "txtProgress", 43, 146, 425, 132, big, TEXT, 4, txt="0%", vscope=0)
    page.add("progress", "ProgBar01", x=48, y=285, w=392, h=8, sta=0, val=0, bco=CARD, pco=GREEN)
    themed(page, "ProgBar01.bco", CARD, LIGHT_COLOR[CARD])
    themed(page, "ProgBar01.pco", GREEN, LIGHT_COLOR[GREEN])
    text(page, "txtMsg03", 48, 350, 420, 72, body, TEXT, 120, txt="Jangan Dipindah Tunggu Hingga Selesai",
         ycen=0, wrap=1)
    header(page)
    page.add("variable", "vLast", sta=0, val=255)
    page.add("timer", "tmFill", tim=100, en=1, events={"timer": "\n".join([
        "if(ProgBar01.val!=vLast.val)",
        "{",
        "  vLast.val=ProgBar01.val",
        f"  pFill.pic=vLast.val/5+{PIC_FILL_0}",
        "  covx vLast.val,txtProgress.txt,0,0",
        '  txtProgress.txt+="%"',
        # the firmware sends pure red/yellow/green just before val; same bands, design colours
        if_light([f"pFill.pic=pFill.pic+{LIGHT}", *bar_colors(*(LIGHT_COLOR[c] for c in (GREEN, AMBER, CORAL)))],
                 bar_colors(GREEN, AMBER, CORAL)),
        "}",
    ])})
    # Repaint on every page load (the Teensy firmware also forces .pco to white at boot),
    # and keep following the theme for pictures the MCU changes afterwards.
    for page in p.pages:
        entries = themes[page.name]
        remap = [c.name for c in page.components if c.name in ("p1", "pWifi")]
        page.components[0].events["codesload"] = "\n".join([
            if_light([f"{attr}={light}" for attr, _, light in entries], [f"{attr}={dark}" for attr, dark, _ in entries]),
            follow_theme(remap)])
        page.add("timer", "tmTheme", tim=50, en=1, events={"timer": follow_theme(remap)})
    return p


if __name__ == "__main__":
    (HERE / "out").mkdir(exist_ok=True)
    print(build().save(str(HERE / "out" / "GUI_Fullfill_V6.HMI")))
