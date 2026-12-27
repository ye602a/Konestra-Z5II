# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Synthetic, offline tests. No card or USB connection required."""
import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import zlib

from host import konestra_card_tool as tool


def write(path, data=b""):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return path


def fixture(block=0x4f, generation=9, size=16, erased=False):
    target = bytes.fromhex("d6280b2678ec68883189520ebfb24e03f1371a5b44303c015d9ae5a5d556c44c")
    payload = b"" if erased else b"x" * size
    head = b"FNVM" + struct.pack("<III", 1, 72, int(erased)) + target
    head += struct.pack("<QII", generation, block, len(payload))
    return head + struct.pack("<II", zlib.crc32(head + payload), 0) + payload


def snapshot():
    return {"format": "fx10_v1", "flags": 29, "seq_begin": 42, "seq_end": 42,
            "snapshot_consistent": True, "mount_ready": 1, "pool0_valid": True,
            "pool0_tail_free_bytes": 9980000, "slim_menu_active": True,
            "control": {"gate": 42, "stage": 8, "result": 0,
                        "gate_flags": ["ATTACHED", "READY", "COMMITTED"]},
            "sessions": [None, None], "menu": {"publication": 5, "task_error": 0, "paint_error": 0},
            "port_trace": {"result": 0, "fault": 0}}


class CardTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        self.build = self.base / "build"
        self.card = self.base / "card"
        self.card.mkdir()
        self.records = self.card / "FENESTRA/NVM/D6280B"
        self.args = ["deploy", self.build, self.card]
        write(self.build / "FENESTRA/BOOT.BIN", b"demo boot")
        write(self.build / "FENESTRA/PORTS/P_D6280B.BIN", b"demo port")
        write(self.build / "FENESTRA/fk754.wlm", b"m" * 128)
        write(self.build / "FENESTRA/PLUGINS/hello.wlm", b"t" * 512)

    def cli(self, *argv, rc=0):
        stream = io.StringIO()
        with contextlib.redirect_stdout(stream), contextlib.redirect_stderr(stream):
            result = tool.main([str(a) for a in argv])
        self.assertEqual(result, rc, stream.getvalue())
        return stream.getvalue()

    def test_in_camera_markers(self):
        self.cli(*self.args)
        write(self.card / tool.VNVM)
        write(self.card / "SAFE.FLG")
        result = self.cli("inspect-card", self.card)
        self.assertIn("SAFE markers: 1/8", result)
        self.assertIn("VNVM.ON: requested", result)
        self.assertIn("SAFE.FLG present", result)

    def diag(self, obj, rc=0):
        path = write(self.base / "fx.json", json.dumps(obj).encode())
        return self.cli("diagnose-json", path, rc=rc)

    def test_vnvm_floors(self):
        from host.fx10_diag import FULL_FIELDS
        doc = snapshot()
        doc["m2_full"] = dict.fromkeys(FULL_FIELDS, 0)
        doc["m2_full"]["features"] = 3
        for profile, floor in (("m2-full", 7340032), ("m3-sd", 7864320)):
            for delta in (-1, 0, 1):
                doc["pool0_tail_free_bytes"] = floor + delta
                path = write(self.base / "fx.json", json.dumps(doc).encode())
                out = self.cli("diagnose-json", path, "--profile", profile, rc=int(delta < 0))
                self.assertIn(f"applied floor {floor}", out)
        doc["pool0_tail_free_bytes"] = 7600000
        self.diag(doc, rc=1)
        doc["m2_full"]["features"] = 1
        doc["pool0_tail_free_bytes"] = 8000000
        self.diag(doc, rc=1)

    def test_rc21_full(self):
        from host.fx10_diag import FULL_FIELDS, POWER_FIELDS
        doc = snapshot()
        doc["m2_full"] = dict.fromkeys(FULL_FIELDS, 0)
        doc["m2_full"].update(features=3, phase=1)
        doc["power_raw"] = dict.fromkeys(POWER_FIELDS, 0)
        out = self.diag(doc)
        self.assertIn("VNVM=on", out)
        self.assertNotIn("VNVM runtime unknown", out)
        self.assertIn("usb_charge_state=0", out)
        doc["power_raw"]["valid"] = 256
        self.diag(doc, rc=2)
        del doc["power_raw"]
        doc["m2_full"]["errors"] = 1
        self.assertIn("guard", self.diag(doc, rc=1))

    def test_inspect_all_flags_read_only(self):
        for folder in ("", "FENESTRA", "FWEXT", "FURRYKON"):
            for marker in ("SAFE.FLG", "safe.flag"):
                write(self.card / folder / marker, b"hold")
        write(self.card / "FENESTRA/vnvm.on")
        write(self.card / "FENESTRA/PLUGINS/hello.wlm")
        write(self.records / "b_4f.0", fixture())
        before = self.tree()
        with patch.object(tool, "filesystem", return_value="FAT32"):
            out = self.cli("inspect-card", self.card)
        for message in ("8/8", "FAT32", "requested", "hello.wlm", "CRC32=", "generation=9"):
            self.assertIn(message, out)
        self.assertEqual(before, self.tree())

    def tree(self):
        return {p.relative_to(self.card): p.read_bytes()
                for p in self.card.rglob("*") if p.is_file()}

    def test_empty_card(self):
        self.assertIn("0/8", self.cli("inspect-card", self.card))
        self.assertIn("No FNVM", self.cli("verify-nvm", self.card))
        self.assertEqual(list(self.card.iterdir()), [])

    def test_allowlist_and_copy_hash(self):
        for rel in ("DCIM/PHOTO.RAW", "FENESTRA/NVM/D6280B/B_07.0",
                    "FENESTRA/SAFE.FLAG", "FWEXT/SAFE.FLG", "FURRYKON/Z5II.REQ",
                    "FENESTRA/VNVM.ON", "FENESTRA/old.wlm"):
            write(self.card / rel, b"keep")
            write(self.build / rel, b"ignore")
        write(self.build / "FENESTRA/DCIM/extra.wlm")
        write(self.build / "FENESTRA/SAFE.FLG")
        before = self.tree()
        out = self.cli(*self.args, "--module", "fk754.wlm")
        self.assertEqual(out.count("Verified SHA-256"), 3)
        expected = before.copy()
        for rel in (tool.BOOT, tool.PORT, "FENESTRA/fk754.wlm"):
            data = (self.build / rel).read_bytes()
            self.assertIn(hashlib.sha256(data).hexdigest(), out)
            expected[Path(rel)] = data
        self.assertEqual(expected, self.tree())

    def test_switches(self):
        old = write(self.card / "FWEXT/safe.flag", b"old")
        self.cli(*self.args, "--enable-vnvm", "--safe-flag")
        self.assertTrue((self.card / "SAFE.FLG").exists())
        self.assertTrue((self.card / tool.VNVM).exists())
        self.assertTrue((self.card / "FENESTRA/PLUGINS/hello.wlm").exists())
        self.assertEqual(old.read_bytes(), b"old")
        self.cli(*self.args, "--disable-vnvm", "--remove-safe-flag")
        self.assertFalse(any(p.exists() for p in (old, self.card / "SAFE.FLG", self.card / tool.VNVM)))

    def test_all_eight_removal_explicit_only(self):
        paths = [write(self.card / rel, b"hold") for rel in tool.FLAGS]
        self.cli(*self.args, "--safe-flag")
        self.assertTrue(all(p.read_bytes() == b"hold" for p in paths))
        self.cli(*self.args, "--remove-safe-flag")
        self.assertFalse(any(p.exists() for p in paths))

    def test_conflicts(self):
        for switches in (("--enable-vnvm", "--disable-vnvm"), ("--safe-flag", "--remove-safe-flag")):
            with self.assertRaises(SystemExit) as exc:
                self.cli(*self.args, *switches)
            self.assertEqual(exc.exception.code, 2)
        self.assertFalse(self.tree())

    def test_manifest(self):
        files = {p.relative_to(self.build).as_posix(): {
            "bytes": p.stat().st_size, "sha256": hashlib.sha256(p.read_bytes()).hexdigest()}
                 for p in self.build.rglob("*") if p.is_file()}
        write(self.build / "manifest.json", json.dumps({"files": files}).encode())
        self.cli(*self.args)
        before = self.tree()
        write(self.build / tool.BOOT, b"changed")
        self.assertIn("Manifest mismatch", self.cli(*self.args, rc=2))
        self.assertEqual(self.tree(), before)

    def test_preflight(self):
        self.cli(*self.args, "--module", "../other.wlm", rc=2)
        self.cli(*self.args, "--module", "none.wlm", rc=2)
        (self.build / tool.PORT).unlink()
        self.cli(*self.args, rc=2)
        self.assertFalse(self.tree())

    def test_duplicate_or_invalid_module(self):
        nested = write(self.build / "FENESTRA/PLUGINS/fk754.wlm", bytes(128))
        self.cli(*self.args, rc=2)
        nested.unlink()
        write(self.build / "FENESTRA/fk754.wlm", bytes(127))
        self.cli(*self.args, rc=2)
        self.assertFalse(self.tree())

    def test_card_root_guards(self):
        for name in ("DCIM", "dcim/sub", "FENESTRA/NVM", "NVM", "FWEXT"):
            folder = self.card / name
            folder.mkdir(parents=True, exist_ok=True)
            self.cli("deploy", self.build, folder, rc=2)
        self.cli("deploy", self.build, self.build, rc=2)
        self.cli("deploy", self.build, self.card / "DCIM/..", rc=2)
        self.assertFalse(self.tree())

    def test_link_guard(self):
        victim = write(self.card / "DCIM/BOOT.BIN", b"keep")
        link = self.card / "FENESTRA"
        try:
            link.symlink_to(victim.parent, target_is_directory=True)
        except OSError:
            # Restricted Windows accounts cannot create symlinks. Simulate a junction.
            link.mkdir()
            real = Path.lstat

            def fake(path):
                if path == link:
                    class Junction:
                        st_file_attributes = 0x400
                        st_reparse_tag = 0xa0000003
                    return Junction()
                return real(path)
            with patch.object(Path, "lstat", fake):
                self.assertIn("Link refused", self.cli(*self.args, rc=2))
        else:
            self.cli(*self.args, rc=2)
            link.unlink()
        self.assertEqual(victim.read_bytes(), b"keep")

    def test_stage_failure_preserves_existing(self):
        write(self.card / tool.BOOT, b"old")
        write(self.card / "SAFE.FLAG")
        before = self.tree()
        with patch.object(os, "fsync", side_effect=OSError("simulated full card")):
            self.cli(*self.args, "--remove-safe-flag", rc=2)
        self.assertEqual(before, self.tree())

    def test_bad_readback_keeps_safe(self):
        marker = write(self.card / "SAFE.FLG")
        original = tool.digest
        with patch.object(tool, "digest", side_effect=lambda p: (
                "bad" if p == self.card / tool.PORT else original(p))):
            self.assertIn("Card SHA-256 mismatch", self.cli(*self.args, "--remove-safe-flag", rc=2))
        self.assertTrue(marker.exists())
        self.assertFalse((self.card / tool.BOOT).exists())
        self.assertFalse(list(self.card.rglob("*.tmp")))

    def test_record_header_independent_of_crc(self):
        for offset, msg in ((16, "wrong target"), (56, "block ID"), (12, "flags"), (68, "reserved")):
            forged = bytearray(fixture())
            forged[offset] = 2
            struct.pack_into("<I", forged, 64, zlib.crc32(forged[:64] + forged[72:]))
            write(self.records / "B_4F.0", forged)
            self.assertIn(msg, self.cli("verify-nvm", self.card, rc=1))

    def test_reject_oversize_module(self):
        write(self.build / "FENESTRA/hello2.wlm", b"z" * 65537)
        self.cli(*self.args, rc=2)
        self.assertFalse(self.tree())

    def test_m3_module_limit(self):
        name = "FENESTRA/large.wlm"
        for size in (1024 * 1024, 1024 * 1024 + 1):
            write(self.build / name, b"z" * size)
            files = {p.relative_to(self.build).as_posix(): {
                "bytes": p.stat().st_size, "sha256": hashlib.sha256(p.read_bytes()).hexdigest()}
                     for p in (self.build / "FENESTRA").rglob("*") if p.is_file()}
            write(self.build / "manifest.json", json.dumps({"m1_profile": "m3-sd", "files": files}).encode())
            self.cli(*self.args, rc=0 if size == 1024 * 1024 else 2)
            self.assertEqual((self.card / name).stat().st_size, 1024 * 1024)

    def test_all_blocks(self):
        sizes = [32780, 53740, 80748, 80748, 99896, 144692, 64112, 16, 75652, 202736]
        for block, size in zip([7, 13, 14, 15, 16, 17, 76, 79, 85, 87], sizes):
            write(self.records / "B_{:02X}.0".format(block), fixture(block, size=size))
        self.assertEqual(self.cli("verify-nvm", self.card).count("active generation="), 10)

    def test_erased_64bit_and_tie(self):
        write(self.records / "B_4F.0", fixture(generation=2**32))
        write(self.records / "B_4F.1", fixture(generation=2**32 + 1, erased=True))
        self.assertIn("active generation=4294967297 slot=.1 erased", self.cli("verify-nvm", self.card))
        write(self.records / "B_4F.0", fixture(generation=2**32 + 1))
        self.assertIn("slot=.0 data", self.cli("verify-nvm", self.card))

    def test_corruption_and_fallback(self):
        data = fixture()
        write(self.records / "B_4F.0", fixture(generation=1))
        for i in (0, 4, 8, 12, 16, 48, 56, 60, 64, 68, 72, 87):
            bad = bytearray(data)
            bad[i] ^= 0x80
            write(self.records / "B_4F.1", bad)
            out = self.cli("verify-nvm", self.card, rc=1)
            self.assertIn("INVALID", out)
            self.assertIn("active generation=1 slot=.0", out)
        self.assertIn("CRC32 mismatch", self.cli("inspect-card", self.card, rc=1))

    def test_wrong_length_and_names(self):
        for data in (fixture(size=17), fixture(generation=0), fixture()[:65], fixture() + b"x"):
            write(self.records / "B_4F.1", data)
            self.assertIn("NO VALID SLOT", self.cli("verify-nvm", self.card, rc=1))
        write(self.records / "B_00.0", fixture())
        write(self.records / "B_4F.2", fixture())
        self.assertEqual(self.cli("verify-nvm", self.card, rc=1).count("INVALID"), 3)

    def test_healthy_fx10(self):
        out = self.diag({"ok": True, "snapshot": snapshot()})
        for text in ("+1853536", "7340032", "COMMITTED", "active", "VNVM runtime unknown"):
            self.assertIn(text, out)

    def test_fx10_faults(self):
        snap = snapshot()
        snap.update(pool0_tail_free_bytes=7000000, slim_menu_active=False, flags=21)
        snap["control"]["gate"] |= 64
        snap["control"]["gate_flags"].append("ROLLBACK_FAILED")
        snap["sessions"][1] = dict(faults=3, status=1, context_errors=1, interrupted=0, result=0)
        out = self.diag(snap, rc=1)
        for text in ("-1126464", "ROLLBACK_FAILED", "faults 3", "inactive", "Stop testing"):
            self.assertIn(text, out)

    def test_fx10_invalid(self):
        self.diag({"ok": False, "status": "device_busy"}, rc=1)
        self.diag(dict(snapshot(), seq_end=43), rc=1)
        self.diag(dict(snapshot(), flags=0), rc=2)
        self.diag({"format": "raw_control_page", "sessions": []}, rc=1)
        self.diag(dict(snapshot(), sessions=[True]), rc=2)
        self.diag({}, rc=2)
        self.cli("diagnose-json", write(self.base / "bad.json", b"{"), rc=2)


if __name__ == "__main__":
    unittest.main()
