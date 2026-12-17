"""cli-anything-nextion — agent-native CLI for Nextion HMI displays.

Three backends:
  * the Nextion display itself, over serial (send/get/set/listen/upload)
  * Nextion Editor .HMI project files (read-only inspection)
  * the Nextion Editor GUI (open a project, find compiled .tft outputs)

Run with no arguments for the interactive REPL.
"""

from __future__ import annotations

import functools
import json
import os
import shlex
import sys

import click

from . import __version__
from .core import device as dev_mod
from .core import hmi as hmi_mod
from .core import protocol as proto
from .core.session import Session
from .utils import nextion_backend as backend

_session: Session | None = None
_repl_mode = False


def get_session() -> Session:
    global _session
    if _session is None:
        _session = Session()
    return _session


# ── output helpers ───────────────────────────────────────────────────────

def _emit(ctx, data, human=None):
    if ctx.obj["json"]:
        click.echo(json.dumps(data, indent=2, default=str, ensure_ascii=False))
        return
    if human is not None:
        click.echo(human(data) if callable(human) else human)
        return
    _print_human(data)


def _print_human(data, indent=0):
    pad = "  " * indent
    if isinstance(data, dict):
        for k, v in data.items():
            if isinstance(v, (dict, list)) and v:
                click.echo(f"{pad}{k}:")
                _print_human(v, indent + 1)
            else:
                click.echo(f"{pad}{k}: {v}")
    elif isinstance(data, list):
        for item in data:
            if isinstance(item, dict):
                click.echo(pad + "- " + ", ".join(f"{k}={v}" for k, v in item.items()))
            else:
                click.echo(f"{pad}- {item}")
    else:
        click.echo(f"{pad}{data}")


def _table(rows: list[dict], cols: list[str]) -> str:
    if not rows:
        return "(none)"
    widths = {c: max(len(c), *(len(str(r.get(c, ""))) for r in rows)) for c in cols}
    lines = ["  ".join(c.ljust(widths[c]) for c in cols),
             "  ".join("-" * widths[c] for c in cols)]
    for r in rows:
        lines.append("  ".join(str(r.get(c, "")).ljust(widths[c]) for c in cols))
    return "\n".join(lines)


ERRORS = (hmi_mod.HMIError, dev_mod.DeviceError, proto.ProtocolError, FileNotFoundError,
          RuntimeError, KeyError, ValueError)


def handled(fn):
    """Turn known failures into a clear message (JSON-aware) and exit code 1."""
    @functools.wraps(fn)
    def wrapper(*args, **kwargs):
        try:
            return fn(*args, **kwargs)
        except ERRORS as exc:
            ctx = click.get_current_context()
            msg = str(exc).strip("'\"")
            if ctx.obj and ctx.obj.get("json"):
                click.echo(json.dumps({"error": msg, "type": type(exc).__name__}))
            else:
                click.echo(f"Error: {msg}", err=True)
            if _repl_mode:
                return None
            ctx.exit(1)
    return wrapper


def _resolve_hmi(ctx, path: str | None) -> hmi_mod.HMIProject:
    path = path or ctx.obj["hmi"] or get_session().get("hmi")
    if not path:
        raise hmi_mod.HMIError("No HMI project given. Pass a path, use --hmi, or `session set --hmi <file>`.")
    return hmi_mod.load(path)


def _device(ctx) -> dev_mod.NextionDevice:
    s = get_session()
    port = ctx.obj["port"] or s.get("port")
    baud = ctx.obj["baud"] or s.get("baud") or 9600
    return dev_mod.NextionDevice(port, int(baud), timeout=ctx.obj["timeout"],
                                 encoding=s.get("encoding") or proto.ENCODING)


# ── main group ───────────────────────────────────────────────────────────

@click.group(invoke_without_command=True)
@click.option("--json", "use_json", is_flag=True, help="Machine-readable JSON output.")
@click.option("--port", "-p", default=None, help="Serial port (e.g. /dev/ttyUSB0, COM5). Overrides session.")
@click.option("--baud", "-b", type=int, default=None, help="Baud rate. Overrides session.")
@click.option("--hmi", "hmi_path", default=None, help="HMI project file. Overrides session.")
@click.option("--timeout", type=float, default=0.5, show_default=True, help="Serial reply timeout (s).")
@click.option("--dry-run", is_flag=True, help="Do not persist session changes.")
@click.version_option(__version__, prog_name="cli-anything-nextion")
@click.pass_context
def cli(ctx, use_json, port, baud, hmi_path, timeout, dry_run):
    """Agent-native CLI for Nextion HMI displays and Nextion Editor projects."""
    ctx.ensure_object(dict)
    ctx.obj.update(json=use_json, port=port, baud=baud, hmi=hmi_path, timeout=timeout, dry_run=dry_run)
    if ctx.invoked_subcommand is None:
        ctx.invoke(repl)


@cli.result_callback()
@click.pass_context
def _auto_save(ctx, *_args, **_kwargs):
    if _repl_mode or ctx.obj.get("dry_run"):
        return
    s = _session
    if s is not None and s._modified:
        try:
            s.save()
        except OSError as exc:
            click.echo(f"Warning: auto-save failed: {exc}", err=True)


# ── session ──────────────────────────────────────────────────────────────

@cli.group()
def session():
    """Persistent defaults: port, baud, hmi, encoding."""


@session.command("status")
@click.pass_context
@handled
def session_status(ctx):
    """Show current session defaults."""
    _emit(ctx, get_session().status())


@session.command("set")
@click.option("--port", default=None)
@click.option("--baud", type=int, default=None)
@click.option("--hmi", "hmi_path", default=None)
@click.option("--encoding", default=None, help="Text encoding of the display fonts (default iso-8859-1).")
@click.pass_context
@handled
def session_set(ctx, port, baud, hmi_path, encoding):
    """Set one or more defaults (auto-saved unless --dry-run)."""
    s = get_session()
    changes = []
    if hmi_path:
        hmi_mod.load(hmi_path)  # validate before storing
    for key, val in (("port", port), ("baud", baud), ("hmi", hmi_path), ("encoding", encoding)):
        if val is not None:
            changes.append(s.set(key, val))
    if not changes:
        raise ValueError("Nothing to set. Use --port/--baud/--hmi/--encoding.")
    _emit(ctx, {"changes": changes, "session": s.status()})


@session.command("undo")
@click.pass_context
@handled
def session_undo(ctx):
    """Revert the last change made in this process/REPL."""
    h = get_session().undo()
    _emit(ctx, {"undone": h} if h else {"undone": None, "message": "nothing to undo"})


@session.command("clear")
@click.pass_context
@handled
def session_clear(ctx):
    """Reset all defaults."""
    s = get_session()
    s.clear()
    _emit(ctx, s.status())


@session.command("save")
@click.pass_context
@handled
def session_save(ctx):
    """Write the session file now (needed in REPL mode)."""
    _emit(ctx, {"saved": get_session().save()})


# ── hmi (project files) ──────────────────────────────────────────────────

@cli.group()
def hmi():
    """Inspect Nextion Editor .HMI projects (read-only)."""


@hmi.command("info")
@click.argument("path", required=False)
@click.pass_context
@handled
def hmi_info(ctx, path):
    """Model, page/component counts, file layout."""
    _emit(ctx, _resolve_hmi(ctx, path).info())


@hmi.command("pages")
@click.argument("path", required=False)
@click.pass_context
@handled
def hmi_pages(ctx, path):
    """List pages."""
    rows = [p.summary() for p in _resolve_hmi(ctx, path).pages]
    _emit(ctx, rows, lambda r: _table(r, ["index", "name", "components", "locked"]))


@hmi.command("components")
@click.argument("page", required=False)
@click.option("--path", default=None, help="HMI file (else --hmi/session).")
@click.option("--type", "type_filter", default=None, help="Only this type (e.g. Text, Button).")
@click.pass_context
@handled
def hmi_components(ctx, page, path, type_filter):
    """List components (all pages, or one PAGE by name/index)."""
    proj = _resolve_hmi(ctx, path)
    pages = [proj.page(page)] if page is not None else proj.pages
    rows = []
    for p in pages:
        for c in p.components:
            row = {"page": p.name, **c.summary()}
            if type_filter and type_filter.lower() not in row["type"].lower():
                continue
            rows.append(row)
    _emit(ctx, rows, lambda r: _table(
        [{**x, "events": ",".join(x["events"]), "geom": f"{x.get('x','')},{x.get('y','')} {x.get('w','')}x{x.get('h','')}"} for x in r],
        ["page", "id", "name", "type", "geom", "events"]))


@hmi.command("show")
@click.argument("page")
@click.argument("component", required=False)
@click.option("--path", default=None)
@click.pass_context
@handled
def hmi_show(ctx, page, component, path):
    """All attributes + event code of one component (default: the page object)."""
    p = _resolve_hmi(ctx, path).page(page)
    c = p.component(component) if component else p.components[0]
    _emit(ctx, {"page": p.name, **c.to_dict()})


@hmi.command("code")
@click.argument("target", default="Program.s")
@click.option("--path", default=None)
@click.pass_context
@handled
def hmi_code(ctx, target, path):
    """Print code: Program.s (default), PAGE, or PAGE.COMPONENT."""
    proj = _resolve_hmi(ctx, path)
    if target == "Program.s":
        blocks = [{"component": "Program.s", "event": "program", "code": proj.program_s}]
    else:
        page_ref, _, comp_ref = target.partition(".")
        p = proj.page(page_ref)
        comps = [p.component(comp_ref)] if comp_ref else p.components
        blocks = [{"page": p.name, "component": c.name, "event": ev, "code": code}
                  for c in comps for ev, code in c.events.items()]
    _emit(ctx, blocks, lambda b: "\n\n".join(
        f"// {x.get('page') + '.' if x.get('page') else ''}{x['component']} [{x['event']}]\n{x['code']}" for x in b)
        or "(no code)")


@hmi.command("search")
@click.argument("needle")
@click.option("--path", default=None)
@click.option("--case-sensitive", is_flag=True)
@click.pass_context
@handled
def hmi_search(ctx, needle, path, case_sensitive):
    """Search all event code and Program.s."""
    hits = hmi_mod.search_code(_resolve_hmi(ctx, path), needle, ignore_case=not case_sensitive)
    _emit(ctx, hits, lambda h: _table(h, ["page", "component", "event", "line", "text"]))


@hmi.command("export")
@click.argument("path", required=False)
@click.option("-o", "--output", default=None, help="Write text dump here instead of stdout.")
@click.pass_context
@handled
def hmi_export(ctx, path, output):
    """Text dump of the whole project (diff/review friendly)."""
    text = hmi_mod.export_text(_resolve_hmi(ctx, path))
    if output:
        with open(output, "w", encoding="utf-8") as f:
            f.write(text)
        _emit(ctx, {"output": os.path.abspath(output), "bytes": len(text.encode())})
    elif ctx.obj["json"]:
        _emit(ctx, {"text": text})
    else:
        click.echo(text, nl=False)


# ── device (real display over serial) ────────────────────────────────────

@cli.group()
def device():
    """Control a Nextion display over serial."""


@device.command("ports")
@click.pass_context
@handled
def device_ports(ctx):
    """List serial ports (and Windows COM ports when running in WSL)."""
    data = backend.list_ports()

    def human(d):
        out = ["Local ports:", _table(d["local"], ["device", "description"])]
        if "windows" in d:
            out += ["", "Windows COM ports:", _table(d["windows"], ["port", "name"]), "", d["hint"]]
        return "\n".join(out)
    _emit(ctx, data, human)


@device.command("detect")
@click.option("--save/--no-save", default=True, help="Store found port+baud in the session.")
@click.pass_context
@handled
def device_detect(ctx, save):
    """Find the baud rate by trying `connect` at common rates."""
    port = ctx.obj["port"] or get_session().get("port")
    if not port:
        raise dev_mod.DeviceError("No port. Use --port (see `device ports`).")
    bauds = [ctx.obj["baud"]] + proto.BAUD_RATES if ctx.obj["baud"] else None
    info = dev_mod.detect_baud(port, bauds)
    if save:
        get_session().set("port", port)
        get_session().set("baud", info["baud"])
    _emit(ctx, info)


@device.command("info")
@click.pass_context
@handled
def device_info(ctx):
    """Handshake (`connect`): model, firmware, serial, flash size."""
    with _device(ctx) as d:
        _emit(ctx, d.connect())


@device.command("send", context_settings={"ignore_unknown_options": True})
@click.argument("instruction", nargs=-1, required=True)
@click.option("--wait", type=float, default=None, help="Seconds to collect replies.")
@click.pass_context
@handled
def device_send(ctx, instruction, wait):
    """Send a raw instruction, e.g. `device send page 1` or `device send 'vis b0,0'`."""
    cmd = " ".join(instruction)
    with _device(ctx) as d:
        _emit(ctx, d.send(cmd, timeout=wait))


@device.command("get")
@click.argument("expr")
@click.pass_context
@handled
def device_get(ctx, expr):
    """Read an attribute: `device get t0.txt`, `device get page1.n0.val`, `device get dim`."""
    with _device(ctx) as d:
        val = d.get(expr)
    _emit(ctx, {"expr": expr, "value": val}, lambda r: str(r["value"]))


@device.command("set", context_settings={"ignore_unknown_options": True})
@click.argument("target")
@click.argument("value")
@click.option("--text", is_flag=True, help="Force VALUE to be sent as a string.")
@click.pass_context
@handled
def device_set(ctx, target, value, text):
    """Assign: `device set t0.txt "Hello"`, `device set n0.val 42`."""
    v = value if text else proto.parse_value(value)
    with _device(ctx) as d:
        res = d.set(target, v)
    _emit(ctx, res, lambda r: f"OK {r['command']}")


@device.command("page")
@click.argument("page", required=False)
@click.pass_context
@handled
def device_page(ctx, page):
    """Switch to PAGE (name or index), or print the current page."""
    with _device(ctx) as d:
        if page is not None:
            d.send(f"page {page}")
        cur = d.current_page()
    _emit(ctx, {"page": cur}, lambda r: f"page {r['page']}")


@device.command("dim")
@click.argument("level", type=click.IntRange(0, 100))
@click.option("--persist", is_flag=True, help="Use dims= (saved across power cycles).")
@click.pass_context
@handled
def device_dim(ctx, level, persist):
    """Backlight 0-100."""
    with _device(ctx) as d:
        _emit(ctx, d.send(f"{'dims' if persist else 'dim'}={level}"))


@device.command("sleep")
@click.argument("state", type=click.Choice(["on", "off"]))
@click.pass_context
@handled
def device_sleep(ctx, state):
    """Put the display to sleep (on) or wake it (off)."""
    with _device(ctx) as d:
        _emit(ctx, d.send(f"sleep={1 if state == 'on' else 0}"))


@device.command("reset")
@click.pass_context
@handled
def device_reset(ctx):
    """Reboot the display (`rest`)."""
    with _device(ctx) as d:
        d.write("rest")
        frames = d.drain(1.5)
    _emit(ctx, {"command": "rest", "replies": frames})


@device.command("listen")
@click.option("--seconds", type=float, default=10, show_default=True)
@click.pass_context
@handled
def device_listen(ctx, seconds):
    """Print events from the display (touch, page, numbers, strings)."""
    events = []
    with _device(ctx) as d:
        for ev in d.listen(seconds):
            events.append(ev)
            if not ctx.obj["json"]:
                click.echo(json.dumps(ev, ensure_ascii=False))
    if ctx.obj["json"]:
        _emit(ctx, events)


@device.command("upload")
@click.argument("tft")
@click.option("--upload-baud", type=int, default=None, help="Baud for the transfer (default: current).")
@click.option("--yes", is_flag=True, help="Required: confirms overwriting the display firmware.")
@click.pass_context
@handled
def device_upload(ctx, tft, upload_baud, yes):
    """Flash a compiled .tft to the display (protocol v1.2)."""
    if not yes:
        raise ValueError("Uploading replaces the display's project. Re-run with --yes to confirm.")
    meta = backend.tft_info(tft)
    last = [-1]

    def progress(done, total):
        pct = int(done * 100 / total)
        if not ctx.obj["json"] and pct != last[0] and pct % 5 == 0:
            last[0] = pct
            click.echo(f"\r  upload {pct:3d}% ({done}/{total})", nl=False, err=True)
    with _device(ctx) as d:
        res = d.upload(tft, upload_baud=upload_baud, progress=progress)
    if not ctx.obj["json"]:
        click.echo("", err=True)
    res["tft"] = meta
    _emit(ctx, res)


# ── editor (real Nextion Editor GUI) ─────────────────────────────────────

@cli.group()
def editor():
    """Nextion Editor integration (open projects, find compiled .tft)."""


@editor.command("locate")
@click.pass_context
@handled
def editor_locate(ctx):
    """Find the installed Nextion Editor."""
    _emit(ctx, backend.editor_info())


@editor.command("open")
@click.argument("path", required=False)
@click.pass_context
@handled
def editor_open(ctx, path):
    """Open an HMI project in the Nextion Editor GUI."""
    path = path or ctx.obj["hmi"] or get_session().get("hmi")
    if not path:
        raise ValueError("No HMI project given.")
    hmi_mod.load(path)
    _emit(ctx, backend.open_in_editor(path))


@editor.command("recent")
@click.pass_context
@handled
def editor_recent(ctx):
    """Projects from the editor's open history."""
    _emit(ctx, backend.recent_projects(), lambda r: _table(r, ["path", "exists"]))


@editor.command("outputs")
@click.pass_context
@handled
def editor_outputs(ctx):
    """.tft files compiled by the editor (File > Output / Compile)."""
    _emit(ctx, backend.find_tft_outputs(), lambda r: _table(r, ["path", "size", "model"]))


@editor.command("tft-info")
@click.argument("path")
@click.pass_context
@handled
def editor_tft_info(ctx, path):
    """Size, sha256 and target model of a .tft file."""
    _emit(ctx, backend.tft_info(path))


# ── REPL ─────────────────────────────────────────────────────────────────

@cli.command(hidden=True)
@click.pass_context
def repl(ctx):
    """Interactive mode."""
    global _repl_mode
    from .utils.repl_skin import ReplSkin
    _repl_mode = True
    skin = ReplSkin("nextion", version=__version__)
    skin.print_banner()
    pt = skin.create_prompt_session()
    s = get_session()
    commands = {
        "session status|set|undo|save|clear": "Defaults: port, baud, hmi, encoding",
        "hmi info|pages|components|show|code|search|export": "Inspect .HMI projects",
        "device ports|detect|info|send|get|set|page|dim|sleep|reset|listen|upload": "Serial control",
        "editor locate|open|recent|outputs|tft-info": "Nextion Editor GUI",
        "json on|off": "Toggle JSON output",
        "help / exit": "",
    }
    use_json = ctx.obj["json"]
    while True:
        name = os.path.basename(s.get("hmi") or "") or (s.get("port") or "")
        try:
            line = skin.get_input(pt, project_name=name, modified=s._modified)
        except (EOFError, KeyboardInterrupt):
            break
        line = (line or "").strip()
        if not line:
            continue
        if line in ("exit", "quit", "q"):
            break
        if line == "help":
            skin.help(commands)
            continue
        if line.startswith("json "):
            use_json = line.split()[1] == "on"
            skin.info(f"JSON output {'on' if use_json else 'off'}")
            continue
        try:
            args = shlex.split(line)
        except ValueError as exc:
            skin.error(str(exc))
            continue
        base = ["--json"] if use_json else []
        for opt, key in (("--port", "port"), ("--baud", "baud"), ("--hmi", "hmi")):
            if ctx.obj[key]:
                base += [opt, str(ctx.obj[key])]
        try:
            cli.main(base + args, standalone_mode=False, obj={})
        except click.ClickException as exc:
            exc.show()
        except click.exceptions.Exit:
            pass
        except click.Abort:
            pass
    if s._modified:
        skin.warning("Session has unsaved changes (run `session save` next time to keep them).")
    skin.print_goodbye()
    _repl_mode = False


def main():
    cli(obj={})


if __name__ == "__main__":
    main()
