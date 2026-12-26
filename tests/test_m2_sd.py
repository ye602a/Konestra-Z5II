"""Host checks for the SD-only M2 Port."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / name) for name in ("host", "emulation")]
import build
from deps import stage
import m2_sd


class TestM2(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("Z5II_P0"), "requires private C 1.20 input")
    def test_power_preimages(self):
        eg = bytearray(build.verify.read_eg(Path(os.environ["Z5II_P0"])))
        build.check_power(eg)
        for address in build.POWER_PREIMAGES:
            pos = address - build.verify.BASE + 15
            eg[pos] ^= 1
            with self.assertRaisesRegex(ValueError, "power entry"):
                build.check_power(eg)
            eg[pos] ^= 1

    def test_reject_wrong_module(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "fk754.wlm"
            for size in (7540, 7776, 7777):
                path.write_bytes(bytes(size))
                with self.assertRaises(ValueError):
                    build.read_fk(path)

    def test_model(self):
        blob = m2_sd.synthetic()
        self.assertEqual(len(blob), 1540614)
        self.assertEqual(struct.unpack_from("<4s8I", blob),
                         (b"Z8M1", 1, 4, 0, len(blob)-64, zlib.crc32(blob[64:]), 0, 176, 754))
        self.assertEqual(blob[36:60], bytes(24))
        self.assertEqual(struct.unpack_from("<I", blob, 60)[0], zlib.crc32(blob[:60]))
        self.assertFalse(any(blob[64:]))

    def test_sd_isolation(self):
        for options in (["--m1"], ["--menu"], ["--m1-profile", "m1-core"],
                        ["--out", "build/m1"], ["--out", "build/ui"], ["--out", "build"]):
            result = subprocess.run([sys.executable, "-B", "host/build.py", "--m2-sd",
                                     "--p0", "unused", *options], cwd=ROOT, capture_output=True)
            self.assertEqual(result.returncode, 2, result.stderr)

    def test_sanitized_power(self):
        # Compile the actual static routines without the AArch64-only task/GUI calls.
        def function(name, signature):
            source = (ROOT / "port-z5ii" / name).read_text()
            start = source.index(signature)
            return source[start:source.index("\n}", start)+2] + "\n"

        with tempfile.TemporaryDirectory() as tmp:
            private = Path(tmp)
            session = (ROOT / "port-z5ii/session.c").read_text()
            start = session.index("    {Z5_POWER_SERVICE,")
            binding = session[start:session.index("#endif", start)]
            (private / "m2_functions.h").write_text(
                function("session.c", "static int same(") +
                "static const FxNamedBinding power_binding[] = {\n" + binding + "};\n" +
                session[session.index("#define FILE_OPS"):session.index("static FxResult stop(")] +
                function("session.c", "static uint32_t classify_log(") +
                function("menu.c", "static void z5_slim_text_hook(") +
                function("menu.c", "static int update_power("))
            stage("wl", "revision", private / "sdk")
            sdk = private / "sdk/src"
            sources = "platform platform_bindings platform_ui_store platform_ui_events platform_ui_snapshot " \
                      "binding_store memory services native_call slot_pool"
            exe = private / "test"
            subprocess.run(["gcc", "-std=c11", "-O1", "-g", "-no-pie", "-Wall", "-Wextra", "-Werror",
                            "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-DZ5_M2_SD=1",
                            "-Iport-z5ii", "-I", private / "sdk/include", "-I", private,
                            "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                            *(sdk / (name + ".c") for name in sources.split()),
                            "tests/m2_sanitize.c", "port-z5ii/z5_power_status.c",
                            "port-z5ii/z5_slim_menu_text.c", "-o", exe], cwd=ROOT, check=True)
            subprocess.run([exe], check=True)
