import contextlib
import io
import pathlib
import subprocess
import unittest

from scripts import Env, run, scratch


def openssl(*args, check=True):
    return subprocess.run(["openssl", *map(str, args)], check=check, capture_output=True, text=True)


class Certificates(unittest.TestCase):
    def setUp(self):
        self.tmp = scratch(self)
        (self.tmp / "src").mkdir()
        self.certs = self.tmp / "certs"
        self.header = self.tmp / "src" / "tls_cert.h"

    def make(self, env=True):
        with contextlib.redirect_stdout(io.StringIO()):
            return run("certs.py", self.tmp, Env(self.tmp) if env else None)

    def read(self, name):
        return (self.certs / name).read_text()

    def verify(self, certificate, *how):
        return openssl("verify", "-CAfile", self.certs / "ca.crt", "-purpose", "sslserver", *how, certificate, check=False)

    def test_the_board_certificate_is_good_for_its_names_only(self):
        self.make()
        server = self.certs / "server.crt"
        for how in (["-verify_hostname", "fullfill.local"], ["-verify_hostname", "fullfill"], ["-verify_ip", "192.168.4.1"]):
            self.assertEqual(0, self.verify(server, *how).returncode, how)
        self.assertNotEqual(0, self.verify(server, "-verify_hostname", "example.com").returncode)

    def test_trusting_the_authority_cannot_vouch_for_other_websites(self):
        names = self.make()
        names["issue"]("other", "/CN=bank.example", "subjectAltName=DNS:bank.example\nextendedKeyUsage=serverAuth\n", 10,
                       ["-CA", self.certs / "ca.crt", "-CAkey", self.certs / "ca.key", "-CAcreateserial"])
        refused = self.verify(self.certs / "other.crt")
        self.assertNotEqual(0, refused.returncode)
        self.assertIn("permitted subtree violation", refused.stdout + refused.stderr)

    def test_private_keys_are_readable_by_their_owner_only(self):
        self.make()
        for key in ("ca.key", "server.key"):
            self.assertEqual(0o600, (self.certs / key).stat().st_mode & 0o777, key)
        self.assertEqual([], sorted(p.name for p in self.certs.iterdir() if p.suffix in (".csr", ".ext")))

    def test_the_header_holds_the_full_chain_and_the_server_key(self):
        self.make()
        text = self.header.read_text()
        self.assertIn(self.read("server.crt") + self.read("ca.crt"), text)
        self.assertIn(self.read("server.key"), text)
        self.assertNotIn(self.read("ca.key"), text)  # the authority's key never goes to the board

    def test_a_second_build_changes_nothing(self):
        self.make()
        before = self.header.stat().st_mtime_ns, self.read("ca.crt"), self.read("server.crt")
        self.make(env=False)  # by hand
        self.assertEqual(before, (self.header.stat().st_mtime_ns, self.read("ca.crt"), self.read("server.crt")))

    def test_a_server_certificate_about_to_expire_is_replaced(self):
        names = self.make()
        authority = self.read("ca.crt")
        names["issue"]("server", "/CN=fullfill.local", names["SERVER_EXTENSIONS"], 5,
                       ["-CA", self.certs / "ca.crt", "-CAkey", self.certs / "ca.key", "-CAcreateserial"])
        short = self.read("server.crt")
        self.make()
        self.assertNotEqual(short, self.read("server.crt"))
        self.assertEqual(authority, self.read("ca.crt"))
        self.assertIn(self.read("server.crt"), self.header.read_text())

    def test_losing_the_authority_key_replaces_both(self):
        self.make()
        before = self.read("ca.crt"), self.read("server.crt")
        (self.certs / "ca.key").unlink()
        self.make()
        self.assertNotEqual(before[0], self.read("ca.crt"))
        self.assertNotEqual(before[1], self.read("server.crt"))

    def test_a_lost_server_key_gets_a_new_certificate(self):
        self.make()
        before = self.read("server.crt")
        (self.certs / "server.key").unlink()
        self.make()
        self.assertNotEqual(before, self.read("server.crt"))


if __name__ == "__main__":
    unittest.main()
