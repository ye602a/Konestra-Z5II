# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""M5-A private vectors are opt-in. Wire parser shares no code with the packager."""
import base64
import hashlib
import io
import types
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"host"))
import m5a_build as fw
import fx10_diag as diag
import build_m1_zplugin as wire

OUT = ROOT/"build/m5a-furrykon"
UNITS = [29,31,46,47,51,128,201,214,215,252,256,269]


def unpack(package, rom, units=UNITS):
    def check(ok, message):
        if not ok:
            raise ValueError(message)
    def digest(blob):
        return hashlib.sha256(blob).digest()
    check(len(rom)==79915381 and len(package)>=256,"input length")
    magic,v,h,r,zero,n,region,ver,flags = struct.unpack_from("<8s4H4I",package)
    check((magic,v,h,r,zero,region,ver,flags)==(b"ZPLUGIN\0",6,256,32,0,1,65556,0),"wire")
    check(package[32:96]==b"Nikon".ljust(32,b"\0")+b"Z5II".ljust(32,b"\0"),"camera")
    length,first,pos,size = struct.unpack_from("<4Q",package,96)
    check((length,first,pos,size)==(len(rom),h,h+n*r,len(package)) and pos<size,"offsets")
    check(package[128:192]==bytes(32)+digest(rom) and digest(package[h:])==package[224:256],"hash")
    changed = bytearray(rom)
    seen,undo,last,lit = set(),[],-1,0
    for i in range(n):
        kind,k,a,p,old,new = struct.unpack_from("<IIQQII",package,h+r*i)
        check(kind==1 and k and last<a and a+k<=length and p==pos and pos+k<=size,"run")
        left,right = rom[a:a+k],package[p:p+k]
        check(zlib.crc32(left)==old and zlib.crc32(right)==new,"CRC")
        check(all(x!=y for x,y in zip(left,right)),"equal literal")
        first_u,last_u = 22+(a>>16),22+((a+k-1)>>16)
        for u in range(first_u,last_u+1):
            seen.add(u)
            start = max(a,(u-22)*65536)
            undo.append((start,rom[start:min(a+k,(u-21)*65536)]))
        changed[a:a+k] = right
        last,pos,lit = a+k,p+k,lit+k
    check(pos==size and sorted(seen)==units and digest(changed)==package[192:224],"EG/unit set")
    for unit in [22,28,192,500,503,504,*range(607,631),774,*range(792,1188)]:
        p = (unit-22)*65536
        check(changed[p:p+65536]==rom[p:p+65536],"protected ROM")
    after = bytes(changed)
    for a,b in reversed(undo):
        changed[a:a+len(b)] = b
    check(changed==rom,"inverse")
    history = 137216+2048*((lit+8*len(undo)+2047)//2048)
    check(history<=253952,"SAPHIST2")
    print("PASS v6",digest(package).hex(),size,"EG",digest(after).hex(),"units",sorted(seen),
          "records",n,"literal",lit,"source_equal_literal_bytes 0","inverse",len(undo),"history",history)
    return after


class M5(unittest.TestCase):
    def test_cycle(self):
        with tempfile.TemporaryDirectory() as d:
            exe = Path(d)/"m5"
            subprocess.run(["gcc-13","-std=c11","-Wall","-Wextra","-Werror","-O1","-g","-no-pie",
                            "-fsanitize=address,undefined,leak","-fno-sanitize-recover=all","-Iport-z5ii",
                            "tests/m5a_cycle.c","-o",exe],cwd=ROOT,check=True)
            subprocess.run([exe],env=dict(os.environ,ASAN_OPTIONS="detect_leaks=1"),check=True)

    @unittest.skipUnless(os.environ.get("M5A_RANK"),"local M5-A bundle")
    def test_worker(self):
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d)
            fw.stage(tmp)
            # Substitute hardware bindings only in this disposable host TU.
            # Keep the actual poll, drain, copy, verification and supervisor.
            native = (fw.SRC/"native.inc").read_text()
            native = '#include "m5a_sim.h"\n'+native[native.index("static int m5_hash("):]
            native = native[:native.index("static unsigned m5_us(")]+native[native.index("static int m5_step("):]
            native = native.replace("((int (*)(void))0x40c0c194)","sim_stop").replace(
                "((void (*)(uintptr_t,unsigned,uintptr_t,unsigned))0x40c0c218)","sim_cold")
            (tmp/"m5a").mkdir()
            (tmp/"m5a/native.inc").write_text(native)
            transaction = tmp/"fk_transaction.inc"
            transaction.write_text(transaction.read_text().replace(
                "*drv_free_out = 127;", "*drv_free_out = sim_reset ? 128 : 127;"))
            exe = tmp/"worker"
            subprocess.run(["gcc-13","-std=c11","-Wall","-Wextra","-Werror","-O1","-g","-no-pie",
                            "-fsanitize=address,undefined,leak","-fno-sanitize-recover=all",
                            "-DFK_SD_HOST_SIM=1","-DFK_SD_ENABLE_754_WRITE=1","-DZ5_M5A=1","-DM5_BUILD=123",
                            "-I",tmp,"-Iport-z5ii","-Itests","tests/m5a_host.c",tmp/"projection.c","-o",exe],
                           cwd=ROOT,check=True)
            subprocess.run([exe],env=dict(os.environ,ASAN_OPTIONS="detect_leaks=1"),check=True,timeout=50)

    def test_m5a1(self):
        packet = diag.make_demo_m5a1()
        result = diag.parse_m5a1(packet)
        self.assertEqual(result["state"]["epoch_gate"],0x4000000000010000)
        self.assertEqual(list(result["diag"].values()),list(range(44))+[2**40+i for i in range(5)])
        self.assertEqual(list(result["live"].values()),[0,1,3,3,43,127,123456])
        for at in (0,4,8,12,16,20,24,324,328,4095):
            data = bytearray(packet)
            data[at] ^= 1
            with self.assertRaises(ValueError):
                diag.parse_m5a1(data)
        reply = dict(ok=True,resp="0x2001",data_b64=base64.b64encode(packet).decode())
        bridge = types.SimpleNamespace(stdin=io.StringIO(),stdout=io.StringIO(
            json.dumps(dict(ok=True,bridge_protocol=3))+"\n"+json.dumps(reply)+"\n"))
        self.assertEqual(diag._exchange(bridge,m5a1=True)["snapshot"],result)
        self.assertEqual(bridge.stdin.getvalue(),"read 0x94F0 0x4D354131\n")

    def test_history_limit(self):
        raw = bytearray(288)
        struct.pack_into("<I",raw,16,1)
        struct.pack_into("<IQ",raw,260,116720,0)
        self.assertEqual(wire.m5a_history(raw)["saphist2_free"],8192)
        struct.pack_into("<I",raw,260,116721)
        with self.assertRaisesRegex(ValueError,"SAPHIST2"):
            wire.m5a_history(raw)

    def test_header_rejection(self):
        with self.assertRaisesRegex(ValueError,"input length"):
            unpack(bytes(255),b"")

    @unittest.skipUnless(os.environ.get("M5A_RANK"),"local M5-A bundle")
    def test_private(self):
        p0 = Path(os.environ["Z5II_P0"]).read_bytes()
        self.assertEqual(hashlib.sha256(p0).hexdigest(),
                         "e595b7ddc198a0025c419c3f9a670d154f41891bfcfb8cedc5d25c2e43aa11f8")
        rom = p0[0x160000:0x4d96975]
        package = (OUT/"m5a.zplugin").read_bytes()
        image = unpack(package,rom)
        meta = json.loads((OUT/"manifest.json").read_bytes())
        self.assertEqual(meta["m5a"],fw.metadata())
        self.assertTrue(meta["experimental_no_go"] and not meta["hardware_target"])
        self.assertEqual(meta["nor_units"],UNITS)
        for name,data in meta["files"].items():
            raw = (OUT/name).read_bytes()
            self.assertEqual(data,dict(bytes=len(raw),sha256=fw.sha(raw)))
            if name.endswith(".BIN"):
                self.assertLess(len(raw),112*1024)
        recipe = json.loads((OUT/"qemu/recipe.json").read_bytes())
        fragment = (OUT/"qemu/loader.fragment").read_bytes()
        self.assertEqual(image,fw.materialize(rom,fragment,recipe))
        for pos in (10,103,127,222,255,266,len(package)-1):
            bad = bytearray(package)
            bad[pos] ^= 1
            with self.assertRaises(ValueError):
                unpack(bad,rom)
        parent = bytearray(p0[0x1f40000:0x1fc0000])
        self.assertEqual(fw.sha(parent),fw.STOCK)
        table = Path(os.environ["M5A_RANK"]).read_bytes()
        self.assertEqual((len(table),fw.sha(table)),(48068,fw.RANK))
        parent[0x3e3ac:0x49f70] = table
        for pos,old,b in fw.slices(fw.reference()[1]):
            self.assertEqual(fw.sha(parent[pos:pos+len(b)]),old)
            parent[pos:pos+len(b)] = b
        self.assertEqual(fw.sha(parent),fw.BA2)
        print("PASS protected ROM, inverse replay, malformed packages, 14 slices + RANK",fw.BA2)


if __name__=="__main__":
    unittest.main()
