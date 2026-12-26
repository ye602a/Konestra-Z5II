#!/usr/bin/env python3
"""Recheck both screen cohorts, power controls and the independent window tests."""
import argparse
import hashlib
import json
import subprocess
from pathlib import Path

import menu_replay as ui
import menu_delay as delay
from replay import read

BASE = ui.EVIDENCE
FINAL = BASE / "r106"


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def path(base, relative):
    return base / relative if base else None


def power_series(records, private=None):
    labels = ([f"pw{i:02d}" for i in range(1, 13)] + [f"tem{i:02d}" for i in range(1, 15)] +
              [f"t{k}{i:02d}" for i in range(1, 7) for k in "abc"] + ["split_cold", "split_hot"])
    require([r["case"] for r in records] == labels, "power sample population")
    for i, (tag, item) in enumerate(zip(labels, records, strict=True)):
        if private:
            src = private / (tag + ".json")
            require(hashlib.sha256(src.read_bytes()).hexdigest() == item["sha256"], tag + " power digest")
            d = read(src)
            require(d["completed"] and not d["code"] and not d["first_rtos_fault"] and
                    bool(d["off"]) == item["shutdown"] and d["wall_seconds"] == item["observed_s"],
                    tag + " power outcome")
            for pc, field in [("40c9088c", "sample"), ("40c90958", "average"), ("40c9049c", "compare")]:
                require(item[field] == [t[4:] if field == "compare" else t[5]
                        for t in d["power"] if t[2] == pc], tag + " sensor sample")
        require(item["shutdown"] is (tag in {"pw02", "pw05", "tc04", "ta06", "split_hot"}),
                tag + " early shutdown population")
        values = item["sample"]
        if i < 12:
            require(not (values or item["average"] or item["compare"]), "unexpected sensor data")
            continue
        require(len(values) >= 4 and item["average"] ==
                [values[0] if k < 3 else int(sum(values[k-3:k+1])/4) for k in range(len(values))],
                tag + " moving average")
        (selector, val, threshold), = item["compare"]
        require(selector == 17 and val in item["average"] and threshold == 1068 and
                item["shutdown"] == (val > threshold), tag + " signed comparison")
    return len(records)


def panel_view(items, captures, full, divisor, private=None, compare=None, *, closing=False):
    order = [*range(8), *range(10, 13 if closing else 20)]
    require(len(items) == len(captures) == len(order), "wrong panel sequence")
    for i, (x, idx) in enumerate(zip(items, order, strict=True)):
        frame = full["menu"][idx]["frame"]
        name = f"window_{i+1:03d}.png"
        require(x["image"] == name and x["divisor"] == divisor and x["guest_rgb"] == frame["rgb"] and
                x["width"] >= 1280//divisor + x["left"] and x["height"] >= 960//divisor + x["top"] and
                min(x["left"], x["top"]) >= 0 and ui.verdict.DIGEST.fullmatch(x["sha256"]) and
                ui.verdict.DIGEST.fullmatch(x["camera_rgb"]) and
                (divisor != 1 or x["camera_rgb"] == x["guest_rgb"]), name + " window view")
        if private:
            require(hashlib.sha256((private / name).read_bytes()).hexdigest() == x["sha256"],
                    name + " desktop PNG")
            if compare:
                crop = subprocess.check_output([compare, private / name, private / f"capture_{i+1:03d}.png",
                       *(str(x[k]) for k in ("width", "height", "left", "top", "divisor"))], text=True)
                require(crop.strip() == x["camera_rgb"], name + " pixel comparison")


def check_idle(folder, window, steps, holds, compare=None):
    state = window["native"]["window"]
    pauses = state["pauses"]
    native = window["native"]
    require(state["idle_pause"] == 30 and len(pauses) == len(holds) == 2, "idle test shape")
    for i, stop, shot in zip((0, 10), pauses, holds, strict=True):
        raw, screen = f"idle_{i:02d}.png", f"paused_{i:02d}.png"
        require(shot["index"] == i and 89.9 <= shot["seconds"] <= 95 and shot["file"] == raw and
                shot["image"] == screen and shot["sha256"] == steps[i][3] and
                shot["camera_rgb"] == stop["rgb"] and shot["divisor"] == 1, raw + " unmodified capture")
        n = i*2+1
        require(stop["reports"] == n and 30 <= stop["start"] - stop["idle_from"] <= 33 and
                56 <= stop["resume"] - stop["start"] <= 66 and
                native["clocked"][n-1][0] <= stop["idle_from"] < stop["start"] <
                stop["resume"] <= native["keys"][n][0], raw + " pause/resume or extra keys")
        ns = native["clocked"][n][2] - native["clocked"][n-1][2]
        require(28_000_000_000 <= ns <= 48_000_000_000, raw + " virtual timer advanced while paused")
        if folder:
            require((folder/raw).read_bytes() == (folder/steps[i][4]).read_bytes() and
                    hashlib.sha256((folder/screen).read_bytes()).hexdigest() == shot["screen_sha256"],
                    screen + " saved files")
            if compare:
                crop = subprocess.check_output([compare, folder/screen, folder/raw,
                    *(str(shot[k]) for k in ("width", "height", "left", "top", "divisor"))], text=True)
                require(crop.strip() == shot["camera_rgb"], screen + " paused viewport")


def check_timers(mf, new, images=None, scanout=None):
    rows, observer = [], None
    for fixture in delay.FIXTURES:
        d = read(FINAL / "timers" / (fixture + ".json"))
        folder = path(images, "r106/timers/" + fixture)
        problems = delay.check(d, mf, fixture, folder, scanout)
        if observer is None:
            observer = d["plugin"]
        require(not problems and not d["problems"] and observer == d["plugin"] != new["plugin"] and
                d["native"]["scanout"] == new["scanout"] and
                all(d[k] == new[k] for k in ("sdk", "manifest", "firmware", "profile", "revision", "qemu")),
                fixture + " menu timeout " + str(problems))
        if folder:
            require(read(folder/"receipt.json") == d and read(folder/"manifest.json") == mf,
                    fixture + " private delay receipt")
        release = d["native"]["clocked"][-1][0]
        elapsed = [round(t[0]-release, 4) for t in d["native"]["trace"]
                   if t[2] == "40d6a06c" and t[4] == delay.OFF]
        rows.append(dict(fixture=fixture, frames=len(d["menu"]), idle=round(d["idle"][1]-d["idle"][0], 3),
                         off_after_release=elapsed[0] if elapsed else None, wall=d["wall_seconds"]))
    require(0 < rows[2]["off_after_release"] < min(r["off_after_release"] for r in rows[:2]) and
            rows[3]["off_after_release"] is None, "no C3 timing effect")
    return rows


def check_exit(label, reference, new, folder=None, scanout=None, compare=None):
    base = FINAL / "close" / label
    files = ("window.json", "window_checks.json", "display.json", "end.json")
    window, steps, desktop, end = (read(base / file) for file in files)
    if folder:
        require(all(read(base/file) == read(folder/file) for file in files), label + " closing metadata")
    paused, observed = label == "paused", label == "standby"
    mode = "paused" if paused else "standby"
    m, w = window["native"], window["native"]["window"]
    keys = [reference["menu"][i]["key"] for i in [*range(1, 8), *range(10, 13)]]
    require(window["completed"] and not window["code"] and window["drained"] and
            not any(window[k] for k in ("stops", "problems", "first_rtos_fault", "monitor_errors",
                                         "ui_fixture", "gui_shim")) and
            window["qemu"] == new["qemu"] and window["manifest"] == new["manifest"] and
            window["observer"] is observed and window["plugin"] == (new["plugin"] if observed else None)
            and sum(c.get("SVC", 0) for c in window["cpu_exceptions"][:3]) == 19 and
            all(c.get("IRQ", 0) > 0 and not set(c).difference(("IRQ", "SVC"))
                for c in window["cpu_exceptions"][:3]), label + " shutdown")
    require(w["controls"] == keys and not w["hidden"] and w["saved"] == 11 and
            [k for t, k in m["keys"]] == [""] + [k for v in keys for k in (v, "")] and
            len(m["clocked"]) == 21 and end["state"] == mode and end["enabled"] is paused and
            w["idle_pause"] == (5 if paused else 0), label + " controls")
    if label == "standby-no-probe":
        flags = w["power_flags"]
        require([t[1] for t in flags] == [0, 1] and
                flags[0][0] < m["clocked"][-1][0] < flags[1][0] <= window["wall_seconds"] + .01,
                "missing guest power transition")
    if paused:
        require(w["power_down"] is None and len(w["pauses"]) == 1 and
                w["pauses"][0]["resume"] is None and end["label"].startswith("VM paused"),
                "closed paused guest was resumed")
    else:
        require(not w["pauses"] and end["label"].startswith("Camera off") and
                w["power_down"] in (["notification", "power-hold"] if observed else ["guest-request"]),
                "missing power down indication")
    panel_view(desktop, steps, reference, 2, folder, compare, closing=True)
    for j, idx in enumerate([*range(8), *range(10, 13)]):
        rec = reference["menu"][idx]
        png = f"capture_{j+1:03d}.png"
        require(steps[j][:5] == [j, rec["name"], rec["id"], rec["frame"]["sha256"], png],
                label + " F12 order")
        if folder:
            require(ui.image_ok(folder, png, rec["frame"], scanout), label + " F12 pixels")
    require(end["raw_sha256"] == steps[-1][3] and end["camera_rgb"] == desktop[-1]["camera_rgb"],
            label + " last image")
    if folder:
        require((folder / "end_guest.png").read_bytes() == (folder / steps[-1][4]).read_bytes() and
                hashlib.sha256((folder / "end.png").read_bytes()).hexdigest() == end["sha256"],
                label + " last PNG")
        if compare:
            crop = subprocess.check_output([compare, folder / "end.png", folder / "end_guest.png",
                *(str(end[k]) for k in ("width", "height", "left", "top", "divisor"))], text=True)
            require(crop.strip() == end["camera_rgb"], label + " last pixels")
    return dict(case=label, wall=window["wall_seconds"], after=end["elapsed"], power=w["power_down"])


def accept(images=None, scanout=None, compare=None):
    if (scanout or compare) and not images:
        raise ValueError("RGB decode requires the private phase5 folder")
    first = ui.replay_menu(BASE, path(images, "runs"), scanout)
    verified = ui.replay_menu(FINAL, path(images, "r106/runs"), scanout,
                              panel=path(images, "display/full-size"))
    mf = read(FINAL / "manifest.json")
    require(mf == read(BASE / "manifest.json"), "guest build changed")
    old, new = first["identities"], verified["identities"]
    require(old["qemu"] in ui.SHARED_BUILDS and new["qemu"] not in ui.SHARED_BUILDS and
            all(old[k] == new[k] for k in ("sdk", "manifest", "firmware", "profile", "revision", "scanout")),
            "menu cohort identities")
    full = read(FINAL / "cases/full.json")
    require(all(read(FINAL / "cases" / (k + ".json"))["native"]["temperature"] for k in ui.CASES),
            "missing I2C evidence")
    for f in ("hot", "ambient"):
        d = read(BASE / ("power-" + f + ".json"))
        require(not d["problems"] and not ui.check_power(d, mf, f) and
                d["qemu"] == new["qemu"] and d["plugin"] == new["plugin"], "power " + f)
        if images:
            require(d == read(images / "thermal" / (f + ".json")), "private power " + f)
    count = power_series(read(BASE / "power-series.json"), path(images, "thermal"))
    # The first post-split MTTCG controls included an unpublished frame.
    # This is a preserved failure and cannot count as a passing dark frame.
    fail = read(FINAL / "preflight/gate-0.json")
    require(fail["problems"] and fail["native"]["stopped_at"] == "no base scanout" and
            fail["menu"][0]["frame"] is None and ui.check_gate(fail, mf), "missing negative control")
    row = read(FINAL / "preflight/cycles1-stop.json")
    prior = read(FINAL / "preflight/cycles1-receipt.json")
    require(prior["problems"] and prior["native"]["stopped_at"] == "main_04" and
            row["last"]["id"] == ui.MAIN and row["last"]["selected"] == 1 and
            row["expected"]["row"] == 0, "cursor history")
    extra, records = [], {}
    for name in ("fresh", "landscape", "launcher", "cycles", "cycles-mt"):
        observed = name != "cycles-mt"
        d = read(FINAL / "extra" / (name + ".json"))
        folder = path(images, "r106/extra/" + name)
        failures = ui.check(d, mf, folder, scanout)
        require(not failures and not d["problems"] and d["mode"] == "full" and
                d["single"] is observed and d["observer"] is observed, name + " " + str(failures[:6]))
        if folder:
            require(read(folder / "receipt.json") == d and read(folder / "manifest.json") == mf,
                    name + " private receipt")
        n = d["native"]
        require(n.get("cycles", 0) == (10 if name.startswith("cycles") else 0) and
                n.get("imu_mg") == (None if name == "fresh" else [1000, 0, 0]) and
                ("window" in n) == (name == "launcher") and
                d["plugin"] == ((old if name == "fresh" else new)["plugin"] if observed else None) and
                d["qemu"] != old["qemu"] and
                (d["qemu"] in ui.SHARED_BUILDS) == (name == "fresh") and
                (d["qemu"] == new["qemu"]) == (name in ("landscape", "launcher", "cycles-mt")),
                name + " configuration")
        records[name] = d
        extra.append(ui.row(name, d))
    # Wall clock, framebuffer ticks and dynamically allocated addresses may differ.
    a, b = (records[k]["menu"] for k in ("cycles", "cycles-mt"))
    require(len(a) == len(b) == 108, "incomplete 10-cycle paths")
    for i, (left, right) in enumerate(zip(a, b, strict=True)):
        require(all(left[k] == right[k] for k in
                    ("name", "key", "app", "id", "depth", "selected", "count", "module", "returns")) and
                all(left["frame"][k] == right["frame"][k] for k in ("sha256", "rgb")),
                f"cycle comparison {i}")
    for label, data, reference, divisor in (("full-size", FINAL, full, 1),
                                            ("compact", FINAL / "compact", records["landscape"], 2),
                                            ("idle", FINAL / "idle", records["landscape"], 1)):
        folder = path(images, "display/" + label)
        window, steps, displayed = (read(data / fn) for fn in ("window.json", "window_checks.json", "display.json"))
        require(not ui.verify_free(window, steps, reference, mf, folder, scanout) and
                window["qemu"] == new["qemu"] and window["plugin"] == new["plugin"], label + " controls")
        panel_view(displayed, steps, reference, divisor, folder, compare)
        if label == "idle":
            holds = read(data / "rests.json")
            if folder:
                require(holds == read(folder / "rests.json"), "private pause recording")
            check_idle(folder, window, steps, holds, compare)
        if folder:
            require([window, steps, displayed] == [read(folder / fn) for fn in
                    ("window.json", "window_checks.json", "display.json")], label + " private recording")
    extra_ui = read(FINAL / "launcher-final.json")
    ui_path = path(images, "r106/launcher-final")
    require(not extra_ui["observer"] and extra_ui["native"]["window"]["hidden"] and
            not extra_ui["problems"] and extra_ui["qemu"] == new["qemu"] and
            not ui.check(extra_ui, mf, ui_path, scanout), "final Windows launcher test")
    if ui_path:
        require(read(ui_path / "receipt.json") == extra_ui and read(ui_path / "manifest.json") == mf,
                "private final Windows run")
    baseline = read(FINAL / "baseline-final.json")
    require(not baseline["problems"] and
            not ui.verdict.check(baseline, read(BASE.parent / "trials/manifest.json")),
            "final headless test")
    if images:
        require(baseline == read(images/"r106/baseline-final.json"), "private headless receipt")
    closed = [check_exit(case, records["landscape"], new, path(images, "display/" + case), scanout, compare)
              for case in ("paused", "standby", "standby-no-probe")]
    # A clean QEMU exit does not imply that the Tk assertion succeeded.
    board = FINAL / "preflight/board-only-window.json"
    fail = read(FINAL / "preflight/board-only-test.json")
    require(not read(board)["native"]["window"]["power_down"] and fail["shell_exit"] == 1 and
            fail["window_sha256"] == hashlib.sha256(board.read_bytes()).hexdigest() and
            fail["diagnostic"] == "RuntimeError: missing standby state", "missing board-only failure")
    delayed = check_timers(mf, new, images, scanout)
    frames = sum(r["frames"] for r in [*first["cases"], *verified["cases"], *extra])
    return dict(schema="fenestra-z5ii.menu-accept/v1", first=len(first["cases"]), final=len(verified["cases"]),
                additional=extra, scripted_frames=frames, paired_frames=len(a), f12=72, mapped_windows=54,
                closing=closed, closing_pairs=12*len(closed), launcher_frames=len(extra_ui["menu"]), baseline=baseline["wall_seconds"],
                timers=delayed, timer_frames=sum(r["frames"] for r in delayed), idle_pairs=2, diagnostic_starts=count,
                power_controls=2, private_png=bool(images), decoded=bool(scanout), window_pixels=bool(compare))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--images", type=Path, help="private phase5 directory with both cohorts and window captures")
    cli.add_argument("--scanout", type=Path, help="trusted local libpng verifier")
    cli.add_argument("--panel-check", type=Path, help="trusted local binary built from tests/panel_compare.c")
    options = cli.parse_args()
    print(json.dumps(accept(options.images, options.scanout, options.panel_check), sort_keys=True))
