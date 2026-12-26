#!/usr/bin/env python3
"""Control the stock C3 menu timer using the camera buttons in a disposable guest."""
import argparse
import json
import os
from pathlib import Path
import time

import menu_replay as proof

FIXTURES = ("stock", "hello", "20s", "5m")
PAGES = {389: (2, 8, 1), 394: (3, 84, 22), 428: (4, 4, 0), 430: (5, 6, 0)}
TIMERS = json.loads(Path(__file__).with_name("menu_delay_rgb.json").read_bytes())
OFF = 0x5020102


def plan(fixture):
    if fixture not in FIXTURES:
        raise ValueError("unknown delay scenario")
    if fixture in ("stock", "hello"):
        return proof.scenario("stock")[:8] if fixture == "stock" else proof.scenario("full")[:13]
    steps = proof.scenario("full")[:5]
    def add(*args):
        steps.append(proof.Step(*args))
    add("custom", "right", 389, 0, 0)
    for i in range(1, 4):
        add(f"group_{i}", "down", 389, i, 0)
    add("c1", "right", 394, 0, 0)
    add("c2", "down", 394, 1, 0)
    add("c3", "down", 394, 2, 0)
    add("power_delay", "right", 428, 0, 0)
    add("menus", "down", 428, 1, 0)
    add("one_minute", "right", 430, 3, 0)
    short = fixture == "20s"
    add("select_" + fixture, "up" if short else "down", 430, 2 if short else 4, 0)
    add("confirm_" + fixture, "ok", 428, 1, 0)
    add("leave_c3", "left", 394, 2, 0)
    add("leave_group", "left", 389, 3, 0)
    add("leave_custom", "left", 1, 2, 0)
    add("playback", "down", 1, 3, 0)
    add("wrench", "down", 1, 4, 0)
    add("setup", "right", 663, 0, 0)
    add("fenestra", "right", 1458, 0, 0)
    add("hello", "right", 1588, 0, 0)
    add("ok", "ok", 1588, 0, 1)
    if not short:
        add("center", "center", 1588, 0, 2)
        add("parent", "left", 1458, 0, 2)
        add("return_setup", "left", 663, 0, 2)
        add("root", "menu", 1, 4, 2)
        add("exit", "menu", 1590, 0, 2)
    return steps


def matches(s, step, full):
    if step.page not in PAGES:
        return proof.matches(s, step, full)
    return (s.get("app") == proof.APPMENU and s.get("id") == step.page and
            s.get("selected") == step.row and s.get("module") == [2, 0] and
            (s.get("depth"), s.get("count"), s.get("first")) == PAGES[step.page])


def rgb(step, full):
    if step.page in PAGES or step.name == "leave_custom":
        return TIMERS[step.name]
    key = proof.rgb_key(full, step.page, step.row, step.presses, step.name, True)
    return proof.REFERENCES[key]


def check(d, manifest, fixture, folder=None, scanout=None):
    sequence = plan(fixture)
    full = fixture != "stock"
    m, rows, off = d["native"], d["menu"], fixture != "5m"
    errors = []

    def need(ok, error):
        if not ok:
            errors.append(error)

    need(d.get("delay_test") == fixture and d["mode"] == ("full" if full else "stock")
         and d["observer"] and d["single"] and not d["ui_fixture"] and not d["gui_shim"]
         and not m["ready_masks"] and m["vr_unchanged"] and m["imu_mg"] == [1000, 0, 0]
         and not m["stopped_at"] and m["sensor"] == proof.SENSOR and m["nv12"], "fixture")
    need(not d["first_rtos_fault"] and d["completed"] and not d["code"] and d["drained"]
         and not d["stops"] and not d["monitor_errors"] and d["data_readback"]
         and all(c.get("IRQ", 0) > 0 and not set(c).difference(("IRQ", "SVC"))
                 for c in d["cpu_exceptions"][:3]), "VM or RTOS")
    svc = sum(c.get("SVC", 0) for c in d["cpu_exceptions"][:3])
    need(svc == (0 if not full else 17 + sequence[-1].presses * 2), "SVC totals")
    need(len(sequence) == len(rows), "page sequence length")
    if len(sequence) != len(rows):
        return errors
    keys = [""] + [k for s in sequence[1:] for k in (s.key, "")]
    need([k[1] for k in m["keys"]] == keys and len(keys) == len(m["clocked"]) and
         [r[4:] for r in m["trace"] if r[2] == "40ff69c8"] ==
         [[proof.KEYS[k] if k else 0, int(bool(k)), 6] for k in keys], "MCU key path")
    for i, (step, state) in enumerate(zip(sequence, rows, strict=True)):
        image = state["frame"]
        name = proof.shot_name(i, step)
        need(state["key"] == step.key and state["name"] == step.name and state["png"] == name
             and matches(state, step, full) and image["rgb"] == rgb(step, full)
             and (not i or (image["seq"] > rows[i-1]["frame"]["seq"] and state["at"] > rows[i-1]["at"])),
             step.name + " state or pixels")
        if full:
            need(state["module"] == [2, step.presses] and state["returns"] == 3 + 2*step.presses and
                 all(state["ui"][k] == step.presses for k in ("delivered", "consumed", "repaint", "counter"))
                 and not state["ui"]["paint_error"], step.name + " Hello")
        if folder:
            need(proof.image_ok(folder, name, image, scanout), step.name + " private image")
    trace = m["trace"]
    stop = [e for e in trace if e[2] == "40d6a06c" and e[4] == OFF]
    fired = [e for e in trace if e[2] == "40d56110"]
    need(m["temperature"] == [[3, 72, 400, i] for i in range(1, 9)] and
         min(sum(t[2] == pc for t in trace) for pc in ("40c9088c", "40c90958")) >= 4 and
         all(r[4:] == [0, 400, 72] for r in trace if r[2] in ("40c9088c", "40c90958")) and
         [e[4:] for e in trace if e[2] == "40c9049c"] == [[17, 400, 1068]], "temperature control")
    start, end = d["idle"]
    need(rows[-1 if off else -6]["at"] <= start < end <= d["wall_seconds"] + .02, "idle sample times")
    need(all(t[0] < start or t[0] > end for t in m["keys"]), "key while idle")
    if off:
        need(len(stop) == 1 and stop[0][3:6] == ["40d59608", OFF, 3] and start < stop[0][0] <= end,
             "missing standby notification")
        need([r[4] for r in fired] == ([0x3000003] if fixture == "20s" else
                                      [0x3000008, 0x3000007, 0x3000009, 0x3000003]),
             "timer sequence")
        need(fired and fired[-1][3:5] == ["40d63610", 0x3000003] and fired[-1][0] > start and
             [e[2] for e in trace if e[2] in ("40d57530", "40d57c64", "40d595bc")
              and e[0] >= fired[-1][0]] == ["40d57530", "40d57c64", "40d595bc"], "timer dispatch")
    else:
        need(not stop and not any(t[4] == 0x3000003 for t in fired) and end-start >= 99.9,
             "extended timeout")
        # Distinguish genuinely running idle time from a paused QEMU window.
        idx = 2 * (len(sequence)-6)
        need(m["clocked"][idx+1][2] - m["clocked"][idx][2] >= 99_000_000_000,
             "insufficient virtual time")
        errors.extend(proof.verdict.check(d, manifest, interactive_presses=2))
        errors.extend(proof.physical(d, manifest))
    return errors


def main():
    import boot
    import native_menu as ui

    class Delay(ui.Display):
        timer_trace = True

        def __init__(self, options):
            super().__init__(options)
            self.plan = plan(options.fixture)
            self.idle = []

        def matches(self, state, step):
            return matches(state, step, self.full)

        def frame_ready(self, frame, step):
            # Require both the correct row and the settled screen before
            # pressing OK in an actual factory settings page.
            return frame["rgb"] == rgb(step, self.full)

        def survey(self, qmp, stats, ticks):
            self.stats, self.ticks = stats, ticks
            return super().survey(qmp, stats, ticks)

        def present(self, item):
            if item["name"] != ("ok" if self.full else "setup"):
                return
            start = self.stats.now()
            end = start + (100.01 if self.args.fixture == "5m" else 155)
            print("IDLE", self.args.fixture, start, flush=True)
            while self.stats.now() < end and not self.stats.stops and not self.stats.first_error:
                if self.stats.now() - self.ticks[-1][0] >= 5:
                    self.ticks.append([self.stats.now(), *(c["IRQ"] for c in self.stats.exc[:3])])
                if any(t[2] == "40d6a06c" and t[4] == OFF for t in self.stats.ui):
                    time.sleep(.8)
                    break
                time.sleep(.10)
            self.idle = [start, self.stats.now()]

        def finish(self, data, stats, manifest):
            self.annotate(data, stats)
            data.update(idle=self.idle, delay_test=self.args.fixture)
            data["problems"] = check(data, manifest, self.args.fixture)
            ui.save(self.folder / "receipt.json", data)
            print("DELAY", self.args.fixture, self.idle,
                  [(e[0], hex(e[4])) for e in stats.ui if e[2] in ("40d56110", "40d6a06c")],
                  data["problems"] or "PASS", flush=True)
            return data

    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("lab", "p0", "li", "poc", "out"):
        cli.add_argument("--" + name, type=Path, required=True)
    cli.add_argument("--fixture", required=True, choices=FIXTURES)
    args = cli.parse_args()
    args.out, args.lab = args.out.resolve(), args.lab.resolve()
    if args.out.exists() or args.out.is_relative_to(ui.ROOT.resolve()):
        cli.error("choose a new private directory outside the source tree")
    if args.lab.parent not in (Path("/tmp"), Path("/var/tmp")) or not (args.lab/"observe-timer.so").is_file():
        cli.error("build a separate observer with host/build_observer.py --menu --timers")
    os.umask(0o077)
    args.out.mkdir(parents=True)
    args.mode = "stock" if args.fixture == "stock" else "full"
    args.observe = args.single = args.landscape = True
    args.gui_shim = args.ui_fixture = args.menu = args.debug = args.blank_nand = False
    args.seconds = args.settle = 20
    args.hold_ms, args.extra = 240, 0
    record = boot.run(args, display=Delay(args), stats_class=ui.Trace)
    return int(bool(record["problems"]))


if __name__ == "__main__":
    raise SystemExit(main())
