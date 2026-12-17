# cli-anything-nextion — Test Plan & Results

## Test Inventory Plan

| File | Planned | Scope |
|------|---------|-------|
| `test_core.py` | ~30 | protocol encode/decode, frame splitting, HMI parser on synthetic files, session persistence |
| `test_full_e2e.py` | ~22 | real HMI file, real Nextion Editor install, emulated display over a pty, installed-CLI subprocess runs, optional real hardware |

Helpers: `hmi_builder.py` writes synthetic `.HMI` files in the real on-disk layout;
`fake_nextion.py` is a display emulator bound to a pseudo-terminal that speaks the
Nextion serial protocol (connect/comok, get/assign, sendme, bkcmd return codes,
touch events, `whmi-wris` upload with 0x05/0x08 acks).

## Unit Test Plan (`test_core.py`)

- **protocol.py** (14): `encode` terminator and 0xFF rejection; `quote` escaping of `"`, `\`, newline;
  `assign` int vs text; `parse_value`; `split_frames` with fixed-length number frames containing 0xFF
  (-1), partial buffers, mixed streams; `decode_frame` for touch/page/xy/string/number/return/startup/
  comok; `parse_comok`; `upload_command` v1.2/v1.0 and empty-file guard; `check_return`.
- **hmi.py** (10): load synthetic multi-page project; model lookup; page/component lookup by name and
  index; unknown page/component errors; Variable (string) typing; event decoding; `search_code`;
  `export_text`; rejection of non-HMI files (empty, random bytes, missing main.HMI, truncated entry).
- **session.py** (6): defaults, set/save/reload round-trip, baud validation, unknown key, undo, clear.

## E2E Test Plan (`test_full_e2e.py`)

- **Real HMI file** — parse the user's Nextion Editor 1.68 project (`NEXTION_TEST_HMI`): model is a known
  Nextion model, ≥1 page, Program.s contains `page 0`, text export round-trips.
- **Real Nextion Editor** — `editor locate` finds `Nextion Editor.exe`; `tft-info` on an emitted file.
- **Emulated display (pty)** — handshake, get/set text and numbers, page switch + `sendme`,
  error return code surfaces as an error, event listening, baud detection, and a full TFT upload
  where the emulator requests a skip (0x08) and the received bytes are compared to the file.
- **CLI subprocess** (`_resolve_cli("cli-anything-nextion")`) — `--help`, `--json hmi info`,
  `hmi components/code/search/export`, `session set` auto-save vs `--dry-run`, `device info/set/get/page`
  against the emulator, error JSON on a missing file.
- **Real hardware** (`NEXTION_PORT=/dev/ttyUSB0`) — `connect`, `sendme`, `get dim`. Opt-in only:
  it needs a physical display wired to the machine.

## Realistic Workflow Scenarios

1. **Project review** — Simulates: reviewing a teammate's HMI before flashing. Ops: `hmi info` → `pages`
   → `components` → `search "printh"` → `export -o`. Verified: counts match, hits point at real lines,
   export file contains every page/component.
2. **Bench bring-up** — Simulates: first contact with an unknown display. Ops: `device detect` (baud scan)
   → session saved → `device info` uses stored port/baud. Verified: session file contents, model string.
3. **Live UI driving** — Simulates: an agent updating a dashboard. Ops: `page 1` → `set t0.txt` →
   `get t0.txt` → `set n0.val -1` → `get n0.val`. Verified: values read back from the device.
4. **Firmware flash** — Simulates: deploying a compiled `.tft`. Ops: `upload --yes`. Verified: refuses
   without `--yes`; emulator received exactly the file bytes (minus the skipped region).

## Test Results (2026-12-17)

Run: `NEXTION_TEST_HMI=<your-project.HMI> CLI_ANYTHING_FORCE_INSTALLED=1 python -m pytest cli_anything/nextion/tests -v --tb=no`

```
cli_anything/nextion/tests/test_core.py::TestEncoding::test_encode_appends_terminator PASSED [  1%]
cli_anything/nextion/tests/test_core.py::TestEncoding::test_encode_rejects_ff PASSED [  3%]
cli_anything/nextion/tests/test_core.py::TestEncoding::test_quote_escapes PASSED [  4%]
cli_anything/nextion/tests/test_core.py::TestEncoding::test_assign_int_and_text PASSED [  6%]
cli_anything/nextion/tests/test_core.py::TestEncoding::test_parse_value PASSED [  8%]
cli_anything/nextion/tests/test_core.py::TestEncoding::test_upload_command PASSED [  9%]
cli_anything/nextion/tests/test_core.py::TestFrames::test_number_with_ff_payload PASSED [ 11%]
cli_anything/nextion/tests/test_core.py::TestFrames::test_partial_buffer_kept PASSED [ 13%]
cli_anything/nextion/tests/test_core.py::TestFrames::test_mixed_stream PASSED [ 14%]
cli_anything/nextion/tests/test_core.py::TestFrames::test_touch_decode PASSED [ 16%]
cli_anything/nextion/tests/test_core.py::TestFrames::test_touch_xy_decode PASSED [ 18%]
cli_anything/nextion/tests/test_core.py::TestFrames::test_return_codes PASSED [ 19%]
cli_anything/nextion/tests/test_core.py::TestFrames::test_startup_and_ready PASSED [ 21%]
cli_anything/nextion/tests/test_core.py::TestFrames::test_comok PASSED   [ 22%]
cli_anything/nextion/tests/test_core.py::TestHMI::test_info PASSED       [ 24%]
cli_anything/nextion/tests/test_core.py::TestHMI::test_page_lookup PASSED [ 26%]
cli_anything/nextion/tests/test_core.py::TestHMI::test_component_lookup_and_attrs PASSED [ 27%]
cli_anything/nextion/tests/test_core.py::TestHMI::test_variable_string_type PASSED [ 29%]
cli_anything/nextion/tests/test_core.py::TestHMI::test_events PASSED     [ 31%]
cli_anything/nextion/tests/test_core.py::TestHMI::test_search PASSED     [ 32%]
cli_anything/nextion/tests/test_core.py::TestHMI::test_export_text PASSED [ 34%]
cli_anything/nextion/tests/test_core.py::TestHMI::test_all_code_blocks PASSED [ 36%]
cli_anything/nextion/tests/test_core.py::TestHMI::test_rejects_non_hmi[] PASSED [ 37%]
cli_anything/nextion/tests/test_core.py::TestHMI::test_rejects_non_hmi[\x01\x02] PASSED [ 39%]
cli_anything/nextion/tests/test_core.py::TestHMI::test_rejects_non_hmi[payload2] PASSED [ 40%]
cli_anything/nextion/tests/test_core.py::TestHMI::test_rejects_non_hmi[\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00] PASSED [ 42%]
cli_anything/nextion/tests/test_core.py::TestHMI::test_missing_file PASSED [ 44%]
cli_anything/nextion/tests/test_core.py::TestSession::test_defaults PASSED [ 45%]
cli_anything/nextion/tests/test_core.py::TestSession::test_roundtrip PASSED [ 47%]
cli_anything/nextion/tests/test_core.py::TestSession::test_validation PASSED [ 49%]
cli_anything/nextion/tests/test_core.py::TestSession::test_unchanged_not_modified PASSED [ 50%]
cli_anything/nextion/tests/test_core.py::TestSession::test_undo PASSED   [ 52%]
cli_anything/nextion/tests/test_core.py::TestSession::test_clear_and_corrupt PASSED [ 54%]
cli_anything/nextion/tests/test_full_e2e.py::TestRealHMI::test_parse_real_project PASSED [ 55%]
cli_anything/nextion/tests/test_full_e2e.py::TestRealHMI::test_real_program_s PASSED [ 57%]
cli_anything/nextion/tests/test_full_e2e.py::TestRealHMI::test_real_export PASSED [ 59%]
cli_anything/nextion/tests/test_full_e2e.py::TestRealEditor::test_locate PASSED [ 60%]
cli_anything/nextion/tests/test_full_e2e.py::TestRealEditor::test_tft_info PASSED [ 62%]
cli_anything/nextion/tests/test_full_e2e.py::TestEmulatedDevice::test_connect PASSED [ 63%]
cli_anything/nextion/tests/test_full_e2e.py::TestEmulatedDevice::test_get_set_text_and_number PASSED [ 65%]
cli_anything/nextion/tests/test_full_e2e.py::TestEmulatedDevice::test_page_switch PASSED [ 67%]
cli_anything/nextion/tests/test_full_e2e.py::TestEmulatedDevice::test_error_code_raises PASSED [ 68%]
cli_anything/nextion/tests/test_full_e2e.py::TestEmulatedDevice::test_listen_touch PASSED [ 70%]
cli_anything/nextion/tests/test_full_e2e.py::TestEmulatedDevice::test_detect_baud PASSED [ 72%]
cli_anything/nextion/tests/test_full_e2e.py::TestEmulatedDevice::test_detect_none PASSED [ 73%]
cli_anything/nextion/tests/test_full_e2e.py::TestEmulatedDevice::test_upload_with_skip PASSED [ 75%]
cli_anything/nextion/tests/test_full_e2e.py::TestEmulatedDevice::test_upload_full PASSED [ 77%]
cli_anything/nextion/tests/test_full_e2e.py::TestEmulatedDevice::test_no_port PASSED [ 78%]
cli_anything/nextion/tests/test_full_e2e.py::TestEmulatedDevice::test_bad_port PASSED [ 80%]
cli_anything/nextion/tests/test_full_e2e.py::TestCLISubprocess::test_help PASSED [ 81%]
cli_anything/nextion/tests/test_full_e2e.py::TestCLISubprocess::test_hmi_info_real PASSED [ 83%]
cli_anything/nextion/tests/test_full_e2e.py::TestCLISubprocess::test_hmi_workflow PASSED [ 85%]
cli_anything/nextion/tests/test_full_e2e.py::TestCLISubprocess::test_show_component PASSED [ 86%]
cli_anything/nextion/tests/test_full_e2e.py::TestCLISubprocess::test_session_autosave_and_dry_run PASSED [ 88%]
cli_anything/nextion/tests/test_full_e2e.py::TestCLISubprocess::test_device_workflow PASSED [ 90%]
cli_anything/nextion/tests/test_full_e2e.py::TestCLISubprocess::test_device_error_json PASSED [ 91%]
cli_anything/nextion/tests/test_full_e2e.py::TestCLISubprocess::test_upload_requires_yes PASSED [ 93%]
cli_anything/nextion/tests/test_full_e2e.py::TestCLISubprocess::test_missing_file_error PASSED [ 95%]
cli_anything/nextion/tests/test_full_e2e.py::TestCLISubprocess::test_editor_locate PASSED [ 96%]
cli_anything/nextion/tests/test_full_e2e.py::TestRealDisplay::test_connect SKIPPED [ 98%]
cli_anything/nextion/tests/test_full_e2e.py::TestRealDisplay::test_sendme_and_dim SKIPPED [100%]
======================== 59 passed, 2 skipped in 17.37s ========================
```

### Summary

- 61 collected: **59 passed, 0 failed, 2 skipped** (~17 s), installed `cli-anything-nextion` used for subprocess tests.
- Real artifacts: user project `your-project.HMI` (NX4827T043, 1 page) parsed; real `Nextion Editor.exe` located and validated (MZ header).

### Coverage notes / gaps

- **Real display not tested yet**: `TestRealDisplay` (2 tests) is opt-in via `NEXTION_PORT`; all serial paths were exercised against the pty emulator (same pyserial stack, real protocol bytes).
- `.tft` upload verified byte-for-byte against the emulator incl. 0x08 skip; not yet against a physical bootloader.
- `editor open` (launches the GUI) is not exercised automatically to avoid opening windows during tests.
- The real project is nearly empty (one page, no widgets); component/event parsing is covered by synthetic multi-page HMI files built in the real layout.

## Test Results — HMI writer + checksums (2026-12-17)

`NEXTION_TEST_HMI=<your-project.HMI> CLI_ANYTHING_FORCE_INSTALLED=1 pytest cli_anything/nextion/tests -q`
→ **70 passed, 2 skipped** (real-display tests, no adapter attached).

- `core/checksum.py` reproduces the directory, page and main.HMI checksums of two editor-authored
  files (user project: 3/3; Nextion2Text example: 16/16).
- Writer output: directory checksum, mirror at 0x80000, markers, and every page/main checksum verified
  (`TestWriter.test_checksums_valid`).
- Manual, Nextion Editor 1.68 on Windows: `examples/out/Dispenser_5in.HMI` opens, compiles with
  **0 errors, 0 warnings** (TFT 434,760 bytes), and in the Debug simulator `click cHot,0`,
  `click b500,0`, `click bGo,0`, `click bStop,0` emit `55 02 00`, `55 03 F4 01`, `55 01 00 F4 01`,
  `55 00` (each + `FF FF FF`) and switch pages as designed.
- Negative controls in the editor: stale directory checksum → "Wrong resource file or resource file
  has been damaged"; stale page checksum → "Version mismatch" / "Loading Page Failed".
