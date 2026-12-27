# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Real LI + isolated P0. Q3-vnvm adds an in-memory, guest-only test producer."""
import argparse
import json
from pathlib import Path
import tempfile
import time
import menu
import struct
import subprocess
import zlib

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

    def stage(self, images, manifest):
        super().stage(images, manifest)
        busy = self.args.case == "Q3-vnvm-busy-menu"
        if not busy and self.args.case not in ("Q3-format", "Q3-vnvm"):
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
        if boot.collect(qmp).get("control", {}).get("result"):
            self.failed = "attach"
            return []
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
                    print("Pool 0 shell +", 5*i, menu.ptr(qmp.words(pool+16, 2)), flush=True)
                    time.sleep(5)
            return []
        if self.args.case == "Q3-format":
            print("format", qmp.words(boot.CTRL+0x780, 8), flush=True)
        self.qmp = qmp
        return super().survey(qmp, stats, ticks)

    def demo_text(self):
        # Native GUI owns two cached pointers. Check both while the VM is frozen.
        qmp = self.qmp
        qmp.call("stop")
        try:
            rows = menu.snapshot(qmp)["content"]
            row = next(int(r["address"], 16) for r in rows if r["id"] == 0x7fa0)
            cache = menu.ptr(qmp.words(row+0x68, 2))
            ptr = menu.ptr(qmp.words(cache+0x28, 2))
            ensure(menu.ddr(ptr) and ptr == menu.ptr(qmp.words(cache+0x80, 2)), "native row cache")
            return struct.pack("<12I", *qmp.words(ptr, 12)).decode("utf-16le").split("\0")[0]
        finally:
            qmp.call("cont")

    def frame_ready(self, frame, step):
        if self.args.profile == "m2-full" and step.name in ("demo", "play", "pause", "demo_back"):
            label = self.demo_text()
            print(step.name, "native", repr(label), flush=True)
            ensure(label.startswith("Pause" if step.name == "play" else "Play"), "demo placeholder or stale row")
        if step.page == proof.MAIN:
            return ((frame["width"], frame["height"]) == (1280, 960) and
                    abs(frame["top"] - (237 + 78 * step.row)) <= 2 and
                    72 <= frame["rows"] <= 77 and 280000 < frame["lit"] < 380000)
        return super().frame_ready(frame, step)

    def matches(self, state, step):
        if self.args.profile == "m2-full" and step.page == proof.SETUP:
            # Language becomes visible in addition to the Fenestra entry.
            if state.get("count") != 42 or state.get("rows", [])[:3] != [0x7ffe, 14140, 14771]:
                return False
            state = dict(state, count=41)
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
        found = set()
        visit(4, "")
        ensure(not kept and found == folders, "missing protected files or media roots")
        print("PASS empty DCIM/MISC, all protected files byte-identical")


def vnvm_records(image, slot):
    """Inspect the actual exFAT directory chain and verify both FNVM payload CRCs."""
    with image.open("rb") as disk:
        def read(cluster, length):
            ensure(2 <= cluster < 32578, "bad exFAT cluster")
            disk.seek(card.START * 512 + m2_exfat.HEAP + (cluster-2) * m2_exfat.CLUSTER)
            return disk.read(length)

        def lookup(parent, name):
            data = read(parent, m2_exfat.CLUSTER)
            for off in range(0, len(data)-95, 32):
                if data[off] != 0x85 or data[off+32] != 0xc0 or data[off+64] != 0xc1:
                    continue
                end = off + 66 + 2*data[off+35]
                if data[off+66:end].decode("utf-16le").upper() == name:
                    return struct.unpack_from("<IQ", data, off+52)
            raise ValueError("missing " + name)

        folder = 4
        for sub in ("FENESTRA", "NVM", "D6280B"):
            folder, _ = lookup(folder, sub)
        records = {}
        for ident, size in ((0x10, 99896), (0x57, 202736)):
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
    full = args.profile == "m2-full"
    busy = args.case == "Q3-vnvm-busy-menu"
    vnvm = busy or args.case == "Q3-vnvm"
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
        if formatting:
            files["DCIM/100NCZ52/DSC_0001.JPG"] = b"test photo"
            files["MISC/TEST.DAT"] = b"test data"
            files["FURRYKON/KEEP.BIN"] = b"keep"
            files["SAPPLED.BIN"] = b"keep"
        if vnvm:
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
            sd, extents = m2_exfat.make(work, volumes, "full")
            if vnvm or formatting:
                # Preserve the disposable image through QEMU shutdown for readback.
                (args.out / "written.img").hardlink_to(sd)
            return sd, extents

        d = boot.run(args, display=display, stats_class=native_menu.Trace if display else boot.Stats,
                     make_card=make_card)
        print(json.dumps({k: d.get(k) for k in ("writer_rc", "brightness", "scalars", "full", "full_ctrl", "cards", "whitelist", "sectors",
              "control", "port", "sessions", "events", "m1_state",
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
                       d["coverage"][card.BOOT][0] == d["coverage"][card.PORT][0] == 0, "missing SAFE indication")
            else:
                ensure(not d.get("control") and not d["slot1"] and not d["sectors"], "card present")
            return
        print("menu steps", len(d["menu"]), flush=True)
        ensure(not display.failed and len(d["menu"]) == len(display.plan), "incomplete navigation")
        ensure(d["port"]["seen"] == 7 and d["port"]["prepared"] == (3 if fault else 7) and
               d["control"]["gate"] == 42 and d["hook"] == (full or not dynamic), "attach")
        if full:
            ctrl, diag = d["full_ctrl"], d["full"]
            ensure(ctrl[2] == 0 and ctrl[6] == 1 and any(ctrl[8:10]), "full publication")
            ensure(diag[:8] == [3 if vnvm else 1, 0, 1, 1, 1, 1, 3, 6] and diag[8], "full services")
            if formatting:
                ensure(d["writer_rc"] == [0, 0x04320080, 42, 1]*2 and diag[12:] == [2, 0, 9]
                       and ctrl[3] == ctrl[10], "two format returns, generation and hook retention")
                verify_format(args.out / "written.img", original)
            ensure(d.get("whitelist") == list(range(36)), "language whitelist")
        if dynamic:
            pools = d["pools"]
            ensure(pools[1] == pools[3] == d["heap_free"] and pools[1] > 0, "Heap delta")
            ensure(pools[5] == (13094 if fault else 20710) and not pools[6], "package allocation")
            floor = 7340032 if vnvm else 8126464
            ensure(min(pools[2], d["pool_free"]) >= floor, "General floor")
            if full and not vnvm:
                ensure(min(pools[7], d["pool_free"]) >= 8400000, "default headroom")
            if vnvm:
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
        ensure(d["metrics"][4] and d["metrics"][5] and d["metrics"][6:8] == [1, 2], "demo frames")
        ensure((7340031 if vnvm else 7864320) < d["pool_free"] <= 0xb00000, "Pool 0 tail")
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
    cli.add_argument("--profile", choices=("m2-base", "m2-dynamic", "m2-full"), default="m2-base")
    cli.add_argument("--case", choices=("Q1", "Q2", "Q3", "Q3-fault", "Q3-format", "Q3-vnvm", "Q3-vnvm-busy-menu"), required=True)
    cli.add_argument("--plugins", action="store_true", help="nested fk754 plus damaged root module")
    options = cli.parse_args()
    run(options)
    print("PASS", options.case)
