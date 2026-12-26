#!/usr/bin/env python3
"""Optional 4 GiB SDHC exercise. Only temporary FAT files from card.make()."""
import argparse
import json
from pathlib import Path
import re
import struct

import boot
import card
import replay
import suite
from build import ensure, sha, OUT

BYTES = card.SIZE*4
LIMIT = (2 << 30) // 512


def scatter(path, extents, directory):
    """Move alternating clusters above 2 GiB; leave file starts intact.

    Both FAT copies are updated, and each allocation replaces one freed
    cluster. Only the new, single-link regular image created in this run
    may be opened writable. No external filenames or devices are accepted.
    """
    ensure(path == directory / "slot1.img" and path.resolve() == path and
           path.is_file() and path.stat().st_nlink == 1 and path.stat().st_size == BYTES,
           "expected a private test card")
    with path.open("r+b", buffering=0) as f:
        f.seek(card.START*512)
        bpb = f.read(512)
        bps, spc, reserved, fats = struct.unpack_from("<HBHB", bpb, 11)
        length = struct.unpack_from("<I", bpb, 36)[0]
        ensure(bps == 512 and spc == 8 and fats == 2 and length and bpb[82:90] == b"FAT32   ",
               "expected two ordinary FAT32 copies")
        first = card.START + reserved + fats*length
        top = (BYTES // bps-first)//spc - 4096
        ensure(first < LIMIT and first+top*spc > LIMIT, "not an SDHC test layout")

        def link(cluster, new=None):
            ensure(2 <= cluster < (BYTES//bps-first)//spc and 4*cluster < length*bps, "cluster index")
            values = []
            for copy in range(fats):
                f.seek((card.START+reserved+copy*length)*bps + 4*cluster)
                if new is not None:
                    ensure(f.write(struct.pack("<I", new)) == 4, "FAT write")
                else:
                    values.append(struct.unpack("<I", f.read(4))[0])
            if new is None:
                ensure(values[0] == values[1], "different FAT copies")
                return values[0]

        for lbas in extents.values():
            ids = [2+(lba-first)//spc for lba in lbas[::spc]]
            ensure(all(2 <= v < top for v in ids), "unexpected initial high clusters")
            ensure(all(link(v) == n for v, n in zip(ids, ids[1:])) and
                   0x0ffffff8 <= link(ids[-1]) <= 0x0fffffff, "invalid initial chain")
            for i in range(1, len(ids), 2):
                source = ids[i]
                ensure(link(top) == 0, "high cluster is not free")
                old_pos = (first+(source-2)*spc)*bps
                new_pos = (first+(top-2)*spc)*bps
                f.seek(old_pos)
                chunk = f.read(spc*bps)
                f.seek(new_pos)
                ensure(len(chunk) == spc*bps and f.write(chunk) == len(chunk), "cluster write")
                f.seek(old_pos)
                ensure(f.write(bytes(len(chunk))) == len(chunk), "cluster release")
                link(top, link(source))
                link(ids[i-1], top)
                link(source, 0)
                top -= 2


def make(directory, files, fragmented):
    path, before = card.make(directory, files, "full", BYTES)
    if fragmented:
        scatter(path, before, directory)
    after = card.extents(path, f"{path}@@{card.START*512}", files, BYTES)
    meta = {}
    for key, lbas in after.items():
        spans = 1 + sum(b != a+1 for a, b in zip(lbas, lbas[1:]))
        high = sum(v >= LIMIT for v in lbas)
        if fragmented and key != card.HELLO:
            ensure(high > 0 and spans > 1 and lbas[0] == before[key][0], "fragmentation missing")
        else:
            ensure(not high and spans == 1 and before[key] == lbas, "unexpected extent change")
        meta[key] = dict(spans=spans, high_sectors=high, first=lbas[0], last=lbas[-1],
                         largest_lba=max(lbas), total=len(lbas),
                         extent_sha256=sha(json.dumps(lbas, separators=(",", ":")).encode()))
    return path, after, meta


class MediaStats(boot.Stats):
    def __init__(self):
        super().__init__()
        self.sdhc = False
        self.hc1 = 0
        self.bad = 0

    def monitor(self, stream):
        def inspect():
            for line in stream:
                if b"Z63_SD:" in line:
                    if b"attached Slot 1" in line and b"4294967296 bytes" in line:
                        self.sdhc = True
                    if b"mode=ADMA2" in line and b"hc1=0x16" in line:
                        self.hc1 += 1
                    if re.search(rb"incomplete/error|unmapped|exceeds|unsupported|invalid descriptor", line):
                        self.bad += 1
                yield line
        super().monitor(inspect())


def run(opts):
    folder = opts.out.resolve()
    ensure(folder.is_relative_to(OUT.resolve()) and folder != OUT.resolve(), "use new build subdirectory")
    folder.mkdir(mode=0o700, parents=True, exist_ok=False)
    manifest = replay.read(OUT/"manifest.json")
    for fragmented in (False, True):
        stats = MediaStats()
        layout = {}

        def prepare(directory, files, mode):
            ensure(mode == "full", "unexpected SDHC test mode")
            path, extents, info = make(directory, files, fragmented)
            layout.update(info)
            return path, extents

        guest = boot.run(opts, make_card=prepare, stats_class=lambda: stats)
        result = dict(schema="fenestra-z5ii.sdhc/v1", card_bytes=BYTES, fragmented=fragmented,
                      layout=layout, adma2_hc1_16=stats.hc1, media_errors=stats.bad,
                      sdhc_attached=stats.sdhc, high_blocks=sum(v >= LIMIT for v in stats.blocks), trial=guest)
        label = "split" if fragmented else "contiguous"
        suite.save(folder/(label+".json"), result)
        errors = suite.audit(guest, manifest)
        ensure(not errors and stats.hc1 and not stats.bad and stats.sdhc, "SDHC verification " + repr(errors))
        ensure(result["high_blocks"] >= sum(x["high_sectors"] for x in layout.values()), "upper LBA reads")
        print("PASS", label, result["high_blocks"], "upper LBAs", flush=True)
    print(json.dumps(replay.replay_sdhc(folder, manifest), sort_keys=True))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("lab", "p0", "li", "poc", "out"):
        cli.add_argument("--"+name, type=Path, required=True)
    cli.set_defaults(mode="full", seconds=100, settle=35, menu=False, gui_shim=False,
                     ui_fixture=False, observe=False, single=False, blank_nand=False, debug=False)
    options = cli.parse_args()
    options.lab = options.lab.resolve()
    run(options)
