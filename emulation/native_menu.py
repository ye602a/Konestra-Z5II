#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Native-menu QEMU test. Keep the private scanout directory outside the repo."""
import argparse
import ast
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import threading
import time

import boot
from build import ROOT, verify, ensure, sha
import menu
import menu_replay as proof

REFERENCE = "2877dee4f8065b4dfe61b0cfcabb049b73fe7ecde7e5020ea638c52ef9b475d1"
REFERENCES = (
    REFERENCE,
    "2111f0ea0d214b34ca0ac502a21ad7f7f7de3ea1e469dd32eb5cf220ea70a973",  # emf37/z5ii-qemu main dfab7006
)
READY_ADDR = (0xa0338c948, 0xa0338c94c, 0xa0345d2b0, 0xa03d20560, 0xa034363e2)


def save(path, data):
    with path.open("x", encoding="ascii", newline="\n") as f:
        json.dump(data, f, indent=2, sort_keys=True)
        f.write("\n")


class Trace(boot.Stats):
    def __init__(self):
        super().__init__()
        self.ui, self.peer, self.keys, self.retries = [], [], [], []
        self.rotation, self.ready_masks = [], []
        self.serial_stats = {}
        self.clocked = []
        self.key_frames = 0
        self.log_capped = False
        self.dwell = 0
        self.temperature = []
        self.switch = threading.Condition()
        self.power_down = None
        self.nv12 = False
        self.lut_ignored = False
        self.gfx_skips = 0

    def now(self):
        return round(time.monotonic() - self.started, 5)

    def monitor(self, stream):
        def forward():
            for line in stream:
                if b"Z63_GFX:" in line and b"skip" in line:
                    self.gfx_skips += 1
                if line.startswith(b"Z5UI "):
                    _, cpu, pc, lr, a, b, c = line.decode("ascii").split()
                    self.ui.append([self.now(), int(cpu), pc, lr, int(a), int(b), int(c)])
                    if pc == "40d6a06c" and int(a) == 0x5020102:
                        self.power_down = "notification"
                elif b"Z63_POWER: the EXPEED dropped its power-hold line" in line:
                    self.power_down = "power-hold"
                elif b"FXSW frame=" in line:
                    with self.switch:
                        self.clocked.append([self.now(), *map(int, re.findall(rb"=(\d+)", line))])
                        self.switch.notify_all()
                elif b"FXPEER frames=" in line:
                    self.peer.append([self.now(), *map(int, re.findall(rb"=(\d+)", line))])
                elif b"FXRX frames=" in line:
                    self.retries.append([self.now(), *map(int, re.findall(rb"=(\d+)", line))])
                elif b"FXTEMP bank=" in line:
                    self.temperature.append(list(map(int, re.findall(rb"=(\d+)", line))))
                elif b"FXROT src=" in line:
                    self.rotation.append(list(map(int, re.findall(rb"-?\d+", line.split(b"FXROT ")[1]))))
                elif b"FXREADY bits=" in line:
                    self.ready_masks.append(int(line.split(b"bits=")[1]))
                elif b"Z63_MCU: key report sent, held:" in line:
                    key = line.split(b"held:")[-1].strip().decode("ascii")
                    with self.switch:
                        self.keys.append([self.now(), "" if key == "(none)" else key])
                        self.switch.notify_all()
                elif b"Z63_MCU: further frames not logged" in line:
                    with self.switch:
                        self.log_capped = True
                        self.switch.notify_all()
                elif b"Z63_MCU:" in line and b" frame " in line:
                    m = re.search(rb"(<-|->) frame (\d+): family (\d+) route (\d+) len (\d+)", line)
                    if m:
                        if (m[1], m[3], m[4], m[5]) == (b"->", b"2", b"2", b"124"):
                            with self.switch:
                                self.key_frames += 1
                                self.switch.notify_all()
                        tag = m[1].decode() + "/".join(p.decode() for p in m.groups()[2:])
                        self.serial_stats[tag] = self.serial_stats.get(tag, 0) + 1
                elif b"Z63_SCANOUT: direct input (live view)" in line and b"1280x852 NV12" in line:
                    self.nv12 = True
                elif b"Z63_SCANOUT: output LUT enable" in line:
                    self.lut_ignored = True
                elif b"-- stopping" in line or b"Z63_UNMAPPED" in line:
                    self.stops += 1
                yield line
        super().monitor(forward())


def page_state(qmp, full):
    # No GDB and no CPU or RAM writes. The base survey follows the live
    # stack, checks object bounds and limits list traversal.
    view = menu.snapshot(qmp)
    result = {k: view[k] for k in ("app", "depth", "pointer", "count", "stride", "root") if k in view}
    result["pools"] = [p["in_use"] for p in view["pools"]]
    result["ready"] = [next(iter(qmp.words(a, 1)), None) for a in READY_ADDR]
    addr = int(result.get("pointer", "0"), 16)
    if menu.ddr(addr):
        page = qmp.words(addr, 24)
        if page:
            result.update(id=page[0] >> 16, kind=page[0] & 65535, selected=page[12] >> 16,
                          first=page[22] & 65535, scroll=page[13] & 65535,
                          descriptor=hex(menu.ptr(page, 20)), content=hex(menu.ptr(page, 8)))
        result["rows"] = [r["id"] for r in view.get("content", []) if int(r["draw"], 16) == proof.ROW_DRAW]
    fields = qmp.words(boot.CTRL + 1536, len(proof.UI_FIELDS))
    if fields and fields[0] == 0x35554946:
        result["ui"] = dict(zip(proof.UI_FIELDS, fields, strict=True))
    if full:
        # Read the real unmodified SDK image, independently of the UI counter.
        state = boot.collect(qmp)
        sessions = state.get("sessions")
        if sessions:
            base = int(sessions[0]["base"], 16)
            if menu.ddr(base) and base % 4096 == 0 and state["port"]["hello"]["image"] >= 0x37f8:
                result["module"] = qmp.words(base + 0x37f0, 2)
            result["returns"] = sessions[0]["returns"]
    return result


def frozen_frame(scanout, live, dest):
    if not live.is_file():
        return None
    with live.open("rb") as f:
        header = f.read(40)
    if len(header) != 40 or header[:8] != b"Z63LIVE1":
        return None
    seq, w, h, ticks = struct.unpack_from("<QIIQ", header, 16)
    if not w or not h or seq & 1:
        return None
    result = subprocess.run([scanout, live, dest], stdout=subprocess.PIPE, text=True)
    if result.returncode == 6:
        return None
    result.check_returncode()
    return dict(proof.summary(result.stdout), seq=seq, width=w, height=h, ticks=ticks,
                sha256=sha(dest.read_bytes()))


class Display:
    def __init__(self, args):
        self.args = args
        self.folder = args.out
        self.full = args.mode == "full"
        self.scanout = args.lab / "scanout"
        self.cycles = getattr(args, "cycles", 0)
        self.plan = proof.scenario(args.mode, args.extra, self.cycles)
        self.failed = ""
        self.measured = []
        self.sensor = {}
        self.landscape = getattr(args, "landscape", False)

    diagnostic = False

    def stage(self, images, manifest):
        ensure(self.args.gui_shim is self.diagnostic and not self.args.ui_fixture and
               (not self.diagnostic or self.args.mode == "stock"), "unexpected fixture")
        ensure(manifest["native_menu"]["hello_cells"] == {"stage": 0x37f0, "presses": 0x37f4},
               "SDK example changed")
        ensure((images["eg"] == images["stock"]) == (self.args.mode == "stock"), "wrong boot path")
        with self.args.p0.open("rb") as src:
            src.seek(0x5980000 + 0x980000)
            ensure(src.read(0x40000) == images["snor"][0x980000:0x9c0000], "VR input changed")
        # Keep the VR data private. Record only that equality was checked.
        save(self.folder / "manifest.json", manifest)

    def machine(self, tmp):
        self.live = tmp / "frame.live"
        helper = self.args.lab / "patches_src/z5ii-tools/z5ii_liveview.py"
        data = helper.read_bytes()
        helper_sha = sha(data)
        ensure(helper_sha in REFERENCES, f"unexpected live-view model: {helper_sha}")
        tree = ast.parse(data)
        options, = [ast.literal_eval(a.value) for a in tree.body if isinstance(a, ast.Assign)
                    and isinstance(a.targets[0], ast.Name) and a.targets[0].id == "Z9_PROPS"]
        raw = tmp / "neutral.raw"
        data = struct.pack("<8s6I", b"NZ9RAW1", 640, 480, 12, 0, 0, 4095) + struct.pack("<H", 256) * (640 * 480)
        raw.write_bytes(data)
        self.sensor = dict(helper=helper_sha, raw=sha(data), props=sha(options.encode("ascii")))
        return (f",scanout-live={self.live},z9-capture=on,z9-capture-raw={raw},"
                f"z9-capture-props={options}" + (",imu-mg=1000:0:0" if self.landscape else ""))

    @staticmethod
    def key(qmp, stats, value):
        with stats.switch:
            index, reports, frames = len(stats.clocked), len(stats.keys), stats.key_frames
        qmp.call("qom-set", path="/machine", property="mcu-keys", value=value)
        with stats.switch:
            def delivered():
                if len(stats.keys) <= reports or stats.keys[reports][1] != value:
                    return False
                # FXPEER precedes held on the instrumented lab transport.
                if stats.peer or stats.clocked:
                    return len(stats.clocked) == index + 1
                return stats.key_frames > frames or stats.log_capped

            if not stats.switch.wait_for(delivered, timeout=3.0):
                return False
            if stats.clocked or stats.key_frames > frames:
                return True
            stats.dwell += 1
        # Mainline suppresses frame logs after 400. Keep the exact held
        # acknowledgement and allow the queued report to reach the guest.
        time.sleep(.18)
        return True

    def tap(self, qmp, stats, name):
        pressed = stats.now()
        received = self.key(qmp, stats, name)
        try:
            if received:
                time.sleep(self.args.hold_ms / 1000)
        finally:
            released = stats.now()
            release_ok = self.key(qmp, stats, "")
        if not received or not release_ok:
            self.failed = "MCU delivery " + name
        return pressed, released

    def matches(self, state, step):
        return proof.matches(state, step, self.full)

    def frame_ready(self, frame, step):
        return proof.frame_ready(frame, step, self.landscape)

    def content_changed(self, frame, previous, state, step):
        return frame["rgb"] != previous["rgb"]

    def observe(self, qmp, step, frame):
        pass

    def stable(self, step, frame, previous):
        return previous == frame["rgb"]

    def present(self, item):
        pass

    def survey(self, qmp, stats, ticks):
        frames = []
        if not self.key(qmp, stats, ""):
            self.failed = "initial MCU delivery"
            return frames
        for index, step in enumerate(self.plan):
            pressed = released = None
            if step.key:
                pressed, released = self.tap(qmp, stats, step.key)
                if self.failed:
                    break
                time.sleep(.68)
            timeout = 65 if not index else (35 if step.key == "menu" else 12)
            until = time.monotonic() + timeout
            last = {}
            last_rgb = None
            while time.monotonic() < until and not stats.first_error and not stats.stops:
                if not index and not stats.shell:
                    time.sleep(.3)
                    continue
                # A previous attempt is a throw-away private PNG within the
                # new run directory. Never touch an existing capture.
                dest = self.folder / ".candidate.png"
                qmp.call("stop")
                try:
                    last = page_state(qmp, self.full)
                    frame = None
                    if self.matches(last, step):
                        frame = frozen_frame(self.scanout, self.live, dest)
                        if frame:
                            self.observe(qmp, step, frame)
                    elapsed = stats.now()
                    if elapsed - ticks[-1][0] >= 4:
                        ticks.append([elapsed, *(cpu["IRQ"] for cpu in stats.exc[:3])])
                finally:
                    qmp.call("cont")
                if frame:
                    changed = not frames or (frame["ticks"] > frames[-1]["frame"]["ticks"] and
                                              frame["seq"] > frames[-1]["frame"]["seq"] and
                                              self.content_changed(frame, frames[-1]["frame"], last, step))
                    if changed and self.frame_ready(frame, step):
                        if self.stable(step, frame, last_rgb):
                            name = proof.shot_name(index, step)
                            dest.rename(self.folder / name)
                            item = dict(last, name=step.name, key=step.key, frame=frame, png=name,
                                        at=elapsed, pressed=pressed, released=released)
                            print(f"{index:02} {elapsed:7.2f} {step.name:16s} {last['app']} "
                                  f"{last['depth']} {last['id']} row {last['selected']} "
                                  f"EL0 {last.get('module')} RGB {last_rgb[:12]}", flush=True)
                            frames.append(item)
                            self.present(item)
                            break
                        last_rgb = frame["rgb"]
                    dest.unlink()
                time.sleep(.20 if index else .55)
            else:
                self.failed = step.name
                print("STOP before further input", step.name, flush=True)
                save(self.folder / "stop.json", dict(expected=step._asdict(), last=last, at=stats.now()))
                break
            if step.page == proof.PREVIEW:
                time.sleep(1.5)
        return frames

    def annotate(self, result, stats):
        result["native"] = dict(schema=proof.SCHEMA, vr_unchanged=True, sensor=self.sensor,
                                temperature=stats.temperature,
                                scanout=sha(self.scanout.read_bytes()), hold_ms=self.args.hold_ms,
                                extra=self.args.extra, rotation=stats.rotation, nv12=stats.nv12,
                                lut_ignored=stats.lut_ignored, ready_masks=stats.ready_masks,
                                peer=stats.peer, keys=stats.keys, retries=stats.retries, clocked=stats.clocked,
                                trace=stats.ui, serial_counts=stats.serial_stats, stopped_at=self.failed)
        if self.cycles:
            result["native"]["cycles"] = self.cycles
        if self.landscape:
            result["native"]["imu_mg"] = [1000, 0, 0]

    def finish(self, result, stats, manifest):
        self.annotate(result, stats)
        result["problems"] = proof.check(result, manifest)
        save(self.folder / "receipt.json", result)
        print("PASS" if not result["problems"] else "FAIL", result["mode"],
              result["wall_seconds"], result["cpu_exceptions"][:3], result["problems"][:10], flush=True)
        return result


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for arg in ("p0", "li", "poc", "lab", "out"):
        ap.add_argument("--" + arg, type=Path, required=True)
    ap.add_argument("--mode", choices=proof.MODES, default="full")
    ap.add_argument("--hold-ms", type=int, default=240)
    ap.add_argument("--extra", type=int, default=0, help="0..7 extra Hello activations")
    ap.add_argument("--cycles", type=int, default=0, choices=range(11), help="repeat menu entry and exit in one boot")
    ap.add_argument("--no-observe", dest="observe", action="store_false")
    ap.add_argument("--multi", dest="single", action="store_false")
    ap.add_argument("--landscape", action="store_true", help="present a horizontal camera to the guest IMU")
    view = ap.add_mutually_exclusive_group()
    ap.add_argument("--idle-pause", type=int, help="pause an idle interactive VM after 5..45 s (default 30, 0 disables)")
    view.add_argument("--window", action="store_true", help="manual QEMU display and switch controls")
    view.add_argument("--window-test", action="store_true", help="exercise the hidden display and buttons")
    args = ap.parse_args()
    if args.idle_pause is not None and (not args.window or args.idle_pause != 0 and not 5 <= args.idle_pause <= 45):
        ap.error("--idle-pause applies to --window only, choose 0 or 5..45")
    if args.idle_pause is None:
        args.idle_pause = 30 if args.window else 0
    args.lab, args.out = args.lab.resolve(), args.out.resolve()
    if args.out.is_relative_to(ROOT.resolve()) or args.out.exists():
        ap.error("supply a NEW private directory outside the source tree")
    if not 70 <= args.hold_ms <= 450 or not 0 <= args.extra <= (7 if args.mode == "full" else 0):
        ap.error("hold 70..450 ms; extra 0..7 only for full")
    if args.cycles and (args.mode != "full" or args.extra or args.window):
        ap.error("--cycles needs a scripted full run without --extra")
    if args.lab.parent not in (Path("/tmp"), Path("/var/tmp")):
        ap.error("use a dedicated menu lab")
    args.seconds = args.settle = 20
    args.menu = args.gui_shim = args.ui_fixture = args.blank_nand = args.debug = False
    os.umask(0o077)
    args.out.mkdir(mode=0o700, parents=True)
    if args.window or args.window_test:
        from menu_window import run
        return run(args, Display, Trace, frozen_frame, save)
    d = boot.run(args, display=Display(args), stats_class=Trace)
    return int(bool(d["problems"]))


if __name__ == "__main__":
    sys.exit(main())
