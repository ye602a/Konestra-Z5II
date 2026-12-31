#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Run the C120 eye pipeline from both installed v6 plugins and their DDR Ports."""
from collections import Counter
import json
import os
from pathlib import Path
import struct

from unicorn import UC_HOOK_CODE, UC_PROT_EXEC, UC_PROT_READ
from m1_arm64 import Uc, UC_ARCH_ARM64, UC_MODE_ARM, PC, SP, LR, X0, require, pack
from m5a_arm64 import R, CTL, GATE, BH, STACK, END, ON, AF, REGS
from v052_arm64 import geometry, native_frames
import m5a_build
import v060

ROOT = Path(__file__).resolve().parents[1]
DDR = 0xa17800000
SCRIPTS = ROOT / "port-z5ii/e7_af_bh02d/bh02d_rfc_v02_test_vectors.json"


def eye(x, y=100, w=10, h=10, rank=960):
    return x, y, w, h, rank


def trial(profile, stock):
    folder = ROOT / "build" / profile
    manifest = json.loads((folder / "manifest.json").read_bytes())
    recipe = json.loads((folder / "qemu/recipe.json").read_bytes())
    plugin = (folder / (profile + ".zplugin")).read_bytes()
    image, info = pack.replay_saplugin_v6(plugin, stock)
    require(info["touched_phys_nor_units"] == v060.UNITS[profile], "unexpected unit set")
    require(image == pack.materialize(stock, (folder / "qemu/loader.fragment").read_bytes(),
                                      recipe, profile), "QEMU vs plugin mismatch")
    name = "FENESTRA/PORTS/P_D6280B.BIN"
    port = (folder / name).read_bytes()
    require(pack.sha256_hex(port) == manifest["files"][name]["sha256"], "DDR Port drift")
    rx, rw_file, rw, size, n = struct.unpack_from("<5I", port, 80)
    require(size == rx + rw_file and rw_file <= rw and size + 4*n == len(port), "PIE header")
    data = bytearray(port[:size])
    for (off,) in struct.iter_unpack("<I", port[size:]):
        require(off % 8 == 0 and off + 8 <= size, "PIE relocation")
        struct.pack_into("<Q", data, off, DDR + struct.unpack_from("<Q", data, off)[0])
    meta = manifest["port"]
    addr = {k: DDR + v for k, v in {**meta["af"], **meta["slim"]}.items()}
    print(profile, "plugin", pack.sha256_hex(plugin), "Port", pack.sha256_hex(port))
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    for base, length in ((pack.EG_BASE_VA, len(image)), (DDR, rx+rw), (R, 0x10000),
                         (0xa00000000, 0x5000000), (END, 0x900000)):
        u.mem_map(base, (length + 4095) & ~4095)
    u.mem_write(pack.EG_BASE_VA, image)
    u.mem_protect(v060.BASE, 0xf000, UC_PROT_READ | UC_PROT_EXEC)
    u.mem_write(DDR, bytes(data))
    u.mem_protect(DDR, rx, UC_PROT_READ | UC_PROT_EXEC)
    init = 0x4498b000 - pack.EG_BASE_VA
    u.mem_write(0xa02808000, stock[init:init+0x3c6000])

    def put(p, value, n=4):
        u.mem_write(p, value.to_bytes(n, "little"))

    def get(p, n=4):
        return int.from_bytes(u.mem_read(p, n), "little")

    def invoke(pc, regs=None, end=END, sp=STACK):
        for i in range(30):
            u.reg_write(REGS[i], (regs or {}).get(i, 0))
        u.reg_write(LR, END)
        u.reg_write(SP, sp)
        u.emu_start(pc, end, count=1000000)
        require(u.reg_read(PC) == end, (hex(pc), hex(u.reg_read(PC)), hex(end)))
        return u.reg_read(X0)

    def hook(pc, call):
        return u.hook_add(UC_HOOK_CODE, lambda *unused: call(), begin=pc, end=pc)

    # Mirror the boot-published resident and translation response. Never
    # replace the AP, row builder, AF dispatch, BH-02d or BH-02e instructions.
    for ptr, value in ((CTL+40, CTL), (CTL+0x780, R), (CTL+0x788, addr["af_dispatch"]),
                       (R+0x80, 0x144534b46), (R+0xc8, R), (R+0x2840, 0x141355352),
                       (R+0x2848, 0x0520000100003ad8), (addr["alias"], CTL),
                       (addr["af_owner"], R), (GATE, ON)):
        put(ptr, value, 8)
    for ptr, value in ((CTL+28, 3), (R+0x304, 0x44534b46), (addr["slim"]+4, 1),
                       (addr["af_advanced"], 1), (addr["af_options"], 3)):
        put(ptr, value)
    par = recipe["v052"]["checked"] + 28

    def translation():
        u.reg_write(X0 + 12, R)
        u.reg_write(PC, par + 4)

    hook(par, translation)
    hits = Counter()
    for pc in (v060.BH02E_ENTRY, 0x40fd5d58, addr["af_dispatch"]):
        hook(pc, lambda pc=pc: hits.update([pc]))
    for i, pc in enumerate(m5a_build.AF):
        target = pack.encode_arm64_b(pc, 0x401f2800 + 4*i)
        require(get(pc) == (target | (0x80000000 if i in (1, 2) else 0)), "AF vector moved")

    # Snapshot the actual live register set on every invocation.
    saved = []
    hook(v060.BH02E_ENTRY, lambda: saved.append(tuple(map(u.reg_read, REGS))))
    hook(v060.BH02E_RESUME,
         lambda: require(saved.pop() == tuple(map(u.reg_read, REGS)), "GPR/SP/NZCV clobber"))

    # The only transient hook added by the R228 frame driver is the clock.
    timers = []

    def clock(pc, fn):
        if timers:
            u.hook_del(timers.pop())
        timers.append(hook(pc, fn))

    env = u, put, get, invoke, clock
    probe = addr["af_probe"]
    u.mem_write(probe, struct.pack("<4I", 0, 1, 1, 0))
    geometry(*env)
    counters = struct.unpack("<30I", u.mem_read(probe+16, 120))
    require(counters[12:24] == (6, 6, 6, 4, 4, 3, 1, 1, 0, 2, 6, 0), ("R228 BHP1", counters))
    require(hits[v060.BH02E_ENTRY] == hits[0x40fd5d58] == 6 and
            hits[addr["af_dispatch"]] > 6, "R228 did not execute linked AF")
    geometry(*env, fallback=True)
    require(get(probe+16+20*4) == 1, "missing R228 fallback counter")
    print("PASS R228 BHP1 counters and fallback")
    stop = hook(0x40fd5d58, u.emu_stop)
    for p, off, on in ((addr["af_options"], 2, 3), (addr["af_advanced"], 0, 1), (CTL+4, 4, 0)):
        put(p, off)
        before = hits[v060.BH02E_ENTRY]
        invoke(0x40fc7934, end=0x40fd5d58)
        require(u.reg_read(LR) == 0x40fc7938 and hits[v060.BH02E_ENTRY] == before and
                get(GATE, 8) == ON, "stock AP passthrough")
        put(p, on)
    u.hook_del(stop)
    u.ctl_flush_tb()
    print("PASS all nine AF vectors and stock AP passthrough (OFF, basic, eject)")

    def frames():
        return native_frames(*env)

    put(addr["af_options"], 2)
    before = hits[v060.BH02E_ENTRY]
    require(frames()([eye(80), eye(82)])[1] == [0, 1, 2] and hits[v060.BH02E_ENTRY] == before,
            "OFF must preserve both stock rows")
    put(addr["af_options"], 3)
    scenarios(env, frames, addr["af_options"], hook)

    for name, boxes, expected in (
        ("15.5s", [eye(104, 96, 28, 26), eye(103, 108, 28, 26)], [0, 1]),
        ("17.5s", [eye(104, 98, 30, 28), eye(103, 100, 30, 28)], [0, 1]),
        ("19.5s", [eye(85, 100, 20, 18), eye(89, 100, 20, 18)], [0, 1]),
        ("horizontal", [eye(80), eye(83)], [0, 1]),
        ("vertical", [eye(80), eye(80, 104)], [0, 1]),
        ("diagonal", [eye(80), eye(82, 102)], [0, 1]),
        ("nested", [eye(80), eye(81, 101, 6, 6)], [0, 1]),
        ("same center", [eye(80), eye(80)], [0, 1]),
        ("half", [eye(80), eye(85)], [0, 1]),
        ("below half", [eye(80), eye(86)], [0, 1, 2]),
        ("near", [eye(80), eye(88)], [0, 1, 2]),
        ("tilt", [eye(100, 85), eye(100, 115)], [0, 1, 2]),
        ("higher rank", [eye(80, rank=950), eye(82)], [0, 2]),
        ("triple", [eye(80), eye(82, 101, rank=955), eye(128, rank=950)], [0, 1, 3]),
    ):
        before = hits[v060.BH02E_ENTRY]
        x, rows = frames()(boxes)
        require(rows == expected and hits[v060.BH02E_ENTRY] == before + 1, (name, x, rows))
        require(get(BH+36) == int(name in ("below half", "near", "triple")), (name, "pair publication"))
        if name == "higher rank":
            require(x == 82, "higher-ranked eye lost")
        print("PASS", name, rows, x)

    cycle = frames()
    both = [eye(80), eye(128)]
    result = [cycle(b)[0] for b in [both] + [[eye(128), eye(129, 101)]]*4 + [both]]
    require(result == [80, 80, 80, 80, 128, 128], ("S9 duplicate dropout", result))
    print("PASS S9", result)
    require(not saved, "bridge failed to resume")
    print("PASS native register preservation across", hits[v060.BH02E_ENTRY], "BH-02e calls")


def scenarios(env, frames, options, hook):
    u, put, get, invoke, _ = env
    cases = json.loads(SCRIPTS.read_bytes())["scenarios"]

    # S1 uses the native extent table/CSEL and admission branch. Supply the
    # recorded post-ROI dimensions, without emulating the upstream detector.
    accept, reject = 0x40fc4864, 0x40fc48a8
    stops = [hook(pc, u.emu_stop) for pc in (accept, reject)]
    for opt, limit, key in ((2, 8, "expected_admit_stock_extent_8"),
                            (3, 2, "expected_admit_patched_extent_2")):
        put(options, opt)
        put(STACK+0xb0, 0x20024000, 8)
        invoke(0x40fc453c, {8: 6, 4: 12}, 0x40fc45dc)
        extent = u.reg_read(REGS[7])
        require(extent == limit, "S1 extent gate")
        for c in cases[0]["cases"]:
            u.mem_write(STACK+0x100, struct.pack("<II", *c["common_plane_post_trim_wh"]))
            invoke(0x40fc4834, {0: cases[0]["rank_threshold_search"], 7: extent,
                                16: STACK+0x114, 18: c["rank"]}, accept if c[key] else reject)
    for h in stops:
        u.hook_del(h)
    print("PASS S1 small-eye admission OFF/ON")

    def history(offset):
        return get(get(BH+0x28, 8) + offset)

    # S2/S3/S8. Native rows include the previously tracked eye at index 0.
    # A no-pick RFC result means retaining that eye during the guard period.
    for n in (2, 3, 8):
        cycle = frames()
        selected = 0
        xs = []
        for step in cases[n-1]["steps"]:
            candidates = step["candidates"]
            x, y, width, _ = candidates[0]["cxcywh"]
            heads = [c for c in candidates if c["part"] == 1]
            second = (*heads[1]["cxcywh"], heads[1]["score"]) if len(heads) == 2 else None
            boxes = [(*c["cxcywh"], c["score"]) for c in candidates if c["part"] == 2]
            actual, rows = cycle(boxes, x, width, step["timestamp_us"], y, second)
            idx = step["expected_pick"]["primary"]
            expected = xs[-1] if idx == 65535 else candidates[idx]["cxcywh"][0]
            require(actual == expected, (n, actual, expected))
            # A second head can become the latest publisher. Continue to
            # inspect the selected head's own side, even during a dropout.
            if not selected:
                selected = get(BH+0x28, 8)
                require(BH <= selected < BH+4096, "selected history")
            xs.append(actual)
            if "expected_state" in step:
                state = step["expected_state"]
                require(get(BH+0x60) == state["opposite_count"] and
                        get(selected+0x20) == state["active_side"], (n, "guard", state))
            if second:
                require(rows == list(range(len(boxes)+1)), "S8 lost second head rows")
                parents = [get(BH+0xd00+24*j, 8) for j in rows[1:]]
                require(parents[-1] == parents[-2] != parents[0] and all(parents), "S8 parent scope")
        print(f"PASS S{n}", xs)

    cycle = frames()
    cycle([eye(80, 120), eye(128, 120)], 100, head_y=128)
    pan = cases[3]["trajectory_k_1_to_8"]
    for x, target in zip(pan["expected_head_cx"], pan["expected_primary_cx"], strict=True):
        require(cycle([eye(target, 120)], x, head_y=128)[0] == target and not get(BH+0x60),
                "S4 pan")
    print("PASS S4 eight pan steps")

    for c in cases[4]["subcases"]:
        cycle = frames()
        pair = [eye(c["left_x"]), eye(c["right_x"])]
        cycle(pair, 101, stamp=500000)
        for t in c.get("timestamps_us", [dict(elapsed_us=0, expected_active_side=1)]):
            x, _ = cycle(pair, c["head_x"], stamp=600000+t["elapsed_us"])
            require(x == pair[t["expected_active_side"]-1][0], ("S5 dominance", t, x))
        if "expected_timer_started" in c:
            require(bool(history(0x28)) == c["expected_timer_started"], "S5 ratio equality")
    print("PASS S5 strict 1.8x, 399999/400000/400001 us")

    for c in cases[5]["subcases"]:
        cycle = frames()
        cycle([eye(80), eye(128)], 100)
        put(BH+0xffc, 0)  # Invalidate the first pair's reference head.
        x, _ = cycle([eye(120)], 100, c["W_head"])
        require(x == (120 if c["expected_decision"] == "ACCEPT_SAME_SIDE" else 80)
                and get(BH+0x60) == c["expected_opposite_count"], ("S6 distance", c))
    print("PASS S6 fallback width 64/63")

    cycle = frames()
    pair = [eye(80), eye(128)]

    def manual(action, expected):
        put(AF+0x138, int(action != 0), 1)
        if action:
            invoke(0x410d5a04, {25: AF, 8: action}, 0x410d5a08)
        require(cycle(pair, 104)[0] == expected and history(0x18) == action, "S7 manual state")

    require(cycle(pair, 104)[0] == 80, "S7 initial eye")
    manual(2, 128)
    # Selection is consumed after the association stage. Confirm the next
    # pair binds the newly selected right eye to the native tracker.
    require(cycle(pair, 104)[0] == 128, "S7 confirm")
    for count in (1, 2, 3, 0):
        x, _ = cycle([eye(80)], 104)
        require(x == (128 if count else 80) and get(BH+0x60) == count and history(0x18) == 2,
                ("S7 hold/release", x, count))
    require(cycle(pair, 104)[0] == 128, "S7 manual lock recovery")
    manual(1, 80)
    manual(0, 80)
    print("PASS S7 next, four-frame occlusion, recovery, previous and cancel")


if __name__ == "__main__":
    eg = pack.load_stock_eg(Path(os.environ["Z5II_P0"]))
    for p in (v060.RELEASE, v060.DEV):
        trial(p, eg)
