#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Offline Z5II C 1.20 SAPLUGIN v6 packager with local P0 preimage and replay checks."""
from __future__ import annotations

import argparse
import m2_sites
import hashlib
import json
import struct
import zlib
from pathlib import Path
from typing import Optional

EG_OFFSET = 0x160000
EG_BASE_VA = 0x40160000
EG_SIZE = 79_915_381
P0_SIZE = 134_217_728
UNIT_SIZE = 0x10000  # 64 KiB SPI NOR erase unit on Nikon Z5II
SAFE_UNIT_MIN = 22
SAFE_UNIT_MAX = 1431

STOCK_EG_SHA256 = "d6280b2678ec68883189520ebfb24e03f1371a5b44303c015d9ae5a5d556c44c"
BOOTLOADER_CODE_LEN = 0xE0000  # Units 0..13 (excludes per-body Unit 14 DRAM training save)
BOOTLOADER_CODE_SHA256_REF = "547cd90db295a6f680f2cf70e02bf7bf64eab299a3d6af92e8adaae0a5cc1b10"
BOOTLOADER_CODE_CRC32_REF = 0x67D95559

UNIT31_VA_MIN = 0x401F0000
DEFAULT_LOADER_ORIGIN = 0x401F8000
CONTROL_PAGE_VA = 0x401FF000
CONTROL_PAGE_END = 0x40200000

DISPATCH_SITE_VA = 0x40D63C94
PTP_TAIL_SITE_VA = 0x40803F68
TEXT_SITE_VA = 0x40339564
import v050
PROFILES = {**v050.UNITS, "m5a-furrykon": [29, 31, 46, 47, 51, 128, 201, 214, 215, 252, 256, 269],
            "m4-furrykon": [29, 31, 46, 47, 51, 128, 201, 214, 215],
            "m2-full": [31, 46, 47, 51, 128, 214, 215],
            "m1-core": [31, 128, 214], "m1-menu": [31, 51, 128, 214],
            "m2-dynamic": [31, 51, 128, 214],
            "m2-base": [31, 46, 51, 128, 214]}

# SAPLUGIN v6 wire constants (compatible with AnyZcam ZFlashCore / ZFlashKit / ZFlashCli)
ZPLUGIN_MAGIC = b"ZPLUGIN\0"
ZPLUGIN_VERSION = 6
ZPLUGIN_REGION_NOR_EG = 1
ZPLUGIN_FW_Z5II_C120 = (1 << 16) | 20  # 0x00010014
ZPLUGIN_HEADER = struct.Struct("<8s4H4I32s32s4Q32s32s32s32s")
ZPLUGIN_RECORD = struct.Struct("<IIQQII")


def _require(cond: bool, msg: str) -> None:
    if not cond:
        raise ValueError(msg)


def sha256_hex(data: bytes | bytearray | memoryview) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_bytes(data: bytes | bytearray | memoryview) -> bytes:
    return hashlib.sha256(data).digest()


def crc32_u32(data: bytes | bytearray | memoryview) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def encode_arm64_b(pc: int, target: int) -> int:
    diff = target - pc
    _require((diff & 3) == 0, f"ARM64 B target not 4-byte aligned: pc={pc:#x} target={target:#x}")
    imm26 = diff >> 2
    _require(-(1 << 25) <= imm26 < (1 << 25), f"ARM64 B out of +-128 MiB range: {diff:#x}")
    return 0x14000000 | (imm26 & 0x03FFFFFF)


def decode_arm64_b(pc: int, word: int) -> int:
    _require((word & 0xFC000000) == 0x14000000, f"Not an unconditional ARM64 B word: {word:#010x}")
    imm26 = word & 0x03FFFFFF
    if imm26 & (1 << 25):
        imm26 -= 1 << 26
    return pc + (imm26 << 2)


def inspect_p0_bootloader(p0_head: bytes) -> dict:
    """B+ layered BootLoader inspection: pins Units 0..13 code, tolerates per-body Unit 14 DRAM save."""
    _require(len(p0_head) == EG_OFFSET, f"Expected {EG_OFFSET} B P0 header, got {len(p0_head)}")
    code = p0_head[:BOOTLOADER_CODE_LEN]
    code_sha = sha256_hex(code)
    code_crc = crc32_u32(code)
    full_crc = crc32_u32(p0_head)
    u15_21_erased = all(b == 0xFF for b in p0_head[0xF0000:EG_OFFSET])
    warnings: list[str] = []
    if code_sha != BOOTLOADER_CODE_SHA256_REF or code_crc != BOOTLOADER_CODE_CRC32_REF:
        warnings.append(f"BootLoader Units 0..13 differs from reference (crc32={code_crc:08x}, sha256={code_sha[:16]}...)")
    if not u15_21_erased:
        warnings.append("BootLoader Units 15..21 contain non-0xFF bytes")
    return {
        "bootloader_code_u0_13_sha256": code_sha,
        "bootloader_code_u0_13_crc32": f"{code_crc:08x}",
        "bootloader_code_matches_ref": (code_sha == BOOTLOADER_CODE_SHA256_REF),
        "bootloader_full_u0_21_crc32": f"{full_crc:08x}",
        "bootloader_u15_21_erased": u15_21_erased,
        "boot_warnings": warnings,
    }


def load_stock_eg(path: Path) -> bytes:
    _require(path.stat().st_size == P0_SIZE, "wrong P0 size")
    with path.open("rb") as fh:
        info = inspect_p0_bootloader(fh.read(EG_OFFSET))
        _require(info["bootloader_code_matches_ref"], "unrecognized BootLoader Units 0..13")
        eg = fh.read(EG_SIZE)
    _require(sha256_hex(eg) == STOCK_EG_SHA256, "wrong C 1.20 EG")
    return eg


def _encode_id32(value: str, label: str) -> bytes:
    raw = value.encode("ascii")
    _require(0 < len(raw) < 32 and b"\x00" not in raw, f"Invalid {label}: {value!r}")
    return raw.ljust(32, b"\x00")


def pack_saplugin_v6(
    stock_eg: bytes,
    patched_eg: bytes,
    *,
    flags: int = 0,
    vendor: str = "Nikon",
    model: str = "Z5II",
) -> tuple[bytes, list[dict]]:
    """Build a deterministic AnyZcam SAPLUGIN v6 .zplugin (100% wire-compatible with mksappatch.py / ZFlashCore)."""
    _require(len(stock_eg) == len(patched_eg) == EG_SIZE, "EG length mismatch")
    _require(flags == 0, "SAPLUGIN v6 requires flags == 0")
    before, after = memoryview(stock_eg), memoryview(patched_eg)

    # Yield maximal runs of unequal bytes (identical to mksappatch.changed_runs).
    runs: list[tuple[int, int]] = []
    first: Optional[int] = None
    for pos in range(0, len(stock_eg), 65536):
        left = before[pos : pos + 65536]
        right = after[pos : pos + 65536]
        if left == right:
            if first is not None:
                runs.append((first, pos))
                first = None
            continue
        for i, (a, b) in enumerate(zip(left, right), pos):
            if a != b:
                if first is None:
                    first = i
            elif first is not None:
                runs.append((first, i))
                first = None
    if first is not None:
        runs.append((first, len(stock_eg)))
    _require(bool(runs), "Patched EG is identical to stock EG (0 changed bytes)")

    data_offset = ZPLUGIN_HEADER.size + len(runs) * ZPLUGIN_RECORD.size
    cursor = data_offset
    body_hash = hashlib.sha256()
    rec_table_parts: list[bytes] = []
    payload_parts: list[bytes] = []
    rec_meta: list[dict] = []

    for start, end in runs:
        old_chunk = before[start:end]
        new_chunk = after[start:end]
        old_crc = crc32_u32(old_chunk)
        new_crc = crc32_u32(new_chunk)
        rec = ZPLUGIN_RECORD.pack(ZPLUGIN_REGION_NOR_EG, end - start, start, cursor, old_crc, new_crc)
        rec_table_parts.append(rec)
        body_hash.update(rec)
        rec_meta.append({
            "eg_offset": hex(start),
            "va": hex(EG_BASE_VA + start),
            "length": end - start,
            "old_crc32": f"0x{old_crc:08X}",
            "new_crc32": f"0x{new_crc:08X}",
        })
        cursor += end - start

    for start, end in runs:
        lit = bytes(after[start:end])
        payload_parts.append(lit)
        body_hash.update(lit)

    header = ZPLUGIN_HEADER.pack(
        ZPLUGIN_MAGIC,
        ZPLUGIN_VERSION,
        ZPLUGIN_HEADER.size,
        ZPLUGIN_RECORD.size,
        0,
        len(runs),
        ZPLUGIN_REGION_NOR_EG,
        ZPLUGIN_FW_Z5II_C120,
        flags,
        _encode_id32(vendor, "vendor"),
        _encode_id32(model, "model"),
        EG_SIZE,
        ZPLUGIN_HEADER.size,
        data_offset,
        cursor,
        bytes(32),
        sha256_bytes(before),
        sha256_bytes(after),
        body_hash.digest(),
    )
    return header + b"".join(rec_table_parts) + b"".join(payload_parts), rec_meta


def replay_saplugin_v6(plugin_bytes: bytes, stock_eg: bytes) -> tuple[bytes, dict]:
    """Independently verify AnyZcam SAPLUGIN v6 header, body SHA-256, old/new CRCs, and replay onto stock_eg."""
    _require(len(plugin_bytes) >= ZPLUGIN_HEADER.size, "Truncated .zplugin header")
    (magic, ver, hdr_sz, rec_sz, reserved0, rec_count, region_id, fw_ver, flags,
     vendor_b, model_b, length, rec_off, data_off, file_len, _pkg_hash,
     orig_sha, patched_sha, body_sha) = ZPLUGIN_HEADER.unpack_from(plugin_bytes, 0)
    _require((magic, ver, hdr_sz, rec_sz, reserved0, flags) == (
        ZPLUGIN_MAGIC, ZPLUGIN_VERSION, ZPLUGIN_HEADER.size, ZPLUGIN_RECORD.size, 0, 0),
        "Invalid SAPLUGIN v6 header or record format")
    _require(region_id == ZPLUGIN_REGION_NOR_EG, f"Unexpected region_id={region_id}")
    _require(fw_ver == ZPLUGIN_FW_Z5II_C120, f"Unexpected fw_ver={fw_ver:#x}")
    _require(length == EG_SIZE and rec_off == ZPLUGIN_HEADER.size, "Unexpected EG length or record offset")
    _require(data_off == rec_off + rec_count * ZPLUGIN_RECORD.size, "Invalid data_off")
    _require(file_len == len(plugin_bytes) and data_off <= file_len, "Plugin total size mismatch")
    _require(sha256_bytes(memoryview(plugin_bytes)[rec_off:]) == body_sha, "Plugin body SHA-256 mismatch")
    _require(sha256_bytes(stock_eg) == orig_sha, "Plugin original_sha256 does not match stock EG")

    _require(vendor_b == _encode_id32("Nikon", "vendor") and model_b == _encode_id32("Z5II", "model")
             and not any(_pkg_hash) and rec_count and len(stock_eg)==EG_SIZE, "unexpected v6 identity")
    cursor, last = data_off, -1
    replayed = bytearray(stock_eg)
    touched_units: set[int] = set()
    pos = rec_off
    for idx in range(rec_count):
        rec_region, rlen, dst_off, src_off, old_crc, new_crc = ZPLUGIN_RECORD.unpack_from(plugin_bytes, pos)
        pos += ZPLUGIN_RECORD.size
        _require(rec_region == ZPLUGIN_REGION_NOR_EG, f"Record[{idx}] region mismatch: {rec_region}")
        _require(rlen > 0 and dst_off + rlen <= EG_SIZE, f"Record[{idx}] out of EG bounds")
        _require(data_off <= src_off and src_off + rlen <= len(plugin_bytes), f"Record[{idx}] out of plugin bounds")
        _require(crc32_u32(memoryview(stock_eg)[dst_off : dst_off + rlen]) == old_crc,
                 f"Record[{idx}] pre-image CRC-32 mismatch")
        chunk = plugin_bytes[src_off : src_off + rlen]
        _require(crc32_u32(chunk) == new_crc, f"Record[{idx}] post-image CRC-32 mismatch")
        _require(src_off == cursor and dst_off > last and
                 all(a != b for a,b in zip(stock_eg[dst_off:dst_off+rlen], chunk, strict=True)),
                 "overlap, noncanonical offset or source-equal literal")
        cursor += rlen
        last = dst_off+rlen
        replayed[dst_off : dst_off + rlen] = chunk
        u_first = (EG_OFFSET + dst_off) // UNIT_SIZE
        u_last = (EG_OFFSET + dst_off + rlen - 1) // UNIT_SIZE
        for u in range(u_first, u_last + 1):
            touched_units.add(u)

    _require(cursor == file_len, "unused plugin bytes")
    _require(sha256_bytes(replayed) == patched_sha, "Replayed EG SHA-256 mismatch")
    units_sorted = sorted(touched_units)
    _require(all(SAFE_UNIT_MIN <= u <= SAFE_UNIT_MAX for u in units_sorted),
             f"Touched units outside safe window [{SAFE_UNIT_MIN}..{SAFE_UNIT_MAX}]: {units_sorted}")
    return bytes(replayed), {
        "version": ver,
        "vendor": vendor_b.rstrip(b"\x00").decode("ascii"),
        "model": model_b.rstrip(b"\x00").decode("ascii"),
        "fw_version": f"0x{fw_ver:08X}",
        "unit_bytes": UNIT_SIZE,
        "record_count": rec_count,
        "touched_phys_nor_units": units_sorted,
        "replayed_eg_sha256": sha256_hex(replayed),
    }


# Outgoing BL edges and DataService caller edges distinguish matching
# prologues. Unconditional tail transfers are validated separately.
CALLS = {
    0x402e34a4: 0x402e73b0, 0x402e3638: 0x402ec668,
    0x40d6f55c: 0x40d6f578, 0x40d6f69c: 0x40d6f17c,
    0x40d6f934: 0x40d7367c, 0x40d6fa08: 0x40d72d6c,
    0x40d6fa98: 0x40d73904, 0x40d6fac0: 0x40d738ac,
    0x40fe6990: 0x40d6f870, 0x40fe6ab8: 0x40d6f958,
    0x40fe69cc: 0x40d6e3cc, 0x40fe6adc: 0x40d6f484,
}
TAILS = {0x40d6e3dc: 0x40d6f634, 0x40d6e3f0: 0x40d6f484, 0x40d6e404: 0x40d6fa2c}


def check_sites(eg, full=False):
    sites = {**m2_sites.SITES, **m2_sites.FULL_EXTRA} if full else m2_sites.SITES
    for name, (site, short, long) in sites.items():
        offset = site - EG_BASE_VA
        for n, digest in ((16, short), (64, long)):
            _require(sha256_hex(eg[offset:offset+n]) == digest, f"{name}: wrong {n}B prefix")

    for table, link in ((CALLS, 1 << 31), (TAILS, 0)):
        for site, dest in table.items():
            word, = struct.unpack_from("<I", eg, site-EG_BASE_VA)
            _require(word == (encode_arm64_b(site, dest) | link), f"call chain at {site:#x}")


def materialize(eg: bytes, fragment: bytes, recipe: dict, profile: str) -> bytes:
    """Shared QEMU and offline packager relocation. All offsets relative to U31+0x8000."""
    if profile == "m5a-furrykon":
        import m5a_build
        return m5a_build.materialize(eg, fragment, recipe)
    if profile == "m4-furrykon":
        import m4_build
        return m4_build.materialize(eg, fragment, recipe)
    origin = DEFAULT_LOADER_ORIGIN
    expected = {"dispatch": [DISPATCH_SITE_VA, 0x401fd000, 0x5004],
                "ptp": [PTP_TAIL_SITE_VA, origin, 24]}
    if profile in v050.UNITS:
        expected = v050.hooks(profile)
        v050.check_pages(eg)
        if profile in v050.WAVE:
            v050.v051.check(eg)
    if profile in ("m2-base", "m2-full"):
        for name, site, offset in (m2_sites.full_hooks() if profile == "m2-full" else m2_sites.guards()):
            expected[name] = [site, origin + offset, offset + 112]
    if profile in ("m1-menu", "m2-base", "m2-dynamic", "m2-full"):
        expected["text"] = [TEXT_SITE_VA, origin+40, 52]
    _require(profile in PROFILES and recipe.get("profile")==profile and
             recipe.get("schema")=="fenestra-z5ii.m1-fragment/v1" and
             recipe.get("origin")==hex(origin) and recipe.get("control")==hex(CONTROL_PAGE_VA)
             and recipe.get("hooks")==expected, "incorrect M1 layout or profile")
    _require(len(eg)==EG_SIZE and sha256_hex(eg)==recipe.get("firmware")==STOCK_EG_SHA256,
             "wrong firmware")
    limit = 0xf000 if profile in v050.UNIFIED else CONTROL_PAGE_VA-origin
    _require(0x500c <= len(fragment) <= limit and
             recipe.get("fragment_sha256")==sha256_hex(fragment), "bad fragment")
    start = origin-EG_BASE_VA
    _require(not any(eg[UNIT31_VA_MIN-EG_BASE_VA:CONTROL_PAGE_END-EG_BASE_VA]), "dirty Unit 31")
    if profile in ("m2-base", "m2-dynamic", "m2-full"):
        check_sites(eg, profile == "m2-full")
    image = bytearray(eg)
    high = fragment[:0x7000] if profile in v050.UNIFIED else fragment
    image[start:start+len(high)] = high
    if profile in v050.v060.UNITS:
        v050.v060.apply(image, eg, fragment[0x7000:], recipe["v052"])
    elif profile in v050.v052.UNITS:
        v050.v052.apply(image, eg, fragment[0x7000:], recipe["v052"])
    for name, (site, entry, slot) in expected.items():
        if name=="tkhd" or name in v050.v051.CALLS:
            word, = struct.unpack_from("<I", eg, site-EG_BASE_VA)
            target = v050.v051.CALLS.get(name,0x40ce6680)
            _require(word == encode_arm64_b(site,target)|0x80000000, "unexpected call "+name)
            struct.pack_into("<I",image,site-EG_BASE_VA,encode_arm64_b(site,entry)|0x80000000)
            continue
        _require(fragment[slot:slot+4]==bytes(4) and
                 decode_arm64_b(origin+slot+4, struct.unpack_from("<I",fragment,slot+4)[0])==site+4,
                 "bad displaced slot or continuation: "+name)
        word, = struct.unpack_from("<I", eg, site-EG_BASE_VA)
        if name=="ptp":
            # A relative B cannot be copied verbatim to another PC.
            dest = decode_arm64_b(site,word)
            _require(dest==0x40803b7c, "unexpected PTP lookup")
            word = encode_arm64_b(origin+slot,dest)
        struct.pack_into("<I",image,start+slot,word)
        struct.pack_into("<I",image,site-EG_BASE_VA,encode_arm64_b(site,entry))
    if profile in v050.UNITS:
        off=PTP_TAIL_SITE_VA-EG_BASE_VA
        unit=off&~65535
        if profile in (v050.RELEASE,v050.v051.RELEASE):
            _require(image[unit:unit+65536]==eg[unit:unit+65536] and
                     b"fenestra-z5ii" not in fragment[:0x5000],"Release static PTP")
        else:
            _require(decode_arm64_b(PTP_TAIL_SITE_VA,struct.unpack_from("<I",image,off)[0])==origin and
                     b"fenestra-z5ii" in fragment[:0x5000],"missing Dev PTP")
    return bytes(image)


def m5a_history(plugin):
    # One inverse header per physical fragment, including runs crossing units.
    records, = struct.unpack_from("<I", plugin, 16)
    literal = undo = 0
    for i in range(records):
        size, offset = struct.unpack_from("<IQ", plugin, 260+32*i)
        literal += size
        undo += 1 + ((offset & 65535)+size-1)//65536
    used = 137216 + 2048*((literal+8*undo+2047)//2048)
    _require(used <= 253952, f"M5-A SAPHIST2 {used} exceeds 253952 ({records=} {literal=} {undo=})")
    return dict(records=records, lit_bytes=literal, inverse_records=undo,
                saphist2=used, saphist2_free=262144-used, hardware_target=False)


def build_m1_loader_zplugin(stock, fragment, recipe, profile):
    image = materialize(stock, fragment, recipe, profile)
    plugin, _ = pack_saplugin_v6(stock, image)
    replay, info = replay_saplugin_v6(plugin, stock)
    _require(replay == image and info["touched_phys_nor_units"] == PROFILES[profile],
             "M1 replay or physical unit mismatch")
    info.update(profile=profile, source_equal_literal_bytes=0,
                physical_camera_verified=(profile in ("m1-core", "m1-menu", "m2-dynamic")),
                experimental_no_go=(profile in ("m2-base", "m2-full", "m4-furrykon", "m5a-furrykon")),
                plugin_bytes=len(plugin), sha256=sha256_hex(plugin))
    if profile == "m5a-furrykon" or profile in v050.UNITS:
        info.update(experimental_no_go=True)
        info.update(m5a_history(plugin))
    if profile in v050.v060.UNITS:
        _require(info["saphist2"] <= 190464, "v070 exceeds SAPHIST2 budget")
    return plugin, info


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--p0", required=True, type=Path)
    cli.add_argument("--profile", "--m1-profile", choices=PROFILES, required=True)
    cli.add_argument("--build", type=Path, required=True, help="M1 output directory")
    cli.add_argument("--out", type=Path, required=True)
    cli.add_argument("--unsafe-experimental-m2-base", action="store_true",
                     help="Override safety block for parked NO-GO 5-unit m2-base profile (emulation only)")
    args = cli.parse_args()
    if args.profile == "m2-base" and not args.unsafe_experimental_m2_base:
        cli.error("m2-base (5-unit Safe Format / VNVM) is parked NO-GO for physical cameras; "
                  "use --profile m2-dynamic (or pass --unsafe-experimental-m2-base for offline study)")
    if args.out.suffix != ".zplugin":
        cli.error("expected a new .zplugin path")
    manifest = json.loads((args.build / "manifest.json").read_bytes())
    _require(manifest.get("m1_profile") == args.profile, "wrong build profile")
    if args.profile in v050.UNITS:
        _require(manifest.get("experimental_no_go") is True and manifest.get("hardware_target") is False
                 and manifest.get("nor_units") == PROFILES[args.profile], "v050 emulation gate")
    if args.profile == "m5a-furrykon":
        import m5a_build
        _require(manifest.get("experimental_no_go") is True and manifest.get("hardware_target") is False
                 and manifest.get("m5a") == m5a_build.metadata(), "M5-A gate or input drift")
    files = {}
    rc2=args.profile in v050.v060.UNITS
    if rc2:
        for sample in ("FENESTRA/hello.wlm","FENESTRA/demo.wlm"):
            _require(sample not in manifest["files"] and not (args.build/sample).exists(),
                     "unexpected sample: " + sample)
    for name in ("qemu/recipe.json", "qemu/loader.fragment", "FENESTRA/BOOT.BIN",
                 "FENESTRA/PORTS/P_D6280B.BIN", *(("FENESTRA/hello.wlm",) if not rc2 else ())):
        data = (args.build/name).read_bytes()
        _require(manifest["files"][name] == {"bytes": len(data), "sha256": sha256_hex(data)},
                 "manifest mismatch: " + name)
        files[name] = data
    if args.profile in (*v050.UNITS, "m2-base", "m2-dynamic", "m2-full", "m4-furrykon", "m5a-furrykon"):
        for name in ("FENESTRA/demo.wlm", "FENESTRA/fk754.wlm"):
            if rc2 and name.endswith("demo.wlm"):
                continue
            if name.endswith("fk754.wlm") and name not in manifest["files"]:
                continue
            data = (args.build/name).read_bytes()
            _require(manifest["files"][name] == {"bytes": len(data), "sha256": sha256_hex(data)},
                     "manifest mismatch: " + name)
    recipe = json.loads(files["qemu/recipe.json"])
    _require(recipe["build_tag"] == manifest["build_tag"], "mismatched build tag")
    plugin, info = build_m1_loader_zplugin(load_stock_eg(args.p0), files["qemu/loader.fragment"],
                                           recipe, args.profile)
    with args.out.open("xb") as f:
        f.write(plugin)
    print(json.dumps(info, sort_keys=True))


if __name__ == "__main__":
    main()
