#!/usr/bin/env python3
"""Isolate the no-sensor APPLV path on an unmodified stock EG. Diagnostic only."""
import argparse
import os
import struct
from pathlib import Path
import time

import boot
from build import ROOT
from native_menu import Display, Trace, frozen_frame, page_state, save
import menu_replay as proof


def scanout_status(path):
    if not path.is_file():
        return {"state": "not-created"}
    with path.open("rb") as f:
        data = f.read(248)
    if data[:8] != b"Z63LIVE1" or len(data) != 248:
        return {"state": "header"}
    seq, width, height, ticks = struct.unpack_from("<QIIQ", data, 16)
    state = "busy" if seq & 1 else "not-published" if not width or not height else "published"
    for prefix, label in ((b"no ROI", "no-roi"), (b"output size", "no-size"),
                          (b"the output is not running", "stopped"), (b"slot ", "incomplete-dma"),
                          (b"pixel format", "unsupported")):
        if data[48:].startswith(prefix):
            state = label
    return dict(state=state, seq=seq, width=width, height=height, ticks=ticks)


class Gates(Display):
    diagnostic = True

    def machine(self, tmp):
        self.live = tmp / "frame.live"
        return f",scanout-live={self.live}"

    def survey(self, qmp, stats, ticks):
        def sample(name):
            # In this diagnostic there may be no frame at all. Resume the
            # guest between reads. Never substitute a host-generated black PNG.
            path = self.folder / (name + ".png")
            until = time.monotonic() + 8
            while True:
                qmp.call("stop")
                try:
                    s = page_state(qmp, False)
                    frame = frozen_frame(self.scanout, self.live, path)
                    if frame or time.monotonic() >= until:
                        return dict(s, name=name, frame=frame, display=scanout_status(self.live), at=stats.now())
                finally:
                    qmp.call("cont")
                time.sleep(.20)

        end = time.monotonic() + 35
        while not stats.ready_masks and time.monotonic() < end:
            time.sleep(.2)
        if not self.key(qmp, stats, ""):
            self.failed = "no MCU release"
            return []
        time.sleep(1)
        base = sample("base")
        if not base["frame"]:
            self.failed = "no base scanout"
        self.tap(qmp, stats, "menu")
        time.sleep(4)
        return [base, sample("menu")]

    def finish(self, result, stats, manifest):
        self.annotate(result, stats)
        result["schema"] = "fenestra-z5ii.no-sensor/v1"
        result["native"]["schema"] = "fenestra-z5ii.applv-switch/v1"
        result["mask"] = self.args.mask
        result["problems"] = proof.check_gate(result, manifest)
        save(self.folder / "receipt.json", result)
        print("DIAGNOSTIC", result["mask"], [s.get("depth") for s in result["menu"]],
              result["problems"] or "PASS", flush=True)
        return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("lab", "p0", "li", "poc", "out"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--mask", type=lambda v: int(v, 0), choices=proof.MASKS, required=True)
    parser.add_argument("--multi", dest="single", action="store_false", help="optional MTTCG timing comparison")
    args = parser.parse_args()
    args.lab, args.out = args.lab.resolve(), args.out.resolve()
    if args.out.is_relative_to(ROOT.resolve()) or args.out.exists():
        parser.error("choose a new private directory outside this project")
    if args.lab.parent not in (Path("/tmp"), Path("/var/tmp")):
        parser.error("dedicated menu lab required")
    args.mode = "stock"
    args.gui_shim = args.observe = True
    args.ui_fixture = args.menu = args.blank_nand = args.debug = False
    args.hold_ms, args.extra = 380, 0
    args.seconds = args.settle = 21
    os.umask(0o077)
    args.out.mkdir(parents=True)
    os.environ["Z5II_UI_READY_BITS"] = str(args.mask)
    result = boot.run(args, display=Gates(args), stats_class=Trace)
    return int(bool(result["problems"]))


if __name__ == "__main__":
    raise SystemExit(main())
