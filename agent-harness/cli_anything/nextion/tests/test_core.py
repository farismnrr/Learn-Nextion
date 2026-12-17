"""Unit tests: protocol, HMI parser (synthetic files), session. No hardware needed."""

import json
import os
import struct

import pytest

from cli_anything.nextion.core import hmi, protocol as P
from cli_anything.nextion.core.session import Session
from cli_anything.nextion.tests import hmi_builder

T = P.TERM


# ── protocol ─────────────────────────────────────────────────────────────

class TestEncoding:
    def test_encode_appends_terminator(self):
        assert P.encode("page 1") == b"page 1\xff\xff\xff"

    def test_encode_rejects_ff(self):
        with pytest.raises(ValueError):
            P.encode("t0.txt=\"\xff\"")

    def test_quote_escapes(self):
        assert P.quote('a"b\\c\nd') == '"a\\"b\\\\c\\rd"'

    def test_assign_int_and_text(self):
        assert P.assign("n0.val", 42) == "n0.val=42"
        assert P.assign("n0.val", True) == "n0.val=1"
        assert P.assign("t0.txt", "hi") == 't0.txt="hi"'

    def test_parse_value(self):
        assert P.parse_value("42") == 42
        assert P.parse_value("0x10") == 16
        assert P.parse_value('"42"') == "42"
        assert P.parse_value("hello") == "hello"

    def test_upload_command(self):
        assert P.upload_command(1000, 115200) == "whmi-wris 1000,115200,1"
        assert P.upload_command(1000, 9600, resume=False) == "whmi-wri 1000,9600,1"
        with pytest.raises(ValueError):
            P.upload_command(0, 9600)


class TestFrames:
    def test_number_with_ff_payload(self):
        buf = b"\x71" + struct.pack("<i", -1) + T
        frames, rest = P.split_frames(buf)
        assert rest == b""
        assert P.decode_frame(frames[0]) == {"kind": "number", "value": -1}

    def test_partial_buffer_kept(self):
        frames, rest = P.split_frames(b"\x70abc\xff\xff")
        assert frames == [] and rest == b"\x70abc\xff\xff"

    def test_mixed_stream(self):
        buf = b"\x65\x00\x02\x01" + T + b"\x66\x01" + T + b"\x1a" + T + b"\x70hi" + T
        frames, rest = P.split_frames(buf)
        kinds = [P.decode_frame(f)["kind"] for f in frames]
        assert kinds == ["touch", "page", "return", "string"] and rest == b""

    def test_touch_decode(self):
        assert P.decode_frame(b"\x65\x01\x03\x00") == {"kind": "touch", "page": 1, "component": 3,
                                                        "action": "release"}

    def test_touch_xy_decode(self):
        d = P.decode_frame(b"\x67\x01\x2c\x00\x64\x01")
        assert d == {"kind": "touch_xy", "x": 300, "y": 100, "action": "press"}

    def test_return_codes(self):
        assert P.decode_frame(b"\x01")["ok"] is True
        d = P.decode_frame(b"\x1a")
        assert d["status"] == "invalid_variable_name_or_attribute" and d["ok"] is False
        with pytest.raises(P.ProtocolError):
            P.check_return(d)

    def test_startup_and_ready(self):
        frames, _ = P.split_frames(b"\x00\x00\x00" + T + b"\x88" + T)
        assert [P.decode_frame(f)["kind"] for f in frames] == ["startup", "ready"]

    def test_comok(self):
        d = P.decode_frame(b"comok 1,30614-0,NX4827T043_011R,142,61488,D264B8204F0E1828,16777216")
        assert d["kind"] == "connect" and d["model"] == "NX4827T043_011R"
        assert d["touch"] is True and d["firmware"] == 142 and d["flash_size"] == 16777216


# ── HMI parser ───────────────────────────────────────────────────────────

@pytest.fixture
def sample(tmp_path):
    return hmi.load(hmi_builder.sample_project(str(tmp_path / "sample.HMI")))


class TestHMI:
    def test_info(self, sample):
        info = sample.info()
        assert info["model"] == "NX4827T043_011"
        assert info["pages"] == 2 and info["components"] == 6
        assert info["entries"] == {"s": 1, "pa": 2, "HMI": 1}  # deleted entry ignored

    def test_page_lookup(self, sample):
        assert sample.page("page1").index == 1
        assert sample.page("0").name == "page0"
        with pytest.raises(hmi.HMIError):
            sample.page("nope")

    def test_component_lookup_and_attrs(self, sample):
        t0 = sample.page("page0").component("t0")
        assert t0.type_name == "Text" and t0.attributes["txt"] == "Temperature"
        assert (t0.attributes["x"], t0.attributes["w"]) == (10, 200)
        assert sample.page("page0").component("3").name == "n0"
        with pytest.raises(hmi.HMIError):
            sample.page("page0").component("zz")

    def test_variable_string_type(self, sample):
        assert sample.page("page1").component("va0").type_name == "Variable (string)"

    def test_events(self, sample):
        b0 = sample.page("page0").component("b0")
        assert b0.events == {"release": "page page1"}
        tm0 = sample.page("page1").component("tm0")
        assert "n1.val++" in tm0.events["timer"] and tm0.attributes["tim"] == 500

    def test_search(self, sample):
        hits = hmi.search_code(sample, "PAGE")
        where = {(h["component"], h["event"]) for h in hits}
        assert ("Program.s", "program") in where and ("b0", "release") in where
        assert hmi.search_code(sample, "PAGE", ignore_case=False) == []

    def test_export_text(self, sample):
        text = hmi.export_text(sample)
        for needle in ("Page 1: page1", "[2] Button b0 @(10,80) 100x50", "on timer:", "baud=115200"):
            assert needle in text

    def test_all_code_blocks(self, sample):
        blocks = hmi.all_code(sample)
        assert len(blocks) == 4  # Program.s + page0 postinit + b0 release + tm0 timer

    @pytest.mark.parametrize("payload", [b"", b"\x01\x02", os.urandom(200), struct.pack("<I", 1) + b"\x00" * 28])
    def test_rejects_non_hmi(self, tmp_path, payload):
        p = tmp_path / "bad.HMI"
        p.write_bytes(payload)
        with pytest.raises(hmi.HMIError):
            hmi.load(str(p))

    def test_missing_file(self):
        with pytest.raises(hmi.HMIError):
            hmi.load("/nonexistent/x.HMI")


# ── session ──────────────────────────────────────────────────────────────

class TestSession:
    def test_defaults(self, tmp_path):
        s = Session(str(tmp_path / "s.json"))
        assert s.get("baud") == 9600 and s.get("port") is None and not s._modified

    def test_roundtrip(self, tmp_path):
        path = str(tmp_path / "sub" / "s.json")
        s = Session(path)
        s.set("port", "/dev/ttyUSB0")
        s.set("baud", "115200")
        s.save()
        assert json.load(open(path))["baud"] == 115200
        assert Session(path).get("port") == "/dev/ttyUSB0"

    def test_validation(self, tmp_path):
        s = Session(str(tmp_path / "s.json"))
        with pytest.raises(KeyError):
            s.set("color", "red")
        with pytest.raises(ValueError):
            s.set("baud", 0)

    def test_unchanged_not_modified(self, tmp_path):
        s = Session(str(tmp_path / "s.json"))
        assert s.set("baud", 9600)["changed"] is False and not s._modified

    def test_undo(self, tmp_path):
        s = Session(str(tmp_path / "s.json"))
        s.set("port", "a")
        s.set("port", "b")
        assert s.undo()["new"] == "b" and s.get("port") == "a"
        s.undo()
        assert s.get("port") is None and s.undo() is None

    def test_clear_and_corrupt(self, tmp_path):
        path = tmp_path / "s.json"
        s = Session(str(path))
        s.set("port", "x")
        s.clear()
        assert s.get("port") is None
        path.write_text("{broken")
        with pytest.raises(ValueError):
            Session(str(path))


# ── HMI writer + .zi fonts ───────────────────────────────────────────────

import random

from cli_anything.nextion.core import hmi_writer as W
from cli_anything.nextion.core import zifont
from cli_anything.nextion.core import checksum


class TestZiFont:
    def test_glyph_roundtrip_random(self):
        rnd = random.Random(1)
        for _ in range(300):
            px = [rnd.choice([0, 0, 0, 7, 7, 1, 4, 6]) for _ in range(rnd.randint(1, 500))]
            assert zifont.decode_glyph(zifont.encode_glyph(px)) == px

    def test_long_runs(self):
        px = [0] * 100 + [7] * 70 + [3] + [0] * 5 + [7, 7] + [5]
        assert zifont.decode_glyph(zifont.encode_glyph(px)) == px

    def test_bw_decode(self):
        # 0x01 marker: 2 transparent + 3 opaque, then 1 transparent + 2 opaque (11 www bbb)
        assert zifont.decode_glyph(bytes([0x01, 0x82, 0xCA])) == [0, 0, 7, 7, 7, 0, 7, 7]

    def test_build_and_read(self):
        glyphs = [(cp, 3, [cp % 8] * 6) for cp in range(0x20, 0x100)]
        blob = zifont.build_zi("Test_2", 2, glyphs)
        f = zifont.read_zi(blob)
        assert (f["name"], f["encoding"], f["height"], f["count"], f["version"]) == \
               ("Test_2", "iso-8859-1", 2, 224, 6)
        assert f["glyphs"][0x41] == (3, [0x41 % 8] * 6)

    def test_bad_glyph_size(self):
        with pytest.raises(ValueError):
            zifont.build_zi("x", 4, [(0x20, 2, [0] * 3)])


class TestWriter:
    def _project(self):
        p = W.Project("NX8048T050_011", "page 0")
        p.add_font(zifont.build_zi("F", 2, [(cp, 1, [0, 7]) for cp in range(0x20, 0x100)]))
        home = p.add_page("home", bco=W.rgb565("#0E1116"), events={"postinit": "tm0.en=1"})
        home.add("text", "t0", x=10, y=20, w=100, h=30, txt="Héllo", txt_maxl=20, vscope=1,
                 events={"release": "page 1\nprinth 55"})
        home.add("button", "b0", x=5, y=60, w=80, h=40, txt="Go", bco=123, bco2=456)
        home.add("number", "n0", x=5, y=110, w=80, h=40, val=-7)
        home.add("variable", "va0", sta=1, txt="abc")
        home.add("timer", "tm0", tim=50, events={"timer": "tm0.en=0"})
        p.add_page("second")
        return p

    def test_roundtrip_through_parser(self, tmp_path):
        path = str(tmp_path / "w.HMI")
        info = self._project().save(path)
        assert info["pages"] == 2 and info["components"] == 5
        proj = hmi.load(path)
        assert proj.model == "NX8048T050_011" and proj.info()["entries"]["zi"] == 1
        home = proj.page("home")
        t0 = home.component("t0")
        assert t0.type_name == "Text" and t0.attributes["txt"] == "Héllo"
        assert (t0.attributes["endx"], t0.attributes["endy"], t0.attributes["vscope"]) == (109, 49, 1)
        assert t0.events == {"release": "page 1\nprinth 55"}
        assert home.component("n0").attributes["val"] == (-7) & 0xFFFFFFFF
        assert home.component("va0").type_name == "Variable (string)"
        assert home.components[0].events == {"postinit": "tm0.en=1"}
        assert home.component("tm0").events == {"timer": "tm0.en=0"}
        assert proj.page("second").components[0].attributes["w"] == 800

    def test_layout_matches_editor(self, tmp_path):
        raw = self._project().to_bytes()
        assert len(raw) > W.TABLE_RESERVED
        (count,) = struct.unpack_from("<I", raw, 0)
        names = [raw[4 + i * 28:4 + i * 28 + 16].rstrip(b"\0") for i in range(count)]
        assert names == [b"Program.s", b"0.zi", b"0.pa", b"1.pa", b"main.HMI"]
        start, size = struct.unpack_from("<II", raw, 4 + 4 * 28 + 16)
        main = raw[start:start + size]
        assert main[4:16] == b"\x60\x00\x00\x00\x01\x44\x21\x00\x00\x03\x4f\x00"
        assert main[96:112] == b"zi".ljust(8, b"\0") + b"0.zi".ljust(8, b"\0")

    def test_checksums_valid(self):
        raw = self._project().to_bytes()
        (count,) = struct.unpack_from("<I", raw, 0)
        end = 4 + 28 * count
        assert checksum.directory_checksum(raw[:end]) == struct.unpack_from("<I", raw, end)[0]
        assert raw[:end + 4] == raw[W.TABLE_MIRROR:W.TABLE_MIRROR + end + 4]
        assert raw[0x6FFFF8:0x700000] == b"ver21234" and raw[0x380000:0x380004] == b"\xff" * 4
        checked = 0
        for i in range(count):
            name, start, size = struct.unpack_from("<16sII", raw, 4 + i * 28)
            blob, name = raw[start:start + size], name.rstrip(b"\0")
            stored = struct.unpack_from("<I", blob, 0)[0]
            if name.endswith(b".pa"):
                assert checksum.page_checksum(blob) == stored
                checked += 1
            elif name == b"main.HMI":
                assert checksum.main_checksum(blob) == stored
                checked += 1
        assert checked == 3

    @pytest.mark.skipif(not os.environ.get("NEXTION_TEST_HMI"), reason="set NEXTION_TEST_HMI")
    def test_checksums_match_editor_file(self):
        raw = open(os.environ["NEXTION_TEST_HMI"], "rb").read()
        (count,) = struct.unpack_from("<I", raw, 0)
        end = 4 + 28 * count
        assert checksum.directory_checksum(raw[:end]) == struct.unpack_from("<I", raw, end)[0]
        for i in range(count):
            name, start, size, deleted = struct.unpack_from("<16sII?", raw, 4 + i * 28)
            blob, name = raw[start:start + size], name.rstrip(b"\0")
            if deleted:
                continue
            if name.endswith(b".pa"):
                assert checksum.page_checksum(blob) == struct.unpack_from("<I", blob, 0)[0]
            elif name == b"main.HMI":
                assert checksum.main_checksum(blob) == struct.unpack_from("<I", blob, 0)[0]

    def test_validation(self):
        p = W.Project("NX8048T050_011", "")
        page = p.add_page("home")
        with pytest.raises(ValueError):
            page.add("slider", "s0", x=0, y=0, w=1, h=1)
        with pytest.raises(ValueError):
            page.add("text", "bad name", x=0, y=0, w=1, h=1)
        with pytest.raises(ValueError):
            page.add("text", "t1", x=0, y=0, w=1)
        with pytest.raises(ValueError):
            page.add("text", "t2", x=0, y=0, w=1, h=1, events={"timer": "x"})
        with pytest.raises(ValueError):
            p.add_page("home")
        with pytest.raises(ValueError):
            W.Project("NX9999", "")

    def test_rgb565(self):
        assert W.rgb565("#FFFFFF") == 0xFFFF and W.rgb565("#000000") == 0
        assert W.rgb565("#FF0000") == 0xF800 and W.rgb565("#00FF00") == 0x07E0

    def test_intelligent_profile(self):
        raw = W.Project("NX8048P050_011", "page 0")
        raw.add_page("home")
        assert raw.profile == W.INTELLIGENT_PROFILE
        assert W.Project("NX8048T050_011", "").profile == W.BASIC_PROFILE
        data = raw.to_bytes()
        (count,) = struct.unpack_from("<I", data, 0)
        start, size = struct.unpack_from("<II", data, 4 + (count - 1) * 28 + 16)
        main = data[start:start + size]
        assert main[8:12] == b"\x01\x44\x21\x03" and checksum.main_checksum(main) == struct.unpack_from("<I", main)[0]

    def test_pictures_and_progress(self, tmp_path):
        # Stand-ins for the editor's N.is / N.i sections: only the header bytes are checked.
        pairs = [(b"\x0a\x64\x01\x01source%d" % n, b"\x04\x64\x01preview%d" % n) for n in range(12)]
        p = W.Project("NX8048P050_011", "page 0")
        assert [p.add_picture(*pair) for pair in pairs] == list(range(12))
        page = p.add_page("home")
        page.add("picture", "p0", x=1, y=2, w=3, h=4, pic=11)
        page.add("progress", "j0", x=0, y=0, w=100, h=8, val=65)
        path = str(tmp_path / "pic.HMI")
        info = p.save(path)
        assert info["pictures"] == 12
        assert W.extract_pictures(path) == pairs  # ordered by picture ID, not by name ("10" < "2")
        home = hmi.load(path).page("home")
        assert home.component("p0").attributes["pic"] == 11
        assert home.component("j0").attributes["val"] == 65
        with pytest.raises(ValueError):
            p.add_picture(b"not a picture", b"nor this")


def test_font_unit_suffix_glyph():
    import pathlib

    pytest.importorskip("PIL")
    from cli_anything.nextion.core import zifont

    ttf = str(pathlib.Path(__file__).resolve().parents[3] / "examples" / "fonts" / "Inter-Regular.ttf")
    plain = zifont.read_zi(zifont.render_ttf(ttf, 40, "f"))
    suffixed = zifont.read_zi(zifont.render_ttf(ttf, 40, "f", extra={"~": (ttf, " ml", 20, 0.7)}))
    width = lambda font, ch: font["glyphs"][ord(ch)][0]
    assert width(suffixed, "~") > width(plain, "~")
    assert width(suffixed, "1") == width(plain, "1")
