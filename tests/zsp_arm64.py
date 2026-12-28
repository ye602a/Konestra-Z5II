# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""ARM64 KSP1 parser and KAC1 writer against the two frozen resident images."""
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import tempfile
from m1_arm64 import Uc, UC_ARCH_ARM64, UC_MODE_ARM, X0, PC, SP, LR, require
import build
import m4_build
import m5a_build
import zsp_sd
import zsp_pack_tool as z

ENTRY, RECORD, INPUT, STAGE, RETURN = 0x10000000, 0x10010000, 0x10100000, 0x10300000, 0x10500000
WRAPPER = r"""
#include "zsp_catalog.h"
static bool read_at(void *ctx,uint8_t *dst,unsigned bytes) {
    const uint8_t **p=ctx;
    if (bytes>4096) return false;
    for (unsigned i=0;i<bytes;i++) dst[i]=*(*p)++;
    return true;
}
__attribute__((section(".text.start")))
unsigned check(unsigned size) {
    const uint8_t *p=(const uint8_t *)0x10100000;
    struct zsp_reader r={&p,size,read_at};
    struct zsp_base ref={(void *)0x425f00b0,(void *)0x41f7e3ac};
    struct zsp_work w;
    w.bank=0;
    w.data.stage=(void *)0x10300000;
    w.data.rank=RANKED ? w.data.stage+1540608+4:0;
    w.data.png=RANKED ? (void *)0x10011000:0;
    enum zsp_result code=zsp_read(&w,&ref,&r,false);
    if (code) return code;
    struct zsp_choice c;
    c.slot=8;
    for (unsigned i=0;i<32;i++) c.key[i]=w.candidate.item.key[i];
    zsp_encode((void *)0x10010000,&c);
    return 0;
}
"""


def run(m5, eg, lite, full):
    profile="m5a-furrykon" if m5 else "m4-furrykon"
    fragment=(build.OUT/profile/"qemu/loader.fragment").read_bytes()
    with tempfile.TemporaryDirectory() as tmp:
        root=Path(tmp)
        lab,out=root/"loader",root/"port"
        lab.mkdir()
        out.mkdir()
        if m5:
            m5a_build.link(lab,f"m5-{m5a_build.identity():08x}")
        else:
            m4_build.link(lab,"m1-9076f597")
        zsp_sd.prepare(out,fragment,eg,[],m5,build.verify.profile())
        (out/"wrapper.c").write_text(WRAPPER)
        (out/"link.ld").write_text("SECTIONS { . = 0x10000000; .text : { *(.text.start) *(.text*) }"
                                   " .rodata : { *(.rodata*) } /DISCARD/ : { *(.eh_frame*) *(.comment*) } }")
        src=build.PORT/"zsp"
        subprocess.run(["clang","--target=aarch64-none-elf","-Oz","-flto=full","-nostdlib","-ffreestanding",
                        "-mgeneral-regs-only","-mstrict-align","-fno-builtin","-fuse-ld=lld",
                        "-DZSP_PORT=1",f"-DRANKED={int(m5)}","-I",out,"-I",src,
                        "-Wl,-T,link.ld,-e,check,--oformat=binary","wrapper.c",src/"zsp_catalog.c","-o","arm.bin"],
                       cwd=out,check=True)
        code=(out/"arm.bin").read_bytes()
    u=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
    u.mem_map(ENTRY,RETURN-ENTRY+4096)
    u.mem_map(0x40160000,(len(eg)+4095)&~4095)
    u.mem_write(0x40160000,eg)
    u.mem_write(0x401d0000,fragment[0x7000:])
    u.mem_write(ENTRY,code)
    for blob,expected in ((lite,0),(full,0 if m5 else 18),(lite[:-1]+bytes([lite[-1]^1]),5)):
        guard=STAGE+(1588736 if m5 else 1540608)
        u.mem_write(guard,bytes([165])*64)
        u.mem_write(INPUT,blob)
        u.reg_write(SP,RETURN-16)
        u.reg_write(LR,RETURN)
        u.reg_write(X0,len(blob))
        u.emu_start(ENTRY,RETURN,timeout=15000000)
        require(u.reg_read(PC)==RETURN and u.reg_read(X0)==expected,(profile,expected,u.reg_read(X0)))
        require(u.mem_read(guard,64)==bytes([165])*64,"stage overflow")
        if not expected:
            require(u.mem_read(RECORD,48)==z.marker(8,sha256(blob[:64]).digest()),"KAC1")
            require(u.mem_read(STAGE,z.MODEL)==blob[-z.MODEL:],"model")
    print("PASS",profile,"ARM64 KSP1, KAC1, CRC, capability and single-stage canary")


if __name__=="__main__":
    data=build.verify.read_eg(Path(os.environ["Z5II_P0"]))
    model=Path(os.environ["M5A_PACKAGE"]).read_bytes()[64:]
    rank=Path(os.environ["M5A_RANK"]).read_bytes()
    require(build.sha(model)==m5a_build.BODY and build.sha(rank)==m5a_build.RANK,"private vectors")
    common=[(1,b"test.arm"),(2,b"Arm"),(3,"测试".encode())]
    base=z.assemble([*common,(11,model)],0)
    richer=z.assemble([*common,(4,z.af_bytes(dict(bh02d_enable=True),True)),(5,rank),
                       (6,bytes([1,32])+bytes(199)),(11,model)],5)
    for ranked in (False,True):
        run(ranked,data,base,richer)
