# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Full-profile offline gates. No hardware or external network access."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "host"))
import build_m1_zplugin as pack
from deps import stage
from m2_sites import FULL_EXTRA, SITES, full_hooks


class TestFull(unittest.TestCase):
    def test_layout(self):
        hooks = list(full_hooks())
        self.assertEqual(len(hooks), 14)
        self.assertEqual([o for _, _, o in hooks], list(range(128, 1920, 128)))
        sites = {site for _, site, _ in hooks} | {s[0] for s in SITES.values()}
        self.assertEqual(len(sites), 17)
        units = sorted({31} | {(site - 0x40000000) >> 16 for site in sites})
        self.assertEqual(units, [31, 46, 47, 51, 128, 214, 215])
        self.assertEqual(units, pack.PROFILES["m2-full"])
        self.assertEqual(len(FULL_EXTRA), 30)

    @unittest.skipUnless(os.environ.get("Z5II_P0"), "private C 1.20 required")
    def test_full_preimages(self):
        eg = bytearray(pack.load_stock_eg(Path(os.environ["Z5II_P0"])))
        pack.check_sites(eg, True)
        for name, (site, _, _) in FULL_EXTRA.items():
            for end in (15, 63):
                pos = site - pack.EG_BASE_VA + end
                eg[pos] ^= 1
                with self.assertRaisesRegex(ValueError, "wrong (16|64)B prefix"):
                    pack.check_sites(eg, True)
                eg[pos] ^= 1
        root = ROOT / "build/m2-full"
        if (root / "manifest.json").exists():
            recipe = json.loads((root / "qemu/recipe.json").read_bytes())
            frag = (root / "qemu/loader.fragment").read_bytes()
            self.assertLessEqual(recipe["tail_bytes"], 0x5000)
            self.assertLessEqual(recipe["loader_bytes"], 0x2000)
            self.assertFalse(recipe["undefined"] or recipe["relocations"])
            self.assertFalse(set(recipe["sections"]) & {".data", ".bss"})
            pack.materialize(eg, frag, recipe, "m2-full")
            recipe["hooks"]["flag_get"][2] += 4
            with self.assertRaisesRegex(ValueError, "layout"):
                pack.materialize(eg, frag, recipe, "m2-full")

    def sanitize(self, *files):
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d)
            cmd = ["gcc-13", "-std=c11", "-Wall", "-Wextra", "-Werror", "-pthread",
                   "-O1", "-g", "-no-pie", "-fsanitize=address,undefined,leak",
                   "-fno-sanitize-recover=all", "-DZ5_M2_FULL=1", "-I", ROOT / "port-z5ii"]
            if "test_guard" in files:
                sdk = tmp / "sdk"
                stage("wl", "revision", sdk)
                cmd += ["-I", sdk / "include", "-I", sdk / "src", "-Dfx_memcpy=memcpy",
                        "-Dfx_memcmp=memcmp", "-Dfx_memset=memset", sdk / "src/nvm_virtual_codec.c"]
            cmd += [ROOT / ("tests" if f.startswith("test_") else "port-z5ii") / (f + ".c")
                    for f in files]
            subprocess.run([*cmd, "-o", tmp / "run"], check=True, cwd=tmp)
            p0 = os.environ["Z5II_P0"]
            subprocess.run([tmp / "run", p0], cwd=tmp, env=dict(os.environ, P0=p0),
                           check=True, timeout=90)

    @unittest.skipUnless(os.environ.get("Z5II_P0"), "private C 1.20 required")
    def test_guard_v2(self):
        self.sanitize("z5_dual_slot", "m2_guard_v2", "z5_safe_format_vnvm_v2", "test_guard")

    @unittest.skipUnless(os.environ.get("Z5II_P0"), "private C 1.20 required")
    def test_slots_language_icons(self):
        self.sanitize("z5_dual_slot", "z5_lang_unlock", "z5_icon_host", "z5_icon_override",
                      "test_slots", "test_lang", "test_icon")
