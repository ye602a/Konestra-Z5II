# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""C120: U31 low read-only veneers + unchanged Wave 1 high half.
Only the external FurryKON assembler, icons and ROM-relative map are inputs.
The mutable observer, policy and writer live in the boot-pinned DDR Port.
"""
import hashlib
import importlib.util
from pathlib import Path
import struct
import subprocess
import v051

DEV, RELEASE = "v052-furrykon-dev", "v052-furrykon-release"
EXTRA = [47, 201, 252, 256, 269]
UNITS = {p: sorted(v051.UNITS[v051.DEV]+EXTRA) for p in (DEV, RELEASE)}
PORT = Path(__file__).resolve().parents[1]/"port-z5ii"
BASE = 0x401f0000
AP, ROI, BH, VEC = (BASE+n for n in (0x800, 0xb00, 0xe00, 0x2800))
ICONS = (0x40339094, 0x403390fc, 0x40339164, 0x402fb5f0, 0x402fbbcc, 0x402fb368)
# R228 event numbers 68..77. These sites are inside the relocated AF code,
# not proxies derived from drop/IRQ counts.
TRACE = (AP, BH+0x34, BH+0x7c, BH+0x1850, BH+0x1688, BH+0x16a4,
         BH+0x1940, BH+0x197c, BH+0x1938, BH+0x8d0)
RFC = "1e5a226fa2950cf1676916c7093b6bd0adaa76ed"


def check(value, why):
    if not value:
        raise ValueError(why)


def reader(src):
    from zsp_sd import once
    src = once(src, "    if (!r) return 0;", """    if (!r) return 0;
    if (r->type==1 && r->opcode==0x94f0 && r->length==16 &&
        (r->param==0x4d354131 || r->param==0x42485031)) return 1;""")
    src = once(src, "        snapshot(p,control(),pool_free(),LIVE(uint32_t,0xa03057e18),(uint32_t)z5_mounted(),",
               """        if (r->param==0x4d354131 || r->param==0x42485031) {
            const volatile uint8_t *page=control();
            if (!page) return reply(r,0x2019,2);
            uintptr_t fn=__atomic_load_n((const volatile uintptr_t *)(page+0x790),__ATOMIC_ACQUIRE);
            if (!fn || !((int (*)(void *,unsigned))fn)(p,r->param)) return reply(r,0x2019,2);
        } else snapshot(p,control(),pool_free(),LIVE(uint32_t,0xa03057e18),(uint32_t)z5_mounted(),""")
    return once(src, "(r,p,4096,UINT32_MAX)", "(r,p,r->param==0x42485031 ? 136:4096,UINT32_MAX)")


def low(out):
    import m4_build as m4
    import m5a_build
    from build_m1_zplugin import encode_arm64_b as branch
    # A private module instance avoids changing the frozen M5-A build identity.
    spec = importlib.util.spec_from_file_location("af_projection", m5a_build.__file__)
    a = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(a)
    a.AP, a.ROI, a.BH, a.VEC = AP, ROI, BH, VEC
    m4.stage(out)
    symbols = a.relocate(out)
    symbols.update(ap=AP, roi=ROI, bh=BH, control_page=0x401ff000, original_ap=0x40fd5d58,
                   original_roi=0x4108da30, role_ne=0x410d37ac, role_zero=0x410d5280,
                   native_dma=0x40cabfb8, native_h=0x40c9c094, native_send=0x40c0c3f0,
                   native_sync=0x40d30c4c, native_start=0x40c0bf40)
    symbols.update({f"cont{i}": p+4 for i,p in enumerate(a.SITES)})
    symbols.update({f"icon_cont{i}": p+4 for i,p in enumerate(ICONS)})
    bridges = (out/"bridges.inc").read_text()
    check(bridges.count("#0x750")==9, "BH bank references")
    bridges = bridges.replace("#0x750","#0x780")
    for index,pc in enumerate(TRACE):
        name,start = ("af0.bin",AP) if pc==AP else ("af2.bin",BH)
        path = out/name
        raw = bytearray(path.read_bytes())
        op, = struct.unpack_from("<I",raw,pc-start)
        # Only a load, store, constant or add; the relocated source is hash
        # checked by reference(). Never relocate a PC-relative instruction.
        check(op>>24 in (0xb9,0xd2,0x11,0x39), "R228 instruction")
        addr = BASE+0x500+index*64
        struct.pack_into("<I",raw,pc-start,branch(pc,addr))
        path.write_bytes(raw)
        symbols[f"after{index}"]=pc+4
        bridges += f"""
.section .trace,"ax"
.org {index*64}
    observe5 {68+index}
    restore5
    .inst {op:#x}
    b after{index}
"""
    (out/"bridges.inc").write_text(bridges)
    src=(PORT/"m5a/bridges.S").read_text()
    src=src[:src.index('.section .m5id')]+src[src.index('.section .m5ap'):]
    (out/"af.S").write_text(src)
    checked=(PORT/"m4_vectors.S").read_text().split(".text\n.global m4_lookup")[1]
    checked=checked.replace("0x401ff750","0x401ff780").replace("add x12, x10, #0x800",
        "sub x12,x9,#0x764\n    ldar w12,[x12]\n    cmp w12,#3\n    b.ne 1f\n    add x12,x10,#0xad8")
    checked=checked.replace("add x12, x12, #2, lsl","add x12, x12, #3, lsl")
    (out/"check.S").write_text(".text\n.global m4_lookup"+checked)
    # The observer needs no loader API or worker.
    obs = (out/"observer.S").read_text().split(".section .rodata.api")[0]
    (out/"observer.S").write_text(obs)
    (out/"low.ld").write_text("\n".join(f"{k} = {v:#x};" for k,v in symbols.items())+"""
ENTRY(m4_lookup)
SECTIONS {
  .icons 0x401f0000 : { *(.low_icons) }
  .trace 0x401f0500 : { *(.trace) }
  .ap 0x401f0800 : { *(.m5ap) }
  .roi 0x401f0b00 : { *(.m5roi) }
  .bh 0x401f0e00 : { *(.m5bh) }
  .vec 0x401f2800 : { *(.m5vec) *(.m5code) }
  .text : { *(.text) }
  .ipu 0x401f4000 : { *(.text.ipu) }
  .data : { *(.data*) *(.got*) *(.bss*) *(COMMON) }
  ASSERT(. <= 0x401f8000 && SIZEOF(.data)==0, "U31 low overflow or RW data")
  /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
}
""")
    def run(*args):
        return subprocess.check_output(args,cwd=out,text=True)
    objects=[]
    for unit in ("af.S","check.S","observer.S",PORT/"v052/low.S"):
        obj=Path(unit).stem+".o"
        run("clang","--target=aarch64-none-elf","-Wall","-Werror","-DFK_SD_ENABLE_754_WRITE=1",
            "-c",unit,"-o",obj)
        objects.append(obj)
    run("ld.lld","--no-undefined","-T","low.ld",*objects,"-o","low.elf")
    check("no relocations" in run("llvm-readelf","-r","low.elf"),"low relocations")
    run("llvm-objcopy","-O","binary","low.elf","low.bin")
    syms={k:int(addr,16) for addr,_,k in
          (s.split() for s in run("llvm-nm","--defined-only","low.elf").splitlines())}
    hooks={k:[syms["fk_hook_"+k],syms["fk_resume_"+k]] for k in m4.SITES}
    return (out/"low.bin").read_bytes(), dict(ipu=hooks, checked=syms["m4_checked"])


def apply(image, stock, code, layout):
    from build_m1_zplugin import encode_arm64_b as branch, EG_BASE_VA as origin
    import m4_build as m4
    import m5a_build as m5
    check(0<len(code)<=0x8000 and set(layout["ipu"])==set(m4.SITES),"U31 low layout")
    image[BASE-origin:BASE-origin+len(code)]=code
    def word(p):
        return struct.unpack_from("<I",image,p-origin)[0]
    def put(p, value):
        struct.pack_into("<I",image,p-origin,value)
    for i,p in enumerate(ICONS):
        a=BASE+i*128
        check(not word(a+112) and word(a+116)==branch(a+116,p+4),"icon fallback")
        put(a+112,word(p))
        put(p,branch(p,a))
    for name,(p,dst) in m4.SITES.items():
        entry,back=layout["ipu"][name]
        check(BASE+0x4000<=entry<back<BASE+len(code) and word(back)==branch(back,back),
              "U201 observer bounds")
        check(word(p)==(branch(p,dst)|0x80000000 if dst else word(back-4)), "U201 "+name)
        put(back,branch(back,dst or p+4))
        put(p,branch(p,entry)|(0x80000000 if dst else 0))
    for i,p in enumerate(m5.SITES):
        entry=VEC+4*i
        check(word(entry)>>26==5 and VEC<m5.target(entry,word(entry))<BASE+0x4000, "AF vector")
        put(p,branch(p,entry)|(0x80000000 if i in (1,2,10,12,13,17) else 0))
    pos=0x40c90000-origin
    changed=[i for i in range(65536) if image[pos+i]!=stock[pos+i]]
    check(len(set(i//4 for i in changed))==23 and len(changed)==89, f"U201 delta {len(changed)}")
    check(image[0x70000:0x80000]==stock[0x70000:0x80000], "U29 write")


def prepare(out, sources, defines):
    """Project only the queue walker, hooks and hardware phases into the PIE.
    No legacy worker, registry, model approvals, BA2 executable or VNVM calls.
    """
    import os
    import shutil
    import m5a_build
    from zsp_sd import once
    defines.extend(("Z5_V052=1","FK_SD_ENABLE_754_WRITE=1","M5_BUILD=0x05200001u"))
    rfc=Path(os.environ.get("E7_RFC",PORT.parent/"build/rfc"))/"include"
    for line in (PORT/"v052/rfc.lock").read_text().splitlines():
        digest,name=line.split()
        data=(rfc/name).read_bytes().replace(b"\r\n",b"\n")
        check(hashlib.sha256(data).hexdigest()==digest,"RFC "+name)
        # Keep the external files untouched. Cast enum masks before complement
        # in this disposable C11 projection for the SDK's -Wconversion build.
        data=data.replace(b"& ~(E7_",b"& ~(uint32_t)(E7_")
        (out/name).write_bytes(data)
    shutil.copytree(PORT/"v052",out/"v052")
    shutil.copyfile(PORT/"e7_af_bh02d/bh02d.h",out/"bh02d.h")
    sources.append(PORT/"e7_af_bh02d/bh02d.c")
    m5a_build.icons(out)
    loader=out.parent/"loader"
    shutil.copyfile(loader/"fk_sd_loader.h",out/"fk_sd_loader.h")
    # Keep the original M5 observer layout so the closed gate and the
    # paired-frame references share their already qualified offsets.
    tx=(loader/"fk_transaction.inc").read_text()
    (out/"queues.inc").write_text(tx[:tx.index("static int headers_ok")] +
         tx[tx.index("#ifndef FK_SD_HOST_SIM\nstatic int empty_head"):tx.index("static int media_present")])
    src=(PORT/"m5a/native.inc").read_text()
    header=src[src.index("#define M5_U32"):src.index("static int m5_hash")]
    header=once(header,"if (op<9) {","if (op<9) {\n        if (op!=5 && !af_enabled(r)) return 0;")
    header=once(header,"if ((uint32_t)x[29]==2 && x[4]==12) x[9]=2;",
                "if ((uint32_t)x[29]==2) x[9]=bh02d_extent(6,(unsigned)x[4],(unsigned)x[9]);")
    header=once(header,"int m5_dispatch(","static int m5_dispatch(")
    header=once(header,"!m4_live(&r->fk) || m->accepted!=word(r->in.alias+0x6ac)",
                "!af_media(r)")
    header+=src[src.index("static void m5_sync"):src.index("// Overlay only")]
    header=once(header,"    if (!r || (uintptr_t)r>M5_MAX_R", "    if (!r || r!=af_owner")
    header=once(header,"unsigned i=(n-0xa02fbaae0)/0x48;","unsigned i=(unsigned)((n-0xa02fbaae0)/0x48);")
    header=once(header,"d->tx_args=m5_tx_begin","d->tx_args=(unsigned)m5_tx_begin")
    header=once(header,",0,d->tx_sent);",",0,d->tx_sent!=0);")
    (out/"native.inc").write_text(header)
    phases=src[src.index("static int m5_drain"):src.index("static unsigned m5_us")]
    phases+=src[src.index("static int m5_step"):src.index("    case M5_PUBLISH:")]
    phases=once(phases,"!m4_writer(c) || ","")
    phases=once(phases,"m5_sent(),d->tx_sent);","m5_sent(),d->tx_sent!=0);")
    phases=once(phases,"(!m4_readable(c) || !media_present(c,&fk_api))","!af_media(r)")
    phases=phases.replace("fk_api.delay(1)","fx_port_task_delay_ticks(1)")
    phases=once(phases,"        __atomic_fetch_or(&c->ipu.gate_word,CLOSED,__ATOMIC_ACQ_REL);",
                "        if (!af_close_word(&c->ipu.gate_word)) return 0;")
    (out/"phases.inc").write_text(phases+"    }\n    return 0;\n}\n")
    state=(PORT/"m5a/state.h").read_text()
    state=once(state,"    do {\n        uint64_t n=g&M5_GEN;","    unsigned budget=8;\n    do {\n"
               "        if (!budget--) { M5_STORE(m->diag.conflict,1); return 0; }\n        uint64_t n=g&M5_GEN;")
    (out/"state.h").write_text(state)
    cycle=(PORT/"m5a/cycle.h").read_text()
    (out/"cycle.h").write_text(cycle[:cycle.index("static inline int m5_cycle")])
    proj=(PORT/"m5a/projection.c").read_text()
    (out/"project.inc").write_text(proj[:proj.index("#ifndef M5_PROJECTION_TEST")])
    for name in ("z5_icon_host.c","z5_icon_override.c"):
        icon=(PORT/name).read_text()
        if name=="z5_icon_host.c":
            icon=icon.replace("atomic_compare_exchange_strong(","z5_compare32(")
        else:
            icon=once(icon,"for (;;) {","for (unsigned i=0;i<8;i++) {")
            icon=once(icon,"atomic_compare_exchange_strong(","z5_compare64(")
            icon=once(icon,"return next >> 1;\n    }","return next >> 1;\n    }\n    return 0;")
        (out/name).write_text('#include "z5_atomic.h"\n'+icon)
        sources.append(out/name)

