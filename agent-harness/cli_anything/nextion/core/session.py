"""Persistent CLI session: default serial port, baud, encoding and HMI project.

Stored as JSON (default ~/.config/cli-anything-nextion/session.json, override
with NEXTION_SESSION_FILE). Saves use an exclusive lock (see CLI-Anything
guides/session-locking.md).
"""

from __future__ import annotations

import json
import os

DEFAULTS = {"port": None, "baud": 9600, "hmi": None, "encoding": "iso-8859-1"}
KEYS = tuple(DEFAULTS)


def default_path() -> str:
    env = os.environ.get("NEXTION_SESSION_FILE")
    if env:
        return env
    base = os.environ.get("XDG_CONFIG_HOME") or os.path.join(os.path.expanduser("~"), ".config")
    return os.path.join(base, "cli-anything-nextion", "session.json")


def _locked_save_json(path, data, **dump_kwargs) -> None:
    try:
        f = open(path, "r+")
    except FileNotFoundError:
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        f = open(path, "w")
    with f:
        locked = False
        try:
            import fcntl
            fcntl.flock(f.fileno(), fcntl.LOCK_EX)
            locked = True
        except (ImportError, OSError):
            pass
        try:
            f.seek(0)
            f.truncate()
            json.dump(data, f, **dump_kwargs)
            f.flush()
        finally:
            if locked:
                fcntl.flock(f.fileno(), fcntl.LOCK_UN)


class Session:
    def __init__(self, path: str | None = None):
        self.path = path or default_path()
        self.data = dict(DEFAULTS)
        self._modified = False
        self.history: list[dict] = []
        if os.path.exists(self.path):
            try:
                with open(self.path) as f:
                    loaded = json.load(f)
            except (OSError, json.JSONDecodeError) as exc:
                raise ValueError(f"Corrupt session file {self.path}: {exc}") from exc
            self.data.update({k: v for k, v in loaded.items() if k in KEYS})

    def get(self, key: str):
        return self.data.get(key)

    def set(self, key: str, value) -> dict:
        if key not in KEYS:
            raise KeyError(f"Unknown session key '{key}'. Valid: {', '.join(KEYS)}")
        if key == "baud" and value is not None:
            value = int(value)
            if value <= 0:
                raise ValueError("baud must be positive")
        if key == "hmi" and value:
            value = os.path.abspath(value)
        old = self.data.get(key)
        if old != value:
            self.history.append({"key": key, "old": old, "new": value})
            self.data[key] = value
            self._modified = True
        return {"key": key, "old": old, "new": value, "changed": old != value}

    def undo(self) -> dict | None:
        if not self.history:
            return None
        h = self.history.pop()
        self.data[h["key"]] = h["old"]
        self._modified = True
        return h

    def clear(self) -> None:
        if self.data != DEFAULTS:
            self.data = dict(DEFAULTS)
            self._modified = True

    def save(self) -> str:
        _locked_save_json(self.path, self.data, indent=2)
        self._modified = False
        return self.path

    def status(self) -> dict:
        return {"session_file": self.path, "saved": not self._modified, **self.data}
