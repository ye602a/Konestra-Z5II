# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Synthetic Gate 1 checks. No camera, proprietary input or generated build required."""
import base64
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"host"))
import build_m1_zplugin as pack
import fx10_diag as diag


class TestM1(unittest.TestCase):
    def test_branches(self):
        for pc,dst in [(0x40d63c94,0x401fd000),(0x401f8018,0x40803b7c)]:
            self.assertEqual(pack.decode_arm64_b(pc,pack.encode_arm64_b(pc,dst)),dst)
        for dst in (1,0x8000000,-0x8000004):
            with self.assertRaises(ValueError):
                pack.encode_arm64_b(0,dst)

    def test_bootloader_layers(self):
        head=bytearray(b"\xff"*pack.EG_OFFSET)
        with patch.object(pack,"BOOTLOADER_CODE_SHA256_REF",pack.sha256_hex(head[:0xe0000])):
            head[0xe0010]=3
            self.assertTrue(pack.inspect_p0_bootloader(head)["bootloader_code_matches_ref"])
            head[0xdffff]=4
            self.assertFalse(pack.inspect_p0_bootloader(head)["bootloader_code_matches_ref"])

    def test_canonical_runs(self):
        size=(max(max(units) for units in pack.PROFILES.values())+1)*65536-pack.EG_OFFSET
        stock=bytes(size)
        for profile,units in pack.PROFILES.items():
            with self.subTest(profile=profile),patch.object(pack,"EG_SIZE",size):
                image=bytearray(stock)
                for u in units:
                    image[u*65536-pack.EG_OFFSET]=1
                raw,_=pack.pack_saplugin_v6(stock,image)
                replay,meta=pack.replay_saplugin_v6(raw,stock)
                self.assertEqual(replay,image)
                self.assertEqual(meta["touched_phys_nor_units"],units)
                for bad in [raw[:-1],raw[:-1]+bytes(1)]:
                    with self.assertRaises(ValueError):
                        pack.replay_saplugin_v6(bad,stock)

    def test_reject_mismatched_recipe(self):
        with self.assertRaisesRegex(ValueError,"layout"):
            pack.materialize(b"",b"",dict(profile="m1-core"),"m1-menu")

    def test_fragment_relocations(self):
        # Synthetic input. Generate a relative branch instead of embedding firmware.
        size = 0xc10000
        origin = pack.DEFAULT_LOADER_ORIGIN
        stock = bytearray(size)
        struct.pack_into("<I",stock,pack.PTP_TAIL_SITE_VA-pack.EG_BASE_VA,
                         pack.encode_arm64_b(pack.PTP_TAIL_SITE_VA,0x40803b7c))
        digest = pack.sha256_hex(stock)
        with patch.object(pack,"EG_SIZE",size),patch.object(pack,"STOCK_EG_SHA256",digest):
            hooks = {"dispatch":[pack.DISPATCH_SITE_VA,origin+0x5000,0x5004],
                     "ptp":[pack.PTP_TAIL_SITE_VA,origin,24]}
            for profile in ("m1-core","m1-menu"):
                if profile=="m1-menu":
                    hooks["text"]=[pack.TEXT_SITE_VA,origin+40,52]
                frag = bytearray(0x500c)
                for site,_,slot in hooks.values():
                    struct.pack_into("<I",frag,slot+4,pack.encode_arm64_b(origin+slot+4,site+4))
                recipe=dict(schema="fenestra-z5ii.m1-fragment/v1",profile=profile,hooks=hooks,
                            origin=hex(origin),control="0x401ff000",firmware=digest,
                            fragment_sha256=pack.sha256_hex(frag))
                image = pack.materialize(stock,frag,recipe,profile)
                word, = struct.unpack_from("<I",image,origin+24-pack.EG_BASE_VA)
                self.assertEqual(pack.decode_arm64_b(origin+24,word),0x40803b7c)
                frag[24]=1
                recipe["fragment_sha256"]=pack.sha256_hex(frag)
                with self.assertRaisesRegex(ValueError,"slot"):
                    pack.materialize(stock,frag,recipe,profile)

    def test_fx10(self):
        raw=diag.make_demo_fx10_payload()
        snap=diag.parse_fx10_diag(raw)
        self.assertTrue(snap["snapshot_consistent"])
        self.assertTrue(snap["slim_menu_active"])
        self.assertEqual(snap["menu"]["counter"],3)
        for offset in (0,0x28,0x30,0x70,0x600,0x605,0x88,0xa8,0x130,0x138,0x158,0x178,0x258,0x260,
                       0x268,0x270,0x458,0x460,0x468,0x470,0x680,4095):
            with self.subTest(offset=offset),self.assertRaises(ValueError):
                diag.parse_fx10_diag(raw[:offset]+b"\xff"+raw[offset+1:])
        with self.assertRaises(ValueError):
            diag.parse_fx10_diag(raw[:-1])

    def test_full_scalars(self):
        raw = bytearray(diag.make_demo_fx10_payload())
        self.assertNotIn("m2_full", diag.parse_fx10_diag(raw))
        struct.pack_into("<4s17I", raw, 0x700, b"M2F2", 3, 16, 1, 1, 1, 1, 7, 0, 2,
                         0x80005010, 3, 1, 1, 2, 0, 2, 1)
        result = diag.parse_fx10_diag(raw)
        self.assertEqual(result["m2_full"]["format_last_rc"], 0x80005010)
        self.assertEqual(result["power_raw"]["usb_charge_state"], 2)
        self.assertEqual(result["power_raw"]["prop_5a00"], 1)
        for offset in (0x88, 0x130, 0x258, 0x458, 0x680, 0x6b0, 0x6c0, 0x6ff, 0x700, 0x748, 4095):
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                diag.parse_fx10_diag(raw[:offset]+b"\xff"+raw[offset+1:])

    def test_bridge_deadline(self):
        # Use real OS pipes. Never open a device, even on a host with a bridge installed.
        popen = subprocess.Popen
        hello = 'print(\'{"ok":true,"bridge_protocol":3}\',flush=True)\n'
        payload = base64.b64encode(diag.make_demo_fx10_payload()).decode("ascii")
        reply = 'print(\'{"ok":true,"resp":"2001","data_b64":"'+payload+'"}\',flush=True)\n'
        read = 'if input()!="read 0x94F0 0x46583130": raise ValueError()\n'
        hang = 'import time; print("{",end="",flush=True); time.sleep(15)'
        for script,ok in ((hang,False),(hello+read+hang,False),(hello+read+reply+hang,False),
                          (hello+read+reply+'input()',True)):
            def fake_bridge(argv,**kwargs):
                return popen([sys.executable,"-B","-c",script],**kwargs)
            with self.subTest(stage=len(script)), patch.object(diag,"BRIDGE_TIMEOUT",2 if ok else 0.4), \
                    patch.object(diag.subprocess,"Popen",fake_bridge):
                result = diag.read_live_fx10(Path("test-bridge"))
                self.assertEqual(result["ok"],ok,result)
                if not ok:
                    self.assertEqual(result["error"],"Bridge timed out")
                else:
                    self.assertEqual(result["snapshot"]["menu"]["counter"],3)

    def test_torn(self):
        for off in (16,20):
            raw=bytearray(diag.make_demo_fx10_payload())
            struct.pack_into("<I",raw,off,44)
            self.assertFalse(diag.parse_fx10_diag(raw)["snapshot_consistent"])

    @unittest.skipUnless(sys.platform=="linux" and shutil.which("gcc"),"Linux GCC required")
    def test_sanitized_native_packets(self):
        with tempfile.TemporaryDirectory() as d:
            exe=Path(d)/"test"
            subprocess.run(["gcc","-std=c11","-Wall","-Wextra","-Werror","-O1","-g","-no-pie",
                            "-fsanitize=address,undefined","-fno-sanitize-recover=all","-Iport-z5ii",
                            "tests/m1_sanitize.c","port-z5ii/z5_slim_menu_text.c","-o",exe],
                           cwd=ROOT,check=True)
            raw=subprocess.check_output([exe])
        self.assertEqual(len(raw),3*4096)
        full,busy,empty=[diag.parse_fx10_diag(raw[i:i+4096]) for i in range(0,len(raw),4096)]
        self.assertEqual((full["seq_begin"],full["seq_end"],full["pool0_tail_free_bytes"]),(42,42,123456))
        self.assertEqual(full["menu"]["counter"],3)
        self.assertEqual(full["flags"],29)
        self.assertFalse(busy["pool0_valid"])
        self.assertFalse(busy["snapshot_consistent"])
        self.assertIsNone(empty["control"])
        self.assertEqual(empty["flags"],0)
