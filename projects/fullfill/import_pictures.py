"""Harvest the editor's picture sections into pictures/<name>.{is,i}.

    python import_pictures.py <bank.HMI>

The bank is any project into which Nextion Editor imported assets/*.png and
was then saved. Each section pair is matched back to its PNG by pixels, so the
import order does not matter. Rerun only when the artwork changes.
"""

import io
import pathlib
import sys

from PIL import Image, ImageChops, ImageStat

from cli_anything.nextion.core.hmi_writer import extract_pictures

HERE = pathlib.Path(__file__).resolve().parent


def main(bank):
    sources = {p.stem: Image.open(p).convert("RGB") for p in sorted((HERE / "assets").glob("*.png"))}
    out = HERE / "pictures"
    out.mkdir(exist_ok=True)
    matched = {}
    for n, (source, preview) in enumerate(extract_pictures(bank)):
        img = Image.open(io.BytesIO(source[source.index(b"\x89PNG"):])).convert("RGB")
        scores = sorted((sum(ImageStat.Stat(ImageChops.difference(img, s)).mean), name)
                        for name, s in sources.items() if s.size == img.size)
        if not scores or scores[0][0] > 6:
            sys.exit(f"picture {n} ({img.size}) matches no asset")
        score, name = scores[0]
        (out / f"{name}.is").write_bytes(source)
        (out / f"{name}.i").write_bytes(preview)
        matched.setdefault(name, []).append(round(score, 2))
    missing = sorted(set(sources) - set(matched))
    print(f"{len(matched)} of {len(sources)} assets; max diff {max(max(v) for v in matched.values())}; missing: {missing}")


if __name__ == "__main__":
    main(sys.argv[1])
