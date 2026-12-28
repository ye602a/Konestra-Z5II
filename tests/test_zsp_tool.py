"""Regression + independent adversarial checks. Run from the deliverable root."""
import contextlib
from hashlib import sha256
import io
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"host"))
from zsp_vectors import fixture, z8
import zsp_pack_tool as z


class Packs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temp.cleanup)
        cls.root = fixture(cls.temp.name)
        cls.path = cls.root/"FENESTRA/SUBJECT/S01.ZSP"
        cls.full = cls.path.read_bytes()
        cls.lite = cls.path.with_name("S02.ZSP").read_bytes()
        cls.refs = z.references()
        cls.info, cls.parts = z.parse(cls.full, cls.refs)

    def changed(self, tag, data):
        return z.assemble([(k, data if k == tag else v) for k, v in self.parts.items()], 7)

    def invalid(self, blob):
        with self.assertRaises((ValueError, zlib.error)):
            z.parse(blob, self.refs)

    def cli(self, *args):
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            self.assertEqual(z.main(list(map(str, args))), 0)
        return json.loads(buf.getvalue())

    def test_geometry(self):
        self.assertEqual(len(list(z.spans())), 5658)
        self.assertEqual(sum(b-a for a, b, _ in z.spans()), 1428744)
        self.assertEqual(sum(c-b for _, b, c in z.spans()), 111806)

    def test_inspect_verify(self):
        self.assertEqual(self.cli("inspect", self.path)["en"], "Suit V4")
        self.assertEqual(self.cli("verify", self.path)["sha256"], sha256(self.full).hexdigest())
        self.assertEqual(self.info["zh"], "兽装V4")
        self.assertEqual(self.info["key"], (self.root/z.CFG).read_bytes()[8:40].hex())

    def test_exact_interchange(self):
        self.assertEqual(self.parts[11], (self.root/z.LEGACY).read_bytes()[64:])
        self.assertEqual(self.parts[5], (self.root/"RANK754.BIN").read_bytes())
        self.assertEqual(self.parts[6], b"\x01\x20"+bytes(199))
        for tag in z.ICONS:
            self.assertEqual(self.parts[tag], (self.root/"ICONS"/f"{tag:X}.PNG").read_bytes())
        self.assertEqual(z.assemble(list(self.parts.items()), 7, 4), self.full)

    def test_eight_flag_combinations(self):
        for flags in range(8):
            items = [(k, self.parts[k]) for k in (1, 2, 3)]
            if flags & 4:
                items.append((4, z.af_bytes({}, flags & 1)))
            if flags & 1:
                items.extend((k, self.parts[k]) for k in (5, 6))
            if flags & 2:
                items.extend((k, self.parts[k]) for k in z.ICONS)
            items.append((11, self.parts[11]))
            info, _ = z.parse(z.assemble(items, flags), self.refs)
            self.assertEqual(info["flags"], flags)
            self.assertEqual(info["af"]["rank_mode"], flags & 1)

    def test_bounds(self):
        for blob in (b"", self.full[:63], self.full[:-1], self.full+b"X", bytes(z.MAX+1)):
            self.invalid(blob)

    def test_sealed_header(self):
        for off in (0, 4, 6, 8, 15, 16, 24, 56, 60, len(self.full)-1):
            blob = bytearray(self.full)
            blob[off] ^= 1
            if off < 60:
                struct.pack_into("<I", blob, 60, z.crc(blob[:60]))
            self.invalid(blob)

    def test_tlv(self):
        items = list(self.parts.items())
        for v in (items[:-1], items+items[-1:], items[::-1], [(99, b"x")]+items[1:]):
            self.invalid(z.assemble(v, 7))
        self.invalid(self.changed(1, b""))
        self.invalid(self.changed(3, b"x"*34))
        self.invalid(self.changed(5, bytes(100)))

    def test_names(self):
        for k, v in ((1, b"A"), (1, b"../evil"), (2, b"a\0b"), (2, b"\x80"),
                     (3, b"x"*12), (3, b"\xed\xa0\x80"), (3, b"\xc0\x80"), (3, "原\u202e".encode())):
            self.invalid(self.changed(k, v))

    def test_graph(self):
        for i in (0, 57, z.MODEL-1):
            body = bytearray(self.parts[11])
            body[i] ^= 1
            self.invalid(self.changed(11, body))

    def test_fp16(self):
        for x in (0x7e01, 0x7c00, 0xfc00, 0x8001, 1):
            body = bytearray(self.parts[11])
            struct.pack_into("<H", body, 58, x)
            self.invalid(self.changed(11, body))
        z.validate_model(bytes(z.MODEL), self.refs[0])

    def test_rank(self):
        for i, x in ((0, 1), (24, 0x7f800000), (48024, 0xbf800000), (48028, 0x40000000),
                     (48032, 0x7fc00001), (48064, 1)):
            rank = bytearray(self.parts[5])
            struct.pack_into("<I", rank, i, x)
            self.invalid(self.changed(5, rank))
        self.invalid(self.changed(6, bytes(201)))
        self.invalid(self.changed(6, b"\x01\x20"+bytes(198)+b"\x01"))

    def test_af(self):
        for d in ({"min_eye_px": 0}, {"parts": 7}, {"parts": 9}, {"parts": 2**18},
                  {"scene": -1}, {"style": 4}, {"options": 16}, {"bh02d_enable": 1},
                  {"script": "no"}, {"rank_mode": 0}, {"min_eye_px": True}):
            with self.assertRaises(ValueError):
                z.af_bytes(d, True)
        with self.assertRaises(ValueError):
            json.loads('{"x":1,"x":2}', object_pairs_hook=z.unique)
        self.invalid(self.changed(4, b"\x02\x02\x01"+bytes(9)))

    def test_png_normalize(self):
        tag = 0x1693
        w, h = z.ICONS[tag]
        raw = b"".join(bytes([i % 5])+bytes(w) for i in range(h))
        stream = zlib.compress(raw)
        data = (self.parts[tag][:33] + z.chunk(b"IDAT", stream[:4]) + z.chunk(b"IDAT", stream[4:])
                + z.chunk(b"IEND", b""))
        self.assertEqual(z.normalize(tag, data), z.png(tag, bytes(w*h)))
        self.invalid(self.changed(tag, data))

    def test_png_rejection(self):
        p = self.parts[0x1693]
        for blob in (p[:-1], p+b"X", p[:30]+b"\x00"+p[31:], self.parts[0x169f],
                     p[:33]+z.chunk(b"IDAT",zlib.compress(bytes(100000)))+p[-12:],
                     p[:33]+z.chunk(b"acTL",bytes(8))+p[33:]):
            with self.assertRaises((ValueError, zlib.error)):
                z.normalize(0x1693, blob)

    def test_legacy(self):
        for body in (self.parts[11], z.parse(self.lite, self.refs)[1][11]):
            data = z8(body)
            self.assertEqual(z.read_z8(data, self.refs[0]), body)
            for off in (0, 8, 28, 32, 50, 60, 64):
                bad = bytearray(data)
                bad[off] ^= 1
                if off < 60:
                    struct.pack_into("<I", bad, 60, z.crc(bad[:60]))
                with self.assertRaises(ValueError):
                    z.read_z8(bad, self.refs[0])

    def test_pins(self):
        with self.assertRaises(ValueError):
            z.references(self.root/"ALT.BIN")
        with self.assertRaises(ValueError):
            z.references(None, self.root/"RANK754.BIN")
        with self.assertRaises(ValueError):
            z.validate_rank(self.parts[5], None)

    def card(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        (root/"FENESTRA/SUBJECT").mkdir(parents=True)
        (root/"FURRYKON").mkdir()
        return root

    def test_dual_priority(self):
        root = self.card()
        (root/"FWEXT").mkdir()
        (root/z.LEGACY).write_bytes((self.root/z.LEGACY).read_bytes())
        (root/z.REQ).write_bytes(b"3")
        self.assertEqual(self.cli("list-card", root)["boot"], "legacy-candidate")
        self.assertEqual(self.cli("select", root, 0)["boot"], 0)
        self.assertEqual((root/z.CFG).read_bytes(), z.marker(0))
        for raw in (b"", b"?", z.marker(1, bytes(32)), bytes(49)):
            (root/z.CFG).write_bytes(raw)
            result = self.cli("list-card", root)
            self.assertEqual(result["boot"], 0)
            self.assertIn("blocked", result)

    def test_catalog(self):
        root = self.card()
        subject = root/"FENESTRA/SUBJECT"
        for i, data in ((1,b"x"), (3,self.full), (5,self.full), (8,self.lite), (9,self.lite)):
            (subject/f"S{i:02}.ZSP").write_bytes(data)
        result = self.cli("list-card", root)
        self.assertEqual(set(result["slots"]), {"0","1","3","5","8"})
        for i in ("1","5"):
            self.assertIn("error", result["slots"][i])
        self.assertEqual(self.cli("select", root, 8)["boot"], 8)
        (subject/"S08.ZSP").write_bytes(self.full)
        self.assertIn("blocked", self.cli("list-card", root))

    def test_full_menu(self):
        root = self.card()
        for i in range(1, 9):
            items = [(1, f"subject.{i}".encode()), (2, b"V"), (3, "测试".encode()), (11, self.parts[11])]
            (root/f"FENESTRA/SUBJECT/S{i:02}.ZSP").write_bytes(z.assemble(items, 0))
        self.assertEqual(len(z.catalog(root, self.refs)), 9)
        self.assertEqual(z.card_state(root, None, self.refs, 8)["boot"], 8)
        with mock.patch("os.replace", side_effect=OSError("unexpected write")):
            self.assertEqual(z.card_state(root, None, self.refs, 8)["boot"], 8)

    def test_peer_safe(self):
        root, peer = self.card(), self.card()
        for path in ("SAFE.FLG", "FENESTRA/SAFE.FLAG", "FURRYKON/OBSERVE.FLG", "FURRYKON/OBSERV~1.FLA", z.REQ, z.CFG):
            (peer/path).touch()
            with self.assertRaises(ValueError):
                z.card_state(root, peer, self.refs, 0)
            (peer/path).unlink()
        self.assertFalse((root/z.CFG).exists())

    def test_interrupted_first_save(self):
        root = self.card()
        (root/"FWEXT").mkdir()
        (root/z.REQ).write_bytes(b"3")
        (root/z.LEGACY).write_bytes((self.root/z.LEGACY).read_bytes())
        tmp = (root/z.CFG).with_suffix(".TMP")
        tmp.write_bytes(b"partial")
        result = self.cli("list-card", root)
        self.assertEqual(result["boot"], "legacy-candidate")
        self.assertEqual(result["source"], z.LEGACY)
        with self.assertRaises(FileExistsError):
            z.card_state(root, None, self.refs, 0)
        self.assertEqual(tmp.read_bytes(), b"partial")
        (root/z.CFG).write_bytes(z.marker(0))
        self.assertEqual(self.cli("list-card", root)["source"], z.CFG)

    def test_atomic_failure(self):
        root = self.card()
        file = root/z.CFG
        file.write_bytes(b"before")
        with mock.patch("os.replace", side_effect=OSError("media removed")):
            with self.assertRaises(OSError):
                z.atomic_file(file, z.marker(0))
        self.assertEqual(file.read_bytes(), b"before")
        self.assertFalse(file.with_suffix(".TMP").exists())
        file.with_suffix(".TMP").write_bytes(b"stale")
        with self.assertRaises(FileExistsError):
            z.atomic_file(file, z.marker(0))
        self.assertEqual(file.with_suffix(".TMP").read_bytes(), b"stale")

    def test_short_names(self):
        with self.assertRaises(ValueError):
            self.cli("pack", self.root/z.LEGACY, self.root/"S09.ZSP", "--id", "test",
                     "--en", "Test", "--zh", "测试")
        for i in (-1,9):
            with self.assertRaises(ValueError):
                z.marker(i)


if __name__ == "__main__":
    unittest.main(verbosity=2)
