"""Runs a build script the way PlatformIO or a shell would, inside a scratch project."""

import pathlib
import shutil
import tempfile

PROJECT = pathlib.Path(__file__).resolve().parents[2]


def scratch(test):
    """An empty project directory, removed after the test. Its name is what
    .coveragerc maps back to this project."""
    base = pathlib.Path(tempfile.mkdtemp())
    test.addCleanup(shutil.rmtree, base)
    (base / "scratch-project").mkdir()
    return base / "scratch-project"


class Env(dict):
    """The part of PlatformIO's build environment the scripts use."""

    def __init__(self, project):
        super().__init__(PROJECT_DIR=str(project))
        self.defines = []

    def Append(self, CPPDEFINES):
        self.defines += CPPDEFINES

    def StringifyMacro(self, value):
        return f'"{value}"'


def run(script, scratch, env=None):
    """Runs `script` as if it sat in `scratch`. The code keeps its real file name,
    so coverage counts it, while everything it reads and writes is in `scratch`."""
    source = PROJECT / script
    names = {"__name__": "script", "__file__": str(pathlib.Path(scratch) / script)}
    if env is not None:
        names["Import"] = lambda _: None
        names["env"] = env
    exec(compile(source.read_text(), str(source), "exec"), names)
    return names
