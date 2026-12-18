"""The scenes in web/art/scenes are what web/art/character.py makes of web/art/source."""
import pathlib
import subprocess
import sys
import tempfile
import unittest

ART = pathlib.Path(__file__).resolve().parents[2] / "web" / "art"


class Scenes(unittest.TestCase):
    def test_committed_scenes_are_up_to_date(self):
        with tempfile.TemporaryDirectory() as out:
            subprocess.run([sys.executable, "-I", str(ART / "character.py"), out], check=True)
            made = sorted(p.relative_to(out).as_posix() for p in pathlib.Path(out).rglob("*.svg"))
            kept = sorted(p.relative_to(ART / "scenes").as_posix() for p in (ART / "scenes").rglob("*.svg"))
            self.assertEqual(made, kept)
            self.assertEqual(len(made), 26)  # 13 states, dark and light
            for name in made:
                self.assertEqual((pathlib.Path(out) / name).read_text(), (ART / "scenes" / name).read_text(), name)

    def test_every_scene_has_one_person(self):
        for svg in (ART / "scenes").rglob("*.svg"):
            self.assertEqual(svg.read_text().count('<g id="person">'), 1, svg.name)


if __name__ == "__main__":
    unittest.main()
