# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""v0.5.0 fixed veneers. Anonymous C120 QEMU guests only, never a physical target."""
import hashlib
from pathlib import Path
import struct
import v051
import v052
import v060

WAVE = (*v051.UNITS,*v052.UNITS,*v060.UNITS)
UNIFIED = (*v052.UNITS,*v060.UNITS)
PTP = (v051.DEV,*v052.UNITS,*v060.UNITS)

RELEASE = "v050-prod-release"
DEV = "v050-prod-dev"
UNITS = {**v051.UNITS, **v052.UNITS, **v060.UNITS, RELEASE: [31, 46, 51, 207, 214, 215], DEV: [31, 46, 51, 128, 207, 214, 215]}
PORT = Path(__file__).resolve().parents[1] / "port-z5ii"
ORIGIN = 0x401f8000
# Each site is a single B (BL for the original video memcpy).
# +32 is the displaced word. The branch back follows immediately.
ROUTES = {
    "text": (0x40339564, 40, 72),
    "format": (0x402e73b0, 128, 160),
    "format_mbr": (0x402ec668, 192, 224),
    "flag_get": (0x40d74230, 256, 288),
    "tkhd": (0x40cf2304, 320, None),
}
SLOTS = {"text": 0x680, "format": 0x6b0, "format_mbr": 0x748, "flag_get": 0x6b8, "tkhd": 0x760}
PAGES = {
    0x402e6000: "8ecedd937d8f78bbc85c09b8f12579020fea8338bd7dabd26a7d83ce72e97e92",
    0x40339000: "c1189af14a1efc2ba7e73022b22749778fe96f0c84c0a8169d16770036dd7147",
    0x402e7000: "ea025c84c7964281fa12f647d67e44b4a5e4d702fc9981ad8c6a0e93c99e6092",
    0x402ec000: "39a21155cd2c2dc79e667229d7a5730a60a7df29e274ab66b7c0495dc8bd64c8",
    0x40d74000: "ff96b426ed6830776f2c630878ba1a58ced4cbf3dc6429ade02596cc3eebafa6",
    0x40cf2000: "e9c6d7b719166ded178d4deb25134fee9c3cdf45f0828ab4dec15c9e8fbc8561",
    0x4051d000: "bd9b2bfadc811a8fb1c816572ebfc5a3f3fa199080e0c89d116dae15ac483b0f",
    0x43c2d000: "c574bab725285c4de54d3451fde308a63e47c6b00a585158f887771740bb215c",
}


def output(root,profile,approvals,requested):
    """Keep reviewed-key research builds outside the open delivery tree."""
    if profile not in UNITS:
        raise ValueError("unknown v050 profile")
    base = (root/"strict" if approvals else root)/profile
    path = requested or base
    if not path.resolve().is_relative_to(base.resolve()):
        raise ValueError(f"outputs must stay under {base}")
    return path


def hooks(profile):
    result = {"dispatch": [0x40d63c94, 0x401fd000, 0x5004]}
    if profile in (DEV,*PTP):
        result["ptp"] = [0x40803f68, ORIGIN, 24]
    for name, (site, entry, word) in ROUTES.items():
        result[name] = [site, ORIGIN+entry, word]
    if profile in WAVE:
        for name,(site,entry,word) in v051.ROUTES.items():
            result[name]=[site,ORIGIN+entry,word]
    return result


def check_pages(eg):
    for page, digest in PAGES.items():
        pos = page - 0x40160000
        if hashlib.sha256(eg[pos:pos+4096]).hexdigest() != digest:
            raise ValueError(f"C120 runtime page mismatch {page:#x}")


def tail(out, profile):
    from m1_build import cut
    src = (PORT/"m1_static_tail.S").read_text()
    src = cut(src, "#ifdef Z5_SLIM_MENU", ".section .rodata.descriptor",
              (PORT / "v050/veneers.S").read_text())
    if profile in (RELEASE,v051.RELEASE):
        src = cut(src, ".global m1_lookup,", "m1_dma:", """.global m1_lookup, m1_dma, m1_safe
m1_lookup:
    b m2_resolve
""")
        src = cut(src, "lookup:\n    // Lookup", "// Fixed veneers")
        src = src[:src.index(".section .rodata.descriptor")]
    if profile in WAVE:
        src = "#define Z5_WAVE1 1\n"+src
    path = out/"slim.S"
    path.write_text(src)
    return path


def reader(out, profile=None):
    from zsp_sd import once
    src = (PORT/"m1_fx10.c").read_text()
    # Leave m1_scan as pure slot resolution. The shared source is part of
    # the M5-A frozen identity. Specialize the opt-in FX11 snapshot only.
    src = once(src, "        full = full &&", "        int probe_log = full;\n        full = full &&")
    src = once(src, "{0x478,0x680}", "{0x478,0x680}, {0x690,0x69c}")
    src = once(src, "                if (spans[i][0]==0x700 && !full) continue;",
               """                if (spans[i][0]==0x690 && !probe_log) continue;
                if (spans[i][0]==0x700 && !full) continue;""")
    src = once(src, "    log[0]=i+1;\n    log[1]=(uint32_t)fd;", """    /* 1..4 SAFE.FLG, 5..8 SAFE.FLAG, 9 BOOT.BIN. */
    log[0]=i==2 && path[12]=='B' ? 9:i+1+4u*allow_dir_fallback;
    log[1]=(uint32_t)fd;
    log[2]=0;""")
    src = once(src,"    if (fd>=0) return ((uint32_t (*)(int32_t))0x402e6a64)(fd) ? UINT32_MAX : 0;",
               """    if (fd>=0) {
        log[2]=((uint32_t (*)(int32_t))0x402e6a64)(fd);
        return log[2] ? UINT32_MAX : 0;
    }""")
    if profile in UNIFIED:
        src = v052.reader(src)
    if profile in v060.UNITS:
        ext = (PORT/"v060/ptp_ext.inc").read_text()
        src = once(src, "int m1_check(", ext + "int m1_check(")
        src = once(src, "    if (!r) return 0;", """    if (!r) return 0;
    if (r->length==32 && mr01(r,0)) return 1;""")
        src = once(src, "    if (!m1_check(desc,r)) return 0;", """    if (!m1_check(desc,r)) return 0;
    if (r->length==32) return mr01(r,1) || reply(r,0x201d,2);""")
    path = out/"slim_reader.c"
    path.write_text(src)
    return path


def verify_tail(profile, symbols, image):
    expected = dict(m1_text=40, m2_format=128, m2_format_mbr=192, m2_flag_get=256, v050_tkhd=320)
    if profile in WAVE:
        expected.update({k:r[1] for k,r in v051.ROUTES.items()})
    if any(symbols[k] != ORIGIN+v for k, v in expected.items()):
        raise ValueError("slim vector drift")
    if any(k.startswith(("m2_write", "m2_read", "m2_erase", "m2_lookup")) for k in symbols):
        raise ValueError("unexpected static vector")
    ptp = {"m1_exec","m1_check","m1_ptp_word","descriptor"}
    entry, = struct.unpack_from("<I", image)
    def branch(to):
        return 0x14000000 | (((to-ORIGIN)//4) & 0x03ffffff)
    if profile in (RELEASE,v051.RELEASE):
        if (ptp & symbols.keys() or b"fenestra-z5ii" in image or
                entry != branch(symbols["m2_resolve"]) or any(image[12:40])):
            raise ValueError("release contains static PTP or bad resolver")
    elif profile in (DEV,*PTP):
        if (not ptp <= symbols.keys() or entry != branch(ORIGIN+12) or
                symbols["m1_ptp_word"] != ORIGIN+24 or b"fenestra-z5ii" not in image):
            raise ValueError("missing Dev PTP entry")
        offset = symbols["descriptor"]-ORIGIN
        if (offset < 0 or offset+64 > len(image) or
                struct.unpack_from("<II32xQQ",image,offset) !=
                (0x94f0,1,symbols["m1_check"],symbols["m1_exec"])):
            raise ValueError("Dev PTP descriptor or handlers")
    else:
        raise ValueError("unknown v050 profile")


def guard_load(src):
    """Only the v5 projection has an immutable accepted card generation."""
    from zsp_sd import once
    start=src.index("static int load(")
    end=src.index("static int save(",start)
    body=src[start:end]
    body=once(body,"return FN(Z5_CLOSE,Close)(fd) || !usable(g) ? -1 : rc;",
              "return !owner_live() || FN(Z5_CLOSE,Close)(fd) || !usable(g) ? -1 : rc;")
    body=body.replace("usable(g)", "(owner_live() && usable(g))")
    return src[:start]+"static bool owner_live(void);\n"+body+src[end:]


def prepare(out, eg, approved, strict):
    from zsp_sd import approve, once
    from m1_build import cut
    import shutil
    check_pages(eg)
    for name in PORT.glob("*.h"):
        shutil.copyfile(name, out/name.name)
    for sub in ("v050","zsp"):
        shutil.copytree(PORT/sub,out/sub,ignore=shutil.ignore_patterns("*.c"))
    guard = (PORT/"m2_guard_v2.c").read_text()
    guard = cut(guard, "static int native_read(", "static uint32_t native_attr(")
    guard = once(guard, "    p->stock_read = native_read;", "")
    guard = cut(guard, "z5_guard *z5_create(", "static int format(")
    guard = cut(guard, "static int data(", "int z5_dispatch(")
    guard = cut(guard, "    unsigned i = 0;\n    bool fmt =", "    unsigned old = atomic_load(&g->gate);\n    for (;;) {",
                """    (void)x1; (void)x2; (void)now;
    if (op!=Z5_FORMAT && op!=Z5_FORMAT_MBR) return Z5_PASS;
    atomic_store(&g->format_step,0);
    const bool fmt=true;
""")
    guard = once(guard, "fmt ? format(g, x0) : data(g, i, op, x1, x2, now)", "format(g, x0)")
    # The slim variant admits a bounded number of conflicting phase
    # changes. A failed acquisition must never submit a format.
    guard = guard[:guard.index("bool z5_seal(")]
    guard = once(guard,"while ((old & PHASE_MASK) == from) {",
                 "for (unsigned n=0; n<8 && (old & PHASE_MASK)==from; ++n) {")
    guard = once(guard,"while ((old & PHASE_MASK) < Z5_EMERGENCY_ABORT) {",
                 "for (unsigned n=0; n<8 && (old & PHASE_MASK)<Z5_EMERGENCY_ABORT; ++n) {")
    guard = once(guard,"for (;;) {\n        unsigned phase = old & PHASE_MASK;",
                 "for (unsigned n=0;;++n) {\n        if (n==8) return Z5_FMT_ERROR;\n"
                 "        unsigned phase = old & PHASE_MASK;")
    guard = guard.replace("atomic_compare_exchange_weak(", "z5_compare32(")
    guard = guard.replace("atomic_fetch_or(", "z5_or(").replace("atomic_fetch_sub(", "z5_drop(")
    (out/"format_only.c").write_text('#include "z5_atomic.h"\n'+guard)
    # Reuse the independently validated SD reader, M3 VFS and format
    # adapters. The source of the installed M5-A identity stays immutable.
    src = (PORT/"m2_full.c").read_text(encoding="utf-8")
    src = once(src,'#include "flight.h"', '#ifdef Z5_DEV\n#include "m4.h"\n#endif')
    src = cut(src, "static Z5Lang lang;", "static _Alignas(8) uint8_t record")
    src = cut(src, "static void *allocate(", "typedef uint32_t (*Close)")
    from m3_sd import storage
    src = guard_load(storage(src,slim=True))
    src = cut(src, "static int save(", "static bool matches(")
    src = cut(src, "static void whitelist(", "static void disarm(")
    src = cut(src, "static void flush_task(", "FxResult z5_full_start(", '#include "v050/runtime.inc"\n')
    src = cut(src, "    io=(z5_port)", "    z5_full_diag[FEATURES]=io.features;", """    io=(z5_port){.features=Z5_SAFE_FORMAT,.drive=z5_drive,.card_lock=&handles[0],
        .media=media,.same_card=same_card,.stat=stat_entry,.list=list};
    z5_bind_c120(&io);
    static z5_guard format_guard;
    guard=&format_guard;
    guard->p=&io;
    atomic_init(&guard->gate,Z5_RUNNING);
""")
    src = once(src, "    if (!z5_boot(guard) || !running()) goto fail;", "    if (!running()) goto fail;")
    src = once(src, "    language();\n    bool bound=bind_icons();", "    if (!configure()) goto fail;")
    src = cut(src, "    if (bound) {", "    if (atomic_load(W(4))&4) { disarm();")
    src = cut(src, "    if (stack) {", "bool z5_vnvm_active(", """    if (task.id>0) return r;\n    if (stack) FN(Z5_FREE,void (*)(void *))(stack);
    guard=NULL;
    return r;
}

""")
    src = src[:src.index("bool z5_vnvm_active(")] + """
void z5_full_post_menu(void) {
    atomic_store(&settings,M3_READY);
    atomic_store(&slim.menu_tail,z5_pool_remaining());
}
#endif
"""
    src = once(src, "int rc=z5_dispatch(guard,(z5_op)op,a,b,c,now_ms());", """if (op>Z5_FORMAT_MBR) return Z5_PASS;
    atomic_store(&format_requested,1);
    int rc=z5_dispatch(guard,(z5_op)op,a,b,c,now_ms());""")
    src = once(src, "static uintptr_t alias;", "static uintptr_t alias;\nstatic _Atomic unsigned format_requested;")
    src = once(src, "    if ((marker!=M3_VIRTUAL && marker!=M3_SAFE)", "    if (!running() || (marker!=M3_SAFE)")
    src = once(src, "static bool marker_ready(", """/* Only the existing supervisor may finish an accepted request during
 * shutdown. A card generation change always defeats the drain. */
static bool draining_settings;
static bool settings_permitted(void) {
    return running() || (draining_settings && atomic_load(W(0x6a8))==1 && same_card(NULL));
}
static bool marker_live(const M3Media *m) {
    if (!draining_settings) return live(m);
    return settings_permitted() && m->drive==z5_drive && same_card(NULL) &&
        m->generation==m3_media().generation && media(NULL) && !z5_cancelled(guard);
}
static bool marker_ready(""")
    src = once(src, "return running() && !atomic_load(W(0x6d8)) && live(m)",
               "return settings_permitted() && !atomic_load(W(0x6d8)) && marker_live(m)")
    src = once(src, "return fd>=0 && live(m) && !FN(Z5_CLOSE,Close)(fd)",
               "return fd>=0 && marker_live(m) && !FN(Z5_CLOSE,Close)(fd)")
    src = once(src, "ok=fd>=0 && live(&m) && !FN(Z5_CLOSE,Close)(fd)",
               "ok=fd>=0 && marker_live(&m) && !FN(Z5_CLOSE,Close)(fd)")
    src = once(src, "if (!running() || draining() || !m3_lock(true))",
               "if (!settings_permitted() || draining() || !m3_lock(true))")
    src = once(src, '    char vnvm[]="A:\\\\FENESTRA\\\\VNVM.ON", safe[]=', "    char safe[]=")
    src = once(src, "    char *path=bit==M3_VIRTUAL ? vnvm : safe;", "    char *path=safe;")
    src = once(src, "for (unsigned i=0;i<3;i++)", "for (unsigned i=0;i<1;i++)")
    src = once(src, "enum { STACK=8192 };", "enum { STACK=16384 };")
    src = once(src, "    atomic_store(W(0x6b8),0);", "    atomic_store(PTR(0x6b8),0);\n    atomic_store(PTR(0x748),0);")
    src = once(src, "    atomic_store(PTR(0x6b0),(uintptr_t)z5_guard_entry);",
               "    if (!v050_arm(PTR(0x6b0),(uintptr_t)v050_format) ||\n        !v050_arm(PTR(0x748),(uintptr_t)v050_format_mbr)) { disarm(); return FX_INTERRUPTED; }")
    src = once(src, "    if (atomic_load(W(4))&4) { disarm();", "    if (!running()) { disarm();")
    src = once(src, "    if (guard && (atomic_load", "    if (atomic_load(W(0x750)) && guard && (atomic_load")
    src = once(src, "    atomic_store(PTR(0x6c0),0);",
               "    atomic_store(PTR(0x760),0);\n    atomic_store(PTR(0x768),0);")
    # Do not change m2_full.c, which participates in the historic M5 build ID.
    # M-04 (R294): replace O(N^2) dir re-open in Safe Format enumerate() with a
    # single cached streaming cursor in the disposable v060 projection.
    src = once(src, "static int enumerate(const char *dir,uint32_t skip,z5_entry *out,const char *key,uint64_t *token) {\n    int32_t fd=-1;\n    if (*dir!=z5_drive || !usable(guard) ||\n        FN(Z5_DIR_OPEN,uint32_t (*)(const char *,int32_t *))(dir,&fd) || fd<0) return -1;\n    int rc=-1;",
"""static int32_t list_fd=-1;
static uint32_t list_pos;
static uint64_t list_hash;
static void list_reset(void) {
    if (list_fd>=0) { if (usable(guard)) (void)FN(Z5_DIR_CLOSE,Close)(list_fd); list_fd=-1; }
    list_pos=0u; list_hash=0u;
}
static int enumerate(const char *dir,uint32_t skip,z5_entry *out,const char *key,uint64_t *token) {
    int32_t fd=-1;
    if (*dir!=z5_drive || !usable(guard)) { list_reset(); return -1; }
    bool stream=!key;
    uint64_t dh=1469598103934665603ULL;
    if (stream) for (const char *p=dir;*p;p++) { dh^=(uint8_t)*p; dh*=1099511628211ULL; }
    if (stream && list_fd>=0 && list_hash==dh && skip==list_pos) { fd=list_fd; skip=0u; }
    else {
        list_reset();
        if (FN(Z5_DIR_OPEN,uint32_t (*)(const char *,int32_t *))(dir,&fd) || fd<0) return -1;
        if (stream) { list_fd=fd; list_hash=dh; list_pos=0u; }
    }
    int rc=-1;""")
    src = once(src, "    return FN(Z5_DIR_CLOSE,Close)(fd) || !usable(guard) ? -1 : rc;\n}\nstatic int list(",
"""    if (stream) {
        if (!rc && usable(guard)) { list_pos++; return 0; }
        list_reset();
        return !usable(guard) ? -1 : rc;
    }
    return FN(Z5_DIR_CLOSE,Close)(fd) || !usable(guard) ? -1 : rc;
}
static int list(""")
    src = src.replace("atomic_fetch_add(", "z5_add(").replace("atomic_fetch_or(", "z5_or(")
    src = src.replace("atomic_compare_exchange_strong(", "z5_compare32(")
    for key in ("LOCKS","FORMAT_CALLS"):
        src = src.replace("++z5_full_diag["+key+"];", "z5_add(&z5_full_diag["+key+"],1);")
    (out/"sd_full.c").write_text('#include "z5_atomic.h"\n'+src, encoding="utf-8")
    from sc_font import F2_OFFSET, F2_BYTES, sc_header
    start = F2_OFFSET - 0x160000  # EG starts at P0 + 0x160000.
    (out/"v050/sc_map.h").write_text(sc_header(eg[start:start+F2_BYTES]), encoding="ascii")
    entries = approve(eg, approved, True)
    rows = ",\n".join("{" + ",".join(map(str, bytes.fromhex(e[0]))) + "}" for e in entries)
    (out/"slim_keys.h").write_text(f"#define V050_STRICT {int(strict)}\n#define V050_KEYS {len(entries)}u\n"
                                  f"static const uint8_t keys[][32]={{{rows or '{0}'}}};\n")
    return [e[0] for e in entries]


def memory(boot, port):
    result = {}
    for name, data, offset in (("core",boot,boot.index(b"FPI1")+4),("port",port,80)):
        rx, rw_file, rw = struct.unpack_from("<III", data, offset)
        if not rx or rx%4096 or rw_file>rw or rx+rw_file>len(data):
            raise ValueError("PIE memory layout")
        mapped = rx + ((rw+4095)&~4095)
        result[name] = dict(file=len(data), rx=rx, rw_file=rw_file, rw=rw,
                            mapped=mapped, allocation=mapped+4095)
    return result
