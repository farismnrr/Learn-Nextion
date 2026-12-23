import contextlib
import gzip
import io
import pathlib
import shutil
import sys
import unittest
from unittest import mock

from scripts import Env, PROJECT, run, scratch


class BuildPage(unittest.TestCase):
    def setUp(self):
        self.tmp = scratch(self)
        shutil.copytree(PROJECT / "web", self.tmp / "web", ignore=shutil.ignore_patterns("node_modules", "coverage"))
        (self.tmp / "src").mkdir()
        self.header = self.tmp / "src" / "web_page.h"

    def build(self, *args, env=True):
        with mock.patch.object(sys, "argv", ["build.py", *args]), contextlib.redirect_stdout(io.StringIO()):
            return run("web/build.py", self.tmp, Env(self.tmp) if env else None)

    def served(self):
        text = self.header.read_text()
        numbers = text[text.index("PROGMEM = {") + len("PROGMEM = {"):text.rindex("}")]
        return gzip.decompress(bytes(int(n) for n in numbers.split(","))).decode()

    def test_the_header_holds_the_whole_page_with_nothing_left_to_fill_in(self):
        self.build()
        page = self.served()
        self.assertNotIn("{{", page)
        self.assertIn((self.tmp / "web" / "src" / "console.js").read_text(), page)
        self.assertIn("data:image/png;base64,", page)
        self.assertRegex(self.header.read_text(), r'WEB_PAGE_ETAG\[\] = "\\"[0-9a-f]{16}\\""')

    def test_an_unchanged_page_is_not_written_again(self):
        self.build()
        first = self.header.stat().st_mtime_ns
        self.build(env=False)  # by hand
        self.assertEqual(first, self.header.stat().st_mtime_ns)

    def test_a_changed_page_gets_a_new_tag(self):
        self.build()
        tag = self.header.read_text().split("WEB_PAGE_ETAG[] = ")[1].split(";")[0]
        script = self.tmp / "web" / "src" / "console.js"
        script.write_text(script.read_text() + "// changed\n")
        self.build()
        self.assertNotIn(tag, self.header.read_text())

    def test_the_plain_page_can_be_written_for_the_tests(self):
        target = self.tmp / "page.html"
        self.build("--html", str(target))
        self.assertTrue(target.read_text().startswith("<!"))
        self.assertFalse(self.header.exists())

    def test_a_placeholder_that_is_missing_or_doubled_stops_the_build(self):
        index = self.tmp / "web" / "src" / "index.html"
        index.write_text(index.read_text() + "{{CSS}}")
        with self.assertRaisesRegex(AssertionError, "must appear once"):
            self.build()

    def test_a_scene_missing_a_part_stops_the_build(self):
        names = self.build()
        self.assertEqual(names["_group_end"]("<g><g></g></g>tail", 0), len("<g><g></g></g>"))
        with self.assertRaisesRegex(AssertionError, "unbalanced"):
            names["_group_end"]("<g><g></g>", 0)

    def test_the_small_screen_carries_the_qr_and_every_picture_it_draws(self):
        self.build()
        page = self.served()
        for name in ("bg", "orb", "ready", "paused", "quota", "weighing", "complete", "alert", "pending"):
            self.assertIn(f'"{name}":"data:image/webp;base64,', page)
        self.assertNotIn('"qr":', page)


if __name__ == "__main__":
    unittest.main()
