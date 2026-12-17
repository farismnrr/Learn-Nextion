# Nextion — Harness SOP

## Phase 1: Analysis

| Aspect | Finding |
|--------|---------|
| GUI | Nextion Editor 1.68 (Windows, .NET, closed source). No command-line flags, no scripting API. |
| Backend engine | The display firmware. It executes the *Nextion Instruction Set* received over UART (`cmd\xff\xff\xff`) and replies with return codes / data frames. |
| Native project format | `.HMI` — undocumented binary: entry table → `main.HMI` (model CRC), `Program.s` (startup script), `N.pa` pages (CRC-protected), `N.i` images. Components are `att-N` attribute groups + `codes*` event-code groups. |
| Build artifact | `.tft` — produced only by the editor's compiler (File ▸ Output / Compile). |
| Deploy path | Upload protocol v1.2: `whmi-wris size,baud,1` → 0x05 ack → 4096-byte chunks, each acked with 0x05 or 0x08+offset (skip/resume). |
| Existing CLIs | None from the vendor. Community: Nextion2Text (read-only HMI dump, MPL-2.0) — used only as format reference. |

## GUI action → CLI mapping

| GUI action | Harness command | Executed by |
|------------|-----------------|-------------|
| Debug ▸ send instruction | `device send` | display |
| Debug ▸ watch attribute | `device get` / `device listen` | display |
| Upload | `device upload --yes` | display bootloader |
| Project tree / attribute pane | `hmi pages/components/show` | parser |
| Event code editor | `hmi code/search/export` | parser |
| File ▸ Open | `editor open` | Nextion Editor |
| File ▸ Output | (GUI only) then `editor outputs` | Nextion Editor |

## Phase 2: Design

- Command groups: `session`, `hmi`, `device`, `editor`; REPL by default.
- State: session JSON (port, baud, hmi, encoding) with file locking, auto-save + `--dry-run`, undo.
- Output: human tables, `--json` everywhere; errors as `{"error", "type"}` + exit 1.

## Known gaps

- `.HMI` generation (`core/hmi_writer.py`) covers page, text, number, button, variable and timer
  components; in-place editing of an existing project and compilation are not implemented, so only
  the editor's compiler produces `.tft`. Checksums (`core/checksum.py`) follow the algorithms
  documented by newmatik/nextion-hmi-writer (MIT) and are verified against editor-authored files.
- No preview bundles: there is no headless renderer; a truthful preview would require a screenshot
  of the physical display.
- Attribute meaning for some component-specific fields is raw (numbers as stored).
