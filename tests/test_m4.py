# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""M4 gates. Private inputs are opt-in via FK_SD_LOADER and Z5II_P0."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "host"))
import m4_build as m4


class SingleBase(unittest.TestCase):
    def test_layout(self):
        self.assertEqual(m4.pack.PROFILES["m4-furrykon"],
                         sorted(m4.pack.PROFILES["m2-full"] + [29, 201]))
        sites = list(m4.SITES.values())
        self.assertEqual(len(set(p for p, _ in sites)), 10)
        self.assertEqual({p >> 16 for p, _ in sites}, {0x40c9})
        self.assertEqual(sum(bool(t) for _, t in sites), 3)
        with self.assertRaises(ValueError):
            m4.bootstrap("unexpected source")

    def test_recipe(self):
        folder = ROOT / "build/m4-furrykon/qemu"
        if "Z5II_P0" not in os.environ or not folder.exists():
            self.skipTest("needs local M4 bundle and P0")
        recipe = json.loads((folder / "recipe.json").read_bytes())
        fragment = (folder / "loader.fragment").read_bytes()
        stock = m4.pack.load_stock_eg(Path(os.environ["Z5II_P0"]))
        image = m4.materialize(stock, fragment, recipe)
        self.assertEqual(image[0x25f0000-0x160000:0x2770000-0x160000],
                         stock[0x25f0000-0x160000:0x2770000-0x160000])
        recipe["ipu"]["reset"][0] = m4.CAVE
        with self.assertRaisesRegex(ValueError, "U201"):
            m4.materialize(stock, fragment, recipe)

    def test_worker(self):
        if "FK_SD_LOADER" not in os.environ:
            self.skipTest("needs pinned B4-2")
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            m4.stage(folder)
            exe = folder / "m4"
            subprocess.run(["gcc-13", "-std=c11", "-Wall", "-Wextra", "-Werror", "-g", "-O1",
                            "-no-pie", "-fsanitize=address,undefined,leak", "-fno-sanitize-recover=all",
                            "-DFK_SD_HOST_SIM=1", "-DFK_SD_ENABLE_754_WRITE=1", "-Iport-z5ii", "-I", folder,
                            "tests/m4_sanitize.c", folder / "projection.c", "-o", exe], check=True, cwd=ROOT)
            subprocess.run([exe], check=True, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=1"), timeout=30)
            # Exercise the actual M4 resolver on both active-slot letters.
            probe = folder / "recheck.c"
            probe.write_text("""
#include "test_slots.c"
int main(void) {
    for (unsigned active=0; active<2; ++active) {
        setup(1u<<active);
        ready('A'+active);
        calls[active]=0;
        fault_path=8*active;
        fault_rc=0x80001002;
        if (z5_slot_resolve(&s,&io)!=Z5_SLOT_PENDING || s.stopped) return 1;
        calls[active]=0;
        fault_path=UINT32_MAX;
        ready('A'+active);
        calls[active]=0;
        fault_path=8*active;
        fault_rc=0;
        stop();
    }
}
""")
            subprocess.run(["gcc-13", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1",
                            "-no-pie", "-fsanitize=address,undefined,leak", "-fno-sanitize-recover=all",
                            "-DZ5_M4=1", "-Iport-z5ii", "-Itests", probe, "port-z5ii/z5_dual_slot.c",
                            "-o", exe], check=True, cwd=ROOT)
            subprocess.run([exe], check=True, timeout=30)
