"""Local WSLg panel. The camera area is a lossless guest scanout only."""
import queue
import struct
import threading
import time
import tkinter as tk

import boot
import menu_replay as proof

KEYMAP = {"m": "menu", "escape": "menu", "return": "ok", "kp_enter": "ok",
          "space": "center", "up": "up", "down": "down", "left": "left", "right": "right",
          "f12": "save"}
BG, CARD, WHITE, MUTED, GOLD = "#101317", "#20252d", "#f3f5f7", "#b2bbc8", "#ffdc39"


class Panel:
    def __init__(self, args):
        self.root = root = tk.Tk()
        self.test = args.window_test
        if self.test:
            root.withdraw()
        root.title("Fenestra   /   Z5II   C 1.20   /   QEMU")
        root.configure(bg=BG)
        self.divisor = 1 if root.winfo_screenheight() >= 1070 and root.winfo_screenwidth() >= 1700 else 2
        self.messages = queue.Queue()
        self.commands = queue.Queue(maxsize=1)
        self.quit = threading.Event()
        self.enabled = False
        self.painted = 0
        self.invoked = []
        self.error = ""
        self.result = 1
        self.latest = None
        self.count = 0
        self.folder = args.out
        root.protocol("WM_DELETE_WINDOW", self.close)
        root.bind("<Control-q>", lambda event: self.close())
        root.bind("<KeyPress>", self.press)
        self.width, self.height = 1280//self.divisor, 960//self.divisor
        self.view = tk.Canvas(root, width=self.width, height=self.height, bg="black",
                              highlightthickness=0, borderwidth=0)
        self.view.pack(side="left", anchor="center")
        self.screen = self.view.create_image(0, 0, anchor="nw")
        sidebar = tk.Frame(root, bg=BG, padx=20, pady=18)
        sidebar.pack(side="left", fill="y")

        def label(text, size=10, fg=WHITE, pad=0, bold=False):
            widget = tk.Label(sidebar, text=text, font=("DejaVu Sans", size, "bold" if bold else "normal"),
                              justify="left", anchor="w", bg=BG, fg=fg, wraplength=236)
            widget.pack(fill="x", pady=pad)
            return widget

        label("FENESTRA", 10, GOLD, bold=True)
        label("Z5II   /   C 1.20", 17, pad=4, bold=True)
        label("QEMU    •    " + args.mode.upper(), 9, MUTED)
        self.state = label("Starting camera...", 10, GOLD, pad=14)
        self.buttons = {}
        pad = tk.Frame(sidebar, bg=BG)
        pad.pack(fill="x", pady=4)
        for k in range(3):
            pad.columnconfigure(k, weight=1, uniform="key")
        for k, title, r, c, span in (("menu", "MENU   ·   M", 0, 0, 3), ("up", "↑", 1, 1, 1),
                                     ("left", "←", 2, 0, 1), ("center", "●", 2, 1, 1),
                                     ("right", "→", 2, 2, 1), ("down", "↓", 3, 1, 1),
                                     ("ok", "OK   ·   Enter", 4, 0, 3)):
            btn = tk.Button(pad, text=title, bg=CARD, fg=WHITE, activebackground=GOLD, activeforeground=BG,
                            relief="flat", bd=0, width=6, pady=7, takefocus=False,
                            font=("DejaVu Sans", 10 if span == 3 else 13, "bold"),
                            command=lambda key=k: self.submit(key))
            btn.grid(row=r, column=c, columnspan=span, sticky="ew", padx=2, pady=2)
            self.buttons[k] = btn
        label("Arrows to move   ·   Space for center\nEsc for MENU   ·   Ctrl+Q to close", 9, MUTED, 8)
        hint = ("MENU then ←, ↓ × 4, → × 3\nopens Hello. Wait for each screen." if args.mode == "full" else
                "MENU then ←, ↓ × 4, →\nopens the stock setup menu.")
        label(hint, 9, WHITE, 5)
        self.buttons["save"] = tk.Button(sidebar, text="Save scanout   ·   F12", command=lambda: self.submit("save"),
                                          bg=CARD, fg=WHITE, activebackground=GOLD, activeforeground=BG,
                                          relief="flat", bd=0, takefocus=False, pady=8)
        self.buttons["save"].pack(side="bottom", fill="x", pady=4)
        root.update_idletasks()
        if self.divisor == 1 and root.winfo_reqwidth() > root.winfo_screenwidth() - 24:
            self.divisor = 2
            self.width, self.height = 640, 480
            self.view.configure(width=self.width, height=self.height)
        self.set_ready(False)
        root.report_callback_exception = self.callback_error

    def callback_error(self, kind, exc, trace):
        self.error = kind.__name__
        self.close()
        self.root.after(100, self.poll)

    def close(self):
        self.quit.set()
        self.set_ready(False)
        self.state.configure(text="Closing QEMU...")

    def set_ready(self, value):
        self.enabled = value and not self.quit.is_set()
        for w in self.buttons.values():
            w.configure(state="normal" if self.enabled else "disabled")

    def press(self, event):
        key = KEYMAP.get(event.keysym.lower())
        if key:
            self.submit(key)
            return "break"

    def submit(self, key):
        if not self.enabled or key not in self.buttons:
            return
        if key == "save":
            if self.latest is not None:
                self.count += 1
                path = self.folder / f"capture_{self.count:03d}.png"
                with path.open("xb") as f:
                    f.write(self.latest)
                self.state.configure(text="Saved " + path.name)
            return
        self.set_ready(False)
        self.state.configure(text=key.upper() + "   /   waiting for camera")
        self.invoked.append(key)
        self.commands.put_nowait(key)

    def render(self, data):
        raw = tk.PhotoImage(data=data, format="png", master=self.root)
        if (raw.width(), raw.height()) != (1280, 960):
            raise ValueError("unexpected frame size")
        self.current = raw if self.divisor == 1 else raw.subsample(2, 2)
        self.view.itemconfigure(self.screen, image=self.current)
        self.latest = data
        self.painted += 1

    def poll(self):
        while not self.messages.empty():
            tag, data = self.messages.get_nowait()
            if tag == "done":
                self.result = data
                self.root.destroy()
                return
            if self.quit.is_set():
                continue
            if tag == "frame":
                payload, event = data
                self.render(payload)
                self.root.update_idletasks()
                if event:
                    event.set()
            elif tag == "ready":
                self.state.configure(text=data)
                self.set_ready(True)
            elif tag == "standby":
                self.set_ready(False)
                self.state.configure(text="Camera off   /   close and relaunch")
            elif tag == "paused" and self.enabled:
                self.state.configure(text="VM paused   /   key to resume")
            elif tag == "invoke":
                self.set_ready(True)
                self.buttons[data].invoke()
        self.root.after(25, self.poll)

    def show(self, data, wait=False):
        event = threading.Event() if wait else None
        self.messages.put(("frame", (data, event)))
        if event and not event.wait(5):
            raise RuntimeError("Tk did not present a frame")


def run(args, display_class, stats_class, capture, save):
    panel = Panel(args)

    class Viewer(display_class):
        def __init__(self, options):
            super().__init__(options)
            self.pauses = []
            self.power_flags = []

        def present(self, item):
            panel.show((self.folder / item["png"]).read_bytes(), wait=True)

        def tap(self, qmp, stats, name):
            if panel.test:
                panel.messages.put(("invoke", name))
                if panel.commands.get(timeout=5) != name:
                    raise RuntimeError("button dispatch mismatch")
            return super().tap(qmp, stats, name)

        def survey(self, qmp, stats, ticks):
            if panel.test:
                return super().survey(qmp, stats, ticks)
            self.plan = self.plan[:1]
            initial = super().survey(qmp, stats, ticks)
            if not initial or self.failed:
                return initial
            tmp = self.live.with_name("panel.png")
            panel.messages.put(("ready", "Ready   /   press M for menu"))
            last_seq = initial[0]["frame"]["seq"]
            waiting = 0
            deadline = 0
            changed = False
            idle_from = stats.now()
            paused = False
            next_power_check = 0
            before = initial[0]["frame"]["rgb"]
            current = initial[0]["frame"]
            # Free exploration. Read scanout-live without freezing the VM.
            # A racing header is discarded and resampled on the next tick.
            while not panel.quit.is_set():
                if not args.observe and not paused and stats.now() >= next_power_check:
                    # A guest may park the CPUs without toggling the board's
                    # power-hold line. Observe its verified request flag. Do
                    # not infer power loss from silence or a missing page.
                    word = qmp.words(0xa03385470, 1)
                    next_power_check = stats.now() + .25
                    if word:
                        flag = word[0] & 255
                        if flag in (0, 1) and (not self.power_flags or flag != self.power_flags[-1][1]):
                            self.power_flags.append([stats.now(), flag])
                        if len(self.power_flags) >= 2 and flag == 1:
                            stats.power_down = "guest-request"
                if stats.power_down:
                    # A menu timeout may leave a stale scanout on this board.
                    # The MCU's physical power-up path is not present in PR 2.
                    panel.messages.put(("standby", None))
                    panel.quit.wait()
                    break
                if stats.stops or stats.first_error:
                    self.failed = "guest stop"
                    break
                now = stats.now()
                if not paused and now - ticks[-1][0] >= 5:
                    ticks.append([now, *(cpu["IRQ"] for cpu in stats.exc[:3])])
                try:
                    button = panel.commands.get(timeout=.07)
                except queue.Empty:
                    button = None
                if paused:
                    if not button:
                        continue
                    # Resume the same VM. The first new event is the user's
                    # actual key. Never send a synthetic keepalive.
                    qmp.call("cont")
                    self.pauses[-1]["resume"] = stats.now()
                    paused = False
                if button:
                    before = current["rgb"]
                    changed = False
                    self.tap(qmp, stats, button)
                    if self.failed:
                        break
                    waiting = stats.now()
                    deadline = waiting + (16 if button == "menu" else 3)
                with self.live.open("rb") as f:
                    header = f.read(24)
                seq = struct.unpack_from("<Q", header, 16)[0]
                if seq != last_seq and not seq & 1:
                    frame = capture(self.scanout, self.live, tmp)
                    if frame:
                        panel.show(tmp.read_bytes(), wait=True)
                        tmp.unlink()
                        last_seq = frame["seq"]
                        current = frame
                        changed = current["rgb"] != before and current["lit"] >= 200000
                if waiting and changed and stats.now() - waiting >= .34:
                    waiting = 0
                    idle_from = stats.now()
                    panel.messages.put(("ready", "Ready"))
                if waiting and stats.now() >= deadline:
                    waiting = 0
                    idle_from = stats.now()
                    panel.messages.put(("ready", "No new frame   /   input ready"))
                if args.idle_pause and not waiting and stats.now() - idle_from >= args.idle_pause:
                    qmp.call("stop")
                    status = qmp.call("query-status")
                    if status["running"] or status["status"] != "paused":
                        raise RuntimeError("QEMU did not pause")
                    self.pauses.append(dict(start=stats.now(), idle_from=idle_from, resume=None,
                                            reports=len(stats.clocked), seq=last_seq, rgb=current["rgb"]))
                    paused = True
                    panel.messages.put(("paused", None))
            return initial

        def annotate(self, d, stats):
            super().annotate(d, stats)
            d["native"]["window"] = dict(hidden=panel.test, presented=panel.painted,
                                         controls=panel.invoked, saved=panel.count)
            if not panel.test:
                d["native"]["window"].update(idle_pause=args.idle_pause, pauses=self.pauses,
                                                power_down=stats.power_down, power_flags=self.power_flags)

        def finish(self, d, stats, manifest):
            if panel.test:
                return super().finish(d, stats, manifest)
            self.annotate(d, stats)
            # A free session can stop on any page and has no scripted verdict.
            d["schema"] = "fenestra-z5ii.free-window/v1"
            d["problems"] = [x for x, bad in (("incomplete emulator exit", not d["completed"] or d["code"]),
                             ("guest fault", d["stops"] or d["first_rtos_fault"]),
                             ("monitor error", d["monitor_errors"] or not d["drained"]),
                             ("Tk callback " + panel.error, panel.error),
                             (self.failed, self.failed)) if bad]
            save(self.folder / "window.json", d)
            return d

    def guest():
        code = 1
        try:
            result = boot.run(args, display=Viewer(args), stats_class=stats_class)
            code = int(bool(result["problems"]))
        except Exception as exc:
            print("Viewer stopped:", type(exc).__name__, str(exc), flush=True)
        finally:
            panel.messages.put(("done", code))

    th = threading.Thread(target=guest, name="QEMU")
    th.start()
    panel.root.after(25, panel.poll)
    try:
        panel.root.mainloop()
    finally:
        panel.quit.set()
        th.join()
    print(f"Window presented {panel.painted} guest images, sent {len(panel.invoked)} keys", flush=True)
    return panel.result or int(bool(panel.error))
