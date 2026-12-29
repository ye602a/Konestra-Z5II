# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""M2.1-A host checks using the locked SDK and synthetic card data."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "host"))
import build
import build_m1_zplugin as pack
from deps import stage
from m2_sites import SITES


class TestBase(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("Z5II_P0"), "private C 1.20 required")
    def test_preimages(self):
        stock = bytearray(pack.load_stock_eg(Path(os.environ["Z5II_P0"])))
        pack.check_sites(stock)
        self.assertEqual(SITES["write_block"][1], SITES["read_schema"][1])
        self.assertNotEqual(SITES["write_block"][2], SITES["read_schema"][2])
        for site, _, _ in SITES.values():
            for i in (15, 63):
                pos = site - pack.EG_BASE_VA + i
                stock[pos] ^= 1
                with self.assertRaisesRegex(ValueError, "prefix"):
                    pack.check_sites(stock)
                stock[pos] ^= 1
        stock[0x40fe6adc-pack.EG_BASE_VA] ^= 1
        with self.assertRaisesRegex(ValueError, "call chain"):
            pack.check_sites(stock)

    def test_layout(self):
        units = sorted({31} | {(va - 0x40000000) >> 16 for va, _, _ in SITES.values()})
        self.assertEqual(units, [31, 46, 51, 128, 214])
        self.assertEqual(pack.PROFILES["m2-base"], units)
        for old in ("m1", "m2-sd"):
            r = subprocess.run([sys.executable, "-B", "host/build.py", "--m1-profile", "m2-base",
                                "--p0", "unused", "--out", "build/"+old], cwd=ROOT, capture_output=True)
            self.assertEqual(r.returncode, 2)

    def test_dynamic_layout(self):
        self.assertEqual(pack.PROFILES["m2-dynamic"], [31, 51, 128, 214])
        self.assertIn(0x406af528, build.POWER_PREIMAGES)
        for old in ("m1", "m1-core", "m2-sd", "m2-base"):
            result = subprocess.run([sys.executable, "-B", "host/build.py", "--p0", "unused",
                                     "--m1-profile", "m2-dynamic", "--out", "build/"+old],
                                    cwd=ROOT, capture_output=True)
            self.assertEqual(result.returncode, 2)
        blocked = subprocess.run([sys.executable, "-B", "host/build_m1_zplugin.py",
                                  "--p0", "unused", "--profile", "m2-base",
                                  "--build", "unused", "--out", "unused.zplugin"],
                                 cwd=ROOT, capture_output=True, text=True)
        self.assertEqual(blocked.returncode, 2)
        self.assertIn("NO-GO", blocked.stderr)

    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.folder.cleanup)
        cls.work = Path(cls.folder.name)
        stage("wl", "revision", cls.work / "sdk")

    def sanitize(self, name, sources, *extra):
        sdk = self.work / "sdk"
        out = self.work / name
        subprocess.run(["gcc-13", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-no-pie", "-fsanitize=address,undefined,leak", "-fno-sanitize-recover=all",
                        "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                        "-Iport-z5ii", "-I", self.work, "-I", sdk/"include", "-I", sdk/"src",
                        *(sdk/"src"/(src+".c") for src in sources.split()),
                        "tests/"+name+".c", *extra, "-o", out], cwd=ROOT, check=True)
        subprocess.run([out], check=True)

    def test_m4_start(self):
        self.sanitize("m4_start", "", "-DZ5_M4=1", "-DZ5_M3_SD=1")

    def test_guard(self):
        self.sanitize("m2_base_guard", "memory nvm_virtual_codec", "port-z5ii/z5_safe_format_vnvm.c")

    def test_catalog_and_menu(self):
        self.compile_menu(False)

    def test_dynamic_menu(self):
        self.compile_menu(True)

    def test_dynamic_ext(self):
        self.sanitize("dynamic_power", "", "-DZ5_DYNAMIC=1", "port-z5ii/z5_power_status.c")

    def test_full_menu(self):
        self.compile_menu(True, True)

    def test_community_menu(self):
        self.compile_menu(True, True, True)

    def compile_menu(self, dynamic, full=False, community=False):
        # Compile the actual pure routines without dereferencing target GUI addresses.
        port = ROOT / "port-z5ii"
        menu = (port/"m2_menu.c").read_text()
        catalog = (port/"m2_catalog.h").read_text()
        core = (port/"port.c").read_text()

        def section(s, begin, end):
            return s[s.index(begin):s.index(end, s.index(begin))]

        (self.work/"ui_profile.h").write_text("#define ZUI_STOCK_TEXT_COUNT 3015\n"
                                               "#define ZUI_STOCK_LANGUAGE_COUNT 29\n"
                                               "#define ZUI_SETUP_STOCK_ROW_COUNT 51\n")
        # Include both sides of the conditional when projecting the
        # legacy power refresher. These builds never define Z5_WAVE1.
        refresh='#ifdef Z5_WAVE1\n#include "v050/wave_menu.h"'
        (self.work/"base_functions.h").write_text(
            "#define Z5_FK_DIGEST " + build.initializer(build.FK_SHA) + "\n"
            "#define Z5_HELLO_DIGEST " + build.initializer(build.M1_HELLO_SHA) + "\n" +
            section(core, "static int equal(", "#ifdef Z5_DYNAMIC") +
            catalog[:catalog.index("static FxResult scan(")] +
            section(menu, "enum {", "static _Atomic uint32_t cancelled") +
            "volatile Z5MenuLog *z5_ui;\n_Atomic uint32_t z5_metrics[Z5_MODULES][4];\n" +
            section(menu, "FxResult z5_register(", "void z5_scene_frame(") +
            section(menu, "void z5_input_consumed(" if dynamic else "static void label(",
                    "static unsigned append(" if dynamic else "static void text(") +
            section(menu, "static unsigned append(", refresh) +
            (section(menu, refresh, "static FxResult text_resources(")
             if community else "") +
            section(menu, "static void blur(", "static uint32_t closed(") +
            section(menu, "static void row_label(", "#ifdef Z5_M3_SD\n#if defined(Z5_M4) || defined(Z5_V050)") +
            section(menu, "static FxResult route(", "static uint32_t activate("))
        self.sanitize("m2_base_menu", "platform platform_bindings platform_ui_store platform_ui_events "
                      "platform_ui_snapshot binding_store memory services native_call slot_pool "
                      "card_payload module sha256", "port-z5ii/z5_slim_menu_text.c",
                      *(["-DZ5_DYNAMIC=1"] if dynamic else []), *(["-DZ5_M2_FULL=1"] if full else []),
                      *(["-DZ5_M3_SD=1", "port-z5ii/z5_power_status.c"] if community else []))
