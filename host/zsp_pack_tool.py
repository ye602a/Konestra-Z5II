#!/usr/bin/env python3
"""Offline Konestra Subject Pack v1 builder, reader and card selector. Python >=3.10."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import stat
import struct
import sys
import zlib

MODEL, RANK, MAX, TOP = 1540550, 48068, 1600000, 201
ICONS = {0x1693: (72, 36), 0x169F: (24, 32), 0x16A0: (28, 36), 0x16A1: (64, 32)}
CFG = "FURRYKON/ACTIVE.CFG"
REQ = "FURRYKON/Z5II.REQ"
LEGACY = "FWEXT/PCNNP754.BIN"
STOCK_SHA = "66a34f2456804699256b3c9d79da3bb241e2d5b617877b18948c37bdd898d32d"
RANK_SHA = "3f5bb2f98df106cbaa2e0a3b7e4e4a282f675774138f88bf5496c12de2919a32"
SKELETON_SHA = "7d6a5d53ab4832ce3d9425b9fe5ddbb2acf0d0a75eaeebdbff57d0ea2a8bdf20"
HEAD = struct.Struct("<4sHHIIII32sII")
AF = struct.Struct("<8BI")
AF_KEYS = ("min_eye_px", "bh02d_enable", "rank_mode", "scene", "style", "options", "parts")
PNGSIG = b"\x89PNG\r\n\x1a\n"
crc = zlib.crc32


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def regular(path, cap):
    path = Path(path)
    st = path.lstat()
    check(stat.S_ISREG(st.st_mode) and not reparse(st) and st.st_size <= cap, f"invalid file/size {path}")
    with path.open("rb") as src:
        data = src.read(cap + 1)
    check(len(data) == st.st_size, f"changed size {path}")
    return data


def reparse(st):
    return getattr(st, "st_file_attributes", 0) & 1024


def geometry():
    src = (Path(__file__).resolve().parents[1]/"port-z5ii/zsp/zsp_geometry.inc").read_text(encoding="utf-8")
    table, index = src.split("const uint8_t zsp_order[1769]={")
    lut = [tuple(map(int, m)) for m in re.findall(r"\{(\d+),(\d+),(\d+)\}", table)]
    keys = [int(n) for n in re.findall(r"\d+", index)]
    check(len(lut) == 36 and len(keys) == 1769 and max(keys) < 36, "geometry indices")
    rows = [lut[n] for n in keys]
    raw = b"".join(struct.pack("<3H", *r) for r in rows)
    check(len(raw) == 10614 and sha256(raw).hexdigest() == SKELETON_SHA, "untrusted geometry")
    return rows


ROWS = geometry()


def spans():
    pos = 0
    for count, mutable, fixed in ROWS:
        for _ in range(count):
            yield pos, pos + mutable * 2, pos + (mutable + fixed) * 2
            pos += (mutable + fixed) * 2
    check(pos == MODEL, "geometry length")


def references(model=None, rank=None):
    # Deliberately distinct from real fixed words. No embedded reference bytes.
    if model is None:
        check(rank is None, "rank reference requires stock reference")
        return bytes(MODEL), bytes(RANK)
    data = regular(model, MODEL)
    check(sha256(data).hexdigest() == STOCK_SHA, "untrusted stock payload")
    table = None
    if rank is not None:
        table = regular(rank, RANK)
        check(sha256(table).hexdigest() == RANK_SHA, "untrusted rank reference")
    return data, table


def validate_model(data, ref):
    check(len(data) == MODEL, "payload size")
    for a, b, end in spans():
        check(data[b:end] == ref[b:end], f"fixed span mismatch at {b}")
        for (word,) in struct.iter_unpack("<H", data[a:b]):
            mag = word & 0x7fff
            if mag and not 0x400 <= mag < 0x7c00:
                raise ValueError(f"invalid FP16 in span {a}")


def read_z8(data, ref):
    check(len(data) == MODEL + 64, "Z8M1 size")
    body = data[64:]
    check(data[:60] == struct.pack("<4s8I24x", b"Z8M1", 1, 4, 0, MODEL, crc(body), 0, 176, 754)
          and crc(data[:60]) == struct.unpack_from("<I", data, 60)[0], "Z8M1 header/CRC")
    validate_model(body, ref)
    return body


def validate_rank(data, ref):
    check(ref is not None and len(data) == RANK and data[:24] == ref[:24] and
          data[-32:] == ref[-32:], "RANK754 reference/envelope")
    for i, (x,) in enumerate(struct.iter_unpack("<I", data[24:-32])):
        check(x & 0x7f800000 != 0x7f800000 and (i < 12000 or x <= 0x3f800000), "RANK754 FP32")


def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc(tag + data))


def png(tag, pixels):
    w, h = ICONS[tag]
    check(len(pixels) == w * h, "pixels")
    raw = b"".join(b"\0" + pixels[i:i+w] for i in range(0, w*h, w))
    stream = (b"\x78\x01\x01" + struct.pack("<HH", len(raw), 65535-len(raw))
              + raw + struct.pack(">I", zlib.adler32(raw)))
    return (PNGSIG + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0))
            + chunk(b"IDAT", stream) + chunk(b"IEND", b""))


def normalize(tag, data):
    """Accept non-interlaced Gray8, strip ancillary metadata, re-encode canonically."""
    w, h = ICONS[tag]
    check(data.startswith(PNGSIG), "PNG signature")
    pos, stage, blocks = 8, 0, []
    while pos < len(data):
        check(len(data)-pos >= 12, "PNG truncated")
        n, kind = struct.unpack_from(">I4s", data, pos)
        check(n <= len(data)-pos-12, "PNG chunk length")
        part = data[pos+8:pos+8+n]
        check(crc(kind + part) == struct.unpack_from(">I", data, pos+8+n)[0], "PNG CRC")
        pos += 12+n
        if stage == 0:
            check(kind == b"IHDR" and part == struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0), "Gray8 size")
            stage = 1
        elif kind == b"IDAT":
            check(stage in (1, 2), "PNG order")
            blocks.append(part)
            stage = 2
        elif kind == b"IEND":
            check(stage >= 2 and not part and pos == len(data), "PNG end")
            stage = 4
        else:
            check(kind[0] & 32 and kind not in (b"acTL", b"fcTL", b"fdAT", b"tRNS"), "PNG type")
            if stage == 2:
                stage = 3
    check(stage == 4, "PNG incomplete")
    size = h*(w+1)
    dec = zlib.decompressobj()
    buf = dec.decompress(b"".join(blocks), size+1)
    check(len(buf) == size and dec.eof and not dec.unused_data, "PNG compressed length")
    out = bytearray()
    for row in range(h):
        f = buf[row*(w+1)]
        check(f <= 4, "PNG filter")
        for x in range(w):
            a = out[-1] if x else 0
            b = out[-w] if row else 0
            c = out[-w-1] if row and x else 0
            pred = a+b-c
            paeth = min((a, b, c), key=lambda v: abs(pred-v))
            out.append((buf[row*(w+1)+x+1] + (0, a, b, (a+b)//2, paeth)[f]) & 255)
    return png(tag, out)


def af_bytes(values, ranked):
    check(type(values) is dict and set(values) <= set(AF_KEYS), "unknown AF key")
    params = dict(zip(AF_KEYS, (2, False, int(ranked), 3, 0, 0, 0)))
    params.update(values)
    eye, bh, rank, scene, style, options, parts = params.values()
    check(type(bh) is bool and all(type(v) is int for v in (eye, rank, scene, style, options, parts)),
          "AF types")
    check(1 <= eye <= 64 and rank == int(ranked) and 0 <= scene < 4 and 0 <= style < 4
          and 0 <= options < 16 and 0 <= parts < 2**18, "AF range")
    src = [(parts >> shift) & 7 for shift in range(0, 18, 3)]
    used = [x for x in src if x]
    check(7 not in used and len(used) == len(set(used)), "invalid parts")
    return AF.pack(eye, bh, rank, scene, style, options, 0, 0, parts)


def af_dict(blob, ranked):
    eye, bh, rank, scene, style, options, _, _, parts = AF.unpack(blob)
    d = dict(zip(AF_KEYS, (eye, bool(bh), rank, scene, style, options, parts)))
    check(af_bytes(d, ranked) == blob, "AF noncanonical")
    return d


def assemble(items, flags, revision=1):
    check(1 <= revision <= 0xffffffff, "revision")
    body = b"".join(struct.pack("<II", tag, len(data)) + data for tag, data in items)
    h = HEAD.pack(b"KSP1", 1, 754, len(body)+64, flags, crc(items[0][1]), revision,
                  sha256(body).digest(), crc(body), 0)
    return h[:60] + struct.pack("<I", crc(h[:60])) + body


def parse(data, refs):
    check(64 <= len(data) <= MAX, "KSP1 size")
    magic, version, model, total, flags, ident, rev, sha, checksum, hc = HEAD.unpack_from(data)
    check((magic, version, model, total) == (b"KSP1", 1, 754, len(data)) and rev and flags <= 7,
          "KSP1 header")
    check(crc(data[:60]) == hc and crc(data[64:]) == checksum, "KSP1 CRC")
    check(sha256(data[64:]).digest() == sha, "KSP1 SHA")
    ranked = bool(flags & 1)
    lengths = {1: -64, 2: -11, 3: -33}
    if flags & 4:
        lengths[4] = 12
    if ranked:
        lengths.update({5: RANK, 6: TOP})
    if flags & 2:
        lengths.update({tag: 68+(w+1)*h for tag, (w, h) in ICONS.items()})
    lengths[11] = MODEL
    pos, parts = 64, {}
    for tag, size in lengths.items():
        check(len(data)-pos >= 8, "truncated TLV")
        typ, n = struct.unpack_from("<II", data, pos)
        pos += 8
        check(typ == tag and n <= len(data)-pos and (0 < n <= -size if size < 0 else n == size),
              f"TLV type/length {tag}")
        parts[tag] = data[pos:pos+n]
        pos += n
    check(pos == len(data), "KSP1 trailing data")
    check(re.fullmatch(rb"[a-z0-9._-]{1,64}", parts[1]) and crc(parts[1]) == ident, "subject id")
    en, zh = parts[2].decode("ascii"), parts[3].decode("utf-8")
    check(re.fullmatch(r"[ -~]{1,11}", en) and re.fullmatch(r"[ -~\u4e00-\u9fff]{1,11}", zh), "name")
    af = af_dict(parts.get(4, af_bytes({}, ranked)), ranked)
    if ranked:
        validate_rank(parts[5], refs[1])
        check(parts[6] == b"\x01\x20"+bytes(199), "Top-32 declaration")
    if flags & 2:
        for tag in ICONS:
            check(normalize(tag, parts[tag]) == parts[tag], "PNG noncanonical")
    validate_model(parts[11], refs[0])
    info = dict(id=parts[1].decode(), id_crc=ident, en=en, zh=zh, revision=rev, flags=flags, af=af,
                bytes=len(data), key=sha256(data[:64]).hexdigest(), sha256=sha256(data).hexdigest(),
                segments={f"{tag:04X}": {"length": len(d), "sha256": sha256(d).hexdigest()}
                          for tag, d in parts.items()})
    return info, parts


def unique(pairs):
    d = dict(pairs)
    check(len(d) == len(pairs), "duplicate JSON key")
    return d


def make(args, refs):
    model = read_z8(regular(args.z8, MODEL+64), refs[0])
    items = [(1, args.id.encode()), (2, args.en.encode()), (3, args.zh.encode())]
    flags = int(bool(args.rank)) + 2*bool(args.icons) + 4*bool(args.policy)
    if args.policy:
        policy = json.loads(regular(args.policy, 4096).decode(), object_pairs_hook=unique)
        items.append((4, af_bytes(policy, bool(args.rank))))
    if args.rank:
        items.extend([(5, regular(args.rank, RANK)), (6, b"\x01\x20"+bytes(199))])
    if args.icons:
        for tag in ICONS:
            items.append((tag, normalize(tag, regular(Path(args.icons)/f"{tag:04X}.PNG", 1048576))))
    items.append((11, model))
    data = assemble(items, flags, args.revision)
    parse(data, refs)
    return data


def card_path(root, rel):
    p = Path(root)
    st = p.lstat()
    check(stat.S_ISDIR(st.st_mode) and not reparse(st), "invalid card root")
    for part in rel.split("/"):
        p /= part
        try:
            st = p.lstat()
        except FileNotFoundError:
            continue
        check(not stat.S_ISLNK(st.st_mode) and not reparse(st), f"link refused {p}")
    return p


def exists(path):
    try:
        path.lstat()
        return True
    except FileNotFoundError:
        return False


def safety(root):
    blocked = []
    for name in ("", "FWEXT", "FENESTRA", "FURRYKON"):
        folder = card_path(root, name)
        if not exists(folder):
            continue
        for path in folder.iterdir():
            f = path.name.upper()
            if (f in ("SAFE.FLG", "SAFE.FLAG", "OBSERVE.FLG", "OBSERVE.FLAG")
                    or (name == "FURRYKON" and f.endswith(".FLA"))):
                blocked.append(str(path))
    return blocked


def atomic_file(path, data, guard=lambda: None):
    path = Path(path)
    if exists(path):
        st = path.lstat()
        check(stat.S_ISREG(st.st_mode) and not reparse(st), "unsafe target")
    tmp = path.with_suffix(".TMP")
    check(tmp != path, "invalid staging name")
    with tmp.open("xb") as f:
        try:
            check(f.write(data) == len(data), "short write")
            f.flush()
            os.fsync(f.fileno())
        except BaseException:
            f.close()
            tmp.unlink()
            raise
    try:
        check(regular(tmp, len(data)) == data, "staging readback")
        guard()
        os.replace(tmp, path)
        if os.name == "posix":
            fd = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
            try:
                os.fsync(fd)
            finally:
                os.close(fd)
        check(regular(path, len(data)) == data, "target readback")
    except BaseException:
        tmp.unlink(missing_ok=True)
        raise


def marker(slot, key=bytes(32)):
    check(0 <= slot <= 8 and len(key) == 32 and (slot or key == bytes(32)), "invalid choice")
    raw = struct.pack("<4sI32sI", b"KAC1", slot, key, 0)
    return raw + struct.pack("<I", crc(raw))


def catalog(root, refs):
    rows = {0: dict(en="Stock Airplane", zh="原厂飞机", key=bytes(32).hex())}
    ids = set()
    for slot in range(1, 9):
        try:
            f = card_path(root, f"FENESTRA/SUBJECT/S{slot:02}.ZSP")
            if not exists(f):
                continue
            info, _ = parse(regular(f, MAX), refs)
            check(info["id_crc"] not in ids, "duplicate id CRC")
            ids.add(info["id_crc"])
            rows[slot] = {k: info[k] for k in ("id", "revision", "en", "zh", "key")}
        except (OSError, ValueError, zlib.error) as err:
            rows[slot] = dict(error=str(err))
    return rows


def guard_cards(root, peer):
    check(not safety(root), "SAFE/OBSERVE on owner")
    if peer:
        check(not safety(peer), "SAFE/OBSERVE on peer")
        check(not any(exists(card_path(peer, name)) for name in (CFG, REQ)), "peer intent")


def card_state(root, peer, refs, slot=None):
    rows = catalog(root, refs)
    result = dict(slots=rows, peer_checked=bool(peer), boot=0)
    if slot is not None:
        guard_cards(root, peer)
        check(slot in rows and "key" in rows[slot], "slot unavailable")
        dst = card_path(root, CFG)
        dst.parent.mkdir(exist_ok=True)
        raw = marker(slot, bytes.fromhex(rows[slot]["key"]))
        if not (exists(dst) and dst.lstat().st_size == 48 and regular(dst, 48) == raw):
            atomic_file(dst, raw, lambda: guard_cards(root, peer))
    try:
        guard_cards(root, peer)
        cfg = card_path(root, CFG)
        if exists(cfg):
            raw = regular(cfg, 48)
            check(len(raw) == 48, "CFG size")
            s = struct.unpack_from("<I", raw, 4)[0]
            check(s in rows and "key" in rows[s] and raw == marker(s, bytes.fromhex(rows[s]["key"])),
                  "invalid/stale CFG")
            result.update(boot=s, source=CFG)
        elif exists(card_path(root, REQ)):
            req = regular(card_path(root, REQ), 1)
            check(req in (b"1", b"3"), "invalid REQ")
            payload = read_z8(regular(card_path(root, LEGACY), MODEL+64), refs[0])
            result.update(boot="legacy-candidate", request=req.decode(), source=LEGACY,
                          payload_sha256=sha256(payload).hexdigest())
    except (OSError, ValueError) as err:
        if slot is not None:
            raise
        result.update(blocked=str(err))
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--reference", help="trusted raw stock payload, omitted = synthetic only")
    common.add_argument("--rank-reference", help="trusted stock RANK for real ranked data")
    sub = parser.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("pack", parents=[common])
    p.add_argument("z8")
    p.add_argument("output")
    for k in ("id", "en", "zh"):
        p.add_argument("--"+k, required=True)
    p.add_argument("--revision", type=int, default=1)
    p.add_argument("--rank")
    p.add_argument("--icons")
    p.add_argument("--policy")
    for cmd in ("inspect", "verify"):
        sub.add_parser(cmd, parents=[common]).add_argument("file")
    for cmd in ("list-card", "select"):
        p = sub.add_parser(cmd, parents=[common])
        p.add_argument("root")
        p.add_argument("--peer")
        if cmd == "select":
            p.add_argument("slot", type=int, choices=range(9))
    a = parser.parse_args(argv)
    refs = references(a.reference, a.rank_reference)
    if a.cmd == "pack":
        check(re.fullmatch(r"S0[1-8]\.ZSP", Path(a.output).name), "expected S01.ZSP..S08.ZSP")
        data = make(a, refs)
        atomic_file(a.output, data)
        result = dict(bytes=len(data), sha256=sha256(data).hexdigest())
    elif a.cmd in ("inspect", "verify"):
        data = regular(a.file, MAX)
        info, _ = parse(data, refs)
        result = info if a.cmd == "inspect" else dict(valid=True, key=info["key"], sha256=info["sha256"])
    else:
        result = card_state(a.root, a.peer, refs, getattr(a, "slot", None))
    result["baseline"] = "stock" if a.reference else "synthetic-only"
    print(json.dumps(result, ensure_ascii=True, sort_keys=True))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, struct.error, zlib.error) as exc:
        print(f"zsp: {exc}", file=sys.stderr)
        sys.exit(2)
