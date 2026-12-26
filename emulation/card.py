"""Private sparse, MBR-partitioned FAT32 test card. Never target a device."""
import hashlib
import re
import struct
import subprocess

from build import (ensure, OUT, TAG, sha, POC_SHA, POC_SIZE, verify,
                   CORE_ABI, LOCK, PORTABLE)

BOOT = "FENESTRA/BOOT.BIN"
PORT = f"FENESTRA/PORTS/{TAG}.BIN"
HELLO = "FENESTRA/hello.wlm"
POC = "FENESTRA/furrykon_fenestra_poc.wlm"
RECIPE = "qemu/recipe.json"
FRAG = "qemu/loader.fragment"
START = 8192
SIZE = 1024 * 1024 * 1024


def inputs(mod, root=OUT):
    manifest = verify.profile(root / "manifest.json")
    ensure(manifest["emulation_only"] is True and manifest["firmware"] == verify.EG_SHA
           and manifest["sdk"] == LOCK["wl"]["revision"] and manifest["core_abi"] == CORE_ABI,
           "unexpected build")
    files = {}
    for name in (BOOT, PORT, HELLO, "examples/demo.wlm", FRAG, RECIPE):
        data = (root / name).read_bytes()
        ensure(manifest["files"][name] == dict(bytes=len(data), sha256=sha(data)), f"bad {name}")
        files[name] = data
    ensure(mod.is_file() and mod.stat().st_size == POC_SIZE, "expected portable PoC A")
    poc = mod.read_bytes()
    ensure(sha(poc) == POC_SHA and poc[24:56] == PORTABLE, "unexpected external WLM")
    files[POC] = poc
    return files


def extents(path, spec, files, size=SIZE):
    """Recover the exact initial data sectors via FAT chain, and verify readback."""
    mapping = {}
    with path.open("rb") as image:
        image.seek(START * 512)
        bpb = image.read(512)
        bps, spc, reserved, fats = struct.unpack_from("<HBHB", bpb, 11)
        fat_size = struct.unpack_from("<I", bpb, 36)[0]
        ensure(bps == 512 and spc == 8 and bpb[82:90] == b"FAT32   ", "wrong FAT")
        first = START + reserved + fats * fat_size
        for name, source in files.items():
            actual = subprocess.check_output(["mtype", "-i", spec, "::/" + name])
            ensure(actual == source, "card readback failed")
            # New card, each path is a regular file. Get the first cluster with
            # mshowfat and independently follow the FAT to its precise end.
            status = subprocess.check_output(["mshowfat", "-i", spec, "::/" + name], text=True)
            start = re.search(r"<(\d+)", status)
            ensure(start, "unallocated file")
            cluster, sectors = int(start[1]), []
            while cluster < 0x0ffffff8:
                ensure(2 <= cluster < size // 4096 and len(sectors)*bps < len(actual),
                       "unexpected FAT chain")
                sector = first + (cluster - 2)*spc
                sectors.extend(range(sector, sector+spc))
                image.seek((START + reserved)*bps + cluster*4)
                cluster = struct.unpack("<I", image.read(4))[0] & 0x0fffffff
            ensure(len(sectors)*bps >= len(actual), "short FAT chain")
            sectors = sectors[:(len(actual)+bps-1)//bps]
            for i, lba in enumerate(sectors):
                image.seek(lba*bps)
                part = actual[i*bps:(i+1)*bps]
                ensure(image.read(len(part)) == part, "FAT data mismatch")
            ensure(not any(set(sectors) & set(prior) for prior in mapping.values()),
                   "overlapping card payloads")
            mapping[name] = sectors
    return mapping


SAFE_PATHS = {"safe": "", "safe-fwext": "FWEXT/", "safe-fenestra": "FENESTRA/", "safe-furrykon": "FURRYKON/"}
OMIT = {"omit-core": BOOT, "omit-port": PORT, "omit-hello": HELLO, "omit-poc": POC}
CORRUPT = {"bad-core": BOOT, "bad-port": PORT, "bad-hello": HELLO, "bad-poc": POC}
MODES = ("full", "folders", *SAFE_PATHS, "stock", "no-card", *OMIT, *CORRUPT)


def layout(files, mode):
    ensure(mode in MODES, "unknown test layout")
    volumes = {k: files[k] for k in (BOOT, PORT, HELLO, POC)}
    if mode in OMIT:
        del volumes[OMIT[mode]]
    if mode in CORRUPT:
        key = CORRUPT[mode]
        volumes[key] = volumes[key][:-1] + bytes([volumes[key][-1] ^ 1])
    return volumes


def verify_data(path, locations, volumes):
    """Check all four payloads after power-off, independently of metadata writes."""
    with path.open("rb") as image:
        for name, v in volumes.items():
            data = hashlib.sha256()
            for i, lba in enumerate(locations[name]):
                image.seek(lba * 512)
                data.update(image.read(min(512, len(v) - i * 512)))
            ensure(data.hexdigest() == sha(v), "guest payload changed")


def make(directory, volumes, mode, size=SIZE):
    ensure(size in (SIZE, 4*SIZE), "test card size")
    path = directory / "slot1.img"
    count = size//512 - START
    mbr = bytearray(512)
    struct.pack_into("<4xBBBBII", mbr, 446, 0x0c, 254, 255, 255, START, count)
    mbr[510:] = bytes((85, 170))
    with path.open("xb") as image:
        image.write(mbr)
        image.truncate(size)
    spec = f"{path}@@{START*512}"

    def mtool(name, *args, data=None):
        subprocess.run([name, "-i", spec, *args], input=data, check=True)

    mtool("mformat", "-F", "-v", "FENESTRA", "-T", str(count), "-c", "8", "::")
    for folder in ("FENESTRA", "FENESTRA/PORTS"):
        mtool("mmd", "::/" + folder)
    if mode in ("folders", "safe-fwext", "safe-furrykon", "safe-fenestra"):
        mtool("mmd", "::/FWEXT")
        mtool("mmd", "::/FURRYKON")
    flag = SAFE_PATHS.get(mode, "") + "SAFE.FLAG"
    if mode in SAFE_PATHS:
        mtool("mcopy", "-", "::/" + flag, data=b"")
    for name, data in volumes.items():
        mtool("mcopy", "-", "::/" + name, data=data)
    for leaf, alias in ((POC, "FURRYK~1.WLM"), (flag, "SAFE~1.FLA")):
        if leaf not in volumes and not (leaf == flag and mode in SAFE_PATHS):
            continue
        result = subprocess.check_output(["mshortname", "-i", spec, "::/" + leaf], text=True)
        ensure(result.strip().split("/")[-1] == alias, "unexpected test-card VFAT alias")
    return path, extents(path, spec, volumes, size)
