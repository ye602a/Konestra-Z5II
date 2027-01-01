#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""CPU-only C1.20 tests. No emulation fallback for an unknown PC or unexpected write."""
from pathlib import Path
import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import zlib

import unicorn as uc
from unicorn import arm64_const as arm

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "host"))
import build_m1_zplugin as plugin
import v060
from wind_test_wav import motor

BASE, SD, CONTROL, SP = 0x40000000, 0x50000000, 0x401ff000, 0x60180000
EXIT, REPORT, GATE, LOG = 0x60001000, 0x60010000, 0x60020000, 0x60030000
APL, MGR, D8, VOICE = 0xa02e68938, 0xa03a58774, 0xa03d200d8, 0xa03a59328
X, LR, PC = arm.UC_ARM64_REG_X0, arm.UC_ARM64_REG_LR, arm.UC_ARM64_REG_PC
PROPS = {0x20e6:0xa03eb4e7c, 0x2018:0xa03eb4b20, 0x2026:0xa03eb4b64,
         0x2100:0xa03eacf60, 0x220a:0xa03eb4ef0, 0x06001bb2:0xa03ea8e70,
         0x02001bba:0xa03ea8e90, 0x06000600:0xa03e9df50, 0x06000f3e:0xa03ea2440,
         0x06001bb1:0xa03ea8e6c, 0x04004200:0xa03ebc9dc, 0x06000607:0xa03e9df6c}


def compile_fixture():
    with tempfile.TemporaryDirectory() as directory:
        elf = Path(directory) / "test.elf"
        flags = ("--target=aarch64-none-elf -mcpu=cortex-a53 -mgeneral-regs-only "
                 "-Os -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin "
                 "-nostdlib -fuse-ld=lld -Wl,-Ttext=0x50000000,-e,trial,--no-undefined")
        subprocess.run(["clang-21", *flags.split(), "tests/wind_apl_fixture.c",
                        "port-z5ii/v060/film_wind.c", "port-z5ii/v060/unlocks_cfg.c",
                        "-o", elf], check=True, cwd=ROOT)
        subprocess.run(["llvm-objcopy", "-O", "binary", elf, elf.with_suffix(".raw")], check=True)
        lines = subprocess.check_output(["llvm-nm","--defined-only",elf], text=True)
        symbols = {name:int(addr,16) for addr,_,name in map(str.split,lines.splitlines())}
        return elf.with_suffix(".raw").read_bytes(), symbols


class Replay:
    def __init__(self, rom, patched, fixture, syms):
        self.u = u = uc.Uc(uc.UC_ARCH_ARM64, uc.UC_MODE_ARM)
        self.syms = syms
        for base,size in [(BASE,len(rom)),(0xa02800000,0x2800000),
                          (SD,0x100000),(0x60000000,0x200000)]:
            u.mem_map(base,size)
        u.mem_write(BASE,rom)
        u.mem_write(0x40160000,patched)
        u.mem_protect(BASE,len(rom),uc.UC_PROT_READ|uc.UC_PROT_EXEC)
        u.mem_write(SD,fixture)
        u.mem_write(0xa02808000,rom[0x498b000:0x4d51000])
        u.hook_add(uc.UC_HOOK_CODE,self.trace)
        u.hook_add(uc.UC_HOOK_MEM_WRITE,self.watch)
        self.protected = [(a,a+4) for a in (D8,PROPS[0x220a],PROPS[0x02001bba],0xa02aef1f0)]
        self.protected += [(0xa03a587b0,0xa03a58850)]
        self.put(CONTROL+28,3)
        self.put(CONTROL+4,42)
        self.put(CONTROL+0x7a0,GATE,8)
        self.put(GATE,0x56303630)
        self.put(GATE+4,1)
        self.put(GATE+0x68,LOG,8)
        self.put(APL,1)
        self.now = 1
        self.sent = []
        self.heap = 0x60040000
        self.clean = []
        self.stubs = {}

    def watch(self,u,access,address,size,value,_):
        if not (not any(lo<address+size and address<hi for lo,hi in self.protected)):
            raise AssertionError(hex(address))

    def read(self,a,n=4):
        return int.from_bytes(self.u.mem_read(a,n),"little")

    def put(self,a,value,n=4):
        self.u.mem_write(a,value.to_bytes(n,"little"))

    def trace(self,u,pc,size,_):
        if pc==self.end:
            u.emu_stop()
            return
        self.pcs.append(pc)
        if pc==0x40f346c8:
            self.delay=u.reg_read(X+1)
        if pc in self.stubs:
            fn=self.stubs[pc]
            result=fn(*(u.reg_read(X+i) for i in range(4))) if callable(fn) else fn
            u.reg_write(X,result or 0)
            u.reg_write(PC,u.reg_read(LR))
        elif 0x401f4800<=pc<0x401f8000 or SD<=pc<SD+0x100000:
            ins=self.read(pc)
            op=ins & ~31
            if op in (0xd5087800,0xd5387400,0xd53be020,0xd50b7a20):
                if op==0xd5387400:
                    u.reg_write(X+(ins&31),0xa00000000)  # mapped, successful translation
                if op==0xd53be020:
                    u.reg_write(X+(ins&31),self.now*24)
                if op==0xd50b7a20:
                    self.clean.append(u.reg_read(X+(ins&31)))
                u.reg_write(PC,pc+4)

    def run(self,entry,*args,end=EXIT,regs=None,lr=EXIT):
        if isinstance(entry,str):
            entry=self.syms[entry]
        self.end=end
        self.pcs=[]
        u=self.u
        for i in range(29):
            u.reg_write(X+i,0)
        u.reg_write(arm.UC_ARM64_REG_SP,SP)
        u.reg_write(LR,lr)
        for i,val in enumerate(args):
            u.reg_write(X+i,val)
        for i,val in (regs or {}).items():
            u.reg_write(X+i,val)
        try:
            u.emu_start(entry,end,count=6000000)
        except uc.UcError as exc:
            raise RuntimeError((hex(entry),hex(u.reg_read(PC)),list(map(hex,self.pcs[-6:])))) from exc
        if not (u.reg_read(PC)==end):
            raise AssertionError((hex(entry),hex(u.reg_read(PC)),hex(end)))
        return u.reg_read(X)

    def properties(self):
        if not (self.read(0xa02aef1f0)==2):
            raise AssertionError('self.read(0xa02aef1f0)==2')
        for prop,addr in PROPS.items():
            old=self.read(addr)
            self.put(addr,0x34712259)
            if not (self.run(0x40fe72ac,prop)==0x34712259):
                raise AssertionError(hex(prop))
            self.put(addr,old)
        for mode in range(3):
            for sub in range(8):
                if not (self.run(0x40ea5aa0,mode,sub)==int(mode==1 and 3<=sub<=6)):
                    raise AssertionError('self.run(0x40ea5aa0,mode,sub)==int(mode==1 and 3<=sub<=6)')
        for value in (0,1,2):
            self.put(PROPS[0x06001bb2],value)
            if not (self.run(0x40836824)==int(value==1)):
                raise AssertionError('self.run(0x40836824)==int(value==1)')
            self.put(0xa0351e8e4,value,1)
            if not (self.run(0x4064b218)==value):
                raise AssertionError('self.run(0x4064b218)==value')
        print("PASS 12 P0 getters, HSFC 3x8, rear seed 2, 1bb2==1 predicate, raw video byte")

    def hooks(self):
        # Compare every GPR, NZCV combination, SP and the displaced stores.
        u=self.u
        for offset,(name,pc,ins) in enumerate(v060.WIND_SITES,1):
            for enabled in (False,True):
                self.put(GATE+0x68,LOG if enabled else 0,8)
                for flags in range(16):
                    self.now+=1
                    nzcv=flags<<28
                    lr=0x40f2f130 if name=="result" else EXIT
                    regs={i:0x1234567800000000+i for i in range(29)}
                    regs.update({8:REPORT,11:REPORT+8,20:REPORT+16})
                    self.put(REPORT,0,8)
                    self.put(REPORT+8,0,8)
                    self.put(REPORT+16,0xdeadbeef)
                    self.put(LOG+offset*8,0,8)
                    u.reg_write(arm.UC_ARM64_REG_NZCV,nzcv)
                    u.reg_write(arm.UC_ARM64_REG_FP,SP+320)
                    self.run(pc,end=pc+4,regs=regs,lr=lr)
                    if ins==0xd289e608:
                        regs[8]=(ins>>5)&65535
                    elif ins==0xb9400288:
                        regs[8]=0xdeadbeef
                    elif ins==0xf9000168:
                        if not (self.read(REPORT+8,8)==regs[8]):
                            raise AssertionError('self.read(REPORT+8,8)==regs[8]')
                    else:
                        if not (ins==0xb9000109 and self.read(REPORT)==9):
                            raise AssertionError('ins==0xb9000109 and self.read(REPORT)==9')
                    if not (self.read(LOG+offset*8,8)==(self.now if enabled else 0)):
                        raise AssertionError(name)
                    if not (all(u.reg_read(X+i)==val for i,val in regs.items())):
                        raise AssertionError('all(u.reg_read(X+i)==val for i,val in regs.items())')
                    if not (u.reg_read(arm.UC_ARM64_REG_NZCV)==nzcv):
                        raise AssertionError('u.reg_read(arm.UC_ARM64_REG_NZCV)==nzcv')
                    if not (u.reg_read(arm.UC_ARM64_REG_SP)==SP and u.reg_read(LR)==lr):
                        raise AssertionError('u.reg_read(arm.UC_ARM64_REG_SP)==SP and u.reg_read(LR)==lr')
                    if not (u.reg_read(arm.UC_ARM64_REG_FP)==SP+320):
                        raise AssertionError('u.reg_read(arm.UC_ARM64_REG_FP)==SP+320')
        self.put(LOG+56,0,8)
        self.run(0x40f344c0,end=0x40f344c4,regs={8:REPORT})
        if not (not self.read(LOG+56,8)):
            raise AssertionError('not self.read(LOG+56,8)')
        self.u.mem_write(LOG,bytes(128))
        print("PASS U243 7 x 16 NZCV x armed/disarmed, all GPR, SP, stores, non-op9 LR")

    def shutter(self):
        def stamp(addr,*_):
            self.put(addr,self.now,8)
        def counter(_,addr,*args):
            self.put(addr,456)
        self.stubs={0x40c7cbdc:stamp,0x40caa720:counter,
                    0x40ca9fdc:0,0x40caa5b8:0,0x40f37de0:0,0x40f28b40:0,
                    0x40d30f10:1,0x40c002a0:1,0x40f3afc4:1,0x40f2c380:0,0x40f3e2cc:0}
        if not (self.run(0x40f3e3e8,0x55)==1500 and 0x40f3e410 in self.pcs):
            raise AssertionError('self.run(0x40f3e3e8,0x55)==1500 and 0x40f3e410 in self.pcs')
        print("PASS P0 parameter 0x55 dispatches to 0x40f3e410 -> 1500")
        self.put(0xa03d14f30,7)
        self.put(0xa03d14fdc,1,1)
        self.put(0xa03d14fd8,3)
        self.put(0xa03d148b4,19)
        self.put(0xa03d14f10,0x40f28150,8)
        self.put(0xa03d14f08,0x40f27fe0,8)
        for addr in [0xa03d14800,0xa03d147f8]:
            self.put(addr,EXIT+8,8)
        self.stubs[EXIT+8]=0
        for addr in [0xa03d15538,0xa03d14f58,0xa0351e8e4,0xa0408f4d0,0xa03d1b184,
                     PROPS[0x2100],PROPS[0x2026],PROPS[0x06001bb2],PROPS[0x2018],D8,MGR,VOICE]:
            self.put(addr,0)
        for delta,edge,prior,local in ([(d,True,0,0) for d in (1000,250000,1000000,2000000)]
                                       +[(250000,False,0,0),(1000,True,4,0),(1000,True,0,8)]):
            for addr,n in [(LOG,128),(0xa03d15554,96),(0xa03d15148,80),
                           (0xa02932438,96),(0xa029323d0,96)]:
                self.u.mem_write(addr,bytes(n))
            self.put(SP+8,0,8)
            self.stubs[0x40f36aa4]=0
            self.now=9000
            self.put(REPORT,1<<30)
            self.run(0x40d2ab8c,REPORT,end=0x40d2a5d8)
            self.now=10000
            self.run(0x40f3743c)
            self.now+=delta
            self.run(0x40f37514)
            if edge:
                self.run(0x40f3433c,end=0x40f34354,regs={19:0xa02932438})
                self.run(0x40f3446c,end=0x40f34498)
                self.now+=3000
                self.run(0x40f377c0,0,6)
                elapsed={1000:25,250000:1499,1000000:1500,2000000:1700}[delta]
                self.now+=elapsed
                self.run(0x40f2f0e4,end=0x40f2f124,regs={19:0x1000,20:0x4190281})
                if not (self.read(0xa02932410,8)==0x40f375fc):
                    raise AssertionError('self.read(0xa02932410,8)==0x40f375fc')
                if not (self.delay==max(1500-elapsed,0) and 0x40f3e410 in self.pcs):
                    raise AssertionError('self.delay==max(1500-elapsed,0) and 0x40f3e410 in self.pcs')
                if not ((0x40f37cc8 in self.pcs)==(elapsed>1500)):
                    raise AssertionError('(0x40f37cc8 in self.pcs)==(elapsed>1500)')
                self.now+=self.delay
            else:
                self.now+=4000
            self.run(0x40f375fc)
            self.put(SP+8,prior)
            self.stubs[0x40f36aa4]=local
            self.now+=10
            self.run(0x40f2f124,end=0x40f2f624,regs={19:0x2000,20:0x4190281})
            errors=prior|local|(0 if edge else 0x80000)
            marks=struct.unpack("<8Q",self.u.mem_read(LOG,64))
            if not (self.read(LOG+68)==errors and self.read(0xa03d15188,8)==(456 if edge else 0)):
                raise AssertionError('self.read(LOG+68)==errors and self.read(0xa03d15188,8)==(456 if edge else 0)')
            if not (marks[:3]==(9000,10000,10000+delta) and marks[7]==self.now):
                raise AssertionError(marks)
            if not (marks[3:5]==((13000+delta,)*2 if edge else (0,0))):
                raise AssertionError(marks)
            if not (self.run("classify",LOG)==(7 if errors else 10)):
                raise AssertionError((marks,errors,self.u.mem_read(LOG+64,64).hex()))
            print("U243 synthetic us",delta,"edges",edge,"error",hex(errors),"marks",marks)
        self.put(SP+0x58,0)
        for addr,offset,value,expected in (
            (MGR,96,1,9),(VOICE,100,2,9),(D8,104,1,9),(APL,108,0,9),(APL,108,3,9),
            (PROPS[0x2026],84,3,8),(PROPS[0x2100],88,1,8),(PROPS[0x06001bb2],92,1,8),
            (0xa0351e8e4,112,1,8),(0xa03d1b184,116,11,8),(PROPS[0x2018],120,4,8),
            (0xa0408f4d0,124,1,8),(PROPS[0x20e6],80,2,10)):
            old=self.read(addr)
            self.put(addr,value)
            self.run(0x40f344c0,end=0x40f344c4,regs={8:0xa03d15148},lr=0x40f2f130)
            if not (self.read(LOG+offset)==value and self.run("classify",LOG)==expected):
                raise AssertionError(hex(addr))
            self.put(addr,old)
        print("PASS op9 raw property/manager/voice/D8/APL captures and conservative veto")
        print("PASS 0x55 elapsed 25/1499/1500/1700 us -> requested 1475/1/0/0 us")
        # Dynamic decision in 40f320e8 -> 40f31860/8c/14.
        for mode,op,enabled in ((0,3,1),(1,2,1),(2,5,0)):
            self.put(REPORT,REPORT+0x80,8)
            self.put(REPORT+0x80,REPORT+0x100,8)
            self.put(REPORT+0x138,mode)
            self.run(0x40f3141c,REPORT,end=0x40f314dc)
            if not (self.read(0xa03d14f58)==mode):
                raise AssertionError('self.read(0xa03d14f58)==mode')
            for addr,val in ((0xa03d14f34,1),(0xa03d14f74,0),
                             (0xa03d14f5c,0),(0xa03d1553c,0),(0xa03d1555c,0),(0xa03d15548,0)):
                self.put(addr,val)
            self.run(0x40f31830,end=0x40f31958,regs={28:0xa03d14f58})
            if not (self.read(0xa03d14fd8)==op and self.read(0xa03d14fdc,1)==enabled):
                raise AssertionError('self.read(0xa03d14fd8)==op and self.read(0xa03d14fdc,1)==enabled')
        print("PASS U243 selector 0/1/2 -> 3 enabled / 2 enabled / 5 disabled")
        for offset in (8,12):
            self.put(GATE+offset,1)
            self.put(LOG+48,0,8)
            self.run(0x40f336e4,end=0x40f336e8,regs={8:99,11:REPORT})
            if not (self.read(REPORT,8)==99 and not self.read(LOG+48,8)):
                raise AssertionError('self.read(REPORT,8)==99 and not self.read(LOG+48,8)')
            self.put(GATE+offset,0)
        print("PASS op9 prior/local/absent-B filter, safe/standby fallback")

    def priority(self):
        # Stock gating is not mutual exclusion. Observe both branch targets.
        for apl in range(7):
            self.put(APL,apl)
            end=0x40e31114 if apl in (0,4,5) else 0x40e311ac
            self.run(0x40e31184,end=end)
            if not (0x40c83b68 in self.pcs and self.read(SP+0x2c)==apl):
                raise AssertionError('0x40c83b68 in self.pcs and self.read(SP+0x2c)==apl')
        self.put(APL,1)
        # Seed an already pending stock request. Result 2004 alone is
        # ignored, even with failure at +4. Never synthesize a stock 2005.
        self.put(D8,1)
        self.put(REPORT,1)
        self.put(REPORT+4,1)
        self.run(0x40f6ffa0,0x04102004,REPORT)
        if not (self.read(D8)==1 and 0x40f6ffb8 in self.pcs and 0x40f6ffbc not in self.pcs):
            raise AssertionError('self.read(D8)==1 and 0x40f6ffb8 in self.pcs and 0x40f6ffbc not in self.pcs')
        self.put(D8,0)
        print("PASS stock 0x31 allows APL 2/3, pending D8 survives rejection 2004")

    def queue_probe(self):
        # A concrete new boundary below 40c80be4: IRQ/context checks reject
        # an otherwise valid request. A held kernel lock reaches WFE.
        msg=0x60050000
        self.u.reg_write(arm.UC_ARM64_REG_TPIDR_EL1,0x60001000)
        self.u.reg_write(arm.UC_ARM64_REG_PSTATE,5)
        self.put(0xa02e687b8,1)
        self.put(0xa02bc34c8,1)
        self.put(0xa04c46d58,0x60060000,8)
        self.put(0x60060010,0x60061000,8)
        self.put(0xa04e04e10,1)
        self.stubs={0x401834a8:0}
        self.run(0x40c80be4,msg,end=0x4017cd80)
        if not (0x4017cd6c in self.pcs and self.read(0x4017cd80)==0xd503205f):
            raise AssertionError('0x4017cd6c in self.pcs and self.read(0x4017cd80)==0xd503205f')
        self.put(EXIT+0x50,1)
        if not (self.run(0x40c80be4,msg)==1 and 0x4017cd30 in self.pcs):
            raise AssertionError('self.run(0x40c80be4,msg)==1 and 0x4017cd30 in self.pcs')
        self.put(EXIT+0x50,0)
        print("PASS counterexamples: held lock reaches WFE, rejected queue context returns 1")

    def audio(self):
        def alloc(*args):
            self.heap+=256
            return self.heap
        def post(handle,ptr,*args):
            self.sent.append(ptr)
        self.stubs={0x4017cc84:post,0x401834a8:0,0x40d30f4c:0,0x40d3168c:alloc,
                    0x40d316cc:0,0x40c8402c:0,0x40c8409c:0,0x4124e640:0,0x40c80fec:0,
                    0x40c81224:0,0x40c810b4:0,0x40c8112c:0,0x40d31078:1}
        slot=self.syms["test_slot"]
        wav=motor(250,1)
        self.u.mem_write(slot,wav)
        self.put(0xa02e68904,0,1)
        if not (self.run("trial",len(wav),zlib.crc32(wav),2000000)==0):
            raise AssertionError('self.run("trial",len(wav),zlib.crc32(wav),2000000)==0')
        if not (self.clean==list(range(slot,slot+48000,64))):
            raise AssertionError('self.clean==list(range(slot,slot+48000,64))')
        order=[]
        def deliver(code):
            if not (len(self.sent)==1):
                raise AssertionError('len(self.sent)==1')
            m=self.sent.pop()
            if not (self.read(m+32)==0x42030000+code):
                raise AssertionError(hex(self.read(m+32)))
            order.append(hex(code))
            self.run(0x40c82118,m)
            if not (self.read(D8)==0 and self.read(MGR)==0):
                raise AssertionError('self.read(D8)==0 and self.read(MGR)==0')
        for code,state in [(0x103,2),(0x109,2),(0x105,3)]:
            self.run("pump",2001000+len(order)*10)
            if not (0x40c80be4 in self.pcs and 0x40d31078 not in self.pcs):
                raise AssertionError('0x40c80be4 in self.pcs and 0x40d31078 not in self.pcs')
            deliver(code)
            if not (self.read(APL)==state):
                raise AssertionError('self.read(APL)==state')
        if not (self.read(0xa02e689c8+24,8)==slot and self.read(0xa02e689c8+12)==12000):
            raise AssertionError('self.read(0xa02e689c8+24,8)==slot and self.read(0xa02e689c8+12)==12000')
        if not (self.run("pump",2001100)==4 and not self.sent):
            raise AssertionError('self.run("pump",2001100)==4 and not self.sent')
        self.run(0x40c84624,0,slot,48000)
        deliver(0x110)
        if not (self.run("pump",2251000)==5):
            raise AssertionError('self.run("pump",2251000)==5')
        deliver(0x107)
        if not (len(self.sent)==2 and self.read(APL)==1):
            raise AssertionError('len(self.sent)==2 and self.read(APL)==1')
        self.sent.clear()  # two lower device requests consumed by modeled waits
        if not (self.run("pump",2251010)==5 and not self.sent):
            raise AssertionError('self.run("pump",2251010)==5 and not self.sent')
        self.stubs[0x40d3168c]=0
        self.run(0x40c846f0)
        if not (not self.sent and not self.run("retire",31)):
            raise AssertionError('not self.sent and not self.run("retire",31)')
        self.stubs[0x40d3168c]=alloc
        self.run(0x40c846f0)
        deliver(0x114)
        if not (not self.run("retire",30) and self.run("retire",31)):
            raise AssertionError('not self.run("retire",30) and self.run("retire",31)')
        if not (self.run("stamp",0)==2001000 and self.run("stamp",1)==2251010):
            raise AssertionError('self.run("stamp",0)==2001000 and self.run("stamp",1)==2251010')
        print("PASS",order,"one private generation, no protected writes, modeled device waits and drain")
        # In a separate negative control, a rejected STOP replaces even
        # the delayed callback of a previous client. No slots or D8 touched.
        rogue,cb=0x60070000,EXIT+16
        calls=[]
        self.stubs[cb]=lambda event,cookie,*_:calls.append((event,cookie))
        for off,value in ((24,cb),(32,0x42030107),(40,rogue+64),(48,17)):
            self.put(rogue+off,value,8)
        self.run(0x40c82118,rogue)
        if not (self.read(rogue+64,1)==0 and self.read(0xa02e68908,8)==cb):
            raise AssertionError('self.read(rogue+64,1)==0 and self.read(0xa02e68908,8)==cb')
        self.run(0x40c846f0)
        deliver(0x114)
        if not (calls==[(0x42030107,17)]*2):
            raise AssertionError('calls==[(0x42030107,17)]*2')
        print("PASS counterexample: rejected foreign STOP steals delayed callback")
        # Model a delayed 110 from A. B can submit 109 while APL is playing.
        # Original descriptor bytes are not restored by stack unwinding.
        self.put(APL,3)
        self.run(0x40c84624,0,slot,48000)
        b_slot=0x60080000
        calls.clear()
        self.stubs[cb]=lambda *args:calls.append(args)
        for off,value in ((24,0),(32,0x42030109),(64,1|(96000<<32)),(88,b_slot),(96,cb)):
            self.put(rogue+off,value,8)
        self.run(0x40c82118,rogue)
        if not (self.read(APL)==3 and self.read(0xa02e689c8+24,8)==b_slot):
            raise AssertionError('self.read(APL)==3 and self.read(0xa02e689c8+24,8)==b_slot')
        deliver(0x110)
        if not (calls==[(slot,48000,0,0)]):
            raise AssertionError(calls)
        print("PASS counterexample: 109 while playing reroutes old slot 110 to new consumer")


def check_and_revert(rom, path, eg, profile):
    data=(ROOT/"build"/profile/(profile+".zplugin")).read_bytes()
    patched,info=plugin.replay_saplugin_v6(data,eg)
    if not (info["touched_phys_nor_units"]==v060.UNITS[profile]):
        raise AssertionError('info["touched_phys_nor_units"]==v060.UNITS[profile]')
    if not (plugin.m5a_history(data)["saphist2"]<=190464):
        raise AssertionError('plugin.m5a_history(data)["saphist2"]<=190464')
    restored=bytearray(patched)
    for i in reversed(range(info["record_count"])):
        _,n,pos,_,old,new=plugin.ZPLUGIN_RECORD.unpack_from(data,256+i*32)
        if not (zlib.crc32(restored[pos:pos+n])==new and zlib.crc32(eg[pos:pos+n])==old):
            raise AssertionError('zlib.crc32(restored[pos:pos+n])==new and zlib.crc32(eg[pos:pos+n])==old')
        restored[pos:pos+n]=eg[pos:pos+n]
    offset=plugin.EG_OFFSET
    if not (rom[:offset]+restored+rom[offset+len(eg):]==path.read_bytes()):
        raise AssertionError('rom[:offset]+restored+rom[offset+len(eg):]==path.read_bytes()')
    print("PASS full 128 MiB reverse replay",profile)
    return patched


def main():
    path=Path(os.environ["Z5II_P0"])
    rom=path.read_bytes()
    if not (hashlib.sha256(rom).hexdigest()=="e595b7ddc198a0025c419c3f9a670d154f41891bfcfb8cedc5d25c2e43aa11f8"):
        raise AssertionError('hashlib.sha256(rom).hexdigest()=="e595b7ddc198a0025c419c3f9a670d154f41891bfcfb8cedc5d25c2e43aa11f8"')
    eg=plugin.load_stock_eg(path)
    fixture,syms=compile_fixture()
    for profile in (v060.DEV,v060.RELEASE):
        r=Replay(rom,check_and_revert(rom,path,eg,profile),fixture,syms)
        r.properties()
        r.hooks()
        r.shutter()
        r.priority()
        r.queue_probe()
        if profile==v060.DEV:
            r.audio()
        del r


if __name__=="__main__":
    main()
