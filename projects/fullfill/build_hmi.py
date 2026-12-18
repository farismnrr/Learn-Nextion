"""FullFill V7 — Nextion 5" Intelligent (NX8048P050_011, 800x480), light and dark.

    ../../agent-harness/.venv/bin/python build_hmi.py

Writes out/GUI_Fullfill_V7.HMI in the style of the fullfill_nextion_v7_dual_theme
design, as a drop-in replacement for gui/GUI_Fullfill_Dark-theme-v0443.HMI: page
order, component names, picture IDs and button events match what FullFIll_Teensy
(branch prod_02_02_049) sends, so the firmware needs no change.

Pages: 0 page_ready, 1 page_confirm, 2 page_form_ii, 3 page_form_iii,
       4 page_from_iv (dispensing), 5 page_pay (the QR code to pay; ESP32 only).

The Teensy sends whole sentences. The txtMsg components only receive them (they
sit under the background, hidden); a timer lays them out as the design's label,
big number + unit, heading and body texts.

Theme: the sun/moon button on page_ready flips the global `light`, stores it in
the display's EEPROM and sends "L" or "D" + LF. The HMI repaints itself, so the
MCU does not need to know: picture N has its light twin at N + 45, and a timer
moves whatever dark ID the MCU sends to that twin. The button is only on the
ready page, so the theme cannot change during a transaction.

On the dispensing page the firmware only sends ProgBar01.val. A timer mirrors
that value into txtProgress and picks the matching water frame; it never
invents progress.
"""

import math
import pathlib

from PIL import ImageFont

from cli_anything.nextion.core import zifont
from cli_anything.nextion.core.hmi_writer import Project, rgb565

HERE = pathlib.Path(__file__).resolve().parent


def color(dark, light):
    return rgb565(dark), rgb565(light)


# (dark, light) pairs from the design package.
BG = color("#08090B", "#F5F7FA")
CARD = color("#1B1F24", "#DFE8EE")
TEXT = color("#F5F7FA", "#152A3B")
MUTED = color("#A7B0B7", "#526575")
ON_PRIMARY = color("#08090B", "#FFFFFF")
GREEN = color("#40D99A", "#168457")
AMBER = color("#E6BA6B", "#B7791F")
CORAL = color("#E46D70", "#D04449")

# Picture IDs. NextionTheme.h DARK_THEME fixes 0, 13, 15-22 and the dispensing
# code toggles p1 between 17 and 12; "px1" is an invisible filler.
PICTURES = {
    0: "bg", 1: "btn_no", 2: "btn_yes", 3: "px1", 4: "art_paused", 5: "btn_no_down", 6: "btn_yes_down",
    7: "px1", 8: "px1", 9: "px1", 10: "px1", 11: "px1", 12: "px1",
    13: "art_wifi_down", 14: "art_weighing", 15: "art_complete", 16: "art_ready", 17: "px1",
    18: "wifi_off", 19: "wifi_on", 20: "art_quota", 21: "art_alert", 22: "art_pending",
    **{23 + i: f"fill_{i * 5:03d}" for i in range(21)},
    44: "theme_toggle", 45: "qr",
}
PIC_WEIGHING, PIC_FILL_0, PIC_TOGGLE, PIC_QR = 14, 23, 44, 45
LIGHT = len(PICTURES)  # 46: offset from a dark picture to its light twin (the ESP32 firmware has it too: Nextion::LIGHT_PICTURES)
PICTURES.update({i + LIGHT: f"light_{PICTURES[i]}" for i in range(LIGHT)})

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

# Sentences the Teensy sends that get their own layout.
QUOTA_PREFIX = "Kuota Air Anda yang Tersedia"
USED_PREFIX = "Pemakaian Air Anda"
WEIGHING = "Silakan menunggu, sedang proses penimbangan"
# Characters per line that keep a message inside the 422 px column.
WRAP_LABEL, WRAP_HEAD, WRAP_BODY = 34, 17, 40


def when(condition, then, otherwise=None):
    lines = [f"if({condition})", "{", *("  " + l for l in then), "}"]
    if otherwise:
        lines[-1] = "}else"
        lines += ["{", *("  " + l for l in otherwise), "}"]
    return lines


def themed_lines(light_lines, dark_lines):
    return when("light==1", light_lines, dark_lines)


def wrap(src, dst, limit):
    """Copy src.txt to dst.txt, breaking at spaces (isbr alone breaks mid-word)."""
    return [
        'vOut.txt=""',
        'vLine.txt=""',
        "vI.val=0",
        f'spstr {src}.txt,vWord.txt," ",vI.val',
        'while(vWord.txt!="")',
        "{",
        "  vTry.txt=vLine.txt",
        *("  " + l for l in when('vTry.txt!=""', ['vTry.txt+=" "'])),
        "  vTry.txt+=vWord.txt",
        "  strlen vTry.txt,sys0",
        *("  " + l for l in when('vLine.txt==""', ["sys0=0"])),
        *("  " + l for l in when(f"sys0>{limit}", ["vOut.txt+=vLine.txt", r'vOut.txt+="\r"', "vLine.txt=vWord.txt"],
                                 ["vLine.txt=vTry.txt"])),
        "  vI.val++",
        f'  spstr {src}.txt,vWord.txt," ",vI.val',
        "}",
        "vOut.txt+=vLine.txt",
        f"{dst}.txt=vOut.txt",
    ]


def follow_theme(objects):
    """Move picture IDs sent by the MCU to the twin of the current theme."""
    return themed_lines(
        [l for obj in objects for l in when(f"{obj}.pic<{LIGHT}", [f"{obj}.pic={obj}.pic+{LIGHT}"])],
        [l for obj in objects for l in when(f"{obj}.pic>={LIGHT}", [f"{obj}.pic={obj}.pic-{LIGHT}"])])


def show_number():
    """vValue as the big number with its unit; very long values fall back to the heading font."""
    return ["strlen vValue.txt,sys0",
            *when("sys0>8", ["vis vHead,1", "vHead.txt=vValue.txt", 'vHead.txt+=" ml"'],
                  ["vis vNum,1", "vNum.txt=vValue.txt", 'vNum.txt+="~"'])]


def render_messages():
    """Lay the three sentences out; runs when any of them changed.

    These boxes overlap, and the display repaints whatever lies above a component
    it redraws, so the ones a screen does not use stay hidden.
    """
    views = ("vLabel", "vHead", "vNum", "vDetail", "vBody", "vBody2")
    return [
        "vKey.txt=txtMsg01.txt",
        'vKey.txt+="|"',
        "vKey.txt+=txtMsg02.txt",
        'vKey.txt+="|"',
        "vKey.txt+=txtMsg03.txt",
        *when("vKey.txt!=vSeen.txt", [
            "vSeen.txt=vKey.txt",
            *(f'{v}.txt=""' for v in views),
            *(f"vis {v},0" for v in ("vHead", "vNum", "vDetail", "vBody2")),
            *themed_lines([f"vLabel.pco={MUTED[1]}"], [f"vLabel.pco={MUTED[0]}"]),
            "vMode.val=0",
            'spstr txtMsg02.txt,vTry.txt,": ",0',
            'spstr txtMsg02.txt,vWord.txt,": ",1',
            'spstr vWord.txt,vValue.txt," ",0',
            *when(f'vTry.txt=="{QUOTA_PREFIX}"', ["vMode.val=1"]),
            *when(f'vTry.txt=="{USED_PREFIX}"', ["vMode.val=2"]),
            *when(f'txtMsg01.txt=="{WEIGHING}"', ["vMode.val=3"]),
            *when("vMode.val==1", [
                *when('txtMsg01.txt=="Hallo"', ['vLabel.txt="Kuota air tersedia"'],
                      wrap("txtMsg01", "vLabel", WRAP_LABEL)),
                *show_number(),
                *when('txtMsg01.txt=="Hallo"',
                      ['vBody.txt="Gunakan sensor touchless"', "vis vBody2,1", 'vBody2.txt="untuk mengalirkan air."'],
                      wrap("txtMsg03", "vBody", WRAP_BODY)),
            ]),
            *when("vMode.val==2", [
                *themed_lines([f"vLabel.pco={GREEN[1]}"], [f"vLabel.pco={GREEN[0]}"]),
                'vLabel.txt="Transaksi selesai"',
                *show_number(),
                "vis vDetail,1",
                'vDetail.txt="Pemakaian air Anda"',
                'vBody.txt="Silakan ambil tumbler Anda."',
            ]),
            *when("vMode.val==3", [
                'vLabel.txt="Pengisian selesai"',
                "vis vHead,1",
                r'vHead.txt="Sedang\rmenimbang"',
                'vBody.txt="Jangan ambil tumbler Anda."',
                "vis vBody2,1",
                'vBody2.txt="Silakan tunggu."',
                *themed_lines([f"p1.pic={PIC_WEIGHING + LIGHT}"], [f"p1.pic={PIC_WEIGHING}"]),
            ]),
            *when("vMode.val==0", [
                "vis vHead,1",
                *when('txtMsg02.txt==""', wrap("txtMsg01", "vHead", WRAP_HEAD),
                      [*wrap("txtMsg01", "vLabel", WRAP_LABEL), *wrap("txtMsg02", "vHead", WRAP_HEAD)]),
                *wrap("txtMsg03", "vBody", WRAP_BODY),
            ]),
        ]),
    ]


def build() -> Project:
    p = Project("NX8048P050_011", PROGRAM)

    for i in range(len(PICTURES)):
        name = PICTURES[i]
        p.add_picture((HERE / "pictures" / f"{name}.is").read_bytes(), (HERE / "pictures" / f"{name}.i").read_bytes())

    def ttf(weight):
        return str(HERE / "fonts" / f"Lato-{weight}.ttf")

    fonts = {}  # name -> (index, cell height, distance from the cell top to the baseline)

    def font(key, weight, px, **kwargs):
        height = math.ceil(px * 1.2)
        data = zifont.render_ttf(ttf(weight), height, f"Lato_{weight}_{px}", size_px=px, **kwargs)
        size = px
        while sum(ImageFont.truetype(ttf(weight), size).getmetrics()) > height:
            size -= 1
        asc, desc = ImageFont.truetype(ttf(weight), size).getmetrics()
        fonts[key] = (p.add_font(data), height, (height - asc - desc) // 2 + asc)

    font("clock", "Regular", 22)
    font("body", "Regular", 23)
    font("label", "Regular", 27)
    font("bold", "Bold", 27)
    font("head", "Regular", 48)
    font("num", "Light", 91, extra={"~": (ttf("Regular"), " ml", 34, 0.7)})
    font("big", "Light", 108)

    themes = {}  # page name -> [(attribute, dark value, light value)]

    def themed(page, attr, dark, light):
        themes.setdefault(page.name, []).append((attr, dark, light))

    def text(page, name, baseline, fnt, pair, maxl=150, x=48, w=422, h=None, txt="", xcen=0, ycen=0):
        """A text whose first line sits on the design's baseline."""
        index, cell, ascent = fonts[fnt]
        h = h or cell
        y = baseline - ascent - (h - cell if ycen == 2 else 0)
        themed(page, f"{name}.picc", 0, LIGHT)
        themed(page, f"{name}.pco", *pair)
        # sta=0 crops the full-screen background, so text sits on the artwork without a box.
        page.add("text", name, x=x, y=y, w=w, h=h, font=index, pco=pair[0], txt=txt, txt_maxl=maxl, sta=0, picc=0,
                 xcen=xcen, ycen=ycen, isbr=1 if h > cell else 0, vscope=0, borderw=0)

    def picture(page, name, x, y, w, h, pic, vscope=1, **kwargs):
        page.add("picture", name, x=x, y=y, w=w, h=h, pic=pic, vscope=vscope, **kwargs)

    def themed_picture(page, name, x, y, w, h, pic, vscope=1, **kwargs):
        picture(page, name, x, y, w, h, pic, vscope, **kwargs)
        themed(page, f"{name}.pic", pic, pic + LIGHT)

    def new_page(name, sources=(), vscope=1):
        page = p.add_page(name, bco=BG[0])
        # What the MCU writes into: added first so the background covers them, then hidden.
        for row, source in enumerate(sources):
            page.add("text", source, x=0, y=30 * row, w=40, h=28, font=fonts["clock"][0], txt="", txt_maxl=150, sta=0, picc=0,
                     vscope=1, borderw=0)
        if sources:
            page.components[0].events["codesloadend"] = "\n".join(f"vis {s},0" for s in sources)
        themed_picture(page, "mainBackground", 0, 0, 800, 480, 0, vscope=vscope)
        return page

    def variables(page, *names):
        for name in names:
            page.add("variable", name, sta=1, txt="", txt_maxl=460 if name in ("vKey", "vSeen") else 150)

    def header(page):
        """Wifi icon, and the time cut from "HH:MM Day, dd Mon yyyy" in txtPojokJamTgl."""
        picture(page, "pWifi", 724, 27, 34, 32, 19)
        text(page, "txtClock", 53, "clock", MUTED, maxl=24, x=620, w=92, xcen=2)
        variables(page, "vClockSeen", "vStamp")
        page.add("timer", "tmClock", tim=80, en=1, events={"timer": "\n".join(
            when("txtPojokJamTgl.txt!=vClockSeen.txt",
                 ["vClockSeen.txt=txtPojokJamTgl.txt", 'spstr txtPojokJamTgl.txt,vStamp.txt," ",0',
                  "txtClock.txt=vStamp.txt"]))})

    # ── 0: ready ─────────────────────────────────────────────────────────
    page = new_page("page_ready", sources=["txtAmPm"])
    text(page, "txtHariTgl", 131, "label", MUTED, maxl=40)
    text(page, "txtBoxJamTgl", 246, "big", TEXT, maxl=30, x=43, w=423)
    text(page, "txtMsgJam", 379, "body", TEXT, maxl=60, h=72)
    picture(page, "pWifi", 724, 27, 34, 32, 19)
    themed_picture(page, "pTheme", 616, 8, 96, 72, PIC_TOGGLE, events={"press": "\n".join([
        *themed_lines(["light=0", "printh 44 0A"], ["light=1", "printh 4C 0A"]),
        "wepo light,0",
        "page 0",  # reload so preinit repaints
    ])})

    # ── 1: pause confirmation ────────────────────────────────────────────
    page = new_page("page_confirm", sources=["txtMsg01", "txtMsg02", "txtPojokJamTgl"])
    themed_picture(page, "pArt", 476, 84, 284, 304, 4, vscope=0)
    text(page, "vLabel", 131, "label", MUTED, txt="Pengisian dijeda")
    text(page, "vHead", 209, "head", TEXT, txt="Lanjutkan\r\npengisian?", h=116)
    for name, x, w, pic, pic2, pair, face, label, frame in (
            ("btnConfirmNo", 48, 174, 1, 5, TEXT, "label", "Tidak", "30"),
            ("btnConfirmYes", 238, 202, 2, 6, ON_PRIMARY, "bold", "Ya", "31")):
        page.add("button", name, x=x, y=343, w=w, h=65, pic=pic, pic2=pic2, pco=pair[0], pco2=pair[0], txt=label,
                 sta=2, style=0, borderw=0, font=fonts[face][0], txt_maxl=10,
                 events={"press": f"printh {frame}\nprinth 0A\npage 0"})
        themed(page, f"{name}.pic", pic, pic + LIGHT)
        themed(page, f"{name}.pic2", pic2, pic2 + LIGHT)
        themed(page, f"{name}.pco", *pair)
        themed(page, f"{name}.pco2", *pair)
    header(page)

    # ── 2 and 3: status screens ──────────────────────────────────────────
    for name in ("page_form_ii", "page_form_iii"):
        page = new_page(name, sources=["txtMsg01", "txtMsg02", "txtMsg03", "txtPojokJamTgl"])
        picture(page, "p1", 476, 84, 284, 304, 16)
        header(page)
        text(page, "vLabel", 131, "label", MUTED, h=78, ycen=2)
        text(page, "vHead", 209, "head", TEXT, h=180)
        text(page, "vNum", 246, "num", TEXT, maxl=20, x=43, w=430)
        text(page, "vDetail", 287, "body", MUTED, maxl=40)
        text(page, "vBody", 379, "body", TEXT, h=72)
        text(page, "vBody2", 408, "body", MUTED, maxl=50)
        variables(page, "vKey", "vSeen", "vWord", "vLine", "vTry", "vOut", "vValue")
        page.add("variable", "vI", sta=0, val=0)
        page.add("variable", "vMode", sta=0, val=0)
        page.add("timer", "tmView", tim=50, en=1, events={"timer": "\n".join(render_messages())})

    # ── 4: dispensing ────────────────────────────────────────────────────
    page = new_page("page_from_iv", sources=["txtMsg01", "txtMsg02", "txtMsg03", "txtPojokJamTgl"], vscope=0)
    picture(page, "p1", 0, 0, 8, 8, 17)  # the firmware toggles it 17/12 on each step; kept invisible
    themed_picture(page, "pFill", 476, 84, 284, 304, PIC_FILL_0, vscope=0)
    text(page, "vLabel", 131, "label", MUTED, txt="Sedang mengalirkan air")
    text(page, "txtProgress", 246, "big", TEXT, maxl=4, x=43, w=423, txt="0%")
    page.add("progress", "ProgBar01", x=48, y=285, w=392, h=8, sta=0, val=0, bco=CARD[0], pco=GREEN[0])
    themed(page, "ProgBar01.bco", *CARD)
    themed(page, "ProgBar01.pco", *GREEN)
    text(page, "vBody", 379, "body", TEXT, txt="Jangan pindahkan tumbler.")
    text(page, "vBody2", 408, "body", MUTED, txt="Tunggu hingga selesai.")
    header(page)

    def bar_colors(theme):
        # the firmware sends pure red/yellow/green just before val; same bands, design colours
        return [f"ProgBar01.pco={GREEN[theme]}",
                *when("vLast.val<=75", [f"ProgBar01.pco={AMBER[theme]}"]),
                *when("vLast.val<=50", [f"ProgBar01.pco={CORAL[theme]}"])]

    page.add("variable", "vLast", sta=0, val=255)
    page.add("timer", "tmFill", tim=100, en=1, events={"timer": "\n".join(when("ProgBar01.val!=vLast.val", [
        "vLast.val=ProgBar01.val",
        f"pFill.pic=vLast.val/5+{PIC_FILL_0}",
        "covx vLast.val,txtProgress.txt,0,0",
        'txtProgress.txt+="%"',
        *themed_lines([f"pFill.pic=pFill.pic+{LIGHT}", *bar_colors(1)], bar_colors(0)),
    ]))})

    # ── 5: payment ───────────────────────────────────────────────────────
    # The ESP32 writes the four texts after `page 5`; the QR is a placeholder (make_qr.py).
    page = new_page("page_pay", sources=["txtPojokJamTgl"])
    themed_picture(page, "pQR", 476, 84, 284, 304, PIC_QR, vscope=0)
    text(page, "vLabel", 131, "label", MUTED)
    text(page, "vHead", 209, "head", TEXT, h=116)
    text(page, "vBody", 379, "body", TEXT)
    text(page, "vBody2", 408, "body", MUTED)
    header(page)

    # Set the theme on every page load, and keep following it for pictures the MCU sets afterwards.
    for page in p.pages:
        entries = themes[page.name]
        remap = [c.name for c in page.components if c.name in ("p1", "pWifi")]
        page.components[0].events["codesload"] = "\n".join([
            *themed_lines([f"{attr}={light}" for attr, _, light in entries],
                          [f"{attr}={dark}" for attr, dark, _ in entries]),
            *(follow_theme(remap) if remap else [])])
        # The Teensy also sets mainBackground.pic (dark ID). Redrawing only the background would
        # erase the texts, so reload the page: preinit picks the right one.
        watch = when("light==1", when(f"mainBackground.pic<{LIGHT}", ["page dp"]))
        page.add("timer", "tmTheme", tim=50, en=1, events={"timer": "\n".join(
            [*(follow_theme(remap) if remap else []), *watch])})
    return p


if __name__ == "__main__":
    (HERE / "out").mkdir(exist_ok=True)
    print(build().save(str(HERE / "out" / "GUI_Fullfill_V7.HMI")))
