"""ota.sh with stand-ins for curl, pio and the WSL tools."""

import os
import pathlib
import shutil
import subprocess
import unittest

from scripts import PROJECT, scratch

PASSWORD = "test-only-pass"

# Logs its arguments and stdin. Exit codes come from the files the test writes.
CURL = """#!/bin/bash
log=$STUB_DIR/curl.log
printf 'ARGS %s\\n' "$*" >>"$log"
printf 'STDIN %s\\n' "$(cat)" >>"$log"
if [[ "$*" == *--data-binary* ]]; then exit "$(cat "$STUB_DIR/upload_exit" 2>/dev/null || echo 0)"; fi
left=$(cat "$STUB_DIR/status_failures" 2>/dev/null || echo 0)
if [ "$left" -gt 0 ]; then echo $((left - 1)) >"$STUB_DIR/status_failures"; exit 7; fi
exit 0
"""
PIO = """#!/bin/bash
mkdir -p .pio/build/esp32s3 && echo image >.pio/build/esp32s3/firmware.bin
"""


@unittest.skipUnless(shutil.which("bash"), "needs bash")
class Ota(unittest.TestCase):
    def setUp(self):
        self.tmp = scratch(self)
        self.bin = self.tmp / "bin"
        self.bin.mkdir()
        self.stub("curl", CURL)
        self.stub("pio", PIO)
        self.stub("sleep", "#!/bin/sh\nexit 0\n")
        project = self.tmp / "project"
        (project / "certs").mkdir(parents=True)
        (project / "include").mkdir()
        shutil.copy(PROJECT / "ota.sh", project / "ota.sh")
        self.ca = project / "certs" / "ca.crt"
        self.ca.write_text("ca")
        self.secrets = project / "include" / "secrets.h"
        self.secrets.write_text(f'#define ADMIN_PASSWORD "{PASSWORD}"\n')
        self.script = project / "ota.sh"
        self.tft = self.tmp / "screen.tft"
        self.tft.write_text("tft")

    def stub(self, name, body):
        path = self.bin / name
        path.write_text(body)
        path.chmod(0o755)

    def ota(self, *args, **env):
        # No Windows tools on the PATH unless a test puts stand-ins there.
        clean = {"PATH": f"{self.bin}:/usr/bin:/bin", "STUB_DIR": str(self.tmp), **env}
        return subprocess.run(["bash", str(self.script), *map(str, args)], env=clean, capture_output=True, text=True,
                              timeout=60)

    def calls(self):
        log = self.tmp / "curl.log"
        lines = log.read_text().splitlines() if log.exists() else []
        return [line[5:] for line in lines if line.startswith("ARGS ")]

    def test_a_display_file_goes_over_https_checked_against_our_authority(self):
        result = self.ota(self.tft)
        self.assertEqual(0, result.returncode, result.stderr)
        [upload] = self.calls()
        self.assertIn(f"--cacert {self.ca}", upload)
        self.assertIn(f"--data-binary @{self.tft} https://fullfill.local/tft?baud=512000", upload)
        self.assertIn("-H X-FullFill: 1", upload)
        self.assertNotIn("--connect-to", upload)
        for insecure in (" -k ", "--insecure", "http://"):
            self.assertNotIn(insecure, upload)

    def test_the_password_never_appears_on_a_command_line(self):
        self.ota(self.tft)
        self.assertNotIn(PASSWORD, "\n".join(self.calls()))
        self.assertIn(f'STDIN user = "admin:{PASSWORD}"', (self.tmp / "curl.log").read_text())

    def test_the_speed_and_the_address_can_be_chosen(self):
        self.ota(self.tft, "115200", HOST="192.168.137.106")
        self.ota(self.tft, HOST="127.0.0.1:8443")
        first, second = self.calls()
        self.assertIn("baud=115200", first)
        self.assertIn("--connect-to fullfill.local:443:192.168.137.106:443", first)
        self.assertIn("--connect-to fullfill.local:443:127.0.0.1:8443", second)
        self.assertIn("https://fullfill.local/", second)  # the certificate is still checked for this name

    def test_firmware_is_built_sent_and_waited_for(self):
        (self.tmp / "status_failures").write_text("3")  # the board is restarting
        result = self.ota()
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertIn("dikonfirmasi", result.stdout)
        upload, *polls = self.calls()
        self.assertIn("https://fullfill.local/firmware", upload)
        self.assertEqual(4, len(polls))
        self.assertIn("/status", polls[-1])
        self.assertIn("-o /dev/null", polls[-1])

    def test_a_board_that_never_comes_back_is_reported(self):
        (self.tmp / "status_failures").write_text("1000")
        result = self.ota()
        self.assertEqual(1, result.returncode)
        self.assertIn("firmware lama balik lagi", result.stderr)

    def test_a_failed_upload_keeps_the_exit_code_and_says_what_to_do(self):
        (self.tmp / "upload_exit").write_text("22")
        result = self.ota(self.tft)
        self.assertEqual(22, result.returncode)
        self.assertIn("cabut daya layar", result.stderr)
        self.assertIn("tanpa HTTPS", result.stderr)
        result = self.ota()
        self.assertEqual(22, result.returncode)
        self.assertNotIn("cabut daya layar", result.stderr)

    def test_from_wsl_the_windows_curl_and_paths_are_used(self):
        self.stub("curl.exe", CURL)
        self.stub("wslpath", '#!/bin/sh\necho "WIN$2"\n')
        self.assertEqual(0, self.ota().returncode)
        upload, poll = self.calls()
        self.assertIn(f"--cacert WIN{self.ca} --ssl-revoke-best-effort", upload)
        self.assertIn("--data-binary @WIN", upload)
        self.assertIn("-o NUL", poll)

    def test_it_stops_early_when_something_is_missing(self):
        wrong = self.tmp / "screen.hmi"
        wrong.write_text("x")
        for args in ([wrong], [self.tmp / "missing.tft"]):
            result = self.ota(*args)
            self.assertEqual(2, result.returncode)
            self.assertIn("not a .tft file", result.stderr)
        result = self.ota(self.tft, SECRETS=os.devnull)
        self.assertEqual(2, result.returncode)
        self.assertIn("no ADMIN_PASSWORD", result.stderr)
        self.ca.unlink()
        result = self.ota(self.tft)
        self.assertEqual(2, result.returncode)
        self.assertIn("build once", result.stderr)
        self.assertEqual([], self.calls())


if __name__ == "__main__":
    unittest.main()
