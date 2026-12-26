"""M1-only transformations on the locked, disposable SDK export."""
import hashlib
from pathlib import Path
import subprocess

PORT = Path(__file__).resolve().parents[1] / "port-z5ii"
ORIGIN = 0x401f8000


def cut(text, start, stop, replacement=""):
    if text.count(start) != 1 or text.count(stop) != 1:
        raise ValueError("SDK layout changed: " + start)
    return text[:text.index(start)] + replacement + text[text.index(stop):]


def adapt(text, native):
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
    dispatch = text[text.index("static void start(uint32_t slot)"):]
    if any(call in dispatch for call in ("fx_card_boot_mount_state(", "fx_card_boot_wait_ms(",
                                         "fx_card_boot_read(", "barrier_wait(", "request_abort(")):
        raise ValueError("blocking operation in SysC path")
    if ("barrier_wait" in text or "request_abort" in text or "0x401f8008" not in native or
            "0x401f8004" not in native or "event == 11" not in text or "0x40185d98" not in text):
        raise ValueError("M1 loader policy drift")
    return text, native


def companion(out, loader, recipe, profile):
    menu = profile == "m1-menu"
    tag = "m1-" + hashlib.sha256(loader + profile.encode() + b"".join(
        f.read_bytes() for f in sorted(PORT.iterdir()) if f.suffix in (".h", ".c", ".S"))).hexdigest()[:8]
    flags = ["--target=aarch64-none-elf", "-Oz", "-Wall", "-Wextra", "-Werror", "-fPIC",
             "-ffreestanding", "-fno-builtin", "-mgeneral-regs-only", "-mstrict-align",
             "-fno-stack-protector", "-fvisibility=hidden", "-DZ5_M1=1", f'-DZ5_BUILD_TAG="{tag}"']
    if menu:
        flags.append("-DZ5_SLIM_MENU=1")

    def run(*args):
        return subprocess.check_output(args, cwd=out, text=True)

    for name in ("m1_static_tail.S", "m1_fx10.c"):
        run("clang", *flags, "-c", PORT / name, "-o", name+".o")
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
    run("ld.lld", "-T", "tail.ld", "--no-undefined", "--defsym=ptp_continue=0x40803f6c",
        "--defsym=text_continue=0x40339568", "m1_static_tail.S.o", "m1_fx10.c.o", "-o", "tail.elf")
    if run("llvm-nm", "-u", "tail.elf").strip() or "no relocations" not in run("llvm-readelf", "-r", "tail.elf"):
        raise ValueError("non-static companion")
    sections = {parts[0]: int(parts[1]) for line in run("llvm-size", "-A", "tail.elf").splitlines()
                if (parts := line.split()) and parts[0].startswith(".")}
    symbols = {name: int(addr, 16) for addr, _, name in
               (line.split() for line in run("llvm-nm", "--defined-only", "tail.elf").splitlines())}
    if [symbols[k] for k in ("m1_lookup", "m1_dma", "m1_safe")] != [ORIGIN, ORIGIN+4, ORIGIN+8]:
        raise ValueError("tail vector moved")
    run("llvm-objcopy", "-O", "binary", "tail.elf", "tail.bin")
    tail = (out / "tail.bin").read_bytes()
    hooks = {"dispatch": [0x40d63c94, 0x401fd000, 0x5000+recipe["missing_word_offset"]],
             "ptp": [0x40803f68, ORIGIN, symbols["m1_ptp_word"]-ORIGIN]}
    if menu:
        hooks["text"] = [0x40339564, symbols["m1_text"], symbols["m1_text_word"]-ORIGIN]
    image = tail.ljust(0x5000, b"\0") + loader
    if any(image[k:k+4] != bytes(4) for _, _, k in hooks.values()):
        raise ValueError("non-zero displaced instruction")
    return image, dict(schema="fenestra-z5ii.m1-fragment/v1", profile=profile, build_tag=tag,
                       firmware=recipe["firmware"], origin=hex(ORIGIN), control=recipe["control"],
                       fragment_sha256=hashlib.sha256(image).hexdigest(), hooks=hooks,
                       policy="async-event-25", tail_bytes=len(tail), sections=sections,
                       undefined=0, relocations=0, loader_bytes=len(loader))
