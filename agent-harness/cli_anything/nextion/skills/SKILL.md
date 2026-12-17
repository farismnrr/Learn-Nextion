---
name: "cli-anything-nextion"
description: "Control Nextion HMI touch displays over serial (send instructions, read/write component values, switch pages, listen to touch events, flash .tft firmware) and inspect Nextion Editor .HMI projects (pages, components, event code, search, text export). Use when the user mentions Nextion, TJC, an .HMI or .tft file, or a serial HMI display."
---

# cli-anything-nextion

Agent-native CLI for **Nextion / TJC HMI displays** and **Nextion Editor** projects.

Backends it drives:
- **The display itself** over a serial port (USB-TTL adapter): every `device` command is executed by the Nextion firmware and its reply is decoded.
- **.HMI project files** (read-only): parsed from Nextion Editor's binary format.
- **Nextion Editor GUI** (Windows): open projects, find compiled `.tft` files.

## Install

```bash
pip install -e <path>/nextion/agent-harness     # or: uv tool install -e <path>/nextion/agent-harness
cli-anything-nextion --version
```

Requires Python ≥ 3.10 and `pyserial`. Nextion Editor (Windows) is needed only for `editor` commands and to compile `.tft`.

**WSL:** Windows COM ports are not visible inside WSL. Run `cli-anything-nextion device ports` to see them, then share the adapter with `usbipd attach --wsl --busid <id>` — it shows up as `/dev/ttyUSB0` / `/dev/ttyACM0`.

## Command groups

| Group | Commands | Purpose |
|-------|----------|---------|
| `session` | `status`, `set --port/--baud/--hmi/--encoding`, `undo`, `save`, `clear` | Persistent defaults (auto-saved; `--dry-run` to skip) |
| `hmi` | `info`, `pages`, `components [PAGE] [--type]`, `show PAGE [COMP]`, `code [Program.s\|PAGE\|PAGE.COMP]`, `search TEXT`, `export [-o FILE]` | Inspect `.HMI` projects |
| `device` | `ports`, `detect`, `info`, `send INSTR`, `get EXPR`, `set TARGET VALUE`, `page [P]`, `dim N`, `sleep on\|off`, `reset`, `listen --seconds N`, `upload TFT --yes` | Drive a real display |
| `editor` | `locate`, `open [HMI]`, `recent`, `outputs`, `tft-info FILE` | Nextion Editor integration |

Global options: `--json`, `--port`, `--baud`, `--hmi`, `--timeout`, `--dry-run`. No subcommand → interactive REPL.

## Typical agent workflows

```bash
# 1. Understand a project before touching hardware
cli-anything-nextion --json hmi info project.HMI
cli-anything-nextion --json --hmi project.HMI hmi components page0
cli-anything-nextion --json --hmi project.HMI hmi code page0.b0
cli-anything-nextion --json --hmi project.HMI hmi search "printh"

# 2. First contact with a display: find baud, remember port
cli-anything-nextion --json device ports
cli-anything-nextion --json --port /dev/ttyUSB0 device detect     # saves port+baud to session
cli-anything-nextion --json device info                            # model, firmware, serial

# 3. Drive the UI (names come from `hmi components`)
cli-anything-nextion device page page1
cli-anything-nextion device set t0.txt "Suhu 27C"
cli-anything-nextion device set n0.val -5
cli-anything-nextion --json device get t0.txt
cli-anything-nextion device send "vis b0,0"
cli-anything-nextion --json device listen --seconds 10            # touch/page/number events

# 4. Flash firmware compiled in Nextion Editor (File > Output)
cli-anything-nextion --json editor outputs
cli-anything-nextion device upload build/project.tft --upload-baud 115200 --yes
```

## JSON contract

- Success: the command's data as JSON on stdout, exit code 0.
- Failure: `{"error": "...", "type": "..."}` on stdout, exit code 1. Device error return codes come through by name (e.g. `invalid_variable_name_or_attribute`, `invalid_page_id`).
- `device get` → `{"expr": "t0.txt", "value": "..."}` (int for numeric attributes).
- `device send` → `{"command": "...", "replies": [ {kind, ...} ]}`.
- Event kinds: `touch` (page, component, action), `page`, `touch_xy`, `string`, `number`, `startup`, `ready`, `auto_sleep`, `auto_wake`, `return`.

## Agent guidance

- Inspect with `hmi` first to learn page/component names; `device set/get` use the same names (`t0.txt`, `page1.n0.val` for globals).
- `device set` sends integers as numbers and anything else as a quoted string; use `--text` to force a string like `"42"`.
- Text encoding defaults to iso-8859-1; set `session set --encoding gb2312` for Chinese TJC fonts.
- `device upload` replaces the display's project and requires `--yes`. Confirm with the user before flashing.
- New `.HMI` projects can be generated from Python with `cli_anything.nextion.core.hmi_writer` (pages, text/number/button/variable/timer, event code, `.zi` fonts via `core.zifont`); it writes every checksum the editor verifies. Editing an existing `.HMI` in place and compiling to `.tft` stay in Nextion Editor (`editor open`, then Compile). For designing a UI as code, follow the `nextion-hmi-designer` skill.
- Default display baud is 9600 unless the project's Program.s sets `baud=`; use `device detect` when unsure.
