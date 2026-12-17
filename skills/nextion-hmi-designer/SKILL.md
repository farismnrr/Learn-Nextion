---
name: nextion-hmi-designer
description: Generate Nextion Editor .HMI project files from Python code (pages, text/number/button/picture/progress/variable/timer components, images, event code, custom TTF fonts; Basic and Intelligent series) that open and compile in Nextion Editor 1.68, then verify them in the editor and its Debug simulator. Use when asked to design, build, generate or change a Nextion/TJC display UI or dashboard, or when an .HMI fails to open with "Wrong resource file", "Version mismatch" or "Loading Page Failed".
---

# Nextion HMI designer

Design Nextion UIs **as code**: a Python script describes pages and components, and
`hmi_writer` writes the binary `.HMI` directly, with every checksum the editor checks.
Nextion Editor is only needed to verify the file and to compile it to `.tft`. The `.tft` is what
gets flashed. Talking to a live display is a separate skill: `cli-anything-nextion`.

Proven end to end on 2026-12-17: `examples/dispenser_dashboard.py` → `Dispenser_5in.HMI` (5", 2 pages,
28 components, 3 Inter fonts). The editor opened it, compiled it with 0 errors and 0 warnings, and in
the simulator every button sent the expected MCU frame.

Second reference, with images: `../projects/fullfill/build_hmi.py` (5" Intelligent, dual theme, 90 pictures, 5 pages,
drop-in for an existing firmware). Copy it when a design package supplies artwork.

## Where things are

Harness root: `~/Projects/Learn-Nextion/agent-harness`. Run everything with
`.venv/bin/python` from there. That venv has Pillow, which font generation needs. The global
`cli-anything-nextion` uv tool does **not** have Pillow.

| File | Role |
|---|---|
| `cli_anything/nextion/core/hmi_writer.py` | `Project`, `Page.add`, `rgb565`, component templates |
| `cli_anything/nextion/core/zifont.py` | `render_ttf` (TTF → `.zi` font), `build_zi`, `read_zi` |
| `cli_anything/nextion/core/checksum.py` | directory / page / main.HMI checksums |
| `cli_anything/nextion/core/hmi.py` | parser (read back what you wrote) |
| `examples/dispenser_dashboard.py` | full reference design, copy its patterns |
| `examples/preview_hmi.py` | rough PIL preview: `preview_hmi.py in.HMI out.png` |
| `examples/fonts/` | Inter Regular/Medium/Light TTF, OFL licence included: pass `--fonts examples/fonts` |
| `examples/out/` | generated files: `Dispenser_5in.HMI`, preview PNG |

## Workflow

1. Write a generator script, normally under `examples/`, modelled on `dispenser_dashboard.py`.
   Put the MCU protocol in its docstring.
2. Run it: `.venv/bin/python examples/<script>.py ... -o examples/out/<Name>.HMI`.
3. Read it back: `.venv/bin/python -m cli_anything.nextion.nextion_cli hmi info|components <file>`.
   Optionally render a preview PNG with `examples/preview_hmi.py`.
4. Copy it to Windows, e.g. `/mnt/c/Users/<you>/Downloads/`, and verify it in Nextion Editor
   (see "Verifying in the editor").
5. Run the tests: `NEXTION_TEST_HMI=<your-project.HMI> CLI_ANYTHING_FORCE_INSTALLED=1 .venv/bin/python -m pytest cli_anything/nextion/tests -q -p no:cacheprovider`.
   The baseline is 72 passed, 2 skipped (the hardware tests).

## API

```python
from cli_anything.nextion.core import zifont
from cli_anything.nextion.core.hmi_writer import Project, rgb565

p = Project("NX8048T050_011", PROGRAM)          # model name (see list below), Program.s text
f0 = p.add_font(zifont.render_ttf("Inter-Regular.ttf", 24, "Inter_24"))   # returns font index
home = p.add_page("home", bco=rgb565("#0E1116"), events={"postinit": "tm0.en=1"})
home.add("text", "t0", x=32, y=22, w=360, h=40, font=f0, bco=..., pco=..., txt="Hi", txt_maxl=20,
         xcen=0, events={"release": "printh 55 01 ff ff ff"})
home.add("button", "b0", x=..., y=..., w=..., h=..., font=f0, bco=..., bco2=..., pco=..., pco2=...,
         txt="Go", style=0, borderw=0, events={"release": "page pour"})
home.add("number", "n0", x=..., y=..., w=..., h=..., font=f0, val=0)
home.add("variable", "vMode", sta=0, val=2)     # sta=0 int, sta=1 string (txt)
home.add("timer", "tm0", tim=50, en=0, events={"timer": "tm0.en=0"})
p.save("out.HMI")                               # returns {"path","size","pages","fonts","components","model"}
```

- **Component kinds:** `page` (added automatically), `text`, `number`, `button`, `picture`, `progress`,
  `variable`, `timer`. Not available yet: crop, slider, gauge, xfloat, hotspot, checkbox, waveform, QR.
- **Pictures:** `p.add_picture(is_bytes, i_bytes)` returns the picture ID (in call order). See "Images".
  A text over artwork uses `sta=0, picc=<id of the background>`; an image button uses `sta=2, pic=, pic2=`.
- **Scope:** `vscope` defaults to 0 (local, reset on every page load); 1 is global. Keep a variable that
  shadows a global text global too.
- **Events:** `preinit`, `postinit`, `exit` (page only), `press`, `release` (visual components),
  `timer` (timer only). The value is Nextion script, with lines separated by `\n`.
- **Attributes:** any name from the template can be passed as a kwarg, otherwise `DEFAULTS` applies.
  Common ones: `bco`/`pco` (background and text colour, RGB565), `bco2`/`pco2` (button pressed colours),
  `xcen` (0 left, 1 centre, 2 right), `ycen`, `sta` (0 crop, 1 solid colour, 2 image), `style`,
  `borderw`, `font` (index), `txt_maxl` (buffer size, must be ≥ the longest text ever set),
  `vscope` (0 local, 1 global; global is needed to reach `page.obj` from other pages).
  `endx`/`endy` are computed for you.
- **Validation:** object names must be identifiers of at most 14 characters and unique per page.
  x/y/w/h are required on visual components, and a page holds at most 250 components.
  Text is encoded as iso-8859-1, so `°` works.
- **Fonts:** `render_ttf(ttf, height_px, name)` rasterizes Latin-1 glyphs, anti-aliased and
  proportional. The font index follows `add_font` order. Fonts dominate file size, so keep to 2–4
  heights.
- **Models:** `hmi.MODELS` maps model names to descriptions. Read it with
  `.venv/bin/python -c "from cli_anything.nextion.core import hmi; print([v[0] for v in hmi.MODELS.values()])"`.
  `NX8048T050_011` (5"), `NX4827T043_011` (4.3") and `NX8048P050_011` (5" Intelligent) have been verified
  in the editor. The series profile (version bytes, page header) follows "Intelligent" in the model name;
  the target project must use the exact model the firmware's HMI uses (`hmi info` shows it). The
  main.HMI config block is fixed to landscape and iso-8859-1, so treat other models as unverified
  until the editor opens them.

## Images

The editor's preview section (`N.i`) has an undocumented codec, so let the editor encode each PNG once:

1. Draw the assets with PIL at the exact component size. Nothing smaller than 8x8 (a 1x1 import fails
   with "Index was outside the bounds of the array").
2. Generate an empty project of the target model, open it, add all PNGs (Picture panel "+"), save, close.
3. `hmi_writer.extract_pictures(path)` returns the `(N.is, N.i)` pairs; `../projects/fullfill/import_pictures.py`
   matches them back to the PNGs by pixels and stores them, so later builds need no editor.

Firmware may refer to pictures by number, so assign IDs explicitly and fill gaps with a small filler.

## Replacing the HMI under existing firmware

Read the firmware and its current `.HMI` first. Keep page order, component names, picture IDs and event
frames. Firmware often overrides `.pco` at boot or at runtime: restore design colours in `postinit` or in a
timer. Pull every text it sends and check each one fits.

- `isbr=1` wraps **by character**, splitting words. Use `word_wrap()` from the FullFill build (a timer that
  re-breaks new text at spaces with `spstr`), with characters-per-line checked against the real font.

## Design patterns that work

- **Dark minimalist palette:** background `#0E1116`, cards `#171B22`, selected card `#222936`,
  text `#E8ECF1`, muted text `#7D8794`, plus one accent per state.
- **Cards:** a `text` with an empty `txt` serves as the card background. Draw its child texts over it
  with the same `bco`.
- **Selection state:** store it in `variable`s. To repaint, run a one-shot timer with
  `en=1` in `postinit` and from every tap. The timer event sets the `bco`/`pco` of every card and
  chip, then `tmSel.en=0`. Store the power-on state in the attributes too, so the editor view matches
  what the display shows at boot.
- **MCU link:** send raw frames with `printh 55 <cmd> ... ff ff ff`. A tap handler can send a
  variable's value with `prints vVol.val,2` (2 bytes, little-endian). The MCU drives the display with
  `page.obj.txt="..."` / `.val=`. Write both directions in the script docstring.
- **Program.s:** declare `int sys0..`, then `baud=9600`, `dim=100`, `recmod=0`, `printh 00 00 00 ff ff ff 88 ff ff ff`
  (the startup and ready frames), `page 0`. The writer converts line endings to CRLF.

## Verifying in the editor (computer use)

Request access to "Nextion Editor", which is granted at the full tier. Then:

- **Toolbar and Picture panel buttons** often need a `double_click` (Open, Save, Compile, Debug, "+").
- **File dialog:** only the File name box takes keys, and it truncates long multi-file lists: import about
  15 quoted names at a time. Open a folder by double-clicking it.
- **Opening a file:** `python -m cli_anything.nextion.nextion_cli editor open <file>` is the quickest. In-app: the toolbar ignores the first click while the editor is unfocused. Press
  **Escape**, then click **Open** at about (36,63) in the 1456×819 frame. In the file dialog, click the
  File name field, type the full Windows path, and click the **Open** button. If you press Return
  right after typing, it can be lost.
- **Success looks like:** the title bar shows the path, and the Page panel lists your pages.
- **Compiling:** press Escape, then click **Compile**. The Output panel must end with
  `Compile Successful! 0 Errors, 0 Warnings, File Size: …`.
- **Simulating:** press Escape, then click **Debug**. Synthetic mouse clicks do **not** trigger touch
  events in the simulator, so type `click <obj>,0` into the Instruction Input Area and press Enter
  (`,0` means release). Check the frames in "Simulator Return" and the page change on screen.
  Close the window with the X button when done.
- **File locking:** while the editor has an `.HMI` open, WSL can't overwrite it
  ("Permission denied"). Write to a new file name instead.

| Editor error | Cause |
|---|---|
| Wrong resource file or resource file has been damaged | Directory checksum (after the table, and its mirror at 0x80000) does not match |
| Version mismatch, then Loading Page Failed | A page (`N.pa`) checksum is stale |
| Page loads with garbage or a crash | Wrong attribute order or width in a template; diff against an editor-made file with `hmi show` |

## Format facts

The details are in `checksum.py` and `hmi_writer.py`. The source is newmatik/nextion-hmi-writer
(`section-checksum.md`, `container-format.md`, MIT licence), checked against real files.

- **Container layout:** u32 count, then 28-byte records (name16, start, size, deleted, 3 bytes),
  then a u32 checksum.
  - The whole block is mirrored at 0x80000.
  - Fixed markers: `FF FF FF FF` at 0x380000 and `ver21234` at 0x6FFFF8.
  - Payloads start at 0x700000.
- **Checksums:** the CRC-32/MPEG-2 polynomial with a 4-rounds-per-byte kernel.
  - Pages and main.HMI also mix trailing fields into the calculation.
  - The directory checksum works on LE words over `table + b"ADEC"`.
  - Never hand-patch bytes without recomputing every checksum.
- **Editing an existing project:** in-place editing is not implemented. The editor journals changes
  append-only (it tombstones the old record and appends the new one). Regenerate from the script
  instead of patching an `.HMI` the user has edited in the GUI.
- **Compiling:** `.HMI` → `.tft` only works in the editor, whose compiler is inside an encrypted
  DLL. Don't try to reverse it. Flash the `.tft` with `cli-anything-nextion device upload --yes`
  after the user confirms.

## Light/dark themes and hidden popups

- A theme toggle stays inside the HMI (reference: `projects/fullfill/build_hmi.py`): a global
  int declared in Program.s (`light`), persisted with `repo`/`wepo`, light picture N+offset for each
  dark picture N, every page's `preinit` sets `pic`/`picc`/`pco`/`bco` for both themes, and a small
  timer moves dark picture IDs sent by the MCU to their light twins.
- After each picture import the editor shows an "Import successfully N pieces" popup that must be
  dismissed (OK) before the next import; typing while it is open imports nothing.
- A masked (black) rectangle in a screenshot can be a window of a non-granted app, such as an admin
  PowerShell, hiding editor dialogs. Ask the user to close it.
- Intelligent series repaints whatever lies above a component it redraws, so overlapping text boxes erase
  each other even when empty: `vis obj,0` the ones a screen does not use.
- A unit that must follow a number of any width ("1.500 ml") can be one glyph of the number font:
  `zifont.render_ttf(..., extra={"~": (ttf, " ml", 34, 0.7)})`.
- The editor's "File name" box keeps about 250 characters: import pictures in batches.
