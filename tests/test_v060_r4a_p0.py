# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""C120 instruction tests. Run with Z5II_P0, Unicorn and AArch64 GNU tools.
Only the RTOS, peripherals, model transaction and final raster are modeled.
"""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UcError
from unicorn.arm64_const import (UC_ARM64_REG_X0 as X, UC_ARM64_REG_X30 as LR,
                                 UC_ARM64_REG_SP as SP, UC_ARM64_REG_PC as PC,
                                 UC_ARM64_REG_X29 as FP)

BASE, SD, RAM, STOP = 0x40000000, 0x50000000, 0xA162D4000, 0x40160000
PRODUCER, ENTRY = 0xA03D34711, 0xA028361E0


class R4AP0(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.rom = Path(os.environ["Z5II_P0"]).read_bytes()
        if hashlib.sha256(cls.rom).hexdigest() != "e595b7ddc198a0025c419c3f9a670d154f41891bfcfb8cedc5d25c2e43aa11f8":
            raise ValueError("C120 P0 mismatch")
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)/"r4a"
            elf = base.with_suffix(".elf")
            flags = ("-std=c11 -Wall -Wextra -Werror -O2 -ffreestanding -fno-builtin "
                     "-mno-outline-atomics -fno-stack-protector -ffunction-sections -fdata-sections "
                     "-nostdlib -static -no-pie -Wl,--build-id=none,--gc-sections,-Ttext=0x50000000,"
                     "-e,wake_trial,-u,wolf_trial,-u,clear_trial -DR4A_P0")
            subprocess.run(["aarch64-linux-gnu-gcc", *flags.split(), Path(__file__).with_name("test_v060_wake.c"),
                            "-o", elf], check=True)
            subprocess.run(["aarch64-linux-gnu-objcopy", "-O", "binary", elf, base], check=True)
            cls.sd = base.read_bytes()
            symbols = subprocess.check_output(["aarch64-linux-gnu-nm", elf], text=True)
            cls.syms = {name:int(addr, 16) for addr, _, name in map(str.split, symbols.splitlines())}

    def setUp(self):
        u = self.u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        for start, n in [(0x40200000,0x230000),(0x40d30000,0x40000),(0x40fe6000,0x2000),
                         (0x4124e000,0x2000),(0x41f1c000,0x2000),(0x429bb000,0x4000)]:
            u.mem_map(start,n)
            u.mem_write(start,self.rom[start-BASE:start-BASE+n])
        for addr, size in [(SD,0x40000),(RAM,0x20000),(STOP,4096),(0x401ff000,4096),(0xA02FB9000,4096),
                           (0xA02E48000,0x3000),(0xA02834000,0x3000),(0xA0341A000,4096),
                           (0xA03435000,0x2000),(0xA035B1000,4096),(PRODUCER & ~4095,4096)]:
            u.mem_map(addr,size)
        u.mem_write(SD,self.sd)
        self.calls = {}
        self.visits = []
        u.hook_add(UC_HOOK_CODE,self.trace)

    def trace(self, u, pc, size, user):
        self.visits.append(pc)
        if pc in self.calls:
            result = self.calls[pc](*(u.reg_read(X+i) for i in range(4)))
            if result is not None:
                u.reg_write(X,result)
            u.reg_write(PC,u.reg_read(LR))
        elif pc==0x402eefdc:  # hand off the actual IPC descriptor to GRAPHIC
            self.assertIn(self.read(u.reg_read(X)+0x20,"I"),(0x42010017,0x4201001b))
            u.reg_write(PC,0x402ee700)

    def read(self, addr, fmt):
        return struct.unpack("<"+fmt,self.u.mem_read(addr,struct.calcsize("<"+fmt)))[0]

    def put(self, addr, fmt, *args):
        self.u.mem_write(addr,struct.pack("<"+fmt,*args))

    def run_at(self, pc, *args, end=STOP):
        u = self.u
        u.reg_write(SP,RAM+0x1f000)
        for i,v in enumerate(args):
            u.reg_write(X+i,v)
        u.reg_write(LR,STOP)
        try:
            u.emu_start(pc,end,count=50000)
        except UcError as e:
            self.fail(f"{e} at {u.reg_read(PC):#x}")
        self.assertEqual(u.reg_read(PC),end)
        return u.reg_read(X)

    def test_clear_ipc(self):
        self.put(0xA02FB9D38,"h",207)
        self.put(0xA02FB9D70,"Q",RAM)
        self.put(0xA02FB9D80,"B",7)
        self.put(RAM+3*24+8,"BxHH",7,720,480)
        self.put(0xA02E4A110,"QI",RAM+4096,1)
        self.put(0xA02E493A0,"I",720)
        self.put(0xA02E4934C,"I",480)
        before = struct.pack("<4f",0.2,0.3,0.4,1)
        colors, rects = [], []

        def set_color(key,count,ptr,_):
            self.assertEqual((key,count),(0x1121,4))
            colors.append(bytes(self.u.mem_read(ptr,16)))

        def raster(ptr,*_):
            self.assertEqual(colors[-1],bytes(16))
            rects.append(struct.unpack("<4I",self.u.mem_read(ptr,16)))

        for pc in (0x40d31238,0x40d30f4c,0x40d30f10,0x40d31078,0x40d311e4):
            self.calls[pc] = lambda *_: 0
        self.calls.update({0x40251ae8:lambda key,n,ptr,_: self.u.mem_write(ptr,before),
                           0x40255e3c:lambda *_: 0x4000f101,
                           0x40251908:set_color,0x4021d250:raster})
        self.calls[0x4020d9ec] = lambda *_: 0
        self.calls[0x40d311e4] = lambda *_: 0x12  # mock IPC unlock return
        self.put(RAM+3*24+10,"HH",1024,682)
        self.assertEqual(self.run_at(self.syms["clear_trial"]),0)
        self.put(RAM+3*24+10,"HH",720,480)
        self.put(0xA02FB9D38,"h",0)
        self.assertEqual(self.run_at(self.syms["clear_trial"]),0)
        self.put(0xA02FB9D38,"h",207)
        self.assertNotIn(0x402f190c,self.visits)
        self.assertEqual(self.run_at(self.syms["clear_trial"]),1)
        for pc in (0x402f190c,0x402f0b84,0x402ee8b4,0x402f2714,0x40252e8c,
                   0x402f1230,0x40d31078,0x40d311e4,0x402f1248,0x4020d9ec):
            self.assertIn(pc,self.visits)
        self.assertNotIn(0x402f3af4,self.visits)
        self.assertEqual(colors,[bytes(16),before])
        self.assertEqual(rects,[(0,719,100,379)])
        # Rasterize the intercepted inclusive GPU bounds and clear vector.
        x0,x1,y0,y1 = rects[0]
        rgba = bytes(round(c*255) for c in struct.unpack("<4f",colors[0]))
        surface = bytearray(b"abcd"*(720*480))
        for y in range(y0,y1+1):
            surface[4*(720*y+x0):4*(720*y+x1+1)] = rgba*(x1+1-x0)
        self.assertEqual(surface[3::4].count(0),201600)
        self.assertEqual(surface.count(bytes([255])*4),0)
        self.assertEqual(surface[:720*400],b"abcd"*72000)
        self.assertEqual(surface[-720*400:],b"abcd"*72000)
        self.put(RAM+2048,"8I",23,31,64,40,0,0,0,0)
        self.assertEqual(self.run_at(0x402f190c,RAM+2048),0x12)
        self.assertEqual(rects[-1],(23,86,409,448))  # y = H - (y + h)

    def test_old_clear_bypasses_paint(self):
        self.put(RAM+0x36,"B",1)
        self.put(RAM+0x114,"I",0x1f00)
        self.u.reg_write(X+19,RAM+256)
        self.u.reg_write(X+20,RAM)
        self.u.reg_write(FP,1)
        self.run_at(0x402f4bc8,end=0x402f4c20)
        self.assertEqual(self.u.reg_read(FP),0)

    def test_park_wake_and_retire(self):
        for mode in range(13):
            with self.subTest(mode=mode):
                if mode==12:  # ordinary event 11 / event 12 without producer loss
                    self.put(PRODUCER,"B",0)
                else:
                    self.run_at(0x40d6b4cc)
                    self.assertEqual(self.read(PRODUCER,"B"),1)
                # Harness injects the two wake inputs or terminal state.
                self.assertEqual(self.run_at(self.syms["wake_trial"],mode),0)
                active = mode in (0,5,6,10,12)
                self.assertEqual(self.read(0x401ff680,"Q"),self.syms["text"] if active else 0)

    def test_warm_abort_is_not_producer_restart(self):
        # State 1, warm-abort latch set, no optional service flags. This
        # branch alone cannot authorize publication while producer is 1.
        self.run_at(0x40d6b4cc)
        self.put(0xA035B1454+0x14,"IB",1,1)
        self.put(0xA035B1454+0x20,"I",1)
        self.assertEqual(self.run_at(0x40d64a3c),1)
        self.assertEqual(self.read(0xA035B1454+0x20,"I"),0)
        self.assertEqual(self.read(PRODUCER,"B"),1)

    def test_subject_widget(self):
        self.assertEqual(self.read(0x429bdad8+3*8,"Q"),0x40426634)
        self.assertEqual(self.read(0x429be940+3*8,"Q"),0xA028357B8)
        self.u.mem_write(0xA028357B8,self.rom[0x49b87b8:0x49b87c8])
        self.assertEqual(self.read(0xA028357C0,"Q"),ENTRY)
        self.put(0xA03435E08+0x48,"B",6)
        self.put(0xA0341AE68,"Q",RAM+0x2000)
        for i in (2,3):
            self.put(ENTRY+i*80+1,"B",1)
            self.put(ENTRY+i*80+64,"Q",RAM+i*256)
            self.put(RAM+i*256+64,"Q",RAM)
        self.calls[0x403f8d44] = lambda *_: 0
        # Layout/color operations are unrelated to image key assignment.
        for pc in (0x40403348,0x40403030,0x40402fd8,0x40403380,0x40402ff0):
            self.calls[pc] = lambda *_: 0
        self.run_at(0x4042282c,3)
        for i,key in [(2,0x16a0),(3,0x169f)]:
            widget = RAM+i*256
            self.assertEqual(self.read(widget+8,"I"),key)
            self.put(widget+0x3c,"B",0)
            self.put(RAM+0x3c,"B",0)
            self.run_at(0x40402fc0,widget,1,key)
            self.assertEqual(self.read(widget+0x3c,"B"),0)  # same id
        events = []
        self.calls[0x40d30f10] = lambda addr,mask,*_: events.append((addr,mask))
        self.assertEqual(self.run_at(self.syms["wolf_trial"]),1)
        for i in (0,2,3):
            self.assertEqual(self.read(RAM+i*256+0x3c,"B"),1)
        self.assertEqual(events,[(RAM+0x2000,4)])
        self.u.reg_write(X+28,4)
        self.run_at(0x4040fb18,end=0x4040f794)
        self.assertEqual(self.u.reg_read(X+1),5)
        self.assertEqual(self.read(0x429bb1e0+5*8,"Q"),0x40410df0)


if __name__ == "__main__":
    unittest.main()
