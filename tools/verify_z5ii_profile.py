#!/usr/bin/env python3
"""Offline Z5II profile verification. Never reconstruct, dump or modify an image."""
from __future__ import annotations

import argparse
import collections
import hashlib
import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT = ROOT / "targets" / "z5ii-c120.json"
BASE, END, RX, RX_END = 0x40160000, 0x40160000 + 79915381, 0x40168000, 0x41647000
RAM, RAM_END, RW, RW_END = 0xA02800000, 0xA40000000, 0xA02808000, 0xA02BCE000
ROM_RW = 0x4498B000
EG_SHA = "d6280b2678ec68883189520ebfb24e03f1371a5b44303c015d9ae5a5d556c44c"
LEVELS = ("LIVE_VERIFIED", "STATIC_HIGH", "STATIC_MEDIUM", "MISSING")
P0_SIZE = 128 * 1024 * 1024
REGS = {f"{kind}{i}": i for i in range(8) for kind in ("w", "x")}


class Invalid(ValueError):
    pass


def check(ok, message):
    if not ok:
        raise Invalid(message)


def number(value):
    if type(value) is int:
        return value
    check(isinstance(value, str) and value.startswith("0x") and hex(int(value, 16)) == value,
          "expected canonical hex or integer")
    return int(value, 16)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def unique(pairs):
    out = {}
    for k, v in pairs:
        check(k not in out, f"duplicate JSON key {k}")
        out[k] = v
    return out


def profile(path=DEFAULT):
    return json.loads(Path(path).read_text(encoding="utf-8"), object_pairs_hook=unique)


def read_eg(path):
    path = Path(path)
    size = path.stat().st_size
    check(path.is_file() and size in (P0_SIZE, END - BASE), "expected exact P0 or EG length")
    with path.open("rb") as f:
        if size == P0_SIZE:
            f.seek(BASE - 0x40000000)
        eg = f.read(END - BASE)
    check(len(eg) == END - BASE and digest(eg) == EG_SHA, "EG identity mismatch")
    return eg


def view(eg, va, n):
    check(n > 0 and BASE <= va <= END - n, f"EG span out of range at {va:#x}")
    return eg[va - BASE:va - BASE + n]


def word(eg, va, n=4):
    return int.from_bytes(view(eg, va, n), "little")


def branch(eg, pc):
    w = word(eg, pc)
    check(w & 0x7C000000 == 0x14000000, f"not B/BL at {pc:#x}")
    offset = ((w & 0x3FFFFFF) ^ 0x2000000) - 0x2000000
    return ("bl" if w & 0x80000000 else "b", pc + offset * 4)


def materialized(eg, pc):
    """Decode scheduled MOVZ + MOVK x-register address constructions."""
    first = word(eg, pc)
    check(first & 0xFFE00000 == 0xD2800000, f"expected MOVZ at {pc:#x}")
    reg, addr, parts = first & 31, (first >> 5) & 65535, 1
    for pos in range(pc + 4, pc + 56, 4):
        w = word(eg, pos)
        if w & 31 != reg:
            continue
        check(w & 0xFF800000 == 0xF2800000, f"address chain changed at {pos:#x}")
        part = (w >> 21) & 3
        check(not parts & (1 << part), f"reused immediate field at {pos:#x}")
        addr |= ((w >> 5) & 65535) << (part * 16)
        parts |= 1 << part
        if parts == 15:
            return addr
    raise Invalid(f"short absolute address at {pc:#x}")


def disassembler():
    try:
        import capstone
    except ImportError as exc:
        raise Invalid("install capstone==5.0.6 for ARM64 register checks") from exc
    check(capstone.__version__ == "5.0.6", "register checks require capstone==5.0.6")
    cs = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_LITTLE_ENDIAN)
    cs.detail = True
    return cs


def observe(cs, eg, va, size):
    """Bounded flow analysis. Record incoming uses before overwrite or call.

    Conditional paths merge by union of still-live input registers. A BL/BLR
    ends the argument scan. Stack checks cover the reachable entry paths.
    Return values and full behavioral compatibility need separate tests.
    """
    check(va % 4 == 0 and RX <= va < RX_END and 4 <= size <= 1024 and size % 4 == 0
          and va + size <= RX_END, f"bad code window {va:#x}")
    window = view(eg, va, size)
    instructions = {i.address: i for i in cs.disasm(window, va)}
    check(va in instructions and instructions[va].mnemonic not in ("udf", "brk", "ret"),
          f"no entry at {va:#x}")
    uses, seen, frames = {}, {}, set()
    pending = [(va, 255)]
    while pending:
        pc, live = pending.pop()
        if not va <= pc < va + size or (pc in seen and not live & ~seen[pc]):
            continue
        seen[pc] = seen.get(pc, 0) | live
        check(pc in instructions, f"undecodable path at {pc:#x}")
        inst = instructions[pc]
        m, operands = inst.mnemonic, inst.op_str
        if m in ("bl", "blr", "ret", "br", "eret", "brk", "udf"):
            continue
        reads, writes = inst.regs_access()
        # Some aliases in Capstone 5 mark operand zero as a read/write
        # destination even when it is exclusively an input or an output.
        reads, writes = set(reads), set(writes)
        if m in ("cmp", "cmn", "tst", "ccmp", "ccmn", "cbz", "cbnz", "tbz", "tbnz"):
            for op in inst.operands:
                if op.type == 1:
                    reads.add(op.reg)
                    writes.discard(op.reg)
        if m in ("ubfx", "sbfx", "sxtb", "sxth", "sxtw", "uxtb", "uxth", "ubfiz", "sbfiz"):
            dest = inst.operands[0].reg
            if dest != inst.operands[1].reg:
                reads.discard(dest)
            reads.add(inst.operands[1].reg)
            writes.add(dest)
        for reg in map(inst.reg_name, reads):
            if reg in REGS and live & (1 << REGS[reg]):
                uses[reg] = min(uses.get(reg, size), pc - va)
        for reg in map(inst.reg_name, writes):
            if reg in REGS:
                live &= ~(1 << REGS[reg])
        if m in ("sub", "add") and operands.startswith("sp, sp, #"):
            delta = inst.operands[2].imm << inst.operands[2].shift.value
            check(delta % 16 == 0, f"unaligned stack adjustment at {pc:#x}")
            if m == "sub":
                frames.add((pc - va, delta))
        if "[sp, #-" in operands and operands.endswith("!"):
            delta = -inst.operands[-1].mem.disp
            check(delta > 0 and delta % 16 == 0, f"unaligned stack save at {pc:#x}")
            frames.add((pc - va, delta))
        if m == "b" or m.startswith("b.") or m in ("cbz", "cbnz", "tbz", "tbnz"):
            pending.append((inst.operands[-1].imm, live))
        if m != "b":
            pending.append((pc + 4, live))
    return {"register_reads": dict(sorted(uses.items())), "stack_alloc": [list(s) for s in sorted(frames)],
            "entry_op": instructions[va].mnemonic}


def symbols(p):
    out = dict(p["functions"])
    for key, t in p["tables"].items():
        out[key] = None if t is None else t[0]
    for key, v in p["extensions"].items():
        check(key not in out, f"duplicate target {key}")
        out[key] = v
    return out


def verify_row(cs, eg, key, addr, row, names):
    lvl = row["level"]
    check(lvl in LEVELS and bool(row["basis"]), f"{key}: evidence absent")
    if lvl == "MISSING":
        check(addr is None and set(row) == {"level", "basis"}, f"{key}: invented address")
        return
    va = number(addr)
    if lvl == "LIVE_VERIFIED":
        check(row.get("live_source") == "operator-prior-C120", f"{key}: live provenance absent")
    kind, length = row["kind"], number(row["bytes"])
    check(length > 0 and row.get("use"), f"{key}: missing purpose")
    if kind in ("function", "probe"):
        observed = observe(cs, eg, va, length)
        check(observed == row["aapcs64"], f"{key}: argument flow or frame mismatch")
        check(digest(view(eg, va, length)) == row["sha256"], f"{key}: code hash mismatch")
        if kind == "function":
            check(key not in ("ui.current-task-probe", "ptp.tail"), f"{key}: interior site")
    elif kind in ("rom", "rw-init"):
        if kind == "rw-init":
            check(RW <= va <= RW_END - length, f"{key}: bad initialized data range")
            va = va - RW + ROM_RW
        else:
            check(RX_END <= va < END, f"{key}: bad data range")
        check(digest(view(eg, va, length)) == row["sha256"], f"{key}: data hash mismatch")
    else:
        check(kind == "bss" and 0xA02C15000 <= va <= 0xA04E1E000 - length
              and va % min(8, length) == 0, f"{key}: bad zero-fill range/alignment")
        check(row.get("references") and "sha256" not in row, f"{key}: BSS needs code references")
    for r in row.get("references", ()):
        pc = number(r["at"])
        check(RX <= pc <= RX_END - 32 and pc % 4 == 0, f"{key}: bad reference")
        actual = materialized(eg, pc)
        check(actual == number(addr) and digest(view(eg, pc, 32)) == r["sha256"],
              f"{key}: address materialization changed at {pc:#x}")
    for edge in row.get("edges", ()):
        pc = number(edge["at"])
        dest = edge["to"]
        target = number(names[dest]) if dest in names else number(dest)
        check(RX <= pc < RX_END and RX <= target < RX_END and pc % 4 == 0
              and (target == number(addr) or number(addr) <= pc < number(addr) + length),
              f"{key}: disconnected code edge")
        check(branch(eg, pc) == (edge["op"], target), f"{key}: branch mismatch at {pc:#x}")


def directory_contract(p, eg, cs):
    reader = 0x408C08C0
    check(number(p["functions"]["camera.card.directory.next"]) + 48 == 0x402E7260,
          "directory next veneer")
    for pc in (0x402E7260, 0x402E7594, 0x402E75E0):
        check(branch(eg, pc) == ("bl", reader), "directory reader consumers")
    for pc in (0x408C0954, 0x408C0A90):
        check(branch(eg, pc) == ("bl", number(p["extensions"]["card.drive-status"])),
              "directory drive validation")
    fields = {
        0x408C08E8: "mov x19, x1", 0x408C08EC: "lsr w20, w0, #0x10",
        0x408C08F4: "mov x26, x19", 0x408C0904: "strh wzr, [x26, #0xe]!",
        0x408C09D4: "strb w8, [x19, #0x20e]", 0x408C0A20: "str w8, [x19, #0x218]",
        0x408C0A28: "str w9, [x19, #0x21c]", 0x408C0AB0: "mov w23, #0x30",
        0x408C0AB8: "movk w23, #0x8000, lsl #16"
    }
    for pc, expected in fields.items():
        decoded = list(cs.disasm_lite(view(eg, pc, 4), pc))
        check(len(decoded) == 1 and " ".join(decoded[0][2:]) == expected,
              f"directory ABI mismatch at {pc:#x}")


def check_ops(cs, eg, fields):
    for pc, expected in fields.items():
        instruction = list(cs.disasm_lite(view(eg, pc, 4), pc))
        check(len(instruction) == 1 and " ".join(instruction[0][2:]).rstrip() == expected,
              f"instruction contract at {pc:#x}")


def auxiliary_contract(p, eg, cs):
    """Independent consumers and side effects of five optional entry points."""
    x = p["extensions"]
    expected = {"font.select": 0x4089464c, "ptp.header": 0x40804230,
                "rtos.printf": 0x40c05710, "boot.legacy-callee": 0x40185d98,
                "card.format-mbr": 0x402ec668}
    for name, addr in expected.items():
        check(number(x[name]) == addr, f"optional entry {name}")
    # A font destructor clears any matching face in four slots. The
    # selector invalidates two cached fields only when the pointer changes.
    check(branch(eg, 0x40895458) == ("bl", expected["font.select"]), "face detach")
    check_ops(cs, eg, {
        0x40894654: "and w9, w2, #0xff", 0x40894658: "cmp w9, #3",
        0x40894670: "add x10, x8, #0xe8", 0x40894684: "str x1, [x10, x9, lsl #3]",
        0x40894688: "mov w9, #0x48d0", 0x40894698: "str w11, [x8, #0xe0]",
        0x40895444: "ldr x8, [x8, #0xe8]", 0x40895450: "mov x1, xzr",
        0x40895454: "mov w2, w20", 0x40895464: "cmp x20, #4"
    })
    # The PTP header veneer returns the shared descriptor, not its payload.
    check(branch(eg, expected["ptp.header"]) == ("b", 0x40356da8) and
          materialized(eg, 0x40356da8) == 0xa0331f7a8, "PTP header slot")
    check_ops(cs, eg, {0x40356db8: "ldr x0, [x8]", 0x40356dbc: "ret"})
    for caller in (0x408135c4, 0x40836cb8):
        check(branch(eg, caller) == ("bl", expected["ptp.header"]), "PTP header caller")
        check_ops(cs, eg, {caller+4: "ldr w8, [x0]", caller+8: "sub w8, w8, #0xc"})
    # Variadic frame, format pointer and va_list forwarded to backend.
    check(branch(eg, 0x40c0581c) == ("bl", 0x40c05824), "print dispatch")
    check_ops(cs, eg, {0x40c05720: "mov x19, x0", 0x40c0572c: "stp q0, q1, [sp]",
                       0x40c05730: "stp x6, x7, [sp, #0xb0]", 0x40c0573c: "str x1, [sp, #0x88]",
                       0x40c0580c: "add x2, sp, #0xe0", 0x40c05814: "mov x1, x19"})
    # Both boot tails enter the same IRQ-rejecting current-task handoff.
    for pc in (0x40d6de54, 0x40d6df10):
        check(branch(eg, pc) == ("bl", expected["boot.legacy-callee"]), "legacy boot call")
    check(branch(eg, 0x40185f40) == ("bl", 0x40189a20), "current-task switch")
    check_ops(cs, eg, {0x40185db4: "ldr w9, [x9, #0x50]", 0x40185dc0: "mov w0, #-0x19",
                       0x40185e70: "ldr x19, [x20]", 0x40189a2c: "str x9, [x8, #0x78]",
                       0x40189a30: "ldr x9, [x8, #8]", 0x40189a34: "str x9, [x8]"})
    # Static only. FAT boot sector and first MBR partition offsets, plus
    # the caller's pointer pair and the adjacent two 32-bit fields.
    check(branch(eg, 0x402e3638) == ("bl", expected["card.format-mbr"]), "partition caller")
    check_ops(cs, eg, {
        0x402e362c: "ldr x0, [x19, #8]", 0x402e3630: "ldr x1, [x19, #0xe8]",
        0x402e3634: "ldp w2, w3, [x19, #0xf4]", 0x402e363c: "str w0, [x19, #0x110]",
        0x402ec844: "strb wzr, [x23, #0x1be]", 0x402ec858: "mov w28, #0xaa55",
        0x402ec868: "strh w28, [x23, #0x1fe]", 0x402ec958: "strh w28, [x24, #0x1fe]",
        0x402ecd24: "strb w8, [x23, #0x1ca]", 0x402ecd2c: "strb w11, [x23, #0x1c2]",
        0x402ecd44: "strb w22, [x23, #0x1c6]"
    })


def gui_contract(p, eg, cs):
    """Derive IDs and pool sizes independently of the other camera profiles."""
    port, x, meta = p["port"], p["extensions"], p["gui_layout"]
    pool = number(x["gui.pool-descriptors"])
    check(RW <= pool <= RW_END - 48 and materialized(eg, 0x403A2630) == pool, "object pools")
    for i, k in enumerate(("GUI_VALUE_STRIDE", "GUI_ROW_STRIDE")):
        rec = ROM_RW + pool - RW + 24*i
        n, stride = word(eg, rec, 2), word(eg, rec+4, 2)
        start, used = word(eg, rec+8, 8), word(eg, rec+16, 8)
        check(n == meta["bank_counts"][i] and n > 0 and stride == port[k]
              and RAM <= start < used < RAM_END - n and used - start == n * stride, k)
    for pc, target in ((0x403FD6FC, "gui.find-row"), (0x403FE63C, "gui.row-child"),
                       (0x403FE630, "gui.row-init")):
        check(branch(eg, pc) == ("b", number(x[target])), target + " veneer")
    for pc, dest in ((0x403BCCB4, 0x403FE63C), (0x403BCCD0, 0x403FE63C),
                     (0x40515BE8, 0x403FE63C), (0x40515BF8, 0x40403228),
                     (0x403E0988, 0x403FD6FC), (0x404D6B28, 0x403FD6FC),
                     (0x403369D4, number(p["functions"]["camera.menu.text.get"])),
                     (0x40336B24, number(p["functions"]["camera.menu.text.get"]))):
        check(branch(eg, pc) == ("bl", dest), f"GUI consumer {pc:#x}")
    check(materialized(eg, 0x4032A0AC) == number(x["gui.row-draw"]), "row draw pointer")
    check(materialized(eg, 0x403E6FD0) == number(x["gui.page-stack"]), "current-page stack")
    value, arrow, title = (port["GUI_" + k + "_CHILD_ID"] for k in ("VALUE", "ARROW", "TITLE"))
    check(len({value, arrow, title}) == 3, "duplicate controls")
    check_ops(cs, eg, {
        0x403A2638: "mov w9, #0x18", 0x403A2644: "umaddl x13, w0, w9, x8",
        0x403A2698: "ldr x10, [x8, #8]", 0x403A269C: "ldrh w2, [x8, #4]",
        0x403A26A4: "madd x19, x2, x21, x10", 0x403A2838: "mov w0, w1",
        0x403A2894: f"mov w10, #{meta['child_slots']*8:#x}",
        0x403A28A0: "ldr x0, [x19]", 0x403A28A4: "cbnz x0, #0x403a28b8",
        0x403B0794: "mov w1, #1", 0x403DE350: "mov w1, #1",
        0x4046CAD4: "mov w1, #1", 0x404B72EC: "mov w1, #1",
        0x4032A0E8: f"str x8, [x19, #{meta['draw_offset']:#x}]",
        0x4032A11C: f"add x0, x19, #{meta['child_list_offset']:#x}",
        0x4032A70C: f"add x20, x0, #{meta['child_list_offset']:#x}",
        0x40330E58: f"add x20, x1, #{meta['row_list_offset']:#x}",
        0x403B2198: "mov w2, wzr", 0x403B21B0: f"mov w10, #{value:#x}",
        0x403B21CC: "str w10, [x22]", 0x403BCCAC: f"mov w1, #{value:#x}",
        0x40515BE4: f"mov w1, #{value:#x}",
        0x403B25BC: "mov w2, #1", 0x403B25E0: f"mov w8, #{arrow:#x}",
        0x403B25E8: "str w8, [x20]", 0x403BCCC8: f"mov w1, #{arrow:#x}",
        0x403DEB14: f"mov w14, #{title:#x}", 0x403DEB20: "str w14, [x19]",
        0x403E097C: f"mov w21, #{title:#x}", 0x404D6B20: f"mov w0, #{title:#x}",
        0x40338F74: "str w19, [x20]", 0x40338F94: "ldr w0, [x8]",
        0x40338FC8: "ldr w0, [x10]", 0x4033959C: "ldr x9, [x9, w0, sxtw #3]",
        0x403395B0: "ldr x8, [x8, w0, sxtw #3]",
    })
    nav = number(port["MENU_NAV_TABLE"])
    check(meta["navigation_rows"] == 55 and meta["terminal"] == 0x3f7, "event layout")
    check(port["MENU_BACK_CALLBACK"] == 0, "only the SDK no-op policy is supported")
    for row, event in zip((4, 10), meta["back_events"], strict=True):
        start = nav + row*32
        action = word(eg, start+8, 8)
        check(word(eg, start, 8) == event and word(eg, start+24, 8) == port["MENU_BACK_SELECTOR"]
              and RX <= action < RX_END, "setup back event")
        check_ops(cs, eg, {action: "ret"})
    for row, event in zip((5, 6, 9, 11), meta["select_events"], strict=True):
        start = nav + row*32
        check(word(eg, start, 8) == event and word(eg, start+8, 8) == 0x405B108C
              and word(eg, start+24, 8) == 0x2ed, "setup selection")
    check(word(eg, nav+54*32+24, 8) == port["MENU_STAY_SELECTOR"]
          and port["MENU_STAY_SELECTOR"] + 1 == port["MENU_BACK_SELECTOR"], "setup stay event")
    check(port["PTP_VERSION_CODE"] == 120, "C 1.20 version code")


def layout_checks(p, eg):
    f, t, x, port = (p[k] for k in ("functions", "tables", "extensions", "port"))
    layout = BASE + number(p["nor_layout_offset"])
    records = view(eg, layout, 3*40)
    check(digest(records) == "5047d8a4f8d7954623e626524dd35f3f15323ba0cb553aa0b5cb09ff0e72b038",
          "NOR layout fingerprint")
    offsets = (0, 0x160000, 0x5980000, P0_SIZE)
    for i, (start, size, _, label, phys) in enumerate(struct.iter_unpack("<5Q", records)):
        check(start == phys == 0x40000000 + offsets[i] and start+size == 0x40000000 + offsets[i+1]
              and RW <= label < RW_END, f"NOR partition {i}")
    check(number(p["boot_layout"]["eg_base"]) == BASE and
          number(p["boot_layout"]["p0_offset"]) == offsets[1] and END <= 0x40000000 + offsets[2] and
          list(map(number, p["boot_layout"]["reservation"])) == [0x401a0000, 0x40200000] and
          list(map(number, p["ddr_range"])) == [0xa00000000, RAM_END], "memory layout")
    for key, value in p["boot_layout"]["header"].items():
        check(word(eg, number(key), 8) == number(value), f"boot field mismatch at {key}")
    check(word(eg, 0x40168148, 8) + BASE == ROM_RW and word(eg, 0x401680D8, 8) == RW
          and word(eg, 0x401680D0, 8) == RW_END - RW, "data relocation")
    bss_end = word(eg, 0x401680F0, 8) + word(eg, 0x401680E8, 8)
    check(bss_end == 0xA04E1E000 and ((bss_end + 4096 + 16383) & ~16383) == 0xA04E20000,
          "BSS end/root guard")
    check(0xA04E20000 + 0x4000 + 0xC0000 <= word(eg, 0x40168008, 8), "stack collision")
    check(not any(view(eg, 0x401A0000, 0x60000)), "Loader reservation is occupied")
    check(p["card_boot_hooks"] == [x[k] for k in ("boot.drive-probe", "card.drive-index", "card.drive-status")],
          "unverified boot aliases")
    probe, drive, status = map(number, p["card_boot_hooks"])
    check(branch(eg, probe) == ("bl", drive) and branch(eg, probe + 16) == ("bl", status),
          "card probe call order")
    for pc, dest in p["card_capacity"]["chain"]:
        check(branch(eg, number(pc)) == ("bl", number(dest)), "card chain")
    check(p["card_capacity"]["loop"] == x["card.fcb-loop"] and
          p["card_capacity"]["error"] == x["card.capacity-error"], "FCB aliases")
    events = p["sysc_events"]
    for i in range(events["count"]):
        pos = number(x["boot.events"]) + i * events["stride"]
        check(word(eg, pos) == i, f"SYS event index {i}")
        label = word(eg, pos + 8, 8)
        check(digest(view(eg, label, 15)) == events["prefix_sha256"], f"SYS name prefix {i}")
    for name, tag in events["port"].items():
        entry = number(x["boot.events"]) + port[name]*events["stride"]
        label = word(eg, entry + 8, 8)
        n = tag["bytes"]
        check(16 <= n <= 128 and word(eg, label+n-1, 1) == 0 and
              digest(view(eg, label, n)) == tag["sha256"], f"SYS {name}")
    for k, ref in p["port_aliases"].items():
        check(port[k] == symbols(p)[ref], f"unbound port value {k}")
    for key, item in t.items():
        if item:
            check(item[1] == p["evidence"][key]["bytes"], f"{key}: table size differs")
    # Native GUI pointers in the initialized RAM image are read through the
    # boot copy descriptor, never interpreted as P0 file offsets.
    def relocated(v):
        check(RW <= v < RW_END, "invalid RW address")
        return ROM_RW + v - RW
    pages = p["native_pages"]
    page_start = BASE + number(pages["first"])
    counts = collections.Counter()
    for i in range(1, number(pages["stop"])):
        ident = word(eg, page_start + (i - 1) * 96)
        check(ident == 0 if i in pages["gaps"] else ident >> 16 == i, f"page identity {i}")
        counts[str(ident & 65535)] += 1
    check(dict(counts) == pages["kinds"], "page kinds")
    setup = page_start + (port["SETUP_PAGE_ID"] - 1) * 96
    desc = number(port["SETUP_DESCRIPTOR"])
    check(word(eg, setup + 80, 8) == desc, "setup page descriptor")
    for off, name in ((8, "HEADER"), (16, "ROWS"), (24, "EVENTS")):
        check(word(eg, relocated(desc) + off, 8) == number(port["SETUP_"+name]), name)
    check(word(eg, relocated(desc) + 32, 2) == port["SETUP_STOCK_ROW_COUNT"], "setup size")
    j = port["SETUP_TEMPLATE_ROW_INDEX"]
    check(0 <= j < port["SETUP_STOCK_ROW_COUNT"] and
          word(eg, number(port["SETUP_ROWS"]) + 44*j) == port["SETUP_TEMPLATE_TEXT_ID"]
          and word(eg, number(port["SETUP_ROWS"])) == port["SETUP_FIRST_TEXT_ID"]
          and word(eg, number(port["SETUP_EVENTS"]) + 8*j, 8) == number(port["MENU_NAV_TABLE"]),
          "setup row or event references")
    check(word(eg, number(port["MENU_NAV_TABLE"]) + 54*32, 8) == 0x3F7, "navigation terminal")
    ed = relocated(number(t["camera.ui.editor.template"][0]))
    check(word(eg, ed) == (716 << 16) + 2 and
          word(eg, relocated(word(eg, ed + 40, 8)), 8) == 0x405AED64 and
          branch(eg, 0x405AEDB4) == ("bl", number(f["camera.ui.editor.init"])), "editor template")
    for lang in range(port["STOCK_LANGUAGE_COUNT"]):
        index = word(eg, number(x["menu.text-offsets"]) + 8*lang, 8)
        attr = word(eg, number(x["menu.text-attrs"]) + 8*lang, 8)
        count = port["STOCK_TEXT_COUNT"]
        check(index == 0x431A2E50 + 4*(count + 1)*lang and attr == 0x438778A8 + count*lang,
              f"locale dimensions {lang}")
        pool = word(eg, number(x["menu.text-pools"]) + 8*lang, 8)
        check(pool + word(eg, index + count*4) <= END, "string pool outside EG")
    check(word(eg, number(x["menu.fonts"]) + 16*8, 8) == number(port["FONT_FALLBACK_DATA"]) and
          word(eg, number(x["menu.font-sizes"]) + 16*4) == number(port["FONT_FALLBACK_BYTES"]),
          "fallback font extent")


def menu_contract(d, eg, cs):
    """Bound the dispatcher, graphics descriptors and the two menu groups."""
    x, a = d["extensions"], d["menu_audit"]
    cond, ui = d["ui_condition_abi"], d["ui_dispatch_sites"]
    pc = number(x[cond["window"]])
    check(pc == 0x40514140 and number(cond["condition_call"]) == pc+164 and
          number(cond["return_address"]) == pc+168 and number(cond["action_call"]) == 0x40514364 and
          cond["source_page"] == "x20" and cond["selected_event"] == "x22" and
          cond["ordinary_arguments"] is False and cond["stride"] == 32, "condition call window")
    check_ops(cs, eg, {
        pc+4: "mov x20, x0", 0x40514150: "ldr x23, [x20, #0x50]",
        0x40514190: "add x22, x8, x9, lsl #5", 0x405141d0: "add x22, x8, x9, lsl #5",
        0x405141d4: "mov x24, x22", 0x405141d8: "ldr x23, [x24, #8]!",
        0x405141dc: "ldr x8, [x24, #8]", pc+164: "blr x8", pc+168: "tbz w0, #0, #0x40514380",
        0x40514360: "add x0, sp, #8", 0x40514364: "blr x23", 0x40514380: "mov w0, #0x6e2"
    })
    check(len(ui["loops"]) == len(ui["poll_sp_offsets"]) == 5 and
          number(ui["wake_mask"]) == 0x200000 and len(ui["wake_calls"]) == 4, "UI wait/poll witnesses")
    for (_, poll), off in zip(ui["loops"], ui["poll_sp_offsets"], strict=True):
        imm = str(off) if off < 10 else hex(off)
        check_ops(cs, eg, {number(poll)-4: f"add x0, sp, #{imm}" if off else "mov x0, sp"})
    for site in map(number, ui["wake_calls"]):
        check(branch(eg, site) == ("bl", number(x["ui.event-group"])) and
              branch(eg, site+8) == ("bl", number(x["ui.event-set"])), "UI wake call edges")
        check_ops(cs, eg, {site+4: "mov w1, #0x200000"})
    base, count, stride = number(x["menu.icons"]), a["icon_records"], a["icon_stride"]
    check((count, stride) == (6640, 24) and d["evidence"]["menu.icons"]["bytes"] == count*stride,
          "icon extent")
    check_ops(cs, eg, {0x40339074: "str x0, [x8]", 0x403390cc: "mov w10, #0x18",
                       0x403390d4: "smaddl x8, w8, w10, x9", 0x403390e0: "ldr w8, [x8, #4]",
                       0x403390f0: "ldr x8, [x8, #0x10]"})
    check(branch(eg, 0x403fb064) == ("bl", number(x["menu.icon-bind"])), "icon registration")
    ptr = word(eg, base+16, 8)
    for i in range(count):
        pos = base + stride*i
        check(word(eg, pos+16, 8) == ptr and RX_END <= ptr <= base, f"icon pointer {i}")
        ptr += word(eg, pos+4)
    check(0 <= base-ptr < 8, "icon data extent")
    def unit(va):
        return (va-0x40000000) // 65536
    for ident in map(number, a["icon_anchor_ids"]):
        pos = base + stride*ident
        check(ident < count and [unit(word(eg, pos+16, 8)), unit(pos)] == a["icon_units"],
              "icon reference units")
    check(set(a["main"]) == {"143", "356"} and len(a["shared_text_ids"]) == 7, "main pages")
    for key, stats in a["main"].items():
        desc, header, rows, events = (number(x["menu.main-"+key+"-"+suffix]) for suffix in
                                     ("descriptor", "header", "rows", "events"))
        page = BASE + d["native_pages"]["first"] + (int(key)-1)*96
        rec = ROM_RW + desc-RW
        check(word(eg, page+80, 8) == desc and word(eg, rec+32, 2) == 7 and
              [word(eg, rec+j, 8) for j in (8, 16, 24)] == [header, rows, events] and
              unit(rows) == stats["unit"], "main page descriptor "+key)
        for i, text in enumerate(a["shared_text_ids"]):
            check(word(eg, rows+i*44) == text, "main menu texts")
            start = word(eg, events+i*8, 8)
            n = stats["events_per_row"]
            check(1 <= n <= 64 and all((word(eg, start+j*32) == 0x3f7) == (j == n-1)
                                       for j in range(n)), "main menu terminal "+key)
        check(word(eg, rows+5*44+20) == number(a["icon_anchor_ids"][0]) and
              a["shared_text_ids"][5] == a["text_id"], "text/icon binding")
    n = d["port"]["STOCK_TEXT_COUNT"]
    for i in range(d["port"]["STOCK_LANGUAGE_COUNT"]):
        index = word(eg, number(x["menu.text-offsets"])+8*i, 8)
        pool = word(eg, number(x["menu.text-pools"])+8*i, 8)
        offsets = struct.unpack("<"+"I"*(n+1), view(eg, index, 4*(n+1)))
        check(offsets[0] == 0 and all(b >= a for a, b in zip(offsets, offsets[1:])) and
              RX_END <= pool <= END-offsets[-1], f"locale {i} extent")
        if str(i) in a["language_units"]:
            k = a["text_id"]
            check([unit(index+4*k), unit(pool+offsets[k])] == a["language_units"][str(i)],
                  f"locale {i} anchor")


def inventory(p, template=None):
    check(p["target"] == "z5ii-c120" and p["sha256"] == p["module_identity"] == EG_SHA
          and p["bytes"] == END - BASE and p["emulation_only"] is True, "invalid target identity")
    check(len(p["functions"]) == 80 and len(p["tables"]) == 6, "incomplete inventory")
    if template:
        ref = profile(template)
        check(ref["target"] == "z63-c201" and
              digest(json.dumps(ref, sort_keys=True, separators=(",", ":")).encode()) ==
              "cb7ea3a23547881711123a579cee42367fb97a4962072ba7560e884d40a58799",
              "unexpected comparison target or template revision")
        for k in ("functions", "tables", "port", "displaced_sites"):
            check(set(p[k]) == set(ref[k]), f"{k}: different key set from reference")
    names = symbols(p)
    check(len(names) == len(p["evidence"]) and set(names) == set(p["evidence"]), "evidence keys")
    check(len(set(p["functions"].values()) - {None}) == sum(v is not None for v in p["functions"].values()),
          "aliased platform functions")
    targets = {"system_original": "loader.system-dispatch", "navigate_original": "menu.navigate",
               "ptp_original_lookup": "ptp.lookup", "ptp_original_session": "ptp.session",
               "ptp_original_operations": "ptp.operations", "rtos_original_printf": "rtos.printf"}
    check(p["displaced_sites"] == {"fx_z63_"+k: v for k, v in targets.items()} and
          all(names[v] and p["evidence"][v]["kind"] == "function" for v in targets.values()),
          "displaced site coverage")
    check(set(p["port_evidence"]) == set(p["port"]), "port evidence coverage")
    for k, value in p["port"].items():
        ev = p["port_evidence"][k]
        check(ev["level"] in LEVELS and ev["source"] and
              (value is None) == (ev["level"] == "MISSING"), f"port evidence {k}")
        if k in p["port_aliases"]:
            check(ev["source"] == p["port_aliases"][k] and
                  ev["level"] == p["evidence"][ev["source"]]["level"], f"alias provenance {k}")
        if value is None:
            check(p["port_missing"].get(k), f"missing explanation for {k}")
    check(all(k in p["port"] and p["port"][k] is None for k in p["port_missing"]), "stale missing entry")
    check(p["boot_drive"] == "A" and p["abi"] == {"loader": 3, "core_port": 3, "wlm": 2, "el0_service": 1},
          "unexpected boot configuration")
    return names


def verify(p, eg, template=None, pin=True):
    names = inventory(p, template)
    check(len(eg) == END - BASE and digest(eg) == EG_SHA, "EG identity mismatch")
    cs = disassembler()
    for k, v in names.items():
        row = p["evidence"][k]
        if k in p["functions"]:
            check(v is None or row["kind"] == "function", f"{k}: function type")
            if v is not None:
                args = row["inputs"]
                check(isinstance(args, list) and len(args) <= 8 and row["test"], f"{k}: call contract")
                for i, role in enumerate(args):
                    check(len(role.split()) == 2 and role[:2] in ("x"+str(i), "w"+str(i)),
                          f"{k}: register order")
                for used in row["aapcs64"]["register_reads"]:
                    index = REGS[used]
                    check(index < len(args) and (used.startswith("w") or args[index].startswith("x")),
                          f"{k}: incompatible input {used}")
        verify_row(cs, eg, k, v, row, names)
    for a, b in p["ui_dispatch_sites"]["loops"]:
        check(branch(eg, number(a)) == ("bl", number(names["ui.wait"])) and
              branch(eg, number(b)) == ("bl", number(names["ui.poll"])), "UI loop call pair")
    for a in p["font_sites"]["enter"]:
        check(branch(eg, number(a)) == ("bl", number(names["font.lock"])) and
              branch(eg, number(a)+28) == ("bl", number(names["font.unlock"])), "font lock pair")
    directory_contract(p, eg, cs)
    auxiliary_contract(p, eg, cs)
    gui_contract(p, eg, cs)
    layout_checks(p, eg)
    menu_contract(p, eg, cs)
    if pin:
        fingerprint = digest(json.dumps(p, sort_keys=True, separators=(",", ":")).encode())
        check(fingerprint == (ROOT / "targets" / "z5ii-c120.sha256").read_text().strip(),
              "semantic profile digest mismatch")
    summary = {}
    for group in ("functions", "tables", "extensions"):
        levels = collections.Counter(p["evidence"][k]["level"] for k in p[group])
        summary[group] = {lv: levels[lv] for lv in LEVELS}
    summary["port"] = {lv: sum(e["level"] == lv for e in p["port_evidence"].values()) for lv in LEVELS}
    return summary


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--firmware", "--p0", required=True, type=Path, help="read-only P0 or exact EG")
    ap.add_argument("--profile", type=Path, default=DEFAULT)
    ap.add_argument("--template", type=Path, help="also compare the z63-c201 inventory")
    args = ap.parse_args()
    try:
        result = verify(profile(args.profile), read_eg(args.firmware), args.template)
    except (OSError, ValueError, KeyError, TypeError, IndexError, OverflowError, struct.error) as exc:
        detail = exc.strerror if isinstance(exc, OSError) else str(exc)
        print(f"FAIL: {detail}", file=sys.stderr)
        return 1
    print(json.dumps({"target": "z5ii-c120", "eg_sha256": EG_SHA, "verified": result}, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
