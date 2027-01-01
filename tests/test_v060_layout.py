#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Konestra-Z5II v0.7.0 Offline Layout, Glyph Coverage & Binary Safety Audit.
Zero bare `assert`s — runs identically under `python3 -B` and `python3 -OB`!"""
from __future__ import annotations

import hashlib
import json
import os
import re
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "host"))

import build_m1_zplugin as zp
import v050
import v060


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise AssertionError(msg)


def check_v070_sd(profile: str, root: Path, eg: bytes, replayed: bytes) -> None:
    """Undo only the allowed BH-02e + W2-Wind NOR edits and reproduce the exact 23U RC2 plugin."""
    from capstone import Cs, CS_ARCH_ARM64

    pinned = {
        "v060-release": "2719b82ad4d8513817fe171eea74e358645a59402626a1e4e6860bc0deb26652",
        "v060-dev": "066317c22b4e9855c0b6599930067ad9bd006814c21a11eae5b48f6af87d18ca",
    }
    low = 0x401F0000 - zp.EG_BASE_VA
    u31 = bytearray(replayed[low:low + 65536])
    require(struct.unpack_from("<I", u31, 0x1064)[0] == zp.encode_arm64_b(0x401F1064, 0x401F3200),
            "BH-02e branch missing")
    require(hashlib.sha256(u31[0x3200:0x3520]).hexdigest() == v060.BH02E_SHA256,
            "linked BH-02e differs from the lab")

    dis = Cs(CS_ARCH_ARM64, 0)
    dis.skipdata = True
    for start, end in ((0, 0x31b8), (0x31d4, 0x9c7c), (0xd000, 0xed04)):
        for pc, _, op, args in dis.disasm_lite(u31[start:end], 0x401f0000 + start):
            require(not (op.startswith("f") or re.search(r"\b[vdqhsbzp][0-9]+\b", args)),
                    f"U31 FP/SIMD at {pc:#x}: {op} {args}")
            if 0x401f3200 <= pc < 0x401f3520:
                require(op != ".byte", f"invalid BH-02e instruction at {pc:#x}")

    base = bytearray(replayed)
    # Undo BH-02e branch + 800 B payload
    struct.pack_into("<I", base, low + 0x1064, zp.encode_arm64_b(0x401F1064, 0x401F2898))
    base[low + 0x3200:low + 0x3520] = bytes(800)
    # Undo W2 Wind press branch + U31 append + 7 U243 sites
    require(struct.unpack_from("<I", base, low + 0x4d74)[0] ==
            zp.encode_arm64_b(0x401f4d74, 0x401f4fa0), "press branch")
    struct.pack_into("<I", base, low + 0x4d74, 0xb9402611)
    base[low + 0x4f9c:low + 0x8000] = eg[low + 0x4f9c:low + 0x8000]
    for _, va, word in v060.WIND_SITES:
        struct.pack_into("<I", base, va - zp.EG_BASE_VA, word)
    manifest = json.loads((root / "manifest.json").read_bytes())
    tag = manifest["build_tag"].encode()
    require(len(tag) == 11 and base.count(tag) == 1, "U31 build identifier")
    old = {"v060-dev": b"v5-5b8a8ed6", "v060-release": b"v5-75739c22"}
    base = base.replace(tag, old[profile])
    previous, _ = zp.pack_saplugin_v6(eg, bytes(base))
    require(hashlib.sha256(previous).hexdigest() == pinned[profile], f"{profile} RC2 NOR drift")
    require(len(zp.replay_saplugin_v6(previous, eg)[1]["touched_phys_nor_units"]) == 23, "23U baseline")
    require(manifest.get("candidate") == "v0.7.0" and manifest.get("version") == "0.7.0" and
            manifest["experimental_no_go"] and not manifest["hardware_target"], "v0.7.0 hardware gate")
    port = (root / "FENESTRA/PORTS/P_D6280B.BIN").read_bytes()
    rx, _, rw = struct.unpack_from("<III", port, 80)
    mapped = (rx + rw + 4095) & ~4095
    require(mapped == manifest["ddr"]["port"]["mapped"] and max(len(port), mapped) <= 96 * 4096,
            f"{profile} Port size or mapping ({mapped} B)")
    require(b"Konestra Z5II v0.7.0" in port and b"Konestra Z5II v0.6.0" not in port, "About version")
    # The legacy card denylist must still name both sample files.
    require(not any(x.name.lower() in ("demo.wlm", "hello.wlm")
                    for x in (root / "FENESTRA").rglob("*")), "sample packaged")
    for word in ("FurryKON AF", "(Spektra)", "WebDrop", "胶片模拟", "胶片快门", "快门音",
                 "Frame Guides", "构图参考线", "Shutter & Wind Sound", "SOUNDS", "屏幕测试", "Hello 测试"):
        require(all(word.encode(enc) not in port for enc in ("utf-8", "utf-16le")),
                f"{profile} retired text present: {word}")
    for word in ("过片音", "Film Wind", "WIND.WAV", "NO_WIND_AUDIO.FLG", "主体识别", "Subject Detection", "Emulora (SpektraFilm)", "无线快传",
                 "Wireless Transfer", "立即停止", "Stop Transfer", "内存不足 未应用",
                 "Low RAM / Stock AF", "已保存 重启生效"):
        require(word.encode() in port, f"{profile} missing {word}")
    for word in ("Emulora 物理胶片", "All PCs"):
        require(word.encode("utf-16le") in port or word.encode() in port, f"{profile} missing {word}")
    # Inspect the linked code. The existing RAM validators already use AT.
    # Only the new paired R/W sequences count. Require the same VA register,
    # no load/store inside either sample, and exact PAR/DAIF restoration.
    code = [x for x, in struct.iter_unpack("<I", port)]
    endpoints = []
    for i in range(12, len(code)-7):
        if code[i] & ~31 != 0xd5087800 or code[i+3] != code[i] + 0x20:
            continue
        regs = [x & 31 for x in code[i-3:i+8]]
        require([x & ~31 for x in code[i-3:i+8]] == [
            0xd53b4220, 0xd5034fc0, 0xd5387400, 0xd5087800, 0xd5033fc0, 0xd5387400,
            0xd5087820, 0xd5033fc0, 0xd5387400, 0xd5187400, 0xd51b4220],
            "unexpected AT instruction sequence")
        require(regs[0] == regs[10] and regs[2] == regs[9] and
                len({regs[k] for k in (0, 2, 3, 5, 8)}) == 5, "AT register alias")
        # LLVM 21 emits MOVZ/MOVK for these fixed, unmapped-by-us VAs.
        va = 0
        for x in code[i-12:i-3]:
            if x & 31 != regs[3] or x & 0xff800000 not in (0xd2800000, 0xf2800000):
                continue
            shift = 16*((x >> 21) & 3)
            va = 0 if x & 0xff800000 == 0xd2800000 else va & ~(65535 << shift)
            va |= ((x >> 5) & 65535) << shift
        endpoints.append(va)
    # Both profiles translate dynamically selected AF and display pages.
    # Inlining of the two fixed Dev probes depends on the linker.
    require(endpoints and struct.pack("<3Q",0xa162d4000,0xa16400000,0xa16463000) in port,
            f"{profile} missing staging translations or page list")
    require([va for va in endpoints if va]==([0xa162d4000,0xa165ff000] if profile=="v060-dev" else []),
            "fixed Dev AT diagnostic endpoints")
    require((b"HUD unit / err" in port)==(profile=="v060-dev"),"Dev diagnostics isolation")
    print(f"  [OK] {profile} v0.7.0 23U baseline recovered (BH-02e + Wind), Port={len(port)} B, mapped={mapped} B, AT={list(map(hex,endpoints))}")


def check_lr_veneer(eg: bytes, u31: bytes) -> None:
    from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
    from unicorn import arm64_const as a64
    site=0x40801c0c
    branch=struct.unpack_from("<I",eg,site-0x40160000)[0]
    require(branch>>26 == 5,"U128 must use B, preserving LR")
    pc=site+(((branch&0x3ffffff)^0x2000000)-0x2000000)*4
    require(0x401f4800<=pc<0x401f8000,"bad U128 branch destination")
    for lr in (0x404059ec,0x404059e8,0x1404059ec,0,0x40803f6c):
        u=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
        u.mem_map(0x401f0000,65536)
        u.mem_write(0x401f0000,bytes(u31))
        u.mem_map(0x40802000,4096)
        u.mem_map(0x50000000,4096)
        regs=[getattr(a64,f"UC_ARM64_REG_X{i}") for i in range(31)]+[a64.UC_ARM64_REG_SP,a64.UC_ARM64_REG_NZCV]
        values=[0x12340000000000+i for i in range(30)]+[lr,0x50001000,0xb0000000]
        for r,v in zip(regs,values):
            u.reg_write(r,v)
        u.emu_start(pc,0,count=7)
        target=pc+36 if lr==0x404059ec else 0x408028b0
        require(u.reg_read(a64.UC_ARM64_REG_PC)==target and
                [u.reg_read(r) for r in regs]==values,f"U128 register/branch mismatch at LR={lr:#x}")


def check_dispatch(eg: bytes, u31: bytes) -> None:
    """Run the actual patched sites and U31 code. Model only EL1 translation
    and the calls out of U31. The C callbacks are separately sanitizer-tested."""
    from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn import arm64_const as a64

    probe = 0x401f4800
    require(struct.unpack_from("<I", u31, 0x480c)[0] == 0xd5087810, "EL1 probe moved")
    regs = [getattr(a64, f"UC_ARM64_REG_X{i}") for i in range(31)]
    stack, table, cb = 0x50002000, 0x50000000, 0x40300000
    ctrl = 0x401ff000
    count = 0
    for name, site, kind, _, _ in v060.HOOKS:
        if not name.startswith(("G9_u71", "G9_u82_photo", "G9_u82_video", "FONT_", "E1_")):
            continue
        getter = kind == "B"
        pack = name.endswith("mipu_2a")
        font = name.startswith("FONT_")
        video = name.startswith("E1_video")
        stock = (site+4 if getter else 0x40e4ddf0 if pack else 0x40894608 if font else
                 0x403f8d44 if name.startswith("G9_u71") else 0x40392d14)
        end = (0x40ef6ea4 if video else 0x40e97f40) if getter else site+4
        for state in ("offline", "live", "retiring"):
            u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
            u.mem_map(0x40000000, 0x1200000)
            u.mem_map(table, 8192)
            u.mem_write(0x401f0000, bytes(u31))
            u.mem_write(site, bytes(eg[site-0x40160000:site-0x40160000+4]))
            u.mem_write(ctrl+28, struct.pack("<I", 3))
            u.mem_write(ctrl+4, struct.pack("<I", 46 if state=="retiring" else 42))
            u.mem_write(ctrl+0x6a8, struct.pack("<I", int(state=="retiring")))
            if state!="offline":
                for off in (0x7b0, 0x7e0, 0x7e8):
                    u.mem_write(ctrl+off, struct.pack("<Q", cb))
                u.mem_write(ctrl+0x7a8, struct.pack("<Q", table))
                u.mem_write(table, struct.pack("<IIQQQ", 0x39445247,1,cb,cb,cb))
            args = [0xa00000000+i*128 for i in range(31)]
            args[19], args[20], args[30] = 0xa03132000 if getter else 1, 0, end
            for reg, value in zip(regs, args):
                u.reg_write(reg, value)
            u.reg_write(a64.UC_ARM64_REG_SP, stack)
            calls = []
            def visit(cpu, pc, size, data):
                sp = cpu.reg_read(a64.UC_ARM64_REG_SP)
                require(not sp%16, f"stack alignment {name}")
                if pc==probe:
                    cpu.reg_write(regs[17], 0xa00000000)
                    cpu.reg_write(a64.UC_ARM64_REG_PC, probe+32)
                elif pc in (stock, cb):
                    calls.append(pc)
                    values = [cpu.reg_read(x) for x in regs[:7]]
                    require(values[:2]==args[:2], f"bad args {name}")
                    if getter and pc==stock:
                        require(struct.unpack("<QQ", cpu.mem_read(sp,16))==(args[21],args[20]),
                                f"displaced STP {name}")
                        cpu.reg_write(a64.UC_ARM64_REG_SP, sp+32)
                        result = 1
                    elif getter:
                        want = [end,0xffffffff,0,int(video),args[19]] if len(calls)==1 else [
                            end,1,77,int(video),args[19]]
                        require(values[2:]==want, f"getter arguments {name}: {values}")
                        result = 77 if len(calls)==1 else values[3]
                    elif pack and pc==cb:
                        require(values[2]==int("still" in name), f"engine {name}")
                        result = 0
                    else:
                        if name.startswith("G9_u82"):
                            require(values[:5]==args[:5], f"x0..x4 summary {name}")
                        result = 0x721
                    cpu.reg_write(regs[0], result)
                    cpu.reg_write(a64.UC_ARM64_REG_PC, cpu.reg_read(regs[30]))
            u.hook_add(UC_HOOK_CODE, visit)
            u.emu_start(site, end, count=160)
            active = state=="live" or (state=="retiring" and (pack or font))
            expected = ([cb,stock,cb] if getter else [stock,cb] if pack else [cb]) if active else [stock]
            require(calls==expected and u.reg_read(a64.UC_ARM64_REG_PC)==end and
                    u.reg_read(a64.UC_ARM64_REG_SP)==stack and
                    [u.reg_read(x) for x in regs[19:]]==args[19:] and
                    u.reg_read(regs[0])==(1 if getter else 0x721), f"{name} {state}: {calls}")
            count += 1
    require(count==36, f"dispatch coverage {count}")
    print(f"  [OK] Unicorn: 5 U128 LR cases and {count} U47/U71/U82/U228/U263 dispatch cases")


def check_mr01(u31: bytes) -> None:
    """Execute the shipped resident checker/dispatcher, modelling the MMU
    result, Nikon reply primitive and the optional pinned SD callback."""
    from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn import arm64_const as a
    off = u31.index(struct.pack("<II",0x94f0,1))
    check,execute = struct.unpack_from("<QQ",u31,off+40)
    base,ctrl,req,cb,reply,end=0x401f0000,0x401ff000,0x50000000,0xa17030000,0x4080423c,0x50000100
    u=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
    for pos,size in ((base,65536),(req,8192),(cb,4096),(reply&~4095,4096)):
        u.mem_map(pos,size)
    u.mem_write(base,u31)
    calls=[]
    def hook(m,pc,size,_):
        if pc in (cb,reply):
            calls.append((pc,m.reg_read(a.UC_ARM64_REG_X1)))
            m.reg_write(a.UC_ARM64_REG_X0,1)
            m.reg_write(a.UC_ARM64_REG_PC,m.reg_read(a.UC_ARM64_REG_LR))
        elif base<=pc<ctrl:
            word=struct.unpack_from("<I",u31,pc-base)[0]
            if (word & ~31)==0xd5087800:
                m.reg_write(a.UC_ARM64_REG_PC,pc+4)
            if (word & ~31)==0xd5387400:
                m.reg_write(a.UC_ARM64_REG_X0+(word&31),0xa10000000)
                m.reg_write(a.UC_ARM64_REG_PC,pc+4)
    u.hook_add(UC_HOOK_CODE,hook)
    def run(which,selector=0x4d523031,length=32,gate=42,ptr=cb,stop=0,epoch=7,kind=1):
        calls.clear()
        u.mem_write(req,struct.pack("<IHHII16x",length,kind,0x94f0,4,selector))
        for pos,value in ((4,gate),(28,3),(0x6a0,0),(0x6a8,stop),(0x6ac,epoch),(0x6c8,7),(0x6d8,0)):
            u.mem_write(ctrl+pos,struct.pack("<I",value))
        u.mem_write(ctrl+0x7f0,struct.pack("<Q",ptr))
        u.reg_write(a.UC_ARM64_REG_X0,base+off)
        u.reg_write(a.UC_ARM64_REG_X1,req)
        u.reg_write(a.UC_ARM64_REG_LR,end)
        u.reg_write(a.UC_ARM64_REG_SP,req+8192)
        u.emu_start(which,end,count=500)
        require(u.reg_read(a.UC_ARM64_REG_PC)==end,"MR01 bad return")
        return calls.copy()
    for old in (0,0x46583130,0x46583131,0x4d354131,0x42485031,0x464b4233,0x464b5344):
        # FKB3/FKSD/zero belong to M4 only. The slim 0.5.2 and 0.6.0
        # targets have never included that dispatcher.
        expected=[(reply,0x201d)] if old in (0,0x464b4233,0x464b5344) else []
        require(run(check,old,16)==expected and u.reg_read(a.UC_ARM64_REG_X0)==int(not expected),
                f"legacy selector changed {old:#x}")
        require(run(check,old)==[(reply,0x201d)],"legacy selector routed to SD")
    for bad in (dict(ptr=0),dict(ptr=cb+1),dict(ptr=req),dict(stop=1),dict(gate=46),
                dict(gate=34),dict(epoch=8),dict(length=16),dict(kind=2)):
        require(run(execute,**bad)==[(reply,0x201d)],f"unexpected delegation {bad}")
    require(run(execute)==[(cb,0),(cb,1)],"MR01 callback phases")
    print("  [OK] Unicorn: 24 PTP legacy / MR01 cases")


def check_layout_and_zplugins(p0_path: Path) -> None:
    eg = zp.load_stock_eg(p0_path)
    # Verify all 35 W2 hook pre-images directly against C 1.20 ROM and check 0-byte overlap
    seen_vas: dict[int, str] = {}
    for name, va, kind, sym, stock_u32 in v060.HOOKS:
        require(va not in seen_vas, f"overlap at {va:#x}: {name} vs {seen_vas.get(va)}")
        seen_vas[va] = name
        got_u32 = struct.unpack_from("<I", eg, va - 0x40160000)[0]
        require(got_u32 == stock_u32,
                f"pre-image mismatch for {name}@{va:#x}: got {got_u32:#010x}, want {stock_u32:#010x}")
    require(len(seen_vas) == 35, f"expected 35 W2 hook sites, got {len(seen_vas)}")
    # Also verify disjointness from v050/v051/v052 base hook sites
    for bname, info_h in v050.hooks("v060-dev").items():
        bva = info_h[0]
        require(bva not in seen_vas, f"overlap with base hook {bname}@{bva:#x} vs {seen_vas.get(bva)}")
        seen_vas[bva] = bname
    print(f"  [OK] Pre-images & overlap: 35/35 W2 sites + {len(seen_vas) - 35} base sites verified against P0 (0 overlap)")

    expected_units = [
        31,46,47,51,56,60,65,71,82,98,128,201,207,210,212,214,215,216,228,243,252,256,263,269,
    ]
    require(len(expected_units) == 24, "must be exact 24U")
    require(29 not in expected_units, "U29 MUST be 0")
    require(83 not in expected_units, "U83 MUST be 0")

    for prof in ("v060-release", "v060-dev"):
        require(v060.UNITS[prof] == expected_units, f"{prof} unit list mismatch")
        bdir = ROOT / "build" / prof
        zpath = bdir / f"{prof}.zplugin"
        require(zpath.is_file(), f"missing {zpath}")
        raw = zpath.read_bytes()
        replayed, info = zp.replay_saplugin_v6(raw, eg)
        check_v070_sd(prof, bdir, eg, replayed)
        require(info["touched_phys_nor_units"] == expected_units,
                f"{prof} replayed NOR units mismatch: {info['touched_phys_nor_units']}")
        hist = zp.m5a_history(raw)
        require(hist["saphist2"] <= 190464, f"{prof} SAPHIST2 overflow: {hist['saphist2']}")
        for addr, stock in ((0x40894608,0xaa0003e8),(0x404059e8,0x940cd33f),
                            (0x4052d690,0xf81e0ff4)):
            require(struct.unpack_from("<I",replayed,addr-0x40160000)[0]==stock,
                    f"{prof} unexpected patch at {addr:#x}")
        for u in (58,64,95,105,131,133,137,231,234,245):
            off=(u-22)*65536
            require(eg[off:off+65536]==replayed[off:off+65536],f"obsolete U{u} patch")
        u31=replayed[9*65536:10*65536]
        ivac=[(0x401f0000+4*i,w) for i,(w,) in enumerate(struct.iter_unpack("<I",u31))
              if w & 0xffffffe0 == 0xd5087620]
        # Baseline v052 0x401f9ac8, relocated by the MR01 checker. No second
        # IVAC is permitted anywhere in U31, including data islands.
        require(ivac==[(0x401f9c14,0xd508762a)],f"U31 IVAC baseline mismatch: {ivac}")
        require(struct.pack("<I",0x15480000) not in u31,"DU0 literal in U31")
        check_lr_veneer(replayed,u31)
        check_dispatch(replayed,u31)
        check_mr01(u31)
        # Scan code after replay. The fragment has a distinct file envelope.
        tramp_slice = u31[0x4800:0x8000]
        fp_hits = 0
        for i in range(0, len(tramp_slice), 4):
            insn = struct.unpack_from("<I", tramp_slice, i)[0]
            if insn == 0:
                continue
            require((insn & 0xFFFFFFE0) != 0xD5087620, f"{prof}: dc ivac in U31 trampolines")
            # Check FP/SIMD opcodes (op0 bits [28:25] == 0b0111 or 0b1111)
            op0 = (insn >> 25) & 0xF
            if op0 in (0x7, 0xF):
                fp_hits += 1
        require(fp_hits == 0, f"{prof}: found {fp_hits} FP/SIMD insns in U31 trampolines")
        # Verify U29 and U83 are 100% untouched byte-for-byte
        for forbidden_u in (29, 83):
            off = forbidden_u * 0x10000 - 0x160000
            require(replayed[off:off + 0x10000] == eg[off:off + 0x10000],
                    f"{prof} touched forbidden U{forbidden_u}!")
        print(f"  [OK] {prof}: 24U exact, U29=0, U83=0, records={hist['records']}, "
              f"saphist2={hist['saphist2']} B ({hist['saphist2_free']} B free)")


def check_binary_safety_invariants() -> None:
    """Disassemble v060-release & v060-dev binaries and U31 trampolines."""
    for prof in ("v060-release", "v060-dev"):
        port_bin = ROOT / "build" / prof / "FENESTRA" / "PORTS" / "P_D6280B.BIN"
        frag_bin = ROOT / "build" / prof / "qemu" / "loader.fragment"
        require(port_bin.is_file() and frag_bin.is_file(), f"missing binaries for {prof}")

        pbytes = port_bin.read_bytes()
        fbytes = frag_bin.read_bytes()
        # 1. ZERO WDLOOP string / marker in production binary
        require(b"WDLOOP" not in pbytes and b"WDLOOP" not in fbytes, f"{prof}: WDLOOP found")
        # 2. ZERO ctrlWM writes (check literal marker and ctrl-page unauthorized strings)
        require(b"ctrlWM" not in pbytes and b"ctrlWM" not in fbytes, f"{prof}: ctrlWM found")
        # 3. ZERO DU0 0x15480000 literal or movz/movk pair in Port binary (only DU1 0x15484000 allowed)
        # A padding word followed by the low half of a relocated help pointer
        # can look like DU0 at an unaligned offset. Exempt only a proven pair
        # of UTF-16 help relocations, never an aligned literal or instruction.
        size, count = struct.unpack_from("<II", pbytes, 92)
        require(len(pbytes) == size + 4 * count, f"{prof}: bad relocation bounds")
        relocs = {off for off, in struct.iter_unpack("<I", pbytes[size:])}
        needle = struct.pack("<I", 0x15480000)
        hit = pbytes.find(needle)
        while hit >= 0:
            entry = hit + 2
            require(entry % 8 == 0 and entry in relocs and entry + 8 in relocs and
                    entry + 24 <= size, f"{prof}: DU0 literal at {hit:#x}")
            for lane in range(2):
                ptr, = struct.unpack_from("<Q", pbytes, entry + 8 * lane)
                length, = struct.unpack_from("<H", pbytes, entry + 16 + 2 * lane)
                require(ptr >= 128 and length and not (length & 1) and ptr + length + 2 <= size
                        and pbytes[ptr+length:ptr+length+2] == bytes(2),
                        f"{prof}: unverified DU0 overlap at {hit:#x}")
                label = pbytes[ptr:ptr+length].decode("utf-16le")
                require(chr(0) not in label and label.isascii() == bool(lane),
                        f"{prof}: invalid help pair at {entry:#x}")
            hit = pbytes.find(needle, hit + 1)
        rx_len = struct.unpack_from("<I", pbytes, 80)[0]
        rx_slice = pbytes[128:128 + rx_len]
        dc_ivac_hits = 0
        du1_movk_hits = 0
        du0_hits = 0
        words = [struct.unpack_from("<I", rx_slice, i)[0] for i in range(0, len(rx_slice) & ~3, 4)]
        for idx, insn in enumerate(words):
            # dc ivac, xN: 0xD5087620 | Rt
            if (insn & 0xFFFFFFE0) == 0xD5087620:
                dc_ivac_hits += 1
            # movk wN/xN, #0x1548, lsl #16: sf[31] 11100101 01 imm16(0x1548) Rd[4:0]
            if (insn & 0x7FFFFFE0) == (0x72A00000 | (0x1548 << 5)):
                du1_movk_hits += 1
                rd = insn & 0x1F
                # Check nearby preceding instruction setting same Rd to #0 (DU0) vs #0x4000 (DU1)
                prev_win = words[max(0, idx - 6):idx]
                for p in prev_win:
                    if (p & 0x7FFFFFE0) == (0x52800000 | (0x0000 << 5)) and (p & 0x1F) == rd:
                        du0_hits += 1
        require(dc_ivac_hits == 0, f"{prof}: found {dc_ivac_hits} `dc ivac` instructions in Port RX")
        require(du1_movk_hits >= 1, f"{prof}: DU1 0x1548xxxx movk missing in Port RX")
        require(du0_hits == 0, f"{prof}: DU0 0x15480000 sequence found in Port RX")



    # 6. Verify battery write-protect floor == 11 across source
    m3_src = (ROOT / "port-z5ii" / "m3_services.c").read_text(encoding="utf-8")
    e2_src = (ROOT / "port-z5ii" / "v060" / "emulora_e2_post.h").read_text(encoding="utf-8")
    require(".floor=11" in m3_src or ".floor = 11" in m3_src, "m3_services.c battery floor=11 missing")
    require("EM_E2_MIN_BATTERY    = 11" in e2_src, "emulora_e2_post.h battery floor=11 missing")
    print("  [OK] Binary safety invariants: 0 WDLOOP, 0 ctrlWM, only inherited U31 dc ivac (0x401F9AC8 -> 0x401F9C14), 0 DU0 writes, 0 U31 FP/SIMD, batt floor=11")


def check_widget_ia_and_glyphs(p0_path: Path) -> None:
    """Verify 100% W_PILL booleans (0 text 开/关) and 0 missing glyphs across F2 + FONT_V060.HIF."""
    ui_c = (ROOT / "port-z5ii" / "v060" / "v060_menu_ui.c").read_text(encoding="utf-8")
    help_inc = (ROOT / "port-z5ii" / "v060" / "v060_menu_help.inc").read_text(encoding="utf-8")
    wave_h = (ROOT / "port-z5ii" / "v050" / "wave_menu.h").read_text(encoding="utf-8")
    wave_p = (ROOT / "port-z5ii" / "v050" / "wave_pages.inc").read_text(encoding="utf-8")

    # Check ZERO boolean "开"/"关" text toggles in v060_menu_ui.c value tables
    require('{"关", "开"}' not in ui_c and '{"OFF", "ON"}' not in ui_c,
            "Found forbidden text boolean toggle in v060_menu_ui.c")
    require("V060_KIND_PILL" in ui_c, "Missing V060_KIND_PILL")

    # Extract all non-ASCII characters appearing inside C string literals across v0.6.0 menu + help
    # (Strip C comments first so developer comments aren't mistaken for UI strings)
    def strip_comments(src: str) -> str:
        src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
        src = re.sub(r"//.*", "", src)
        return src

    c_str_re = re.compile(r'"((?:[^"\\]|\\.)*)"')
    ui_chars: set[int] = set()
    for path in (
        ROOT / "port-z5ii" / "v060" / "v060_menu_ui.c",
        ROOT / "port-z5ii" / "v060" / "v060_menu_help.inc",
        ROOT / "port-z5ii" / "v060" / "v060_runtime.inc",
        ROOT / "port-z5ii" / "v050" / "wave_menu.h",
        ROOT / "port-z5ii" / "v050" / "wave_pages.inc",
    ):
        cleaned = strip_comments(path.read_text(encoding="utf-8"))
        for m in c_str_re.finditer(cleaned):
            s = m.group(1)
            for ch in s:
                cp = ord(ch)
                if cp >= 0x80:
                    ui_chars.add(cp)

    # Parse stock P0 F2 (937 codepoints) via host/sc_font.py + build/v060-assets/FONT_V060.HIF (120 codepoints)
    import sc_font

    def parse_hif01_cmap(blob: bytes) -> set[int]:
        require(blob[:4] == b"hif\x01", "invalid hif\\x01 magic")
        a, ix, rec = struct.unpack_from("<3I", blob, 40)
        flags = struct.unpack_from("<H", blob, 6)[0]
        if flags & 4:
            cnt_t = blob[a]
            tables = {blob[i]: struct.unpack_from("<I", blob, i + 1)[0]
                      for i in range(a + 1, a + 1 + cnt_t * 5, 5)}
            a += tables[0]
        n = struct.unpack_from("<H", blob, a)[0]
        cps: set[int] = set()
        for cp, gid, length in struct.iter_unpack("<3H", blob[a + 8 : a + 2 + n * 6]):
            for k in range(length):
                cps.add(cp + k)
        return cps

    with p0_path.open("rb") as pf:
        pf.seek(sc_font.F2_OFFSET)
        f2_raw = pf.read(sc_font.F2_BYTES)
    f2_cps = set(sc_font.parse_f2(f2_raw).keys())
    require(len(f2_cps) == 937, f"expected 937 stock F2 glyphs, got {len(f2_cps)}")

    font_path = ROOT / "build" / "v060-assets" / "FONT_V060.HIF"
    require(font_path.is_file(), "missing build/v060-assets/FONT_V060.HIF")
    font_bytes = font_path.read_bytes()
    require(len(font_bytes) == 42570, f"unexpected FONT_V060.HIF size: {len(font_bytes)}")
    require(hashlib.sha256(font_bytes).hexdigest() ==
            "2fb26f8087eb08153a349d596db78249a7a233c4f684284db9eaef8d4bc1c5e2",
            "FONT_V060.HIF SHA-256 mismatch")
    u47_cps = parse_hif01_cmap(font_bytes)
    require(set(map(ord, "物理片内存不足未应用")) <= f2_cps and ord("胶") in u47_cps,
            "F2 status and U47 title glyphs")
    require(set(map(ord, "Emulora FilmAT RWFF/0123456789ABCDE!-")) <= f2_cps,
            "stock-safe title / diagnostic characters")
    require(0x5f in u47_cps, "U47 must cover filename underscore")
    require(len(u47_cps) == 120, f"expected 120 U47 glyphs, got {len(u47_cps)}")
    require(len(f2_cps & u47_cps) == 0, "U47 must have 0 overlap with stock F2")

    help_src = (ROOT / "port-z5ii/v060/v060_menu_help.inc").read_text(encoding="utf-8")
    notes = re.findall(r'V060_HELP\((\w+),\s+u"([^"]+)",\s+"([^"]+)"\)', help_src)
    require(len(notes) == 53, "bilingual help list incomplete")
    # M-02 (R294): verify v060_help_resolve falls back to fid=2-safe English when !v060_font_online().
    require("if (language == 8 && v060_font_online())" in ui_c,
            "M-02: v060_help_resolve must gate Chinese help on v060_font_online()")
    for name, zh, en in notes:
        for text, cmap in ((zh, f2_cps | u47_cps), (en, f2_cps)):
            missing_chars = set(map(ord, text.replace("\\n", ""))) - cmap
            require(not missing_chars, f"unrenderable help {name}: {missing_chars}")
            require(len(text.split("\\n")) <= 8, f"too many lines in {name}")
        # Native Page 7 clips fid=2 after 31 full-width Latin cells.
        require(max(map(len, en.split("\\n"))) <= 31, f"F2 help clipped: {name}")
        en_only_missing = set(map(ord, en.replace("\\n", ""))) - f2_cps
        require(not en_only_missing, f"fid=2 fallback missing {name}: {en_only_missing}")
    labels=(ROOT / "port-z5ii" / "m2_menu.c").read_text(encoding="utf-8")
    fallback=labels.split("static const char *stock_font_label",1)[1].split("if (s &&",1)[0]
    for text in re.findall(r',"([^"]+)"\}',fallback):
        missing_f2={ch for ch in text if ord(ch)>=128 and ord(ch) not in f2_cps}
        require(not missing_f2,f"F2 fallback missing {missing_f2} in {text}")
    pairs=dict(re.findall(r'\{"([^"]+)","([^"]+)"\}',fallback))
    enhanced = "兽装强化 (BH-02d)"
    plain = "Fursuit Enhance (BH-02d)"
    require(f'v060_font_online() ? "{enhanced}" : "{plain}"' in wave_p,
            "BH-02d must select the stock-safe title before HIF is online")
    require(pairs["兽装专属图标"] == "专属图标", "AF icon fallback")
    for title in (plain, "Wolf Icon", "专属图标"):
        require(set(map(ord, title)) <= f2_cps, f"F2 {title}")
    for title in (enhanced, plain):
        require(title in ui_c and title in wave_p, f"missing AF label {title}")
    require(enhanced in dict((name, zh) for name, zh, en in notes)["AF_BH02D"],
            "BH-02d help title")
    pairs[enhanced] = plain
    for label in ("Subject Detection", "QWERTY"):
        require(label in pairs and set(map(ord,pairs[label])) <= f2_cps, f"F2 {label}")
    for ui in ("v060/v060_menu_ui.c","v050/wave_menu.h","v050/wave_pages.inc"):
        src=strip_comments((ROOT/"port-z5ii"/ui).read_text(encoding="utf-8"))
        for label in c_str_re.findall(src):
            if any(ord(c)>=128 and ord(c) not in f2_cps for c in label):
                require(label in pairs,f"no fallback for {label} in {ui}")
    covered = f2_cps | u47_cps
    missing = sorted(cp for cp in ui_chars if cp not in covered)
    if missing:
        chars = "".join(chr(c) for c in missing)
        raise AssertionError(f"Missing {len(missing)} glyphs in F2+U47: {chars} ({[hex(c) for c in missing]})")
    print(f"  [OK] Glyph coverage: {len(ui_chars)} unique non-ASCII UI+53-help chars, "
          f"0 missing (F2={len(f2_cps)} + U47={len(u47_cps)} = {len(covered)}, 0 overlap)")


def main() -> int:
    p0_str = os.environ.get("Z5II_P0")
    require(bool(p0_str), "set Z5II_P0 environment variable to local C 1.20 NOR image")
    p0_path = Path(p0_str)
    require(p0_path.is_file(), f"P0 image not found: {p0_path}")
    print("=== Konestra-Z5II v0.7.0 Offline Layout, Glyph & Binary Safety Audit ===")
    check_layout_and_zplugins(p0_path)
    check_binary_safety_invariants()
    check_widget_ia_and_glyphs(p0_path)
    print("PASS test_v060_layout (all checks green)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
