# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""C120 ctrlWM, ROM callbacks, worker and NAS sleep gate. No device I/O.
Run with Z5II_P0 set. Emulated task switch on the blocking event wait.
"""
import hashlib
import os
from pathlib import Path
import struct
import unittest

if not os.environ.get("Z5II_P0"):
    raise unittest.SkipTest("set Z5II_P0 to the C120 stock image to run the ROM checks")

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import (UC_ARM64_REG_X0 as X, UC_ARM64_REG_LR as LR,
    UC_ARM64_REG_FP as FP, UC_ARM64_REG_PC as PC, UC_ARM64_REG_SP as SP,
    UC_ARM64_REG_D8 as D8)

BASE, STOP, STACK = 0x40000000, 0x40160000, 0x50000000
WM, CTRL = 0xA03318360, 0xA03316F18
NAS, SLEEP = 0xA047BFC40, 0xA0304E228
REQ, QUEUE, RESULT, PMIC, SHM = (STACK+i for i in (128, 256, 384, 512, 640))
ON = struct.pack("<BB2xIQIB3xQ8x", 0, 1, 1, 0, 0xffffffff, 6, 0)
OFF = bytes([0, 1, 0])
ENTRIES = (0x40D0EDC8, 0x40D0EF40, 0x40D0EF78)
CALLBACKS = (0x40D0EF34, 0x40D0EF6C, 0x40D0EFC0)


class C120(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.blob = Path(os.environ["Z5II_P0"]).read_bytes()
        if hashlib.sha256(cls.blob).hexdigest() != "e595b7ddc198a0025c419c3f9a670d154f41891bfcfb8cedc5d25c2e43aa11f8":
            raise ValueError("C120 P0 mismatch")

    def setUp(self):
        self.cpu = c = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        for va, n in ((STOP,0x30000), (0x40710000,0x30000), (0x40c00000,0x150000),
                      (0x41240000,0x10000), (0x42980000,0x10000), (0x40fe0000,0x10000)):
            c.mem_map(va,n)
            c.mem_write(va,self.blob[va-BASE:va-BASE+n])
        for va in (STACK,0xA03310000,0xA02FB0000,0xA02FC0000,0xA03040000,0xA047B0000):
            c.mem_map(va,0x10000)
        self.put(WM+0x388,PMIC,8)
        self.put(0xa02fc0b98,SHM,8)
        self.put(0xa02fc0ba0,0x1000)
        self.logs, self.locks, self.queues = [], [], {}
        self.events = {}
        self.ticks = 2000
        self.fail = False
        self.usb = 0
        self.depth = 0
        self.wait = False
        c.hook_add(UC_HOOK_CODE,self.hook)

    def get(self,p,n=4):
        return int.from_bytes(self.cpu.mem_read(p,n),"little")

    def put(self,p,v,n=4):
        self.cpu.mem_write(p,v.to_bytes(n,"little"))

    def hook(self,c,pc,size,_):
        a,b,d,e = [c.reg_read(X+i) for i in range(4)]
        result = 0
        # External interfaces only. Requests, tables, command handlers,
        # rail/flag writes, sync completion and NAS bit logic run from P0.
        if pc == 0x40D318F8:
            self.locks.append(a)
            self.logs.append(("lock",a))
            result = 1
        elif pc == 0x40D318E4:
            self.assertEqual(self.locks.pop(),a)
            self.logs.append(("unlock",a))
        elif pc == 0x40C7B11C:
            result = {WM+0x80:QUEUE, CTRL+0xe0:RESULT}[a]
        elif pc == 0x40C7B2B4:
            self.queues[a] = b
        elif pc == 0x40C7B6DC:
            result = self.queues.get(a,0)
        elif pc == 0x40C7B5E0:
            self.assertEqual(self.queues.pop(a),b)
        elif pc == 0x40C7B8C8:
            pass
        elif pc == 0x40D30F10:
            self.events[a] = b
            self.logs.append(("signal",a,b))
        elif pc == 0x40D30FB8:
            self.assertFalse(self.locks)
            self.assertEqual((a,b),(CTRL+0x58,1 << self.idx))
            self.logs.append(("wait",a,b))
            self.wait = True
            c.emu_stop()
            return
        elif pc == 0x40D30F4C:
            self.assertEqual(a,WM+0x218)
        elif pc == 0x40D30FE8:
            self.assertEqual((a,b,e),(WM+0x218,0x30,1000))
            self.put(d,0x10 if self.get(WM,1) else 0x20)
            result = 1
        elif pc == 0x40D30F88:
            self.assertEqual((a,b),(WM+0x218,1 << self.pmic))
            self.put(d,b)
            result = 1
        elif pc == PMIC:
            self.pmic = self.get(a,1)
            self.logs.append(("pmic",self.pmic))
        elif pc == 0x40188188:
            self.put(a,self.ticks,8)
        elif pc == 0x40187b18:
            self.logs.append(("delay",a))
            self.ticks += a
        elif pc == 0x40CA0650:
            self.assertEqual(a,8)
            result = SHM
        elif pc == 0x40CA0D18:
            self.assertEqual((a,e),(0xA02FC0540,1))
            if b == 7:
                self.assertEqual(bytes(c.mem_read(SHM,3)),b"AA\0")
                self.assertEqual((self.get(d),self.get(d+4)),(0,7))
            elif b == 0:
                self.assertEqual((self.get(d),self.get(d+4)),(1,6))
                result = int(self.fail)
            else:
                self.assertEqual(b,1)
                result = 6
            self.logs.append(("la",b))
        elif pc == 0x40FE72AC:
            self.assertEqual(a,0x3300)
            result = self.usb
        elif pc in (0x401834A8,0x40D18888,0x40D18838,0x40D187E8,0x40C161A4,0x40CA0800):
            pass
        else:
            return
        c.reg_write(X,result)
        c.reg_write(PC,c.reg_read(LR))

    def execute(self,entry,a,b):
        c = self.cpu
        sp = STACK+0xff00-self.depth*0x4000
        regs = [*range(X+19,X+29),FP,*range(D8,D8+8)]
        saved = {r:0x55aa11220000+r for r in regs}
        for r,v in saved.items():
            c.reg_write(r,v)
        c.reg_write(SP,sp)
        c.reg_write(LR,STOP)
        c.reg_write(X,a)
        c.reg_write(X+1,b)
        for p in (sp,sp-0x1000):
            self.put(p,0xabcdeffedcba,8)
        c.emu_start(entry,STOP,count=5000)
        if self.wait:
            self.wait = False
            frame = c.context_save()
            idx = self.idx
            self.assertEqual(self.get(QUEUE+0x18),idx)
            addr = WM+(0x224,0x228,0x250)[idx]
            self.assertEqual(bytes(c.mem_read(addr,len(self.payload))),self.payload)
            self.assertEqual(self.get(WM+0x308+8*idx,8),CALLBACKS[idx])
            self.assertEqual(self.events.pop(CTRL+0x40),0x10001)
            self.depth += 1
            self.execute(0x40D10850,1,0)
            self.depth -= 1
            self.assertEqual(self.get(WM+0x308+8*idx,8),0)
            self.assertEqual(self.events.pop(CTRL+0x58),1 << idx)
            c.context_restore(frame)
            self.put(c.reg_read(X+2),1 << idx)
            c.reg_write(X,1)
            c.emu_start(c.reg_read(LR),STOP,count=5000)
        self.assertEqual((c.reg_read(PC),c.reg_read(SP)),(STOP,sp))
        for p in (sp,sp-0x1000):
            self.assertEqual(self.get(p,8),0xabcdeffedcba)
        self.assertEqual({r:c.reg_read(r) for r in regs},saved)
        return c.reg_read(X)

    def command(self,idx,payload,expected=1,locked=True):
        self.idx,self.payload = idx,payload
        self.cpu.mem_write(REQ,payload+b"\xa5"*8)
        start = len(self.logs)
        self.assertEqual(self.execute(ENTRIES[idx],REQ,0),expected)
        self.assertFalse(self.queues or self.locks)
        self.assertEqual(("lock",CTRL+0x4c) in self.logs[start:],locked)
        self.assertEqual(self.get(RESULT+0x1c,1),expected)
        self.assertEqual(bytes(self.cpu.mem_read(REQ,len(payload)+8)),payload+b"\xa5"*8)

    def test_cold_start_and_stop(self):
        self.command(0,bytes(4))
        self.assertEqual((self.get(WM,1),self.get(WM+0x1c4)),(1,2000))
        self.command(1,ON)
        self.assertIn(("delay",460),self.logs)
        self.assertEqual((self.get(WM+11,1),self.get(WM+0x78,1)),(2,6))
        self.command(2,OFF)
        self.assertEqual(self.get(WM+11,1),0)
        self.command(0,bytes([1,0,0,0]))
        self.assertEqual(self.get(WM,1),0)
        self.assertEqual([x for x in self.logs if x[0] in ("pmic","la")],
                         [("pmic",4),("pmic",0),("la",7),("la",0),("la",1),("pmic",1)])

    def test_failure_and_bt(self):
        self.command(1,ON,0)
        self.put(WM,1,1)
        self.put(WM+11,1,1)
        self.fail = True
        self.command(1,ON,0)
        self.assertEqual(self.get(WM+11,1),3)
        self.assertEqual(self.logs.count(("la",0)),3)
        self.command(2,OFF)
        self.assertEqual(self.get(WM+11,1),1)
        self.assertEqual(self.get(WM,1),1)

    def test_wm_flags_reader(self):
        for flags in (0,1,2,3,0x80,0xff):
            self.put(WM+0xb,flags,1)
            for bit in range(8):
                self.assertEqual(self.execute(0x40D110AC,bit,0),(flags >> bit)&1)

    def test_off_exception(self):
        self.put(CTRL,1,1)
        self.command(2,OFF,locked=False)
        self.assertEqual(self.get(CTRL,1),0)

    def test_sleep_and_usb(self):
        self.put(SLEEP,0x40)
        for bit,on,mask in ((0x80000000,1,0x80000000),(2,1,0x80000002),
                            (0x80000000,0,2),(2,0,0)):
            self.execute(0x40710784,bit,on)
            self.assertEqual(self.get(NAS),mask)
            self.assertEqual(self.get(SLEEP),0x80040 if mask else 0x40)
        self.assertIn(("lock",NAS+4),self.logs)
        self.assertIn(("lock",0xA0304E1F0),self.logs)
        for self.usb in (0,1,2):
            self.assertEqual(self.execute(0x4073A654,0,0),int(self.usb==1))
        for value in (0,1):
            self.put(0xA02FBF02A,value,1)
            self.assertEqual(self.execute(0x40C9EB84,0,0),value)


if __name__ == "__main__":
    unittest.main()
