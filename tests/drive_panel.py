#!/usr/bin/env python3
"""Run in Xvfb. Route both keyboard and pointer events through real Tk bindings.

Z5II_WINDOW_READBACK points to the compiled window_readback helper. The
program only reads its own mapped Tk window. No synthesized camera pixels.
Z5II_PANEL_PAUSE_SECONDS optionally leaves preview and Hello idle before input.
Z5II_PANEL_END=paused or standby tests a window closed directly from that state.
"""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import time
import traceback

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "emulation"))
import native_menu
import menu_replay as proof
import menu_window

CONTROL = {"menu": "m", "left": "Left", "right": "Right", "up": "Up", "down": "Down",
           "center": "space", "ok": "Return"}
PLAN = proof.scenario("full")
VISITS = [*range(8), *range(10, 20)]


class PanelTest(menu_window.Panel):
    def __init__(self, args):
        super().__init__(args)
        self.landscape = args.landscape
        self.freeze = args.idle_pause
        self.expect = os.environ.get("Z5II_PANEL_END", "")
        if self.expect not in ("", "paused", "standby"):
            raise ValueError("unknown end state")
        if self.expect and ((self.expect == "paused") != bool(self.freeze)):
            raise ValueError("standby requires --idle-pause 0, paused requires an idle pause")
        self.pause = int(os.environ.get("Z5II_PANEL_PAUSE_SECONDS", "0"))
        if not 0 <= self.pause <= 900:
            raise ValueError("pause must be 0..900 seconds")
        self.rests = []
        self.end = time.monotonic() + 200 + self.pause*2
        self.helper = Path(os.environ["Z5II_WINDOW_READBACK"]).resolve(strict=True)
        self.steps, self.rendered = [], []
        self.sent = time.monotonic()
        self.root.after(300, self.advance)

    def stroke(self, key, state=0):
        self.root.focus_force()
        for kind in ("KeyPress", "KeyRelease"):
            self.root.event_generate("<" + kind + ">", keysym=key, state=state)

    def click(self, key):
        widget = self.buttons[key]
        for event in ("Enter", "ButtonPress-1", "ButtonRelease-1", "Leave"):
            widget.event_generate("<" + event + ">", x=widget.winfo_width()//2, y=widget.winfo_height()//2)

    def advance(self):
        if self.quit.is_set():
            return
        i = len(self.steps)
        now = time.monotonic()
        if now > self.end or (i and now-self.sent > 40):
            raise RuntimeError(f"timeout at {i} after {self.invoked[-2:]}")
        if self.enabled and self.latest and now - self.sent > .60:
            step = PLAN[VISITS[i]]
            pin = proof.rgb_key(True, step.page, step.row, step.presses, step.name, self.landscape)
            live = self.folder / "current.png"
            with live.open("xb") as f:
                f.write(self.latest)
            try:
                rgb = proof.summary(subprocess.check_output([self.recorder, "--check", live], text=True))["rgb"]
            finally:
                live.unlink()
            if rgb == proof.REFERENCES[pin]:
                self.root.update_idletasks()
                path = self.folder / f"window_{i+1:03d}.png"
                self.stroke("F12")
                shot = self.folder / f"capture_{i+1:03d}.png"
                if self.count != i+1 or shot.read_bytes() != self.latest:
                    raise RuntimeError("F12 capture mismatch")
                self.root.update_idletasks()
                x = self.view.winfo_rootx() - self.root.winfo_rootx()
                y = self.view.winfo_rooty() - self.root.winfo_rooty()
                w, h, digest = subprocess.check_output([self.helper, str(self.root.winfo_id()), str(x),
                    str(y), str(self.divisor), path, shot], text=True).split()
                if self.divisor == 1 and digest != rgb:
                    raise RuntimeError("window region differs from guest")
                self.rendered.append(dict(image=path.name, width=int(w), height=int(h), divisor=self.divisor,
                    left=x, top=y, camera_rgb=digest, guest_rgb=rgb, sha256=hashlib.sha256(path.read_bytes()).hexdigest()))
                self.steps.append([i, step.name, step.page, hashlib.sha256(self.latest).hexdigest(),
                                   shot.name, round(now-self.sent, 3) if i else 0])
                print(f"DISPLAY {i} {step.name} {w}x{h} 1/{self.divisor} {digest[:14]}", flush=True)
                if len(self.steps) == len(VISITS):
                    native_menu.save(self.folder / "window_checks.json", self.steps)
                    native_menu.save(self.folder / "display.json", self.rendered)
                    if self.pause:
                        native_menu.save(self.folder / "rests.json", self.rests)
                    self.stroke("q", state=4)
                    if not self.quit.is_set():
                        raise RuntimeError("Ctrl+Q not received")
                    return
                if i == 10 and self.expect:
                    self.root.after(250, self.wait_end, time.monotonic())
                    return
                if self.pause and i in (0, 10):
                    self.root.after(self.pause*1000, self.after_pause, i, time.monotonic(), self.painted)
                    return
                self.dispatch_key(i)
        self.root.after(90, self.advance)

    def wait_end(self, start):
        if self.quit.is_set():
            return
        elapsed = time.monotonic() - start
        if elapsed > 165:
            raise RuntimeError("missing " + self.expect + " state")
        text = self.state.cget("text")
        expected = "VM paused" if self.expect == "paused" else "Camera off"
        if not text.startswith(expected):
            self.root.after(250, self.wait_end, start)
            return
        if self.enabled != (self.expect == "paused"):
            raise RuntimeError("unexpected post-idle controls")
        self.root.update_idletasks()
        screen = self.folder/"end.png"
        raw = self.folder/"end_guest.png"
        with raw.open("xb") as f:
            f.write(self.latest)
        x = self.view.winfo_rootx() - self.root.winfo_rootx()
        y = self.view.winfo_rooty() - self.root.winfo_rooty()
        size = subprocess.check_output([self.helper, str(self.root.winfo_id()), str(x), str(y),
                                        str(self.divisor), screen, raw], text=True).split()
        native_menu.save(self.folder / "end.json", dict(state=self.expect, enabled=self.enabled, label=text,
            elapsed=round(elapsed, 3), width=int(size[0]), height=int(size[1]), camera_rgb=size[2],
            left=x, top=y, divisor=self.divisor, sha256=hashlib.sha256(screen.read_bytes()).hexdigest(),
            raw_sha256=hashlib.sha256(raw.read_bytes()).hexdigest()))
        native_menu.save(self.folder / "window_checks.json", self.steps)
        native_menu.save(self.folder / "display.json", self.rendered)
        print("END", self.expect, round(elapsed, 3), text, flush=True)
        self.stroke("q", state=4)
        if not self.quit.is_set():
            raise RuntimeError("Ctrl+Q not received")

    def after_pause(self, i, start, painted):
        end = time.monotonic()
        name = f"idle_{i:02d}.png"
        with (self.folder / name).open("xb") as f:
            f.write(self.latest)
        self.rests.append(dict(index=i, seconds=round(end-start, 3), file=name,
                               updates=self.painted-painted, sha256=hashlib.sha256(self.latest).hexdigest()))
        if 0 < self.freeze < self.pause - 1:
            if not self.state.cget("text").startswith("VM paused"):
                raise RuntimeError("missing paused indicator")
            screen = self.folder / f"paused_{i:02d}.png"
            x = self.view.winfo_rootx() - self.root.winfo_rootx()
            y = self.view.winfo_rooty() - self.root.winfo_rooty()
            w, h, crop = subprocess.check_output([self.helper, str(self.root.winfo_id()), str(x),
                str(y), str(self.divisor), screen, self.folder/name], text=True).split()
            self.rests[-1].update(image=screen.name, width=int(w), height=int(h), divisor=self.divisor,
                left=x, top=y, camera_rgb=crop, screen_sha256=hashlib.sha256(screen.read_bytes()).hexdigest())
        print("IDLE", self.rests[-1], flush=True)
        if not self.enabled or self.rests[-1]["sha256"] != self.steps[i][3]:
            native_menu.save(self.folder / "rests.json", self.rests)
            raise RuntimeError("guest image changed while idle")
        self.dispatch_key(i)
        self.root.after(90, self.advance)

    def dispatch_key(self, i):
        key = PLAN[VISITS[i+1]].key
        self.sent = time.monotonic()
        if i+1 in (4, 7, 9, 12, 15, 16):
            self.click(key)
        else:
            self.stroke("Escape" if i+1 == 17 else CONTROL[key])
        if len(self.invoked) != i+1 or self.invoked[-1] != key:
            raise RuntimeError("switch submission mismatch")

    def callback_error(self, *args):
        traceback.print_exception(*args)
        super().callback_error(*args)


if __name__ == "__main__":
    if "--window" not in sys.argv or "--window-test" in sys.argv:
        raise SystemExit("supply --window and the normal full-run arguments")
    PanelTest.recorder = Path(sys.argv[sys.argv.index("--lab")+1]) / "scanout"
    menu_window.Panel = PanelTest
    sys.exit(native_menu.main())
