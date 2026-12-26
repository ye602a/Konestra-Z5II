#!/usr/bin/env python3
"""Offline checks for native menu cold boots. No firmware or GUI required."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
from typing import NamedTuple

import replay
import verdict

PREVIEW, PHOTO, TABS, SETUP, MAIN, HELLO = 1590, 26, 1, 663, 1458, 1588
APPLV, APPMENU = "0xa028342c8", "0xa028496e0"
ROOT, ROW_DRAW = 0xa028f9fc0, 0x4032a150
DEPTH = {PREVIEW: 1, PHOTO: 2, TABS: 1, SETUP: 2, MAIN: 3, HELLO: 4}
COUNTS = {PREVIEW: 0, PHOTO: 43, TABS: 7, SETUP: 40, MAIN: 2, HELLO: 2}
KEYS = {"menu": 67, "left": 35, "right": 34, "up": 36, "down": 37, "center": 42, "ok": 74}
EVENTS = {"menu": 682, "left": 689, "right": 690, "up": 687, "down": 688, "center": 695, "ok": 730}
UI_FIELDS = ("magic publication reason stock labels languages arena_bytes version setup_enter main_open "
             "hello_enter hello_open back close actions rejected queued delivered consumed counter "
             "module_stage serial control event revision repaint paint_error last_route last_seq "
             "task_error last_page stage_offset").split()
MODES = ("stock", "full", "bad-hello", "omit-hello")
METRICS = ("lit", "top", "end", "rows", "gray")
SCHEMA = "fenestra-z5ii.native-menu/v1"


class Step(NamedTuple):
    name: str
    key: str
    page: int
    row: int
    presses: int


def scenario(mode, extra=0, cycles=0):
    if type(cycles) is not int or not 0 <= cycles <= 10 or (cycles and (mode != "full" or extra)):
        raise ValueError("cycles require the full card without extra activations")
    if mode not in MODES or type(extra) is not int or not 0 <= extra <= (7 if mode == "full" else 0):
        raise ValueError("unsupported UI scenario")
    plan = []

    def add(name, key, page, row=0, presses=None):
        before = plan[-1].presses if plan else 0
        plan.append(Step(name, key, page, row, before if presses is None else presses))

    add("preview", "", PREVIEW)
    add("photo", "menu", PHOTO)
    add("tabs", "left", TABS)
    for row in range(1, 5):
        add("tab_" + str(row), "down", TABS, row)
    if cycles:
        # Alternate the actual entry, activation and exit bindings. Return
        # to a settled live view between cycles without resetting the VM.
        select = ("right", "ok", "center")
        for n in range(cycles):
            suffix = f"_{n+1:02d}"
            if n:
                add("reopen" + suffix, "menu", TABS, 4)
            add("setup" + suffix, "right", SETUP)
            # Leaving via the visible Back row preserves the native cursor
            # on both pages. Navigate to the first row with a real key.
            retained = n > 0 and n % 3 == 0
            add("main" + suffix, select[n % 3], MAIN, int(retained))
            if retained:
                add("main_first" + suffix, "up", MAIN)
            add("hello" + suffix, select[(n+1) % 3], HELLO, int(retained))
            if retained:
                add("hello_first" + suffix, "up", HELLO)
            add("activate" + suffix, select[(n+2) % 3], HELLO, presses=n+1)
            if n % 3 == 2:
                add("hello_back" + suffix, "down", HELLO, 1)
                add("back_parent" + suffix, "ok", MAIN)
                add("parent_back" + suffix, "down", MAIN, 1)
                add("back_setup" + suffix, "center", SETUP)
            else:
                key = "left" if n % 3 else "menu"
                add("back_parent" + suffix, key, MAIN)
                add("back_setup" + suffix, key, SETUP)
            add("root" + suffix, "menu", TABS, 4)
            add("exit" + suffix, "menu", PREVIEW)
        return plan
    add("setup", "right", SETUP)
    add("setup_next", "down", SETUP, 1)
    add("setup_first", "up", SETUP)
    if mode == "full":
        add("fenestra", "right", MAIN)
        add("hello", "right", HELLO)
        add("ok", "ok", HELLO, presses=1)
        add("center", "center", HELLO, presses=2)
        add("back_row", "down", HELLO, 1)
        add("action_row", "up", HELLO)
        add("left_parent", "left", MAIN)
        add("left_setup", "left", SETUP)
    add("wrench", "menu", TABS, 4)
    add("exit", "menu", PREVIEW)
    if mode == "full":
        add("reopen", "menu", TABS, 4)
        add("setup_again", "right", SETUP)
        add("fenestra_again", "right", MAIN)
        add("retained", "right", HELLO)
        add("right", "right", HELLO, presses=3)
        for i in range(extra):
            add(f"repeat_{i+1}", ("ok", "center", "right")[i % 3], HELLO, presses=i+4)
            if extra == 7 and i != extra - 1:
                add(f"down_{i+1}", "down", HELLO, 1)
                add(f"up_{i+1}", "up", HELLO)
        add("hello_back", "down", HELLO, 1)
        add("back_parent", "center", MAIN)
        add("parent_back", "down", MAIN, 1)
        add("back_setup", "ok", SETUP)
        add("root", "menu", TABS, 4)
        add("finish", "menu", PREVIEW)
    return plan


def summary(values):
    a = values.split()
    return dict(zip(METRICS, map(int, a[:-1]), strict=True), rgb=a[-1])


def shot_name(index, step):
    return f"{index:02d}_{step.name}.png"


def frame_ready(frame, step, landscape=False):
    if not frame or frame["lit"] < 200000 or frame["width"] != 1280 or frame["height"] != 960:
        return False
    if step.page == PREVIEW:
        # Upstream sends a half shutter during boot. Wait for its indicator
        # (r050 on this input) to yield to the idle card count (120).
        return (frame["gray"] > 1000000 and frame["rows"] == 0 and
                frame["rgb"] == REFERENCES["preview.landscape" if landscape else "preview.idle"])
    if frame["gray"] >= 100000 or frame["lit"] >= 900000:
        return False
    if step.page == TABS:
        return frame["rows"] == 0 and frame["lit"] > 500000
    top = (315 if step.page in (HELLO, MAIN) else 237) + 77 * step.row
    return abs(frame["top"] - top) <= 2 and 72 <= frame["rows"] <= 77 and frame["lit"] < (
        280000 if step.page in (MAIN, HELLO) else 650000)


def matches(s, step, full):
    if (s.get("app"), s.get("depth"), s.get("id"), s.get("selected"), s.get("count")) != (
            APPLV if step.page == PREVIEW else APPMENU, DEPTH[step.page], step.page, step.row,
            COUNTS[step.page] + int(full and step.page == SETUP)):
        return False
    if step.page in (SETUP, MAIN, HELLO) and s.get("first") != 0:
        return False
    if full:
        ui = s.get("ui", {})
        if ui.get("publication") != 5 or ui.get("consumed") != step.presses or ui.get("repaint") != step.presses:
            return False
    return True


def check(d, manifest, folder=None, scanout=None):
    try:
        return evaluate(d, manifest, folder, scanout)
    except (KeyError, TypeError, ValueError, IndexError, AttributeError, OSError, subprocess.SubprocessError) as exc:
        return ["incomplete native run (" + type(exc).__name__ + ")"]


def evaluate(d, manifest, folder, scanout):
    mode, meta, frames = d["mode"], d["native"], d["menu"]
    cycles = meta.get("cycles", 0)
    plan = scenario(mode, meta["extra"], cycles)
    visits = cycles or (2 if mode == "full" else 1)
    errors = verdict.check(d, manifest, interactive_presses=plan[-1].presses)

    def need(ok, msg):
        if not ok:
            errors.append(msg)

    errors.extend(physical(d, manifest))
    need(not meta["stopped_at"] and len(frames) == len(plan), "incomplete menu sequence")
    need(meta["schema"] == SCHEMA and meta["vr_unchanged"] is True and not meta["ready_masks"] and
         meta["nv12"] is True and meta["sensor"] == SENSOR, "unexpected sensor, VR or ready injection")
    landscape = meta.get("imu_mg") == [1000, 0, 0]
    need("imu_mg" not in meta or landscape, "unknown posture")
    need((landscape or meta["rotation"]) and all(r == [960, 1280, 1280, 960, 2048, -2048, 2619392]
                                              for r in meta["rotation"]), "invalid FIFO commit")
    need(verdict.DIGEST.fullmatch(meta["scanout"]) and d["inputs"]["li"] ==
         "59be11e23d53025c3fb1e5c6471b09911894effa061313aaa06627ed89f350ae" and
         d["profile"] == "1ad41ba956a66aa32535c489360ea761b7b317f40d213df4e54fd2005ad2f0a0",
         "unknown recorder, profile or LI")
    if len(frames) != len(plan):
        return errors

    full = mode == "full"
    events = []
    reports = [""]
    last = None
    screens = {}
    for i, (s, step) in enumerate(zip(frames, plan, strict=True)):
        name, key, pg, row, n = step
        f = s["frame"]
        need(s["name"] == name and s["key"] == key and matches(s, step, full), name + " state")
        need(s["pointer"] == hex(ROOT + pg*96) and s["stride"] == 8 and
             s["kind"] == (5 if pg == PREVIEW else 2), name + " page layout")
        need(frame_ready(f, step, landscape) and not f["seq"] % 2 and f["seq"] > 0 and f["ticks"] > 0 and
             verdict.DIGEST.fullmatch(f["sha256"]) and verdict.DIGEST.fullmatch(f["rgb"]) and
             s["png"] == shot_name(i, step), name + " scanout")
        if last:
            need(last["at"] <= s["pressed"] < s["released"] < s["at"] <= d["wall_seconds"] and
                 70 <= meta["hold_ms"] <= 450 and
                 s["pressed"] <= meta["clocked"][2*i-1][0] < s["released"] <=
                 meta["clocked"][2*i][0] < s["at"] and
                 meta["hold_ms"] - 1 <= 1000*(s["released"] - meta["clocked"][2*i-1][0]) <
                 meta["hold_ms"] + 300, name + " timing")
            need(f["ticks"] > last["frame"]["ticks"] and f["seq"] > last["frame"]["seq"] and
                 f["rgb"] != last["frame"]["rgb"], name + " stale frame")
            reports.extend((key, ""))
            if last["id"] != PREVIEW:
                events.append([last["id"], EVENTS[key], last["selected"]])
        else:
            need(s["pressed"] is None and s["released"] is None, "base key")
        need(s["ready"] == [0]*5, name + " APPLV model changed")
        if pg == PREVIEW:
            need(s["pools"] == frames[0]["pools"] and len(s["pools"]) == 2 and
                 s["pools"][0] >= 800 and s["pools"][1] == 1, name + " preview resource count")
        if pg == SETUP:
            stock = [14140, 14771, 14781, 14171, 14160]
            need(s["rows"][:5+int(full)] == ([32766] if full else []) + stock and
                 (s["descriptor"] == "0xa028cdbc0") != full, name + " setup origin")
        if pg in (MAIN, HELLO):
            need(s["rows"] == ([32757, 32755] if pg == MAIN else [32672, 32673]), name + " native row IDs")
            need(s["pools"] == ([11, 9] if pg == MAIN else [10, 9]), name + " row resources")
        anchor = rgb_key(full, pg, row, n, name, landscape)
        if anchor:
            # M2 explicitly shortens the unmeasured battery fallback to "Hello".
            refs = M2_REFERENCES if manifest.get("sd_only") and pg in (MAIN, HELLO) else REFERENCES
            need(refs.get(anchor) == f["rgb"], name + " unexpected RGB content")
        if pg in (MAIN, HELLO, SETUP):
            ident = (pg, row, n if pg == HELLO else None)
            need(screens.setdefault(ident, f["rgb"]) == f["rgb"], name + " reentry mismatch")

        if full:
            ui = s["ui"]
            need(set(ui) == set(UI_FIELDS) and ui["magic"] == 0x35554946 and ui["version"] == 1 and
                 ui["stage_offset"] == 0x37f0 and ui["module_stage"] == 2 and ui["revision"] == 2 and
                 ui["stock"] == 51 and ui["languages"] == 29 and ui["labels"] == 4 and
                 (0 < ui["arena_bytes"] < 150000 if manifest.get("m1_profile") == "m1-menu"
                  else 6812136 < ui["arena_bytes"] < 8*1024*1024), name + " resource trace")
            need(not any(ui[x] for x in ("reason", "rejected", "paint_error", "last_route", "task_error")),
                 name + " UI error")
            need(s["module"] == [2, n] and s["returns"] == ui["last_seq"] == 3 + 2*n and
                 all(ui[x] == n for x in ("actions", "queued", "delivered", "consumed", "counter",
                                           "serial", "repaint")) and
                 [ui["control"], ui["event"]] == ([2, 1] if n else [0, 0]), name + " EL0 consumption")
        else:
            need("module" not in s and s.get("ui", {}).get("publication", 0) == 0 and
                 ("ui" in s) == (mode != "stock"), name + " unexpected publication")
        if folder:
            # Derive the filename from the plan, never trust a path in a receipt.
            need(image_ok(folder, shot_name(i, step), f, scanout), name + " PNG or decoded pixels")
        last = s
    if full:
        need([last["ui"][k] for k in ("setup_enter", "main_open", "hello_enter", "hello_open",
                                      "back", "close")] == [visits*k for k in (1, 2, 1, 1, 2, 3)],
             "entry and exit callbacks")
    if "window" in meta:
        w = meta["window"]
        need(w["hidden"] is True and w["presented"] == len(plan) and w["saved"] == 0 and
             w["controls"] == [step.key for step in plan if step.key], "window input or presentation")
    need([k for _, k in meta["keys"]] == reports and len(meta["peer"]) == len(reports), "MCU send sequence")
    wire = meta["clocked"]
    need(len(wire) == len(reports) and all(x < y and a < b and t < u
         for (t, x, a), (u, y, b) in zip(wire, wire[1:])), "MCU serial delivery")
    need(all(1 <= r <= 8 for _, _, r in meta["retries"]), "unbounded peer retry")
    trace = meta["trace"]
    need(not any(line[2] == "40d6a06c" and line[4] == 0x5020102 for line in trace),
         "shutdown notification during menu run")
    if d["observer"]:
        need([line[4:] for line in trace if line[2] == "40ff69c8"] ==
             [[KEYS.get(k, 0), int(bool(k)), 6] for k in reports], "MCU guest key/release sequence")
        need([line[4:] for line in trace if line[2] == "4051412c" and line[5] != 677] == events,
             "APPMENU selected-row event sequence")
        need([line[3:6] for line in trace if line[2] == "4038e544" and line[4] in (1, 2)] ==
             [["40417480", 1, 0x20000], ["40514368", 2, 0x10000]] * visits,
             "APPLV and APPMENU transitions")
    else:
        need(not trace, "menu trace without observer")
    return errors


def rgb_key(full, page, row, presses, name="", landscape=False):
    if page == PREVIEW:
        return "preview.landscape" if landscape else "preview.idle"
    if page == TABS:
        suffix = "" if row < 4 else ".reopen" if name.startswith("reopen") else (".full" if full else ".stock")
        return f"tab.{row}" + suffix
    if page == MAIN:
        return f"fenestra.{row}"
    if page == HELLO:
        return f"hello.{row}.{presses}"
    if page == SETUP:
        return f"setup.{int(full)}.{row}"
    if page == PHOTO:
        return "photo"
    return None


SENSOR = {
    "helper": "2877dee4f8065b4dfe61b0cfcabb049b73fe7ecde7e5020ea638c52ef9b475d1",
    "raw": "19afb25cd1bb8883515638c84f97fa70dc5447943f101e60a9335bc2a7f97720",
    "props": "80fd7f6b3a8a1471968c1c5a807d23a61dc67db727af196004593a7a09b61417"
}
# SHA256 of the row-major RGB8 scanouts of independently reviewed reference
# runs. This file contains no screenshot, glyphs, or framebuffer content.
REFERENCES = json.loads(Path(__file__).with_name("menu_rgb.json").read_bytes())
M2_REFERENCES = json.loads(Path(__file__).with_name("m2_rgb.json").read_bytes())


MASKS = (0, 17, 18, 3, 19)


def check_gate(d, manifest=None, folder=None, scanout=None):
    """These controls deliberately omit sensor input. Never accept them as UI runs."""
    try:
        out = []
        mask, m = d["mask"], d["native"]
        if manifest is not None:
            out.extend(verdict.check(d, manifest, interactive_presses=0, ui_variant="gate"))
            out.extend(physical(d, manifest))
        before, after = d["menu"]
        if not (mask in MASKS and d["schema"] == "fenestra-z5ii.no-sensor/v1" and d["gui_shim"] and
                d["mode"] == "stock" and d["state"] == 0 and not d.get("sessions") and
                d["completed"] and d["code"] == 0 and d["shell_banner"] and d["data_readback"] and
                d["drained"] and not d["monitor_errors"] and not d["stops"] and not d["first_rtos_fault"] and
                not d["ui_fixture"] and d["observer"] and not m["sensor"] and not m["nv12"] and
                not m["stopped_at"] and m["ready_masks"] == [mask] and m["vr_unchanged"] and
                all(set(cpu) == {"IRQ"} for cpu in d["cpu_exceptions"][:3]) and
                all(n == 0 for n, _ in d["coverage"].values())):
            out.append("not a clean no-sensor stock control")
        if m["schema"] != "fenestra-z5ii.applv-switch/v1" or m["extra"] or m["hold_ms"] != 380:
            out.append("control configuration")
        for name, item in zip(("base", "menu"), d["menu"], strict=True):
            frame = item["frame"]
            if "display" in item and (item["display"]["state"] != "published" or
                                      any(item["display"][k] != frame[k] for k in ("seq", "width", "height", "ticks"))):
                out.append(name + " live header")
            if (item["name"] != name or frame["width"] != 1280 or frame["height"] != 960 or
                    frame["seq"] <= 0 or frame["seq"] % 2 or frame["ticks"] <= 0 or
                    not verdict.DIGEST.fullmatch(frame["sha256"])):
                out.append(name + " control scanout")
            if (name == "base" or mask != 19) and (frame["lit"] or frame["rgb"] != BLACK):
                out.append(name + " expected unlit scanout")
            if folder and not image_ok(folder, name + ".png", frame, scanout):
                out.append(name + " control PNG")
        initial = [4 if mask & 1 else 0, int(bool(mask & 2)), 0, 0, int(bool(mask & 16))]
        if before["ready"] != initial or before["depth"] != 0 or before["app"] != APPLV:
            out.append("initial APPLV gates")
        seen = [r for r in m["trace"] if before["at"] <= r[0] <= after["at"]]
        if ([r[4:] for r in seen if r[2] == "40ff69c8"] != [[67, 1, 6], [0, 0, 6]] or
                [key for _, key in m["keys"]] != ["", "menu", ""]):
            out.append("MENU press and release")
        # The physical release runs the ready check again. Match the
        # button-down branch separately from the release edge.
        down, up = [r[0] for r in seen if r[2] == "40ff69c8"]
        values = [(r[2], r[4]) for r in seen if down <= r[0] < up and r[2] in
                  ("40411bc0", "40412f80", "40412f88", "404ae49c", "40432b8c")]
        expected = [("40411bc0", 29), ("40412f80", initial[1])]
        if mask & 2:
            expected.append(("40412f88", initial[0]))
            if mask & 1:
                expected += [("404ae49c", initial[-1]), ("40432b8c", initial[-1])]
        if values != expected:
            out.append("unexpected APPLV control flow")
        transitions = [r[3:6] for r in seen if r[2] == "4038e544" and r[4] == 1]
        if mask == 19:
            if transitions != [["40432c14", 1, 0x20000]] or after["id"] != PHOTO or after["depth"] != 2 or (
                    after["app"] != APPMENU or after["frame"]["rgb"] != REFERENCES["photo"]):
                out.append("expected menu transition")
        elif transitions or after["depth"] or after["app"] != APPLV or after["frame"]["lit"]:
            out.append("unexpected menu transition")
        return out
    except (ValueError, TypeError, KeyError, IndexError, AttributeError, OSError, subprocess.SubprocessError):
        return ["incomplete no-sensor control"]


BLACK = hashlib.sha256(bytes(1280 * 960 * 3)).hexdigest()
PROJECT = Path(__file__).resolve().parents[1]
EVIDENCE = PROJECT / "docs/evidence/menu"


def image_ok(folder, name, frame, scanout):
    path = folder / name
    if (path.resolve().parent != folder.resolve() or path.is_symlink() or
            path.stat().st_size >= 8*1024*1024 or
            hashlib.sha256(path.read_bytes()).hexdigest() != frame["sha256"]):
        return False
    if scanout:
        measured = summary(subprocess.check_output([scanout, "--check", path], text=True))
        return all(frame[k] == v for k, v in measured.items())
    return True


def physical(d, manifest):
    errors = []
    model = manifest["native_menu"]
    inputs = dict(replay.INPUTS, poc=None) if manifest.get("sd_only") else replay.INPUTS
    if (d["inputs"] != inputs or d["revision"] != replay.read(PROJECT / "docs/upstream.lock.json")["qemu"]["pr2"]
            or d["profile"] != hashlib.sha256((PROJECT / "targets/z5ii-c120.json").read_bytes()).hexdigest()
            or model != {"algorithm": "native-ram-pages-v1", "setup": SETUP, "pages": [MAIN, HELLO],
                         "hello_cells": {"stage": 0x37f0, "presses": 0x37f4}, "stock_text_bytes": 6812136}
            or manifest["files"][verdict.HELLO]["sha256"] !=
            "2bc43eb8248bbe1c3a541e257482ecbc36f28c694a47827f4f0e33076733712a"):
        errors.append("C 1.20 menu profile, emulator, module or input identity")
    m = d["native"]
    if not (len(m["clocked"]) == len(m["keys"]) == len(m["peer"]) >= 3 and
            all(0 <= queued <= requested <= delivered <= d["wall_seconds"] and
                0 < fid - previous <= pending + busy and 0 <= offset <= 256 and
                busy in (0, 1) and 0 < pending and stamp > 0
                for (delivered, fid, stamp), (requested, _), (queued, previous, busy, offset, pending)
                in zip(m["clocked"], m["keys"], m["peer"], strict=True))):
        errors.append("switch packet queue or transfer timing")
    if d["ticks"][-1][1:] != [c["IRQ"] for c in d["cpu_exceptions"][:3]]:
        errors.append("final heartbeat mismatch")
    if d["observer"]:
        off = [a[4] for a in m["trace"] if a[2] == "40d6a06c"]
        if off != [0x5020101] or any(a[2] == "40d63c60" and a[4] == 11 for a in m["trace"]):
            errors.append("power state")
        if [a[4:] for a in m["trace"] if a[2] == "40ff69c8"] != [
                [KEYS[k] if k else 0, int(bool(k)), 6] for _, k in m["keys"]]:
            errors.append("guest switch decoding")
    if not verdict.DIGEST.fullmatch(m["scanout"]) or not m["vr_unchanged"]:
        errors.append("scanout tool or VR")
    if d["qemu"] in SHARED_BUILDS and "temperature" not in m:
        return errors
    errors.extend(temperature(m, d["observer"]))
    return errors


# These two first-cohort executables predate the split I2C endpoint.
# Replaying them cannot prove a stable physical sample.
SHARED_BUILDS = {
    "224277b67e205c1f21449fba5e609284fc8c5cf0c843be7d22d327436e2fe892",
    "118aa7e8d5271cb0763c22194c48d82b91a8911310684843535e14f95829c554"
}


def temperature(m, observer, *, hot=False):
    sample = 1085 if hot else 400
    reports = m["temperature"]
    if (not (4 if hot else 8) <= len(reports) <= 8 or
            reports != [[3, 72, sample, i+1] for i in range(len(reports))]):
        return ["I2C 3/0x48 transfers"]
    if not observer:
        return [] if not m["trace"] else ["unexpected temperature probes"]
    for pc in ("40c9088c", "40c90958"):
        samples = [ev[4:] for ev in m["trace"] if ev[2] == pc]
        if len(samples) < 4 or any(s != [0, sample, 72] for s in samples):
            return ["RTOS temperature samples"]
    events = [(ev[2], ev[4:6]) for ev in m["trace"]
              if ev[2] in ("40c9049c", "40d61b94", "40d5694c", "40d58a28", "40d6a06c", "40d63c60")]
    expected = [("40d6a06c", [0x5020101, 0]), ("40c9049c", [17, sample]),
                ("40d61b94", [4 if hot else 0, 0])]
    if hot:
        expected += [("40d5694c", [14, 0]), ("40d58a28", [0x03000003, 0]),
                     ("40d6a06c", [0x5020102, 3]), ("40d63c60", [11, 3])]
    if events != expected or [ev[6] for ev in m["trace"] if ev[2] == "40c9049c"] != [1068]:
        return ["temperature comparison or power event sequence"]
    return []


def check_power(d, manifest, fixture):
    try:
        m = d["native"]
        if (fixture not in ("ambient", "hot") or d["fixture"] != fixture or
                d["schema"] != "fenestra-z5ii.power-check/v1" or d["mode"] != "stock" or
                d["state"] or d["menu"] or d.get("sessions") or d["inputs"] != replay.INPUTS or
                d["firmware"] != manifest["firmware"] or d["manifest"] !=
                hashlib.sha256((json.dumps(manifest, sort_keys=True, indent=2) + "\n").encode()).hexdigest() or
                not d["observer"] or not d["completed"] or d["code"] or not d["drained"] or
                d["monitor_errors"] or d["gui_shim"] or d["ui_fixture"] or d["first_rtos_fault"] or
                d["stops"] or not d["data_readback"] or not d["slot1"] or not m["vr_unchanged"] or
                m["sensor"] != SENSOR or m["ready_masks"] or m["keys"] or m["peer"] or m["clocked"] or
                any(s[0] for s in d["coverage"].values()) or len(d["cpu_exceptions"]) != 4 or
                any(set(c) != {"IRQ"} or c["IRQ"] <= 0 for c in d["cpu_exceptions"][:3]) or
                d["wall_seconds"] < 20):
            return ["incomplete stock power control"]
        return temperature(m, True, hot=fixture == "hot")
    except (ValueError, TypeError, KeyError, IndexError, AttributeError):
        return ["incomplete stock power record"]


class Case(NamedTuple):
    mode: str = "full"
    hold: int = 240
    extra: int = 0
    multi: bool = False
    observer: bool = True
    window: bool = False
    mask: int | None = None


CASES = {
    "stock": Case("stock"),
    "full": Case(),
    "multi": Case(hold=320, multi=True),
    "stress": Case(hold=110, extra=7),
    "no-probe": Case(hold=280, observer=False),
    "window": Case(hold=190, window=True),
    "bad-hello": Case("bad-hello"),
    "omit-hello": Case("omit-hello", hold=120),
    **{f"gate-{i}": Case("stock", 380, mask=i) for i in MASKS}
}


def verify_case(label, d, manifest, folder=None, scanout=None):
    spec = CASES[label]
    errors = (check_gate if spec.mask is not None else check)(d, manifest, folder, scanout)
    m = d.get("native") or {}
    multi = spec.multi or (spec.mask is not None and d.get("qemu") in SHARED_BUILDS)
    if (d.get("mode") != spec.mode or d.get("single") is not (not multi) or
            d.get("observer") is not spec.observer or m.get("extra") != spec.extra or
            m.get("hold_ms") != spec.hold or ("window" in m) != spec.window or m.get("cycles") or
            m.get("imu_mg") or
            d.get("mask") != spec.mask or d.get("problems") != []):
        errors.append("unexpected scenario, flags or runner failure")
    return errors


def row(label, d):
    return dict(case=label, mode=d["mode"], seconds=d["wall_seconds"], frames=len(d["menu"]),
                key_pairs=(len(d["native"]["clocked"])-1)//2, retries=len(d["native"]["retries"]),
                scope="gate" if "mask" in d else "preview",
                svc=sum(c.get("SVC", 0) for c in d["cpu_exceptions"][:3]),
                hello=d["menu"][-1].get("module", [None, None])[1],
                final_depth=d["menu"][-1]["depth"], final_page=d["menu"][-1].get("id"))


def verify_free(record, checks, full, manifest, folder=None, scanout=None):
    """Verify the additional F12 captures independently of the hidden button test."""
    errors = verdict.check(record, manifest, interactive_presses=2, ui_variant="free")
    errors.extend(physical(record, manifest))
    m = record["native"]
    w = m["window"]
    plan = scenario("full")
    indices = [*range(8), *range(10, 20)]
    keys = [plan[i].key for i in indices[1:]]
    if (m["sensor"] != SENSOR or m["ready_masks"] or not m["nv12"] or
            (not m["rotation"] and m.get("imu_mg") != [1000, 0, 0]) or
            m.get("imu_mg") != full["native"].get("imu_mg") or
            not record["observer"] or m["stopped_at"] or record["problems"] or
            w["hidden"] or w["controls"] != keys or w["saved"] != len(indices) or
            w["presented"] < w["saved"] or len(checks) != len(indices) or
            [s[1] for s in m["keys"]] != [""] + [v for k in keys for v in (k, "")]):
        errors.append("free window controls")
    for pos, (idx, capture) in enumerate(zip(indices, checks, strict=True)):
        step = plan[idx]
        frame = full["menu"][idx]["frame"]
        png = f"capture_{pos+1:03d}.png"
        if (capture[:5] != [pos, step.name, step.page, frame["sha256"], png] or
                not 0 <= capture[5] < 60 or (pos and not capture[5])):
            errors.append("F12 capture " + str(pos))
        if folder and not image_ok(folder, png, frame, scanout):
            errors.append("F12 pixels " + str(pos))
    return errors


def replay_menu(evidence=EVIDENCE, images=None, scanout=None, *, live_only=False, panel=None):
    """Verify a frozen public numeric set or a new complete private run directory."""
    if scanout and not images:
        raise ValueError("PNG decode needs an image directory")
    if live_only and not images:
        raise ValueError("missing private runs")
    manifest = replay.read((images / "full" if live_only else evidence) / "manifest.json")
    lock = replay.read(PROJECT / "docs/upstream.lock.json")
    target = replay.read(PROJECT / "targets/z5ii-c120.json")
    if (manifest["sdk"] != lock["wl"]["revision"] or manifest["firmware"] != target["sha256"] or
            manifest["target"] != target["target"] or manifest["abi"] != target["abi"]):
        raise ValueError("manifest mismatch")
    reference = {}
    rows = []
    full = None
    for name in CASES:
        folder = images / name if images else None
        source = folder / "receipt.json" if live_only else evidence / "cases" / (name + ".json")
        d = replay.read(source)
        if folder and (replay.read(folder / "manifest.json") != manifest or
                       replay.read(folder / "receipt.json") != d):
            raise ValueError(name + " private receipt or manifest changed")
        errors = verify_case(name, d, manifest, folder, scanout)
        if errors:
            raise ValueError(f"{name}: {errors[:6]}")
        identity = {k: d[k] for k in ("qemu", "firmware", "sdk", "profile", "manifest", "revision")}
        identity["scanout"] = d["native"]["scanout"]
        if d["observer"]:
            identity["plugin"] = d["plugin"]
        if any(reference.setdefault(k, v) != v for k, v in identity.items()):
            raise ValueError(name + " mismatched build")
        if name == "full":
            full = d
        rows.append(row(name, d))
    result = dict(schema="fenestra-z5ii.menu-suite/v1", identities=reference, cases=rows)
    if not live_only:
        if result != replay.read(evidence / "results.json"):
            raise ValueError("inconsistent results.json")
        free = replay.read(evidence / "window.json")
        checks = replay.read(evidence / "window_checks.json")
        folder = panel or (images / "interactive" if images else None)
        if folder and (free != replay.read(folder / "window.json") or
                       checks != replay.read(folder / "window_checks.json")):
            raise ValueError("private window reports changed")
        if any(free[k] != v for k, v in reference.items() if k != "scanout") or (
                free["native"]["scanout"] != reference["scanout"]):
            raise ValueError("free window build mismatch")
        errors = verify_free(free, checks, full, manifest, folder, scanout)
        if errors:
            raise ValueError(f"free window: {errors[:6]}")
    return result


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--evidence", type=Path, default=EVIDENCE)
    cli.add_argument("--images", type=Path, help="private runs directory, compare every PNG SHA-256")
    cli.add_argument("--scanout", type=Path, help="also recompute RGB8 and row statistics with this local helper")
    cli.add_argument("--panel", type=Path, help="separate directory of free window F12 captures")
    cli.add_argument("--new-suite", action="store_true", help="check new runs without reference timings or free window")
    args = cli.parse_args()
    data = replay_menu(args.evidence, args.images, args.scanout, live_only=args.new_suite, panel=args.panel)
    frames = sum(r["frames"] for r in data["cases"])
    print(f"PASS {len(CASES)} boots, {frames} frames, {0 if args.new_suite else 18} F12 captures",
          "decoded RGB8" if args.scanout else "PNG hashes" if args.images else "numeric evidence")


if __name__ == "__main__":
    main()
