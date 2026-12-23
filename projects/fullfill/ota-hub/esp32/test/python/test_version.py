import os
import pathlib
import subprocess
import unittest
from unittest import mock

from scripts import Env, PROJECT, run, scratch


class Version(unittest.TestCase):
    def version_of(self, project):
        env = Env(project)
        run("version.py", project, env)
        return dict(env.defines)["FW_VERSION"]

    def test_the_version_is_the_commit(self):
        commit = subprocess.check_output(["git", "rev-parse", "--short", "HEAD"], cwd=PROJECT, text=True).strip()
        self.assertIn(commit, self.version_of(PROJECT))

    def test_outside_a_repository_or_without_git_it_is_unknown(self):
        tmp = scratch(self)
        with mock.patch.dict(os.environ, {"GIT_CEILING_DIRECTORIES": str(tmp.parent)}):
            self.assertEqual('"unknown"', self.version_of(tmp))
        with mock.patch.dict(os.environ, {"PATH": str(tmp)}):
            self.assertEqual('"unknown"', self.version_of(PROJECT))


if __name__ == "__main__":
    unittest.main()
