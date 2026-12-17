"""E2E tests: real HMI file, real Nextion Editor install, emulated display over a
pty, the installed CLI via subprocess, and (opt-in) a real display.

Environment:
  NEXTION_TEST_HMI   path to a real Nextion Editor project (required)
  NEXTION_PORT       serial port of a real display (enables hardware tests)
  NEXTION_BAUD       its baud rate (default 9600)
  CLI_ANYTHING_FORCE_INSTALLED=1  require the installed cli-anything-nextion
"""

import json
import os
import shutil
import subprocess
import sys

import pytest

from cli_anything.nextion.core import device as D
from cli_anything.nextion.core import hmi, protocol as P
from cli_anything.nextion.tests import hmi_builder
from cli_anything.nextion.tests.fake_nextion import FakeNextion
from cli_anything.nextion.utils import nextion_backend as backend


def _resolve_cli(name):
    force = os.environ.get("CLI_ANYTHING_FORCE_INSTALLED", "").strip() == "1"
    path = shutil.which(name)
    if path:
        print(f"[_resolve_cli] Using installed command: {path}")
        return [path]
    if force:
        raise RuntimeError(f"{name} not found in PATH. Install with: pip install -e .")
    module = name.replace("cli-anything-", "cli_anything.") + "." + name.split("-")[-1] + "_cli"
    print(f"[_resolve_cli] Falling back to: {sys.executable} -m {module}")
    return [sys.executable, "-m", module]


@pytest.fixture
def real_hmi():
    path = os.environ.get("NEXTION_TEST_HMI")
    if not path or not os.path.isfile(path):
        pytest.fail("Set NEXTION_TEST_HMI to a real .HMI project saved by Nextion Editor")
    return path


@pytest.fixture
def fake():
    with FakeNextion() as f:
        yield f


@pytest.fixture
def sample_hmi(tmp_path):
    return hmi_builder.sample_project(str(tmp_path / "sample.HMI"))


# ── real project file ────────────────────────────────────────────────────

class TestRealHMI:
    def test_parse_real_project(self, real_hmi):
        proj = hmi.load(real_hmi)
        info = proj.info()
        print(f"\n  HMI: {real_hmi} — {info['model_desc']}, {info['pages']} pages, {info['components']} comps")
        assert info["model"] != "unknown", f"unknown model CRC {info['model_crc']}"
        assert info["pages"] >= 1
        assert all(p.components and p.components[0].type_code == 121 for p in proj.pages)

    def test_real_program_s(self, real_hmi):
        proj = hmi.load(real_hmi)
        assert "page" in proj.program_s

    def test_real_export(self, real_hmi, tmp_path):
        proj = hmi.load(real_hmi)
        text = hmi.export_text(proj)
        for p in proj.pages:
            assert f"Page {p.index}: {p.name}" in text
            for c in p.components:
                assert c.name in text


# ── real Nextion Editor ──────────────────────────────────────────────────

class TestRealEditor:
    def test_locate(self):
        info = backend.editor_info()
        print(f"\n  Editor: {info['exe']}")
        assert info["exe"].endswith("Nextion Editor.exe") and info["exe_size"] > 0
        with open(info["exe"], "rb") as f:
            assert f.read(2) == b"MZ"  # a real Windows executable

    def test_tft_info(self, tmp_path):
        tft = tmp_path / "x.tft"
        tft.write_bytes(b"\x00" * 64 + b"NX4827T043_011\x00" + os.urandom(1000))
        info = backend.tft_info(str(tft))
        assert info["model"] == "NX4827T043_011" and info["size"] == 1079 and len(info["sha256"]) == 64


# ── emulated display over a pty (exercises the real serial stack) ────────

class TestEmulatedDevice:
    def test_connect(self, fake):
        with D.NextionDevice(fake.port, 9600) as d:
            info = d.connect()
        assert info["model"] == "NX4827T043_011R" and info["port"] == fake.port

    def test_get_set_text_and_number(self, fake):
        with D.NextionDevice(fake.port) as d:
            assert d.get("t0.txt") == "hello"
            d.set("t0.txt", 'say "hi"')
            assert d.get("t0.txt") == 'say "hi"'
            d.set("n0.val", -1)
            assert d.get("n0.val") == -1

    def test_page_switch(self, fake):
        with D.NextionDevice(fake.port) as d:
            d.send("page page1")
            assert d.current_page() == 1

    def test_error_code_raises(self, fake):
        with D.NextionDevice(fake.port) as d:
            with pytest.raises(P.ProtocolError, match="invalid_variable_name"):
                d.get("zz.txt")
            with pytest.raises(P.ProtocolError, match="invalid_page_id"):
                d.send("page 9")

    def test_listen_touch(self, fake):
        with D.NextionDevice(fake.port) as d:
            fake.touch(0, 2, press=True)
            fake.touch(0, 2, press=False)
            events = list(d.listen(0.5))
        assert [e["action"] for e in events] == ["press", "release"]

    def test_detect_baud(self):
        with FakeNextion(baud=115200) as f:
            info = D.detect_baud(f.port, [9600, 115200])
        assert info["baud"] == 115200 and info["tried"] == [9600, 115200]

    def test_detect_none(self, fake):
        fake.baud = 57600
        with pytest.raises(D.DeviceError, match="No Nextion found"):
            D.detect_baud(fake.port, [9600], timeout=0.2)

    def test_upload_with_skip(self, tmp_path):
        data = os.urandom(4096 * 5 + 123)
        tft = tmp_path / "proj.tft"
        tft.write_bytes(data)
        with FakeNextion(skip_to=4096 * 3) as f:
            with D.NextionDevice(f.port) as d:
                res = d.upload(str(tft))
            received = bytes(f.uploaded)
        assert res["size"] == len(data) and res["skipped"] == 4096 * 2
        assert received == data[:4096] + data[4096 * 3:]
        print(f"\n  Uploaded {res['sent']} bytes, skipped {res['skipped']} in {res['seconds']}s")

    def test_upload_full(self, tmp_path):
        data = os.urandom(4096 * 2)
        tft = tmp_path / "proj.tft"
        tft.write_bytes(data)
        with FakeNextion() as f:
            with D.NextionDevice(f.port) as d:
                res = d.upload(str(tft))
            assert bytes(f.uploaded) == data and res["skipped"] == 0

    def test_no_port(self):
        with pytest.raises(D.DeviceError, match="No serial port"):
            D.NextionDevice("")

    def test_bad_port(self):
        with pytest.raises(D.DeviceError, match="Cannot open serial port"):
            D.NextionDevice("/dev/does-not-exist").open()


# ── installed CLI in a subprocess ────────────────────────────────────────

class TestCLISubprocess:
    CLI_BASE = _resolve_cli("cli-anything-nextion")

    @pytest.fixture(autouse=True)
    def _session_env(self, tmp_path, monkeypatch):
        self.session_file = str(tmp_path / "session.json")
        self.env = {**os.environ, "NEXTION_SESSION_FILE": self.session_file}

    def _run(self, args, check=True):
        r = subprocess.run(self.CLI_BASE + args, capture_output=True, text=True, env=self.env, timeout=60)
        if check and r.returncode != 0:
            raise AssertionError(f"exit {r.returncode}\nstdout: {r.stdout}\nstderr: {r.stderr}")
        return r

    def _json(self, args):
        return json.loads(self._run(["--json"] + args).stdout)

    def test_help(self):
        out = self._run(["--help"]).stdout
        for group in ("device", "hmi", "editor", "session"):
            assert group in out

    def test_hmi_info_real(self, real_hmi):
        d = self._json(["hmi", "info", real_hmi])
        assert d["pages"] >= 1 and d["model"].startswith(("NX", "TJC"))

    def test_hmi_workflow(self, sample_hmi, tmp_path):
        # Workflow 1: project review
        assert self._json(["hmi", "info", sample_hmi])["components"] == 6
        pages = self._json(["hmi", "pages", sample_hmi])
        assert [p["name"] for p in pages] == ["page0", "page1"]
        comps = self._json(["--hmi", sample_hmi, "hmi", "components", "page0", "--type", "button"])
        assert [c["name"] for c in comps] == ["b0"]
        code = self._json(["--hmi", sample_hmi, "hmi", "code", "page1.tm0"])
        assert code[0]["event"] == "timer"
        hits = self._json(["--hmi", sample_hmi, "hmi", "search", "printh"])
        assert {h["component"] for h in hits} == {"Program.s", "page0"}
        out = tmp_path / "dump.txt"
        self._run(["--hmi", sample_hmi, "hmi", "export", "-o", str(out)])
        text = out.read_text()
        assert "Page 0: page0" in text and "tm0" in text
        print(f"\n  Export: {out} ({out.stat().st_size} bytes)")

    def test_show_component(self, sample_hmi):
        d = self._json(["--hmi", sample_hmi, "hmi", "show", "page0", "t0"])
        assert d["attributes"]["txt"] == "Temperature" and d["type"] == "Text"

    def test_session_autosave_and_dry_run(self, sample_hmi):
        self._run(["--dry-run", "session", "set", "--port", "/dev/x"])
        assert not os.path.exists(self.session_file)
        self._run(["session", "set", "--port", "/dev/x", "--baud", "115200", "--hmi", sample_hmi])
        saved = json.load(open(self.session_file))
        assert saved == {"port": "/dev/x", "baud": 115200, "hmi": sample_hmi, "encoding": "iso-8859-1"}
        # stored hmi is used by default
        assert self._json(["hmi", "info"])["pages"] == 2

    def test_device_workflow(self, fake):
        # Workflow 2 + 3: bring-up, then drive the UI using the saved session
        info = self._json(["--port", fake.port, "device", "detect"])
        assert info["baud"] == 9600
        assert json.load(open(self.session_file))["port"] == fake.port
        assert self._json(["device", "info"])["model"] == "NX4827T043_011R"
        self._run(["device", "page", "page1"])
        assert self._json(["device", "page"])["page"] == 1
        self._run(["device", "set", "t0.txt", "Suhu 27C"])
        assert self._json(["device", "get", "t0.txt"])["value"] == "Suhu 27C"
        self._run(["device", "set", "n0.val", "-5"])
        assert self._json(["device", "get", "n0.val"])["value"] == -5
        self._run(["device", "dim", "30"])
        assert fake.attrs["dim"] == 30
        raw = self._json(["device", "send", "sleep=1"])
        assert raw["command"] == "sleep=1" and fake.attrs["sleep"] == 1

    def test_device_error_json(self, fake):
        r = self._run(["--json", "--port", fake.port, "device", "get", "zz.txt"], check=False)
        assert r.returncode == 1
        assert "invalid_variable_name" in json.loads(r.stdout)["error"]

    def test_upload_requires_yes(self, fake, tmp_path):
        tft = tmp_path / "a.tft"
        tft.write_bytes(b"x" * 5000)
        r = self._run(["--port", fake.port, "device", "upload", str(tft)], check=False)
        assert r.returncode == 1 and "--yes" in r.stderr
        d = self._json(["--port", fake.port, "device", "upload", str(tft), "--yes"])
        assert d["size"] == 5000 and bytes(fake.uploaded) == b"x" * 5000

    def test_missing_file_error(self):
        r = self._run(["--json", "hmi", "info", "/nope.HMI"], check=False)
        assert r.returncode == 1 and "not found" in json.loads(r.stdout)["error"]

    def test_editor_locate(self):
        d = self._json(["editor", "locate"])
        assert d["exe"].endswith("Nextion Editor.exe")


# ── real hardware (opt-in: needs a physical display) ─────────────────────

hw = pytest.mark.skipif(not os.environ.get("NEXTION_PORT"), reason="set NEXTION_PORT to test a real display")


@hw
class TestRealDisplay:
    def _dev(self):
        return D.NextionDevice(os.environ["NEXTION_PORT"], int(os.environ.get("NEXTION_BAUD", "9600")), timeout=1)

    def test_connect(self):
        with self._dev() as d:
            info = d.connect()
        print(f"\n  Display: {info['raw']}")
        assert info["model"].startswith(("NX", "TJC"))

    def test_sendme_and_dim(self):
        with self._dev() as d:
            assert isinstance(d.current_page(), int)
            assert 0 <= d.get("dim") <= 100
