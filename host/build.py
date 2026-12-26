#!/usr/bin/env python3
"""Build an emulation-only card and a non-standalone QEMU loader fragment."""
import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path

from deps import ROOT, LOCK, private_build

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


def prepare(tmp):
    os.environ["PATH"] = str(LLVM) + os.pathsep + os.environ["PATH"]
    os.environ["PYTHONDONTWRITEBYTECODE"] = "1"
    ver = subprocess.check_output(["clang", "--version"], text=True).splitlines()[0]
    ensure("21.1.8" in ver, "requires LLVM 21.1.8")
    sdk = tmp / "sdk"
    sys.path.insert(0, str(sdk / "host"))
    return sdk


def core_build(tmp):
    import build_card_fenestra as b
    info = b.build_core(tmp / "core")
    ensure(info["abi"] == 3, "unexpected Core ABI")
    return b.read_core(tmp / "core")


def modules_build(tmp, sdk):
    modules = {}
    for name, source in (("hello", "examples/hello/module.c"), ("demo", "modules/demo/sdk.c")):
        dst = tmp / name
        subprocess.run([sys.executable, "-B", sdk / "host/build_sdk_module.py",
                        sdk / source, "--id", name, "--output-dir", dst,
                        "--portable", "--required", "0x100000" if name == "hello" else "0x370000"], cwd=sdk, check=True, stdout=subprocess.DEVNULL)
        pkg = (dst / (name + ".wlm")).read_bytes()
        ensure(struct.unpack_from("<I", pkg, 8)[0] == 2 and
               struct.unpack_from("<I", pkg, 116)[0] == 1, "expected portable WLM v2")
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
    ensure(source.resolve().is_relative_to("/tmp") or source.resolve().is_relative_to("/var/tmp"),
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
        text, code = m1_build.adapt(text, saved.decode())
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
CORE_ABI = "e0ba55d2a0210cccdba54c0a550e85a922d002175381522c68cdbe2e1fdc5cff"
PORTABLE = hashlib.sha256(b"fenestra.portable-sdk/v1").digest()


def initializer(digest):
    return "{" + ",".join(str(v) for v in bytes.fromhex(digest)) + "}"


def bindings(out, p, core, hello):
    fields = {"ALLOC": "rtos.memory.allocate", "FREE": "rtos.memory.release",
              **{op.upper(): "camera.card." + op for op in ("open", "read", "close")},
              **{"TASK_" + op.upper(): "rtos.task." + op for op in ("create", "resume", "delay")},
              **{"DIR_" + op.upper(): "camera.card.directory." + op
                 for op in ("open", "next", "close")}}
    lines = []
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
                       "FK_BYTES": POC_SIZE, "FK_DIGEST": initializer(POC_SHA)}.items():
        lines.append(f"#define Z5_{macro} {val}")
    (out / "bindings.h").write_text("\n".join(lines) + "\n", encoding="ascii")


def port_build(out, p, core, hello, *, ui=None, m1=None):
    import build_card_fenestra as b
    out.mkdir(exist_ok=True)
    bindings(out, p, core, hello)
    conf = ['#include "bindings.h"', '#define FX_PORT_TARGET_IDENTITY Z5_EG',
            '#define FX_PORT_HEAP_ALLOCATE Z5_ALLOC', '#define FX_PORT_HEAP_RELEASE Z5_FREE',
            *(f'#define FX_PORT_TASK_{op} Z5_TASK_{op}' for op in ('CREATE', 'RESUME', 'DELAY')),
            *(f'#define FX_PORT_DDR_{kind} UINT64_C({v})'
              for kind, v in zip(('MIN', 'MAX'), p['ddr_range'], strict=True))]
    (out / "platform_port_profile.h").write_text("\n".join(conf) + "\n", encoding="ascii")
    common = ("port_task.c", "port_address_space.c", "port_exec_context.c", "port_module_stage.c",
              "port_module_session.c", "private_call.S", "user_call.S")
    sources = [PORT / "port.c", PORT / "session.c", *("src/platform/common/" + f for f in common)]
    defines = ["FX_CARD_PORT_INPUTS=1"]
    if m1:
        defines.append("Z5_M1=1")
        if ui:
            sources.append(PORT / "z5_slim_menu_text.c")
            defines.append("Z5_SLIM_MENU=1")
    if ui:
        sources.append(PORT / "menu.c")
        defines.append("Z5_UI=1")
    objs = b.compile_pie_sources(out, "port", sources, defines=tuple(defines))
    iat, imports = b.build_port_iat_source(out, core["exports"], objs)
    ensure({"fx_card_boot_read", "fx_module_inspect_digest", "fx_core_image_bounds", "fx_service_dispatch"} <= set(imports),
           "required Core exports unavailable")
    if ui:
        ensure({"fx_native_menu_build", "fx_native_menu_link", "fx_ui_route_observed",
                "fx_native_text_bank_create"} <= set(imports), "missing menu imports")
    objs += b.compile_pie_sources(out, "iat", (iat,))
    _, pie, syms = b.link_pie(out, "port", objs, "z5_install",
                              flags=("--undefined=fx_core_import_hashes", "--undefined=fx_core_iat"))
    data = bytearray(pie["image"])
    for off in pie["relocs"]:
        data.extend(struct.pack("<I", off))
    struct.pack_into("<8I", data, 80, pie["rx_bytes"], pie["rw_file_bytes"], pie["rw_mem_bytes"],
                     len(pie["image"]), len(pie["relocs"]), len(imports),
                     syms["fx_core_import_hashes"][0], syms["fx_core_iat"][0])
    struct.pack_into("<I", data, 12, zlib.crc32(data[16:], zlib.crc32(data[:12])) & 0xffffffff)
    hdr = b.HEADER.unpack_from(data)
    ensure(hdr[:3] == (b.PORT_MAGIC, 3, 144) and hdr[4:6] == (bytes.fromhex(verify.EG_SHA), bytes.fromhex(CORE_ABI))
           and hdr[-4:] == tuple(syms[name][0] for name in ("z5_install", "z5_attach", "z5_dispatch", "services"))
           and all(144 <= addr < pie["rx_bytes"] and not addr % 4 for addr in hdr[-4:]),
           "Port header validation")
    return bytes(data), dict(imports=imports, rx=pie["rx_bytes"], rw=pie["rw_mem_bytes"],
                             relocations=len(pie["relocs"]), entries=list(hdr[-4:]))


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


def assemble(tmp, p, core, boot, mods, frag, recipe, *, ui=None):
    port, meta = port_build(tmp / "port", p, core, mods["hello"], ui=ui, m1=recipe.get("profile"))
    files = {"FENESTRA/BOOT.BIN": boot, f"FENESTRA/PORTS/{TAG}.BIN": port,
             "FENESTRA/hello.wlm": mods["hello"], "examples/demo.wlm": mods["demo"],
             "qemu/loader.fragment": frag, "qemu/recipe.json": as_json(recipe)}
    manifest = dict(schema="fenestra-z5ii.qemu-build/v1", emulation_only=True,
                    target=p["target"], firmware=verify.EG_SHA, compiler="clang-21.1.8",
                    sdk=LOCK["wl"]["revision"], abi=p["abi"], port=meta,
                    core_abi=CORE_ABI, core_exports=core["export_count"],
                    external_module_sha256=POC_SHA,
                    files={k: dict(bytes=len(v), sha256=sha(v)) for k, v in files.items()})
    if "profile" in recipe:
        manifest["m1_profile"] = recipe["profile"]
        manifest["build_tag"] = recipe["build_tag"]
    if ui:
        manifest["native_menu"] = ui
    files["manifest.json"] = as_json(manifest)
    return files


def build(p0, *, menu=False, m1=None):
    with private_build() as tmp:
        sdk = prepare(tmp)
        eg = verify.read_eg(p0)
        p = verify.profile()
        verify.verify(p, eg, sdk / "targets/z63-c201.json")
        frag, recipe = boot_fragment(tmp, p, eg, m1)
        mods = modules_build(tmp, sdk)
        core, boot = core_build(tmp)
        ui = None
        if menu or m1 == "m1-menu":
            import menu_profile
            (tmp / "port").mkdir(exist_ok=True)
            ui = menu_profile.write(tmp / "port", p, eg, tmp / "hello" / "module.elf")
        return assemble(tmp, p, core, boot, mods, frag, recipe, ui=ui)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--p0", type=Path, required=True)
    cli.add_argument("--out", type=Path)
    cli.add_argument("--menu", action="store_true", help="build the separate native-menu Port under build/ui")
    cli.add_argument("--m1", action="store_true")
    cli.add_argument("--m1-profile", choices=("m1-core", "m1-menu"))
    args = cli.parse_args()
    if args.m1:
        if args.menu:
            cli.error("--menu and --m1 are separate builds")
        args.m1_profile = args.m1_profile or "m1-menu"
        if args.out is None:
            args.out = OUT / "m1"
        if args.out.resolve() == OUT.resolve() or args.out.resolve().is_relative_to((OUT / "ui").resolve()):
            cli.error("M1 requires a separate output directory")
    elif args.m1_profile:
        cli.error("--m1-profile requires --m1")
    elif args.out is None:
        args.out = OUT
    if args.menu and args.out.resolve() == OUT.resolve():
        args.out = OUT / "ui"
    ensure(args.out.resolve().is_relative_to(OUT.resolve()), "outputs must stay under build/")
    artifacts = build(args.p0, menu=args.menu, m1=args.m1_profile)
    publish(args.out, artifacts)
    print(artifacts["manifest.json"].decode())
