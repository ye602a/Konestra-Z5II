# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Independent C120 ROM and issued SD recipe checks. Run after packing."""
from bisect import bisect_right
from itertools import permutations
import hashlib
import json
import tempfile
import zlib
import os
from pathlib import Path
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
ASSETS = Path(os.environ.get("EMULORA_PACK", ROOT/"build/emulora_pack/EMULORA"))
sys.path.insert(0, str(ROOT/"host"))
import pack_emulora_2a as codec


def monochrome_chroma(stock, words):
    """Fixed-point C120 C->H model, native M assumed identity, units 0..1."""
    inv = stock["adjacent"][1]["values"][:9]
    inverse = [inv[i:i+3] for i in (0, 3, 6)]
    # Invert the ROM YCC->RGB Q10 matrix, round to Q14 and preserve gray.
    def cofactor(i, j):
        a, b = inverse[(i+1)%3], inverse[(i+2)%3]
        return a[(j+1)%3]*b[(j+2)%3] - a[(j+2)%3]*b[(j+1)%3]

    det = sum(inverse[0][j]*cofactor(0,j) for j in range(3))
    ycc = [[round(cofactor(j,i)*(1<<24)/det) for j in range(3)] for i in range(3)]
    for row, target in zip(ycc, (16384, 0, 0)):
        row[1] += target-sum(row)

    def key(u, v):
        den = max(1,abs(u)+abs(v))
        f = (abs(v)*32768+den//2)//den
        if u < 0:
            f = 65536-f
        return (-f if v < 0 else f) % 131072

    sectors = sorted((key(*axis),i) for i,axis in enumerate(stock["axis"]))
    edge = [p for p,i in sectors]+[131072]
    order = [i for p,i in sectors]
    h = [[((words[10+lane*32+i]+512)%1024)-512 for lane in range(6)] for i in order]
    curves = [words[i:i+65] for i in (202,267,332)]

    def chroma(sample):
        rgb = []
        for channel, code in zip(curves, sample):
            i, rem = divmod(code, 64) if code < 4096 else (63, 64)
            y = channel[i]+((channel[i+1]-channel[i])*rem+32)//64
            rgb.append((y*32767+2047)//4095)
        l,u,v = ((sum(c*k for c,k in zip(row,rgb))+8192)//16384 for row in ycc)
        p = key(u,v)
        i = bisect_right(edge,p)-1
        span = edge[i+1]-edge[i]
        w = ((p-edge[i])*256+span//2)//span
        a,b,c,d,e,f = ((x*(256-w)+y*w+128)//256 for x,y in zip(h[i],h[(i+1)%32]))
        vec = (l+(e*u+f*v+128)//256, (a*u+b*v+128)//256, (c*u+d*v+128)//256)
        out = [min(32767,max(0,(sum(c*k for c,k in zip(row,vec))+512)//1024))
               for row in inverse]
        return (max(out)-min(out))/32767, (vec[1]**2+vec[2]**2)**0.5/32767

    # 64 equal intervals with 64 subdivisions each, including exact white.
    gray = [chroma((k,k,k)) for k in range(4097)]
    corners = [chroma(rgb) for k in (0,4096) for rgb in set(permutations((0,k,4096)))]
    ring = [(chroma(x),x) for k in range(4097) for x in permutations((0,k,4096))]
    return dict(order=order, gray_rgb=max(gray)[0], gray_uv=max(y for x,y in gray),
                rgb_cmy=max(corners)[0], ring_uv=max(y for (x,y),s in ring),
                ring_rgb=max(x for (x,y),s in ring), worst=max(ring)[1])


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

    def test_legacy(self):
        prior = {
            "velvia": "49f26a517df0791b9860093d62168e4c2ce3aaf517a4a07c594b808a262072ce",
            "portra": "60dc229a85ed945eb416634ffe4083bd31258588ea2ab03ba4ac49fa9fcd4855",
            "vision": "3e6a70b8f327c2e7a54288666d93751d0cc45c27478c0e72763ec03d5a75a88e",
        }
        for key,name in codec.LEGACY_STOCKS:
            source=json.loads((self.lab/(key+"_fit.json")).read_bytes())
            original=source["models"]["M65"]["q"]
            blob=codec.pack(source)
            self.assertEqual(hashlib.sha256(blob).hexdigest(),prior[key])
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

        with tempfile.TemporaryDirectory() as work:
            codec.generate(self.lab, Path(work))
            self.assertEqual(sorted(x.name for x in Path(work).iterdir()),
                             [name for _,name in codec.LEGACY_STOCKS])

    def test_tail65(self):
        hashes = set()
        shadows = [(742,725,715),(727,716,696),(705,837,833),(783,729,731),(664,693,622),
                   (746,841,815),(832,817,835),(648,668,701),(758,758,758),(866,826,818)]
        for (key,name),expected in zip(codec.STOCKS, shadows, strict=True):
            source = (self.lab/"stage2_u202_calibrator/presets"/(key+"_Tail65.z5l1")).read_bytes()
            blob = (ASSETS/name).read_bytes()
            self.assertEqual(blob,codec.pack(source))
            self.assertEqual(len(blob),806)
            self.assertEqual(struct.unpack_from("<4sII",blob),(b"2A51",794,zlib.crc32(blob[12:])))
            words = struct.unpack_from("<397H",blob,12)
            self.assertEqual(words[:10],(0,)*10)
            self.assertEqual(tuple(words[i+16] for i in (202,267,332)),expected)
            original = struct.unpack_from("<192h",source,104+204*2)
            if key == "trix":
                self.assertEqual(words[10:138], (0,)*128)
                self.assertTrue(any(words[138:202]))
                self.assertEqual(words[202:267], words[267:332])
                self.assertEqual(words[202:267], words[332:397])
            else:
                # The prior pack ignored the fit's M component.
                direct = tuple(v & 1023 for lane in range(6) for v in original[lane::6])
                self.assertNotEqual(words[10:202], direct)
                self.assertTrue(any(words[10:138]))
            for i in (202,267,332):
                curve = words[i:i+65]
                self.assertTrue(all(a<b<=4095 for a,b in zip(curve,curve[1:])))
                self.assertEqual(curve[0],0)
                self.assertTrue(550<=curve[16]<=950 and 1928<=curve[32]<=2168)
                self.assertEqual(curve[64],4095)
            hashes.add(hashlib.sha256(blob).digest())
        self.assertEqual(len(hashes),10)

    def test_bad_tail65(self):
        src = (self.lab/"stage2_u202_calibrator/presets/velvia_Tail65.z5l1").read_bytes()
        for off in (0,4,6,7,108,898):
            bad = bytearray(src)
            bad[off] ^= 1
            if off < 8:
                struct.pack_into("<I",bad,896,zlib.crc32(bad[:-4]))
            with self.assertRaises(ValueError):
                codec.pack(bytes(bad))
        with self.assertRaises(ValueError):
            codec.pack(src[:-1])

    def test_trix(self):
        stock = (ASSETS/"09_TriX400.2A").read_bytes()
        data = monochrome_chroma(self.stock,codec.validate(stock))
        print("Tri-X",data)
        self.assertEqual(data["order"],[*range(8), *range(16,7,-1), *range(25,32), *range(24,16,-1)])
        self.assertLessEqual(data["gray_rgb"],.001)
        self.assertLessEqual(data["rgb_cmy"],.005)
        self.assertLessEqual(data["gray_uv"],.001)
        self.assertLessEqual(data["ring_uv"],.005)
        self.assertLessEqual(data["ring_rgb"],.005)


if __name__ == "__main__":
    unittest.main()
