# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Real LI + isolated P0. Q3-vnvm adds an in-memory, guest-only test producer."""
import argparse
import json
from pathlib import Path
import tempfile
import shutil
import time
import menu
import struct
import subprocess
import zlib

import boot
import card
import m2_exfat
import menu_settings
import m2_sd
import native_menu
import menu_replay as proof
from build import OUT, ensure, sha, verify, RC21, RC21_FRAGMENT, RC21_RECIPE


M3_GOLDEN = {
    "wl_hello_default_portable.wlm": "cbf27bf8727fb2e2bda041e8fa33becfa38e146ad2359be0edba7612c2c34df7",
    "wl_demo_default_portable.wlm": "505bf5e3e01f92d40ca01d14a7d83b89b18175fdb1a8fb56b4446b2b614feaf4",
}

# Scratch and shutdown shadows, scene store + two command lists, 32 KiB
# shared copy buffers and 128 B overhead per possible allocation.
M3_VNVM_RESERVE = 202808 + 99896 + 202736 + 3*128 + 131168 + 128 + 32768 + 32*128
HUD_ROW = 0x7ff2


def sample_applv(qmp, step, frame):
    # Frozen guest, read only. Mirror the C 1.20 kind-1 record lookup.
    view = menu.ptr(qmp.words(0xa0338a9b8, 2))
    ensure(menu.ddr(view), "view unavailable")
    device, mode = qmp.words(0xa03422180, 2)
    ensure(device in (1, 2, 4) and mode in (0, 1), "unknown output")
    target, = qmp.words(0x429a95b4 + 20 * mode + 16, 1)
    index = struct.pack("<2I", *qmp.words(0x4297d6f0, 2))[device]
    ensure(target <= 4 and index < 3, "unknown target")
    record = 0xa03064268 + index * 0x1938 + target * 0x208 + 0xb0
    rects = struct.unpack("<8H", struct.pack("<4I", *qmp.words(record + 0x1ec, 4)))
    root = qmp.words(0xa0338ce00, 70)
    ensure(len(root) == 70, "missing root")
    return dict(step=step.name, seq=frame["seq"], ticks=frame["ticks"], view=hex(view), id=qmp.words(view+84, 1)[0],
                state=qmp.words(view+208, 1)[0], device=device, mode=mode, target=target,
                enabled=qmp.words(record+0x4c, 1)[0], source=rects[:4], backing=rects[4:],
                root=root, visible=(root[10] >> 16) & 255, children=root[54], binding=root[66:69])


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

        self.interrupt = args.case == "Q3-scene-interrupt"
        self.cut = None
        if self.interrupt:
            # MENU unwinds one native level per press on C 1.20.
            self.plan = self.plan[:20] + [
                proof.Step(name, key, page, row, 2) for name, key, page, row in (
                    ("cut1", "left", proof.MAIN, 1),
                    ("demo2", "right", proof.HELLO, 0),
                    ("play2", "ok", proof.HELLO, 0),
                    ("cut2", "menu", proof.MAIN, 1),
                    ("setup2", "menu", proof.SETUP, 0),
                    ("tabs2", "menu", proof.TABS, 4),
                    ("live2", "menu", proof.PREVIEW, 0),
                    ("reopen", "menu", proof.TABS, 4),
                    ("setup3", "right", proof.SETUP, 0),
                    ("main3", "right", proof.MAIN, 1),
                    ("demo3", "right", proof.HELLO, 0),
                    ("play3", "ok", proof.HELLO, 0),
                    ("cut3", "left", proof.MAIN, 1),
                    ("exit", "left", proof.SETUP, 0),
                    ("tabs3", "menu", proof.TABS, 4),
                    ("live3", "menu", proof.PREVIEW, 0))]
        self.reboot = getattr(args, "reboot", None)
        if self.reboot:
            self.plan = self.plan[:11] + menu_settings.plan(self.reboot.phase)
        self.applv = []
        self.captures = {}
        if args.case == "Q3-applv":
            self.plan = self.plan[:3] + [proof.Step("return", "menu", proof.PREVIEW, 0, 0)]
        self.settings_top = None
        self.main_top = None
        self.hud = None

    def observe(self, qmp, step, frame):
        if self.args.case == "Q3-applv":
            self.applv.append(sample_applv(qmp, step, frame))
            return
        if self.args.profile not in ("m3-sd", "m4-furrykon", "m5a-furrykon") or (not self.interrupt and step.name not in ("setup_first", "demo", "play", "pause", "exit")):
            return
        state = boot.collect(qmp)
        base = int(state["port"]["port"], 16)
        self.scene_address = base + self.offset
        counters = qmp.words(self.scene_address, 20)
        print(step.name, "scene", counters, flush=True)
        frame["scene"] = counters
        handle = menu.ptr(qmp.words(0xa033664e0, 2))
        ensure(menu.ddr(handle), "missing pool handle")
        frame["pool"] = menu.ptr(qmp.words(handle+16, 2))
        ensure(frame["pool"] >= 7864320, "Pool 0 during scene")

    def stable(self, step, frame, previous):
        if self.args.case == "Q3-applv" and step.page == proof.PREVIEW:
            if sum(v["step"] == step.name for v in self.applv) < 4:
                return False
        if self.interrupt and step.name.startswith("play"):
            scene = frame["scene"]
            ensure(not any(scene[10:13]), "VG/renderer failure")
            first = self.captures.setdefault(step.name, frame)
            return (scene[3] > first["scene"][3] and frame["seq"] > first["seq"] and
                    frame["rgb"] != first["rgb"] and not scene[13])
        if self.args.profile in ("m3-sd", "m4-furrykon", "m5a-furrykon") and step.name == "play":
            # A submission may be waiting for the compositor. Require the
            # previous draw to have completed and the child to be unlinked.
            s = frame["scene"]
            if s[3] < 2 or s[13] or s[1] != s[14]:
                return False
            first = self.captures.get("first")
            if not first:
                self.captures["first"] = frame
                shutil.copyfile(self.folder / ".candidate.png", self.folder / "first.png")
                return False
            if self.args.case == "Q3-scene-calib" and (s[3] < 16 or frame["rgb"] != previous):
                return False
            return (s[3] > first["scene"][3] and frame["rgb"] != first["rgb"] and
                    frame["seq"] > first["seq"] and frame["ticks"] > first["ticks"])
        return super().stable(step, frame, previous)

    def stage(self, images, manifest):
        self.offset = manifest["port"].get("scene_offset")
        super().stage(images, manifest)
        busy = self.args.case == "Q3-vnvm-busy-menu"
        if not busy and self.args.case not in ("Q3-format", "Q3-vnvm", "Q3-vnvm-two", "Q3-vnvm-three"):
            return
        offsets = manifest["port"]["full_offsets"]
        delta = offsets["z5_full_diag"] - offsets["z5_guard_entry"]
        # Replace the worker's final task-exit call in the anonymous
        # QEMU EG copy. Production loader, Port and card remain unmodified.
        entry = 0x401fc000
        with tempfile.TemporaryDirectory() as folder:
            blob = Path(folder) / "producer.bin"
            subprocess.run(["clang-21", "-fuse-ld=lld", "--target=aarch64-none-elf", "-Oz", "-ffreestanding",
                            *(["-DBUSY_MENU"] if busy else []), "-mgeneral-regs-only", "-nostdlib", f"-DDIAG_DELTA={delta}",
                            f"-Wl,-Ttext={entry:#x},--oformat=binary,-e,fixture",
                            Path(__file__).with_name("m2_format_fixture.c" if self.args.case == "Q3-format" else "m2_vnvm_fixture.c"), "-o", blob], check=True)
            code = blob.read_bytes()
        eg = bytearray(images["eg"])
        start = entry - verify.BASE
        ensure(0 < len(code) <= 4096 and not any(eg[start:start+len(code)]), "producer space")
        signature = bytes.fromhex("08b38b520803a87200013fd6")  # task_exit via x8
        low, high = 0x401fd000-verify.BASE, boot.CTRL-verify.BASE
        ensure(eg.count(signature, low, high) == 1, "worker exit changed")
        site = eg.index(signature, low, high) + 8
        struct.pack_into("<I", eg, site, 0x94000000 | (((start-site)//4) & 0x3ffffff))
        eg[start:start+len(code)] = code
        if busy:
            loc = 0x403e6fcc - verify.BASE
            ensure(eg[loc:loc+4] == bytes.fromhex("fe0f1ff8"), "current page prologue")
            struct.pack_into("<I", eg, loc, 0x14000000 | (((start+4-loc)//4) & 0x3ffffff))
        images["eg"] = bytes(eg)

    def survey(self, qmp, stats, ticks):
        self.stats = stats
        if boot.collect(qmp).get("control", {}).get("result"):
            self.failed = "attach"
            return []
        if self.args.case == "Q3-headless":
            self.plan = self.plan[:11] + [proof.Step("exit", "left", proof.SETUP, 0, 0)]
            until = time.monotonic() + 65
            while not stats.shell and not stats.first_error and time.monotonic() < until:
                time.sleep(.2)
            trace = boot.collect(qmp)
            ensure(trace.get("sessions") and trace["sessions"][0]["stage"] == 6, "probe must have finished")
            offsets = json.loads((self.args.m1_build / "manifest.json").read_bytes())["port"]
            address = int(trace["port"]["port"], 16) + offsets["power_cache_offset"]
            before = menu.ptr(qmp.words(address, 2))
            time.sleep(4)
            after = menu.ptr(qmp.words(address, 2))
            print("post-exit power sequence", before, after, flush=True)
            ensure(before >= 2 and after >= before + 2, "resident power polling stopped")
            self.qmp = qmp
            return super().survey(qmp, stats, ticks)
        if self.args.case == "Q3-vnvm-busy-menu" or getattr(self.args, "seed_only", False):
            self.plan = []
            until = time.monotonic()+65
            while not stats.shell and not stats.first_error and time.monotonic() < until:
                time.sleep(.2)
            if self.args.case == "Q3-vnvm-busy-menu":
                print("Pool 0 at polls 1, 2 and features at poll 2",
                      qmp.words(boot.CTRL+0x79c, 3), flush=True)
                # Compare steady state at a similar age to the 24-step menu runs.
                pool = menu.ptr(qmp.words(0xa033664e0, 2))
                ensure(menu.ddr(pool), "Pool 0 handle")
                for i in range(8):
                    free = menu.ptr(qmp.words(pool+16, 2))
                    print("Pool 0 shell +", 5*i, free, flush=True)
                    if self.args.profile in ("m3-sd", "m4-furrykon", "m5a-furrykon"):
                        ensure(free >= 7864320, "M3 Pool 0 during busy menu")
                    time.sleep(5)
            return []
        if self.args.case == "Q3-format":
            print("format", qmp.words(boot.CTRL+0x780, 8), flush=True)
        self.qmp = qmp
        return super().survey(qmp, stats, ticks)

    def native_text(self, ident):
        # Native GUI owns two cached pointers. Check both while the VM is frozen.
        qmp = self.qmp
        qmp.call("stop")
        try:
            rows = menu.snapshot(qmp)["content"]
            row = next(int(r["address"], 16) for r in rows if r["id"] == ident)
            cache = menu.ptr(qmp.words(row+0x68, 2))
            ptr = menu.ptr(qmp.words(cache+0x28, 2))
            ensure(menu.ddr(ptr) and ptr == menu.ptr(qmp.words(cache+0x80, 2)), "native row cache")
            return struct.pack("<24I", *qmp.words(ptr, 24)).decode("utf-16le").split("\0")[0]
        finally:
            qmp.call("cont")

    def content_changed(self, frame, previous, state, step):
        # Generic ACTIONs need not change their labels. Use the module's
        # actual BSS and the queue counters, still requiring fresh scanout.
        if self.args.case in ("Q3-upstream-wlm", "Q3-large-wlm", "Q3-scene-interrupt") and step.name in ("ok", "center"):
            return (state.get("module") == [2, step.presses] and
                    all(state["ui"][k] == step.presses for k in ("actions", "delivered", "consumed")))
        return super().content_changed(frame, previous, state, step)

    def key(self, qmp, stats, value):
        if not self.cut:
            return super().key(qmp, stats, value)
        from scene_proof import InFlightKey
        frame, self.cut = self.cut, None
        return super().key(InFlightKey(qmp, self.scene_address, frame), stats, value)

    def present(self, item):
        if self.interrupt and item["name"].startswith("play"):
            self.cut = item["frame"]
        if self.reboot:
            self.reboot.capture(self, item)

    def frame_ready(self, frame, step):
        if self.reboot and step.page == proof.HELLO:
            if (frame["width"], frame["height"]) != (1280, 960) or not 72 <= frame["rows"] <= 77:
                return False
            if self.settings_top is None:
                self.settings_top = frame["top"]
                print("Settings top", self.settings_top, flush=True)
            return abs(frame["top"] - (self.settings_top + 77 * step.row)) <= 3
        if self.interrupt and step.name.startswith(("demo", "play")):
            label = self.native_text(0x7fa0)
            ensure(label.startswith("Pause" if step.name.startswith("play") else "Play"), "focus state")
            return abs(frame["top"] - 315) <= 2 and 72 <= frame["rows"] <= 77
        if self.args.profile in ("m2-full", "m3-sd", "m4-furrykon", "m5a-furrykon") and step.name in ("demo", "play", "pause", "demo_back"):
            label = self.native_text(0x7fa0)
            print(step.name, "native", repr(label), flush=True)
            ensure(label.startswith("Pause" if step.name == "play" else "Play"), "demo placeholder or stale row")
        if step.name in ("play", "pause", "demo_back") and self.args.profile in ("m3-sd", "m4-furrykon", "m5a-furrykon"):
            return ((frame["width"], frame["height"]) == (1280, 960) and
                    abs(frame["top"] - (315 + 77 * step.row)) <= 2 and 72 <= frame["rows"] <= 77)
        if step.page == proof.MAIN and self.args.profile in ("m3-sd", "m4-furrykon", "m5a-furrykon"):
            if (frame["width"], frame["height"]) != (1280, 960) or not 72 <= frame["rows"] <= 77:
                return False
            if not 150000 < frame["lit"] < 520000:
                return False
            if self.main_top is None:
                self.main_top = frame["top"]
                self.hud = self.native_text(HUD_ROW)
                print("native status", repr(self.hud), "first row", self.main_top, flush=True)
                ensure(self.hud == "Body 0% 0C", "dedicated power status")
                if self.args.case != "Q3-headless":
                    titles = [self.native_text(i) for i in (0x7f70, 0x7f71)]
                    print("plugin titles", titles, flush=True)
                    expected = (["Wl_hello_default_portable", "Wl_demo_default_portable"]
                                if self.args.case == "Q3-upstream-wlm" or self.interrupt else
                                ["Large" if self.args.case == "Q3-large-wlm" else "Hello",
                                 "M3_calib" if self.args.case == "Q3-scene-calib" else "Demo"])
                    ensure(titles == expected, "clean plugin titles")
            return abs(frame["top"] - (self.main_top + 78 * step.row)) <= 2
        if step.page == proof.MAIN:
            return ((frame["width"], frame["height"]) == (1280, 960) and
                    abs(frame["top"] - (237 + 78 * step.row)) <= 2 and
                    72 <= frame["rows"] <= 77 and 280000 < frame["lit"] < 380000)
        return super().frame_ready(frame, step)

    def matches(self, state, step):
        if self.reboot and step.page == proof.HELLO:
            if state.get("count") != 5 or state.get("rows") != [*range(0x7fa0, 0x7fa4), 0x7ff3]:
                return False
            state = dict(state, count=2)
        if self.args.profile in ("m2-full", "m3-sd", "m4-furrykon", "m5a-furrykon") and step.page == proof.SETUP:
            # Language becomes visible in addition to the Fenestra entry.
            if state.get("count") != 42 or state.get("rows", [])[:3] != [0x7ffe, 14140, 14771]:
                return False
            state = dict(state, count=41)
        if step.page == proof.MAIN:
            if self.args.profile in ("m3-sd", "m4-furrykon", "m5a-furrykon"):
                app_rows = [] if self.args.case == "Q3-headless" else [0x7f70, 0x7f71]
                ids = app_rows + [0x7ff1, HUD_ROW, 0x7ff3]
                if state.get("count") != len(ids) or state.get("rows") != ids:
                    return False
            elif state.get("count") != 3:
                return False
            state = dict(state, count=2)
        return proof.matches(state, step, True)

    def finish(self, result, stats, manifest):
        self.annotate(result, stats)
        print("MCU held/FXSW/native/dwell", len(stats.keys), len(stats.clocked),
              stats.key_frames, stats.dwell, "observer", self.args.observe, flush=True)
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


def verify_format(image, original):
    """Follow live entries after both operations. Deleted sectors can retain old bytes."""
    with image.open("rb") as disk:
        def read(cluster, length):
            ensure(2 <= cluster < 32578 and length <= card.SIZE, "bad exFAT extent")
            disk.seek(card.START*512 + m2_exfat.HEAP + (cluster-2)*m2_exfat.CLUSTER)
            data = disk.read(length)
            ensure(len(data) == length, "short exFAT extent")
            return data

        def visit(cluster, prefix):
            data = read(cluster, m2_exfat.CLUSTER)
            for off in range(0, len(data), 32):
                if not data[off]:
                    break
                if data[off] != 0x85:
                    continue
                r = data[off:off+96]
                ensure(len(r) == 96 and r[1] == 2 and r[32] == 0xc0 and r[64] == 0xc1
                       and 0 < r[35] <= 15, "unexpected exFAT entry")
                name = prefix + r[66:66+2*r[35]].decode("utf-16le")
                first, length = struct.unpack_from("<IQ", r, 52)
                # The native remount also creates NIKON001.DSC and NIKON/.
                if not prefix and name in ("NIKON001.DSC", "NIKON"):
                    continue
                if r[4] & 16:
                    ensure(name in folders and name not in found, "unexpected directory " + name)
                    found.add(name)
                    visit(first, name+"/")
                else:
                    ensure(name in kept and read(first, length) == kept.pop(name), "changed file " + name)
        kept = {k:v for k,v in original.items() if not k.startswith(("DCIM/", "MISC/"))}
        folders = {"DCIM", "MISC", "FENESTRA", "FENESTRA/PORTS", "FWEXT", "FURRYKON"}
        if "FENESTRA/DATA/M3_PROBE/CHECK.BIN" in kept:
            folders.update(("FENESTRA/DATA", "FENESTRA/DATA/M3_PROBE"))
        found = set()
        visit(4, "")
        ensure(not kept and found == folders, "missing protected files or media roots")
        print("PASS empty DCIM/MISC, all protected files byte-identical")


def vnvm_records(image, slot, *, probe=False, refused=False):
    """Inspect the actual exFAT directory chain and verify both FNVM payload CRCs."""
    with image.open("rb") as disk:
        def read(cluster, length):
            ensure(2 <= cluster < 32578, "bad exFAT cluster")
            disk.seek(card.START * 512 + m2_exfat.HEAP + (cluster-2) * m2_exfat.CLUSTER)
            return disk.read(length)

        def lookup(parent, name, *, optional=False):
            data = read(parent, m2_exfat.CLUSTER)
            for off in range(0, len(data)-95, 32):
                if data[off] != 0x85 or data[off+32] != 0xc0 or data[off+64] != 0xc1:
                    continue
                end = off + 66 + 2*data[off+35]
                if data[off+66:end].decode("utf-16le").upper() == name:
                    return struct.unpack_from("<IQ", data, off+52)
            if optional:
                return None
            raise ValueError("missing " + name)

        folder = 4
        if probe:
            for sub in ("FENESTRA", "DATA", "M3_PROBE"):
                folder, _ = lookup(folder, sub)
            cluster, length = lookup(folder, "CHECK.BIN")
            ensure(length == 4 and read(cluster, length) == b"M3RW", "private file readback")
            print("PASS A:/FENESTRA/DATA/m3_probe/CHECK.BIN = M3RW")
            return
        if refused and slot is None:
            folder, _ = lookup(folder, "FENESTRA")
            ensure(lookup(folder, "NVM", optional=True) is None, "unexpected NVM output after refusal")
            return
        for sub in ("FENESTRA", "NVM", "D6280B"):
            folder, _ = lookup(folder, sub)
        records = {}
        for ident, size in ((0x10, 99896), (0x57, 202736)):
            if refused:
                other = f"B_{ident:02X}.1"
                ensure(lookup(folder, other, optional=True) is None, "new generation despite refusal")
            name = f"B_{ident:02X}.{slot}"
            cluster, length = lookup(folder, name)
            ensure(length == size+72, name + " length")
            # Fresh empty fixture allocates both records contiguously.
            record = read(cluster, length)
            ensure(record[:4] == b"FNVM" and struct.unpack_from("<II", record, 56) == (ident, size)
                   and struct.unpack_from("<I", record, 64)[0] == zlib.crc32(record[:64]+record[72:]),
                   name + " contents")
            records[name] = record
        return records


def run(args, seed=None):
    formatting = args.case == "Q3-format"
    fault = args.case == "Q3-fault"
    m3 = args.profile == "m3-sd"
    reboot = getattr(args, "reboot", None)
    if args.case == menu_settings.CASE and not reboot:
        ensure(m3 and not args.plugins, "Settings requires the M3 root layout")
        with tempfile.TemporaryDirectory() as folder:
            card_run = menu_settings.Reboot(Path(folder))
            for card_run.phase in range(1, 4):
                run(argparse.Namespace(**vars(args), reboot=card_run))
        return
    headless = args.case == "Q3-headless"
    calib = args.case == "Q3-scene-calib"
    ensure(not calib or (m3 and not args.plugins), "calibration requires M3")
    large = args.case == "Q3-large-wlm"
    ensure(not large or (m3 and not args.plugins), "large package test needs M3")
    community = headless or args.case in ("Q3-upstream-wlm", "Q3-scene-interrupt")
    ensure(not community or (m3 and not args.plugins and args.golden_dir), "need m3-sd and --golden-dir")
    full = m3 or args.profile == "m2-full"
    busy = args.case == "Q3-vnvm-busy-menu"
    pair = args.case == "Q3-vnvm-two"
    ensure(not pair or m3, "two-module VNVM capacity case needs M3")
    three = args.case == "Q3-vnvm-three"
    ensure(not three or m3, "three-module VNVM capacity case needs M3")
    vnvm = busy or pair or three or args.case == "Q3-vnvm"
    # Keep both the refusal test and the unmodified three-module workload.
    # The latter now has sufficient headroom and must persist both blocks.
    single_seed = m3 and getattr(args, "seed_only", False)
    refused = m3 and vnvm and not single_seed and not pair and not three
    ensure(not formatting or (full and not args.plugins), "format case requires full root layout")
    ensure(not vnvm or (full and not args.plugins), "VNVM case requires full root layout")
    if busy:
        # A clean guest supplies valid, target-specific live data. Change
        # one payload byte for a distinguishable second-block replay probe.
        seed = run(argparse.Namespace(**{**vars(args), "case": "Q3-vnvm", "seed_only": True}))
        probe = bytearray(seed["B_57.0"])
        probe[-1] ^= 1
        struct.pack_into("<I", probe, 64, zlib.crc32(probe[:64]+probe[72:]))
        seed["B_57.0"] = bytes(probe)
    dynamic = full or args.profile == "m2-dynamic"
    ensure(not fault or (dynamic and not args.plugins), "fault case requires dynamic root layout")
    root = OUT / args.profile
    manifest = verify.profile(root / "manifest.json")
    ensure(manifest["m1_profile"] == args.profile, "wrong build")
    args.m1_build, args.m1_profile = root, args.profile
    if m3:
        args.m1_profile = "m2-full"
        ensure(manifest["sd_only"] and manifest["nor_units"] == [] and
               manifest["base_plugin_sha256"] == RC21, "wrong NOR baseline")
    args.mode = "no-card" if args.case == "Q1" else "full"
    args.seconds, args.settle = (135 if args.case.startswith("Q3") else 90), 12
    args.single = True
    args.observe = not getattr(args, "qemu", None)
    (OUT / "r136" / "r135").mkdir(parents=True, exist_ok=True)
    args.menu = args.ui_fixture = args.gui_shim = args.blank_nand = args.debug = False
    args.extra, args.hold_ms = 0, 240
    args.fk_digest = m2_sd.FK_SHA
    args.scratch = tempfile.gettempdir()

    def stage(root):
        files = {}
        modules = ["FENESTRA/m3_probe.wlm"] if community else [card.HELLO, "FENESTRA/demo.wlm", m2_sd.FK]
        if single_seed:
            modules = [card.HELLO]
        elif calib:
            modules = [card.HELLO, "FENESTRA/m3_calib.wlm"]
        elif reboot or pair or large:
            modules = [card.HELLO, "FENESTRA/demo.wlm"]
        for name in (card.FRAG, card.RECIPE, card.BOOT, card.PORT, *modules):
            key = "qemu/" + Path(name).name if m3 and name in modules else name
            data = (root / key).read_bytes()
            ensure(sha(data) == manifest["files"][key]["sha256"], key)
            files[name] = data
        if m3:
            ensure(sha(files[card.FRAG]) == RC21_FRAGMENT and sha(files[card.RECIPE]) == RC21_RECIPE,
                   "RC2.1 drift")
        if calib or reboot:
            return files
        if large:
            # Pad a local portable v2 fixture, keeping the executable
            # segments and entrypoint intact. Recompute size and body hash.
            package = bytearray(files.pop(card.HELLO)).ljust(80 * 1024, b"\0")
            demo = files.pop("FENESTRA/demo.wlm")
            struct.pack_into("<I", package, 88, len(package))
            package[56:88] = bytes.fromhex(sha(package[128:]))
            files["FENESTRA/tiny.wlm"] = bytes(127)
            # Keep the old malformed package. It is below the current 1 MiB
            # limit, so it must be read and rejected by the inspector.
            files["FENESTRA/oversize.wlm"] = bytes(256 * 1024 + 1)
            files["FENESTRA/toobig.wlm"] = bytes(1024 * 1024 + 1)
            files["FENESTRA/large.wlm"] = bytes(package)
            files["FENESTRA/demo.wlm"] = demo
            print("large.wlm", len(package), sha(package), flush=True)
            return files
        if community:
            if headless:
                return files
            probe = files.pop(modules[0])
            for name, digest in M3_GOLDEN.items():
                data = (args.golden_dir / name).read_bytes()
                ensure(sha(data) == digest and struct.unpack_from("<Q", data, 108)[0] == 0x370000, name)
                files["FENESTRA/" + name] = data
                print("verified", name, digest, len(data), flush=True)
            files[modules[0]] = probe
            return files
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
        if formatting:
            files["DCIM/100NCZ52/DSC_0001.JPG"] = b"test photo"
            files["MISC/TEST.DAT"] = b"test data"
            files["FURRYKON/KEEP.BIN"] = b"keep"
            files["SAPPLED.BIN"] = b"keep"
        if vnvm:
            if refused:
                # A real v3 session with a 256 KiB native stack keeps the
                # historical low-memory control below the admission line.
                # Do not alter the image, its digest, or any device limit.
                # Keep Hello byte-identical for its digest-bound counter label
                # and the original scanout-change check on OK and CENTER.
                target = "FENESTRA/demo.wlm"
                pressure = bytearray(files[target])
                ensure(struct.unpack_from("<I", pressure, 8)[0] in (2, 3), "pressure header")
                struct.pack_into("<I", pressure, 8, 3)
                struct.pack_into("<II", pressure, 120, 256*1024, 64*1024)
                files[target] = bytes(pressure)
                print("VNVM pressure Demo v3 256/64 KiB", sha(pressure), flush=True)
            files["FENESTRA/VNVM.ON"] = b"1"
            if busy:
                files.update({"FENESTRA/NVM/D6280B/"+k:v for k,v in seed.items()})
        if args.case == "Q2":
            files["SAFE.FLG"] = b"1"
        return files

    def readback(qmp, state):
        state["hook"] = any(qmp.words(boot.CTRL+0x6b0, 2))
        if full:
            state["full_ctrl"] = qmp.words(boot.CTRL+0x6a0, 14)
            if busy:
                before, after, features = qmp.words(boot.CTRL+0x79c, 3)
                if refused:
                    # The native OS can also allocate between the two polls.
                    ensure(features == 1 and min(before, after) >= 7864320 and
                           before < 7864320 + 225000 + M3_VNVM_RESERVE and before - after < 202808,
                           "VNVM must stay off on first retry with insufficient headroom")
                else:
                    ensure(features == 3 and before > after >= 8000000,
                           "VNVM must be active with 8 MB free on first menu retry")
            if busy or getattr(args, "seed_only", False):
                state["scalars"] = qmp.words(boot.CTRL+0x700, 18)
            if vnvm:
                state["brightness"] = qmp.words(boot.CTRL+0x780, 6)
            if vnvm or formatting:
                state["writer_rc"] = qmp.words(boot.CTRL+0x780, 8) if formatting else qmp.words(boot.CTRL+0x6d4, 1)
            state["cards"] = [qmp.words(0xa035b14e0 + i*104, 20) for i in range(2)]
            if state.get("port"):
                port = int(state["port"]["port"], 16)
                offsets = manifest["port"]["full_offsets"]
                state["full"] = qmp.words(port+offsets["z5_full_diag"], 15)
                count = qmp.words(0xa02bb3180, 1)
                if count and 0 < count[0] <= 4096:
                    for i in range(0, count[0], 10):
                        block = qmp.words(0xa0294e0c8+i*40, min(count[0]-i, 10)*10)
                        for j in range(0, len(block)-9, 10):
                            if block[j] == 0x02001b00:
                                ptr = block[j+4] + (block[j+5] << 32)
                                if 0xa00000000 <= ptr < 0xa40000000:
                                    state["whitelist"] = qmp.words(ptr, min(36, block[j+2]))
                                break
                        if "whitelist" in state:
                            break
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
        if community:
            state["probe_requests"] = [words[j:j+4] for j in range(30, 126, 4)]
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
        original = {}
        def make_card(work, volumes, mode):
            original.update(volumes)
            if reboot:
                return reboot.mount(volumes)
            sd, extents = m2_exfat.make(work, volumes, "full")
            if vnvm or formatting or community:
                # Preserve the disposable image through QEMU shutdown for readback.
                (args.out / "written.img").hardlink_to(sd)
            return sd, extents

        d = boot.run(args, display=display, stats_class=native_menu.Trace if display else boot.Stats,
                     make_card=make_card)
        print(json.dumps({k: d.get(k) for k in ("writer_rc", "brightness", "scalars", "full", "full_ctrl", "cards", "whitelist", "sectors",
              "control", "port", "sessions", "events", "m1_state",
              "power_polls", "power_snapshot", "cpu_exceptions", "first_rtos_fault", "coverage", "qemu",
              "wall_seconds", "linux_banner", "shell_banner", "li_units", "data_readback", "stops",
              "monitor_errors", "hook", "metrics", "pools", "rejected", "fk", "probe_requests", "ui", "pool_free", "heap_free", "hud")}))
        ensure(d["completed"] and d["drained"] and not d["code"] and not d["monitor_errors"] and
               not d["first_rtos_fault"] and not d["stops"] and d["data_readback"] and
               d["li_units"] == 13369 and d["shell_banner"] and
               all(cpu.get("IRQ") and set(cpu) <= {"IRQ", "SVC"} for cpu in d["cpu_exceptions"][:3]),
               "guest fault or incomplete run")
        if not display:
            ensure(not d["hook"] and not d.get("sessions") and not d.get("port"), "unexpected attach")
            if args.case == "Q2":
                ensure(d["control"]["gate"] == 4 and d["m1_state"][2] == 1 and
                       d["coverage"][card.BOOT][0] == d["coverage"][card.PORT][0] == 0, "missing SAFE indication")
            else:
                ensure(not d.get("control") and not d["slot1"] and not d["sectors"], "card present")
            return
        print("menu steps", len(d["menu"]), flush=True)
        ensure(not display.failed and len(d["menu"]) == len(display.plan), "incomplete navigation")
        if args.case == "Q3-applv":
            samples = display.applv
            dest = OUT / "r136" / "applv.json"
            dest.write_text(json.dumps(samples, indent=2) + "\n")
            ensure(all((s["view"], s["id"], s["state"]) == (proof.APPLV, 3, 1)
                       for s in samples if s["step"] in ("preview", "return")), "APPLV identity")
            ensure(len({s["seq"] for s in samples}) >= 4 and not any(any(s["root"]) for s in samples), "new root requires review")
            ensure(d["menu"][0]["frame"]["rgb"] == d["menu"][-1]["frame"]["rgb"], "preview restoration")
            print("APPLV zero root, declined marker", len(samples), "samples")
            return
        if display.interrupt:
            from scene_proof import verify_interrupt
            verify_interrupt(args, display, d)
        elif m3 and display.plan and not headless and not reboot:
            from scene_proof import verify_pixels
            verify_pixels(args, display, d["menu"])
        if m3 and not (busy or single_seed):
            ensure(d["power_snapshot"][2:4] == [1, 0], "expected body battery mode and no AC")
            ensure(display.hud == d["hud"] == "Body 0% 0C", "native HUD vs diagnostic")
        if headless:
            ensure(d["ui"][8] and not d["ui"][14] and len(d["menu"]) == 12, "headless menu")
            ensure(len(d["sessions"]) == 1 and d["power_polls"] > 1 and d["full"][6] == 4 and
                   not d["port"]["fault"] and not any(d["rejected"]), "headless admission")
            probe = d["sessions"][0]
            ensure(probe["stage"] == 6 and probe["returns"] == probe["entries"] == probe["exits"] == 37
                   and not any(probe[k] for k in ("status", "faults", "context_errors", "ui_count", "result"))
                   and not probe["spsr"] & 15, "headless slot zero")
            ensure(d["pools"][1] == d["pools"][3] == d["heap_free"] and
                   min(d["pool_free"], d["pools"][2]) >= 7864320, "headless memory")
            vnvm_records(args.out / "written.img", None, probe=True)
            return
        expected = 1 if single_seed else 3 if pair or large or calib or reboot else 7
        ensure(d["port"]["seen"] == expected and d["port"]["prepared"] == (3 if fault else expected) and
               d["control"]["gate"] == 42 and d["hook"] == (full or not dynamic), "attach")
        if full:
            ctrl, diag = d["full_ctrl"], d["full"]
            ensure(ctrl[2] == 0 and ctrl[6] == 1 and any(ctrl[8:10]), "full publication")
            ensure(diag[:8] == [3 if (vnvm and not refused) or (reboot and reboot.phase == 2) else 1, 0, 1, 1, 1, 1, 4 if m3 else 3, 6] and diag[8], "full services")
            if formatting:
                ensure(d["writer_rc"] == [0, 0x04320080, 42, 1]*2 and diag[12:] == [2, 0, 9]
                       and ctrl[3] == ctrl[10], "two format returns, generation and hook retention")
                verify_format(args.out / "written.img", original)
            ensure(d.get("whitelist") == list(range(36)), "language whitelist")
        if dynamic:
            pools = d["pools"]
            ensure(pools[1] == pools[3] == d["heap_free"] and pools[1] > 0, "Heap delta")
            total = sum(len(v)+1 for k, v in original.items() if k.endswith(".wlm"))
            if large:
                total = len(original["FENESTRA/large.wlm"]) + len(original["FENESTRA/demo.wlm"]) + 2
            ensure(pools[5] == (total if reboot or calib or large or community or single_seed or pair else 13094 if fault else 20710)
                   and not pools[6], "package allocation")
            floor = 7864320 if m3 else 7340032 if vnvm else 8126464
            ensure(min(pools[2], d["pool_free"]) >= floor, "General floor")
            if reboot:
                reboot.verify(d)
                return
            if full and not vnvm and not m3:
                ensure(min(pools[7], d["pool_free"]) >= 8400000, "default headroom")
            if refused:
                ensure(not diag[10] and not any(d["writer_rc"]) and d["pools"][7] < floor + M3_VNVM_RESERVE + busy*225000,
                       "insufficient headroom must leave VNVM off without writes")
                records = vnvm_records(args.out / "written.img", 0 if busy else None, refused=True)
                print("PASS VNVM refused with", expected.bit_count(), "modules, Safe Format retained")
                if busy:
                    ensure(records == seed and d["scalars"][:12] == [0x3246324d] + diag[:6] + diag[10:],
                           "seed changed or inconsistent M2F2 mirror")
                    ensure(d["ui"][1:3] == [4, 5] and d["ui"][27] & 32 and d["ui"][30] == 663
                           and not d["ui"][6] and d["brightness"][4] == 101, "Setup must exhaust FX_BUSY retries")
                    return
            elif vnvm:
                ensure(d["writer_rc"] == [257] and not diag[1] and diag[10] >= 2,
                       "shutdown block persistence")
                records = vnvm_records(args.out / "written.img", int(busy))
                print("FENESTRA/NVM/D6280B", {k:len(v) for k,v in records.items()}, d["brightness"])
                ensure(records[f"B_10.{int(busy)}"][72+0xb5f0] == 6, "saved Monitor brightness")
                if busy or getattr(args, "seed_only", False):
                    ensure(d["scalars"][:12] == [0x3246324d] + diag[:6] + diag[10:],
                           "M2F2 scalar mirror")
                if busy:
                    # Native startup can consume more after poll 2. Require enough
                    # final tail for all eight other blocks plus allocator overhead.
                    remaining = 835120 - 99896 - 202736 + 8*128
                    ensure(d["pool_free"] >= floor + remaining, "insufficient VNVM expansion room")
                    ensure(d["ui"][1:3] == [4, 5] and d["ui"][27] & 32 and d["ui"][30] == 663
                           and not d["ui"][6], "Setup must exhaust FX_BUSY retries")
                    ensure(d["brightness"] == [6, 0, 6, 6, 101, seed["B_57.0"][-1]] and
                           records["B_57.1"][-1] == seed["B_57.0"][-1], "both live block replays")
                    for key, record in seed.items():
                        ensure(struct.unpack_from("<Q", records[key[:-1]+"1"], 48)[0] >
                               struct.unpack_from("<Q", record, 48)[0], "generation advance")
                    return
                ensure(d["brightness"][:4] == [5, 1, 6, 6], "Setup brightness setter/getter")
                if getattr(args, "seed_only", False):
                    return records
        ensure(d["metrics"][4] and d["metrics"][5] and d["metrics"][6:8] == ([3, 3] if display.interrupt else [1, 2]), "demo frames")
        ensure((7340031 if vnvm else 7864320) < d["pool_free"] <= 0xb00000, "Pool 0 tail")
        title = "Wl_hello_default_portable" if community else "Hello"
        if not m3:
            ensure(d["hud"] == (title+" 0% 0C" if dynamic else "Hello | Body 0% 0C"), "power HUD")
        ensure(d["ui"][4] == 256 and 0 < d["ui"][6] < 250000 and d["ui"][19] == 2 and
               d["power_polls"] > 1 and d["menu"][13]["module"] == [2, 2], "menu")
        for session in d["sessions"]:
            ensure(not session["status"] and session["stage"] == 6 and
                   not session["spsr"] & 15 and not session["faults"], "EL0")
        if args.plugins:
            ensure(d["coverage"]["FENESTRA/PLUGINS/fk754.wlm"] == [16, 16] and
                   d["coverage"]["FENESTRA/corrupt.wlm"] == [5, 5], "nested scan")
        if large:
            ensure(d["rejected"][0] == 3 and d["rejected"][2:] == [9, 0] and
                   d["coverage"]["FENESTRA/tiny.wlm"] == [0, 1] and
                   d["coverage"]["FENESTRA/oversize.wlm"] == [513, 513] and
                   d["coverage"]["FENESTRA/toobig.wlm"] == [0, 2049] and
                   d["port"]["hello"]["size"] == 81920 and d["coverage"]["FENESTRA/large.wlm"] == [160, 160]
                   and d["metrics"][3] == 2 and d["menu"][13]["module"] == [2, 2], "large admission")
            return
        if pair or calib:
            ensure(len(d["sessions"]) == 2 and not any(d["fk"]), "two-module capacity")
            return
        fk = d["fk"]
        if community:
            ensure(len(d["sessions"]) == 2 and not any(d["rejected"]) and not d["port"]["fault"]
                   and all(d["port"][k]["caps"] == 0x370000 for k in ("hello", "furrykon")), "admission")
            for k, v in original.items():
                if k.endswith(".wlm"):
                    n = (len(v)+511)//512
                    ensure(d["coverage"][k] == [n, n], "package coverage " + k)
            ensure(fk[:3] == [6, 0, 37] and fk[8:10] == [0, 2] and not fk[14] and not fk[16]
                   and fk[18:20] == [37, 37] and fk[5:8] == [24, 2, 0] and not fk[20] & 15, "headless EL0 probe")
            ensure([r[3] for r in d["probe_requests"]] ==
                   [0,3,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,9,0,0,0,0,6,0], "service replies")
            ensure(d["metrics"][4] > 1 and min(pools[7], pools[2], d["pool_free"]) >= 7864320,
                   "frames or Pool 0")
            vnvm_records(args.out / "written.img", None, probe=True)
            return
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
    cli.add_argument("--qemu", type=Path, help="Use this emulator without a TCG observer")
    cli.add_argument("--profile", choices=("m2-base", "m2-dynamic", "m2-full", "m3-sd"), default="m2-base")
    cli.add_argument("--golden-dir", type=Path)
    cli.add_argument("--case", choices=(menu_settings.CASE, "Q3-scene-interrupt", "Q3-applv", "Q3-scene-calib", "Q3-large-wlm", "Q3-vnvm-two", "Q3-headless", "Q3-upstream-wlm", "Q1", "Q2", "Q3", "Q3-fault", "Q3-format", "Q3-vnvm", "Q3-vnvm-three", "Q3-vnvm-busy-menu"), required=True)
    cli.add_argument("--plugins", action="store_true", help="nested fk754 plus damaged root module")
    options = cli.parse_args()
    run(options)
    print("PASS", options.case)
