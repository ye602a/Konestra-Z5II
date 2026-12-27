#!/usr/bin/env python3
"""Execute C 1.20 entry points against isolated, synthetic data in Unicorn.

All code is loaded from a verified external image into private process memory.
There is no hardware, no firmware file output and no emulated interrupt delivery.
Only the fixed tests below can choose an entry point.
"""
import argparse
from collections import Counter
import json
from pathlib import Path
import struct
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import verify_z5ii_profile as v
import unicorn as uc
from unicorn import arm64_const as cpu

DATA = 0xA06000000
SP = DATA + 0xf0000
END = DATA + 0x100000
MMIO = 0xE0000000
RW = uc.UC_PROT_READ | uc.UC_PROT_WRITE
OUT = DATA + 0x200
TLS = DATA + 0x4000


def require(ok, label):
    if not ok:
        raise AssertionError(label)


class TestCpu:
    def __init__(self, eg, p):
        require(uc.__version__ == "2.1.4", "use unicorn==2.1.4")
        self.m = m = uc.Uc(uc.UC_ARCH_ARM64, uc.UC_MODE_ARM)
        self.symbols = v.symbols(p)
        self.contracts = {k: p["evidence"][k]["inputs"] for k in p["functions"]}
        self.calls = Counter()
        m.mem_map(v.BASE, (len(eg) + 4095) & ~4095, uc.UC_PROT_READ)
        m.mem_write(v.BASE, eg)
        m.mem_protect(v.RX, v.RX_END - v.RX, uc.UC_PROT_EXEC | uc.UC_PROT_READ)
        m.mem_map(v.RAM, 0xA05000000 - v.RAM, RW)
        m.mem_write(v.RW, v.view(eg, v.ROM_RW, v.RW_END - v.RW))
        m.mem_map(DATA, 0x100000, RW)
        m.mem_map(MMIO, 0x100000, RW)
        m.reg_write(cpu.UC_ARM64_REG_TPIDR_EL1, TLS)
        m.reg_write(cpu.UC_ARM64_REG_PSTATE, 5)

    def addr(self, name):
        return v.number(self.symbols[name])

    def store(self, addr, x, n=4):
        self.m.mem_write(addr, x.to_bytes(n, "little"))

    def load(self, addr, n=4):
        return int.from_bytes(self.m.mem_read(addr, n), "little")

    def call(self, name, *args, bits=32):
        m = self.m
        require(len(args) <= 8, name)
        if name in self.contracts:
            entries = self.contracts[name]
            require(len(entries) == len(args), name + " argument count")
            for field, arg in zip(entries, args, strict=True):
                require(0 <= arg < 1 << (32 if field[0] == "w" else 64), name + " width " + field)
        saved = [(cpu.UC_ARM64_REG_X19 + i, 0x5a010001 + 17*i) for i in range(10)]
        saved.append((cpu.UC_ARM64_REG_X29, 0x55aa88))
        for r, val in saved:
            m.reg_write(r, val)
        for i in range(8):
            m.reg_write(cpu.UC_ARM64_REG_X0 + i, args[i] if i < len(args) else 0)
        m.reg_write(cpu.UC_ARM64_REG_SP, SP)
        m.reg_write(cpu.UC_ARM64_REG_LR, END)
        try:
            m.emu_start(self.addr(name), END, timeout=2000000, count=350000 if name == "camera.ui.editor.init" else 50000)
        except uc.UcError as exc:
            raise AssertionError(f"{name} at {m.reg_read(cpu.UC_ARM64_REG_PC):#x} ({exc})") from exc
        require(m.reg_read(cpu.UC_ARM64_REG_PC) == END, name + " did not return")
        require(m.reg_read(cpu.UC_ARM64_REG_SP) == SP and
                all(m.reg_read(r) == val for r, val in saved), name + " AAPCS64 save/restore")
        self.calls[name] += 1
        return m.reg_read(cpu.UC_ARM64_REG_X0) & ((1 << bits) - 1)


def interrupt_calls(t):
    controller = t.addr("rtos.irq.controller")
    def irq(key, *args):
        return t.call("rtos.irq." + key, *args)
    t.store(controller, MMIO, 8)
    t.store(controller + 8, 2)
    t.store(controller + 0x231c, 255)
    t.store(controller + 0x2320, 32)
    t.store(controller + 0x2324, 3)
    require(irq("limit") == 255 and irq("priority-levels") == 32, "GIC limits")
    bad = 0xffffffef
    for k in ("priority.get", "trigger.get", "status", "affinity.get"):
        require(irq(k, 256, OUT) == bad and irq(k, 50, 0) == bad, k + " bounds")
    for k in ("register", "unregister", "register-affinity"):
        args = (0, 1) if k == "register-affinity" else (0,)
        require(irq(k, *args) == bad, k + " argument")
    for n, mask in ((91, 1), (93, 2)):
        slot, desc = controller + 32 + n*8, DATA + 0x6000
        # Handler pointer is an inert token. No interrupt is ever delivered.
        t.m.mem_write(desc, struct.pack("<IIIIQQ", n, 3, 0, 0, DATA+0x9000, 0))
        rc = irq("register", desc) if mask == 1 else irq("register-affinity", desc, mask)
        require(rc == 0 and t.load(slot, 8) == desc and t.load(MMIO+0x400+n, 1) == 24
                and t.load(MMIO+0x800+n, 1) == mask, "register IRQ")
        require(irq("unregister", desc) == 0 and t.load(slot, 8) == 0, "unregister IRQ")
    for n in (33, 63, 64, 109, 255):
        off = (n // 32)*4
        bit = 1 << (n % 32)
        t.store(controller + 32 + n*8, DATA+0x3000, 8)
        for action, reg in (("enable", 0x100), ("disable", 0x180),
                            ("pending.set", 0x200), ("pending.clear", 0x280)):
            t.store(MMIO + reg + off, 0)
            require(irq(action, n) == 0 and t.load(MMIO + reg + off) == bit, action)
        for code in range(8):
            for j, reg in enumerate((0x100, 0x200, 0x300)):
                t.store(MMIO + reg + off, bit if code & (1 << j) else 0xffffffff ^ bit)
            t.store(OUT, 0xdeadbeef)
            require(irq("status", n, OUT) == 0 and t.load(OUT) == code, "GIC E/P/A")
            require(irq("pending.is-set", n) == (code >> 1) & 1, "GIC pending")
        require(irq("priority.set", n, 15) == 0 and t.load(MMIO+0x400+n, 1) == 120, "GIC priority")
        t.store(MMIO+0x400+n, 0xb8, 1)
        require(irq("priority.get", n, OUT) == 0 and t.load(OUT) == 23, "GIC priority decode")
        for field in (0, 2):
            reg = MMIO + 0xc00 + 4*(n//16)
            shift = 2*(n % 16)
            t.store(reg, 0x55555555)
            expect = (0x55555555 & ~(3 << shift)) | (field << shift)
            require(irq("trigger.set", n, field) == 0 and t.load(reg) == expect, "GIC trigger mask")
            require(irq("trigger.get", n, OUT) == 0 and t.load(OUT) == field, "GIC trigger decode")
        require(irq("affinity.set", n, 4) == 0 and t.load(MMIO+0x800+n, 1) == 4, "GIC target")
        t.store(OUT, 0xa5a5a5a5)
        require(irq("affinity.get", n, OUT) == 0 and t.load(OUT) == 0xa5a5a504, "GIC target byte")


def editor_calls(t):
    state, labels, col = 0xA03515988, DATA+0x800, DATA+0x1000
    t.store(state+0x14, 5, 2)
    t.store(state+0x1c, 0, 2)
    t.store(state+0x28, labels, 8)
    t.store(state+0x30, 2, 2)
    t.store(state+0x36, 3, 2)
    t.store(state+0x38, col, 8)
    t.m.mem_write(labels, b"ABCDEF" + bytes(24))
    t.m.mem_write(col, struct.pack("<hhh", 10, 44, 78))
    for x, y, rc, r, c in ((10, 20, 1, 0, 0), (32, 20, 1, 0, 0), (33, 20, 0, 0, 0),
                            (44, 67, 1, 0, 1), (44, 68, 1, 1, 1), (78, 80, 1, 1, 2),
                            (101, 80, 0, 1, 0), (-1, 10, 0, 0, 0)):
        t.m.mem_write(DATA, struct.pack("<hh", x, y))
        t.store(OUT, 0xffffffff)
        value = t.call("camera.ui.editor.hit", DATA, OUT, OUT+2)
        require((value, t.load(OUT, 2), t.load(OUT+2, 2)) == (rc, r, c), f"editor point {x},{y}")


def seed(t, kind):
    # Minimal one-element free list. Mutex entries have stride 40 and
    # are inline. Event and semaphore banks point to 32-byte records.
    head, bank, count = {
        "mutex": (0xa04e04e18, 0xa04c476f8, 0x18),
        "semaphore": (0xa04e04e38, 0xa04c3a518, 4),
        "event": (0xa04e044b0, 0xa04c42118, 8),
    }[kind]
    count += 0xa04e00c20
    obj, meta = DATA+0x8000, DATA+0x8100
    if kind == "mutex":
        obj = bank
    else:
        t.store(bank, obj, 8)
    t.m.mem_write(head, struct.pack("<QQ", obj, obj))
    t.m.mem_write(obj, struct.pack("<QQQQQ", head, head, meta, 0, 0))
    t.store(meta, 0xffffffff)
    t.store(count, 0)
    t.store(TLS, DATA+0xb000, 8)
    t.store(DATA+0xb000+0x20, DATA+0xb200, 8)
    t.store(0xa04e04e10, 0, 8)
    t.m.reg_write(cpu.UC_ARM64_REG_PSTATE, 5)
    return head, obj, meta, count


def synchronization(t):
    for kind, values in (("event", (0, 9, 0)), ("semaphore", (0, 1, 2)), ("mutex", (0, 1, 0))):
        head, obj, meta, count = seed(t, kind)

        def run(op, *args, expect=0):
            name = "rtos." + kind + "." + op
            require(t.call(name, *args) == (expect & 0xffffffff), name)

        t.m.mem_write(DATA, struct.pack("<III", *values))
        run("create", DATA, expect=1)
        require(t.load(head, 8) == head and t.load(count) == 1 and t.load(meta) == 0, kind + " create")
        run("delete", 0, expect=-18)
        if kind == "mutex":
            for op, args in (("lock", (1,)), ("lock-timeout", (1, 0)), ("try-lock", (1,))):
                # Allow blocking acquisition on an uncontended slot. Disable
                # rescheduling while releasing it in the single-CPU fixture.
                t.store(TLS+20, 1)
                run(op, *args)
                require(t.load(obj+24, 8) == DATA+0xb000, "owner pointer")
                t.store(TLS+20, 0)
                run("try-lock", 1, expect=-41)
                t.store(TLS, DATA+0xc000, 8)
                run("try-lock", 1, expect=-50)
                t.store(TLS, DATA+0xb000, 8)
                run("unlock", 1)
                require(not t.load(obj+24, 8), "release")
        elif kind == "event":
            t.store(TLS+20, 1)
            run("wait", 1, 1, 1, OUT, 0)
            require(t.load(OUT) == 9, "wait output")
            t.store(TLS+20, 0)
            for suffix in ("", "-irq"):
                t.store(TLS+80, int(bool(suffix)))
                require(t.call("rtos.context.is-irq") == int(bool(suffix)), "IRQ context")
                run("set"+suffix, 1, 4)
                run("clear-keep"+suffix, 1, 6)
                require(t.load(obj+24) == 4, "keep-mask semantics")
            t.store(TLS+80, 0)
        else:
            run("poll", 1)
            run("poll", 1, expect=-50)
            run("signal", 1)
            t.store(TLS+20, 1)
            run("wait", 1)
            run("wait-timeout", 1, 0, expect=-50)
            t.store(TLS+80, 1)
            run("signal-irq", 1)
            t.store(TLS+80, 0)
            run("wait-timeout", 1, 2)
            t.store(TLS+20, 0)
            require(not t.load(obj+24), "semaphore count")
        run("delete", 1)
        require(t.load(count) == 0 and t.load(meta) == 0xffffffff and t.load(head, 8) == obj
                and t.load(head+8, 8) == obj, kind + " delete")
        run("delete", 1, expect=-42)
    spin = DATA + 0x9100
    for op, depth in (("init", 0), ("try-lock", 1), ("try-lock", 2), ("unlock", 1), ("unlock", 0)):
        require(t.call("rtos.spinlock." + op, spin) == 0 and t.load(spin+4) == depth and
                t.load(spin) == (0 if depth else 255), "recursive spinlock " + op)


def interface_calls(t):
    obj, surface = DATA+0x15000, DATA+0x17000
    point = struct.pack("<hhhh", -3, 7, 120, 32)
    t.m.mem_write(DATA, point)
    t.store(obj+64, surface, 8)
    require(t.call("camera.ui.bounds.set", obj, DATA) == 1 and t.load(surface+60, 1) == 1, "dirty flag")
    t.call("camera.ui.bounds.get", obj, OUT)
    require(t.m.mem_read(OUT, 8) == point and t.m.mem_read(obj+96, 8) == point, "bounds")
    t.call("camera.ui.text.align", obj, 2)
    require(t.load(obj+24) == 2, "alignment")
    t.store(t.addr("camera.menu.page-roots")+16, surface, 8)
    require(t.call("camera.menu.page.get", 2, 5, bits=64) == surface+5*96
            and t.call("camera.menu.page.get", 7, 0, bits=64) == 0, "page stride")
    t.store(t.addr("gui.page-stack"), DATA+0x12000, 8)
    t.m.mem_write(DATA+0x12000, struct.pack("<IIIIQ", 8, 2, 2, 0, DATA+0x13000))
    t.m.mem_write(DATA+0x13000, struct.pack("<QQ", obj, surface))
    require(t.call("gui.current-page", bits=64) == surface, "top page")
    for bank, size in enumerate((376, 456)):
        first = t.call("gui.pool-allocate", bank, bits=64)
        second = t.call("gui.pool-allocate", bank, bits=64)
        require(second - first == size, "bank stride")
    row, value = DATA+0x19000, DATA+0x1a000
    t.store(row, 0x102)
    t.call("gui.row-init", row)
    require(t.load(row+72, 8) == t.addr("gui.row-draw"), "draw slot")
    t.store(value, 0x4b19)
    for start, node, child in ((surface+0xc8, DATA+0x1c000, row), (row+0x130, DATA+0x1d000, value)):
        t.m.mem_write(start, struct.pack("<QQI", node, node, 1))
        t.m.mem_write(node, struct.pack("<QQQ", node, node, child))
    require(t.call("gui.find-row", 0x102, surface, bits=64) == row and
            t.call("gui.find-row", 0x103, surface, bits=64) == 0, "row by ID")
    require(t.call("gui.row-child", row, 0x4b19, bits=64) == value and
            t.call("gui.row-child", row, 0x4b1a, bits=64) == 0, "child by ID")
    for suffix in ("pools", "offsets"):
        name = "pool" if suffix == "pools" else suffix
        t.store(t.addr("menu.text-"+name+"-root"), t.addr("menu.text-"+suffix), 8)
    t.store(t.addr("menu.text-count"), 3015)
    for index in (0, 4, 28):
        t.call("menu.locale-set", index)
        require(t.call("menu.locale-get") == index, "locale index")
        t.store(DATA, 901)
        require(t.call("menu.resolve-locale", DATA) == index, "default locale")
        t.call("camera.menu.text.get", index, 901, OUT, OUT+8)
        base = t.load(t.addr("menu.text-pools") + 8*index, 8)
        entry = t.load(t.addr("menu.text-offsets") + 8*index, 8) + 4*901
        require(t.load(OUT, 8) == base + t.load(entry) and
                t.load(OUT+8) == t.load(entry+4) - t.load(entry), "text offset and size")


def page_table_calls(t):
    # Guest data only, with three distinct 4 KiB pages and synthetic addresses.
    # No real address space or live CPU translation registers are modified.
    ctx = t.addr("rtos.mmu.context")
    root, pool = DATA+0x30000, DATA+0x31000
    va, pa, size, cpu_default = 0x51234000, 0x34567000, 0x1000, 0xffffffff
    t.store(ctx, root, 8)
    t.store(ctx+8, pool, 8)
    t.store(ctx+48, pool, 8)
    t.store(root+((va >> 30) & 511)*8, pool+3, 8)
    t.store(pool+((va >> 21) & 511)*8, pool+0x1000+3, 8)
    index = (va >> 12) & 511
    leaf = pool + 0x1000 + index*8

    def mmu(key, *args):
        return t.call("rtos.mmu." + key, *args)

    require(not mmu("mapped", va, size), "initial table")
    for explicit in (False, True):
        if explicit:
            rc = mmu("context.map", ctx, va, size, pa, 3, 0, cpu_default)
        else:
            rc = mmu("map", va, size, pa, 3)
        require(rc == 0 and mmu("mapped", va, size) == 1, "map")
        require(mmu("context.walk", ctx, va+20, OUT, OUT+8, OUT+12, OUT+16, cpu_default) == 1
                and t.load(OUT, 8) == leaf and t.load(OUT+8) == 1 and t.load(OUT+12) == index
                and t.load(OUT+16, 8) == size, "walk")
        require(mmu("translate", va+0xabc, OUT) == 0 and t.load(OUT, 8) == pa+0xabc and
                mmu("context.translate", ctx, va+0x89, OUT) == 0 and t.load(OUT, 8) == pa+0x89,
                "byte offset within mapping")
        require(mmu("attributes", va, OUT) == 0 and t.load(OUT) == 3, "initial attributes")
        if explicit:
            rc = mmu("context.protect", ctx, va, size, 0x13, 1, cpu_default)
        else:
            rc = mmu("protect", va, size, 0x13)
        require(rc == 0 and mmu("context.attributes", ctx, va, OUT) == 0 and t.load(OUT) == 0x13,
                "attribute change")
        # Return and register preservation only. No claim about physical TLB effects.
        mmu("invalidate", va, size)
        mmu("invalidate-all")
        rc = mmu("context.unmap", ctx, va, size, 1, cpu_default) if explicit else mmu("unmap", va, size)
        require(rc == 0 and t.load(leaf, 8) == 0 and not mmu("mapped", va, size), "unmap")


def pool_calls(t):
    base, size = DATA + 0x70000, 0x60000
    table = t.addr("pool.handles")
    t.call("rtos.spinlock.init", 0xa04e04438)
    handle = t.call("pool.create", base, size, bits=64)
    require(base <= handle < base+size, "RAM pool header")
    t.store(table, handle, 8)
    t.store(table+8, size)
    t.store(table+16, base, 8)
    for n in (16, 4096, 777, 25000):
        first = t.call("rtos.memory.allocate", n, 0, bits=64)
        require(first % 16 == 0 and base <= first <= base+size-n, "Pool 0 allocation")
        t.call("rtos.memory.release", first)
        again = t.call("rtos.memory.allocate", n, 0, bits=64)
        require(first == again, "empty pool did not reuse its first block")
        t.call("rtos.memory.release", again)


def editor_field(t):
    """A real text editor and Pool 0, with synthetic screen and font callbacks."""
    cfg, text, page, surface = DATA+0x40000, DATA+0x41000, DATA+0x42000, DATA+0x43000
    slots, stub = DATA+0x50000, 0x50000000
    t.m.mem_write(text, b"ABCDEF" + bytes(40))
    t.m.mem_write(cfg, struct.pack("<QQBBBBhh", text, 0, 3, 10, 0, 0, 2, 36))
    t.store(page+0x18, surface, 8)
    t.store(page+0x20, surface+0x1000, 8)
    t.store(page+0x48, slots, 8)
    t.store(slots+4, 100, 2)
    t.store(slots+8, slots+0x1000, 8)
    t.store(slots+16, slots+0x3000, 8)
    for i in range(128):
        t.store(0xa03423738+24*i+8, DATA+0x60000+i*64, 8)
    for i in range(3):
        t.store(0xa03058e48+8*i, DATA+0x20000, 8)
    t.m.mem_map(stub, 4096, uc.UC_PROT_EXEC | uc.UC_PROT_READ)
    for i in range(5):
        t.store(0xa03058840 + 8*i, stub, 8)
    measurements = []

    def font(m, address, size, user):
        result = 0
        if address == stub and m.reg_read(cpu.UC_ARM64_REG_X1) == OUT:
            measurements.append((m.reg_read(cpu.UC_ARM64_REG_X0), m.reg_read(cpu.UC_ARM64_REG_X2)))
            m.mem_write(OUT, struct.pack("<hh", 114, 24))
            result = 1
        m.reg_write(cpu.UC_ARM64_REG_X0, result)
        m.reg_write(cpu.UC_ARM64_REG_PC, m.reg_read(cpu.UC_ARM64_REG_LR))

    hooks = [t.m.hook_add(uc.UC_HOOK_CODE, font, begin=addr, end=addr) for addr in (0x40336a40, stub)]

    def match(expected):
        t.m.mem_write(OUT, b"!"*38)
        require(t.call("camera.ui.editor.read", OUT) == 1 and
                t.m.mem_read(OUT, len(expected)+1) == expected + b"\0" and
                t.load(OUT+37, 1) == 33, "editor readback")

    try:
        t.call("camera.ui.editor.init", cfg, page)
        match(b"ABCDEF")
        t.call("camera.ui.editor.insert-byte", ord("Z"))
        match(b"ZABCDEF")
        t.call("camera.ui.editor.delete-byte")
        match(b"ZBCDEF")
        t.store(surface+12, 2)
        require(t.call("camera.ui.text.measure", surface, OUT) == 1 and
                measurements == [(surface, 0)] and t.load(OUT, 2) == 114, "font callback ABI")
    finally:
        for hook in hooks:
            t.m.hook_del(hook)


def no_media_calls(t):
    """Only unmounted, synthetic RAM. No backing store exists for these calls."""
    t.store(TLS+80, 1)
    for key, arg in (("create", DATA+0x35000), ("resume", 1), ("delay", 1)):
        require(t.call("rtos.task."+key, arg) == 0xffffffe7, "task rejected in IRQ context")
    t.store(TLS+80, 0)
    lock = 0xa02f9f3a8+12
    t.store(lock, 0xffffffff)
    t.m.mem_write(DATA, b"A:\\TEST.TXT\0")
    t.m.mem_write(DATA+256, b"A:\\OTHER.TXT\0")
    forwarded = []

    def seek_args(m, pc, size, ctx):
        forwarded.append(tuple(m.reg_read(cpu.UC_ARM64_REG_X0+i) for i in range(4)))

    hook = t.m.hook_add(uc.UC_HOOK_CODE, seek_args, begin=0x408cbdf8, end=0x408cbdf8)
    try:
        require(t.call("camera.card.seek64", 1, 0x100001234, 1, OUT) == 0 and
                forwarded == [(1, 0x100001234, OUT, 1)] and t.load(OUT, 8) == 0, "64-bit seek ABI")
    finally:
        t.m.hook_del(hook)
    for name, args in (("open", (DATA, 0, 0)), ("rename", (DATA, DATA+256)), ("directory.open", (DATA, OUT))):
        require(t.call("camera.card."+name, *args) == 0x80001003, "no volume " + name)
    for name, args in (("read", (1, DATA+256, 1, OUT)), ("write", (1, DATA+256, 1, OUT, 0)),
                       ("close", (1,)), ("directory.next", (1, DATA+0x2000)), ("directory.close", (1,))):
        require(t.call("camera.card."+name, *args) == 0x80002000, "no handle " + name)
    paths = []

    def unlink_path(m, pc, size, ctx):
        paths.append(m.reg_read(cpu.UC_ARM64_REG_X0))

    hook = t.m.hook_add(uc.UC_HOOK_CODE, unlink_path, begin=0x408cc7e0, end=0x408cc7e0)
    try:
        result = t.call("card.unlink", DATA)
        require(paths == [DATA] and result == 0x80001003, f"unlink x0/rc {paths} {result:#x}")
    finally:
        t.m.hook_del(hook)
    require(t.load(lock) == 0xffffffff, "card lock balance")


def menu_dispatch(t, profile):
    """Original dispatcher on synthetic rows. The stock RET is an inert predicate."""
    page = DATA+0x50000
    desc, rows, events = page+0x100, page+0x200, page+0x400
    t.m.mem_write(page, bytes(0x1000))
    t.store(page, 2, 2)
    t.store(page+0x50, desc, 8)
    t.store(desc+24, rows, 8)
    t.store(page+0x32, 1, 2)
    t.store(page+0x58, 2, 2)
    t.store(rows+24, events, 8)
    callback = 0x403bc834
    for i, event in enumerate((0x2b1, 0x2cc, 0x337, 0x3f7)):
        t.store(events+32*i, event)
        t.store(events+32*i+16, callback, 8)
    seen = []

    def observer(m, pc, size, ctx):
        seen.append(tuple(m.reg_read(r) for r in (cpu.UC_ARM64_REG_X0, cpu.UC_ARM64_REG_X20,
                                                   cpu.UC_ARM64_REG_X22, cpu.UC_ARM64_REG_LR)))

    hook = t.m.hook_add(uc.UC_HOOK_CODE, observer, begin=callback, end=callback)
    try:
        for event, selected in ((0x2b1, 0), (0x2cc, 1), (0x337, 2), (0x111, 2), (0x2a5, 3), (0x330, 3)):
            first = 3 if event == 0x111 else selected
            require(t.call("ui.event-index", events, event) == first, "event index or terminal")
            before = len(seen)
            require(t.call("ui.condition-dispatch", page, event, 0) == profile["port"]["MENU_STAY_SELECTOR"],
                    "conditional stay")
            require(seen[before:] == [(2, page, events+32*selected, 0x405141e8)], "x20/x22 event ABI")
    finally:
        t.m.hook_del(hook)


def original_tables(t, profile):
    """Read descriptor values only. No image or text data leaves this process."""
    cfg = profile["menu_audit"]
    base = t.addr("menu.icons")
    count = cfg["icon_records"]
    require(t.load(t.addr("menu.icon-limit")) == 0xffff, "initial icon count")
    t.call("menu.icon-bind", base)
    require(t.load(t.addr("menu.icon-root"), 8) == base, "icon table binder")
    t.store(t.addr("menu.icon-limit"), count)
    for i in (0, *map(v.number, cfg["icon_anchor_ids"]), count-1, count):
        t.store(DATA, i)
        t.call("menu.icon-get", DATA, OUT)
        index = i if i < count else 0
        slot = base+index*cfg["icon_stride"]
        require(t.load(DATA) == index and all(t.load(OUT+off, size) == t.load(slot+off, size)
                for off, size in ((0, 2), (4, 4), (16, 8))), "icon descriptor")
    n = profile["port"]["STOCK_TEXT_COUNT"]
    require(t.load(t.addr("menu.text-count")) == n, "text count")
    for lang in range(profile["port"]["STOCK_LANGUAGE_COUNT"]):
        pool = t.load(t.addr("menu.text-pools")+8*lang, 8)
        index = t.load(t.addr("menu.text-offsets")+8*lang, 8)
        for sid in (0, 2046, n-1, n):
            entry = index + 4*(sid if sid < n else 0)
            t.call("camera.menu.text.get", lang, sid, OUT, OUT+8)
            require(t.load(OUT, 8) == pool + t.load(entry) and
                    t.load(OUT+8) == t.load(entry+4)-t.load(entry), "text fallback/extent")


def auxiliary_probes(t):
    """Synthetic checks for optional C 1.20 bindings outside the eighty."""
    ctx = DATA + 0x20000
    t.m.mem_write(ctx, bytes(0x5000))
    # Null/invalid, face selection, unchanged selection, detaching one.
    require(t.call("font.select", 0, 0, 0) == 5 and t.call("font.select", ctx, DATA, 4) == 3,
            "font argument checks")
    for i in range(4):
        face = DATA + 16*i
        t.store(ctx+0x48d0, 0)
        t.store(ctx+0xe0, 17)
        require(t.call("font.select", ctx, face, i) == 0 and t.load(ctx+0xe8+8*i, 8) == face and
                t.load(ctx+0x48d0) == 1 and t.load(ctx+0xe0) == 0xffffffff, "font face slot change")
        t.store(ctx+0x48d0, 0)
        t.store(ctx+0xe0, 17)
        require(t.call("font.select", ctx, face, i) == 0 and t.load(ctx+0x48d0) == 0 and
                t.load(ctx+0xe0) == 17, "same face leaves cache state intact")
    require(t.call("font.select", ctx, 0, 2) == 0 and t.load(ctx+0xf8, 8) == 0 and
            t.load(ctx+0x100, 8) == DATA+48, "release exactly one face")
    slot = 0xa0331f7a8
    old = t.load(slot, 8)
    try:
        for header in (0, DATA+0x160, DATA+0x1a0):
            t.store(slot, header, 8)
            require(t.call("ptp.header", bits=64) == header, "PTP header access")
    finally:
        t.store(slot, old, 8)
    t.store(TLS+80, 1)
    require(t.call("boot.legacy-callee") == 0xffffffe7, "legacy task exit rejects IRQ")
    t.store(TLS+80, 0)
    for fmt, args, expected in [(b"probe%u", (36,), b"probe36"), (b"m%08x", (13,), b"m0000000d"),
                                (b"%s/%d", (DATA+128, 42), b"hello/42")]:
        t.m.mem_write(DATA, fmt + b"\0")
        t.m.mem_write(DATA+128, b"hello\0")
        t.m.mem_write(SP-16384, bytes(16384))
        require(t.call("rtos.printf", DATA, *args) == len(expected) and
                expected in bytes(t.m.mem_read(SP-16384, 16384)), "printf variadic arguments")


def scene_calls(t, eg):
    # C 1.20: exercise the native subscription and single-slot notification,
    # stopping only at the RTOS signal and the graphics driver boundaries.
    t.symbols.update({"scene.enable": 0x403bc234, "scene.post": 0x403ee780,
                      "scene.take": 0x403ee7cc, "scene.flag": 0x403e6b9c,
                      "scene.signal": 0x403e6c68, "scene.route": 0x4039c680,
                      "scene.bind": 0x4034a04c, "scene.target": 0x403491d0,
                      "scene.init": 0x40349134, "scene.size": 0x4034c0a0,
                      "scene.layer": 0x403fd95c})
    event = 634
    header = (Path(__file__).resolve().parents[1] / "port-z5ii/m3_display.h").read_text()
    require(f"Z5_SCENE_EVENT={event} " in header, "event changed")
    for start, count in ((0x429a4c98, 536), (0x429a5d58, 305), (0x429a66e0, 24)):
        require(all(v.word(eg, start+8*i+4) != event for i in range(count)), "native mapping")
    # Reject any aligned native row record, including inert navigation entries.
    token = struct.pack("<Q", event)
    offset = eg.find(token, v.RX_END-v.BASE)
    while offset >= 0 and offset+32 <= len(eg):
        if not offset % 8:
            callback, condition, selector = struct.unpack_from("<QQQ", eg, offset+8)
            require(selector > 1764 or any(p and not v.RX <= p < v.RX_END
                                           for p in (callback, condition)), "native event collision")
        offset = eg.find(token, offset+1)
    t.store(DATA, DATA+128, 8)
    t.store(DATA+128, event, 8)
    t.store(DATA+160, 1015, 8)
    t.store(0xa0341d9cc+event, 0, 1)
    t.store(0xa0341dc70+event, 0, 1)
    require(not t.call("scene.post", event), "unsubscribed")
    t.call("scene.enable", DATA)
    require(t.call("scene.post", event) == 1 and not t.call("scene.post", event), "coalesce")
    require(t.call("ui.event-index", DATA+128, event) == 0, "scene row event")
    flag = t.call("scene.flag", bits=64)
    require(flag == 0xa0341ae68, "menu flag")
    t.store(flag, DATA+64, 8)
    t.store(DATA+64, 37)
    trace = []

    def boundary(m, pc, size, ctx):
        trace.append((pc, [m.reg_read(cpu.UC_ARM64_REG_X0+i) for i in range(5)]))
        m.reg_write(cpu.UC_ARM64_REG_X0, int(pc == 0x402f093c))
        m.reg_write(cpu.UC_ARM64_REG_PC, m.reg_read(cpu.UC_ARM64_REG_LR))

    hooks = [t.m.hook_add(uc.UC_HOOK_CODE, boundary, begin=p, end=p) for p in
             (0x401834a8, 0x4017b5dc, 0x405134a0, 0x402efd30, 0x402efd44,
              0x40339cf0, 0x402f0be0, 0x402f093c)]
    try:
        t.call("scene.signal", flag, 4)
        require(trace[1][0] == 0x4017b5dc and trace[1][1][:2] == [37, 4], "task set flag")
        t.store(DATA+0xd0, 1)
        t.store(DATA+0xe0, 0x405134a0, 8)
        t.call("scene.route", DATA, 5, 0)
        require(trace[-1][0] == 0x405134a0 and trace[-1][1][:2] == [5, 0], "menu route")
        require(t.call("scene.take", event) == 1 and not t.call("scene.take", event), "once")
        t.store(0xa03064220, 0, 8)
        for mode, layer in enumerate((2, 3, 1, 2)):
            t.store(0xa03422184, mode)
            require(t.call("scene.layer", 2) == layer, "content layer")
            for bank, device in enumerate((1, 2, 4)):
                target = t.call("scene.target", 1, device, layer, bits=64)
                require(target == 0xa03064268 + bank*0x1938 + layer*0x208 + 0xb0, "target bank")
                require(t.call("scene.init", device, 1, layer, 0xa028340d8, 0) == 1, "init")
                require(t.call("scene.size", device, 1, layer) == 720 | 480 << 16, "initial dimensions")
                buf = DATA+512+bank*128
                t.store(target+0x28, 0, 8)
                trace.clear()
                require(t.call("scene.bind", 1, device, layer, 1) == 1 and not trace, "empty bind")
                t.store(target+0x28, buf, 8)
                dim = (720 | 480 << 16, 960 | 640 << 16, 640 | 422 << 16)[bank]
                t.store(target+8, dim)
                require(t.call("scene.size", device, 1, layer) == dim, "live dimensions")
                for held in (0, 1):
                    trace.clear()
                    require(t.call("scene.bind", 1, device, layer, held) == 1, "bind")
                    order = [0x40339cf0, 0x402f0be0, 0x402f093c]
                    require([p for p, _ in trace] == (order if held else [0x402efd30, *order, 0x402efd44]),
                            "graphics mutex ownership")
                    require(dict(trace)[0x402f0be0][:3] == [1, buf, dim], "target")
    finally:
        for hook in hooks:
            t.m.hook_del(hook)


def run(p0):
    eg = v.read_eg(p0)
    p = v.profile()
    v.verify(p, eg)
    t = TestCpu(eg, p)
    interrupt_calls(t)
    editor_calls(t)
    synchronization(t)
    interface_calls(t)
    original_tables(t, p)
    menu_dispatch(t, p)
    page_table_calls(t)
    no_media_calls(t)
    pool_calls(t)
    editor_field(t)
    auxiliary_probes(t)
    t.m.ctl_flush_tb()
    scene_calls(t, eg)
    require(set(p["functions"]).issubset(t.calls), "unexercised function")
    return {"schema": "fenestra-z5ii.calls/v1", "engine": "unicorn " + uc.__version__,
            "firmware": v.EG_SHA, "environment": "isolated synthetic RAM, no hardware",
            "functions": len(t.contracts), "auxiliaries": len(t.calls)-len(t.contracts),
            "count": t.calls.total(), "calls": dict(t.calls)}


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--p0", type=Path, required=True)
    print(json.dumps(run(ap.parse_args().p0), sort_keys=True))
