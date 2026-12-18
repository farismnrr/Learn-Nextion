"""The QR code of the payment screen: a placeholder, not a payment.

    esp32/.venv/bin/python make_qr.py matrix                    # needs segno; writes esp32/web/art/qr.json
    ../../agent-harness/.venv/bin/python make_qr.py pictures    # needs Pillow; writes assets/qr.png, assets/light_qr.png

The payload says it is a simulation. When the real Midtrans QRIS arrives it is drawn by the
display from the string the server sends, not from a picture, and this file goes away.
"""

import json
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
PAYLOAD = "FULLFILL SIMULASI - bukan pembayaran"
MATRIX = HERE / "esp32" / "web" / "art" / "qr.json"
ART = (476, 84, 760, 388)  # the art box of the V7 screens: 284 x 304
MODULE, QUIET = 7, 2


def matrix():
    import segno

    code = segno.make(PAYLOAD, error="m", boost_error=False)
    rows = [[1 if bit else 0 for bit in row] for row in code.matrix]
    MATRIX.parent.mkdir(parents=True, exist_ok=True)
    MATRIX.write_text(json.dumps({"payload": PAYLOAD, "version": code.version, "rows": ["".join(map(str, r)) for r in rows]}) + "\n")
    print(f"version {code.version}, {len(rows)} x {len(rows)} modules")


def pictures():
    from PIL import Image, ImageDraw

    rows = json.loads(MATRIX.read_text())["rows"]
    n = len(rows)
    size = (n + 2 * QUIET) * MODULE
    themes = {"": dict(tile=(255, 255, 255), ink=(8, 9, 11)), "light_": dict(tile=(255, 255, 255), ink=(21, 42, 59))}
    for prefix, c in themes.items():
        base = Image.open(HERE / "assets" / f"{prefix}bg.png").convert("RGB").crop(ART)
        layer = Image.new("RGBA", (base.width * 4, base.height * 4), (0, 0, 0, 0))
        d = ImageDraw.Draw(layer)
        x0, y0 = (base.width - size) // 2, (base.height - size) // 2
        d.rounded_rectangle([x0 * 4, y0 * 4, (x0 + size) * 4, (y0 + size) * 4], radius=14 * 4, fill=c["tile"])
        for y, row in enumerate(rows):
            for x, bit in enumerate(row):
                if bit == "1":
                    px, py = (x0 + (QUIET + x) * MODULE) * 4, (y0 + (QUIET + y) * MODULE) * 4
                    d.rectangle([px, py, px + MODULE * 4 - 1, py + MODULE * 4 - 1], fill=c["ink"])
        out = base.convert("RGBA")
        out.alpha_composite(layer.resize(base.size, Image.LANCZOS))
        out.convert("RGB").save(HERE / "assets" / f"{prefix}qr.png", optimize=True)
        print(f"{prefix}qr.png", out.size)


if __name__ == "__main__":
    {"matrix": matrix, "pictures": pictures}[sys.argv[1]]()
