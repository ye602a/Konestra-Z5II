# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Synthetic KSP1 streams, C parser and NOR contracts. No camera data published."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"host"))
import v050
import zsp_pack_tool as z
from zsp_vectors import fixture


class Slim(unittest.TestCase):
    def test_fx11_scalars(self):
        import fx10_diag as diag
        buf=bytearray(diag.make_demo_fx10_payload())
        for tag in (b"m1-0123abcd",b"m5-12345678",b"v5-c9f7a4cb"):
            struct.pack_into("<24s",buf,0x58,tag)
            self.assertEqual(diag.parse_fx10_diag(buf)["build_tag"],tag.decode())
        struct.pack_into("<III",buf,0x690,9,17,0x80005000)
        probe=diag.parse_fx10_diag(buf)["probe"]
        self.assertEqual((probe["location"],probe["open_result"],probe["close_result"]),(9,17,0x80005000))
        def summary():
            return diag.format_summary({"ok":True,"snapshot":diag.parse_fx10_diag(buf)})
        self.assertIn("FENESTRA/BOOT.BIN Z5_OPEN=0x00000011 Z5_CLOSE=0x80005000",summary())
        struct.pack_into("<III",buf,0x690,7,0x80001001,0x80000030)
        self.assertIn("FENESTRA/SAFE.FLAG Z5_OPEN=0x80001001 Z5_CLOSE=not-called directory=0x80000030",
                      summary())
        for off in (0x68f,0x69c,0x6ff):
            buf[off]=1
            with self.assertRaises(ValueError):
                diag.parse_fx10_diag(buf)
            buf[off]=0
        for tag in (b"v5-c9f7a4cg",b"v5-c9f7a4c",b"v5-C9F7A4CB",b"v5-123456789",b"m1-12345678",b"m5-12345678"):
            struct.pack_into("<24s",buf,0x58,tag)
            with self.assertRaises(ValueError):
                diag.parse_fx10_diag(buf)

    def test_geometry(self):
        lanes = list(z.spans())
        self.assertEqual(sum(b-a for a,b,c in lanes), 714372*2)
        self.assertEqual(sum(c-b for a,b,c in lanes), 111806)
        geometry = b"".join(struct.pack("<3H", *r) for r in z.ROWS)
        self.assertEqual((len(geometry), hashlib.sha256(geometry).hexdigest()), (10614,z.SKELETON_SHA))

    def test_projection(self):
        self.assertEqual(v050.UNITS[v050.RELEASE], [31,46,51,207,214,215])
        self.assertEqual(v050.UNITS[v050.DEV], [31,46,51,128,207,214,215])
        self.assertEqual(list(v050.hooks(v050.RELEASE)), ["dispatch", *v050.ROUTES])
        self.assertEqual(list(v050.hooks(v050.DEV)), ["dispatch","ptp", *v050.ROUTES])
        for site,_,_ in v050.ROUTES.values():
            self.assertIn(site & ~4095, v050.PAGES)
        with tempfile.TemporaryDirectory() as folder:
            tmp = Path(folder)
            a = v050.tail(tmp,v050.RELEASE).read_text()
            b = v050.tail(tmp,v050.DEV).read_text()
            for text in (a,b):
                self.assertNotIn("guard write_block",text)
                self.assertNotIn("guard read_schema",text)
                self.assertIn("route v050_tkhd",text)
            self.assertNotIn("0x94f0",a)
            self.assertIn("0x94f0",b)
            reader = v050.reader(tmp).read_text()
            self.assertIn("return supported(m2_resolve(alias));",reader)
            self.assertIn("{0x690,0x69c}",reader)
            for forbidden in ("B_D6280B", "0x754", "0x101,", "0x301,"):
                self.assertNotIn(forbidden,reader)

    def test_strict_output(self):
        root=ROOT/"build"
        for profile in v050.UNITS:
            self.assertEqual(v050.output(root,profile,[],None),root/profile)
            self.assertEqual(v050.output(root,profile,["S01.ZSP"],None),root/"strict"/profile)
            with self.assertRaises(ValueError):
                v050.output(root,profile,["S01.ZSP"],root/profile/"strict")
            with self.assertRaises(ValueError):
                v050.output(root,profile,[],root/"strict"/profile)

    def test_ptp_preimage_and_entry(self):
        self.assertEqual(v050.PAGES[0x402e6f10 & ~4095],
                         "8ecedd937d8f78bbc85c09b8f12579020fea8338bd7dabd26a7d83ce72e97e92")
        base=v050.ORIGIN
        fields={"m1_text":40,"m2_format":128,"m2_format_mbr":192,"m2_flag_get":256,
                "v050_tkhd":320,"m2_resolve":576}
        release={k:base+v for k,v in fields.items()}
        image=bytearray(1024)
        struct.pack_into("<I",image,0,0x14000000+576//4)
        v050.verify_tail(v050.RELEASE,release,image)
        for key in ("m1_exec","m1_check","m1_ptp_word","descriptor"):
            with self.assertRaises(ValueError):
                v050.verify_tail(v050.RELEASE,dict(release,**{key:base+24}),image)
        with self.assertRaises(ValueError):
            v050.verify_tail(v050.RELEASE,release,image+b"fenestra-z5ii")
        struct.pack_into("<I",image,0,0x14000003)
        with self.assertRaises(ValueError):
            v050.verify_tail(v050.RELEASE,release,image)
        dev=dict(release,m1_exec=base+640,m1_check=base+704,m1_ptp_word=base+24,descriptor=base+768)
        image.extend(b"fenestra-z5ii")
        struct.pack_into("<II32xQQ",image,768,0x94f0,1,dev["m1_check"],dev["m1_exec"])
        v050.verify_tail(v050.DEV,dev,image)
        for off in (0,768,808,816):
            image[off]^=1
            with self.assertRaises(ValueError):
                v050.verify_tail(v050.DEV,dev,image)
            image[off]^=1

    def test_recovery_sanitizers(self):
        src=ROOT/"port-z5ii"
        with tempfile.TemporaryDirectory() as folder:
            dst=Path(folder)/"recovery"
            subprocess.run(["gcc-13","-std=c11","-O1","-Wall","-Wextra","-Werror","-no-pie","-g",
                            "-pthread","-fsanitize=address,undefined,leak","-fno-sanitize-recover=all",
                            "-DZ5_V050","-I",src,ROOT/"tests/test_v050_recovery.c",ROOT/"tests/test_v050_boot.c",
                            src/"zsp/zsp_catalog.c",src/"zsp/zsp_geometry.c","-o",dst],cwd=folder,check=True)
            subprocess.run([dst],cwd=folder,check=True,timeout=45,
                           env=dict(os.environ,ASAN_OPTIONS="detect_leaks=1",LSAN_OPTIONS="exitcode=86"))

    def test_slots(self):
        self.assertEqual(set(v050.ROUTES),set(v050.SLOTS))
        self.assertEqual(len(set(v050.SLOTS.values())),5)
        for off in v050.SLOTS.values():
            self.assertFalse(off%8)
        for name,(site,entry,word) in v050.ROUTES.items():
            self.assertEqual((site|entry)&3,0)
            self.assertLess(entry+40,576)
            self.assertEqual(word,None if name=="tkhd" else entry+32)

    def test_stream_sanitizers(self):
        src = ROOT/"port-z5ii"
        with tempfile.TemporaryDirectory() as folder:
            tmp = Path(folder)
            card = fixture(tmp/"build/card")/"FENESTRA/SUBJECT"
            model, rank = z.references()
            (tmp/"refs").write_bytes(model+rank)
            (tmp/"rich").write_bytes((card/"S01.ZSP").read_bytes())
            basic = (card/"S02.ZSP").read_bytes()
            (tmp/"basic").write_bytes(basic)
            body = basic[-z.MODEL:]
            a = next(a for a,b,c in z.spans() if b>a)
            b = next(b for a,b,c in z.spans() if c>b)
            end = max(c for a,b,c in z.spans() if c>b)
            def variant(name, pos=a, data=b"", zh=b"Suit", tag=2):
                changed = bytearray(body)
                changed[pos:pos+len(data)] = data
                raw = z.assemble([(1,b"new.754"),(tag,b"New"),(3,zh),(11,changed)],0)
                (tmp/name).write_bytes(raw)
            variant("fixed",b,b"\1")
            variant("fixed-last",end-1,b"\1")
            variant("nan",a,b"\x01\x7e")
            variant("inf",a,b"\x00\x7c")
            variant("neg-inf",a,b"\x00\xfc")
            variant("subnormal",a,b"\x01\x00")
            variant("utf8",zh=b"\xc0\xaf")
            variant("tag",tag=1)
            for name,pos in (("magic",0),("crc",56),("sha",24)):
                raw = bytearray(basic)
                raw[pos] ^= 1
                struct.pack_into("<I",raw,60,z.crc(raw[:60]))
                (tmp/name).write_bytes(raw)
            (tmp/"cut").write_bytes(basic[:-1])
            subprocess.run(["gcc-13","-std=c11","-O1","-Wall","-Wextra","-Werror","-no-pie","-g",
                            "-fsanitize=address,undefined,leak","-fno-sanitize-recover=all",
                            "-DZ5_V050","-I",src,ROOT/"tests/test_v050.c",src/"zsp/zsp_catalog.c",
                            src/"zsp/zsp_geometry.c","-o",tmp/"check"],cwd=tmp,check=True)
            subprocess.run([tmp/"check"],cwd=tmp,check=True,timeout=120,
                           env=dict(os.environ,ASAN_OPTIONS="detect_leaks=1",LSAN_OPTIONS="exitcode=86"))
