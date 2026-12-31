#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Build an emulation-only card and a non-standalone QEMU loader fragment."""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path

import v050
from deps import ROOT, LOCK, private_build, stage

sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tools"))
import verify_z5ii_profile as verify

OUT = ROOT / "build"
LLVM = Path("/usr/lib/llvm-21/bin")
PORT = ROOT / "port-z5ii"
TAG = "P_" + verify.EG_SHA[:6].upper()


def ensure(flag, msg):
    if not flag:
        raise ValueError(msg)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def compiler_id():
    line = subprocess.check_output(["clang", "--version"], text=True).splitlines()[0]
    match = re.search(r"\bclang version (\d+\.\d+\.\d+)\b", line)
    ensure(match is not None, "unrecognized clang version")
    return "clang-" + match.group(1)


def prepare(tmp):
    os.environ["PATH"] = str(LLVM) + os.pathsep + os.environ["PATH"]
    os.environ["PYTHONDONTWRITEBYTECODE"] = "1"
    ensure(compiler_id() == "clang-21.1.8", "requires LLVM 21.1.8")
    sdk = tmp / "sdk"
    sys.path.insert(0, str(sdk / "host"))
    return sdk


def core_build(tmp):
    import build_card_fenestra as b
    info = b.build_core(tmp / "core")
    ensure(info["abi"] == 3, "unexpected Core ABI")
    return b.read_core(tmp / "core")


LIGHT_STACKS = ("--native-stack-bytes", "32768", "--user-stack-bytes", "8192")


def modules_build(tmp, sdk, base=False, light=False):
    modules = {}
    for name, source in (("hello", "examples/hello/module.c"), ("demo", "modules/demo/sdk.c")):
        dst = tmp / name
        subprocess.run([sys.executable, "-B", sdk / "host/build_sdk_module.py",
                        sdk / source, "--id", name, "--output-dir", dst,
                        "--portable", *(LIGHT_STACKS if light else ()), "--required", "0x100000" if name == "hello" else ("0x310000" if base else "0x370000")], cwd=sdk, check=True, stdout=subprocess.DEVNULL)
        pkg = (dst / (name + ".wlm")).read_bytes()
        ensure(struct.unpack_from("<I", pkg, 8)[0] == (3 if light else 2) and
               (not light or struct.unpack_from("<II", pkg, 120) == (32768, 8192)) and
               struct.unpack_from("<I", pkg, 116)[0] == 1, "unexpected portable WLM header")
        modules[name] = pkg
    return modules


def boot_fragment(tmp, p, eg, m1=None):
    """Leave a hole for the runtime-only displaced word and never package a MAIN."""
    import build_card_loader as loader
    cfg = dict(p)
    cfg["functions"] = {k: verify.number(v) for k, v in p["functions"].items()}
    cfg["tables"] = {k: (verify.number(v), size) for k, (v, size) in p["tables"].items()}
    cfg["card_boot_hooks"] = tuple(map(verify.number, p["card_boot_hooks"]))
    cfg["ddr_range"] = tuple(map(verify.number, p["ddr_range"]))
    cfg["boot_max_drive_index"] = 1
    site = verify.number(p["extensions"]["loader.system-dispatch"])
    key = p["target"]
    loader.SITES[key] = {"z5ii_system_original": site}
    out = tmp / "loader"
    out.mkdir()
    address, trampoline = loader.native_inputs(key, cfg, eg, out)
    ensure(site == address, "dispatch mismatch")
    # The SDK extracts the single original instruction in tmp. Substitute
    # a zero UDF before assembling. Only the QEMU process image fills it.
    src = trampoline.read_text().splitlines()
    ensure(sum(line.startswith(".inst ") for line in src) == 1, "unexpected trampoline")
    trampoline.write_text("\n".join(".word 0" if line.startswith(".inst ") else line for line in src) + "\n")
    # Only the private SDK archive is used. The C 1.20 emulator's volume
    # becomes readable at event 25. Blocking CREATE_2ND stalls the app
    # sequence until shutdown. Keep the v3 wire layout and clear EARLY_BARRIER.
    source = loader.ROOT / "src" / "card_boot_entry.c"
    ensure(source.resolve().is_relative_to("/tmp") or source.resolve().is_relative_to("/var/tmp") or
           (tmp.parent.resolve().is_relative_to(OUT.resolve()) and source.resolve().is_relative_to(tmp.resolve() / "sdk")),
           "temporary SDK archive required")
    original = source.read_bytes()
    text = original.decode()
    prefix = "static int is_non_card_boot_stage(uint32_t event) {"
    ensure(text.count(prefix) == 1 and text.count("FX_CARD_BOOT_FLAG_EARLY_BARRIER | ") == 1,
           "unsupported loader policy layout")
    begin = text.index(prefix)
    end = text.index("\n}", begin) + 2
    text = text[:begin] + text[end:]
    text = text.replace("is_non_card_boot_stage(event)", "event == FX_BOOT_CARD_MOUNT")
    text = text.replace("FX_CARD_BOOT_FLAG_EARLY_BARRIER | ", "")
    ensure(text.count("event == FX_BOOT_CARD_MOUNT") == 1, "missing mount predicate")
    native = source.with_name("card_boot_native.c")
    if m1:
        import m1_build
        saved = native.read_bytes()
        text, code = m1_build.adapt(text, saved.decode(), m1 == "m2-dynamic", m1 in ("m2-full", "m4-furrykon", "m5a-furrykon", *v050.UNITS))
        if m1 in ("m4-furrykon", "m5a-furrykon"):
            import m4_build
            text = m4_build.bootstrap(text)
            if m1 == "m5a-furrykon":
                text = "#define Z5_M5A 1\n"+text
        if m1 in v050.UNITS:
            from zsp_sd import once
            text = once(text, "0x401f8780", "0x401f8240")
            text = once(text, "off<0x748", "off<0x800" if m1 in v050.v060.UNITS else ("off<0x7a0" if m1 in v050.v052.UNITS else "off<0x780"))
            text = once(text, "atomic_store((_Atomic uintptr_t *)(alias+0x6c0),0);",
                        ("atomic_store((_Atomic uintptr_t *)(alias+0x760),0);\n"
                         "            atomic_store((_Atomic uintptr_t *)(alias+0x768),0);\n"
                         "            atomic_store((_Atomic uintptr_t *)(alias+0x7a0),0);\n"
                         "            atomic_store((_Atomic uintptr_t *)(alias+0x7a8),0);\n"
                         "            atomic_store((_Atomic uintptr_t *)(alias+0x7b8),0);\n"
                         "            atomic_store((_Atomic uintptr_t *)(alias+0x7e0),0);")
                        if m1 in v050.v060.UNITS else
                        "atomic_store((_Atomic uintptr_t *)(alias+0x760),0);\n"
                        "            atomic_store((_Atomic uintptr_t *)(alias+0x768),0);")
            # Once released, hooks stay down through a cancelled shutdown.
            # The boot generation can only be replaced by a fresh attach.
            text = once(text, "            uint32_t requested = 1;\n"
                        "            (void)atomic_compare_exchange_strong(CTRL_W(alias,0x6a8),&requested,0);\n", "")
            # Disarm synchronously. Only the supervisor is allowed to flush
            # a pending request, outside the SysC event handler.
            text = once(text, "if (emergency) {\n            atomic_store((_Atomic uintptr_t *)(alias+0x680),0);",
                        "if (emergency || shutdown) {\n"
                        "            atomic_store((_Atomic uintptr_t *)(alias+0x6b0),0);\n"
                        "            atomic_store((_Atomic uintptr_t *)(alias+0x680),0);")
            text = once(text, "atomic_store(CTRL_W(alias,0x6b8),0);",
                        "atomic_store((_Atomic uintptr_t *)(alias+0x6b8),0);\n"
                        "            atomic_store((_Atomic uintptr_t *)(alias+0x748),0);")
        native.write_text(code)
    try:
        source.write_text(text)
        image = loader.link_loader(out, trampoline, site + 4)
    finally:
        source.write_bytes(original)
        if m1:
            native.write_bytes(saved)
    symbols = loader.run("llvm-nm", "--defined-only", out / "bootstrap.elf").splitlines()
    pos = next(int(s.split()[0], 16) for s in symbols if s.endswith(" fx_card_boot_original"))
    off = pos - loader.LOADER
    ensure(0 <= off <= len(image)-8 and image[off:off+4] == bytes(4) and
           image[off+4:off+8] == loader.branch(pos+4, site+4), "trampoline relocation")
    recipe = dict(schema="fenestra-z5ii.qemu-fragment/v1", firmware=p["sha256"],
                  origin=hex(loader.LOADER), site=hex(site), missing_word_offset=off,
                  control=hex(loader.CONTROL), fragment_sha256=sha(image), policy="mount-event-25")
    if m1:
        return m1_build.companion(out, image, recipe, m1)
    return image, recipe

POC_SHA = "fa66e4bdc94269e6c1a2b78307d8c5c9b3ecf077c5fb6547694f9f778dbcdf47"
POC_SIZE = 7540
FK_SIZE = 7776
FK_SHA = "7fd58c75c3a997d62ba598d18dbeb59395c53d438c0612e9555fb051b1ca06d1"
M1_CORE_SHA = "b83971e9705ef4333b5a9d92894065cdca1173219c3f9a0b92a89c286e1d7f8e"
M1_HELLO_SHA = "2bc43eb8248bbe1c3a541e257482ecbc36f28c694a47827f4f0e33076733712a"
POWER_PREIMAGES = {
    0x406af528: "3aa3de555e7a85e85818a7a4323db84cdb1578283e04fa6dcf2bc879bde62a39",
    0x40e87d68: "b36d8a169ec43a1525904e65872b314e060e00805018d22dd426d7806c4dc30e",
    0x40e87d4c: "f73add6c7e9f256fe5da29a88c76c53a0cc5d3474a2f7777b8e75ebbdec9c415",
    0x40e87e24: "4c7fef609a8d1110a559739b9e41a7dc6defe26a231d478f771282b6d9b842da",
}


def check_power(eg):
    for va, expected in POWER_PREIMAGES.items():
        ensure(sha(verify.view(eg, va, 16)) == expected, f"power entry mismatch at {va:#x}")


def read_fk(path):
    ensure(path.is_file() and path.stat().st_size == FK_SIZE, "expected 7776-byte fk754.wlm")
    data = path.read_bytes()
    ensure(sha(data) == FK_SHA, "wrong fk754.wlm pin")
    return data


CORE_ABI = "e0ba55d2a0210cccdba54c0a550e85a922d002175381522c68cdbe2e1fdc5cff"
PORTABLE = hashlib.sha256(b"fenestra.portable-sdk/v1").digest()


def initializer(digest):
    return "{" + ",".join(str(v) for v in bytes.fromhex(digest)) + "}"


def bindings(out, p, core, hello, m2=False, base=False):
    fields = {"ALLOC": "rtos.memory.allocate", "FREE": "rtos.memory.release",
              **{op.upper(): "camera.card." + op for op in ("open", "read", "close")},
              **{"TASK_" + op.upper(): "rtos.task." + op for op in ("create", "resume", "delay")},
              **{"DIR_" + op.upper(): "camera.card.directory." + op
                 for op in ("open", "next", "close")}}
    lines = []
    if base:
        for key in ("unlink","rmdir","mkdir","write"):
            section = "functions" if key == "write" else "extensions"
            name = "camera.card.write" if key == "write" else "card." + key
            lines.append(f"#define Z5_{key.upper()} UINT64_C({p[section][name]})")
    for macro, key in fields.items():
        ensure(p["evidence"][key]["level"] in ("LIVE_VERIFIED", "STATIC_HIGH"),
               f"unsafe or unverified binding: {key}")
        lines.append(f"#define Z5_{macro} UINT64_C({p['functions'][key]})")
    ensure(core["core_abi_sha256"] == CORE_ABI, "Core ABI changed")
    ensure(hello[24:56] == PORTABLE and struct.unpack_from("<Q", hello, 108)[0] == 0x100000,
           "unexpected hello module service requirements")
    for macro, val in {"TAG": f'"{TAG}"', "EG": initializer(verify.EG_SHA),
                       "CORE_ABI": initializer(CORE_ABI),
                       "HELLO_BYTES": len(hello), "HELLO_DIGEST": initializer(sha(hello)),
                       "FK_BYTES": FK_SIZE if m2 else POC_SIZE,
                       "FK_DIGEST": initializer(FK_SHA if m2 else POC_SHA)}.items():
        lines.append(f"#define Z5_{macro} {val}")
    (out / "bindings.h").write_text("\n".join(lines) + "\n", encoding="ascii")


MULTI = (*v050.UNITS, "m2-base", "m2-dynamic", "m2-full", "m4-furrykon", "m5a-furrykon")


def icon_set(out):
    """Build original monochrome flight symbols, with no firmware PNG input."""
    def chunk(name, data):
        return (struct.pack(">I", len(data)) + name + data +
                struct.pack(">I", zlib.crc32(name + data)))

    lines = ["// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0"]
    for i, (w, height) in enumerate(((72, 36), (24, 32), (28, 36), (64, 32))):
        raw = bytearray()
        for y in range(height):
            raw.append(0)
            v = (y * 32) // height
            for x in range(w):
                u = abs(2 * x + 1 - w) * 12 // min(w, height)
                body = u < 2 and 2 <= v <= 28
                wing = u <= 10 and 9 + u <= v <= 15 + u // 2
                tail = u < 6 and 22 + u <= v <= 25 + u
                raw.append(255 if body or wing or tail else 0)
        png = (bytes.fromhex("89504e470d0a1a0a") +
               chunk(b"IHDR", struct.pack(">IIBBBBB", w, height, 8, 0, 0, 0, 0)) +
               chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
        lines.append(f"static const uint8_t flight{i}[]={{" + ",".join(map(str, png)) + "};")
    (out / "flight.h").write_text("\n".join(lines) + "\n")


RC21 = "c390b825800dafe4c7d9ea6e20412653bbd05ca11cc8cebb6deea3ae6e47925d"
RC21_FRAGMENT = "dff70ba25a61fd364eb54cd210a2908a2121fa7d2e7ce1aa014f62ac5e433a78"
RC21_RECIPE = "6a98b6a501f6be0d7a65c606baf374ffbdddfe3e6edd3ad63e7fc20cade7def9"


def verify_rc21(eg, fragment, recipe):
    from build_m1_zplugin import build_m1_loader_zplugin
    ensure(sha(fragment) == RC21_FRAGMENT and sha(as_json(recipe)) == RC21_RECIPE,
           "RC2.1 fragment or recipe drift")
    plugin, _ = build_m1_loader_zplugin(eg, fragment, recipe, "m2-full")
    ensure(sha(plugin) == RC21, "RC2.1 plugin drift")


def port_build(out, p, core, hello, *, ui=None, m1=None, m2=False, m3=False, subjects=None):
    import build_card_fenestra as b
    out.mkdir(exist_ok=True)
    slim = m1 in v050.UNITS
    dev = m1 in (v050.DEV,v050.v051.DEV,v050.v052.DEV,v050.v060.DEV)
    is_v060 = m1 in v050.v060.UNITS
    unified = m1 in v050.UNIFIED
    wave = m1 in v050.WAVE
    m5 = m1 == "m5a-furrykon"
    m4 = m1 in ("m4-furrykon", "m5a-furrykon")
    if m4 or slim:
        m1 = "m2-full"
    bindings(out, p, core, hello, m2, m1 in ("m2-base", "m2-full"))
    conf = ['#include "bindings.h"', '#define FX_PORT_TARGET_IDENTITY Z5_EG',
            '#define FX_PORT_HEAP_ALLOCATE Z5_ALLOC', '#define FX_PORT_HEAP_RELEASE Z5_FREE',
            *(f'#define FX_PORT_TASK_{op} Z5_TASK_{op}' for op in ('CREATE', 'RESUME', 'DELAY')),
            *(f'#define FX_PORT_DDR_{kind} UINT64_C({v})'
              for kind, v in zip(('MIN', 'MAX'), p['ddr_range'], strict=True))]
    if m1 in ("m2-dynamic", "m2-full"):
        # The SDK requests pool 1 for temporary package reads. Redirect only
        # that private adapter. Every other Port allocation requires pool 0.
        conf[2] = "#define FX_PORT_HEAP_ALLOCATE z5_package_temp"
        with (out / "bindings.h").open("a", encoding="ascii") as header:
            header.write("#undef Z5_ALLOC\n#define Z5_ALLOC ((uintptr_t)z5_general)\n"
                         "void *z5_general(unsigned,unsigned);\n"
                         "void *z5_package_temp(unsigned,unsigned);\n"
                         f"#define Z5_POOL_ALLOC UINT64_C({p['functions']['rtos.memory.allocate']})\n")
    if m3:
        conf.insert(0, "#pragma once")
    (out / "platform_port_profile.h").write_text("\n".join(conf) + "\n", encoding="ascii")
    common = ("port_task.c", "port_address_space.c", "port_exec_context.c", "port_module_stage.c",
              "port_module_session.c", "private_call.S", "user_call.S")
    sources = [PORT / "port.c", PORT / "session.c", *("src/platform/common/" + f for f in common)]
    defines = ["FX_CARD_PORT_INPUTS=1"]
    if m1 in MULTI:
        defines.append("Z5_M2_BASE=1")
        sources[sources.index("src/platform/common/port_module_session.c")] = PORT / "m2_session.c"
        if m1 in ("m2-dynamic", "m2-full"):
            defines.append("Z5_DYNAMIC=1")
            if m1 == "m2-full":
                if m5:
                    import m5a_build
                    m5a_build.icons(out)
                    defines.extend(("Z5_M5A=1", f"M5_BUILD=0x{m5a_build.identity():08x}u"))
                elif not slim:
                    icon_set(out)
                defines.extend(("Z5_M2_FULL=1", "FX_UNIVERSAL_CORE=1"))
                sources += [PORT / (name + ".c") for name in (
                    "m2_full", "m2_guard_v2", "z5_safe_format_vnvm_v2", "z5_dual_slot",
                    "z5_lang_unlock", "z5_icon_host", "z5_icon_override")]
        else:
            sources += [PORT / "z5_safe_format_vnvm.c", PORT / "m2_guard.c"]
    if slim:
        defines.append("Z5_V050=1")
        if wave:
            defines.append("Z5_WAVE1=1")
        if dev:
            defines.append("Z5_DEV=1")
            if unified and os.environ.get("Z5_WD_QEMU_LOOPBACK") == "1":
                defines.append("Z5_WD_QEMU_LOOPBACK=1")
        sources = [s for s in sources if Path(s).stem not in
                   ("m2_full", "z5_icon_host", "z5_icon_override", "m2_guard_v2")]
        if is_v060:
            v050.v060.prepare(out, sources, defines)
            sources.append(PORT/"v050/qr_min.c")
        elif unified:
            v050.v052.prepare(out, sources, defines)
            sources.append(PORT/"v050/qr_min.c")
        sources += [out/"sd_full.c", out/"format_only.c", PORT/"zsp/zsp_catalog.c", PORT/"zsp/zsp_geometry.c"]
    if m4:
        defines.extend(("Z5_M4=1", "ZSP_PORT=1", "FK_SD_ENABLE_754_WRITE=1"))
        sources[sources.index(PORT / "m2_full.c")] = out / "sd_full.c"
        sources.append(PORT / "zsp/zsp_catalog.c")
    if m3:
        import m3_sd
        if not m4 and not slim:
            sources[sources.index(PORT / "m2_full.c")] = out / "sd_full.c"
            for header in PORT.glob("*.h"):
                shutil.copyfile(header, out / header.name)
        if not slim:
            m3_sd.project(out, PORT, m4)
        defines.append("Z5_M3_SD=1")
        sources.extend([PORT / "m3_display.c", "src/native_vg_call.S"])
        sources += [PORT / (name + ".c") for name in
                    ("m3_services", "m3_private_files", "m3_power_status_compat")]
        stage("m6", "revision", out.parent / "m6")
        abi = out.parent / "m6/src/platform/z63_c201/module_services/port_abi"
        for header in ("port_power_status.h", "port_module_memory.h"):
            shutil.copyfile(abi / header, out / header)
        with (out / "bindings.h").open("a", encoding="ascii") as header:
            seek = "camera.card.seek64"
            ensure(p["evidence"][seek]["level"] in ("LIVE_VERIFIED", "STATIC_HIGH"), "unverified seek64")
            header.write(f"#define Z5_SEEK64 UINT64_C({p['functions'][seek]})\n")
    if m2:
        ensure(m1 in ("m1-menu", *MULTI) and ui, "M2 requires Slim-Menu")
        defines.append("Z5_M2_SD=1")
        sources.append(PORT / "z5_power_status.c")
    if m1:
        defines.append("Z5_M1=1")
        if ui:
            sources.append(PORT / "z5_slim_menu_text.c")
            defines.append("Z5_SLIM_MENU=1")
    if ui:
        sources.append(PORT / ("m2_menu.c" if m1 in MULTI else "menu.c"))
        defines.append("Z5_UI=1")
    if m4:
        import zsp_sd
        objs = zsp_sd.compile_port(b, out, sources, tuple(defines))
    else:
        objs = b.compile_pie_sources(out, "port", sources, defines=tuple(defines))
    if m4:
        iat, imports = zsp_sd.build_iat(b, out, core["exports"], objs)
    else:
        iat, imports = b.build_port_iat_source(out, core["exports"], objs)
    ensure({"fx_card_boot_read", "fx_module_inspect_digest", "fx_core_image_bounds", "fx_service_dispatch"} <= set(imports),
           "required Core exports unavailable")
    if ui:
        ensure({"fx_native_menu_build", "fx_native_menu_link", "fx_ui_route_observed",
                *(("fx_native_text_bank_create",) if not is_v060 else ())} <= set(imports), "missing menu imports")
    objs += b.compile_pie_sources(out, "iat", (iat,))
    _, pie, syms = b.link_pie(out, "port", objs, "z5_install",
                              flags=("--undefined=fx_core_import_hashes", "--undefined=fx_core_iat",
                                     *(zsp_sd.link_flags() if m4 else ())))
    data = bytearray(pie["image"])
    for off in pie["relocs"]:
        data.extend(struct.pack("<I", off))
    struct.pack_into("<8I", data, 80, pie["rx_bytes"], pie["rw_file_bytes"], pie["rw_mem_bytes"],
                     len(pie["image"]), len(pie["relocs"]), len(imports),
                     syms["fx_core_import_hashes"][0], syms["fx_core_iat"][0])
    struct.pack_into("<I", data, 12, zlib.crc32(data[16:], zlib.crc32(data[:12])) & 0xffffffff)
    hdr = b.HEADER.unpack_from(data)
    dispatch = "z5_port_dispatch" if m1 == "m2-full" else "z5_dispatch"
    ensure(hdr[:3] == (b.PORT_MAGIC, 3, 144) and hdr[4:6] == (bytes.fromhex(verify.EG_SHA), bytes.fromhex(CORE_ABI))
           and hdr[-4:] == tuple(syms[name][0] for name in ("z5_install", "z5_attach", dispatch, "services"))
           and all(144 <= addr < pie["rx_bytes"] and not addr % 4 for addr in hdr[-4:]),
           "Port header validation")
    meta = dict(imports=imports, rx=pie["rx_bytes"], rw=pie["rw_mem_bytes"],
                relocations=len(pie["relocs"]), entries=list(hdr[-4:]))
    if m2:
        if m3:
            import m3_core
            m3_core.verify_port(data, pie["rx_bytes"], pie["relocs"])
            if m4:
                meta["subjects"] = dict(keys=subjects, diag=syms["zsp_log"][0], admission=syms["z5_admission"][0])
            meta["sd_log_offset"] = syms["m3_sd_log"][0]
            meta["launch_offset"] = syms["m3_launch"][0]
            if slim:
                meta["subjects"] = dict(keys=subjects, diag=syms["zsp_log"][0], open=not subjects)
                meta["slim"] = {k: syms[k][0] for k in ("slim","zsp_items","m3_settings_request","v050_copy","v050_slider",*(("v050_help","v050_help_visible") if not wave else ()),"v050_language","v050_format","v050_format_mbr","save_slot","m3_lock","m3_unlock","text","v050_running","gate","alias","z5_aborted","z5_menu_publish","m3_power","zsp_select","v050_arm","z5_compare32","z5_compare64","z5_update32","z5_loan")}
                if unified:
                    meta["af"]={k:syms[k][0] for k in ("af_owner","af_install","af_toggle","af_dispatch","af_icon_entry",
                        "af_snapshot","af_probe","af_options","af_advanced","af_tx","af_icons","af_change")}
                if wave:
                    meta["slim"].update({k:syms[k][0] for k in
                        ("ux","ux_route","ux_request","ux_gui_attach","ux_gui_detach","ux_apply_scene","ux_retire","ux_load_lut")})
                    if unified:
                        for extra_sym in ("em","wave_row","wave_descriptors","z5_menu_init","v050_unpublish",
                                          "wd","wd_request_toggle","wd_request_stop","wd_cycle_cfg_mode",
                                          "wd_toggle_prefer_raw","wd_toggle_qr_stage","wd_request_switch_ap",
                                          "wd_request_push_peer","wd_toggle_qr_overlay","wd_qr_ok_action",
                                          "wd_clear_qr_overlay","z5_present_qr","wd_cycle_p2f_mode",
                                          "wd_toggle_p2f_pill","wd_p2f_mock","batt_hud",
                                          "v60","film_ui","pc_proxy","pc_install","film_enabled","film_draft","film_ready",
                                          "film_labels","pc_live","settings","z5_pool_remaining","v060_font_online","v060_font_mounts","v060_help_resolve"):
                            if extra_sym in syms:
                                meta["slim"][extra_sym]=syms[extra_sym][0]
                    if dev:
                        meta["slim"]["ux_preview_stats"]=syms["ux_preview_stats"][0]
                ensure(not any(k.startswith("z5_vnvm") for k in syms) and
                       not any(k in syms for k in ("z5_enable_vnvm", "z5_flush_task", "z5_specs",
                                                    "native_read", "z5_decode")), "VNVM code in slim Port")
            meta["pool_sample_offset"] = syms["z5_pool_sample"][0]
            meta["scene_offset"] = syms["z5_scene_log"][0]
        meta["power_cache_offset"] = syms["z5_power_cache"][0]
    if m1 in MULTI:
        if m1 in ("m2-dynamic", "m2-full"):
            if m1 == "m2-full":
                meta["full_offsets"] = {key: syms[key][0] for key in
                                        ("z5_full_diag", "z5_guard_entry", *(() if slim else ("z5_icon_entry",)),
                                         "z5_full_start", "z5_full_post_menu", "z5_drive", "z5_icon_resource")}
            else:
                ensure(not any(k.startswith(("z5_guard", "z5_vnvm", "z5_safe_format")) for k in syms),
                       "storage hooks in dynamic Port")
            meta["pools_offset"] = syms["z5_pools"][0]
            meta["rejected_offset"] = syms["z5_rejected"][0]
        meta.update(extra_offset=syms["z5_extra"][0], metrics_offset=syms["z5_metrics"][0],
                    hud_offset=syms["z5_hud"][0])
    return bytes(data), meta


def as_json(data):
    return (json.dumps(data, indent=2, sort_keys=True) + "\n").encode("ascii")


def publish(out, files):
    for path, data in files.items():
        dest = out / path
        ensure(dest.resolve().is_relative_to(out.resolve()), "unexpected symlink in build directory")
        dest.parent.mkdir(parents=True, exist_ok=True)
        temporary = dest.with_suffix(dest.suffix + f".{os.getpid()}.tmp")
        with temporary.open("xb") as buf:
            buf.write(data)
        temporary.replace(dest)


def assemble(tmp, p, core, boot, mods, frag, recipe, *, ui=None, m2=False, fk754=None, m3=False, eg=None, approved=()):
    slim = recipe.get("profile") in v050.UNITS
    m4 = recipe.get("profile") in ("m4-furrykon", "m5a-furrykon")
    subjects = None
    light = mods["hello"][8] == 3
    if slim:
        subjects = v050.prepare(tmp/"port", eg, approved, bool(approved))
    if m4:
        import zsp_sd
        subjects = zsp_sd.prepare(tmp/"port", frag, eg, approved, recipe["profile"] == "m5a-furrykon", p)
    port, meta = port_build(tmp / "port", p, core, mods["hello"], ui=ui, m1=recipe.get("profile"),
                            m2=m2, m3=m3 or m4 or slim, subjects=subjects)
    dynamic = slim or m4 or recipe.get("profile") in ("m2-dynamic", "m2-full")
    if dynamic:
        # The locked SDK exports every function by default. Relink only the
        # verified Port imports so section GC can discard unused subsystems.
        import build_card_fenestra as b
        if m4:
            # Only the disposable M4 Core export changes. Release the 512 KiB
            # Port file buffer before attach, after install and relocation.
            from m4_build import defer_attach
            defer_attach(tmp / "sdk/src/core_port.c")
        if recipe["profile"] in v050.v060.UNITS:
            # Compact Core is relinked after PORT, so reserve its exact mapping.
            mapped = (meta["rx"] + meta["rw"] + 4095) & ~4095
            ensure(max(len(port), mapped) <= 90 * 4096, "v060 Port exceeds 90 pages")
            v050.v060.stage_core(tmp / "sdk", mapped)
        original = b.defined_object_functions
        sources = b.SHARED
        try:
            b.defined_object_functions = lambda objs: set(original(objs)).intersection(meta["imports"])
            if m3 or m4 or slim:
                import m3_core
                runtime = m3_core.compose(tmp / "sdk", tmp / "private", PORT / "port.c")
                ensure(sources.count(m3_core.SOURCE) == 1, "Core runtime source list")
                b.SHARED = tuple(runtime if path == m3_core.SOURCE else path for path in sources)
            b.build_core(tmp / "compact")
            if m3 or m4 or slim:
                meta["runtime"] = m3_core.verify_link(b.symbols(tmp / "compact/main.elf"), meta["imports"])
            core, boot = b.read_core(tmp / "compact")
        finally:
            b.SHARED = sources
            b.defined_object_functions = original
        ensure(set(core["exports"]) == set(meta["imports"]) and
               core["core_abi_sha256"] == CORE_ABI, "compact Core ABI or import drift")
    if m4:
        ensure(max(len(boot), len(port)) < 112 * 1024, f"M4 initial read capacity exceeded (BOOT={len(boot)}, Port={len(port)})")
    files = {"FENESTRA/BOOT.BIN": boot, f"FENESTRA/PORTS/{TAG}.BIN": port,
             "FENESTRA/hello.wlm": mods["hello"]}
    if m2:
        ensure((dynamic or sha(boot) == M1_CORE_SHA) and
               sha(mods.get("legacy_hello", mods["hello"])) == M1_HELLO_SHA, "M1 Core/hello drift")
        if recipe["profile"] in MULTI:
            files.update({"FENESTRA/demo.wlm": mods["demo"], "qemu/loader.fragment": frag,
                          "qemu/recipe.json": as_json(recipe)})
        if fk754 is not None:
            files["FENESTRA/fk754.wlm"] = read_fk(fk754)
    else:
        files.update({"examples/demo.wlm": mods["demo"], "qemu/loader.fragment": frag,
                      "qemu/recipe.json": as_json(recipe)})
    if m4:
        subprocess.run([sys.executable, "-B", tmp / "sdk/host/build_sdk_module.py", ROOT / "tests/m3_probe.c",
                        "--id", "m3_probe", "--portable", *(LIGHT_STACKS if light else ()), "--output-dir", tmp / "m3_probe"], cwd=tmp,
                       check=True, stdout=subprocess.DEVNULL)
        files["qemu/m3_probe.wlm"] = (tmp / "m3_probe/m3_probe.wlm").read_bytes()
    if m3:
        # Keep test modules out of the SD upgrade tree.
        for name in ("hello", "demo", "fk754"):
            path = f"FENESTRA/{name}.wlm"
            if path in files:
                files[f"qemu/{name}.wlm"] = files.pop(path)
        for test in ("m3_probe", "m3_calib"):
            subprocess.run([sys.executable, "-B", tmp / "sdk/host/build_sdk_module.py",
                            ROOT / f"tests/{test}.c", "--id", test, "--portable",
                            *(LIGHT_STACKS if light and test == "m3_probe" else ()),
                            "--output-dir", tmp / test], cwd=tmp, check=True, stdout=subprocess.DEVNULL)
            files[f"qemu/{test}.wlm"] = (tmp / test / f"{test}.wlm").read_bytes()
    if recipe.get("profile") in v050.v060.UNITS:
        for sample in ("FENESTRA/hello.wlm", "FENESTRA/demo.wlm"):
            files.pop(sample, None)
    manifest = dict(schema="fenestra-z5ii.qemu-build/v1", emulation_only=True,
                    target=p["target"], firmware=verify.EG_SHA, compiler=compiler_id(),
                    sdk=LOCK["wl"]["revision"], abi=p["abi"], port=meta,
                    core_abi=CORE_ABI, core_exports=core["export_count"],
                    external_module_sha256=FK_SHA if m2 else POC_SHA,
                    files={k: dict(bytes=len(v), sha256=sha(v)) for k, v in files.items()})
    if m3 or m4 or slim:
        # The locked target's ABI records the legacy default. Publish the
        # additional portable header support separately from the SDK lock.
        manifest["sd_modules"] = dict(accepted_headers=[2, 3],
                                      boot_marker=None if slim else "FENESTRA/B_D6280B.FLG")
    if slim:
        manifest.update(sd_only=False, nor_units=v050.UNITS[recipe["profile"]], hardware_target=False,
                        experimental_no_go=True,
                        version="0.7.0" if recipe["profile"] in v050.v060.UNITS else
                        ("0.5.2-furrykon" if recipe["profile"] in v050.v052.UNITS else
                        "0.5.1" if recipe["profile"] in v050.v051.UNITS else "0.5.0"),
                        ddr=v050.memory(boot,port))
    elif m4:
        from build_m1_zplugin import PROFILES
        manifest.update(sd_only=False, nor_units=PROFILES[recipe["profile"]], hardware_target=False,
                        experimental_no_go=True)
        manifest["sd_upgrade"] = dict(nor_units=[], base_plugin_sha256=zsp_sd.PLUGIN[recipe["profile"] == "m5a-furrykon"])
        if recipe["profile"] == "m5a-furrykon":
            import m5a_build
            manifest.update(m5a=m5a_build.metadata())
    elif recipe.get("profile") == "m2-base":
        manifest.update(sd_only=False, nor_units=[31, 46, 51, 128, 214])
    elif recipe.get("profile") == "m2-full":
        manifest.update(sd_only=False, nor_units=[31, 46, 47, 51, 128, 214, 215])
    elif recipe.get("profile") == "m2-dynamic":
        manifest.update(sd_only=False, nor_units=[31, 51, 128, 214])
    elif m2:
        manifest.update(sd_only=True, nor_units=[31, 51, 128, 214])
    if "profile" in recipe:
        if recipe["profile"] in v050.v060.UNITS:
            manifest["candidate"] = "v0.7.0"
            manifest["version"] = "0.7.0"
        manifest["m1_profile"] = recipe["profile"]
        manifest["build_tag"] = recipe["build_tag"]
    # This flag describes the payload target. The enclosing QEMU bundle
    # retains its v1 emulation_only contract (card.py and verdict.py).
    if m3 or (not m2 or dynamic) and recipe.get("profile") in ("m1-core", "m1-menu", "m2-dynamic", "m2-full"):
        manifest["hardware_target"] = True
    if m3:
        manifest.update(sd_only=True, nor_units=[], base_plugin_sha256=RC21,
                        base_nor_units=[31, 46, 47, 51, 128, 214, 215], m1_profile="m3-sd")
    if ui:
        manifest["native_menu"] = ui
    files["manifest.json"] = as_json(manifest)
    return files


def build(p0, *, menu=False, m1=None, m2=False, fk754=None, m3=False, approved=(), light=False):
    if m1 in v050.UNIFIED and approved:
        raise ValueError("v052/v060 requires open subject validation")
    if light:
        ensure(m3 or m1 in ("m4-furrykon", "m5a-furrykon", *v050.UNITS), "light stacks require an SD profile")
    if approved:
        ensure(not (m3 or m2) and m1 in ("m4-furrykon", "m5a-furrykon", *v050.UNITS), "ZSP requires M4, M5-A or v050")
    if m3:
        m1 = "m2-full"
    base = m1 in MULTI
    with private_build() as tmp:
        sdk = prepare(tmp)
        if m1 in ("m4-furrykon", "m5a-furrykon", *v050.UNITS):
            # Total free is not the contiguous Pool 0 tail. Bound both
            # loader reads up front rather than depending on hole reuse.
            payload = sdk / "src/card_payload.c"
            source = payload.read_text()
            size = "INITIAL_BUF_CAP=512u*1024u"
            ensure(source.count(size)==1, "SDK boot read buffer changed")
            source = source.replace(size,"INITIAL_BUF_CAP=112u*1024u")
            read = "if(requested>READ_CHUNK)requested=READ_CHUNK;"
            ensure(source.count(read)==1, "SDK boot read bounds changed")
            # Consume the remaining capacity before requesting a larger buffer.
            payload.write_text(source.replace(read, read +
                "\n        if(loaded<*cap_io && requested>*cap_io-loaded)requested=*cap_io-loaded;"))
        eg = verify.read_eg(p0)
        if m1 in v050.WAVE:
            v050.v051.check(eg)
        p = verify.profile()
        verify.verify(p, eg, sdk / "targets/z63-c201.json")
        if base:
            from build_m1_zplugin import check_sites
            check_sites(eg, m1 in ("m2-full", "m4-furrykon", "m5a-furrykon", *v050.UNITS))
            check_power(eg)
        if m3:
            frag, recipe = boot_fragment(tmp, p, eg, "m2-full")
            verify_rc21(eg, frag, recipe)
        elif m2:
            check_power(eg)
            m1 = "m1-menu"
            frag, recipe = None, dict(profile=m1, build_tag="m1-164b5e99")
        else:
            frag, recipe = boot_fragment(tmp, p, eg, m1)
        if m1 in v050.v060.UNITS:
            payload = sdk / "src/card_payload.c"
            psrc = payload.read_text()
            ensure(psrc.count("INITIAL_BUF_CAP=112u*1024u") == 1, "v060 BOOT read cap patch")
            cap_kib = 288 if m1 == v050.v060.RELEASE else 300
            payload.write_text(psrc.replace("INITIAL_BUF_CAP=112u*1024u", f"INITIAL_BUF_CAP={cap_kib}u*1024u"))
        elif m1 in v050.v052.UNITS:
            # Keep NOR loader.fragment identical to 66_ (BOOT.BIN < 112 KiB),
            # while giving SD-resident BOOT.BIN a 256 KiB single contiguous read
            # buffer for the unified ~205 KiB P_D6280B.BIN Port.
            payload = sdk / "src/card_payload.c"
            psrc = payload.read_text()
            ensure(psrc.count("INITIAL_BUF_CAP=112u*1024u") == 1, "v052 BOOT read cap patch")
            payload.write_text(psrc.replace("INITIAL_BUF_CAP=112u*1024u", "INITIAL_BUF_CAP=256u*1024u"))
        mods = modules_build(tmp, sdk, base)
        if light:
            # Verify the frozen v2 module first. The v3 variant uses the
            # same segments, capabilities, digest and entry ABI.
            legacy = mods
            for name in ("hello", "demo"):
                (tmp / name).rename(tmp / ("legacy_" + name))
            mods = modules_build(tmp, sdk, base, True)
            mods["legacy_hello"] = legacy["hello"]
            for name in ("hello", "demo"):
                want = bytearray(legacy[name])
                struct.pack_into("<I", want, 8, 3)
                struct.pack_into("<II", want, 120, 32768, 8192)
                ensure(mods[name] == want, name + " v3 body drift")
        core, boot = core_build(tmp)
        ui = None
        if menu or m1 in ("m1-menu", *MULTI):
            import menu_profile
            (tmp / "port").mkdir(exist_ok=True)
            ui = menu_profile.write(tmp / "port", p, eg, tmp / "hello" / "module.elf")
        return assemble(tmp, p, core, boot, mods, frag, recipe, ui=ui, m2=m2 or base, fk754=fk754, m3=m3, eg=eg, approved=approved)


def sd_port_upgrade(files):
    """Extract only the reviewed Port over a frozen M4/M5-A SD Boot and resident."""
    manifest = json.loads(files["manifest.json"])
    ensure(manifest.get("m1_profile") in ("m4-furrykon", "m5a-furrykon"), "expected an M4 or M5-A bundle")
    expected = "763428e5d2729bbde5b263549fdaa9e980b387a160ca159eb24b96c0b39dfea4"
    ensure(sha(files["FENESTRA/BOOT.BIN"]) == expected, "frozen BOOT mismatch")
    key = f"FENESTRA/PORTS/{TAG}.BIN"
    ensure(len(files[key]) < 112*1024 and sha(files[key]) == manifest["files"][key]["sha256"], "Port bounds")
    manifest.update(sd_only=True, base_nor_units=manifest["nor_units"], nor_units=[],
                    base_plugin_sha256=manifest["sd_upgrade"]["base_plugin_sha256"],
                    base_boot_sha256=expected, files={key:manifest["files"][key]})
    return {key:files[key], "manifest.json":as_json(manifest)}


def m3_output(path):
    dest = (path or OUT / "m3-sd").resolve()
    relative = dest.relative_to(OUT.resolve())
    ensure(relative.parts and relative.parts[0].casefold() not in
           {"m1", "m1-core", "m1-menu", "m2-base", "m2-dynamic", "m2-full", "m4-furrykon", "m5a-furrykon", "m2-sd", "ui"},
           "M3 requires its own output directory under build/")
    return dest


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--p0", type=Path, required=True)
    cli.add_argument("--out", type=Path)
    cli.add_argument("--menu", action="store_true", help="build the separate native-menu Port under build/ui")
    cli.add_argument("--m1", action="store_true")
    cli.add_argument("--m1-profile", choices=("m1-core", "m1-menu", *MULTI))
    cli.add_argument("--m2-sd", action="store_true", help="SD only, existing m1-menu NOR")
    cli.add_argument("--fk754", type=Path, help="include the pinned optional fk754.wlm in the SD tree")
    cli.add_argument("--light-stacks", action="store_true",
                     help="build SD hello, demo and m3_probe as v3 (32 KiB native, 8 KiB EL0)")
    cli.add_argument("--m3-sd", action="store_true", help="SD-only upgrade over pinned RC2.1 NOR")
    cli.add_argument("--zsp-sd", choices=("m4-furrykon", "m5a-furrykon"),
                     help="output only the SD Port with an empty NOR change list")
    cli.add_argument("--zsp-approve", action="append", type=Path, default=[],
                     help="pin one reviewed, off-card KSP1 package to the SD Port (repeat up to eight)")
    cli.add_argument("--profile", choices=("release", "dev", *v050.UNITS), help="v0.5.0 fixed veneers, offline only")
    modes = cli.add_mutually_exclusive_group()
    modes.add_argument("--zsp-open", action="store_true", help="v050 default, validate every KSP1 on card")
    modes.add_argument("--zsp-strict", action="store_true", help="v050, require reviewed keys")
    args = cli.parse_args()
    if args.profile:
        if any((args.m1_profile,args.m1,args.zsp_sd,args.m3_sd,args.m2_sd,args.menu)):
            cli.error("v050 requires a separate output")
        args.m1_profile = {"release": v050.RELEASE, "dev": v050.DEV}.get(args.profile,args.profile)
    if args.m1_profile in v050.UNITS:
        if args.zsp_open and args.zsp_approve or args.zsp_strict and not args.zsp_approve:
            cli.error("open mode excludes approvals, strict mode needs at least one")
    elif args.zsp_open or args.zsp_strict:
        cli.error("v050 policy flags require a slim profile")
    if args.light_stacks and not (args.m3_sd or args.m1_profile in ("m4-furrykon", "m5a-furrykon", *v050.UNITS)):
        cli.error("--light-stacks requires M3-SD, M4, M5-A or v050")
    if args.zsp_sd:
        if any((args.m3_sd, args.m1_profile, args.m1, args.m2_sd, args.menu, args.fk754)):
            cli.error("--zsp-sd requires a separate output")
        args.m1_profile = args.zsp_sd
        base = OUT / "zsp-sd" / args.zsp_sd
        args.out = args.out or base
        if not args.out.resolve().is_relative_to(base.resolve()) or (args.out.exists() and any(args.out.iterdir())):
            cli.error(f"use an empty output directory under {base}")
    elif args.m3_sd:
        if args.m1_profile or args.m1 or args.m2_sd or args.menu:
            cli.error("--m3-sd is a separate build")
        try:
            args.out = m3_output(args.out)
        except ValueError as exc:
            cli.error(str(exc))
    elif args.m1_profile in MULTI:
        args.m1 = True
        if args.m1_profile in v050.UNITS:
            try:
                args.out = v050.output(OUT,args.m1_profile,args.zsp_approve,args.out)
            except ValueError as exc:
                cli.error(str(exc))
        else:
            args.out = args.out or OUT / args.m1_profile
            if not args.out.resolve().is_relative_to(OUT.resolve() / args.m1_profile):
                cli.error(f"outputs must stay under build/{args.m1_profile}")
        if not args.fk754 and (args.out / "FENESTRA/fk754.wlm").exists():
            args.fk754 = args.out / "FENESTRA/fk754.wlm"
    elif args.fk754 and not args.m2_sd:
        cli.error("--fk754 requires --m2-sd")
    if args.m2_sd:
        if args.menu or args.m1 or args.m1_profile:
            cli.error("--m2-sd is a separate build")
        args.out = args.out or OUT / "m2-sd"
        if not args.out.resolve().is_relative_to(OUT.resolve() / "m2-sd"):
            cli.error("M2 outputs must stay under build/m2-sd")
        if not args.fk754 and (args.out / "FENESTRA/fk754.wlm").exists():
            args.fk754 = args.out / "FENESTRA/fk754.wlm"  # retain only after pin validation
    elif args.m1:
        if args.menu:
            cli.error("--menu and --m1 are separate builds")
        args.m1_profile = args.m1_profile or "m1-menu"
        if args.out is None:
            args.out = OUT / "m1"
        if args.out.resolve() == OUT.resolve() or args.out.resolve().is_relative_to((OUT / "ui").resolve()):
            cli.error("M1 requires a separate output directory")
    elif args.m1_profile and not args.zsp_sd:
        cli.error("--m1-profile requires --m1")
    elif args.out is None:
        args.out = OUT
    if args.menu and args.out.resolve() == OUT.resolve():
        args.out = OUT / "ui"
    ensure(args.out.resolve().is_relative_to(OUT.resolve()), "outputs must stay under build/")
    artifacts = build(args.p0, menu=args.menu, m1=args.m1_profile, m2=args.m2_sd, fk754=args.fk754, m3=args.m3_sd, approved=args.zsp_approve, light=args.light_stacks)
    if args.zsp_sd:
        artifacts = sd_port_upgrade(artifacts)
    if args.m1_profile in v050.v060.UNITS:
        # Only retire products matching the previous signed-off manifest.
        prior = args.out / "manifest.json"
        old = json.loads(prior.read_bytes())["files"] if prior.is_file() else {}
        for sample in ("FENESTRA/hello.wlm", "FENESTRA/demo.wlm"):
            path = args.out / sample
            if path.exists():
                ensure(path.resolve().is_relative_to(args.out.resolve()) and not path.is_symlink()
                       and old.get(sample, {}).get("sha256") == sha(path.read_bytes()),
                       f"unmanaged file at {path}")
                path.unlink()
    publish(args.out, artifacts)
    print(artifacts["manifest.json"].decode())
