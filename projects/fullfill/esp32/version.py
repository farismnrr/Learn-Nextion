"""PlatformIO pre-script: FW_VERSION is the git commit the firmware is built from."""

import subprocess

Import("env")  # noqa: F821 - provided by PlatformIO

try:
    version = subprocess.check_output(["git", "describe", "--always", "--dirty"], cwd=env["PROJECT_DIR"], text=True).strip()
except (OSError, subprocess.CalledProcessError):
    version = "unknown"
env.Append(CPPDEFINES=[("FW_VERSION", env.StringifyMacro(version))])
