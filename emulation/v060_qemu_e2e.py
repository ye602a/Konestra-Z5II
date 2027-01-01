#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Real P0+LI z5ii-qemu Cold-Boot E2E & 960x640 LCD Screenshot Suite for Konestra-Z5II v0.7.0 BH-02e.

Runs ten P0+LI QEMU boots (including the 3-boot AF sequence):
  1. v060-release `ui-help-eject`:
     - Chinese UI + 120-glyph U47 Slot 1 font pack + 32-slot EMULORA/*.2A + ZSP2 & ZSB1 cards
     - Navigates Home -> AF -> Emulora -> Viewfinder -> Controls via real MCU keys
     - Toggles real native W_PILL switches (writes UX.CFG v2 32B & V060.CFG 20B)
     - Fires genuine Nikon 0x02DC '?' event -> opens real Nikon Page 7 [?] Help Popup
     - Captures crisp 960x640 LCD PNGs into build/qemu_shots_rc3_final/
     - Fires Hot Card Eject (SysC 27) WHILE Page 7 is open -> proves v050_dormant() SLOT(7) guard
     - Closes Page 7 -> exits to LiveView root 1590 -> proves complete rollback & 0 slots left
  2/7. v060-release `af-zsb1-deferred`:
     - Cold boot S01 (V4.1_B ZSP2) -> apply early switch -> cold S02 (S05_C ZSB1) -> steady-state online S01
       saving AF.CFG -> Hot Card Eject exact Stock ROM CRC 0xA00B1350 restore
  3. v060-release `af-deferred-reboot`:
     - Cold reboot on the SAME exFAT SD image saved by online swap -> verifies S01 (V4.1_B) auto-active
  4. v060-dev `dev-cold`:
     - Cold boot v060-dev -> verifies 8 Home rows (with Dev & Diagnostics), Pool 0 >= 7.50 MiB,
       U47 mounted, 0 faults, captures dev Home screenshot.
  5. Original Morning positions and no Q-table hijack.
  6. Nine native photo grid rows, preview, selection and SD persistence.
  8. Real temporary allocation before first AF admission. Verify DRAM and unchanged SD.
  --only r3 --subject-dir <sd_pack_dev> runs the Dev swap/eject and diagnostics cases.
  Also repeat Dev and native Picture Control without the optional HIF.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "emulation"))
sys.path.insert(0, str(ROOT / "host"))

import boot
import card
import m2_base
import m2_exfat
import m5a
import menu
import menu_replay as stock
import native_menu
import v050 as fw
import zsp
from build import ensure, sha
from PIL import Image
from pack_emulora_2a import STOCKS

FLOOR = 7864320
SHOT_DIR = ROOT / "build" / "qemu_shots_rc3_final"

V60_CTRL_SLOTS = (0x7A0, 0x7A8, 0x7B0, 0x7B8, 0x7E0, 0x7E8)


def pool(q) -> int:
    handle = menu.ptr(q.words(0xA033664E0, 2))
    ensure(menu.ddr(handle), "invalid Pool 0 handle")
    value = menu.ptr(q.words(handle + 16, 2))
    ensure(menu.ptr(q.words(0xA033664E0, 2)) == handle and 0 < value <= 0xB00000, "unstable pool")
    return value


def save_960x640(scanout_bin: Path, live_path: Path, out_png: Path, raw_dir: Path, tag: str, *, bottom=False) -> dict:
    """Capture a stable frozen QEMU scanout frame and save crisp 960x640 LCD crop."""
    raw_png = raw_dir / f"{tag}_raw.png"
    deadline = time.monotonic() + 18.0
    frame = None
    prev_sha = None
    while time.monotonic() < deadline:
        if raw_png.exists():
            raw_png.unlink()
        f = native_menu.frozen_frame(scanout_bin, live_path, raw_png)
        if f and f["lit"] > 120000:
            if prev_sha == f["sha256"]:
                frame = f
                break
            prev_sha = f["sha256"]
        time.sleep(0.25)
    ensure(frame is not None, f"failed to capture stable scanout for {tag}")
    SHOT_DIR.mkdir(parents=True, exist_ok=True)
    with Image.open(raw_png) as im:
        im = im.convert("RGB")
        # Z5II scanout is 1280x960 with the native 960x640 LCD menu centered at (160,160)-(1120,800)
        if im.size == (1280, 960):
            # The native PC strip hugs the bottom of the EVF canvas.
            top = 320 if bottom else 160
            lcd = im.crop((160, top, 1120, top + 640))
        else:
            lcd = im.resize((960, 640), Image.Resampling.LANCZOS)
        lcd.save(out_png, format="PNG", optimize=True)
    print(f"  [SHOT] {out_png.name} (960x640, raw_lit={frame['lit']}, sha={frame['sha256'][:12]})", flush=True)
    return frame


def verify_lv_hud_pixels(scanout_bin: Path, live_path: Path, raw_dir: Path, out_full: Path, out_zoom: Path) -> dict:
    """Capture live 1280x960 LiveView scanout frame and assert visible HUD pixels."""
    raw_png = raw_dir / "lv_hud_raw.png"
    deadline = time.monotonic() + 10.0
    frame = None
    last_frame = None
    prev_sha = None
    while time.monotonic() < deadline:
        if raw_png.exists():
            raw_png.unlink()
        f = native_menu.frozen_frame(scanout_bin, live_path, raw_png)
        if f and raw_png.exists():
            last_frame = f
            if prev_sha == f["sha256"]:
                frame = f
                break
            prev_sha = f["sha256"]
        time.sleep(0.25)
    if frame is None and last_frame is not None and raw_png.exists():
        frame = last_frame
    ensure(frame is not None and raw_png.exists(), "failed to capture LiveView HUD scanout frame")
    SHOT_DIR.mkdir(parents=True, exist_ok=True)
    with Image.open(raw_png) as im:
        rgb = im.convert("RGB")
        w, h = rgb.size
        ensure((w, h) == (1280, 960), f"unexpected LiveView scanout size: {(w, h)}")
        rgb.save(out_full, format="PNG", optimize=True)
        crop = rgb.crop((0, 220, 260, 332))
        crop.resize((crop.width * 4, crop.height * 4), Image.Resampling.NEAREST).save(
            out_zoom, format="PNG", optimize=True
        )
        px = rgb.load()

        def rect_stats(x0: int, y0: int, rw: int, rh: int) -> dict:
            dark = 0
            bright = 0
            neutral_bright = 0
            r_sum = g_sum = b_sum = 0
            for y in range(y0 + 2, y0 + rh - 2):
                for x in range(x0 + 2, x0 + rw - 2):
                    r, g, b = px[x, y]
                    lum = (77 * r + 150 * g + 29 * b) >> 8
                    peak = max(r, g, b)
                    chroma = peak - min(r, g, b)
                    if peak <= 70:
                        dark += 1
                    if peak >= 100:
                        bright += 1
                        r_sum += r
                        g_sum += g
                        b_sum += b
                        if lum >= 100 and chroma <= 35:
                            neutral_bright += 1
            avg_rgb = (
                [round(r_sum / bright, 1), round(g_sum / bright, 1), round(b_sum / bright, 1)]
                if bright
                else [0.0, 0.0, 0.0]
            )
            return dict(x0=x0, y0=y0, w=rw, h=rh, dark=dark, bright=bright,
                        neutral_bright=neutral_bright, fg_avg_rgb=avg_rgb)

        # Battery % HUD tries left-gutter dx in (0, 80, 160) at (8+dx, 240, 68, 28)
        batt_slots = [rect_stats(8 + dx, 240, 68, 28) for dx in (0, 80, 160)]
        batt = max(batt_slots, key=lambda s: (s["bright"] >= 30 and s["dark"] >= 400, s["bright"]))
        # Focal Length HUD is fixed at (8, 274, 96, 38)
        focal = rect_stats(8, 274, 96, 38)

    metrics = dict(
        size=[w, h],
        sha256=frame["sha256"],
        lit=frame["lit"],
        batt=batt,
        batt_slots=batt_slots,
        focal=focal,
    )
    print(
        f"  [LV-HUD-PIXELS] batt@{batt['x0']} dark={batt['dark']} fg={batt['bright']} "
        f"rgb={batt['fg_avg_rgb']} | focal dark={focal['dark']} fg={focal['bright']} "
        f"neutral={focal['neutral_bright']} rgb={focal['fg_avg_rgb']}",
        flush=True,
    )
    ensure(batt["dark"] >= 400 and batt["bright"] >= 30, f"Battery HUD pixels missing on LiveView scanout: {batt}")
    br, bg, bb = batt["fg_avg_rgb"]
    batt_color_ok = (
        (max(br, bg, bb) - min(br, bg, bb) <= 35)          # neutral white (>=21%)
        or (br >= bg + 80 and br >= bb + 80)               # low-battery red (<=10%)
        or (br >= bb + 50 and bg >= bb + 30)               # warning amber (11..20%)
        or (bb >= br + 25 and bg >= br + 20)               # external power cyan
    )
    ensure(batt_color_ok, f"Battery HUD chroma looks corrupted (Y0Y1UV byte swap?): {batt}")
    ensure(focal["dark"] >= 800 and focal["neutral_bright"] >= 40, f"Focal HUD neutral pixels missing (or chroma swapped): {focal}")
    return metrics


def read_exfat_fenestra_files(disk_path: Path) -> dict[str, bytes]:
    found: dict[str, bytes] = {}
    with disk_path.open("rb") as f:
        f.seek(card.START * 512 + m2_exfat.HEAP + 3 * m2_exfat.CLUSTER)
        directory = f.read(m2_exfat.CLUSTER)
        for pos in range(0, len(directory), 32):
            if not directory[pos]:
                break
            if directory[pos] != 0x85:
                continue
            entry = directory[pos : pos + 96]
            nlen = entry[35]
            name = entry[66 : 66 + 2 * nlen].decode("utf-16le", "replace")
            cluster, size = struct.unpack_from("<IQ", entry, 52)
            if cluster >= 2 and 0 < size <= 65536:
                f.seek(card.START * 512 + m2_exfat.HEAP + (cluster - 2) * m2_exfat.CLUSTER)
                found[name] = f.read(size)
    return found


class V060Trial(zsp.Trial):
    def __init__(self, args, manifest, files, mode: int, shot_prefix: str):
        super().__init__(args, manifest, files)
        self.v60_mode = mode
        self.shot_prefix = shot_prefix
        if shot_prefix=="film-shortcut":
            self.landscape=True
        self.no_hif = "FENESTRA/FONT_V060.HIF" not in files
        self.initial_rx = 0
        self.stocks = {name:files["FENESTRA/EMULORA/"+name] for _, name in STOCKS}
        self.summary: dict = {"guest_inputs": {k: sha(b) for k,b in files.items()
                                             if k in (card.FRAG,card.RECIPE,card.BOOT,card.PORT)
                                             or k.endswith((".HIF",".2A",".ZSP",".RNK",".CRC","AF.CFG"))}}
        print("  [SD-PORT]",self.summary["guest_inputs"][card.PORT],flush=True)

    def stage(self, images, manifest):
        m2_base.Display.stage(self, images, manifest)
        self._stage_responses(images)
        self._stage_fixture(images, manifest["port"])

    def _stage_responses(self, images):
        from m5a_build import branch
        image = bytearray(images["eg"])
        entry = 0x401C9000
        pos = entry - 0x40160000
        with tempfile.TemporaryDirectory() as tmp:
            elf = Path(tmp) / "responses.elf"
            src = Path(__file__).with_name("v052_responses.c")
            subprocess.run([
                "clang-21", "--target=aarch64-none-elf", "-Oz", "-Wall", "-Werror",
                "-ffreestanding", "-mgeneral-regs-only", "-nostdlib", "-fuse-ld=lld",
                "-I", str(ROOT / "port-z5ii"), "-DM5_BUILD=0x05200001u", "-DV060_ATTACH_RX",
                *(["-DV060_LOW_BOOT"] if self.v60_mode==8 else []),
                "-Wl,--defsym=card_open_continue=0x402e6a08",
                f"-Wl,-Ttext={entry:#x},--defsym=rx_continue=0x40c9a5e8,-e,initial_rx",
                str(src), "-o", str(elf),
            ], check=True)
            subprocess.run(["llvm-objcopy", "-O", "binary", str(elf), str(elf.with_suffix(".bin"))], check=True)
            blob = elf.with_suffix(".bin").read_bytes()
            listing = subprocess.check_output(["llvm-nm", "--defined-only", str(elf)], text=True).splitlines()
            symbols = {name: int(a, 16) for a, _, name in (line.split() for line in listing)}
        ensure(len(blob) <= 4096 and not any(image[pos : pos + 4096]), "anonymous reply space")
        image[pos : pos + len(blob)] = blob
        for site, original, dst in (
            (0x402e6a04, 0xf81d0ff6, "card_open_rx"),
            (0x40C9A5E4, 0x129BFFE8, "boot_return"),
            (0x40C0C2A4, 0xD65F03C0, "cold_rx"),
            (0x40C9AE24, 0xD65F03C0, "unavailable"),
        ):
            idx = site - 0x40160000
            ensure(struct.unpack_from("<I", image, idx)[0] == original, "RX continuation")
            struct.pack_into("<I", image, idx, branch(site, symbols[dst]))
        self.initial_rx = symbols["initial_rx"]
        images["eg"] = bytes(image)

    def _stage_fixture(self, images, port):
        entry = 0x401FC000
        image = bytearray(images["eg"])
        start = entry - 0x40160000
        symbols = port["slim"]
        base_sym = symbols["v050_format"]
        ready_delta = symbols["slim"] + 160 - base_sym
        slim_delta = symbols["slim"] - base_sym
        power_delta = symbols["m3_power"] - base_sym
        select_delta = symbols["zsp_select"] - base_sym
        af_log = port["subjects"]["diag"] - base_sym
        word, = struct.unpack_from("<I", image, start + 0x1004)
        defines = [
            f"-DV60_MODE={self.v60_mode}",
            f"-DREADY_DELTA={ready_delta}",
            f"-DSLIM_DELTA={slim_delta}",
            f"-DPOWER_DELTA={power_delta}",
            f"-DSELECT_DELTA={select_delta}",
            f"-DAF_LOG={af_log}",
            f"-DSTOCK={word:#x}",
        ]
        if self.shot_prefix=="dev-stock-font":
            defines.append("-DV60_F2_HELP")
        if self.shot_prefix=="film-shortcut":
            defines.append(f"-DFILM_UI_DELTA={symbols['film_ui']-base_sym}")
        if self.v60_mode==10:
            defines.extend([f"-DUX_ROUTE_DELTA={symbols['ux_route']-base_sym}",
                            f"-DSTATS_DELTA={symbols['ux_preview_stats']-base_sym}"])
        if self.initial_rx:
            defines.append(f"-DINITIAL_RX={self.initial_rx}")
        with tempfile.TemporaryDirectory() as tmp:
            out_bin = Path(tmp) / "v060_fix.bin"
            subprocess.run([
                "clang-21", "-fuse-ld=lld", "--target=aarch64-none-elf", "-Oz",
                "-ffreestanding", "-mgeneral-regs-only", "-nostdlib",
                "-I", str(ROOT / "port-z5ii"),
                *defines,
                f"-Wl,-Ttext={entry:#x},--oformat=binary,-e,fixture",
                str(Path(__file__).with_name("v060_qemu_fixture.c")),
                "-o", str(out_bin),
            ], check=True)
            blob = out_bin.read_bytes()
        ensure(0 < len(blob) <= 4096 and not any(image[start : start + len(blob)]), "fixture space")
        sig = bytes.fromhex("08b38b520803a87200013fd6")
        ensure(image.count(sig, start + 4096, start + 12288) == 1, "anonymous worker exit")
        site = image.index(sig, start + 4096, start + 12288) + 8
        struct.pack_into("<I", image, site, 0x94000000 | (((start - site) // 4) & 0x3FFFFFF))
        image[start : start + len(blob)] = blob
        if self.v60_mode in (1, 7, 9, 10) or self.shot_prefix=="film-shortcut":
            struct.pack_into("<I", image, start + 0x1004, 0x14000000 | ((-4096 // 4) & 0x3FFFFFF))
        images["eg"] = bytes(image)
        print(f"  [FIXTURE] mode={self.v60_mode} len={len(blob)} sha={sha(blob)[:12]}", flush=True)

    def _wait_ready(self, q, stats):
        deadline = time.monotonic() + 190.0
        self.meta = self.manifest["port"]
        reported=False
        while time.monotonic() < deadline and not stats.first_error:
            st = boot.collect(q)
            if not reported and "port" in st and st["control"]["gate"]==42:
                base=int(st["port"]["port"],16)
                af=q.words(base+self.meta["subjects"]["diag"],8)
                ready=q.words(0xa02fbaf64,1)[0]&255
                print("  [ATTACH] AF",af,"RX",q.words(boot.CTRL+0x900,4),
                      "READY",ready,"pool",pool(q),flush=True)
                reported=True
            if stats.shell and "port" in st and st["control"]["gate"] == 42:
                self.port = int(st["port"]["port"], 16)
                self.base = self.port + self.meta["slim"]["slim"]
                if q.words(self.base + 160, 1)[0]:
                    return st
            time.sleep(0.12)
        raise RuntimeError(f"Guest did not settle (fault={stats.first_error}, shell={stats.shell})")

    def _nav_helpers(self, q, stats):
        self.stats, self.qmp = stats, q
        ensure(self.key(q, stats, ""), "MCU startup")
        dev = self.args.profile == "v060-dev"
        home, child = stock.MAIN, stock.HELLO
        # Child row counts for v0.7.0: AF=14, Emulora=10, Viewfinder=6, Wireless=9, Controls=5, Safe=0, About=6, Dev=28
        pages = (14, 10, 6, 9, 5, 0, 6, 28)
        state = {}

        def tap(key: str):
            self.tap(q, stats, key)
            ensure(not self.failed and not stats.first_error and not stats.stops, f"MCU {key}")
            time.sleep(0.40)

        def view(name: str, key: str, page: int, row: int, category: int = 0):
            nonlocal state
            if key:
                tap(key)
            step = stock.Step(name, key, page, row, 0)
            until = time.monotonic() + 55.0
            retry = time.monotonic() + 4.5
            while True:
                state = native_menu.page_state(q, True)
                actual = state.get("id")
                pos = state.get("selected", 0) + state.get("first", 0)
                if page in (home, child):
                    n_home = 8 if dev else 7
                    ids = (list(range(0x7F70, 0x7F70 + n_home)) if page == home
                           else [*range(0x7FA0, 0x7FA0 + pages[category] - 1), 0x7FF3])
                    if page==actual==child and pages[category]>15:
                        # menu.snapshot samples only 16 children including the header.
                        content=int(state["content"],16)
                        state["rows"]=[ident for _,ident,draw in menu.children(q,content+0xc8,36)
                                       if draw==stock.ROW_DRAW]
                    # Note: Nikon's W_GRAY (0x403BCB68) decrements page->count for each grayed row,
                    # while `rows` always lists all rendered rows on the page.
                    if (actual == page and pos == row and
                            state.get("rows") == ids and state.get("depth") == stock.DEPTH[page] and
                            state.get("app") == stock.APPMENU):
                        break
                elif page == 7:
                    if actual == 7:
                        break
                else:
                    match = state
                    if page == stock.SETUP and actual == page and state.get("count") == 42:
                        if state.get("rows", [])[:3] == [0x7FFE, 14140, 14771]:
                            match = dict(state, count=41)
                    if stock.matches(match, step, True):
                        break
                if time.monotonic() >= until or stats.first_error or stats.stops:
                    raise ValueError(f"Nav timeout on {name}: want=({page},{row}) got={state}")
                if time.monotonic() >= retry:
                    if (name == "tabs" and actual == stock.PHOTO or
                        name == "photo" and actual == stock.PREVIEW or
                        key == "right" and page == child and actual == home and pos == category or
                        key == "right" and page == home and actual == stock.SETUP and pos == 0 or
                        page in (home, child) and actual == page and
                        ((key == "down" and pos == row - 1) or (key == "up" and pos == row + 1))):
                        tap(key)
                        retry = time.monotonic() + 4.5
                retry = self.retry_stock_tab(q, stats, step, state, retry)
                time.sleep(0.11)
            print(f"  [NAV] {name}: page={page} row={row} pool={pool(q)}", flush=True)
            return state

        def move(page: int, target: int, category: int = 0):
            pos = state["selected"] + state["first"]
            while pos != target:
                down = pos < target
                pos += 1 if down else -1
                view(f"row-{pos}", "down" if down else "up", page, pos, category)

        return tap, view, move

    def survey(self, q, stats, ticks):
        st = self._wait_ready(q, stats)
        ensure(st["control"]["gate"] == 42 and not st["port"]["fault"], "boot gate/fault")
        p0_free = pool(q)
        ensure(p0_free >= FLOOR, f"Pool 0 below 7.50 MiB floor: {p0_free}")

        # The old Morning registration at 0x7e0 must stay disarmed.
        ctrl_v60 = {hex(off): hex(menu.ptr(q.words(boot.CTRL + off, 2))) for off in V60_CTRL_SLOTS}
        print(f"  [BOOT] {self.args.profile} mode={self.v60_mode} pool0_free={p0_free} ({p0_free/1048576:.2f} MiB)", flush=True)
        print(f"  [CTRL] v060 slots={ctrl_v60}", flush=True)
        for off in V60_CTRL_SLOTS:
            expected = off!=0x7e0 and not (self.no_hif and off == 0x7b0)
            ensure(bool(menu.ptr(q.words(boot.CTRL + off, 2))) == expected,
                   f"v060 ctrl slot {off:#x} wrong state (expected active={expected})")
        print("  [WLM]",{k:st["port"][k] for k in ("phase","seen","prepared","inspected","entries")},flush=True)
        if self.v60_mode in (1,2,3,4,7,8,9,10):
            diag=self.port+self.meta["subjects"]["diag"]
            print("  [IPU-RX]",q.words(boot.CTRL+0x900,4),flush=True)
            log=q.words(diag,8)
            print("  [COLD-AF]",log,flush=True)
            self.summary["cold_af"]=log
            if self.v60_mode in (1,4):
                ensure((log[1],log[3],log[5])==(1,0,1),
                       f"S01 cold start requires active=1 result=0 publishes=1, got {log}")
                ensure(log[7]>=FLOOR+262144,f"S01 low-water below margin {log}")
        if self.v60_mode in (1,4):
            print("  [WLM-RESULT]",[(s["stage"],s["status"],s["app_phase"],s["result"]) for s in st.get("sessions",[])],flush=True)
            ensure(all(st["port"][k]==0 for k in ("seen","prepared","inspected")), "sample WLM autostart")
            self.summary["wlm_mask"]=st["port"]["prepared"]
        pools=q.words(self.port+self.meta["pools_offset"],8)
        print("  [PORT-POOL] boot/min/free",pools[0],pools[2],pools[7],flush=True)
        if self.v60_mode in (9,10) or self.shot_prefix=="r1-low":
            ensure(pools[2]>FLOOR,f"sampled PORT low-water at or below floor {pools}")
        elif self.v60_mode in (1,2,3,4,7,8):
            ensure(pools[2]>=FLOOR+262144,f"sampled PORT low-water below margin {pools}")
        self.summary["port_pool_samples"]=pools
        self.summary["pool0_boot_free"] = p0_free
        self.summary["ctrl_v60_armed"] = ctrl_v60

        if self.v60_mode in (9,10) or self.shot_prefix=="r1-low":
            self._run_r1(q, diag, log)
        elif self.v60_mode == 1:
            self._run_ui_help_eject(q, stats)
        elif self.v60_mode == 2:
            self._run_af_early(q)
        elif self.v60_mode == 7:
            self._run_af_zsb1_deferred(q, stats)
        elif self.v60_mode == 3:
            self._run_af_deferred_reboot(q, stats)
        elif self.v60_mode == 4:
            self._run_dev_cold(q, stats)
        elif self.v60_mode == 8:
            self._run_low_boot(q,stats,diag)
        elif self.shot_prefix == "film-shortcut":
            self._run_film(q, stats)
        elif self.v60_mode in (5,6):
            self._run_native(q,stats)
        return []

    def _run_film(self, q, stats):
        tap, view, _ = self._nav_helpers(q, stats)
        sym = {k: self.port+v for k, v in self.meta["slim"].items()}
        original = 0xa02848360
        slots = (0xa0345fd48, 0xa0345fe40)
        native = q.words(original, 20)
        word = lambda a: q.words(a, 1)[0]
        ptr = lambda a: menu.ptr(q.words(a, 2))
        page = lambda: native_menu.page_state(q, True).get("id")
        ui = lambda: q.words(sym["film_ui"], 3)
        draft = lambda: word(sym["film_draft"])
        stock_pc = lambda: word(0xa0346cb20)
        mail = lambda: q.words(boot.CTRL + 0x7c0, 5)
        captures = {}

        def wait(check, label, seconds=10):
            deadline = time.monotonic()+seconds
            while time.monotonic()<deadline and not stats.first_error and not stats.stops:
                if check():
                    return
                time.sleep(.14)
            raise RuntimeError(f"{label}: page={page()} ui={ui()} stock={stock_pc()} "
                               f"mail={mail()} draft={draft()} fault={stats.first_error}")

        def shot(tag, bottom=False):
            time.sleep(.6)
            f = save_960x640(self.scanout, self.live, SHOT_DIR/(tag+".png"), self.folder, tag,
                             bottom=bottom)
            captures[tag] = dict(sha=f["sha256"], page=page(), state=ui(), draft=draft(),
                                 stock=stock_pc(), pool=pool(q))
            print("  [PC]", tag, captures[tag], flush=True)
            ensure(pool(q)>FLOOR, "film UI pool floor")

        def enter_i():
            wait(lambda: page()==stock.PREVIEW, "LV ready")
            for _ in range(3):
                tap("i")
                time.sleep(1)
                if page()==1663:
                    break
            wait(lambda: page()==1663, "i-menu PC")
            tap("ok")

        def tap_wait(key, check, label, seconds=10):
            for _ in range(3):
                tap(key)
                deadline = time.monotonic() + min(3.5, seconds)
                while time.monotonic() < deadline and not stats.first_error and not stats.stops:
                    if check():
                        return
                    time.sleep(.14)
            wait(check, label, seconds)

        self.args.hold_ms = 420
        for s in self.plan[:2]:
            view(s.name, s.key, s.page, s.row)
        tap("half")
        wait(lambda: page()==stock.PREVIEW, "exit APPMENU")
        time.sleep(1)
        ensure(all(ptr(a)==sym["pc_proxy"] for a in slots), "controllers not armed")
        enter_i()
        wait(lambda: ui()==[1,2,0] and draft()==0x30000 and not stock_pc(), "i to film")
        shot("01_film")
        tap_wait("right", lambda: draft()==0x30001 and word(sym["film_ready"])==2, "Portra LV table")
        shot("02_portra")
        tap_wait("down", lambda: ui()[2]==1, "row 1")
        tap_wait("down", lambda: ui()[2]==2, "strength row")
        tap_wait("right", lambda: draft()==0x30021, "80 percent")
        shot("03_strength")
        ensure(len({f["sha"] for f in captures.values()})==3, "unchanged scanout")
        tap("ok")
        wait(lambda: page()==stock.PREVIEW and q.words(sym["ux"]+4,4)==[0,0,1,1], "save")
        enter_i()
        wait(lambda: draft()==0x30021, "saved draft")
        tap_wait("right", lambda: draft()!=0x30021, "edit before MENU")
        tap_wait("menu", lambda: not draft() and page()==stock.PREVIEW, "MENU")
        enter_i()
        wait(lambda: draft()==0x30021, "MENU rollback")
        tap_wait("right", lambda: draft()!=0x30021, "edit before half")
        tap_wait("half", lambda: not draft() and page()==stock.PREVIEW, "half-release")
        enter_i()
        wait(lambda: draft()==0x30021, "half rollback")
        tap_wait("up", lambda: ui()[2]==6, "stock choice")
        shot("04_native_choice")
        tap("ok")
        wait(lambda: stock_pc()==1 and not draft(), "native escape")
        shot("05_nikon", bottom=True)
        tap("half")
        # Fixture posts SW1/800 after observing the stock exit.
        wait(lambda: mail()[2] and draft()==0x30021, "physical PC reentry", 18)
        shot("06_physical")
        tap_wait("up", lambda: ui()[2]==6, "up before eject")
        tap("up")
        wait(lambda: mail()[0]==27 and word(self.base+8)==1, "hot eject", 25)
        ensure(mail()[3:]==[2,0x7d5a] and word(self.base+56)==1 and not any(ui()[:2]) and
               not draft() and all(ptr(a)==original for a in slots) and
               q.words(original,20)==native, "stock pointers, disarm and detach")
        shot("07_eject")
        enter_i()
        wait(lambda: stock_pc()==1, "native PC after eject")
        shot("08_ejected_nikon", bottom=True)
        tap("half")
        wait(lambda: page()==stock.PREVIEW, "exit Nikon")
        self.summary.update(frames=captures, eject=mail(), slots=[ptr(a) for a in slots])

    def _run_r1(self, q, diag, log):
        # Use the FX11 SLIM predicate, including the live menu callback.
        magic, pub = q.words(boot.CTRL+0x600, 2)
        active = (magic==0x35554946 and pub==5 and not (q.words(boot.CTRL+4,1)[0]&4)
                  and bool(menu.ptr(q.words(boot.CTRL+0x680,2))))
        owner = menu.ptr(q.words(boot.CTRL+0x780,2))
        m5 = q.words(owner+0x3880, 42)
        status = q.words(diag+36,2)
        print("  [R1] slim_menu_active",active,"pub",pub,"status S01/S02",status,
              "commits",m5[16],"fault",m5[33],"menu_tail",q.words(self.base+20,1),flush=True)
        ensure(active and status==[0,0] and log[0]==1 and not m5[33], "menu, S01/S02 or M5 fault")
        ensure(q.words(boot.CTRL+0x778,1)==[0],"RMW retry exhaustion")
        _, rw, _, _ = self._stock_catalogue(q)
        # V060Runtime ends with raw, aligned pool, initialized, font_online,
        # event count. Match the actual mounted HIF bytes as well as the flag.
        fonts = []
        for i in range(0,len(rw)-23,8):
            raw, ptr, init, online = struct.unpack_from("<QQII",rw,i)
            if init==online==1 and menu.ddr(ptr) and ptr==((raw+63)&~63):
                fonts.append(ptr)
        hif = self.files["FENESTRA/FONT_V060.HIF"]
        ensure(len(fonts)==1 and m5a.mem(q,fonts[0]+256,len(hif))==hif, f"online HIF mismatch {fonts}")
        self.summary.update(slim_menu_active=active, publication=pub, slot_status=status,
                            commits=m5[16], font_online=1, menu_tail=q.words(self.base+20,1)[0])
        print("  [R1] font_online=1",hex(fonts[0]),"HIF identical",flush=True)
        if self.v60_mode==8:
            ensure(m5[16]==1,"expected a DRAM commit despite Pool 0 pressure")
            self._run_low_boot(q,None,diag)
            return
        ensure(log[:7]==[1,1,0,0,0,1,0] and log[7]>FLOOR and m5[16]==1 and m5[41]==0x2ad63642,
               f"S01 activation {log}, M5 {m5}")
        if self.v60_mode==10:
            claims,drop=q.words(diag+17*4,2)
            print("[R3] S01 leases",claims,"Pool0 delta",drop,flush=True)
            ensure((claims,drop)==(1,0),"S01 did not use the exclusive staging lease")
            self.summary.update(staging_claims=claims,allocation_drop=drop)
        end=time.monotonic()+110
        while time.monotonic()<end and q.words(boot.CTRL+0x7c0,1)==[0]:
            time.sleep(.2)
        if self.v60_mode==10:
            r=q.words(boot.CTRL+0x980,29)
            rows=[r[i:i+6] for i in (0,6,12)]
            print("[R3] slot/result/leases/low/crc/before",rows,
                  "BH",r[18:20],"2A calls/LV/still/reject/ctrl",r[20:25],
                  "submitted",r[25:27],"fault/dirty",r[27:],flush=True)
            self.summary.update(switches=rows,bh=r[18:20],synthetic_2a=r[20:27],fault=r[27])
            ensure([x[:3] for x in rows]==[[0,0,1],[2,0,2],[1,0,3]],"DRAM AF sequence")
            ensure(rows[1][4]==zlib.crc32(self.files["FENESTRA/SUBJECT/S02.ZSP"][256:])
                   and rows[2][4]==0x2ad63642,"model identity")
            ensure(not any(r[18:20]+r[27:]) and r[25:27]==[1,1] and min(r[21:23])>0,
                   "BH, lease scrub, fault or 2A")
        ensure(q.words(boot.CTRL+0x7c0,2)==[27,0x7d5a],"SysC 27 failed")
        self._check_stock_restore(q)
        ensure(q.words(self.base+56,1)==[1],"menu still published after eject")
        self.summary["menu_down"]=1

    def _run_low_boot(self,q,stats,diag):
        # The disposable guest held a real allocation through cold admission.
        # Inspect production AF and SD state, never write an AF log/result.
        end=time.monotonic()+12
        while time.monotonic()<end and q.words(boot.CTRL+0x7c0,1)!=[1]:
            time.sleep(.1)
        before,during,released=q.words(boot.CTRL+0x910,3)
        log=q.words(diag,8)
        print("  [LOW-BOOT]",before,during,released,log,flush=True)
        ensure(before>9453184 and FLOOR<during<=9453184 and released==1,"pressure fixture")
        ensure(log[:7]==[1,1,0,0,0,1,0] and q.words(diag+68,2)==[1,0],f"DRAM under pressure: {log}")
        self.summary["pressure"]=[before,during,released]
        if self.shot_prefix=="r1-low":
            return
        _,view,move=self._nav_helpers(q,stats)
        for step in self.plan[:11]:
            view(step.name,step.key,step.page,step.row)
        view("stock-after-low-boot","right",stock.HELLO,0,0)
        time.sleep(.4)
        save_960x640(self.scanout,self.live,SHOT_DIR/"24_low_stock.png",self.folder,"low_stock")
        move(stock.HELLO,9,0)
        time.sleep(.4)
        save_960x640(self.scanout,self.live,SHOT_DIR/"25_low_status.png",self.folder,"low_status")
        ensure(q.words(diag,7)==log[:7],"stock result overwritten after menu publication")

    def _run_ui_help_eject(self, q, stats):
        # Wait briefly for Chinese language activation in fixture
        end = time.monotonic() + 12.0
        while time.monotonic() < end and q.words(boot.CTRL + 0x7C4, 1) != [1]:
            time.sleep(0.1)
        lang_val = q.words(0xA03058E28, 1)
        print(f"  [CJK] lang={lang_val} fixture_rc={q.words(boot.CTRL + 0x7C4, 1)}", flush=True)
        ensure(lang_val == [8], f"Chinese language not active: {lang_val}")

        tap, view, move = self._nav_helpers(q, stats)
        # Navigate Setup -> Fenestra Home (11 steps from standard plan)
        for step in self.plan[:11]:
            view(step.name, step.key, step.page, step.row)
        time.sleep(0.4)
        save_960x640(self.scanout, self.live, SHOT_DIR / "01_v060_home_zh.png", self.folder, "home")

        # Enter W_AF (category 0) -> capture AF subpage
        view("enter-af", "right", stock.HELLO, 0, 0)
        time.sleep(0.4)
        save_960x640(self.scanout, self.live, SHOT_DIR / "02_v060_af_zh.png", self.folder, "af")
        move(stock.HELLO,9,0)
        time.sleep(0.4)
        save_960x640(self.scanout,self.live,SHOT_DIR/"22_af_status.png",self.folder,"af_status")
        move(stock.HELLO,11,0)
        time.sleep(.5)
        save_960x640(self.scanout,self.live,SHOT_DIR/"29_bh02d_zh.png",self.folder,"bh02d")
        view("leave-af", "left", stock.MAIN, 0)

        # Enter W_COLOR (Emulora, category 1) -> toggle W_PILL row 0 (实时色彩预览) ON -> capture
        move(stock.MAIN, 1)
        view("enter-emulora", "right", stock.HELLO, 0, 1)
        tap("ok")  # toggle Live Film Preview W_PILL ON
        time.sleep(0.7)
        save_960x640(self.scanout, self.live, SHOT_DIR / "03_v060_emulora_zh.png", self.folder, "emulora")
        move(stock.HELLO, 9, 1)
        time.sleep(0.4)
        save_960x640(self.scanout,self.live,SHOT_DIR/"21_emulora_back.png",self.folder,"film_back")
        move(stock.HELLO,1,1)
        self._cycle_stocks(q, tap)
        view("leave-emulora", "left", stock.MAIN, 1)
        time.sleep(.5)
        save_960x640(self.scanout,self.live,SHOT_DIR/"27_home_film.png",self.folder,"home_film")

        # Enter W_SHOOT (Viewfinder, category 2) -> toggle Battery % HUD W_PILL ON + Focal HUD -> capture
        move(stock.MAIN, 2)
        view("enter-vf", "right", stock.HELLO, 0, 2)
        tap("ok")  # Battery % HUD W_PILL ON
        time.sleep(0.6)
        move(stock.HELLO, 1, 2)  # Focal HUD
        tap("ok")
        time.sleep(0.6)
        save_960x640(self.scanout, self.live, SHOT_DIR / "04_v060_viewfinder_zh.png", self.folder, "viewfinder")
        move(stock.HELLO,3,2)
        tap("ok")
        time.sleep(0.6)
        save_960x640(self.scanout,self.live,SHOT_DIR/"16_longexp.png",self.folder,"longexp")
        view("leave-vf", "left", stock.MAIN, 2)
        move(stock.MAIN,3)
        view("enter-webdrop","right",stock.HELLO,0,3)
        time.sleep(0.4)
        save_960x640(self.scanout,self.live,SHOT_DIR/"17_webdrop.png",self.folder,"webdrop")
        move(stock.HELLO,7,3)
        time.sleep(.4)
        save_960x640(self.scanout,self.live,SHOT_DIR/"28_wireless_stop.png",self.folder,"wireless_stop")
        view("leave-webdrop","left",stock.MAIN,3)

        move(stock.MAIN,6)
        view("enter-about","right",stock.HELLO,0,6)
        time.sleep(.4)
        save_960x640(self.scanout,self.live,SHOT_DIR/"23_about.png",self.folder,"about")
        view("leave-about","left",stock.MAIN,6)
        # Enter W_SYSTEM (Controls & Unlocks, category 4)
        move(stock.MAIN, 4)
        view("enter-controls", "right", stock.HELLO, 0, 4)
        # Toggle row 1 (USB-C 回放解锁) W_PILL ON -> sets gate+0x10 == 1!
        move(stock.HELLO, 1, 4)
        tap("ok")
        gate_va = menu.ptr(q.words(boot.CTRL + 0x7A0, 2))
        end_g = time.monotonic() + 8.0
        while time.monotonic() < end_g and q.words(gate_va + 0x10, 1) != [1]:
            time.sleep(0.1)
        ensure(q.words(gate_va + 0x10, 1) == [1], "USB-C W_PILL did not arm unlocks gate!")
        print("  [PILL] USB-C Playback Unlock W_PILL toggled ON & persisted!", flush=True)

        # Move to row 2 (亮部重点测光补偿) -> capture 05_controls, then fixture posts genuine 0x02DC!
        move(stock.HELLO, 2, 4)
        save_960x640(self.scanout, self.live, SHOT_DIR / "05_v060_controls_zh.png", self.folder, "controls")

        # Wait for genuine Nikon Page 7 [?] Native Help Popup to open!
        view("native-help-page7", "", 7, 0)
        time.sleep(0.6)
        save_960x640(self.scanout, self.live, SHOT_DIR / "06_v060_native_help_popup_zh.png", self.folder, "help7")
        print("  [HELP] Genuine Nikon Page 7 (SLOT(7)) [?] Help Popup OPEN & screenshot captured!", flush=True)

        # Wait for fixture to fire Hot Card Eject (SysC 27) WHILE Page 7 is STILL OPEN!
        end_e = time.monotonic() + 35.0
        while time.monotonic() < end_e and q.words(boot.CTRL + 0x7C0, 1) != [27]:
            time.sleep(0.1)
        mail = q.words(boot.CTRL + 0x7C0, 8)
        print(f"  [SLOT7-GUARD] Hot-eject while Page 7 open: mail={mail}", flush=True)
        # mail[0]==27, mail[3]==1 (Page 7 opened), mail[4]==1 (still on Page 7 after eject!),
        # mail[5]==0 (menu_down == 0 -> v050_dormant() BLOCKED unpublish!), mail[7]==0x7d5a
        ensure(mail[0] == 27 and mail[3] == 1 and mail[4] == 1 and mail[5] == 0 and mail[7] == 0x7D5A,
               f"SLOT(7) dormant guard failed: mail={mail}")
        self.summary["page7_help_opened"] = True
        self.summary["slot7_blocked_eject_unpublish"] = True

        # Now close Page 7 with OK -> back to W_SYSTEM -> exit back to LiveView root 1590!
        tap("ok")
        time.sleep(0.5)
        tap("left")
        time.sleep(0.5)
        tap("left")
        time.sleep(0.5)
        tap("menu")
        time.sleep(0.5)
        tap("menu")
        # Wait for LiveView root 1590 -> clean complete teardown!
        end_t = time.monotonic() + 30.0
        while time.monotonic() < end_t:
            s_stopped = q.words(self.base + 8, 1)
            s_mdown = q.words(self.base + 56, 1)
            if s_stopped == [1] and s_mdown == [1]:
                break
            cur = native_menu.page_state(q, True).get("id")
            if cur != stock.PREVIEW:
                tap("menu")
            time.sleep(0.25)
        s_stopped = q.words(self.base + 8, 1)
        s_mdown = q.words(self.base + 56, 1)
        post_v60 = [menu.ptr(q.words(boot.CTRL + off, 2)) for off in V60_CTRL_SLOTS]
        post_v50 = [menu.ptr(q.words(boot.CTRL + off, 2)) for off in fw.SLOTS.values()]
        p0_after = pool(q)
        print(f"  [EJECT-CLEAN] stopped={s_stopped} menu_down={s_mdown} v60_slots={post_v60} v50_slots={post_v50} pool0={p0_after}", flush=True)
        ensure(s_stopped == [1] and s_mdown == [1], "incomplete teardown after leaving Page 7")
        ensure(all(v == 0 for v in post_v60) and all(v == 0 for v in post_v50), "non-zero control slot after eject")
        ensure(p0_after >= FLOOR, f"Pool 0 below floor after eject: {p0_after}")
        self.summary["pool0_after_eject"] = p0_after

    def _stock_catalogue(self, q):
        # Locate the actual Emulora object by its contiguous 48-byte title slots
        # and name CRCs, not by an address tied to a particular PORT link.
        layout = self.manifest["ddr"]["port"]
        base = self.port + layout["rx"]
        rw = m5a.mem(q, base, layout["rw"])
        names = list(self.stocks)
        pos = rw.find(b"Velvia 100\0")
        ensure(pos >= 17, "missing first EMULORA title")
        em = pos-17  # options, count, channel[9], title[32][48], key[32]
        count = struct.unpack_from("<I",rw,em+4)[0]
        ensure(count == len(names) == 10, f"em.count={count}, expected 10")
        keys = struct.unpack_from("<10I",rw,em+8+((9+32*48+3)&~3))
        ensure(keys == tuple(zlib.crc32(n.encode()) for n in names), "Emulora stock order")
        self.summary["em_count"] = count
        print("  [EMULORA] em.count", count, "keys", keys, flush=True)
        return base, rw, names, em

    def _cycle_stocks(self, q, tap):
        base, rw, names, em = self._stock_catalogue(q)
        # UxRuntime.custom follows 13 32-bit words and 16-byte alignment.
        # Require valid=1, no pending request/error, and full 794-byte equality.
        first = self.stocks[names[0]][12:]
        candidates = [p for p in range(64,len(rw)-len(first)+1,16)
                      if rw.startswith(first,p) and struct.unpack_from("<III",rw,p-60)==(0,0,1)]
        ensure(len(candidates)==1, f"expected one UxRuntime.custom, found {candidates}")
        custom = base+candidates[0]
        matches = []
        for i,name in enumerate(names):
            if i:
                tap("ok")
            end = time.monotonic()+6
            while time.monotonic()<end:
                time.sleep(.15)
                options = q.words(base+em,1)[0]
                if (options & 31)==i and q.words(custom-60,3)==[0,0,1]:
                    break
            else:
                raise RuntimeError(f"{name} selection not committed, options={options:#x}")
            data = m5a.mem(q,custom,794)
            ensure(data==self.stocks[name][12:], f"{name} active table differs from SD")
            matches.append(name)
            print("  [ACTIVE-2A]",i,name,sha(data),flush=True)
            time.sleep(.45)
            stem = f"{31+i:02}_"+name[:-3]
            save_960x640(self.scanout,self.live,SHOT_DIR/(stem+".png"),self.folder,stem)
        self.summary["firmware_tables"] = matches

    def _run_af_early(self,q):
        end=time.monotonic()+30.0
        while time.monotonic()<end and q.words(boot.CTRL+0x7c0,1)!=[2]:
            time.sleep(.1)
        s1=q.words(boot.CTRL+0x980,8)
        early=q.words(boot.CTRL+0x9a0,5)
        print("  [AF-S1 ZSP2]",s1,"[EARLY SWAP]",early,flush=True)
        if early[:3] != [2,0,1]:
            owner = menu.ptr(q.words(boot.CTRL+0x780,2))
            print("  [M5] READY",q.words(0xa02fbaf64,1)[0]&255,
                  "diag",q.words(owner+0x3880,42),flush=True)
        ensure(s1[:2]==[1,0] and s1[4:6]==[0x2ad63642,1] and s1[6]>=FLOOR+262144,
               f"Stage 1 V4.1_B failed: {s1}")
        ensure(early[:3]==[2,0,1] and early[3]>FLOOR and
               early[4]==zlib.crc32(self.files[zsp.SUBJECT.format(2)][256:]),f"early S02: {early}")
        self.summary.update(s1=s1,early=early)

    def _run_af_zsb1_deferred(self, q, stats):
        # The preceding boot saved S02 after its early live switch.
        end = time.monotonic() + 155.0
        while time.monotonic() < end and q.words(boot.CTRL + 0x7C0, 1) != [27]:
            time.sleep(0.2)
        mail = q.words(boot.CTRL + 0x7C0, 4)
        s2 = q.words(boot.CTRL + 0x9A0, 8)
        s3 = q.words(boot.CTRL + 0x9C0, 8)
        print(f"  [AF-S2 ZSB1] active={s2[0]} err={s2[1]} pay={s2[2]} tot={s2[3]} crc={s2[4]:#x} bh={s2[5]} tail_bad={s2[6]} hdr_ok={s2[7]}", flush=True)
        print(f"  [AF-S3 SWAP] active={s3[0]} err={s3[1]} crc={s3[4]:#x} p0={s3[5]} saves={s3[6]}", flush=True)
        sb_pay = self.files[zsp.SUBJECT.format(2)][256:]
        want_sb_crc = zlib.crc32(sb_pay) & 0xFFFFFFFF
        ensure(mail[0] == 27 and mail[1] == 0x7D5A, f"AF eject failed: {mail}")
        ensure(s2[0] == 2 and s2[1] == 0 and s2[2] == len(sb_pay) and s2[4] == want_sb_crc and
               s2[5] == 1 and s2[6] == 0 and s2[7] == 1, f"Stage 2 ZSB1 S05_C failed: {s2}")
        # Stage 3 must have completed a live S01 switch and persisted AF.CFG.
        ensure(s3[:2]==[1,0] and s3[4]==0x2ad63642 and s3[5]>FLOOR, f"Stage 3 S01 failed: {s3}")

        self.summary.update(s2=s2, s3=s3)
        self._check_stock_restore(q)

    def _check_stock_restore(self,q):
        # Wait for full eject drain & verify exact Stock ROM CRC 0xA00B1350 restored
        end_d = time.monotonic() + 30.0
        while time.monotonic() < end_d and q.words(self.base + 8, 1) != [1]:
            time.sleep(0.15)
        ensure(q.words(self.base + 8, 1) == [1], "AF eject did not complete")
        nc_pay = q.words(0xA013CC020, 1)[0]
        nc_tot = q.words(0xA013CC028, 1)[0]
        nc_body = m5a.mem(q, 0xA013CC0B0, 0x1781C6)
        stock_crc = zlib.crc32(nc_body) & 0xFFFFFFFF
        print(f"  [AF-EJECT] NC pay={nc_pay:#x} tot={nc_tot:#x} restored_crc={stock_crc:#x}", flush=True)
        ensure(nc_pay == 0x1781C6 and nc_tot == 0x178280 and stock_crc == 0xA00B1350,
               f"Stock ROM rollback mismatch: {nc_pay:#x} {nc_tot:#x} {stock_crc:#x}")
        self.summary.update(stock_crc=hex(stock_crc))

    def _run_af_deferred_reboot(self, q, stats):
        end = time.monotonic() + 45.0
        while time.monotonic() < end and q.words(boot.CTRL + 0x7C0, 1) != [3]:
            time.sleep(0.15)
        s1 = q.words(boot.CTRL + 0x980, 4)
        print(f"  [AF-REBOOT] online swap cold-reboot active={s1[0]} err={s1[1]} crc={s1[2]:#x} p0={s1[3]}", flush=True)
        ensure(s1[0] == 1 and s1[1] == 0 and s1[2] == 0x2AD63642 and s1[3] >= FLOOR + 262144,
               f"online swap cold-reboot did not activate V4.1_B: {s1}")
        self.summary["reboot_s1"] = s1

    def _run_native(self,q,stats):
        tap,view,_=self._nav_helpers(q,stats)
        root=0xa028f9fc0
        def desc(page):
            return menu.ptr(q.words(root+page*96+80,2))
        def detail(page):
            d=desc(page)
            rows=menu.ptr(q.words(d+16,2))
            n=q.words(d+32,1)[0]&65535
            ctrl=[q.words(rows+44*j+24,1)[0] for j in range(min(n,15))]
            print(f"  [NATIVE] page={page:#x} desc={d:#x} n={n} ctrl={[hex(x) for x in ctrl]}",flush=True)
            return ctrl
        def shot(name):
            time.sleep(.7)
            save_960x640(self.scanout,self.live,SHOT_DIR / f"{name}.png",self.folder,name)
        for step in self.plan[:2]:
            state=view(step.name,step.key,step.page,step.row)
        controls={p:detail(p) for p in (0x53,0x132,0x1cc,0x21f)}
        for a in (0xa02832270,0xa028325b0):
            print("  [Q]",q.words(a,4*15)[1::4],flush=True)
        def press(key):
            tap(key)
            time.sleep(.36)
            s=native_menu.page_state(q,True)
            print("  [NATIVE NAV]",key,s.get("id"),s.get("first"),s.get("selected"),flush=True)
            return s
        if self.v60_mode==6:
            for step in self.plan[2:5]:
                state=view(step.name,step.key,step.page,step.row)
            state=press("right")
            def navigate(p,code,limit):
                nonlocal state
                for _ in range(limit):
                    ensure(state["id"]==p, f"unexpected page {state.get('id')}, expected {p}")
                    row=state["first"]+state["selected"]
                    # The default snapshot returns only the first 16 controls.
                    # Group d starts after the first 25 in the stock list.
                    rows=[i for _,i,draw in menu.children(q,int(state["content"],16)+0xc8,128)
                          if draw==stock.ROW_DRAW]
                    ensure(row<len(rows),f"native row {row}/{len(rows)}")
                    print("  [NATIVE ROW]",row,hex(rows[row]),flush=True)
                    if rows[row]==code:
                        state=press("ok")
                        return
                    state=press("down")
                raise RuntimeError(f"unreachable native row {code:#x}")
            navigate(0x185,0x30f7,12)
            navigate(0x18a,0x3281,25)
            ensure(state["id"]==0x1cc,"Grid Type page not reached")
            shot("11_photo_grid")
            for _ in range(9):
                if state["first"]+state["selected"]==8: break
                state=press("down")
            ensure(state["first"]+state["selected"]==8,"No ninth row")
            shot("12_photo_grid_90")
            state=press("ok")
            ensure(state["id"]==0x18a,"No return to custom settings")
            shot("13_photo_grid_summary")
            self.summary["selected"]=8
            return
        for _ in range(28):
            i=state["selected"]+state["first"]
            if state["rows"][i]==0x2994: break
            state=press("down")
        ensure(state["rows"][i]==0x2994,"Picture Control row not found")
        state=press("ok")
        ensure(state["id"]==0x53,"Picture Control page not reached")
        if not self.no_hif:
            shot("08_photo_pc")
        ensure(controls[0x53][13]==0x2b4f and controls[0x132][14]==0x2efd,
               "Morning moved from native position")
        ensure(q.words(boot.CTRL+0x7e0,2)==[0,0],"Morning callback armed")
        ensure(len(controls[0x1cc])==len(controls[0x21f])==9,"Grid9 not installed")
        self.summary["native_controls"]=controls

    def _run_dev_cold(self, q, stats):
        end = time.monotonic() + 12.0
        while time.monotonic() < end and q.words(boot.CTRL + 0x7C0, 1) != [1]:
            time.sleep(0.1)
        # Both HUDs enabled by SD config. Let the supervisor sample
        # the real guest display state before opening diagnostics.
        time.sleep(2)
        print("  [DU1] page",native_menu.page_state(q,True).get("id"),
              "app",hex(menu.ptr(q.words(0xa0338a9b8,2))),"D",hex(menu.ptr(q.words(0xa02f95438,2))),flush=True)
        if self.shot_prefix=="r3-dev":
            # Offsets from offsetof(V060Runtime,du1.{batt,focal}.paints).
            base=self.port+self.meta["slim"]["v60"]
            ensure((q.words(self.port+self.meta["slim"]["ux"],1)[0] & 96)==96,
                   "unexpected runtime layout or missing HUD config")
            samples={}
            for stamp in range(6):
                samples[stamp]=dict(paints=[q.words(base+i,1)[0] for i in (780,900)],
                                    clock=q.words(0xa02dac928,1)[0],mode=q.words(0xa03d1b184,1)[0],
                                    current_app=hex(menu.ptr(q.words(0xa0338a9b8,2))),
                                    flags=q.words(self.port+self.meta["slim"]["ux"],1)[0],
                                    overrides=q.words(self.port+self.meta["slim"]["ux"]+36,2),
                                    movie=q.words(0xa0351e8e4,1)[0]&255,
                                    du_base=hex(menu.ptr(q.words(0xa02808478,2))))
                time.sleep(.7)
            self.summary["du1"]=samples
            print("[R3] live DU1 counters", samples, flush=True)
            last_paints = samples[5]["paints"]
            ensure(all(p > 0 for p in last_paints),
                   f"not both DU1 overlays painted in LiveView: {last_paints}")
            self.summary["lv_hud_pixels"] = verify_lv_hud_pixels(
                self.scanout,
                self.live,
                self.folder,
                SHOT_DIR / "16_r3_lv_hud_1280x960.png",
                SHOT_DIR / "17_r3_lv_hud_pills_zoom.png",
            )
        tap, view, move = self._nav_helpers(q, stats)
        for step in self.plan[:11]:
            view(step.name, step.key, step.page, step.row)
        s1=q.words(boot.CTRL+0x980,4)
        print(f"  [DEV-AF] active={s1[0]} err={s1[1]} crc={s1[2]:#x} low={s1[3]}",flush=True)
        ensure(s1[:3]==[1,0,0x2ad63642] and s1[3]>=FLOOR+262144, f"dev low-water/activation failed {s1}")
        self.summary["dev_s1"]=s1
        if self.no_hif:
            view("enter-af-f2","right",stock.HELLO,0,0)
            move(stock.HELLO,11,0)
            time.sleep(.5)
            save_960x640(self.scanout,self.live,SHOT_DIR/"30_bh02d_f2.png",self.folder,"bh02d_f2")
            view("back","left",stock.MAIN,0)
            for category,name in ((1,"18_f2_emulora"),(2,"19_f2_viewfinder")):
                move(stock.MAIN,category)
                view(name,"right",stock.HELLO,0,category)
                time.sleep(.6)
                save_960x640(self.scanout,self.live,SHOT_DIR/(name+".png"),self.folder,name)
                view("back","left",stock.MAIN,category)
            move(stock.MAIN,7)
            time.sleep(.6)
            save_960x640(self.scanout,self.live,SHOT_DIR/"20_f2_dev_home.png",self.folder,"f2_home")
            ensure(q.words(0xA03058E28,1)==[8], "no-font fixture must request Chinese")
            move(stock.MAIN,4)
            view("controls-f2","right",stock.HELLO,0,4)
            move(stock.HELLO,1,4)
            tap("ok")
            gate=menu.ptr(q.words(boot.CTRL+0x7a0,2))
            until=time.monotonic()+8
            while time.monotonic()<until and q.words(gate+0x10,1)!=[1]:
                time.sleep(.1)
            ensure(q.words(gate+0x10,1)==[1],"no-font help trigger")
            move(stock.HELLO,2,4)
            view("help-f2","",7,0)
            time.sleep(.6)
            frame=save_960x640(self.scanout,self.live,SHOT_DIR/"31_f2_help.png",self.folder,"help_f2")
            self.summary.update(stock_font_only=True,page7_help_opened=True,help_frame=frame["sha256"])
            return
        if self.shot_prefix=="dev-cold":
            import v060
            hooks={}
            for tag,site,_ in v060.WIND_SITES:
                insn=q.words(site,1)[0]
                target=site+4*((insn & 0x3ffffff)-0x4000000)
                ensure(insn>>26==5 and 0x401f4fa0<=target<0x401f8000,f"wind hook {tag}")
                hooks[tag]=hex(target)
            gate=menu.ptr(q.words(boot.CTRL+0x7a0,2))
            ensure(gate and not menu.ptr(q.words(gate+0x68,2)), "legacy config armed wind")
            move(stock.MAIN,1)
            view("wind-menu","right",stock.HELLO,0,1)
            move(stock.HELLO,8,1)
            tap("ok")
            time.sleep(1.5)
            record=menu.ptr(q.words(gate+0x68,2))
            ensure(0xa00000000<=record<0xa40000000, f"wind trace not armed {record:#x}")
            save_960x640(self.scanout,self.live,SHOT_DIR/"wind_trace.png",self.folder,"wind_trace")
            tap("ok")
            time.sleep(2)
            ensure(menu.ptr(q.words(gate+0x68,2))==record,"wind trace pointer changed")
            self.summary["wind"]=dict(branches=hooks,trace=hex(record),pool=pool(q))
            ensure(pool(q)>=FLOOR,"wind preload Pool 0")
            save_960x640(self.scanout,self.live,SHOT_DIR/"wind_check.png",self.folder,"wind_check")
            view("wind-leave","left",stock.MAIN,1)
        # Verify 8 rows on v060-dev (row 7 = Dev & Diagnostics)
        move(stock.MAIN, 7)
        time.sleep(0.4)
        save_960x640(self.scanout, self.live, SHOT_DIR / "07_v060_dev_home_zh.png", self.folder, "dev_home")
        self.summary["dev_home_8rows"] = True
        view("diagnostics","right",stock.HELLO,0,7)
        time.sleep(0.4)
        save_960x640(self.scanout,self.live,SHOT_DIR/"14_dev_diag.png",self.folder,"diag")
        move(stock.HELLO,13,7)
        time.sleep(0.4)
        save_960x640(self.scanout,self.live,SHOT_DIR/"15_dev_hud.png",self.folder,"hud")
        if self.shot_prefix=="dev-cold":
            move(stock.HELLO,26,7)
            time.sleep(.5)
            save_960x640(self.scanout,self.live,SHOT_DIR/"wind_diag.png",self.folder,"wind_diag")
        telemetry=q.words(boot.CTRL+0x650,4)
        ensure(q.words(boot.CTRL+0x670,1)==[0x52433241] and telemetry[:3]==[1,0,s1[3]],
               f"AF telemetry mismatch {telemetry}")
        self.summary["af_rc2"]=telemetry
        if self.shot_prefix=="r3-dev":
            ensure(any(sum(s["paints"]) for s in self.summary["du1"].values()),
                   "no live DU1 paints; see 15_dev_hud.png before accepting the run")


def build_base_files(profile: str, subject_dir: Path | None) -> tuple[dict, dict]:
    root = ROOT / "build" / profile
    manifest = json.loads((root / "manifest.json").read_bytes())
    ensure(manifest.get("candidate") == "v0.7.0" and manifest.get("version") == "0.7.0" and
           manifest["experimental_no_go"] and not manifest["hardware_target"], "v0.7.0 build required")
    keys = (card.FRAG, card.RECIPE, card.BOOT, card.PORT)
    ensure(not any(k.endswith(("/hello.wlm","/demo.wlm")) for k in manifest["files"]), "WLM in BH-02e")
    files = {k: (root / k).read_bytes() for k in keys}
    files["FENESTRA/FONT_V060.HIF"] = (root / "FENESTRA/FONT_V060.HIF").read_bytes()
    # Chinese LANG.CFG
    lang = struct.pack("<4sII", b"LANG", 1, 4)
    val = struct.pack("<I", 26)
    files["FENESTRA/LANG.CFG"] = lang + struct.pack("<I", zlib.crc32(lang + val) & 0xFFFFFFFF) + val
    # Exercise the actual SD recipes, including the post-gamma resampling.
    for _, name in STOCKS:
        files["FENESTRA/EMULORA/"+name]=(root/"FENESTRA/EMULORA"/name).read_bytes()
    if subject_dir is not None:
        for rel in (
            "FURRYKON/AF.CFG",
            "FENESTRA/SUBJECT/S01.ZSP", "FENESTRA/SUBJECT/S01.RNK", "FENESTRA/SUBJECT/S01.CRC",
            "FENESTRA/SUBJECT/S02.ZSP", "FENESTRA/SUBJECT/S02.RNK", "FENESTRA/SUBJECT/S02.CRC",
        ):
            p = subject_dir / rel
            if p.is_file():
                files[rel] = p.read_bytes()
    for key in keys:
        ensure(sha(files[key]) == manifest["files"][key]["sha256"],f"stale {key}")
    sd=json.loads((root / "sd-assets.json").read_bytes())
    for key,entry in sd["files"].items():
        if "FENESTRA/"+key in files:
            ensure(sha(files["FENESTRA/"+key])==entry["sha256"],f"stale staged {key}")
    return manifest, files


def run_one(args, profile: str, mode: int, name: str, include_subjects: bool, reuse_disk=None):
    print(f"\n================ QEMU E2E: {profile} / {name} (mode={mode}) ================", flush=True)
    manifest, files = build_base_files(profile, args.subject_dir if include_subjects else None)
    if name in ("r1-normal","r1-low","r3-swap","r3-dev"):
        # Boot the exact handoff card, without the UI fixture's LANG.CFG.
        sd={p.relative_to(args.subject_dir).as_posix():p.read_bytes()
            for dirname in ("FENESTRA","FURRYKON")
            for p in (args.subject_dir/dirname).rglob("*") if p.is_file()}
        ensure(len(sd)==22 and all(sd.get(k)==v for k,v in files.items()
               if k not in (card.FRAG,card.RECIPE,"FENESTRA/LANG.CFG")), "stale Dev card")
        files={**sd,card.FRAG:files[card.FRAG],card.RECIPE:files[card.RECIPE]}
    if name in ("dev-stock-font","native-stock-font"):
        del files["FENESTRA/FONT_V060.HIF"]
    def with_crc(payload):
        return payload+struct.pack("<I",zlib.crc32(payload)&0xffffffff)
    if mode==1:
        # RC2 media with the old audio selector at 8 and a nondefault entry.
        files["FENESTRA/V060.CFG"]=with_crc(struct.pack("<4sIB3xB3x",b"KV60",1,2,8))
    if mode==10:
        files["FENESTRA/UX.CFG"]=with_crc(struct.pack("<4sII16x",b"UX62",2,4))
    if mode in (4,5,6):
        files["FENESTRA/UX.CFG"]=with_crc(struct.pack("<4sII16x",b"UX62",2,100 if name=="r3-dev" else 96 if mode==4 else 4))
        files["FENESTRA/V060.CFG"]=with_crc(struct.pack("<4sI5xBBB",b"KV60",3 if name=="film-shortcut" else 1,mode==4 or name=="film-shortcut",mode!=4,0))
    if name=="dev-cold":
        from wind_test_wav import pair, motor
        for part, data in pair(motor()).items():
            files["FENESTRA/EMULORA/"+part]=data
    run_args = argparse.Namespace(
        p0=args.p0, li=args.li, qemu=args.qemu, lab=args.lab,
        profile=profile, m1_profile=profile, case=name,
        mode="full", seconds=240, settle=4,
        cfexpress=args.cfexpress, observe=False, menu=False, ui_fixture=False, gui_shim=False,
        blank_nand=False, debug=False, single=True, abstract_sockets=True,
        no_accel=True, extra=0, hold_ms=240, scratch=tempfile.gettempdir(),
        out=Path(tempfile.mkdtemp(prefix=f"v060-{name}-")),
        m1_build=ROOT / "build" / profile,
        m2_inputs=lambda _: dict(files),
        fk_digest=sha(files[card.PORT]),
        replay=reuse_disk is not None,
    )
    trial = V060Trial(run_args, manifest, files, mode, name)
    created_disk = {}

    def make_card(tmp, volumes, m):
        if reuse_disk is None:
            disk, extents = m2_exfat.make(run_args.out, volumes, "full")
            created_disk["card"] = (disk, extents)
        else:
            disk, extents = reuse_disk
        if mode in (2, 7, 3):
            # The next ZCFG save can reuse the seed cluster for AF.BAK.
            # Check the live directory entry below, leaving every immutable
            # file in boot.run's original-sector readback.
            del volumes["FURRYKON/AF.CFG"]
        return disk, extents

    d = boot.run(run_args, display=trial, stats_class=zsp.Trace, make_card=make_card)
    print("  [BOOT-RES]", {k: d.get(k) for k in ("code", "completed", "drained", "li_units",
                                               "shell_banner", "first_rtos_fault", "stops",
                                               "monitor_errors", "wall_seconds")}, flush=True)
    ensure(d["completed"] and d["drained"] and not d["code"] and not d["monitor_errors"] and
           not d["first_rtos_fault"] and not d["stops"] and d["data_readback"] and
           d["li_units"] == 13369 and d["shell_banner"], f"QEMU guest fault in {name}")

    def unwrap_zcfg(raw: bytes, label: str) -> bytes:
        ensure(len(raw) >= 40 and raw[:4] == b"ZCFG", f"{label}: missing ZCFG header ({len(raw)} B)")
        ver, flags, plen, seq, mgen = struct.unpack_from("<HHIII", raw, 4)
        crc = struct.unpack_from("<I", raw, 36)[0]
        ensure(ver == 1 and plen == len(raw) - 40 and seq >= 1, f"{label}: bad ZCFG meta v={ver} plen={plen} seq={seq}")
        calc = zlib.crc32(raw[:36] + raw[40:]) & 0xFFFFFFFF
        ensure(calc == crc, f"{label}: ZCFG CRC mismatch {calc:#x} != {crc:#x}")
        return raw[40:]

    disk_path = reuse_disk[0] if reuse_disk is not None else created_disk["card"][0]
    if name=="dev-cold":
        saved=unwrap_zcfg(read_exfat_fenestra_files(disk_path)["V060.CFG"], "V060.CFG")
        ensure(len(saved)==20 and saved[:8]==struct.pack("<4sI",b"KV60",3) and
               saved[12]==2 and saved==with_crc(saved[:16]), "wind settings CRC or migration")
        trial.summary["wind"]["config"]=saved.hex()
    if name=="film-shortcut":
        cfg = unwrap_zcfg(read_exfat_fenestra_files(disk_path).get("EMULORA.CFG", b""), "EMULORA.CFG")
        expect = with_crc(struct.pack("<4sIIII", b"EM52", 2, 4, 0x2011,
                                      zlib.crc32(b"02_Portra400.2A")))
        ensure(cfg==expect, f"EM52 readback {cfg.hex()} != {expect.hex()}")
        trial.summary["film_cfg"]=cfg.hex()
    if mode == 1:
        # Verify UX.CFG v2 (32 B) and V060.CFG (20 B) written cleanly on exFAT (ZCFG wrapped)!
        fen_files = read_exfat_fenestra_files(disk_path)
        print("  [EXFAT] FENESTRA files:", {k: len(v) for k, v in fen_files.items()}, flush=True)
        ux_raw = unwrap_zcfg(fen_files.get("UX.CFG", b""), "UX.CFG")
        ensure(len(ux_raw) == 32, f"missing 32B UX.CFG v2: {len(ux_raw)}")
        ensure(ux_raw[:4] == b"UX62" and ux_raw[12] == 1 and ux_raw[15]==0, "UX.CFG v2 usb_c_unlock mismatch")
        ex = unwrap_zcfg(fen_files.get("V060.CFG", b""), "V060.CFG")
        ensure(len(ex) == 20, f"missing 20B V060.CFG: {len(ex)}")
        ensure(ex[8]==1 and ex[12]==0 and ex[13:16]==bytes((0,0,1)) and
               struct.unpack_from("<I",ex,16)[0]==zlib.crc32(ex[:16]),"retired audio byte or CFG drift")
        trial.summary["exfat_ux_cfg_bytes"] = len(fen_files["UX.CFG"])
        trial.summary["exfat_v060_cfg_bytes"] = len(fen_files["V060.CFG"])
    if mode==6:
        cfg=unwrap_zcfg(read_exfat_fenestra_files(disk_path).get("GRID9.CFG",b""), "GRID9.CFG")
        print("  [GRID9] SD selection",cfg.hex(),flush=True)
        ensure(len(cfg)==16 and struct.unpack_from("<II",cfg)==(1,8) and
               zlib.crc32(cfg[:12])==struct.unpack_from("<I",cfg,12)[0],"GRID9 persistence")
    if mode==8:
        cfg=zsp.read_cfg(disk_path,"AF",16).get("AF.CFG",b"")
        ensure(cfg==files["FURRYKON/AF.CFG"] and cfg,"cold failure modified AF.CFG")
        trial.summary["af_cfg"]=cfg.hex()
    if mode in (2,7,3):
        raw=zsp.read_cfg(disk_path,"AF",56).get("AF.CFG",b"")
        cfg=unwrap_zcfg(raw, "AF.CFG")
        flags, plen, seq, gen=struct.unpack_from("<HIII",raw,6)
        ensure(flags==3 and plen==16 and seq==(1 if mode==2 else 2) and gen and any(raw[20:36]),
               f"bad AF ZCFG binding or sequence: {raw[:36].hex()}")
        trial.summary["af_zcfg"]={"flags":flags,"seq":seq,"generation":gen}
        want=2 if mode==2 else 1
        print("  [EXFAT] AF.CFG after online swap:",cfg.hex(),flush=True)
        original=files["FURRYKON/AF.CFG"]
        ensure(len(cfg)==16 and cfg[:8]==original[:8] and cfg[8]==want and
               cfg[9:12]==original[9:12] and zlib.crc32(cfg[:12])==int.from_bytes(cfg[12:],"little"),
               f"deferred slot {want} or options not durable: {cfg.hex()}")
        trial.summary["af_cfg"]=cfg.hex()
    print(f"PASS {profile} / {name}", flush=True)
    return trial.summary, created_disk.get("card")


def main() -> int:
    cli = argparse.ArgumentParser()
    for name, env in (("p0", "Z5II_P0"), ("li", "LI"), ("qemu", "QEMU"), ("lab", "LAB"), ("subject-dir", "SB_DUAL")):
        cli.add_argument("--" + name, type=Path, default=Path(os.environ[env]) if os.environ.get(env) else None)
    cli.add_argument("--cfexpress",action="store_true")
    cli.add_argument("--only", choices=("all", "ui", "af", "dev", "native", "grid", "nofont", "low", "native-f2", "r1", "r3", "r3-dev", "r3-swap", "film"), default="all")
    args = cli.parse_args()
    for req in ("p0", "li", "qemu", "lab", "subject_dir"):
        if req=="subject_dir" and args.only=="film":
            continue
        ensure(getattr(args, req) is not None, f"missing required path argument/env: {req}")

    results = {}
    global SHOT_DIR
    if args.only=="film":
        SHOT_DIR = ROOT / "build" / "qemu_shots_w2_pcui"
        results["film"],_=run_one(args,"v060-dev",5,"film-shortcut",False)
    if args.only.startswith("r3"):
        SHOT_DIR = ROOT / "build" / "qemu_shots_r3"
        SHOT_DIR.mkdir(parents=True,exist_ok=True)
        if args.only!="r3-dev":
            results["swap"],_=run_one(args,"v060-dev",10,"r3-swap",True)
        if args.only!="r3-swap":
            results["dev"],_=run_one(args,"v060-dev",4,"r3-dev",True)
    if args.only=="r1":
        results["normal"],_=run_one(args,"v060-dev",9,"r1-normal",True)
        results["low"],_=run_one(args,"v060-dev",8,"r1-low",True)
    if args.only in ("all", "ui"):
        results["v060_release_ui_help_eject"], _ = run_one(args, "v060-release", 1, "ui-help-eject", True)
    if args.only in ("all", "af"):
        results["v060_release_af_early"], af_disk = run_one(args, "v060-release", 2, "af-early", True)
        results["v060_release_af_zsb1_deferred"], _ = run_one(args, "v060-release", 7, "af-zsb1-deferred", True, reuse_disk=af_disk)
        results["v060_release_af_deferred_reboot"], _ = run_one(args, "v060-release", 3, "af-deferred-reboot", True, reuse_disk=af_disk)
    if args.only in ("all", "dev"):
        results["v060_dev_cold"], _ = run_one(args, "v060-dev", 4, "dev-cold", True)

    if args.only in ("all","native"):
        results["v060_native"],_=run_one(args,"v060-release",5,"native",False)
    if args.only in ("all","native-f2"):
        results["v060_native_f2"],_=run_one(args,"v060-release",5,"native-stock-font",False)
    if args.only in ("all","grid"):
        results["v060_grid"],_=run_one(args,"v060-release",6,"grid",False)
    if args.only in ("all","low"):
        results["v060_low"],_=run_one(args,"v060-release",8,"low-boot",True)
    if args.only in ("all","nofont"):
        results["v060_dev_f2"],_=run_one(args,"v060-dev",4,"dev-stock-font",True)
    out_json = SHOT_DIR / f"v060_qemu_e2e_{args.only}_summary.json"
    SHOT_DIR.mkdir(parents=True, exist_ok=True)
    out_json.write_text(json.dumps(results, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(f"\n=== ALL REQUESTED REAL P0+LI QEMU E2E SUITES PASSED ({out_json}) ===", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
