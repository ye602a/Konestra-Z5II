#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Build local ZSP2 and KSP1 card trees from a full PCNNP754 and C120 ROM."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
from zlib import crc32
import zsp_pack_tool as ksp
from zsp_pack_tool import check

ID = b"ye602a.furrykon"
PARTS = 0x280D0
PHYSICAL = 1506336
SLOT = "FENESTRA/SUBJECT/S01.ZSP"


def blocks(rom):
    """Walk immutable C120 754 opcodes only. Lengths below are in bytes."""
    pos = count = total = 0
    while pos < len(rom):
        op, = struct.unpack_from("<H", rom, pos)
        if op in (0xa000, 0xa100, 0xa200, 0xa300, 0xa400, 0xa500):
            n = 544 if op in (0xa200, 0xa300) else 512
            pos += 6
            check(pos+n <= len(rom), "ROM matrix bounds")
            yield pos, n
            total += n
            count += 1
            pos += n
        elif op in (0x4080, 0x4480) or op >> 8 == 0x70:
            pos += 2
        elif op >> 8 == 0x4c:
            pos += 4
        elif op in (0x68a0, 0x69a0):
            pos += 6
        elif op in (0x200c, 0x2200, 0x3000, 0x3100, 0x3200):
            pos += 12
        elif op == 0x4400:
            pos += 16
        else:
            check(op == 0 and pos == ksp.MODEL-2, "unknown ROM record")
            pos += 2
    check((pos, count, total) == (ksp.MODEL, 2935, PHYSICAL), "754 physical layout")


def rebuild(rom, stream):
    check(len(stream) == PHYSICAL, "physical size")
    body, p = bytearray(rom), 0
    for offset, n in blocks(rom):
        body[offset:offset+n] = stream[p:p+n]
        p += n
    ksp.validate_model(body, rom)
    return bytes(body)


def pack(body, rom):
    ksp.validate_model(body, rom)
    stream = b"".join(body[p:p+n] for p, n in blocks(rom))
    check(rebuild(rom, stream) == body, "ROM round trip")
    h = bytearray(256)
    struct.pack_into("<4sHHIII4BI", h, 0, b"ZSP2", 2, 754, len(stream),
                     crc32(stream), crc32(ID), 3, 0, 0, 0, PARTS)
    for p in range(28, 124, 24):
        h[p:p+16] = "FurryKON".encode("utf-16le")
    # A monochrome silhouette. Camera overrides come from the trusted Port.
    for y in range(32):
        radius = max(0, 14 - max(0, y-16))
        for x in range(32):
            d = abs(2*x-31)
            ear = y >= 2 and d <= 27 and d >= 29-2*y
            face = y >= 10 and d < 2*radius
            if (ear or face) and y < 30 and not (15 <= y <= 17 and 7 <= d <= 13):
                h[124+4*y+x//8] |= 128 >> (x % 8)
    struct.pack_into("<I", h, 252, crc32(h[:252]))
    policy = ksp.af_bytes(dict(parts=PARTS, bh02d_enable=True), False)
    legacy = ksp.assemble([(1, ID), (2, b"FurryKON"), (3, b"FurryKON"),
                           (4, policy), (11, body)], 4)
    ksp.parse(legacy, (rom, None))
    return bytes(h)+stream, legacy


def config(slot, bh=True, wolf=True):
    check(0 <= slot <= 8, "subject slot")
    data = struct.pack("<4sHH4B", b"AFC1", 1, 16, slot, bh, wolf, 0)
    return data + struct.pack("<I", crc32(data))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("model", "p0", "out"):
        p.add_argument("--"+key, type=Path, required=True)
    p.add_argument("--rank", type=Path, help="optional pure data table, bound to S01")
    args = p.parse_args()
    whole = ksp.regular(args.model, 1540736)
    with args.p0.open("rb") as f:
        f.seek(0x25f0000)
        original = f.read(1540736)
        f.seek(0x1f7e3ac)
        stock_rank = f.read(ksp.RANK)
    check(len(whole) == len(original) == 1540736 and whole[:176] == original[:176]
          and whole[-10:] == original[-10:], "pcnnp754-v1 envelope")
    rom, body = original[176:-10], whole[176:-10]
    zsp, legacy = pack(body, rom)
    rank = None
    if args.rank:
        rank = ksp.regular(args.rank, ksp.RANK)
        ksp.validate_rank(rank, stock_rank)
    report = dict(body_crc=f"{crc32(body):08X}", physical_crc=f"{crc32(zsp[256:]):08X}",
                  body_bytes=len(body), physical_bytes=len(zsp)-256, files={})
    for kind, data in (("ZSP2", zsp), ("KSP1", legacy)):
        files = {SLOT: data, "FURRYKON/AF.CFG": config(1)}
        if rank:
            # Bind the optional role to the decoded model across both formats.
            files["FENESTRA/SUBJECT/S01.RNK"] = rank
            files["FENESTRA/SUBJECT/S01.CRC"] = struct.pack("<II", crc32(body), crc32(rank))
        for name, contents in files.items():
            target = args.out / kind / name
            target.parent.mkdir(exist_ok=True, parents=True)
            if target.exists():
                check(target.read_bytes() == contents, f"existing file differs: {target}")
            else:
                with target.open("xb") as out:
                    out.write(contents)
            report["files"][kind+"/"+name] = dict(bytes=len(contents),
                sha256=hashlib.sha256(contents).hexdigest())
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
