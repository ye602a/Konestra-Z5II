#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Konestra-Z5II v0.6.0 Offline Layout, Glyph Coverage & Binary Safety Audit.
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


def check_layout_and_zplugins(p0_path: Path) -> None:
    eg = zp.load_stock_eg(p0_path)
    # Verify all 40 new v0.6.0 hook pre-images directly against C 1.20 ROM and check 0-byte overlap
    seen_vas: dict[int, str] = {}
    for name, va, kind, sym, stock_u32 in v060.HOOKS:
        require(va not in seen_vas, f"overlap at {va:#x}: {name} vs {seen_vas.get(va)}")
        seen_vas[va] = name
        got_u32 = struct.unpack_from("<I", eg, va - 0x40160000)[0]
        require(got_u32 == stock_u32,
                f"pre-image mismatch for {name}@{va:#x}: got {got_u32:#010x}, want {stock_u32:#010x}")
    require(len(seen_vas) == 40, f"expected 40 v0.6.0 hook sites, got {len(seen_vas)}")
    # Also verify disjointness from v050/v051/v052 base hook sites
    for bname, info_h in v050.hooks("v060-dev").items():
        bva = info_h[0]
        require(bva not in seen_vas, f"overlap with base hook {bname}@{bva:#x} vs {seen_vas.get(bva)}")
        seen_vas[bva] = bname
    print(f"  [OK] Pre-images & overlap: 40/40 v0.6.0 sites + {len(seen_vas) - 40} base sites verified against P0 (0 overlap)")

    expected_units = [
        31, 46, 47, 51, 56, 58, 60, 64, 65, 71, 82, 95, 98, 105,
        128, 131, 133, 137, 201, 207, 210, 212, 214, 215, 216,
        228, 231, 234, 245, 252, 256, 263, 269,
    ]
    require(len(expected_units) == 33, "must be exact 33U")
    require(29 not in expected_units, "U29 MUST be 0")
    require(83 not in expected_units, "U83 MUST be 0")

    for prof in ("v060-release", "v060-dev"):
        require(v060.UNITS[prof] == expected_units, f"{prof} unit list mismatch")
        bdir = ROOT / "build" / prof
        zpath = bdir / f"{prof}.zplugin"
        require(zpath.is_file(), f"missing {zpath}")
        raw = zpath.read_bytes()
        replayed, info = zp.replay_saplugin_v6(raw, eg)
        require(info["touched_phys_nor_units"] == expected_units,
                f"{prof} replayed NOR units mismatch: {info['touched_phys_nor_units']}")
        hist = zp.m5a_history(raw)
        require(hist["saphist2"] <= 253952, f"{prof} SAPHIST2 overflow: {hist['saphist2']}")
        # Verify U29 and U83 are 100% untouched byte-for-byte
        for forbidden_u in (29, 83):
            off = forbidden_u * 0x10000 - 0x160000
            require(replayed[off:off + 0x10000] == eg[off:off + 0x10000],
                    f"{prof} touched forbidden U{forbidden_u}!")
        print(f"  [OK] {prof}: 33U exact, U29=0, U83=0, records={hist['records']}, "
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
        require(struct.pack("<I", 0x15480000) not in pbytes, f"{prof}: DU0 0x15480000 literal found in Port")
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

        # 5. Scan U31 v0.6.0 trampoline region (0x401F4800..0x401F8000 = fragment[0x7000+0x4800 : 0x7000+0x8000])
        tramp_slice = fbytes[0x7000 + 0x4800 : 0x7000 + 0x8000]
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

    # 6. Verify battery write-protect floor == 11 across source
    m3_src = (ROOT / "port-z5ii" / "m3_services.c").read_text(encoding="utf-8")
    e2_src = (ROOT / "port-z5ii" / "v060" / "emulora_e2_post.h").read_text(encoding="utf-8")
    require(".floor=11" in m3_src or ".floor = 11" in m3_src, "m3_services.c battery floor=11 missing")
    require("EM_E2_MIN_BATTERY    = 11" in e2_src, "emulora_e2_post.h battery floor=11 missing")
    print("  [OK] Binary safety invariants: 0 WDLOOP, 0 ctrlWM, 0 dc ivac, 0 DU0 writes, 0 U31 FP/SIMD, batt floor=11")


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
        ROOT / "port-z5ii" / "v060" / "emulora_e1_pc.c",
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
    u137_cps = parse_hif01_cmap(font_bytes)
    require(len(u137_cps) == 120, f"expected 120 U137 glyphs, got {len(u137_cps)}")
    require(len(f2_cps & u137_cps) == 0, "U137 must have 0 overlap with stock F2")

    covered = f2_cps | u137_cps
    missing = sorted(cp for cp in ui_chars if cp not in covered)
    if missing:
        chars = "".join(chr(c) for c in missing)
        raise AssertionError(f"Missing {len(missing)} glyphs in F2+U137: {chars} ({[hex(c) for c in missing]})")
    print(f"  [OK] Glyph coverage: {len(ui_chars)} unique non-ASCII UI+56-help chars, "
          f"0 missing (F2={len(f2_cps)} + U137={len(u137_cps)} = {len(covered)}, 0 overlap)")


def main() -> int:
    p0_str = os.environ.get("Z5II_P0")
    require(bool(p0_str), "set Z5II_P0 environment variable to local C 1.20 NOR image")
    p0_path = Path(p0_str)
    require(p0_path.is_file(), f"P0 image not found: {p0_path}")
    print("=== Konestra-Z5II v0.6.0 Offline Layout, Glyph & Binary Safety Audit ===")
    check_layout_and_zplugins(p0_path)
    check_binary_safety_invariants()
    check_widget_ia_and_glyphs(p0_path)
    print("PASS test_v060_layout (all checks green)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
