# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Independent C120 ROM and issued SD recipe checks. Run after packing."""
import json
import os
from pathlib import Path
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"host"))
import pack_emulora_2a as codec


class PostGamma(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.lab = Path(os.environ["EMULORA_FITS"])
        cls.stock = json.loads((cls.lab/"stage2_u202_calibrator/stock.json").read_bytes())

    def test_stock(self):
        curve = self.stock["C"][2]["fields"][0]
        self.assertEqual(curve["rom"],0x44b4c0b6)
        self.assertEqual(curve["values"],list(codec.NEUTRAL)*3)
        with Path(os.environ["Z5II_P0"]).open("rb") as rom:
            rom.seek(0x4b4bd28)
            self.assertEqual(struct.unpack("<65H",rom.read(130)),codec.NEUTRAL)
            rom.seek(curve["rom"]-0x40000000)
            self.assertEqual(struct.unpack("<195H",rom.read(390)),codec.NEUTRAL*3)
            rom.seek(0x4b4f820)
            for picture in (4,5):
                words=tuple(v for row in self.stock["h"][picture] for v in row)
                self.assertEqual(struct.unpack("<192h",rom.read(384)),words)
        triples=[[x]*3 for x in codec.NEUTRAL]
        self.assertEqual(triples,codec.post_gamma(triples))

    def test_profiles(self):
        for key,name in codec.STOCKS:
            source=json.loads((self.lab/(key+"_fit.json")).read_bytes())
            original=source["models"]["M65"]["q"]
            blob=(ROOT/"build/emulora_pack/EMULORA"/name).read_bytes()
            self.assertEqual(blob,codec.pack(source))
            words=codec.validate(blob)
            for k in range(6):
                self.assertEqual(words[10+32*k:42+32*k],tuple(row[k]&1023 for row in original[2]))
            triples=list(zip(*(words[i:i+65] for i in (202,267,332))))
            self.assertEqual(triples[0],(0,0,0))
            self.assertTrue(all(0<x<260 for x in triples[4]))
            self.assertTrue(all(500<x<1300 for x in triples[16]))
            self.assertTrue(all(1928<=x<=2168 for x in triples[32]))
            self.assertTrue(all(3950<=x<=4095 for x in triples[-1]))
            self.assertLess(max(max(row)-min(row) for row in triples),300)
            self.assertNotEqual(triples[32],(2048,2048,2048))
            print(name,[triples[i] for i in (0,4,16,32,48,64)])


if __name__ == "__main__":
    unittest.main()
