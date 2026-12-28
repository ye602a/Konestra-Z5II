"""Deterministic synthetic vectors. No camera assets or training artifacts."""
from pathlib import Path
import json
import struct
import sys
import contextlib
import io

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"host"))
import zsp_pack_tool as z


def z8(body):
    h = struct.pack("<4s8I24x", b"Z8M1", 1, 4, 0, z.MODEL, z.crc(body), 0, 176, 754)
    return h + struct.pack("<I", z.crc(h)) + body


def fixture(root):
    root = Path(root)
    subject = root / "FENESTRA/SUBJECT"
    icons = root / "ICONS"
    for path in (subject, icons, root/"FWEXT", root/"FURRYKON"):
        path.mkdir(parents=True, exist_ok=True)
    one, two = bytearray(z.MODEL), bytearray(z.MODEL)
    for i, (a, b, _) in enumerate(z.spans()):
        one[a:b] = struct.pack("<H", 0x3400+(i % 1024))*((b-a)//2)
        two[a:b] = struct.pack("<H", 0xb800+(i % 1024))*((b-a)//2)
    (root/z.LEGACY).write_bytes(z8(one))
    (root/"ALT.BIN").write_bytes(z8(two))
    (root/z.REQ).write_bytes(b"3")
    rank = bytes(24) + struct.pack("<f", 0.125)*12000 + struct.pack("<fff", 0.25, 0.35, 0.8) + bytes(32)
    (root/"RANK754.BIN").write_bytes(rank)
    for tag, (w, h) in z.ICONS.items():
        pixels = bytes((x*3+y*7+tag) % 256 for y in range(h) for x in range(w))
        (icons/f"{tag:04X}.PNG").write_bytes(z.png(tag, pixels))
    (root/"AF.JSON").write_bytes((json.dumps(dict(min_eye_px=4, bh02d_enable=True,
        rank_mode=1, parts=(2<<3)|(3<<6)|(5<<15), options=15))+"\n").encode())
    with contextlib.redirect_stdout(io.StringIO()):
        z.main(["pack", str(root/z.LEGACY), str(subject/"S01.ZSP"), "--id", "test_a-v4.1",
                "--en", "Suit V4", "--zh", "兽装V4", "--revision", "4", "--rank",
                str(root/"RANK754.BIN"), "--icons", str(icons), "--policy", str(root/"AF.JSON")])
        z.main(["pack", str(root/"ALT.BIN"), str(subject/"S02.ZSP"),
                "--id", "test.b", "--en", "Kiger", "--zh", "人偶"])
        z.main(["select", str(root), "1"])
    return root


if __name__ == "__main__":
    fixture(Path("build/card"))
