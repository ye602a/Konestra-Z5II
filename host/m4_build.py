# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Offline M4 linker. B4-2 remains an external input under its own terms."""
import os
import struct
import subprocess
from pathlib import Path

import build_m1_zplugin as pack
from build_m1_zplugin import _require, sha256_hex, encode_arm64_b, decode_arm64_b

PORT = Path(__file__).resolve().parents[1] / "port-z5ii"
CAVE = 0x401d0000
SITES = {
    "ready": (0x40c9ae28, 0),
    "take": (0x40c9aae0, 0),
    "post": (0x40c9ab84, 0),
    "service": (0x40c9a300, 0),
    "submit4": (0x40c9a87c, 0),
    "submit8": (0x40c9a8c8, 0),
    "complete": (0x40c9a4b4, 0),
    "dma_boot": (0x40c9bc90, 0x40cabfb8),
    "dma_late": (0x40c9b940, 0x40cabfb8),
    "reset": (0x40c9a694, 0x40c0c194),
}
PINS = {
    "fk_ipu.S": "504fa82035a413b2c0883294022e40d68c111fba30f636fad73f2a2727b59e72",
    "fk_ptp.c": "5f4d29413943b33331f81018bd0553e416b00c155a992ac8fca42b051af1169c",
    "fk_sd_entry.S": "9e931e692c8a606c0ac3860e5a1210fcd9d00e9c891dcc115b177a005bd8e60f",
    "fk_sd_loader.c": "7a352ea1b7cc1b1e867f5c05d2dfb98054bbd2e5027bb86149330564ea5399c3",
    "fk_sd_loader.h": "5f63f64dcfd74a6f5f8d2df501bf05845d5a247a35067514907455b4d6356e7a",
    "fk_spans.inc": "098f0e853f17707fc7d79ec204f2949aaabde6480fb786bfa4d4b1b69cf2791e",
    "fk_transaction.inc": "c4b1cac89d5bd657b62216017dc99b42f5d6b986d0d850a2625d173d03103593",
}


def defer_attach(path):
    text = path.read_text()
    # M4 Port brings up supervision before allocating the Core runtime.
    # Keep the validated services visible. Attach returns all init errors
    # through the standard abort path, including cancellation during settle.
    start = text.index("    result = fx_core_runtime_init(svc);")
    end = text.index("    record_boot_status(load->control_alias, FX_BOOT_STAGE_PORT_INSTALL, FX_OK);",start)
    text = text[:start] + "    fx_core_runtime_bind(0,svc);\n" + text[end:]
    for old, new in (
        ("} CoreLoad;", "    const FxCorePort *installed;\n} CoreLoad;"),
        ("    const CoreLoad *load = context;", "    CoreLoad *load = context;"),
        ("    record_boot_status(load->control_alias, FX_BOOT_STAGE_PORT_ATTACH, FX_OK);",
         """    load->installed = live;
    return FX_OK;
}

static FxResult attach_installed(const CoreLoad *load) {
    const FxCorePort *live = load->installed;
    if (!live) return FX_STATE;
    FxResult result;
    record_boot_status(load->control_alias, FX_BOOT_STAGE_PORT_ATTACH, FX_OK);"""),
        ("25u, 5000u, publish, &load);",
         "25u, 5000u, publish, &load);\n    if (result == FX_OK) result = attach_installed(&load);"),
    ):
        _require(text.count(old) == 1, "Core attach lifecycle")
        text = text.replace(old, new)
    path.write_text(text)


def bootstrap(text):
    # U31 is the sole boot worker. Transfer supervision to the Port monitor
    # only once it exists. No WLM, format hook or VNVM client runs this early.
    start, finish = "    char payload[]=", "        run_worker(ctx);"
    _require(text.count(start) == text.count(finish) == 1, "M4 boot lifecycle")
    text = text.replace("off<0x748", "off<0x7e0")
    return text.replace(start, "    NATIVE(0x401d0008,void (*)(uintptr_t))(alias);\n"+start).replace(
        finish, finish+"\n        NATIVE(0x401d000c,void (*)(uintptr_t))(alias);")


def sources():
    src = Path(os.environ.get("FK_SD_LOADER", PORT.parents[1] / "FurryKON/z5ii/sd_loader")) / "src"
    inputs = {}
    for name, digest in PINS.items():
        raw = (src / name).read_bytes().replace(b"\r\n", b"\n")
        _require(sha256_hex(raw) == digest, "wrong B4-2 input: " + name)
        inputs[name] = raw.decode()
    return inputs


def stage(out):
    src = sources()
    # Replace the registry walk only. Acquire a once-published control page.
    # The gate remains reachable throughout shutdown.
    asm = src["fk_ipu.S"]
    # Also protect scratch registers and flags in the four function
    # wrappers. The caller LR remains at sp+8 for the ready classifier.
    saves = """
.macro m4_save
    stp x8, x9, [sp, #-96]!
    stp x10, x11, [sp, #16]
    stp x12, x13, [sp, #32]
    stp x14, x15, [sp, #48]
    stp x16, x17, [sp, #64]
    mrs x9, nzcv
    str x9, [sp, #80]
.endm
.macro m4_restore
    ldr x9, [sp, #80]
    msr nzcv, x9
    ldp x16, x17, [sp, #64]
    ldp x14, x15, [sp, #48]
    ldp x12, x13, [sp, #32]
    ldp x10, x11, [sp, #16]
    ldp x8, x9, [sp], #96
.endm
"""
    asm = saves + asm.replace("fk_hook_ready:", "fk_hook_ready:\n    m4_save")
    asm = asm.replace("ldp x19, x30, [sp], #16", "ldp x19, x30, [sp], #16\n    m4_restore")
    asm = asm.replace("    stp x29, x30, [sp, #-16]!", "    m4_save\n    stp x29, x30, [sp, #-16]!")
    asm = asm.replace("1:  ldp x29, x30, [sp], #16", "1:  ldp x29, x30, [sp], #16\n    m4_restore")
    asm = asm[:asm.index("// Bounded lookup")] + """
locate:
    mov x17, x30
    bl m4_checked
    mov x30, x17
    cbnz x15, 1f
    mov w8, #0
    ret
1:  ldar w9, [x15]
    cmp w9, #2
    b.ne 2f
    cmp w8, #5
    b.lo 2f
    mov w8, #0
    ret
2:  add x15, x15, #0x300
""" + asm[asm.index("#if FK_SD_ENABLE_754_WRITE", asm.index("add x15, x15, #0x300")):]
    # priority is a private 32-bit unknown-caller counter protected by ipu.seq.
    asm = asm.replace("unknown:", """unknown:
    sub x10, x15, #0x300
    ldr w9, [x10, #0x44]
    add w9, w9, #1
    str w9, [x10, #0x44]""")
    api = src["fk_sd_entry.S"]
    (out / "observer.S").write_text(asm + "\n" + api[api.index(".section .rodata.api"):api.index("// Only the outer")])
    ptp = src["fk_ptp.c"].split("\n#ifndef FK_SD_HOST_SIM\nstruct command")[0]
    ptp = ptp[:ptp.index("    const volatile struct fk_control *found")] + """
#ifdef FK_SD_HOST_SIM
    uintptr_t p = fk_api.registry[0];
#else
    extern uintptr_t m4_lookup(void);\n    uintptr_t p = m4_lookup();
#endif
    if (!pool_ok(base, bytes) || bytes < sizeof(struct fk_control) || (p & 63) ||\n        p < base || p-base > bytes-sizeof(struct fk_control))
        return NULL;
    const volatile struct fk_control *c = (const volatile struct fk_control *)p;
    return c->magic == FK_MAGIC && c->version == 1 ? c : NULL;
}

""" + ptp[ptp.index("static int mount_changed"):]
    ptp = ptp.replace("        t->reset_count = ipu->resets;", """
        t->reset_count = ipu->resets;
        if (__atomic_load_n(&c->id,__ATOMIC_ACQUIRE)==2) {
            uint32_t ro[]={0x4f52344d,2,c->priority,__atomic_load_n(&c->proc,__ATOMIC_ACQUIRE)};
            project(b->reserved,ro,sizeof ro);
            t->proof_flags |= FK_WRITE_DISABLED_BUILD;
        }""")
    (out / "projection.c").write_text(ptp)
    loader = src["fk_sd_loader.c"].split("\nvoid fk_worker(")[0]
    loader = loader[:loader.index("    static const char flags")] + """
    if (!m4_readable(c)) return FK_CHANGED;
    int error;
""" + loader[loader.index("    *requests = 0;"):]
    # The validated header and explicit request authorize transient storage.
    # Claim it before hashing the full baseline, while the native startup
    # clients are still quiet. fk_poll owns release on every return path.
    claim = loader.index("    if (fk_pool_tail() <")
    end = loader.index("#endif",claim)
    baseline = loader.index("    uint64_t work = 0;", loader.index("static int validate("))
    _require(baseline < claim and "c->staging_raw = api->alloc" in loader[claim:end]
             and "api->release(c->staging_raw)" in loader[end:], "M4 staging ownership")
    loader = (loader[:baseline] + "    if (!m4_readable(c) || !m4_writer(c)) return FK_CHANGED;\n"
              + loader[claim:end] + loader[baseline:claim] + loader[end:])
    loader = loader.replace("c->buffer[0] < '1' || c->buffer[0] > '3'",
                            "(c->buffer[0] != '1' && c->buffer[0] != '3') || i != m4_owner(c)")
    loader = loader.replace("if (!allowed(digest, t->rom_crc32))",
                            "if (t->rom_crc32 != 0xa00b1350u || !allowed(digest, t->rom_crc32))")
    loader = loader.replace("if (!publish(c, api, same))",
                            "m4_no_io(c);\n    if (!m4_readable(c) || !publish(c, api, same))")
    tx = src["fk_transaction.inc"].replace("return *api->ready &&", "return m4_readable(c) && *api->ready &&")
    tx = tx.replace("    if (!closed && drain", "    m4_no_io(c);\n    if (!closed && drain")
    tx = tx.replace("    c->quiet_diag = 0;", "    if (!m4_writer(c)) return FK_CHANGED;\n    c->quiet_diag = 0;")
    tx = tx.replace("    volatile uint8_t *dst = NC_BODY;", "    if (!m4_transfer(c)) return 0;\n    volatile uint8_t *dst = NC_BODY;")
    _require(tx.count("!m4_transfer(c)") == 1 and "!m4_writer(c)" in tx, "M4 writer barriers")
    tx = tx.replace("    uint64_t begin_copy = ticks();", """    uint64_t begin_copy = ticks();
    m4_timing(c,begin_copy);""")
    # The supervisor owns the only stop retry budget. Propagate interrupted
    # delay from both phases of drain; never retry a sleeping RTOS.
    tx = tx.replace("!healthy(c) || i >= 12 || api->delay(1)", "!healthy(c) || i >= 12")
    tx = tx.replace("        ++t->quiesce_waits;\n    }\n    if (!t->rollback_pending",
                    "        if (api->delay(1)) return FK_SLEEP;\n        ++t->quiesce_waits;\n    }\n    if (!t->rollback_pending")
    tx = tx.replace("if (api->delay(1)) break;", "if (api->delay(1)) { error=FK_SLEEP; break; }")
    tx = tx.replace("if (!closed && drain(c, api, &start)) return;", """
    if (!closed) {
        int rc=drain(c, api, &start);
        if (rc==FK_SLEEP) isolate_unhealthy(c, FK_SLEEP);
        if (rc) return;
    }""")
    tx = tx.replace("    t->gate_state = FK_GATE_FAULT_ISOLATED;\n    t->transition_reason",
                    "    __atomic_fetch_or(&c->ipu.gate_word,CLOSED,__ATOMIC_RELEASE);\n"
                    "    t->gate_state = FK_GATE_FAULT_ISOLATED;\n    t->transition_reason")
    loader = loader.replace("    uint32_t mask = 0;\n    if (!*api->ready)",
                            "    if (!m4_readable(c)) return FK_CHANGED;\n    uint32_t mask = 0;\n    if (!*api->ready)")
    loader = loader.replace("    c->native_status = 0;\n    unsigned prev", """
    Resident *r=(Resident *)c;
    if (r->scanned && !c->busy_backoff && c->last_err!=FK_BUSY_IPU) {
        if (c->activated && !healthy(c)) isolate_unhealthy(c,FK_BUSY_IPU);
        else if (c->activated && c->telemetry.first_new_job_seq &&
                 LOAD(c->ipu.completes)>=c->telemetry.first_new_job_seq)
            c->telemetry.proof_flags |= FK_JOB_AFTER_PUBLISH;
        return;
    }
    c->native_status = 0;
    unsigned prev""")
    loader = loader.replace("    if (prev != c->slot_states)", """
    if (error && m4_retry(c,error)) { c->slot_states=prev; return; }
    if (prev != c->slot_states)""")
    loader = loader.replace("if (!error && c->slot_states != prev) error = FK_CHANGED;",
                            "if (!error && !(c->slot_states & (1u<<(8*m4_owner(c))))) error=FK_CHANGED;")
    loader = loader.replace("        if (!error && (!active", """
        if (error && m4_retry(c,error)) return;
        if (!error) r->scanned=1;
        if (!error && (!active""")
    loader = loader.replace("    error = scan(c, api, &requests);\n    if (error)",
                            "    error = scan(c, api, &requests);\n    if (error && m4_retry(c,error)) return;\n    if (error)")
    loader = loader.replace("    if (c->activated || !requests) {",
                            "    if (c->activated || !requests) {\n        r->scanned=1;")
    loader = loader.replace("    c->verified_crc32 = c->candidate_crc;", "    r->scanned=1;\n    c->verified_crc32 = c->candidate_crc;")
    loader = loader.replace("        int fatal = error", "        if (m4_retry(c,error)) return;\n        int fatal = error")
    loader = loader.replace("    if (error || final_requests", "    if (error && m4_retry(c,error)) return;\n    if (error || final_requests")
    _require("if (api->delay(1)) return FK_SLEEP;" in tx and "if (!m4_readable(c)) return FK_CHANGED;\n    uint32_t mask" in loader,
             "M4 interrupt guards")
    (out / "fk_transaction.inc").write_text(tx)
    (out / "worker.inc").write_text(loader)
    # Match the full Port's 8 KiB SD transfer. Only the private trailing
    # bounce buffer grows. The public 4096-byte FKB3 layout never changes.
    header = src["fk_sd_loader.h"].replace("FK_CHUNK = 2048", "FK_CHUNK = 8192")
    header = header.replace('sizeof(struct fk_control) == 4096, "one control page"',
                            'sizeof(struct fk_control) == 10240, "M4 observer and private DMA"')
    (out / "fk_sd_loader.h").write_text(header)
    (out / "fk_spans.inc").write_text(src["fk_spans.inc"])


def link(out, tag):
    stage(out)

    def run(*args):
        return subprocess.check_output(args, cwd=out, text=True)

    flags = ["--target=aarch64-none-elf", "-O2", "-Wall", "-Wextra", "-Werror",
             "-ffreestanding", "-fno-builtin", "-mgeneral-regs-only", "-mstrict-align",
             "-fno-stack-protector", "-fno-pic", "-DFK_SD_ENABLE_754_WRITE=1",
             f'-DFK_BUILD_TAG="{tag}"', "-I.", "-I", PORT]
    for unit in ("observer.S", "projection.c", PORT / "m4_resident.c", PORT / "m4_vectors.S"):
        run("clang", *flags, "-c", unit, "-o", Path(unit).stem + ".o")
    (out / "resident.ld").write_text("""ENTRY(m4_start)
SECTIONS {
  . = 0x401d0000;
  .text : { *(.text.vectors) *(.text.ipu) *(.text*) }
  .rodata : { *(.rodata*) }
  .data : { *(.data*) *(.got*) *(.bss*) *(COMMON) }
  ASSERT(. <= 0x401e0000, "U29 overflow")
  ASSERT(SIZEOF(.data) == 0, "writable U29")
  /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
}
""")
    run("ld.lld", "--no-undefined", "-T", "resident.ld", "m4_vectors.o", "observer.o",
        "projection.o", "m4_resident.o", "-o", "resident.elf")
    _require(not run("llvm-nm", "-u", "resident.elf").strip() and
             "no relocations" in run("llvm-readelf", "-r", "resident.elf"), "dynamic U29")
    run("llvm-objcopy", "-O", "binary", "resident.elf", "resident.bin")
    symbols = {name: int(a, 16) for a, _, name in
               (line.split() for line in run("llvm-nm", "--defined-only", "resident.elf").splitlines())}
    _require(symbols["m4_start"] == CAVE, "M4 vector")
    blob = (out / "resident.bin").read_bytes()
    hooks = {name: [symbols["fk_hook_"+name], symbols["fk_resume_"+name]] for name in SITES}
    return blob, hooks


def materialize(stock, fragment, recipe):
    _require(recipe.get("profile") == "m4-furrykon" and
             sha256_hex(fragment) == recipe.get("fragment_sha256"), "M4 fragment")
    # Validate the U31 portion and every displaced word on the same stock EG.
    tail, code = fragment[:0x7000], fragment[0x7000:]
    layout = dict(recipe, profile="m2-full", fragment_sha256=sha256_hex(tail))
    image = bytearray(pack.materialize(stock, tail, layout, "m2-full"))
    start = CAVE - pack.EG_BASE_VA
    _require(0 < len(code) <= 65536 and not any(stock[start-64:start+65536+64]), "U29 guard")
    hooks = recipe.get("ipu", {})
    _require(hooks.keys() == SITES.keys(), "U201 hook set")
    image[start:start+len(code)] = code
    # Pin both ends independently of the untrusted build recipe. These
    # offsets belong to this vector and observer ABI, not the B4 ELF.
    expected = [(16, 268), (272, 360), (364, 448), (452, 544), (548, 616),
                (620, 688), (692, 760), (764, 828), (832, 896), (900, 964)]
    _require([hooks[k] for k in SITES] == [[CAVE+a, CAVE+b] for a, b in expected],
             "U201 vector table")
    for off in range(0, 16, 4):
        target = decode_arm64_b(CAVE+off, struct.unpack_from("<I", code, off)[0])
        _require(CAVE+964 < target < CAVE+len(code), "U29 vector bound")
    previous = CAVE + 12
    for name, (site, dest) in SITES.items():
        entry, resume = hooks[name]
        _require(previous < entry < resume <= CAVE+len(code)-4 and not (entry | resume) & 3,
                 "U201 hook layout: "+name)
        previous = resume
        pos = site - pack.EG_BASE_VA
        slot = resume - pack.EG_BASE_VA
        original, = struct.unpack_from("<I", stock, pos)
        link = 1 << 31 if dest else 0
        if dest:
            _require(original == encode_arm64_b(site, dest) | link, "U201 BL preimage")
        else:
            _require(image[slot-4:slot] == stock[pos:pos+4], "U201 replay: "+name)
        _require(decode_arm64_b(resume, struct.unpack_from("<I", image, slot)[0]) == resume,
                 "U201 continuation: "+name)
        struct.pack_into("<I", image, slot, encode_arm64_b(resume, dest or site+4))
        struct.pack_into("<I", image, pos, encode_arm64_b(site, entry) | link)
    return bytes(image)
