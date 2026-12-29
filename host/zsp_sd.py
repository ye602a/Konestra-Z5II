# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Compile the SD projection against one byte-pinned M4 or M5-A resident."""
from hashlib import sha256
from pathlib import Path
import shutil
import subprocess

import zsp_pack_tool as z

PORT = Path(__file__).resolve().parents[1] / "port-z5ii"
FRAGMENT = ("c7900cc00aef8689e7781658b390e5cb7200666ddbbb2f4c13a80f55e331e0cb",
            "9256cdfcab3feb8586ee0904b53fb2ebdcea4e4ba329e303086bb7a70bf9d6fb")
PLUGIN = ("988b61b2bf68ce6560bacf6ac02ba349ea68af53bcc7640ca692e9d9269a5c8b",
          "3e339b344362baed5e52e72c7d64456391e5deff8f8c521c756042dd00019021")


def once(src, old, new):
    z.check(src.count(old) == 1, "SD adapter drift at " + old[:48])
    return src.replace(old, new)


def compile_port(sdk, out, sources, defines):
    """Enable size-oriented whole-program optimization for the Port only."""
    native = sdk.run
    def compile_one(exe, *args, **opts):
        if exe == "clang" and Path(args[-3]).suffix == ".c":
            args = ("-flto=full", *args)
        return native(exe, *args, **opts)
    sdk.run = compile_one
    try:
        return sdk.compile_pie_sources(out, "port", sources, defines=defines)
    finally:
        sdk.run = native


def build_iat(sdk, out, exports, objs):
    # LTO lowers aggregate operations to these two calls only at link time.
    original = sdk.undefined_symbols
    sdk.undefined_symbols = lambda items: original(items) | {"memset", "memcpy"}
    try:
        return sdk.build_port_iat_source(out, exports, objs)
    finally:
        sdk.undefined_symbols = original


def link_flags():
    public = ("z5_full_diag z5_guard_entry z5_icon_entry z5_full_start z5_full_post_menu z5_drive "
              "z5_icon_resource z5_pools z5_rejected z5_extra z5_metrics z5_hud z5_power_cache "
              "z5_pool_sample z5_scene_log zsp_log z5_admission m3_sd_log m3_launch")
    return ["--icf=safe", *("--undefined="+s for s in public.split())]


def project():
    # These two files participate in the installed M5 build ID. Transform
    # disposable SD translation units only, with fail-closed anchors.
    full = (PORT/"m2_full.c").read_text(encoding="utf-8")
    monitor = (PORT/"m4_monitor.inc").read_text(encoding="utf-8")
    monitor = once(monitor, "static unsigned monitor754(bool stop) {",
                   '#include "zsp/supervisor.inc"\nstatic unsigned monitor754(bool stop) {')
    monitor = once(monitor, """    unsigned pending=FN(0x401d0000,unsigned (*)(const M4Inputs *,M4Status *))(&input,&m);
    if (first) {
        if (m.state==1 && !m.error && file_locked)
            pending=FN(0x401d0000,unsigned (*)(const M4Inputs *,M4Status *))(&input,&m);
""",
                   "    unsigned pending=zsp_poll(&input,&m,first);\n    if (first) {\n")
    full = once(full, '#include "m4_monitor.inc"', monitor)
    full = once(full, "FxResult z5_full_start(uintptr_t base) {", """FxResult z5_full_start(uintptr_t base) {
#ifndef Z5_M5A
    /* Check the actual resident before publishing alias or using its private ABI. */
    const volatile uint32_t *vectors=(const volatile uint32_t *)0x401d0000;
    const volatile uint8_t *tag=(const volatile uint8_t *)0x401d5ecc;
    static const char build[]="m1-9076f597";
    if (vectors[0]!=0x14000995 || vectors[1]!=0x14000230 ||
        vectors[2]!=0x14000beb || vectors[3]!=0x14000c05) return FX_STATE;
    for (unsigned i=0;i<sizeof build;i++) if (tag[i]!=build[i]) return FX_STATE;
#endif""")
    full = once(full, "static Z5IconHost icons;", """static Z5IconHost icons;
#include "zsp/ui.h"
#include "zsp/vnvm.h"
Z5Admission z5_admission;
static _Atomic unsigned format_requested;""")
    full = once(full, "    int rc=z5_dispatch(guard,", """    if (op<=Z5_FORMAT_MBR) atomic_store(&format_requested,1);
    int rc=z5_dispatch(guard,""")
    full = once(full, "if (drain || (atomic_load(&settings)&M3_SAFE)",
                "if (drain || atomic_load(&format_requested) || (atomic_load(&settings)&M3_SAFE)")
    full = once(full, "#ifdef Z5_M5A\n            || changed || atomic_load(W(0x6d8))\n#endif",
                "            || changed || atomic_load(W(0x6d8))")
    icons = (PORT/"m5a/icons.inc").read_text(encoding="utf-8").replace('#include "state.h"', '#include "m5a/state.h"')
    icons = once(icons, "static bool m5_active(void) {", """static _Atomic uintptr_t current_png;
static bool m5_active(void) {""")
    icons = once(icons, "!m5_open(M5_LOAD(m->epoch))", """(atomic_load(&current_png)
        ? (atomic_load(&current_png)==1 || (M5_LOAD(m->epoch)&M5_CLOSED) || atomic_load(&zsp_log.revoked))
        : !m5_open(M5_LOAD(m->epoch)))""")
    # The ZSP supervisor publishes icon generations. A GUI query while
    # CLOSED must not disable and re-enable a live bank on its own.
    icons = once(icons, "    (void)z5_icon_set_enabled(&icons.engine,permit && m5_active());",
                 """    if (!permit || !atomic_load(&current_png) || atomic_load(&zsp_log.revoked))
        (void)z5_icon_set_enabled(&icons.engine,permit && m5_active());""")
    full = once(full, '#include "m5a/icons.inc"', icons)
    full = once(full, "static int save(void *ctx,", """static _Alignas(64) uint8_t zsp_icon_scratch[Z5_CHUNK];
static int save(void *ctx,""")
    full = once(full, "static _Alignas(64) uint8_t buf[Z5_CHUNK];",
                "uint8_t *buf=zsp_icon_scratch; /* same supervisor, VFS lock */")
    full = once(full, """        reserve+=1048576u;
        atomic_store(W(0x778),z5_pool_remaining());
        atomic_store(W(0x77c),reserve);
#endif
        if (z5_pool_remaining()<z5_vnvm_floor()+reserve) initial|=M3_LOW_RAM;
#endif
        if (z5_pool_remaining()>=z5_vnvm_floor()+reserve && z5_enable_vnvm(guard))
""", """        z5_admission=z5_measure(z5_vnvm_floor(),reserve,z5_pool_remaining);
        atomic_store(W(0x778),z5_admission.tail);
        atomic_store(W(0x77c),z5_admission.reserve);
#endif
        if (z5_admission.deficit[0]) initial|=M3_LOW_RAM;
#endif
        if (!z5_admission.deficit[0] && z5_enable_vnvm(guard))
""")
    return full


def approve(eg, paths, m5):
    """Operator-supplied, off-card approvals. Never derive policy from card contents."""
    import m5a_build as fw
    z.check(len(paths) <= 8, "at most eight approved subjects")
    model = eg[0x25f00b0-0x160000:0x25f00b0-0x160000+z.MODEL]
    stock = eg[0x1f40000-0x160000:0x1fc0000-0x160000]
    rank = stock[0x3e3ac:0x3e3ac+z.RANK]
    z.check(sha256(model).hexdigest() == z.STOCK_SHA and sha256(rank).hexdigest() == z.RANK_SHA
            and sha256(stock).hexdigest() == fw.STOCK, "stock references")
    rows = []
    for path in paths:
        info, parts = z.parse(z.regular(path, z.MAX), (model, rank))
        af = info["af"]
        z.check(m5 or (not info["flags"] & 3 and not af["bh02d_enable"]), "M4 accepts basic 754 only")
        z.check(not af["bh02d_enable"] or 5 in parts, "BH-02d requires RANK")
        z.check(all(info["key"] != r[0] for r in rows), "duplicate approved key")
        image = bytearray(stock)
        if 5 in parts:
            image[0x3e3ac:0x3e3ac+z.RANK] = parts[5]
            for offset, old, replacement in fw.slices(fw.reference()[1]):
                z.check(sha256(stock[offset:offset+len(replacement)]).hexdigest() == old, "Top-32 baseline")
                image[offset:offset+len(replacement)] = replacement
        rows.append((info["key"], sha256(parts[11]).hexdigest(), sha256(image).hexdigest(), z.crc(parts[11])))
    return rows


def check_verify_rom(raw, address, m5):
    # LLVM specializes away the constant ROM_BODY parameter in both frozen builds.
    offset = address - 0x401d0000
    pinned = bytes.fromhex(("ff8303d1f44f0da9f30300aa00168052f6570ca915168052",
                            "ff4301d1f44f04a9f30300aa00168052e04ba872fd7b02a9")[m5])
    z.check(offset >= 0 and raw[offset:offset+len(pinned)] == pinned, "verify_rom ABI prefix")


def prepare(out, fragment, eg, approved, m5, profile):
    lab = out.parent/"loader"
    z.check(sha256(fragment).hexdigest() == FRAGMENT[m5], "unrecognized resident image")
    raw=(lab/"resident.bin").read_bytes()
    if raw != fragment[0x7000:] and not m5:
        # The M4 builder may re-tag its identical linked image after linking.
        import re
        raw=re.sub(rb'm1-[0-9a-f]{8}',b'm1-9076f597',raw)
    z.check(raw == fragment[0x7000:], "unrecognized link layout")
    lines = subprocess.check_output(["llvm-nm", "--defined-only", lab/"resident.elf"], text=True).splitlines()
    symbols = {n: int(a, 16) for a, _, n in (line.split() for line in lines)}
    names = "fk_api fk_validate_skeleton fk_crc32 fk_sha256 update finish verify_rom healthy reopen"
    names += (" m5_step m5_sync m5_verify m5_write m5_parts m5_stock_sha headers_ok quiet isolate_unhealthy"
              " m5_layout m4_readable" if m5 else " drain transfer quiet_check rollback media_present valid_header")
    header = ["#pragma once"]
    for n in names.split():
        z.check(0x401d0000 <= symbols[n] < 0x401d0000+len(fragment)-0x7000, "resident symbol " + n)
        header.append(f"#define ZFN_{n} 0x{symbols[n]:x}ull")
    check_verify_rom(raw, symbols["verify_rom"], m5)
    rename = "camera.card.rename"
    z.check(profile["evidence"][rename]["level"] in ("STATIC_HIGH", "LIVE_VERIFIED"), "rename profile")
    header.append(f'#define ZSP_RENAME {profile["functions"][rename]}')
    (out/"zsp_bind.h").write_text("\n".join(header)+"\n")
    entries = approve(eg, approved, m5)
    def array(h):
        return "{" + ",".join(map(str, bytes.fromhex(h))) + "}"
    rows = ["{"+",".join((array(k),array(b),array(a),str(c)+"u"))+"}" for k,b,a,c in entries]
    (out/"approved.inc").write_text(f"#define ZSP_APPROVED_COUNT {len(rows)}u\n"+",\n".join(rows)+"\n")
    for p in [*PORT.glob("*.h"), PORT/"m4_start.inc", lab/"fk_sd_loader.h"]:
        shutil.copyfile(p, out/p.name)
    for sub in ("zsp", "m5a"):
        shutil.copytree(PORT/sub, out/sub, ignore=shutil.ignore_patterns("*.c", "*.S"))
    (out/"sd_full.c").write_text(project(), encoding="utf-8")
    return [e[0] for e in entries]
