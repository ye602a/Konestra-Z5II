#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Pack the M65 fit from emulora_mipu_fitter into lane-major C120 2A51."""
import argparse
from bisect import bisect_right
import hashlib
import json
from pathlib import Path
import struct
import zlib

LEGACY_STOCKS = (("velvia", "01_Velvia100.2A"), ("portra", "02_Portra400.2A"),
          ("vision", "03_Vision3_500T.2A"))
STOCKS = LEGACY_STOCKS + (
    ("portra160", "04_Portra160.2A"), ("gold200", "05_Gold200.2A"),
    ("vision250d", "06_Vision3_250D.2A"), ("provia", "07_Provia100F.2A"),
    ("ektar", "08_Ektar100.2A"), ("trix", "09_TriX400.2A"),
    ("ektachrome", "10_Ektachrome100.2A"),
)
HEADER = struct.Struct("<4sII")
BODY = struct.Struct("<397H")


def validate(data):
    if len(data) != 806:
        raise ValueError("2A51 length")
    magic, size, crc = HEADER.unpack_from(data)
    if magic != b"2A51" or size != BODY.size or crc != zlib.crc32(data[HEADER.size:]):
        raise ValueError("2A51 header or CRC")
    words = BODY.unpack_from(data, HEADER.size)
    if max(words[1:10]) > 8191 or max(words[10:202]) > 1023:
        raise ValueError("M13/H10 padding")
    for i in range(202, 397, 65):
        rgb = words[i:i+65]
        if max(rgb) > 4095 or any(b < a for a, b in zip(rgb, rgb[1:])):
            raise ValueError("RGB12 padding or curve")
    return words


NEUTRAL = tuple(min(64*j, 4095) for j in range(65))


def post_gamma(rgb, square=False):
    """Sample linear-input fits on C120 code knots. Keep unity neutral exact.

    The fits include a print toe and shoulder. Anchor their common luminance
    at half code, limit the black pedestal and extend white without clipping
    a single lane. Blend 1/3 unity to bound shadow crush from the first
    widely spaced linear knot. The H sectors remain in chroma coordinates.
    """
    if all(tuple(lane) == NEUTRAL for lane in zip(*rgb)):
        return rgb
    knots = [round(32767 * (i/64)**2) / 32767 if square else i/64 for i in range(65)]
    rows = []
    for j in range(65):
        code = j / 64
        linear = code / 12.92 if code <= 0.04045 else ((code + 0.055) / 1.055) ** 2.4
        i = min(63, bisect_right(knots, linear)-1)
        t = (linear-knots[i]) / (knots[i+1]-knots[i])
        rows.append([a + (b-a)*t for a, b in zip(rgb[i], rgb[i+1])])
    bottom, middle, top = rows[0], rows[32], rows[-1]
    if any(a >= b or b >= c for a, b, c in zip(bottom, middle, top)):
        raise ValueError("M65 has no usable dynamic range")
    mean_mid, mean_top = sum(middle)/3, sum(top)/3
    out = []
    for j, row in enumerate(rows):
        sample = []
        for k, value in enumerate(row):
            mid = 2048 + max(-120, min(120, middle[k] - mean_mid))
            white = 4032 + max(-82, min(63, (top[k] - mean_top)*0.5))
            if j <= 32:
                level = mid * (value - bottom[k]) / (middle[k] - bottom[k])
            else:
                t = (value - middle[k]) / (top[k] - middle[k])
                level = mid + t * (white - mid)
            sample.append(round((2*level+NEUTRAL[j])/3))
        out.append(sample)
    return out


def read_tail65(blob):
    """Z5L1 MCH stores signed quantized rows, already in C120 ROM sector order."""
    if len(blob) != 900 or struct.unpack_from("<4sHBB", blob) != (b"Z5L1", 65, 12, 3):
        raise ValueError("expected 900-byte Z5L1 Tail65 MCH")
    if zlib.crc32(blob[:-4]) != struct.unpack_from("<I", blob, 896)[0]:
        raise ValueError("Tail65 CRC")
    q = struct.unpack_from("<396h", blob, 104)
    return tuple(tuple(q[i:i+width] for i in range(start, stop, width))
                 for start, stop, width in ((0, 9, 3), (9, 204, 3), (204, 396, 6)))


# Angular order of the 32 ROM axes at 44B5C290. Values are folded
# chroma fractions (one quadrant = 32768). The wire order stays unchanged.
ORDER = (*range(8), *range(16, 7, -1), *range(25, 32), *range(24, 16, -1))
EDGE = (0, 8157, 9443, 12606, 16384, 20162, 23325, 24611,
        32768, 40925, 42211, 45373, 49152, 52930, 56094, 57379,
        65536, 73694, 74979, 78142, 81920, 85698, 88861, 90146,
        98304, 106461, 107747, 110910, 114688, 118466, 121630, 122916, 131072)


def project_tail(m, rgb, h, mono):
    """Project an MCH fit onto the two available post-gamma tables.

    Keep M1 under camera control. Approximate the fit's linear M on the
    chroma plane at neutral gray, normalizing its row sums for neutral WB.
    H depends on the *output* hue of that transform. This projection
    cannot reproduce a linear-light matrix before the tone curve exactly.
    """
    # Give every channel both endpoints, keeping the fitted toe and shoulder.
    curves = [[round(v * 4095 / top) for v, top in zip(row, rgb[-1])] for row in rgb]
    if mono:
        # Control zero inherits M1, so it cannot desaturate for us. Equal
        # curves plus zero Q8 chroma output at every hue, no residual tint.
        curves = [[round((299*r+587*g+114*b)/1000)]*3 for r, g, b in curves]

    if any(sum(row) <= 0 for row in m):
        raise ValueError("invalid neutral response in Tail65 matrix")
    # C120 Q10 YCC inverse, excluding the constant Y column.
    uv = ((0, 1436/1024), (-352/1024, -731/1024), (1815/1024, 0))
    def dot(x, y):
        return sum(a*b for a, b in zip(x, y))

    def transform(x):
        r, g, b = [dot(row, x)/sum(row) for row in m]
        y = dot((0.29891675, 0.58720171, 0.11388154), (r, g, b))
        return (b-y)*1024/1815, (r-y)*1024/1436, y

    cb, cr, dy = zip(*(transform(x) for x in zip(*uv)))
    sectors = [None]*32
    for i, index in enumerate(ORDER):
        x = EDGE[i] % 32768
        u, v = ((32768-x, x), (-x, 32768-x), (x-32768, -x), (x, x-32768))[i//8]
        a, b = dot(cb, (u, v)), dot(cr, (u, v))
        key = abs(b)*32768/max(1e-12, abs(a)+abs(b))
        if a < 0:
            key = 65536-key
        if b < 0:
            key = (-key) % 131072
        j = bisect_right(EDGE, key)-1
        w = (key-EDGE[j])/(EDGE[j+1]-EDGE[j])
        base = [l+(r-l)*w for l, r in zip(h[ORDER[j]], h[ORDER[(j+1)%32]])]
        row = []
        for k in range(6):
            t = base[k & ~1]*cb[k % 2]+base[k | 1]*cr[k % 2]
            if k >= 4:
                t += 256*dy[k % 2]
            row.append(round(t))
        if mono:
            # E/F are luma contributions. Keep the film's sensitivity to
            # different colours, even though Cb and Cr are forced to zero.
            row[:4] = [0]*4
        if not all(-512 <= x <= 511 for x in row):
            raise ValueError("projected CPXS coefficient outside signed Q8 range")
        sectors[index] = row
    return curves, sectors


def pack(source):
    square = isinstance(source, bytes)
    if square:
        m, rgb, h = read_tail65(source)
    else:
        fit = source["models"]["M65"]
        if (fit["n"], fit["bits"], fit["square"]) != (65, 12, False):
            raise ValueError("need linear-knot M65")
        m, rgb, h = fit["q"]
    for grid, rows, cols, lo, hi in ((m, 3, 3, -4096, 4095), (h, 32, 6, -512, 511),
                                      (rgb, 65, 3, 0, 4095)):
        if len(grid) != rows or any(len(row) != cols for row in grid) or any(
                type(v) is not int or not lo <= v <= hi for row in grid for v in row):
            raise ValueError("invalid M65 shape or quantized value")
    if any(any(a>b for a,b in zip(row,nxt)) for row,nxt in zip(rgb,rgb[1:])):
        raise ValueError("non-monotone M65 input")
    rgb = post_gamma(rgb, square=square)
    if square:
        title = source[8:40].split(b"\0", 1)[0]
        rgb, h = project_tail(m, rgb, h, title == b"Tri-X 400")
    # The two formats order the axes differently. A control of zero inherits
    # the complete native 20-byte matrix. No RGB alignment halfword is stored
    # on SD. Each 65th point is followed immediately by the next channel.
    body = BODY.pack(*([0]*10), *(v & 1023 for lane in zip(*h) for v in lane),
                     *(v for lane in zip(*rgb) for v in lane))
    data = HEADER.pack(b"2A51", len(body), zlib.crc32(body)) + body
    validate(data)
    return data


def generate(source_dir, output):
    output.mkdir(parents=True, exist_ok=True)
    tail = any(source_dir.glob("*_Tail65.z5l1"))
    selected = STOCKS if tail else LEGACY_STOCKS
    products = []
    for key, name in selected:
        src = source_dir / (key + ("_Tail65.z5l1" if tail else "_fit.json"))
        raw = src.read_bytes()
        source = raw if tail else json.loads(raw)
        if tail and (key == "trix") != (raw[8:40].split(b"\0", 1)[0] == b"Tri-X 400"):
            raise ValueError(f"Tri-X title/slot mismatch in {src}")
        data = pack(source)
        # Cross-check against the independent Z5L1 product where available.
        original = source_dir / (key + "_M65.z5lut")
        if not tail and original.exists():
            blob = original.read_bytes()
            quant = [v for grid in source["models"]["M65"]["q"] for row in grid for v in row]
            if (blob[:8] != b"Z5L1A\x00\x0c\x00" or
                    blob[104:-4] != struct.pack("<396h", *quant) or
                    blob[-4:] != struct.pack("<I", zlib.crc32(blob[:-4]))):
                raise ValueError(f"fit disagrees with {original}")
        products.append((name, src, raw, data))
    # Validate the whole input set before replacing an existing pack.
    for name, src, raw, data in products:
        dst = output / name
        dst.write_bytes(data)
        if validate(dst.read_bytes()) != validate(data):
            raise OSError(f"readback failed for {dst}")
        print(dst, len(data), hashlib.sha256(data).hexdigest(),
              "from", src.name, hashlib.sha256(raw).hexdigest())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--out", type=Path, default=Path("build/emulora_pack/EMULORA"))
    args = parser.parse_args()
    generate(args.source, args.out)
