"""Backends: the real Nextion Editor (Windows GUI) and the host's serial ports.

Nextion Editor has no headless/CLI mode, so the harness uses it for what it
alone can do — opening a project for visual editing and compiling it to .tft —
and reads/uploads everything else itself.
"""

from __future__ import annotations

import glob
import hashlib
import os
import platform
import shutil
import subprocess

EDITOR_EXE = "Nextion Editor.exe"
_WIN_DIRS = [r"C:\Program Files (x86)\Nextion Editor", r"C:\Program Files\Nextion Editor"]


def is_wsl() -> bool:
    if platform.system() != "Linux":
        return False
    try:
        with open("/proc/version") as f:
            return "microsoft" in f.read().lower()
    except OSError:
        return False


def _to_host_path(win_path: str) -> str:
    """Windows path -> path usable from this OS (WSL mounts C: at /mnt/c)."""
    if platform.system() == "Windows":
        return win_path
    drive, rest = win_path[0].lower(), win_path[3:].replace("\\", "/")
    return f"/mnt/{drive}/{rest}"


def to_windows_path(path: str) -> str:
    if platform.system() == "Windows":
        return os.path.abspath(path)
    if shutil.which("wslpath"):
        out = subprocess.run(["wslpath", "-w", os.path.abspath(path)], capture_output=True, text=True)
        if out.returncode == 0:
            return out.stdout.strip()
    raise RuntimeError(f"Cannot convert {path} to a Windows path (wslpath missing)")


def find_editor() -> str:
    """Locate Nextion Editor.exe or raise with install instructions."""
    env = os.environ.get("NEXTION_EDITOR")
    candidates = [env] if env else []
    candidates += [os.path.join(_to_host_path(d), EDITOR_EXE) for d in _WIN_DIRS]
    for c in candidates:
        if c and os.path.isfile(c):
            return c
    raise RuntimeError(
        "Nextion Editor not found. Install it from https://nextion.tech/nextion-editor/ "
        "(Windows only; under WSL it is used from /mnt/c), or set NEXTION_EDITOR to the .exe path."
    )


def editor_info() -> dict:
    exe = find_editor()
    folder = os.path.dirname(exe)
    appdata = _editor_appdata()
    return {
        "exe": exe,
        "install_dir": folder,
        "appdata": appdata,
        "exe_size": os.path.getsize(exe),
        "platform": "wsl" if is_wsl() else platform.system().lower(),
    }


def _editor_appdata() -> str | None:
    if platform.system() == "Windows":
        p = os.path.join(os.environ.get("APPDATA", ""), "Nextion Editor")
        return p if os.path.isdir(p) else None
    for p in glob.glob("/mnt/c/Users/*/AppData/Roaming/Nextion Editor"):
        if os.path.isdir(p):
            return p
    return None


def recent_projects() -> list[dict]:
    appdata = _editor_appdata()
    if not appdata:
        return []
    hist = os.path.join(appdata, "openhistory.txt")
    if not os.path.isfile(hist):
        return []
    out = []
    with open(hist, encoding="utf-8", errors="replace") as f:
        for line in f:
            win = line.strip()
            if not win:
                continue
            host = _to_host_path(win) if len(win) > 2 and win[1] == ":" else win
            out.append({"windows_path": win, "path": host, "exists": os.path.isfile(host)})
    return out


def open_in_editor(hmi_path: str) -> dict:
    """Launch the real Nextion Editor with a project (detached)."""
    exe = find_editor()
    if not os.path.isfile(hmi_path):
        raise FileNotFoundError(f"HMI file not found: {hmi_path}")
    arg = to_windows_path(hmi_path) if platform.system() != "Windows" else os.path.abspath(hmi_path)
    proc = subprocess.Popen([exe, arg], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                            start_new_session=True)
    return {"exe": exe, "project": arg, "pid": proc.pid}


def find_tft_outputs() -> list[dict]:
    """.tft files compiled by the editor (File ▸ Output) in its work folders."""
    appdata = _editor_appdata()
    found = []
    if appdata:
        for p in glob.glob(os.path.join(appdata, "work", "*", "output", "*.tft")):
            found.append(tft_info(p))
    return sorted(found, key=lambda d: d["mtime"], reverse=True)


def tft_info(path: str) -> dict:
    if not os.path.isfile(path):
        raise FileNotFoundError(f"TFT file not found: {path}")
    with open(path, "rb") as f:
        data = f.read()
    model = None
    head = data[:2048]
    for prefix in (b"NX", b"TJC"):
        i = head.find(prefix)
        while i >= 0:
            j = i
            while j < len(head) and 32 < head[j] < 127:
                j += 1
            cand = head[i:j].decode("ascii")
            if "_" in cand and len(cand) >= 10:
                model = cand
                break
            i = head.find(prefix, i + 1)
        if model:
            break
    return {
        "path": os.path.abspath(path),
        "size": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "model": model,
        "mtime": os.path.getmtime(path),
    }


def list_ports() -> dict:
    """Serial ports visible to this process, plus Windows COM ports when on WSL."""
    local = []
    try:
        from serial.tools import list_ports as lp
        for p in lp.comports():
            if p.description == "n/a" and p.device.startswith("/dev/ttyS"):
                continue  # legacy UARTs with nothing attached (always listed on WSL/Linux)
            local.append({"device": p.device, "description": p.description, "hwid": p.hwid})
    except ImportError:
        pass
    result = {"local": local}
    if is_wsl():
        result["windows"] = _windows_com_ports()
        result["hint"] = ("WSL cannot open Windows COM ports directly. Share the USB-serial adapter: "
                          "`usbipd list` then `usbipd bind --busid <id>` (admin, once) and "
                          "`usbipd attach --wsl --busid <id>`; it appears as /dev/ttyUSB0 or /dev/ttyACM0.")
    return result


def _windows_com_ports() -> list[dict]:
    ps = shutil.which("powershell.exe")
    if not ps:
        return []
    try:
        out = subprocess.run(
            [ps, "-NoProfile", "-Command",
             "Get-CimInstance Win32_PnPEntity | Where-Object { $_.Name -match '\\(COM\\d+\\)' } | "
             "ForEach-Object { $_.Name + '|' + $_.DeviceID }"],
            capture_output=True, text=True, timeout=20, cwd="/mnt/c" if os.path.isdir("/mnt/c") else None,
        )
    except (OSError, subprocess.TimeoutExpired):
        return []
    ports = []
    for line in out.stdout.splitlines():
        line = line.strip()
        if "|" not in line:
            continue
        name, devid = line.split("|", 1)
        com = name[name.rfind("(COM") + 1:name.rfind(")")]
        ports.append({"port": com, "name": name, "device_id": devid})
    return ports
