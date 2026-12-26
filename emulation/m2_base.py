# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Real LI + isolated P0. QMP reads and MCU keys only."""
import argparse
import json
from pathlib import Path
import tempfile
import struct

import boot
import card
import m2_exfat
import m2_sd
import native_menu
import menu_replay as proof
from build import OUT, ensure, sha, verify


class Display(native_menu.Display):
    def __init__(self, args):
        super().__init__(args)
        self.plan = self.plan[:17] + [
            proof.Step(name, key, page, row, 2) for name, key, page, row in (
                ("select_demo", "down", proof.MAIN, 1),
                ("demo", "right", proof.HELLO, 0),
                ("play", "ok", proof.HELLO, 0),
                ("pause", "center", proof.HELLO, 0),
                ("demo_back", "down", proof.HELLO, 1),
                ("back", "ok", proof.MAIN, 1),
                ("exit", "left", proof.SETUP, 0))]

    def survey(self, qmp, stats, ticks):
        if boot.collect(qmp).get("control", {}).get("result"):
            self.failed = "attach"
            return []
        return super().survey(qmp, stats, ticks)

    def frame_ready(self, frame, step):
        if step.page == proof.MAIN:
            return ((frame["width"], frame["height"]) == (1280, 960) and
                    abs(frame["top"] - (237 + 78 * step.row)) <= 2 and
                    72 <= frame["rows"] <= 77 and 280000 < frame["lit"] < 380000)
        return super().frame_ready(frame, step)

    def matches(self, state, step):
        if step.page == proof.MAIN:
            if state.get("count") != 3:
                return False
            state = dict(state, count=2)
        return proof.matches(state, step, True)

    def finish(self, result, stats, manifest):
        self.annotate(result, stats)
        if self.failed and (self.folder / "stop.json").exists():
            print("failed", self.failed, (self.folder / "stop.json").read_text()[:1500])
        return result


def failed_module(hello):
    # A valid portable services module. A single EL0 entry returns 1 without
    # requesting any capabilities or publishing controls.
    package = bytearray(hello[:128])
    package.extend(struct.pack("<6I", 0, 152, 8, 8, 5, 4))
    package.extend(struct.pack("<II", 0x52800020, 0xd65f03c0))
    struct.pack_into("<5IQ", package, 88, len(package), 8, 0, 1, 0, 0)
    package[56:88] = bytes.fromhex(sha(package[128:]))
    return bytes(package)


def run(args):
    fault = args.case == "Q3-fault"
    dynamic = args.profile == "m2-dynamic"
    ensure(not fault or (dynamic and not args.plugins), "fault case requires dynamic root layout")
    root = OUT / args.profile
    manifest = verify.profile(root / "manifest.json")
    ensure(manifest["m1_profile"] == args.profile, "wrong build")
    args.m1_build, args.m1_profile = root, args.profile
    args.mode = "no-card" if args.case == "Q1" else "full"
    args.seconds, args.settle = (135 if args.case.startswith("Q3") else 90), 12
    args.observe = args.single = True
    args.menu = args.ui_fixture = args.gui_shim = args.blank_nand = args.debug = False
    args.extra, args.hold_ms = 0, 240
    args.fk_digest = m2_sd.FK_SHA
    args.scratch = tempfile.gettempdir()

    def stage(root):
        files = {}
        for name in (card.FRAG, card.RECIPE, card.BOOT, card.PORT, card.HELLO,
                     "FENESTRA/demo.wlm", m2_sd.FK):
            data = (root / name).read_bytes()
            ensure(sha(data) == manifest["files"][name]["sha256"], name)
            files[name] = data
        if fault:
            del files[m2_sd.FK]
            files["FENESTRA/fault.wlm"] = failed_module(files[card.HELLO])
        if fault:
            bad = files[card.HELLO]
            files["FENESTRA/PLUGINS/bad.wlm"] = bad[:-1] + bytes([bad[-1] ^ 1])
        if args.plugins:
            files["FENESTRA/PLUGINS/fk754.wlm"] = files.pop(m2_sd.FK)
            bad = files[card.HELLO]
            files["FENESTRA/corrupt.wlm"] = bad[:-1] + bytes([bad[-1] ^ 1])
        files[m2_sd.MODEL] = m2_sd.synthetic()
        if args.case == "Q2":
            files["SAFE.FLG"] = b"1"
        return files

    def readback(qmp, state):
        state["hook"] = any(qmp.words(boot.CTRL+0x6b0, 2))
        if not state.get("sessions"):
            return
        port = int(state["port"]["port"], 16)
        if dynamic:
            state["rejected"] = qmp.words(port+manifest["port"]["rejected_offset"], 4)
            state["pools"] = qmp.words(port+manifest["port"]["pools_offset"], 8)
        hud = qmp.words(port+manifest["port"]["hud_offset"], 12)
        state["hud"] = struct.pack("<12I", *hud).split(b"\0", 1)[0].decode("ascii")
        state["metrics"] = qmp.words(port+manifest["port"]["metrics_offset"], 12)
        words = qmp.words(port+manifest["port"]["extra_offset"], 128)
        state["fk"] = words[:22]+words[126:]
        state["ui"] = qmp.words(boot.CTRL+1536, 32)
        addr = qmp.words(0xa03366500, 2)
        if len(addr) == 2 and addr[1] == 10:
            tail = qmp.words((addr[1] << 32) + addr[0] + 16, 2)
            if len(tail) == 2:
                state["heap_free"] = tail[0] + (tail[1] << 32)
        addr = qmp.words(0xa033664e0, 2)
        if len(addr) == 2 and addr[1] == 10:
            tail = qmp.words((addr[1] << 32) + addr[0] + 16, 2)
            if len(tail) == 2:
                state["pool_free"] = tail[0] + (tail[1] << 32)

    args.m2_inputs, args.readback = stage, readback
    with tempfile.TemporaryDirectory() as tmp:
        args.out = Path(tmp)
        display = Display(args) if args.case.startswith("Q3") else None
        d = boot.run(args, display=display, stats_class=native_menu.Trace if display else boot.Stats,
                     make_card=lambda work, files, mode: m2_exfat.make(work, files, "full"))
        print(json.dumps({k: d.get(k) for k in ("control", "port", "sessions", "events", "m1_state",
              "power_polls", "power_snapshot", "cpu_exceptions", "first_rtos_fault", "coverage", "qemu",
              "wall_seconds", "linux_banner", "shell_banner", "li_units", "data_readback", "stops",
              "monitor_errors", "hook", "metrics", "pools", "rejected", "fk", "ui", "pool_free", "heap_free", "hud")}))
        ensure(d["completed"] and d["drained"] and not d["code"] and not d["monitor_errors"] and
               not d["first_rtos_fault"] and not d["stops"] and d["data_readback"] and
               d["li_units"] == 13369 and d["shell_banner"] and
               all(cpu.get("IRQ") and set(cpu) <= {"IRQ", "SVC"} for cpu in d["cpu_exceptions"][:3]),
               "guest fault or incomplete run")
        if not display:
            ensure(not d["hook"] and not d.get("sessions") and not d.get("port"), "unexpected attach")
            if args.case == "Q2":
                ensure(d["control"]["gate"] == 4 and d["m1_state"][2] == 1 and
                       d["coverage"][card.BOOT][0] == 0, "missing SAFE indication")
            else:
                ensure(not d.get("control") and not d["slot1"] and not d["sectors"], "card present")
            return
        ensure(not display.failed and len(d["menu"]) == len(display.plan), "incomplete navigation")
        ensure(d["port"]["seen"] == 7 and d["port"]["prepared"] == (3 if fault else 7) and
               d["control"]["gate"] == 42 and d["hook"] != dynamic, "attach")
        if dynamic:
            pools = d["pools"]
            ensure(pools[1] == pools[3] == d["heap_free"] and pools[1] > 0, "Heap delta")
            ensure(pools[5] == (13094 if fault else 20710) and not pools[6], "package allocation")
            ensure(min(pools[2], d["pool_free"]) >= 8126464, "General floor")
        ensure(d["metrics"][4] and d["metrics"][5] and d["metrics"][6:8] == [1, 2], "demo frames")
        ensure(7864320 < d["pool_free"] <= 0xb00000, "Pool 0 tail")
        ensure(d["hud"] == ("Hello 0% 0C" if dynamic else "Hello | Body 0% 0C"), "power HUD")
        ensure(d["ui"][4] == 256 and 0 < d["ui"][6] < 250000 and d["ui"][19] == 2 and
               d["power_polls"] > 1 and d["menu"][13]["module"] == [2, 2], "menu")
        for session in d["sessions"]:
            ensure(not session["status"] and session["stage"] == 6 and
                   not session["spsr"] & 15 and not session["faults"], "EL0")
        if args.plugins:
            ensure(d["coverage"]["FENESTRA/PLUGINS/fk754.wlm"] == [16, 16] and
                   d["coverage"]["FENESTRA/corrupt.wlm"] == [5, 5], "nested scan")
        fk = d["fk"]
        if fault:
            ensure(d["rejected"][0] == 1 and d["rejected"][2:] == [10, 1] and
                   d["coverage"]["FENESTRA/PLUGINS/bad.wlm"] == [5, 5], "bad file not isolated")
            ensure(fk[0:3] == [5, 10, 0] and fk[17:20] == [1, 1, 1] and not fk[20] & 15,
                   "failed module did not execute in isolation")
            return
        ensure(fk[0:3] == [6, 0, 3040] and fk[18:20] == [3040, 3040] and not fk[20] & 15 and
               fk[-2:] == [4095, 3] and d["coverage"][m2_sd.MODEL] == [3010, 3010], "NO_MAP")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for arg in ("p0", "li", "lab"):
        cli.add_argument("--" + arg, type=Path, required=True)
    cli.add_argument("--profile", choices=("m2-base", "m2-dynamic"), default="m2-base")
    cli.add_argument("--case", choices=("Q1", "Q2", "Q3", "Q3-fault"), required=True)
    cli.add_argument("--plugins", action="store_true", help="nested fk754 plus damaged root module")
    options = cli.parse_args()
    run(options)
    print("PASS", options.case)
