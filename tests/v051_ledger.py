# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Independent v6 byte and undo ledger. Read only inputs from the build and P0."""
import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import struct
import zlib

P0_SHA="e595b7ddc198a0025c419c3f9a670d154f41891bfcfb8cedc5d25c2e43aa11f8"
NAMES=("v050-prod-release","v050-prod-dev","v051-wave1-release","v051-wave1-dev")
TOKENS=["test_a-v4.1","test.b","test.arm","Suit V4","Kiger","兽装V4","人偶","m3_probe",
        "v050_input","M3RW","z5ii-qemu","trial-","probe.wlm","old-longer-than-M3RW",
        "bad.3","bad.4","bad.5","guest SD model","anonymous event fixture",
        "B_D6280B.FLG","pc-eject","ux-full","foreign-P","foreign-1",
        *[v+str(i) for i in range(1,9) for v in ("test.","Suit ","兽装")]]


def need(value,detail):
    if not value:
        raise ValueError(detail)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def audit(root,name,stock):
    base=root/name
    path=base/(name+".zplugin")
    buf=path.read_bytes()
    meta=json.loads((base/"manifest.json").read_bytes())
    info=json.loads((base/"info.json").read_bytes())
    n=struct.unpack_from("<I",buf,16)[0]
    need(buf[:16]==struct.pack("<8s4H",b"ZPLUGIN\0",6,256,32,0) and n,"header")
    need(struct.unpack_from("<III",buf,20)==(1,0x10014,0) and
         buf[32:128]==struct.pack("<32s32s4Q",b"Nikon",b"Z5II",len(stock),256,256+32*n,len(buf)),
         "model or length")
    need(buf[128:160]==bytes(32) and buf[160:192].hex()==digest(stock) and
         buf[224:256].hex()==digest(buf[256:]),"header digests")
    image=bytearray(stock)
    counts=Counter()
    previous=-1
    cursor=256+n*32
    equal=undo=0
    for rec in range(n):
        region,length,off,src,crc,post=struct.unpack_from("<IIQQII",buf,256+32*rec)
        need(region==1 and cursor==src and previous<off and length and off+length<=len(image),
             f"record {rec}")
        old=stock[off:off+length]
        chunk=buf[src:src+length]
        need(len(chunk)==length and zlib.crc32(old)==crc and zlib.crc32(chunk)==post,"CRC")
        equal+=sum(a==b for a,b in zip(old,chunk,strict=True))
        start=off+0x160000
        for addr in range(start,start+length):
            counts[addr//65536]+=1
            undo+=int(addr==start or addr%65536==0)
        image[off:off+length]=chunk
        previous=off+length
        cursor+=length
    expected={31,46,51,207,214,215}
    if name.endswith("-dev"):
        expected.add(128)
    if name.startswith("v051"):
        expected.update((60,71,98,228))
    need(cursor==len(buf) and not equal and set(counts)==expected and not counts[29]
         and digest(image)==buf[192:224].hex(),"image or bounds")
    for pos in range(0,len(stock),65536):
        a,b=stock[pos:pos+65536],image[pos:pos+65536]
        unit=22+pos//65536
        need(counts[unit]==(0 if a==b else sum(i!=j for i,j in zip(a,b,strict=True))),"unit ledger")
    lit=sum(counts.values())
    used=137216+((lit+8*undo+2047)//2048)*2048
    need(used<=253952 and (info["records"],info["lit_bytes"],info["inverse_records"],info["saphist2"],
         info["sha256"],info["touched_phys_nor_units"],info["replayed_eg_sha256"])==
         (n,lit,undo,used,digest(buf),sorted(expected),digest(image)),"builder disagreement")
    need(meta["nor_units"]==sorted(expected) and meta["experimental_no_go"] and
         meta["hardware_target"] is False,"profile metadata")
    files={}
    for f in [path,*sorted((base/"FENESTRA").rglob("*")),*sorted((base/"qemu").iterdir()),
              base/"manifest.json",base/"info.json"]:
        if not f.is_file():
            continue
        key=f.relative_to(base).as_posix()
        raw=f.read_bytes()
        if key in meta["files"]:
            need(digest(raw)==meta["files"][key]["sha256"],key+" integrity")
        for marker in TOKENS:
            for encoding in ("utf-8","utf-16le"):
                need(marker.encode(encoding) not in raw,key+" fixture "+marker)
        files[key]=[len(raw),digest(raw)]
    need(set(meta["files"])<=files.keys(),"incomplete output")
    return dict(units=dict(sorted(counts.items())),u29=counts[29],records=n,inverse=undo,
                literal=lit,equal=equal,history=used,remaining=253952-used,
                eg=digest(image),tokens=len(TOKENS),hits=0,files=files)


if __name__=="__main__":
    cli=argparse.ArgumentParser()
    cli.add_argument("--build-dir",type=Path,required=True)
    args=cli.parse_args()
    p=Path(os.environ["Z5II_P0"])
    with p.open("rb") as src:
        need(hashlib.file_digest(src,"sha256").hexdigest()==P0_SHA,"P0 input")
        src.seek(0x160000)
        eg=src.read(79915381)
    print(json.dumps({name:audit(args.build_dir,name,eg) for name in NAMES},indent=2))
