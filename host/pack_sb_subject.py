#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Package compiled EXPEED 7 straight-barrel PCNNP payloads into ZSB1 or Z8M1(flags=1) SD cards."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
from zlib import crc32

ID = b"ye602a.furrykon"
PARTS = 0x280D0
SB_MIN = 0x20
SB_MAX = 0x1781C6
SB_HDR = 0xB0
SB_TOTAL_MAX = 0x178280


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise ValueError(msg)


def align16(n: int) -> int:
    return (n + 15) & ~15


def extract_payload(raw: bytes) -> bytes:
    if raw.startswith(b"PCNNP\x00\x00\x00"):
        hdr_len = struct.unpack_from("<I", raw, 0x18)[0]
        pay_len = struct.unpack_from("<I", raw, 0x20)[0]
        tot_len = struct.unpack_from("<I", raw, 0x28)[0]
        require(hdr_len == SB_HDR and tot_len == len(raw) and align16(hdr_len + pay_len) == tot_len,
                "invalid PCNNP container")
        require(not any(raw[hdr_len + pay_len:]), "non-zero PCNNP alignment tail")
        return raw[hdr_len:hdr_len + pay_len]
    if raw.startswith(b"Z8M1"):
        require(len(raw) >= 64, "truncated Z8M1")
        require(crc32(raw[:60]) == struct.unpack_from("<I", raw, 60)[0], "bad Z8M1 header crc")
        pay_len, pay_crc = struct.unpack_from("<II", raw, 16)
        payload = raw[64:]
        require(len(payload) == pay_len and crc32(payload) == pay_crc, "bad Z8M1 payload")
        return payload
    raise ValueError("expected PCNNP or Z8M1 input")


def pack_zsb1(payload: bytes, en: str = "FK2 S05", zh: str = "FK2 S05",
              id_bytes: bytes = ID, parts: int = PARTS) -> bytes:
    n = len(payload)
    require(SB_MIN <= n <= SB_MAX and (n & 1) == 0 and align16(SB_HDR + n) <= SB_TOTAL_MAX,
            f"invalid straight-barrel payload len {n}")
    require(1 <= len(en) <= 11 and len(zh) <= 11, "labels must be <= 11 UTF-16 code units")
    h = bytearray(256)
    struct.pack_into("<4sHHIII4BI", h, 0, b"ZSB1", 1, 754, n,
                     crc32(payload) & 0xFFFFFFFF, crc32(id_bytes) & 0xFFFFFFFF,
                     3, 0, 0, 1, parts)
    en_b = en.encode("utf-16le")
    zh_b = zh.encode("utf-16le")
    h[28:28 + len(en_b)] = en_b
    h[52:52 + len(zh_b)] = zh_b
    h[76:108] = hashlib.sha256(payload).digest()
    struct.pack_into("<I", h, 252, crc32(h[:252]) & 0xFFFFFFFF)
    return bytes(h) + payload


def pack_z8m1_sb(payload: bytes) -> bytes:
    n = len(payload)
    require(SB_MIN <= n <= SB_MAX and (n & 1) == 0 and align16(SB_HDR + n) <= SB_TOTAL_MAX,
            f"invalid straight-barrel payload len {n}")
    hdr_wo_crc = struct.pack("<4s8I24s", b"Z8M1", 1, 4, 1, n,
                             crc32(payload) & 0xFFFFFFFF, 0, SB_HDR, 754, bytes(24))
    return hdr_wo_crc + struct.pack("<I", crc32(hdr_wo_crc) & 0xFFFFFFFF) + payload


def af_config(slot: int, bh: bool = True, wolf: bool = True) -> bytes:
    require(0 <= slot <= 8, "slot out of range")
    data = struct.pack("<4sHH4B", b"AFC1", 1, 16, slot, int(bh), int(wolf), 0)
    return data + struct.pack("<I", crc32(data) & 0xFFFFFFFF)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--input", type=Path, required=True, help="Compiled PCNNP or Z8M1 .bin")
    ap.add_argument("--out", type=Path, required=True, help="Output file or card dir")
    ap.add_argument("--format", choices=("zsb1", "z8m1-sb"), default="zsb1")
    ap.add_argument("--slot", type=int, default=2, choices=range(1, 9))
    ap.add_argument("--en", default="FK2 S05")
    ap.add_argument("--zh", default="FK2 S05")
    ap.add_argument("--rank", type=Path, default=None, help="Optional 48,068 B rank table")
    ap.add_argument("--card-dir", action="store_true", help="Write full FENESTRA/SUBJECT/S0x.{ZSP,RNK,CRC} tree")
    ap.add_argument("--write-cfg", type=int, default=None, help="Optional AF.CFG initial slot")
    args = ap.parse_args()

    payload = extract_payload(args.input.read_bytes())
    blob = pack_zsb1(payload, args.en, args.zh) if args.format == "zsb1" else pack_z8m1_sb(payload)
    pay_crc = crc32(payload) & 0xFFFFFFFF
    pay_sha = hashlib.sha256(payload).hexdigest()

    if args.card_dir:
        sub = args.out / "FENESTRA" / "SUBJECT"
        sub.mkdir(parents=True, exist_ok=True)
        zsp_path = sub / f"S0{args.slot}.ZSP"
        zsp_path.write_bytes(blob)
        files = {f"FENESTRA/SUBJECT/S0{args.slot}.ZSP": {"bytes": len(blob), "sha256": hashlib.sha256(blob).hexdigest()}}
        if args.rank is not None:
            rk = args.rank.read_bytes()
            require(len(rk) == 48068, "rank table must be 48,068 B")
            (sub / f"S0{args.slot}.RNK").write_bytes(rk)
            crc_pair = struct.pack("<II", pay_crc, crc32(rk) & 0xFFFFFFFF)
            (sub / f"S0{args.slot}.CRC").write_bytes(crc_pair)
            files[f"FENESTRA/SUBJECT/S0{args.slot}.RNK"] = {"bytes": len(rk), "sha256": hashlib.sha256(rk).hexdigest()}
            files[f"FENESTRA/SUBJECT/S0{args.slot}.CRC"] = {"bytes": 8, "sha256": hashlib.sha256(crc_pair).hexdigest()}
        if args.write_cfg is not None:
            cfg_dir = args.out / "FURRYKON"
            cfg_dir.mkdir(parents=True, exist_ok=True)
            cfg = af_config(args.write_cfg)
            (cfg_dir / "AF.CFG").write_bytes(cfg)
            files["FURRYKON/AF.CFG"] = {"bytes": 16, "sha256": hashlib.sha256(cfg).hexdigest()}
        print(json.dumps({
            "format": args.format,
            "slot": args.slot,
            "payload_bytes": len(payload),
            "total_pcnnp_bytes": align16(SB_HDR + len(payload)),
            "payload_crc32": f"0x{pay_crc:08x}",
            "payload_sha256": pay_sha,
            "files": files,
        }, indent=2))
    else:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_bytes(blob)
        print(json.dumps({
            "format": args.format,
            "out": str(args.out),
            "bytes": len(blob),
            "payload_bytes": len(payload),
            "payload_crc32": f"0x{pay_crc:08x}",
            "payload_sha256": pay_sha,
        }, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
