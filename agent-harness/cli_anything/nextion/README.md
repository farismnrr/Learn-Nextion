# cli-anything-nextion

CLI-Anything harness for **Nextion / TJC HMI displays** and **Nextion Editor** projects.
See `skills/SKILL.md` for the full command reference and agent workflows.

## Dependencies

- Python ≥ 3.10, `click`, `prompt-toolkit`, `pyserial` (installed automatically)
- A Nextion display on a USB-TTL serial adapter (for `device` commands)
- **Nextion Editor** (Windows, https://nextion.tech/nextion-editor/) for `editor` commands and for
  compiling `.HMI` → `.tft`. Under WSL it is found at `/mnt/c/Program Files (x86)/Nextion Editor`;
  override with `NEXTION_EDITOR=/path/to/Nextion Editor.exe`.

### Serial access from WSL

WSL cannot open `COM5` directly. Share the adapter once from an admin PowerShell, then attach:

```powershell
usbipd list
usbipd bind --busid <BUSID>
usbipd attach --wsl --busid <BUSID>
```

It appears as `/dev/ttyUSB0` (CH340/CP210x/FTDI) or `/dev/ttyACM0`. If you get *permission denied*:
`sudo usermod -aG dialout $USER` and restart the WSL shell. Alternatively install this package with
Windows Python and use `--port COM5` directly.

## Install

```bash
cd nextion/agent-harness
pip install -e .            # or: uv tool install -e .
cli-anything-nextion --help
```

## Usage

```bash
cli-anything-nextion                                  # REPL
cli-anything-nextion --json hmi info my.HMI
cli-anything-nextion --port /dev/ttyUSB0 device detect
cli-anything-nextion device set t0.txt "Hello"
cli-anything-nextion device upload out.tft --yes
```

Session defaults live in `~/.config/cli-anything-nextion/session.json` (override with
`NEXTION_SESSION_FILE`). One-shot commands auto-save; `--dry-run` suppresses saving.

## Tests

```bash
pip install -e '.[dev]'
NEXTION_TEST_HMI=/path/to/project.HMI CLI_ANYTHING_FORCE_INSTALLED=1 \
  python -m pytest cli_anything/nextion/tests -v -s
# real display (optional):
NEXTION_PORT=/dev/ttyUSB0 NEXTION_BAUD=9600 python -m pytest cli_anything/nextion/tests -k RealDisplay -v -s
```

Serial tests run against `tests/fake_nextion.py`, a protocol emulator on a pseudo-terminal, so the
full pyserial stack and the installed CLI are exercised without hardware.
