# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""M1-only transformations on the locked, disposable SDK export."""
import hashlib
import m2_sites
from pathlib import Path
import subprocess

PORT = Path(__file__).resolve().parents[1] / "port-z5ii"
ORIGIN = 0x401f8000


def cut(text, start, stop, replacement=""):
    if text.count(start) != 1 or text.count(stop) != 1:
        raise ValueError("SDK layout changed: " + start)
    return text[:text.index(start)] + replacement + text[text.index(stop):]


def adapt(text, native, dynamic=False, full=False):
    # M1 accepts PIE only. Do not allow flat images to overwrite the companion.
    text = cut(text, "    if (!data || !bytes", "\n}\n\ntypedef struct {\n    FxCardPayloadHeader",
               "    (void)offset; (void)data; (void)bytes; return FX_CAPABILITY;")
    text = cut(text, "    if (ctx->header.image_bytes >", "static FxCardMountState worker_mount_state",
               "    return FX_CAPABILITY;\n}\n\n")
    text = cut(text, "static void barrier_wait", "uint64_t fx_card_boot_dispatch")
    text = text.replace("        barrier_wait();", "").replace(
        "event == FX_BOOT_SHUTDOWN", "(event == 8 || event == 11 || (event >= 26 && event <= 28))")
    text = text.replace("    if (fx_card_boot_mount_state(0) == FX_CARD_MOUNT_FAILED) return;", "")
    # SysC carries a per-slot identifier at +0x28 (40d63c4c, 40d66288).
    # The second empty slot reports 27 just after 25 on a healthy single-card boot.
    text = text.replace("        start();", """        uint32_t slot = *(const uint32_t *)((const uint8_t *)message+40);
        if (slot == 0u) start(slot);""")
    flags = "    atomic_store_explicit(CTRL_W(alias, 32u), LOADER_FLAGS, memory_order_release);"
    if text.count(flags) != 1 or text.count("if (slot == 0u) start(slot);") != 1:
        raise ValueError("M1 slot policy drift")
    text = text.replace(flags, flags + "\n    atomic_store(CTRL_W(alias,0x6a0),slot);")
    text = text.replace("request_abort(alias, 1);", """
            if (event>=26 && event<=28) {
                uint32_t slot=*(const uint32_t *)((const uint8_t *)message+40);
                atomic_store(CTRL_W(alias,0x6a4),slot);
                uint32_t owner=atomic_load(CTRL_W(alias,0x6a0));
                if (owner<=1 && slot<=1 && owner!=slot)
                    return fx_card_boot_original(message,synchronous);
            }
            atomic_fetch_or(CTRL_W(alias,4u), FX_BOOT_GATE_ABORT);
            atomic_store((_Atomic uintptr_t *)(alias+0x680), 0);""")
    text = text.replace("static void worker(", "static void run_worker(").replace(
        "static void start(void)", """static void worker(void *ctx) {
    uintptr_t alias=fx_card_boot_active_alias();
    if (atomic_exchange(CTRL_W(alias,0x69c),1u)==0u) {
        atomic_fetch_add(CTRL_W(alias,0x688),1u);
        run_worker(ctx);
        atomic_fetch_add(CTRL_W(alias,0x688),255u);
    }
    NATIVE(0x40185d98,int32_t (*)(void))();
    for (;;) (void)fx_card_boot_wait_ms(0,1000);
}
static void start(uint32_t slot)""")
    native = native.replace("    return NATIVE(FX_BOOT_OPEN,", """
    if (!NATIVE(0x401f8008,int (*)(uintptr_t))(fx_card_boot_active_alias())) return -1;
    return NATIVE(FX_BOOT_OPEN,""").replace("NATIVE(FX_BOOT_READ,", "NATIVE(0x401f8004,")
    if full:
        text = text.replace("    atomic_store(CTRL_W(alias,0x6a0),slot);", "")
        text = text.replace("    void *allocation = fx_card_boot_allocate", """
    /* Only the winner initializes the private control extension. */
    for (unsigned off=0x680;off<0x748;off+=4) atomic_store(CTRL_W(alias,off),0);
    atomic_store(CTRL_W(alias,0x6a0),slot);
    atomic_fetch_add((_Atomic uint16_t *)(alias+0x6ac+2*slot),1);
    void *allocation = fx_card_boot_allocate""")
        text = text[:text.index("uint64_t fx_card_boot_dispatch(")] + (
            PORT / "m2_format_window.h").read_text() + (PORT / "m2_events.h").read_text()
        text = text.replace("    FxCardBootDrive drive_ctx", """
    enum { Z5_SLOT_PENDING = 3 };
    uint32_t selected=Z5_SLOT_PENDING;
    for (unsigned attempt=0;attempt<30 && selected==Z5_SLOT_PENDING;++attempt) {
        (void)fx_card_boot_wait_ms(0,50);
        selected=NATIVE(0x401f8780,uint32_t (*)(uintptr_t))(alias);
    }
    if (selected!='A' && selected!='B') {
        atomic_store(CTRL_W(alias,24u),FX_INTERRUPTED);
        atomic_store(CTRL_W(alias,0u),SKIPPED);
        return;
    }
    char payload[]=FX_BOOT_PAYLOAD_PATH;
    payload[0]=(char)selected;
    FxCardBootDrive drive_ctx""").replace("&io, FX_BOOT_PAYLOAD_PATH,", "&io, payload,")
        text = text.replace("(char)FX_BOOT_DRIVE,", "(char)selected,").replace(
            "(uint32_t)(uint8_t)FX_BOOT_DRIVE", "selected")
        native = native.replace("(char)FX_BOOT_DRIVE",
                                "(char)('A'+atomic_load((_Atomic uint32_t *)0x401ff6a0))")
        text = "#define Z5_M2_FULL 1\n" + text
        native = "#include <stdatomic.h>\n" + native
    if dynamic:
        text = text.replace("event == 11 ||", "event == 11 || event == 24 ||")
        text = text.replace("if (event>=26 && event<=28)",
                            "if (event==24 || (event>=26 && event<=28))")
        text = text.replace("if (owner<=1 &&", "if (event==24 && slot!=0) return fx_card_boot_original(message,synchronous);\n                if (owner<=1 &&")
        if text.count("event==24") != 2 or text.count("event == 24") != 1:
            raise ValueError("CardRemove policy drift")
    dispatch = text[text.index("static void start(uint32_t slot)"):]
    if any(call in dispatch for call in ("fx_card_boot_mount_state(", "fx_card_boot_wait_ms(",
                                         "fx_card_boot_read(", "barrier_wait(", "request_abort(")):
        raise ValueError("blocking operation in SysC path")
    if ("barrier_wait" in text or "request_abort" in text or "0x401f8008" not in native or
            "0x401f8004" not in native or "event == 11" not in text or "0x40185d98" not in text):
        raise ValueError("M1 loader policy drift")
    return text, native


def companion(out, loader, recipe, profile, *, _check_installed=False):
    import v050
    slim = profile in v050.UNITS
    m5 = profile == "m5a-furrykon"
    m4 = m5 or profile == "m4-furrykon"
    menu = slim or m4 or profile in ("m1-menu", "m2-base", "m2-dynamic", "m2-full")
    tag = "m1-" + hashlib.sha256(loader + profile.encode() + b"".join(
        f.read_bytes() for f in sorted(PORT.iterdir()) if f.suffix in (".h", ".c", ".S"))).hexdigest()[:8]
    if slim:
        # Changes to the reader or fixed veneers must invalidate the NOR tag.
        slim_reader = v050.reader(out,profile)
        low = b""
        if profile in v050.v060.UNITS:
            low, layout = v050.v060.low(out)
        elif profile in v050.v052.UNITS:
            low, layout = v050.v052.low(out)
        slim_tail = v050.tail(out,profile)
        tag = "v5-" + hashlib.sha256(loader + profile.encode() + slim_reader.read_bytes()
                                      + slim_tail.read_bytes()+low).hexdigest()[:8]
    if m5:
        import m5a_build
        tag = f"m5-{m5a_build.identity():08x}"
    if _check_installed:
        if profile != "m4-furrykon":
            raise ValueError("unexpected identity probe")
        tag = "m1-9076f597"
    source_tag = tag
    # Preserve released NOR identities. SD-only UI/HUD updates must not churn
    # the 4-unit NOR build_tag when the NOR loader & tail bytes are identical.
    legacy = {
        "m2-full": ("m1-0123afdb", "7ce0dcb57b047a5daadf9280227aa712418d3d5d92fd2a6d768c944dd2895a99"),
        "m2-base": ("m1-7668a4ed", "ed58ba056f978464c76d328ae1814e2991677d7fb44ca391f52d4b34f3c2c671"),
        "m1-menu": ("m1-9f9e9f87", "ed58ba056f978464c76d328ae1814e2991677d7fb44ca391f52d4b34f3c2c671"),
        "m1-core": ("m1-0d3318eb", "ed58ba056f978464c76d328ae1814e2991677d7fb44ca391f52d4b34f3c2c671"),
        "m2-dynamic": ("m1-df86770a", "8bde7a5b9ee1d1469cc54c25068ed5b92066a2aa04e4fb45be61792a6f1d7622"),
    }
    if m4:
        profile = "m2-full"
    if not m4 and profile in legacy and hashlib.sha256(loader).hexdigest() == legacy[profile][1]:
        tag = legacy[profile][0]
    extra = []
    flags = ["--target=aarch64-none-elf", "-Oz", "-Wall", "-Wextra", "-Werror", "-fPIC",
             "-ffreestanding", "-fno-builtin", "-mgeneral-regs-only", "-mstrict-align",
             "-fno-stack-protector", "-fvisibility=hidden", "-DZ5_M1=1", f'-DZ5_BUILD_TAG="{tag}"']
    if m4:
        flags.append("-DZ5_M4=1")
    if m5:
        flags.append("-DZ5_M5A=1")
    if profile == "m2-base":
        flags.append("-DZ5_M2_BASE=1")
        extra = [f"--defsym={name}_continue={site+4:#x}" for name, site, _ in m2_sites.guards()]
    if profile == "m2-full":
        flags.extend(("-DZ5_M2_FULL=1", "-fno-pic"))
        extra = [f"--defsym={name}_continue={site+4:#x}" for name, site, _ in m2_sites.full_hooks()]
    if slim:
        flags.extend(("-DZ5_M2_FULL=1", "-fno-pic", "-ffunction-sections", "-fdata-sections"))
        extra = [f"--defsym={name}_continue={site+4:#x}" for name, (site, _, _) in v050.ROUTES.items()
                 if name not in ("tkhd", "text")]
        extra.extend(("--defsym=stock_copy=0x40ce6680", "--gc-sections"))
        if profile in v050.WAVE:
            extra.extend(f"--defsym={k}_continue={va+4:#x}"
                         for k,(va,_,word) in v050.v051.ROUTES.items() if word)
            extra.extend(f"--defsym=stock_{k}={va:#x}" for k,va in v050.v051.CALLS.items())
    if slim or profile in ("m2-dynamic", "m2-full"):
        flags.append("-DZ5_DYNAMIC=1")
    if menu:
        flags.append("-DZ5_SLIM_MENU=1")

    def run(*args):
        return subprocess.check_output(args, cwd=out, text=True)

    if slim or profile == "m2-full":
        run("clang", *flags, "-c", PORT / "z5_dual_slot.c", "-o", "slots.o")
        extra.append("slots.o")
    if slim:
        flags.extend(["-I",str(PORT)])
    for name in ("m1_static_tail.S", "m1_fx10.c"):
        src = PORT / name
        if slim:
            src = slim_tail if name.endswith(".S") else slim_reader
        run("clang", *flags, "-c", src, "-o", name+".o")
    (out / "tail.ld").write_text("""ENTRY(m1_lookup)
SECTIONS {
  . = 0x401f8000;
  .text : { *(.text.tail) *(.text*) }
  .rodata : { *(.rodata*) }
  .data : { *(.data*) *(.got*) }
  .bss : { *(.bss*) *(COMMON) }
  ASSERT(. <= 0x401fd000, "tail overflow")
  ASSERT(SIZEOF(.data) + SIZEOF(.bss) == 0, "writable tail")
  /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
}
""")
    run("ld.lld", *extra, "-T", "tail.ld", "--no-undefined", "--defsym=ptp_continue=0x40803f6c",
        "--defsym=text_continue=0x40339568", "m1_static_tail.S.o", "m1_fx10.c.o", "-o", "tail.elf")
    if run("llvm-nm", "-u", "tail.elf").strip() or "no relocations" not in run("llvm-readelf", "-r", "tail.elf"):
        raise ValueError("non-static companion")
    sections = {parts[0]: int(parts[1]) for line in run("llvm-size", "-A", "tail.elf").splitlines()
                if (parts := line.split()) and parts[0].startswith(".")}
    symbols = {name: int(addr, 16) for addr, _, name in
               (line.split() for line in run("llvm-nm", "--defined-only", "tail.elf").splitlines())}
    if profile == "m2-dynamic" and any(k.startswith("m2_") for k in symbols):
        raise ValueError("unexpected storage vector in dynamic tail")
    if [symbols[k] for k in ("m1_lookup", "m1_dma", "m1_safe")] != [ORIGIN, ORIGIN+4, ORIGIN+8]:
        raise ValueError("tail vector moved")
    run("llvm-objcopy", "-O", "binary", "tail.elf", "tail.bin")
    tail = (out / "tail.bin").read_bytes()
    if slim:
        v050.verify_tail(profile, symbols, tail)
    hooks = v050.hooks(profile) if slim else {"dispatch": [0x40d63c94, 0x401fd000, 0x5000+recipe["missing_word_offset"]],
             "ptp": [0x40803f68, ORIGIN, symbols["m1_ptp_word"]-ORIGIN]}
    if menu and not slim:
        hooks["text"] = [0x40339564, symbols["m1_text"], symbols["m1_text_word"]-ORIGIN]
    if profile in ("m2-base", "m2-full"):
        for name, site, offset in (m2_sites.full_hooks() if profile == "m2-full" else m2_sites.guards()):
            hooks[name] = [site, symbols["m2_" + name], offset + 112]
    if (slim or profile == "m2-full") and (len(tail) > 0x5000 or len(loader) > 0x2000 or
                                 run("llvm-nm", "-u", "bootstrap.elf").strip()):
        raise ValueError("full loader contract")
    image = tail.ljust(0x5000, b"\0") + loader
    released = {"m2-full": "dff70ba25a61fd364eb54cd210a2908a2121fa7d2e7ce1aa014f62ac5e433a78",
                "m2-base": "3d002519ad953206651da7cdc04d17d1a0d78fed1c5ae08248e86cd4d8b44df0",
                "m1-menu": "3617cfbee1dec263a88d50e36cf73e75fc02bcb9bccaf1281155b27f74d5270e",
                "m1-core": "64468570b9a842a842de985541a83fc815e6ee8d898d2abb9c53b49b72f32404",
                "m2-dynamic": "15da036454ce2f2191c10a665a054aa9a43839728cd6577c475c284634505fdd"}
    if tag != source_tag and hashlib.sha256(image).hexdigest() != released[profile]:
        if image.count(tag.encode()) != 1:
            raise ValueError("ambiguous M1 tag")
        image = image.replace(tag.encode(), source_tag.encode())
        tag = source_tag
    if any(image[k:k+4] != bytes(4) for _, _, k in hooks.values() if k is not None):
        raise ValueError("non-zero displaced instruction")
    if m5:
        resident, ipu = m5a_build.link(out, tag)
        profile = "m5a-furrykon"
        image = image.ljust(0x7000, b"\0") + resident
    elif m4:
        import m4_build
        resident, ipu = m4_build.link(out, tag)
        profile = "m4-furrykon"
        image = image.ljust(0x7000, b"\0") + resident
        # SD-only changes also affect the all-source tag. Reuse the installed
        # identity only if the entire freshly linked fragment matches exactly.
        installed = "m1-9076f597"
        candidate = image.replace(tag.encode(), installed.encode())
        pinned = "c7900cc00aef8689e7781658b390e5cb7200666ddbbb2f4c13a80f55e331e0cb"
        if hashlib.sha256(candidate).hexdigest() == pinned:
            image, tag = candidate, installed
        elif not _check_installed:
            # LLD orders mergeable strings by content. A different tag can
            # move other literals, so substitution alone is insufficient.
            probe, metadata = companion(out, loader, recipe, profile, _check_installed=True)
            if hashlib.sha256(probe).hexdigest() == pinned:
                return probe, metadata
    if profile in v050.UNIFIED:
        image = image.ljust(0x7000, b"\0") + low
    return image, dict(**({"v052":layout} if profile in v050.UNIFIED else {}),
                       **({"ipu": ipu} if m4 else {}), schema="fenestra-z5ii.m1-fragment/v1", profile=profile, build_tag=tag,
                       firmware=recipe["firmware"], origin=hex(ORIGIN), control=recipe["control"],
                       fragment_sha256=hashlib.sha256(image).hexdigest(), hooks=hooks,
                       policy="async-event-25", tail_bytes=len(tail), sections=sections,
                       undefined=0, relocations=0, loader_bytes=len(loader))
