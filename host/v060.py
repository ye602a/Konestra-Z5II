# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Konestra-Z5II v0.6.0 unified 33U builder: 16U v0.5.3 base + 40 new hook sites."""
from pathlib import Path
import shutil
import struct
import subprocess
import v052

DEV, RELEASE = "v060-dev", "v060-release"
EXTRA = [56, 58, 64, 65, 82, 95, 105, 131, 133, 137, 210, 212, 216, 231, 234, 245, 263]
UNITS = {p: sorted(v052.UNITS[v052.DEV] + EXTRA) for p in (DEV, RELEASE)}
PORT = Path(__file__).resolve().parents[1] / "port-z5ii"
BASE = v052.BASE
TRAMP_BASE = 0x401F4800
FONT_STOCK_VA = 0x401F7800

# All 40 new v0.6.0 hook sites: (id, va, kind, tramp_symbol, stock_u32)
HOOKS = (
    # E1 Dedicated Picture Control (+1U U263, reuses U228)
    ("E1_still_pc_rec",   0x4107F158, "B",  "tramp_e1_still_pc",       0xA9BE53F5),
    ("E1_video_pc_rec",   0x4107F364, "B",  "tramp_e1_video_pc",       0xA9BE53F5),
    ("E1_still_mipu_2a",  0x40E4D89C, "BL", "tramp_e1_still_mipu",     0x94000155),
    ("E1_init_mipu_2a",   0x40E4F348, "BL", "tramp_e1_init_mipu",      0x97FFFAAA),
    # E2 Single-Shot Still Post-Processing (+2U U231 + U245)
    ("E2_u231_jpg",       0x40E7BED0, "BL", "tramp_e2_u231_jpg",       0x97FF4514),
    ("E2_u231_hdr",       0x40E7EAE0, "BL", "tramp_e2_u231_hdr",       0x97E157B9),
    ("E2_u231_wr",        0x40E70CA0, "BL", "tramp_e2_u231_wr",        0x97E18F4A),
    ("E2_u245_cap",       0x40F5F4B8, "BL", "tramp_e2_u245_cap",       0x97FCE07B),
    ("E2_u245_clr",       0x40F5D060, "B",  "tramp_e2_u245_clr",       0xB9000BBF),
    # F1 USB-C Playback / Control / Movie-Rec (+2U U64 + U212, reuses U98)
    ("F1_usb_pb_ok",      0x404059E8, "BL", "tramp_f1_pb_ok",          0x940CD33F),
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
    # F3A Disable Auto DX Crop (+6U U58, U95, U105, U131, U133, U234)
    ("F3A_dx_helper",     0x40EA8AB4, "B",  "tramp_f3a_dx_helper",     0x35000086),
    ("F3A_dx_movie",      0x40EA8C7C, "B",  "tramp_f3a_dx_movie_frame",0x0A080128),
    ("F3A_dx_photo",      0x40EA8E7C, "B",  "tramp_f3a_dx_photo_area", 0x3500006C),
    ("F3A_dx_menu_pred",  0x403ADE9C, "B",  "tramp_f3a_dx_menu_pred",  0xA9BF7BF3),
    ("F3A_dx_route_1",    0x405F442C, "B",  "tramp_f3a_dx_route_1",    0x350001A0),
    ("F3A_dx_route_2",    0x40690888, "B",  "tramp_f3a_dx_route_2",    0x1A9F17E8),
    ("F3A_dx_ptp_a",      0x4083E7A8, "B",  "tramp_f3a_dx_ptp_a",      0x340000A0),
    ("F3A_dx_ptp_b",      0x4083EB4C, "B",  "tramp_f3a_dx_ptp_b",      0x34000200),
    ("F3A_dx_ptp_c",      0x4085DD98, "B",  "tramp_f3a_dx_ptp_c",      0x7100041F),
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
    ("G9_u82_preview",    0x4052D690, "B",  "tramp_g9_u82_preview",    0xF81E0FF4),
    ("G9_u82_title",      0x4052D708, "B",  "tramp_g9_u82_title",      0xA9BE53F5),
    # Wave 2: U137 Slot 1 Fallback Font Router (+1U U137)
    ("FONT_u137_bind",    0x40894608, "B",  "tramp_font_u137",         0xAA0003E8),
    # Wave 2: U65 Non-Consuming LongExp Event Observer (+1U U65)
    ("LE_u65_observer",   0x40418668, "B",  "tramp_longexp_u65",       0xF9400FF6),
)

# Stock C 1.20 continuation & target symbols referenced by v060_trampolines.S
STOCK_SYMS = {
    "z5ii_4107f15c": 0x4107F15C,
    "z5ii_4107f368": 0x4107F368,
    "z5ii_40e4ddf0": 0x40E4DDF0,
    "z5ii_40e4d320": 0x40E4D320,
    "z5ii_406d49c4": 0x406D49C4,
    "z5ii_406d49c8": 0x406D49C8,
    "z5ii_40e976a4": 0x40E976A4,
    "z5ii_40f5d064": 0x40F5D064,
    "z5ii_4073a6e4": 0x4073A6E4,
    "z5ii_404052d0": 0x404052D0,
    "z5ii_40d555ac": 0x40D555AC,
    "z5ii_4038d30c": 0x4038D30C,
    "z5ii_403fdfa8": 0x403FDFA8,
    "z5ii_40ea8ab8": 0x40EA8AB8,
    "z5ii_40ea8ac4": 0x40EA8AC4,
    "z5ii_40ea8c80": 0x40EA8C80,
    "z5ii_40ea8e80": 0x40EA8E80,
    "z5ii_40ea8e88": 0x40EA8E88,
    "z5ii_403adea0": 0x403ADEA0,
    "z5ii_405f4430": 0x405F4430,
    "z5ii_405f4460": 0x405F4460,
    "z5ii_4069088c": 0x4069088C,
    "z5ii_4083e7ac": 0x4083E7AC,
    "z5ii_4083e7bc": 0x4083E7BC,
    "z5ii_4083eb50": 0x4083EB50,
    "z5ii_4083eb8c": 0x4083EB8C,
    "z5ii_4085dd9c": 0x4085DD9C,
    "z5ii_4085ddf0": 0x4085DDF0,
    "z5ii_40c7897c": 0x40C7897C,
    "z5ii_40d2a5d8": 0x40D2A5D8,
    "z5ii_403f8d44": 0x403F8D44,
    "z5ii_40392d14": 0x40392D14,
    "z5ii_4052d694": 0x4052D694,
    "z5ii_4052d70c": 0x4052D70C,
    "z5ii_4089460c": 0x4089460C,
    "z5ii_4041866c": 0x4041866C,
}

V060_C_SOURCES = (
    "v060_menu_ui.c",
    "emulora_e1_pc.c",
    "emulora_e2_post.c",
    "emulora_e3_audio.c",
    "unlocks_cfg.c",
    "usb_c_unlock.c",
    "focus_box_color.c",
    "dx_fx_unlock.c",
    "hl_metering.c",
    "fn3_combo.c",
    "vf_focal_hud.c",
    "vf_guides_du1.c",
    "longexp_720x280.c",
    "longexp_z5ii_bridge.c",
    "grid_9_u82.c",
    "font_slot1_v060.c",
)


def check(value, why):
    if not value:
        raise ValueError(why)


def low(out):
    """Link untouched v0.5.2 U31 low half + v0.6.0 unified trampolines at 0x401F4800."""
    # First run v052.low() to stage all AF/IPU objects and linker symbols.
    _, layout = v052.low(out)
    ld_text = (out / "low.ld").read_text()
    sym_defs = "\n".join(f"{k} = {v:#x};" for k, v in STOCK_SYMS.items()) + "\n"
    anchor = "  .ipu 0x401f4000 : { *(.text.ipu) }"
    check(ld_text.count(anchor) == 1, "low.ld anchor missing")
    ld_v060 = sym_defs + ld_text.replace(
        anchor,
        anchor + "\n  .v060 0x401f4800 : { *(.v060) }",
    )
    (out / "low_v060.ld").write_text(ld_v060)

    def run(*args):
        return subprocess.check_output(args, cwd=out, text=True)

    run("clang", "--target=aarch64-none-elf", "-Wall", "-Werror",
        "-c", PORT / "v060/v060_trampolines.S", "-o", "v060_trampolines.o")
    objects = ["af.o", "check.o", "observer.o", "low.o", "v060_trampolines.o"]
    run("ld.lld", "--no-undefined", "-T", "low_v060.ld", *objects, "-o", "low_v060.elf")
    check("no relocations" in run("llvm-readelf", "-r", "low_v060.elf"), "v060 low relocations")
    run("llvm-objcopy", "-O", "binary", "low_v060.elf", "low_v060.bin")
    syms = {k: int(addr, 16) for addr, _, k in
            (s.split() for s in run("llvm-nm", "--defined-only", "low_v060.elf").splitlines())}
    check(syms.get("tramp_font_u137_stock") == FONT_STOCK_VA,
          f"tramp_font_u137_stock drifted: {syms.get('tramp_font_u137_stock')}")
    tramp_syms = {}
    for _, _, _, sym, _ in HOOKS:
        check(sym in syms and TRAMP_BASE <= syms[sym] < 0x401F8000,
              f"missing or out-of-range trampoline symbol: {sym}")
        tramp_syms[sym] = syms[sym]
    layout["v060"] = tramp_syms
    data = (out / "low_v060.bin").read_bytes()
    check(0 < len(data) <= 0x8000, f"v060 U31 low overflow: {len(data)}")
    return data, layout


def apply(image, stock, code, layout):
    """Apply 16U v052 base + all 40 new v0.6.0 hooks with strict 0-overlap and pre-image checks."""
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
    """Add v0.6.0 compile defines and all 16 clean-room v0.6.0 C sources."""
    v052.prepare(out, sources, defines)
    defines.append("Z5_V060=1")
    dst = out / "v060"
    if dst.exists():
        shutil.rmtree(dst)
    shutil.copytree(PORT / "v060", dst, ignore=shutil.ignore_patterns("*.S"))
    for name in V060_C_SOURCES:
        sources.append(dst / name)
