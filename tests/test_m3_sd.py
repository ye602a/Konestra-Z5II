# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""M3 portable service and power reference tests. No native VFS calls."""
import os
import json
from unittest.mock import patch
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "host"))
from deps import stage
import build
import m3_sd


class CommunityTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.work = Path(tmp.name)
        for name in ("wl", "m6"):
            stage(name, "revision", cls.work / name)
        (cls.work / "bindings.h").write_text("#include <stdlib.h>\n#define Z5_FREE free\n"
                                             "void *z5_general(unsigned,unsigned);\n")

    def sanitize(self, name, *extra):
        wl = self.work / "wl"
        m6 = self.work / "m6/src/platform/z63_c201/module_services"
        exe = self.work / name
        subprocess.run(["gcc-13", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-no-pie", "-fsanitize=address,undefined,leak", "-fno-sanitize-recover=all",
                        "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                        "-DZ5_M3_SD", "-DZ5_DYNAMIC", "-DZ5_M2_FULL", "-Iport-z5ii", "-I", self.work,
                        "-I", wl / "include", "-I", wl / "src", "-I", m6 / "port_abi", "-I", m6 / "core",
                        "port-z5ii/m3_private_files.c", "port-z5ii/m3_power_status_compat.c",
                        f"tests/{name}.c", *extra, "-o", exe], cwd=ROOT, check=True)
        subprocess.run([exe], check=True, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=1"))

    def test_worker_table_and_report(self):
        session = (ROOT / "port-z5ii/session.c").read_text()
        start = session.index("typedef struct {\n    FxPortModuleSession *session;")
        end = session.index("} Worker;", start) + len("} Worker;")
        (self.work / "worker_layout.h").write_text(session[start:end])
        self.sanitize("test_m3_diet", "-DZ5_M1", "-DZ5_M2_SD", "-DZ5_M2_BASE")

    def test_core_gates(self):
        import m3_core
        import struct
        image = bytearray(1024)
        struct.pack_into("<QII", image, 136, 144, 3, 192)
        struct.pack_into("<4Q", image, 296, 336, 448, 608, 704)
        relocs = [136, 296, 304, 312, 320]
        m3_core.verify_port(image, len(image), relocs)
        for off in (336, 607, 700, 775):
            image[off] = 1
            with self.assertRaises(ValueError):
                m3_core.verify_port(image, len(image), relocs)
            image[off] = 0
        with self.assertRaises(ValueError):
            m3_core.verify_port(image, len(image), relocs+[448])
        with self.assertRaises(ValueError):
            m3_core.verify_link({}, ["fx_core_ptp"])
        with self.assertRaises(ValueError):
            m3_core.checked(self.work / "wl" / m3_core.SOURCE, "wrong")

    def test_scene_snapshots(self):
        self.sanitize("test_m3_display", "-pthread", self.work / "wl/src/scene.c", self.work / "wl/src/memory.c")

    def test_rc21_replay(self):
        recipe = {"hooks": [1]}
        with patch.multiple(build, RC21_FRAGMENT=build.sha(b"frag"),
                            RC21_RECIPE=build.sha(build.as_json(recipe)), RC21=build.sha(b"rc")), \
             patch("build_m1_zplugin.build_m1_loader_zplugin", return_value=(b"rc", {})) as replay:
            build.verify_rc21(None, b"frag", recipe)
            replay.assert_called_once_with(None, b"frag", recipe, "m2-full")
            with self.assertRaises(ValueError):
                build.verify_rc21(None, b"x", recipe)
            with self.assertRaises(ValueError):
                build.verify_rc21(None, b"frag", {})
            replay.return_value = b"other", {}
            with self.assertRaises(ValueError):
                build.verify_rc21(None, b"frag", recipe)

    def test_metadata_and_output(self):
        with patch("subprocess.check_output", return_value="Ubuntu clang version 24.0.2 (test)\n"):
            self.assertEqual(build.compiler_id(), "clang-24.0.2")
        with patch("subprocess.check_output", return_value="unknown\n"):
            with self.assertRaises(ValueError):
                build.compiler_id()
        self.assertEqual(build.m3_output(None), build.OUT / "m3-sd")
        custom = build.OUT / "custom" / "sd"
        self.assertEqual(build.m3_output(custom), custom)
        for path in (build.OUT, build.OUT / "../outside", build.OUT / "M2-Full/sub", build.OUT / "m1"):
            with self.assertRaises(ValueError):
                build.m3_output(path)

    def test_sd_profile(self):
        folder = ROOT / "build/m3-sd"
        if not (folder / "manifest.json").exists():
            self.skipTest("optional private SD build")
        manifest = json.loads((folder / "manifest.json").read_bytes())
        self.assertEqual(manifest["base_plugin_sha256"], build.RC21)
        self.assertEqual(manifest["sd_modules"]["accepted_headers"], [2, 3])
        self.assertEqual(manifest["sd_modules"]["boot_marker"], "FENESTRA/B_D6280B.FLG")
        self.assertTrue(manifest["sd_only"] and manifest["hardware_target"])
        self.assertNotIn(bytes.fromhex("cbf27bf8727fb2e2bda041e8fa33becfa38e146ad2359be0edba7612c2c34df7"),
                         (folder / "FENESTRA/PORTS/P_D6280B.BIN").read_bytes())
        self.assertEqual(manifest["nor_units"], [])
        self.assertEqual(build.sha((folder / "qemu/loader.fragment").read_bytes()), build.RC21_FRAGMENT)
        self.assertEqual(build.sha((folder / "qemu/recipe.json").read_bytes()), build.RC21_RECIPE)
        self.assertFalse(list(folder.rglob("*.zplugin")))
        self.assertEqual({name for name in manifest["files"] if name.startswith("FENESTRA/")},
                         {"FENESTRA/BOOT.BIN", "FENESTRA/PORTS/P_D6280B.BIN"})
        for name, entry in manifest["files"].items():
            self.assertEqual(build.sha((folder / name).read_bytes()), entry["sha256"])

    def test_files_and_power(self):
        self.sanitize("test_m3_modules", "-DM3_COMPARE_POWER",
                      self.work / "m6/src/platform/z63_c201/module_services/core/power_status.c")

    def test_sd_layout(self):
        self.sanitize("test_m3_layout", self.work / "wl/src/exec.c")

    def supervisor(self):
        m3_sd.project(self.work, ROOT / "port-z5ii", False)
        return (self.work / "sd_full.c").read_text()

    def test_settings(self):
        src = self.supervisor()
        self.work.joinpath("settings.h").write_text(
            src[src.index("static bool live("):src.index("static int32_t private_open(")] +
            src[src.index("static _Atomic unsigned settings;"):src.index("#endif\n\nstatic void flush_task")])
        self.sanitize("test_m3_settings", "port-z5ii/z5_safe_format_vnvm_v2.c")

    def test_services(self):
        # Exercise the production adapters with native entrypoints replaced
        # by deterministic host callbacks. No camera addresses run on host.
        full = self.supervisor()
        worker = (ROOT / "port-z5ii/session.c").read_text()

        def block(text, begin, end):
            start = text.index(begin)
            return text[start:text.index(end, start)]

        (self.work / "native.h").write_text(
            block(full, "static bool live(", "static uint32_t private_read") +
            block(full, "FxResult z5_icon_resource(", "\n}\n") + "\n}\n" +
            block(worker, "static FxResult stop_worker(", "#endif") +
            "static unsigned deadline(unsigned index) { unsigned wait_ticks;\n" +
            block(worker, "    wait_ticks = z5_packages[index]", "#elif") + "return wait_ticks; }\n" +
            "static FxResult pacing(Worker *w) {\n" +
            block(worker, "    FxResult delay=FX_OK;", "    z5_trace_epoch(1);") + "return delay; }\n" +
            block((ROOT / "port-z5ii/m3_scene_mailbox.h").read_text(), "static bool scene_progress", "#endif") +
            "static FxResult miss_loop(FxResult r,bool mismatch) { unsigned stalled=0; FxServiceRequest q={0}; "
            "Worker sample={.output_mismatch=mismatch}, *w=&sample; for (unsigned i=0;i<512;i++) {\n" +
            block(worker, "        if (r==FX_OK || scene_progress", "        if (r==FX_ARGUMENT") +
            "} return FX_OK; }\n" +
            "static FxResult scene_pace(FxResult r,bool submit) { Worker fake={.scene_submit=submit}, *w=&fake; "
            "FxServiceRequest q={.operation=FX_S_PLATFORM,.arg={FX_BIND_CALL}}; unsigned n=1; do {\n" +
            block(worker, "        if (q.operation==FX_S_PLATFORM && q.arg[0]==FX_BIND_CALL &&",
                  "        if (q.operation==FX_S_LIFECYCLE") +
            "} while(0); return n ? FX_EMPTY : FX_OK; }\n" +
            "static void start_power(void) {\n" +
            block(full, "    z5_power_cache_init(", "#endif") + "}\n" +
            "static void tick_power(bool drain) {\n" +
            block(full, "        if (!drain && now_ms()-last_power", "#endif") + "}\n")

        self.sanitize("test_m3_services", "port-z5ii/m3_services.c", "port-z5ii/z5_power_status.c",
                      "port-z5ii/z5_safe_format_vnvm_v2.c",
                      self.work / "wl/src/memory.c", self.work / "wl/src/services.c")
