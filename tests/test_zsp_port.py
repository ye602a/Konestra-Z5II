# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Real host ABI, KSP1 cross-language vectors and the pinned SD projection."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"host"))
import build
import zsp_sd
import zsp_pack_tool as z
from zsp_vectors import fixture


class SDPort(unittest.TestCase):
    def test_cross_language_with_sanitizers(self):
        src = ROOT/"port-z5ii/zsp"
        with tempfile.TemporaryDirectory() as work:
            tmp = Path(work)
            f = fixture(tmp/"build/card")
            subprocess.run(["gcc-13", "-std=c11", "-O1", "-Wall", "-Wextra", "-Werror",
                            "-no-pie", "-g", "-fsanitize=address,undefined,leak", "-fno-sanitize-recover=all",
                            "-DZSP_TEST_BARRIERS", "-I", src, ROOT/"tests/test_zsp.c",
                            src/"zsp_catalog.c", src/"zsp_geometry.c", src/"zsp_switcher.c",
                            "-pthread", "-o", tmp/"check"], check=True, cwd=tmp)
            subprocess.run([tmp/"check"], cwd=tmp, check=True, timeout=120,
                           env=dict(os.environ, ASAN_OPTIONS="detect_leaks=1", LSAN_OPTIONS="exitcode=86"))
            lite = (f/"FENESTRA/SUBJECT/S02.ZSP").read_bytes()
            info, _ = z.parse(lite, z.references())
            self.assertEqual((tmp/"build/from_c.cfg").read_bytes(), z.marker(2, bytes.fromhex(info["key"])))

    def test_approval_limits(self):
        with self.assertRaisesRegex(ValueError, "at most eight"):
            zsp_sd.approve(b"", ["unread"]*9, False)
        with self.assertRaisesRegex(ValueError, "stock references"):
            zsp_sd.approve(b"", [], True)
        with self.assertRaisesRegex(ValueError, "ZSP requires"):
            build.build(None, m1="m2-full", approved=["unread"])

    def test_base_capabilities(self):
        if "Z5II_P0" not in os.environ:
            self.skipTest("private C120 stock reference required")
        eg = build.verify.read_eg(Path(os.environ["Z5II_P0"]))
        stock = eg[0x24900b0:0x24900b0+z.MODEL]
        stock_rank = eg[0x1e1e3ac:0x1e1e3ac+z.RANK]
        parts = [(1,b"review.test"),(2,b"Test"),(3,"测试".encode())]
        with tempfile.TemporaryDirectory() as work:
            file = Path(work)/"S01.ZSP"
            file.write_bytes(z.assemble([*parts,(11,stock)],0))
            row, = zsp_sd.approve(eg,[file],False)
            self.assertEqual((row[1],row[3]),(z.STOCK_SHA,z.crc(stock)))
            with self.assertRaisesRegex(ValueError, "duplicate"):
                zsp_sd.approve(eg,[file,file],True)
            for flag, extras in ((4, [(4,z.af_bytes(dict(bh02d_enable=True),False))]),
                                 (1, [(5,stock_rank),(6,bytes([1,32])+bytes(199))])):
                file.write_bytes(z.assemble([*parts,*extras,(11,stock)],flag))
                with self.assertRaisesRegex(ValueError,"M4 accepts basic"):
                    zsp_sd.approve(eg,[file],False)

    def test_sd_only_tree(self):
        for base, profile in enumerate(("m4-furrykon","m5a-furrykon")):
            root = Path(os.environ.get("ZSP_TEST_ROOT",ROOT/"build"))/profile
            if not root.exists():
                self.skipTest("private M4/M5-A bundle required")
            key = f"FENESTRA/PORTS/{build.TAG}.BIN"
            data = {p:(root/p).read_bytes() for p in ("manifest.json","FENESTRA/BOOT.BIN",key)}
            sd = build.sd_port_upgrade(data)
            self.assertEqual(set(sd), {"manifest.json",key})
            meta = json.loads(sd["manifest.json"])
            self.assertTrue(meta["sd_only"])
            self.assertEqual(meta["nor_units"], [])
            self.assertEqual(meta["base_plugin_sha256"], zsp_sd.PLUGIN[base])
            self.assertLess(len(sd[key]), 114688)
            data[key] += b"!"
            with self.assertRaisesRegex(ValueError,"Port bounds"):
                build.sd_port_upgrade(data)

    def test_original_block_drift(self):
        original=Path.read_text
        for part in ("pending=FN(0x401d0000", "initial|=M3_LOW_RAM;"):
            def changed(path, *args, **kw):
                return original(path,*args,**kw).replace(part,part+" /* moved */")
            with mock.patch.object(Path,"read_text",changed):
                with self.assertRaisesRegex(ValueError, "adapter drift"):
                    zsp_sd.project()

    def test_verify_rom_specialization(self):
        for m5, profile, offset in ((False,"m4-furrykon",0x5a98),(True,"m5a-furrykon",0x5858)):
            root = Path(os.environ.get("ZSP_TEST_ROOT",ROOT/"build"))/profile
            if not root.exists():
                self.skipTest("private M4/M5-A bundle required")
            image=bytearray((root/"qemu/loader.fragment").read_bytes()[0x7000:])
            zsp_sd.check_verify_rom(image,0x401d0000+offset,m5)
            image[offset+20]^=1
            with self.assertRaisesRegex(ValueError,"verify_rom ABI prefix"):
                zsp_sd.check_verify_rom(image,0x401d0000+offset,m5)

    def test_single_sample(self):
        src = zsp_sd.project().split("void z5_full_post_menu(void) {", 1)[1]
        self.assertEqual(src.count("z5_pool_remaining"), 1)
        self.assertIn("z5_measure(z5_vnvm_floor(),reserve,z5_pool_remaining)", src)
        self.assertEqual(src.count("z5_admission.deficit[0]"), 2)
        self.assertIn("z5_enable_vnvm(guard)", src)
        with self.assertRaisesRegex(ValueError, "adapter drift"):
            zsp_sd.once("x x", "x", "y")
