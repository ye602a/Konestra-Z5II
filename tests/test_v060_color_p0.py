# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Replay built 24U trampolines and linked Dev Port in C120. No hardware I/O.

Usage: Z5II_P0=... python tests/test_v060_color_p0.py build/v060-dev/final build/r4b_2a
"""
import hashlib
import json
import os
from pathlib import Path
import struct
import sys

from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_UNMAPPED
from unicorn.arm64_const import UC_ARM64_REG_X0 as X, UC_ARM64_REG_SP as SP
from unicorn.arm64_const import UC_ARM64_REG_X30 as LR, UC_ARM64_REG_PC as PC

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"host"))
import build_m1_zplugin as pkg
import pack_emulora_2a as codec

DDR, CORE, CTRL = 0x10000000, 0x10080000, 0x401ff000
STACK, STOP = 0x10180000, 0x101ff000
FLAGS = (1, 3, 5, 7, 9, 11, 14, 15, 16)
OFF = (0x40, 0xc0, 0x140, 0x1c0, 0x240, 0x2c0, 0x9de, 0xa60, 0xae2)
DST = (0x3040, 0x30c0, 0x3140, 0x31c0, 0x3240, 0x32c0, 0x4000, 0x4084, 0x4108)
FLAGS0 = (0, 2, 4, 6, 8, 10)
OFF0 = (0x00, 0x80, 0x100, 0x180, 0x200, 0x280)
DST0 = (0x3000, 0x3080, 0x3100, 0x3180, 0x3200, 0x3280)
SITES = (0x40e4d89c, 0x40e4f348, 0x40e4f490)


def callback(port, arm):
    # Locate the real address passed to v050_arm (or its v060_arm_slot wrapper) for slot 7E8.
    cs = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    rx = struct.unpack_from("<I", port, 80)[0]
    def is_arm_callee(dst):
        if dst == arm:
            return True
        if not (16 <= dst < rx - 4):
            return False
        for j in range(dst, min(dst + 64, rx), 4):
            w = struct.unpack_from("<I", port, j)[0]
            rel = ((arm - j) // 4) & 0x3ffffff
            if w in (0x94000000 | rel, 0x14000000 | rel):
                return True
            if w == 0xd65f03c0:
                break
        return False
    for i in range(16, rx, 4):
        word = struct.unpack_from("<I", port, i)[0]
        if (word >> 26) == 0x25:
            imm = word & 0x3ffffff
            if imm & 0x2000000:
                imm -= 0x4000000
            if is_arm_callee(i + imm * 4):
                before = list(cs.disasm(port[i-16:i], i-16))
                if before and before[-1].op_str.endswith(", #0x7e8"):
                    return next(int(k.op_str.split("#")[1], 16) for k in before
                                if k.mnemonic == "adr" and k.op_str.startswith("x1,"))
    raise ValueError("missing E1 callback")


def replay(folder, films, baseline=False):
    stock = pkg.load_stock_eg(Path(os.environ["Z5II_P0"]))
    plugin = (folder/"v060-dev.zplugin").read_bytes()
    image, info = pkg.replay_saplugin_v6(plugin, stock)
    if not (info["touched_phys_nor_units"] == pkg.PROFILES["v060-dev"]):
        raise AssertionError('info["touched_phys_nor_units"] == pkg.PROFILES["v060-dev"]')
    if not (len(info["touched_phys_nor_units"]) == 24):
        raise AssertionError('len(info["touched_phys_nor_units"]) == 24')
    for unit in (29, 83):
        start = (unit << 16)-pkg.EG_OFFSET
        if not (image[start:start+65536] == stock[start:start+65536]):
            raise AssertionError('image[start:start+65536] == stock[start:start+65536]')
    meta = json.loads((folder/"manifest.json").read_bytes())
    symbols = meta["port"]["slim"]
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    for va, n in ((pkg.EG_BASE_VA, (len(image)+4095)&~4095), (DDR, 0x200000),
                  (0xa02000000, 0x3000000), (0x15100000, 0x80000), (0xa1b6a0000, 0x20000)):
        u.mem_map(va, n)
    u.mem_write(pkg.EG_BASE_VA, image)
    # Initialized data in C120 starts at 42183000, including the
    # D900 job-layout switch table at A02AF4B90.
    start = 0x42183000+0x2000000-pkg.EG_BASE_VA
    u.mem_write(0xa02000000, stock[start:])
    def put(addr, val, fmt="I"):
        u.mem_write(addr, struct.pack("<"+fmt, val))

    def run(site, *args):
        for i, a in enumerate(args):
            u.reg_write(X+i, a)
        u.reg_write(SP, STACK)
        u.reg_write(LR, STOP)
        try:
            u.emu_start(site, STOP, count=300000)
        except Exception as exc:
            raise RuntimeError(f"PC={u.reg_read(PC):x} LR={u.reg_read(LR):x}") from exc
        if not (u.reg_read(PC) == STOP and u.reg_read(SP) == STACK):
            raise AssertionError(hex(u.reg_read(PC)))

    # Resolve the same relocations and Core import table as the packaged loader.
    port = (folder/"FENESTRA/PORTS/P_D6280B.BIN").read_bytes()
    if not (hashlib.sha256(port).hexdigest() == meta["files"]["FENESTRA/PORTS/P_D6280B.BIN"]["sha256"]):
        raise AssertionError('hashlib.sha256(port).hexdigest() == meta["files"]["FENESTRA/PORTS/P_D6280B.BIN"]["sha256"]')
    core = (folder/"FENESTRA/BOOT.BIN").read_bytes()
    size = struct.unpack_from("<I", port, 92)[0]
    u.mem_write(DDR, port[:size])
    for off, in struct.iter_unpack("<I", port[size:]):
        put(DDR+off, DDR+struct.unpack_from("<Q", port, off)[0], "Q")
    u.mem_write(CORE, core[:struct.unpack_from("<I", core, 40)[0]])
    n, ids, slots = struct.unpack_from("<3I", port, 100)
    for j in range(n):
        pos = core.index(port[ids+j*8:ids+j*8+8])
        put(DDR+slots+j*8, CORE+48+struct.unpack_from("<Q", core, pos+8)[0], "Q")
    for name, offset in (("gate", 4), ("alias", 0)):
        put(DDR+symbols[name], CTRL+offset, "Q")
    put(DDR+symbols["slim"]+4, 1)
    put(CTRL+28, 3)
    hook = DDR+callback(port, symbols["v050_arm"])
    put(CTRL+0x7e8, hook, "Q")
    put(CTRL+0x770, DDR+symbols["ux_route"], "Q")
    ux, em = DDR+symbols["ux"], DDR+symbols["em"]
    put(ux+12, 1)
    put(em+4, 1)
    film = (films/"01_Velvia100.2A").read_bytes()
    codec.validate(film)
    u.mem_write(ux+64, film[12:])
    unit = [struct.pack("<32H", *([256 if j in (0, 3) else 0]*32)) for j in range(6)]
    unit += [struct.pack("<65H", *codec.NEUTRAL)]*3
    target = [film[32+64*i:96+64*i] for i in range(6)]
    target += [film[416+130*i:546+130*i] for i in range(3)]
    trace = []
    masks = []
    def visit(cpu, pc, length, unused):
        if pc in (0x401f4800+20, 0x401f8180+20):
            cpu.reg_write(X+17, 0xa10000000)
            cpu.reg_write(PC, pc+4)
        elif pc == 0x40ca32e8:
            masks.append(cpu.reg_read(X+21))
        elif pc in services:
            cpu.reg_write(X, services[pc])
            cpu.reg_write(PC, cpu.reg_read(LR))
        else:
            trace.append(pc)

    # Model RTOS lock, cache maintenance, device power, event and IRQ completion.
    services = {0x40d31238: 0, 0x40d311e4: 0, 0x40d30c4c: 0, 0x40c0ebf0: 0,
                0x40c0de58: 0, 0x40d3191c: 1, 0x40d30f4c: 0, 0x40c01398: 0,
                0x40d30fe8: 1, 0x40d318e4: 0}
    # Execute the original pre-pack too. Verify the normal +13C choice
    # before forcing the direct branch for explicit MMIO coverage.
    def descriptor(cpu, pc, length, unused):
        ptr = cpu.reg_read(X+1)
        if not (cpu.mem_read(ptr+0x13c, 4) == struct.pack("<I", 1)):
            raise AssertionError('cpu.mem_read(ptr+0x13c, 4) == struct.pack("<I", 1)')
        put(ptr+0x13c, selector)
    u.hook_add(UC_HOOK_CODE, descriptor, None, 0x40ca2048, 0x40ca2048)
    for site in (*services, *SITES, hook, DDR+symbols["ux_route"], 0x401f4814,
                 0x401f8194, 0x40e4ddf0, 0x40e4fe50, 0x40ca2048, 0x40ca2974, 0x40ca32e8):
        u.hook_add(UC_HOOK_CODE, visit, None, site, site)

    def stats():
        run(DDR+symbols["ux_preview_stats"], DDR+0x110000)
        return struct.unpack("<5I", u.mem_read(DDR+0x110000, 20))

    if not (stats()[3] == 2):
        raise AssertionError('stats()[3] == 2')  # OFF is synthesized even without a reject.
    job, ctx, meta = 0xa04020000, 0xa04000000, 0xa04004000
    def unmapped(cpu, access, addr, size, value, data):
        print("unmapped access", hex(addr), "at", hex(cpu.reg_read(PC)))
        return False
    u.hook_add(UC_HOOK_MEM_UNMAPPED, unmapped)
    # Locate packed[0] from the exclusive store in the first engine-0
    # dispatch. policy and guide immediately precede packed in v60.
    packed = set()
    def lock(cpu, pc, length, data):
        addr = cpu.reg_read(X)
        if DDR+symbols["v60"] <= addr < CORE:
            packed.add(addr)
    compare = DDR+symbols["z5_compare32"]
    monitor = u.hook_add(UC_HOOK_CODE, lock, None, compare, compare)
    policy = None
    for site, path in ((SITES[0],"BE"), (SITES[0],"FE"), (SITES[1],"BE"),
                       (SITES[1],"LV"), (SITES[2],"LV")):
        for selector in (0, 1):
            still, be = path != "LV", path == "BE"
            engine = 0 if still else 1
            v = 0xa03ce6d28 if be else (0xa03ccae08 if still else 0xa03cca998)
            u.mem_write(v, bytes(0x470))
            u.mem_write(ctx, bytes(0x1000))
            put(ctx+(0x710 if be else 0xa58), meta, "Q")
            if be:
                put(job+0x18, ctx, "Q")
                put(ctx+0x3a0, 0xa04031000, "Q")
                put(ctx+0x600, 0xa04032000, "Q")
                run(0x40e820dc, job)
                run(0x40e8219c, job, 0)
                t = job+0x152c
            else:
                put(ctx+0x10, 3 if still else 8)
                put(ctx+0x55, int(not still), "B")
                run(0x40e5a1c8, engine, ctx, job, v)
                t = job+(0xdc6c if still else 0x20e8)
                if still:
                    put(job+0xd6b0+0x3ac, 0x81, "H")
            if not (u.mem_read(v+(0x410 if still else 0x418),8) == struct.pack("<Q", t)):
                raise AssertionError('u.mem_read(v+(0x410 if still else 0x418),8) == struct.pack("<Q", t)')
            if not (struct.unpack("<QQ", u.mem_read(v+0x458,16)) == ((0, ctx) if be else (ctx, 0))):
                raise AssertionError('struct.unpack("<QQ", u.mem_read(v+0x458,16)) == ((0, ctx) if be else (ctx, 0))')
            p = meta+(0x300 if be else 0x3d0)
            put(p+0x120, 0, "Q")
            put(p+0x110, 0x3c2, "H")
            put(p+0x118, 0x43f728e0, "Q")
            put(0xa03cc1309+engine*0xb68, 1, "B")
            dev = 0xa028086a8+24*engine
            mmio, ram = 0x15100000+0x40000*engine, 0xa1b6a1b00+engine*0x7000
            put(0xa02fc56d8+engine*8, dev, "Q")
            put(dev, 0x1cf+engine)
            put(dev+8, mmio, "Q")
            put(dev+0x38, ram, "Q")
            put(0xa02fc5788+engine*4, selector if baseline or site == SITES[2] else 1-selector)
            dest = ram if selector else mmio
            block = t+(0x87c if still else 0x794)
            flags = t+(0x3d5a if still else 0x3c6d)
            for offset, raw in zip(OFF, unit):
                u.mem_write(block+offset, raw)
            for offset0, raw in zip(OFF0, unit[:6]):
                u.mem_write(block+offset0, raw)

            def frame(mode, dirty, expect, strength=0):
                put(ux, mode)
                put(em, strength << 5)
                for j in FLAGS:
                    put(flags+j, int(j in dirty), "B")
                for j in FLAGS0:
                    put(flags+j, int(j in dirty), "B")
                # Do not let a previous successful frame hide skipped stores.
                for off in (*DST0, *DST):
                    u.mem_write(dest+off, b"\xa5"*(64 if off < 0x4000 else 132))
                trace.clear()
                masks.clear()
                run((0x40e4d84c, 0x40e4f2f8, 0x40e4f424)[SITES.index(site)], engine, v, 0, 0)
                cb = DDR+symbols["ux_route"] if site == SITES[2] else hook
                if not (trace == [site, 0x40e4ddf0, 0x40e4fe50, cb]+(
                    [] if site == SITES[2] else [0x40ca2048])+[0x40ca2974]):
                    raise AssertionError(trace)
                if not (len(masks)==1 and bool(masks[0]&16)==bool(expect)):
                    raise AssertionError((hex(site), masks, stats()))
                if expect:
                    for i, (off, data) in enumerate(zip(DST, expect)):
                        if data is None:
                            length = 64 if off < 0x4000 else 132
                            if not (u.mem_read(dest+off, length) == b"\xa5"*length):
                                raise AssertionError('u.mem_read(dest+off, length) == b"\\xa5"*length')
                            continue
                        got = bytes(u.mem_read(dest+off, len(data)))
                        if not (got == data):
                            raise AssertionError((hex(site), selector, i, got[:12], data[:12], stats()))
                    # Emulora 1.5 (R292): verify H Set 0 (0x3000..0x3280) matches Set 1 when written!
                    for i, (off0, data) in enumerate(zip(DST0, expect[:6])):
                        if data is None or (None in expect and FLAGS0[i] not in dirty):
                            continue
                        got0 = bytes(u.mem_read(dest+off0, len(data)))
                        if got0 != data:
                            raise AssertionError(f"Set 0 mismatch {site:#x} sel={selector} r={i}")
                    for off, data in zip(DST[-3:], expect[-3:]):
                        if data is not None:
                            if not (u.mem_read(dest+off+130, 2) == bytes(2)):
                                raise AssertionError('u.mem_read(dest+off+130, 2) == bytes(2)')
                else:
                    for off in (*DST0, *DST):
                        length = 64 if off < 0x4000 else 132
                        if not (u.mem_read(dest+off, length) == b"\xa5"*length):
                            raise AssertionError('u.mem_read(dest+off, length) == b"\\xa5"*length')

            def neutral():
                nonlocal policy
                if policy is None:
                    u.hook_del(monitor)
                    if not (len(packed) == 1):
                        raise AssertionError(packed)
                    policy = packed.pop() - (8 if baseline else 4)
                put(policy, 1)

            if baseline:
                if selector == 0:
                    frame(4, (), None)
                    if not (stats()[3] == 0x800000):
                        raise AssertionError(stats())
                    neutral()
                    print(f"R3 {site:x} {path} sparse MMIO rejected, mask 0x{stats()[3]:08x}")
                    frame(4, FLAGS, target)
                    frame(4, (), target)
                    # A genuine PC transition reproduces a restore, but
                    # the evidence contains no such post-enable PC trace.
                    put(p+0x110, 0x802, "H")
                    frame(4, (), unit)
                    frame(4, (), None)
                    if not (stats()[3] == 0x8000):
                        raise AssertionError('stats()[3] == 0x8000')
                    put(ux, 0)
                    if not (stats()[3] == 2):
                        raise AssertionError('stats()[3] == 2')
                continue
            if policy is not None:
                put(policy, 0)
            frame(4, (), target)
            neutral()
            frame(4, FLAGS, target)
            frame(4, (5, 14), target)
            frame(4, (), target)
            frame(4, (), unit, 5)
            if not (stats()[3] == 1024):
                raise AssertionError('stats()[3] == 1024')
            frame(4, (), target)
            frame(0, (), unit)
            frame(0, (), None)
            if not (stats()[3] == 2):
                raise AssertionError('stats()[3] == 2')
            put(ux, 4)
            if not (stats()[3] in (0, 0x8000)):
                raise AssertionError('stats()[3] in (0, 0x8000)')
            if path == "FE":
                if not (stats()[4] == 0x81):
                    raise AssertionError('stats()[4] == 0x81')
            frame(4, (), target)
            put(p+0x110, 0x802, "H")
            frame(4, (), unit)
            if not (stats()[3] == 0x8000):
                raise AssertionError(stats())
            put(policy, 2)
            put(p+0x120, 0xa0495412c+8*0x248, "Q")
            frame(4, (), target)
            frame(0, (), unit)
            put(ux, 4)
            print(f"{site:x} {path} {'RAM' if selector else 'MMIO'}", stats())
    if not baseline:
        if not (stats() == (120, 28, 42, 0x8000, 0x81)):
            raise AssertionError('stats() == (120, 28, 42, 0x8000, 0x81)')
        # LV: one non-identity stock channel arrives while OFF. A sparse
        # frame must compose its signed luma delta, then restore it exactly.
        put(policy, 0)
        put(block+OFF[4], 1023, "H")
        raw = unit.copy()
        raw[4] = struct.pack("<H", 1023)+unit[4][2:]
        composed = target.copy()
        delta = (int.from_bytes(target[4][:2],"little")-1)&1023
        composed[4] = struct.pack("<H", delta)+target[4][2:]
        frame(0, (9,), [raw[i] if i == 4 else None for i in range(9)])
        frame(4, (), composed)
        frame(0, (), raw)
        if not (stats()[:3] == (123, 29, 42)):
            raise AssertionError('stats()[:3] == (123, 29, 42)')
        print("PASS, partial stock while OFF, sparse composition and restore", stats())


if __name__ == "__main__":
    replay(Path(sys.argv[1]), Path(sys.argv[2]), "--baseline" in sys.argv)
