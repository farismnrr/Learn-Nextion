import sys, struct
from PIL import Image
from cli_anything.nextion.core import hmi, zifont
path, out = sys.argv[1], sys.argv[2]
proj = hmi.load(path)
raw = open(path, "rb").read()
fonts = {}
for e in proj.entries:
    if e.name.endswith(".zi"):
        fonts[int(e.name.split(".")[0])] = zifont.read_zi(raw[e.start:e.start + e.size])
def c565(v):
    return (((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31)
def draw_text(img, a, txt, color, bg):
    f = fonts.get(a.get("font", 0))
    if not f or not txt: return
    gl = [f["glyphs"].get(b, (0, [])) for b in txt.encode("latin-1")]
    tw = sum(g[0] for g in gl); H = f["height"]
    x0 = a["x"] + {0: 0, 1: (a["w"] - tw) // 2, 2: a["w"] - tw}[a.get("xcen", 1)]
    y0 = a["y"] + {0: 0, 1: (a["h"] - H) // 2, 2: a["h"] - H}[a.get("ycen", 1)]
    fg = c565(color); bgc = c565(bg)
    for w, px in gl:
        for i, v in enumerate(px):
            if v:
                X, Y = x0 + i % w, y0 + i // w
                if a["x"] <= X < a["x"] + a["w"] and a["y"] <= Y < a["y"] + a["h"]:
                    t = v / 7
                    img.putpixel((X, Y), tuple(int(bgc[k] * (1 - t) + fg[k] * t) for k in range(3)))
        x0 += w
def render(page, overrides):
    W, H = 800, 480
    img = Image.new("RGB", (W, H), c565(page.components[0].attributes["bco"]))
    for c in page.components[1:]:
        a = dict(c.attributes); a.update(overrides.get(c.name, {}))
        if "x" not in a: continue
        bg = a.get("bco", 0)
        for X in range(a["x"], a["x"] + a["w"]):
            for Y in range(a["y"], a["y"] + a["h"]):
                img.putpixel((X, Y), c565(bg))
        txt = str(a.get("val", "")) if c.type_code == 54 else a.get("txt", "")
        draw_text(img, a, txt, a.get("pco", 65535), bg)
    return img
sel = {"cCold": {"bco": 8518}, "lCold": {"bco": 8518, "pco": 61310}, "tCold": {"bco": 8518}, "uCold": {"bco": 17887},
       "cHot": {"bco": 4292}, "lHot": {"bco": 4292}, "tHot": {"bco": 4292}, "uHot": {"bco": 4292},
       "cNorm": {"bco": 4292}, "lNorm": {"bco": 4292}, "tNorm": {"bco": 4292}, "uNorm": {"bco": 4292},
       "b250": {"bco": 61310, "pco": 2178}}
a = render(proj.page("home"), {}); b = render(proj.page("pour"), {"nMl": {"val": 180}})
sheet = Image.new("RGB", (800, 980), (40, 40, 40)); sheet.paste(a, (0, 0)); sheet.paste(b, (0, 500))
sheet.save(out); print(out)
