# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Konestra-Z5II v0.7.0 unified builder (24U: BH-02e + Emulora Shortcut PC UI + Film Wind Audio)."""
import hashlib
from pathlib import Path
import shutil
import struct
import subprocess
import v052

DEV, RELEASE = "v060-dev", "v060-release"
EXTRA = [56, 65, 82, 210, 212, 216, 243, 263]
UNITS = {p: sorted(v052.UNITS[v052.DEV] + EXTRA) for p in (DEV, RELEASE)}
PORT = Path(__file__).resolve().parents[1] / "port-z5ii"
BASE = v052.BASE
TRAMP_BASE = 0x401F4800
BH02E_SITE = 0x401F1064
BH02E_ENTRY = 0x401F3200
BH02E_RESUME = 0x401F2898
BH02E_SHA256 = "ef4165c9b3331f168ddd7e8360e5f3c49782ab5e0840021237bf668408150cb7"

# All 28 base v0.6.0 hook sites (plus 7 U243 WIND_SITES appended below):
# (id, va, kind, tramp_symbol, stock_u32)
HOOKS = (
    # E1 Dedicated Picture Control (+1U U263, reuses U228)
    ("E1_still_pc_rec",   0x4107F158, "B",  "tramp_e1_still_pc",       0xA9BE53F5),
    ("E1_video_pc_rec",   0x4107F364, "B",  "tramp_e1_video_pc",       0xA9BE53F5),
    ("E1_still_mipu_2a",  0x40E4D89C, "BL", "tramp_e1_still_mipu",     0x94000155),
    ("E1_init_mipu_2a",   0x40E4F348, "BL", "tramp_e1_init_mipu",      0x97FFFAAA),
    # U128 only the playback LR reaches eligibility
    ("F1_usb_pb_ok",      0x40801C0C, "B", "tramp_f1_pb_ok", 0x14000329),
    ("F1_usb_subview_0",  0x4062C8D4, "BL", "tramp_f1_subview",        0x97F7627F),
    ("F1_usb_subview_1",  0x4062C988, "BL", "tramp_f1_subview",        0x97F76252),
    ("F1_usb_subview_2",  0x4062CA74, "BL", "tramp_f1_subview",        0x97F76217),
    ("F1_usb_subview_3",  0x4062CB28, "BL", "tramp_f1_subview",        0x97F761EA),
    ("F1_usb_subview_4",  0x4062CBE0, "BL", "tramp_f1_subview",        0x97F761BC),
    ("F1_usb_movie_rec",  0x40D462B8, "BL", "tramp_f1_movie_rec",      0x94003CBD),
    # F2 High-Contrast Idle Focus Box Color (+1U U56)
    ("F2_af_state_color", 0x4038D308, "B",  "tramp_f2_af_state_color", 0x2901AE6A),
    ("F2_af_draw_fresh",  0x40389330, "BL", "tramp_f2_draw_bar",       0x9401D31E),
    ("F2_af_draw_cached", 0x403895A0, "BL", "tramp_f2_draw_bar",       0x9401D282),
    # F3B Highlight-Weighted Metering +-2.0 EV (+1U U216, reuses U215)
    ("F3B_hl_prog",       0x40D7C818, "BL", "tramp_f3b_hl_prog",       0x97FBF059),
    ("F3B_hl_live",       0x40D7EE68, "BL", "tramp_f3b_hl_direct",     0x97FBE6C5),
    ("F3B_hl_shot",       0x40D84140, "BL", "tramp_f3b_hl_direct",     0x97FBD20F),
    # F4 Fn1+Fn2 Virtual Fn3 (+1U U210)
    ("F4_fn3_report",     0x40D2AB8C, "B",  "tramp_f4_fn3_report",     0x17FFFE93),
    # Wave 2: Native 9-Grid (+1U U82, reuses U71, U83 = 0)
    ("G9_u71_geom",       0x4047B0D4, "BL", "tramp_g9_u71_prop",       0x97FDF71C),
    ("G9_u71_vis",        0x4047B5A0, "BL", "tramp_g9_u71_prop",       0x97FDF5E9),
    ("G9_u82_photo_sum",  0x40526EEC, "BL", "tramp_g9_u82_photo_sum",  0x97F9AF8A),
    ("G9_u82_video_sum",  0x40529954, "BL", "tramp_g9_u82_video_sum",  0x97F9A4F0),
    ("G9_u82_title",      0x4052D708, "B",  "tramp_g9_u82_title",      0xA9BE53F5),
    ("FONT_u47_0", 0x402F7BA8, "BL", "tramp_font_u47", 0x94167298),
    ("FONT_u47_1", 0x402F7BF4, "BL", "tramp_font_u47", 0x94167285),
    ("FONT_u47_2", 0x402F8210, "BL", "tramp_font_u47", 0x941670FE),
    ("FONT_u47_3", 0x402F9C80, "BL", "tramp_font_u47", 0x94166A62),
    # Wave 2: U65 Non-Consuming LongExp Event Observer (+1U U65)
    ("LE_u65_observer",   0x40418668, "B",  "tramp_longexp_u65",       0xF9400FF6),
)

# Each new branch replays exactly one instruction and returns to site + 4.
WIND_SITES = (
    ("start",  0x40F37454, 0xD289E608),
    ("end",    0x40F3752C, 0xD289E608),
    ("a",      0x40F379CC, 0xB9400288),
    ("b",      0x40F37AD0, 0xB9400288),
    ("timer",  0x40F37614, 0xD289E608),
    ("count",  0x40F336E4, 0xF9000168),
    ("result", 0x40F344C0, 0xB9000109),
)
HOOKS += tuple(("wind_" + name, va, "B", "tramp_wind_" + name, word)
               for name, va, word in WIND_SITES)

# Stock C 1.20 continuation & target symbols referenced by v060_trampolines.S
STOCK_SYMS = {
    **{"wind_resume_" + name: va + 4 for name, va, _ in WIND_SITES},
    "z5ii_4107f15c": 0x4107F15C,
    "z5ii_4107f368": 0x4107F368,
    "z5ii_40e4ddf0": 0x40E4DDF0,
    "z5ii_408028b0": 0x408028B0,
    "z5ii_404052d0": 0x404052D0,
    "z5ii_40d555ac": 0x40D555AC,
    "z5ii_4038d30c": 0x4038D30C,
    "z5ii_403fdfa8": 0x403FDFA8,
    "z5ii_40c7897c": 0x40C7897C,
    "z5ii_40d2a5d8": 0x40D2A5D8,
    "z5ii_403f8d44": 0x403F8D44,
    "z5ii_40392d14": 0x40392D14,
    "z5ii_4052d70c": 0x4052D70C,
    "z5ii_40894608": 0x40894608,
    "z5ii_4041866c": 0x4041866C,
}

V060_C_SOURCES = (
    "v060_menu_ui.c",
    "film_wind.c",
    "emulora_e1_pc.c",
    "emulora15_mipu.c",
    "z5ii_cfg_atomic.c",
    "z5ii_wav_stream.c",
    "z5ii_npu10_slot.c",
    "z5ii_npu10_cfg.c",
    "unlocks_cfg.c",
    "usb_c_unlock.c",
    "focus_box_color.c",
    "hl_metering.c",
    "fn3_combo.c",
    "vf_focal_hud.c",
    "longexp_720x280.c",
    "longexp_z5ii_bridge.c",
    "grid_9_u82.c",
    "font_slot1_v060.c",
)


def check(value, why):
    if not value:
        raise ValueError(why)


def low(out):
    """Extend the relocated, guarded BH-02d path without changing the v052 profiles."""
    from build_m1_zplugin import encode_arm64_b as branch
    original, layout = v052.low(out)
    start = BH02E_ENTRY - BASE
    site = BH02E_SITE - BASE
    check(not any(original[start:0x4000]), "BH-02e overlaps existing U31 code")
    check(struct.unpack_from("<I", original, site)[0] == branch(BH02E_SITE, BH02E_RESUME),
          "BH-02d match loop continuation changed")
    # af.S includes the relocated AF sections verbatim. Reassemble it with
    # only this branch changed so the final ELF and fragment agree.
    af = bytearray((out / "af2.bin").read_bytes())
    struct.pack_into("<I", af, BH02E_SITE - v052.BH, branch(BH02E_SITE, BH02E_ENTRY))
    (out / "af2.bin").write_bytes(af)
    ld_text = (out / "low.ld").read_text()
    sym_defs = "\n".join(f"{k} = {v:#x};" for k, v in STOCK_SYMS.items()) + "\n"
    anchor = "  .ipu 0x401f4000 : { *(.text.ipu) }"
    check(ld_text.count(anchor) == 1, "low.ld anchor missing")
    sym_defs += f"bh02e_resume = {BH02E_RESUME:#x};\n"
    ld_v060 = sym_defs + ld_text.replace(
        anchor,
        f"  .bh02e {BH02E_ENTRY:#x} : {{ *(.bh02e_entry) *(.text.bh02e_dedup) }}\n"
        '  ASSERT(SIZEOF(.bh02e) == 800, "unexpected BH-02e size")\n'
        + anchor + "\n  .v060 0x401f4800 : { *(.v060) }",
    )
    (out / "low_v060.ld").write_text(ld_v060)

    def run(*args):
        return subprocess.check_output(args, cwd=out, text=True)

    run("clang", "--target=aarch64-none-elf", "-Wall", "-Werror",
        "-c", PORT / "v060/v060_trampolines.S", "-o", "v060_trampolines.o")
    # Only this translation unit uses the lab compiler. LLVM 21 generates
    # a different instruction stream. Pin the final, relocated bytes below.
    run("clang-18", "--target=aarch64-none-elf", "-ffreestanding", "-fno-stack-protector",
        "-mgeneral-regs-only", "-ffixed-x18", "-ffunction-sections", "-Os", "-Wall", "-Werror",
        "-c", PORT / "v060/bh02e.c", "-o", "bh02e.o")
    run("clang", "--target=aarch64-none-elf", "-Wall", "-Werror",
        "-c", PORT / "v060/bh02e_bridge.S", "-o", "bh02e_bridge.o")
    run("clang", "--target=aarch64-none-elf", "-Wall", "-Werror", "-DFK_SD_ENABLE_754_WRITE=1",
        "-c", "af.S", "-o", "af_v060.o")
    objects = ["af_v060.o", "check.o", "observer.o", "low.o", "v060_trampolines.o",
               "bh02e_bridge.o", "bh02e.o"]
    run("ld.lld", "--no-undefined", "-T", "low_v060.ld", *objects, "-o", "low_v060.elf")
    check("no relocations" in run("llvm-readelf", "-r", "low_v060.elf"), "v060 low relocations")
    run("llvm-objcopy", "-O", "binary", "low_v060.elf", "low_v060.bin")
    syms = {k: int(addr, 16) for addr, _, k in
            (s.split() for s in run("llvm-nm", "--defined-only", "low_v060.elf").splitlines())}
    tramp_syms = {}
    for _, _, _, sym, _ in HOOKS:
        check(sym in syms and TRAMP_BASE <= syms[sym] < 0x401F8000,
              f"missing or out-of-range trampoline symbol: {sym}")
        tramp_syms[sym] = syms[sym]
    layout["v060"] = tramp_syms
    data = (out / "low_v060.bin").read_bytes()
    check(0 < len(data) <= 0x8000, f"v060 U31 low overflow: {len(data)}")
    check(syms["bh02e_entry"] == BH02E_ENTRY and
          hashlib.sha256(data[start:start + 800]).hexdigest() == BH02E_SHA256,
          "BH-02e native payload drift")
    expected = bytearray(original)
    struct.pack_into("<I", expected, site, branch(BH02E_SITE, BH02E_ENTRY))
    expected[start:start + 800] = data[start:start + 800]
    check(data[:len(original)] == expected, "BH-02e moved legacy U31 code")
    return data, layout


def apply(image, stock, code, layout):
    """Apply 16U v052 base + v060 + wind hooks with strict 0-overlap and pre-image checks."""
    from build_m1_zplugin import encode_arm64_b as branch, EG_BASE_VA as origin
    v052.apply(image, stock, code, layout)
    tramps = layout["v060"]
    seen_vas = set()
    for name, va, kind, sym, stock_word in HOOKS:
        check(va not in seen_vas, f"duplicate v060 hook VA {va:#x}")
        seen_vas.add(va)
        off = va - origin
        unit = (va - 0x40000000) >> 16
        check(unit != 29 and unit != 83, f"forbidden unit U{unit} in {name}")
        # Strict 0-byte overlap check against 16U v052 base!
        check(image[off:off + 4] == stock[off:off + 4],
              f"v060 hook {name} @ {va:#x} overlaps 16U baseline")
        actual, = struct.unpack_from("<I", stock, off)
        check(actual == stock_word,
              f"v060 hook {name} @ {va:#x}: stock {actual:#010x} != expected {stock_word:#010x}")
        target = tramps[sym]
        insn = branch(va, target) | (0x80000000 if kind == "BL" else 0)
        struct.pack_into("<I", image, off, insn)
    # Re-verify U29 == 0 B and U83 == 0 B
    check(image[0x70000:0x80000] == stock[0x70000:0x80000], "U29 mutated")
    u83_off = 0x40530000 - origin
    check(image[u83_off:u83_off + 65536] == stock[u83_off:u83_off + 65536], "U83 mutated")


def prepare(out, sources, defines):
    """Add v0.6.0 compile defines and clean-room v0.6.0 C sources."""
    v052.prepare(out, sources, defines)
    defines.append("Z5_V060=1")
    dst = out / "v060"
    if dst.exists():
        shutil.rmtree(dst)
    shutil.copytree(PORT / "v060", dst, ignore=shutil.ignore_patterns("*.S"))
    for name in V060_C_SOURCES:
        sources.append(dst / name)


def stage_core(sdk, mapped):
    """Reserve final mapping first. Drop the read buffer before starting PORT."""
    from zsp_sd import once
    path = sdk / "src/core_port.c"
    src = path.read_text()
    src = once(src, "    uint8_t core_abi[32];\n} CoreLoad;", """    uint8_t core_abi[32];
    void *reserved;
    uintptr_t attach;
} CoreLoad;""")
    src = once(src, "    const CoreLoad *load = context;", "    CoreLoad *load = context;")
    src = once(src, "void *raw = load->boot->io->allocate(load->boot->io->context, total_mem + 4095u);",
               """if (total_mem > RC2_PORT_CAP) return FX_BUDGET;
    void *raw = load->reserved;
    load->reserved = 0;""")
    pos = src.index("    record_boot_status(load->control_alias, FX_BOOT_STAGE_PORT_ATTACH, FX_OK);")
    end = src.index("void fx_universal_core_start", pos)
    src = src[:pos] + """    load->attach = (uintptr_t)live->attach;
    return FX_OK;
}

static FxResult attach_ready(CoreLoad *load) {
    FxResult result;
""" + src[pos:end].replace("(uintptr_t)live->attach", "load->attach") + src[end:]
    src = once(src, "    FxResult result = fx_card_boot_read(boot->io,", """    load.reserved = boot->io->allocate(boot->io->context,RC2_PORT_CAP+4095u);
    FxResult result = !load.reserved ? FX_BUDGET : fx_card_boot_read(boot->io,""")
    src = once(src, "25u, 5000u, publish, &load);", """25u, 5000u, publish, &load);
    if (load.reserved) boot->io->release(boot->io->context,load.reserved);
    if (result == FX_OK && load.attach) result = attach_ready(&load);""")
    path.write_text(src.replace("RC2_PORT_CAP", f"{mapped}u"))
