# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Independent wire replay and offline qualification for both v052 profiles."""
from hashlib import sha256
from pathlib import Path
import json
import os
import struct
import zlib

from test_m5a import unpack
import build_m1_zplugin as pack
import v050
import v052

EXPECTED=[31,46,47,51,60,71,98,128,201,207,214,215,228,252,256,269]
ROOT=Path(__file__).resolve().parents[1]/"build"
P0=Path(os.environ["P0"])
stock=pack.load_stock_eg(P0)
model=Path(os.environ["MODEL"]).read_bytes()
body=model[176:-10]
if not (len(body)==1540550 and zlib.crc32(body)==0x2ad63642):
    raise AssertionError('V4.1_B model length or CRC')
if not (set(v052.EXTRA).isdisjoint(v050.UNITS[v050.v051.DEV])):
    raise AssertionError('Overlap with Wave 1 NOR units')
if not (sorted(v052.EXTRA+v050.UNITS[v050.v051.DEV])==EXPECTED and 29 not in EXPECTED):
    raise AssertionError('Unexpected v052 NOR layout')
for profile in (v052.DEV,v052.RELEASE):
    folder=ROOT/profile
    plugin=(folder/(profile+".zplugin")).read_bytes()
    after=unpack(plugin,stock,EXPECTED)
    recipe=json.loads((folder/"qemu/recipe.json").read_bytes())
    fragment=(folder/"qemu/loader.fragment").read_bytes()
    if not (after==pack.materialize(stock,fragment,recipe,profile)):
        raise AssertionError('Independent replay mismatch')
    if not (after[0x70000:0x80000]==stock[0x70000:0x80000]):
        raise AssertionError('U29 changed')
    pos=0x40c90000-pack.EG_BASE_VA
    changed=[i for i in range(65536) if stock[pos+i]!=after[pos+i]]
    if not (len(changed)==89 and len({i//4 for i in changed})==23):
        raise AssertionError('Unexpected U201 word or byte count')
    for site in (*v052.ICONS,0x40fc45d0,0x40fc7934,0x4100fc58,0x410d29e4,
                 0x410d34a0,0x410d3ae8,0x410d4bbc,0x410d5228,0x410d5a04):
        at=site-pack.EG_BASE_VA
        word=struct.unpack_from("<I",after,at)[0]
        if not (word>>26 in (5,37) and after[at:at+4]!=stock[at:at+4]):
            raise AssertionError('Branch site missing')
        if not (0x401f0000<=site+((word&0x3ffffff)-(1<<26))*4<0x401f8000):
            raise AssertionError('Branch outside U31 low')
    meta=json.loads((folder/"manifest.json").read_bytes())
    if not (meta["m1_profile"]==profile and meta["nor_units"]==EXPECTED):
        raise AssertionError('Profile or NOR unit mismatch')
    if not (meta["experimental_no_go"] and not meta["hardware_target"]):
        raise AssertionError('Hardware gate cleared')
    if not (meta["port"]["subjects"]["open"] and not meta["port"]["subjects"]["keys"]):
        raise AssertionError('Subject registry no longer open')
    for path,fields in meta["files"].items():
        data=(folder/path).read_bytes()
        if not (len(data)==fields["bytes"] and sha256(data).hexdigest()==fields["sha256"]):
            raise AssertionError(path)
    # The .BIN, body and stream digests and payload are private inputs.
    # None should appear as trusted keys inside either loader.
    stream=(ROOT/"v052-tests/cards/ZSP2/FENESTRA/SUBJECT/S01.ZSP").read_bytes()[256:]
    if not (len(stream)==1506336 and zlib.crc32(stream)==0x59fe7bc6):
        raise AssertionError('V4.1_B stream length or CRC')
    for name in ("FENESTRA/BOOT.BIN","FENESTRA/PORTS/P_D6280B.BIN","qemu/loader.fragment"):
        data=(folder/name).read_bytes()
        for raw in (model,body,stream):
            if not (raw not in data and sha256(raw).digest() not in data):
                raise AssertionError('Private model payload or digest embedded')
            if not (sha256(raw).hexdigest().encode() not in data.lower()):
                raise AssertionError('Private digest text embedded')
    print("PASS",profile,"manifest + independent replay, U29 unchanged, U201 23 sites/89 B,"
          " 6 icon + 9 AF branches, open registry, no V4.1 digest or payload in loader")
