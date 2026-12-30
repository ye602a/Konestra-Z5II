# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Read-only R3 C120 instruction contracts. No hardware access."""
import hashlib
import os
from pathlib import Path
import struct
import unittest

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_X0 as X, UC_ARM64_REG_X30 as LR

RAM = 0xA162D4000
STOP = 0x40160000
BASE = 0x40000000


class R3P0(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        blob = Path(os.environ["Z5II_P0"]).read_bytes()
        if hashlib.sha256(blob).hexdigest() != "e595b7ddc198a0025c419c3f9a670d154f41891bfcfb8cedc5d25c2e43aa11f8":
            raise ValueError("C120 P0 mismatch")
        cls.blob = blob
        cls.cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        for start, size in ((0x402B0000,0x10000),(0x40590000,0x10000),
                            (0x40e40000,0x20000),(0x410d0000,0x10000)):
            cls.cpu.mem_map(start,size)
            cls.cpu.mem_write(start,blob[start-BASE:start-BASE+size])
        cls.cpu.mem_map(RAM,0x40000)
        cls.cpu.mem_map(STOP,4096)

    def execute(self, start, end, **regs):
        for r, value in regs.items():
            self.cpu.reg_write(X+int(r[1:]),value)
        self.cpu.reg_write(LR,STOP)
        self.cpu.emu_start(start,end,count=300)
        from unicorn.arm64_const import UC_ARM64_REG_PC
        self.assertEqual(self.cpu.reg_read(UC_ARM64_REG_PC),end)

    def test_post_pack_callers(self):
        sites = []
        for i,(ins,) in enumerate(struct.iter_unpack("<I",self.blob[0x160000:0x1500000])):
            if ins>>26==37:
                pc=0x40160000+i*4
                target=pc+(((ins&0x3ffffff)^0x2000000)-0x2000000)*4
                if target==0x40e4ddf0:
                    sites.append(pc)
        self.assertEqual(sites,[0x40e4d89c,0x40e4f348,0x40e4f490])
        for pc,v,y in zip(sites,(22,22,21),(23,24,22)):
            self.execute(pc-8,pc,**{"x"+str(v):RAM,"x"+str(y):RAM+0x2000})
            self.assertEqual([self.cpu.reg_read(X+i) for i in range(2)],[RAM,RAM+0x2000])

    def test_still_s2_and_sparse_flags(self):
        y=RAM+0x5000
        for dirty in (0,1):
            self.cpu.mem_write(y,bytes(0x558))
            self.cpu.mem_write(RAM+0x3d5a,bytes([dirty])*32)
            self.execute(0x40e4e1a8,0x40e4e1b8,x21=RAM,x19=y)
            self.assertEqual([self.cpu.reg_read(X+i) for i in range(3)],[RAM+0x87c,RAM+0x3d5a,y])
            self.execute(0x40e4fe50,STOP)
            for i in range(9):
                off=0x390+i*16 if i<6 else 0x3f8+8*(i-6)
                src=0x40+128*i if i<6 else 0x9de+130*(i-6)
                self.assertEqual(int.from_bytes(self.cpu.mem_read(y+off,8),"little"),
                                 (RAM+0x87c+src)*dirty)

    def test_disp_control(self):
        du=RAM+0x1000
        self.cpu.mem_write(RAM+8,struct.pack("<Q",du))
        self.cpu.mem_write(du+0x15c4,struct.pack("<I",1))
        for control in (0,1,3,7):
            self.cpu.mem_write(du+0x1200,struct.pack("<I",control))
            self.cpu.mem_write(du+0x2100,struct.pack("<I",~control & 3))
            self.execute(0x402b69e8,0x402b6a0c,x0=RAM)
            self.assertEqual(self.cpu.reg_read(X+9),control&3)
        self.assertEqual(struct.unpack_from("<Q",self.blob,0x498b478)[0],0x15484000)
        for output in (0,1):
            self.cpu.mem_write(du+0x15cc,struct.pack("<I",output|0x80000000))
            self.execute(0x402b6a30,STOP,x0=RAM)
            self.assertEqual(self.cpu.reg_read(X),output)
            self.cpu.mem_write(RAM+4,struct.pack("<I",output))
            self.cpu.mem_write(du+0x1200,struct.pack("<I",2))
            self.cpu.mem_write(du+0x1280,struct.pack("<I",0x13))
            self.execute(0x402b2e9c,0x402b2ec0,x0=RAM)
            self.assertEqual(self.cpu.reg_read(X+8), (2,0x13)[output])

    def test_icon_widget(self):
        self.execute(0x4059ff30,0x4059ff3c,x19=RAM)
        self.assertEqual((self.cpu.reg_read(X),self.cpu.reg_read(X+1)),(0x1693,RAM+24))

    def test_tracker_validity(self):
        # A context-specific accessor. No assumption that its result may be erased.
        for index,state in ((255,3),(0,2),(0,3),(0,1),(2,0)):
            self.cpu.mem_write(RAM+6,bytes([index]))
            if index<128:
                self.cpu.mem_write(RAM+0x1c364+index*0x2e0,struct.pack("<I",state))
            self.execute(0x410d3750,STOP,x0=RAM,x1=RAM)
            expected=RAM+0x1c0b0+index*0x2e0 if index<128 and state in (2,3) else 0
            self.assertEqual(self.cpu.reg_read(X),expected)


if __name__=="__main__":
    unittest.main()
