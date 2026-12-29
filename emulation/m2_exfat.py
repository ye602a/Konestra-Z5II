# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Private exFAT test image. No block device, mount, or host filesystem driver."""
import struct
import subprocess

import card
from build import ensure

CLUSTER = 32768
HEAP = 4096 * 512


def checksum(data):
    total = 0
    for byte in data:
        total = ((total >> 1) + ((total & 1) << 15) + byte) & 65535
    return total


def entry(name, cluster, length, directory):
    ensure(name.isascii() and 0 < len(name) <= 255, "invalid exFAT name")
    parts = (len(name) + 14) // 15
    record = bytearray(64 + 32 * parts)
    struct.pack_into("<BB2xH", record, 0, 0x85, 1 + parts, 16 if directory else 32)
    # An empty regular file owns no cluster and has no contiguous extent.
    if not length:
        cluster=0
    struct.pack_into("<BBxBH2xQ4xIQ", record, 32, 0xc0, 1 if directory or not length else 3, len(name),
                     checksum(name.upper().encode("utf-16le")), length, cluster, length)
    for i in range(parts):
        struct.pack_into("<Bx30s", record, 64 + i * 32, 0xc1, name[15*i:15*i+15].encode("utf-16le"))
    struct.pack_into("<H", record, 2, checksum(record[:2] + record[4:]))
    return record


def make(tmp, volumes, mode):
    ensure(mode == "full", "unexpected exFAT mode")
    partition = tmp / "fat.vol"
    size = card.SIZE - card.START * 512
    with partition.open("xb") as out:
        out.truncate(size)
    subprocess.run(["mkfs.exfat", "-c", "32K", partition], check=True)
    folders = {"": 4, "FENESTRA": 5, "FENESTRA/PORTS": 6, "FWEXT": 7, "FURRYKON": 8}
    if any(k.startswith("FENESTRA/PLUGINS/") for k in volumes):
        folders["FENESTRA/PLUGINS"] = 9
    for path in volumes:
        parts = path.split("/")[:-1]
        for n in range(1, len(parts)+1):
            folders.setdefault("/".join(parts[:n]), max(folders.values())+1)
    locations = {}
    with partition.open("r+b") as disk:
        boot = disk.read(512)
        ensure(boot[3:11] == b"EXFAT   " and boot[108:110] == bytes([9, 6]) and
               struct.unpack_from("<5I", boot, 80) == (2048, 256, 4096, 32576, 4), "mkfs layout")
        disk.seek(HEAP)
        ensure(disk.read(16) == bytes([7]) + bytes(15), "unexpected exFAT allocations")
        disk.seek(HEAP + 2 * CLUSTER)
        root = disk.read(CLUSTER)
        end = next(i for i in range(0, CLUSTER, 32) if not root[i])
        directories = {k: bytearray() for k in folders}
        directories[""].extend(root[:end])
        for folder, cluster in folders.items():
            if folder:
                parent, _, name = folder.rpartition("/")
                directories[parent].extend(entry(name, cluster, CLUSTER, True))
                disk.seek(2048 * 512 + cluster * 4)
                disk.write(bytes([255]) * 4)
        first = max(folders.values()) + 1
        for path, data in volumes.items():
            parent, _, name = path.rpartition("/")
            directories[parent].extend(entry(name, first, len(data), False))
            offset = HEAP + (first - 2) * CLUSTER
            disk.seek(offset)
            disk.write(data)
            start = card.START + offset // 512
            locations[path] = list(range(start, start + (len(data) + 511) // 512))
            first += (len(data) + CLUSTER - 1) // CLUSTER
        for folder, data in directories.items():
            ensure(len(data) < CLUSTER, "directory overflow")
            disk.seek(HEAP + (folders[folder] - 2) * CLUSTER)
            disk.write(data)
        ensure(first - 2 <= 32576, "fixture allocation overflow")
        disk.seek(HEAP)
        disk.write(((1 << (first - 2)) - 1).to_bytes(max(16, (first+5)//8), "little"))
    subprocess.run(["fsck.exfat", "-n", partition], check=True)
    image = tmp / "slot1.img"
    mbr = bytearray(512)
    struct.pack_into("<4xBBBBII", mbr, 446, 7, 254, 255, 255, card.START, size // 512)
    mbr[510:] = bytes((85, 170))
    with image.open("xb") as out, partition.open("rb") as disk:
        out.write(mbr)
        out.truncate(card.SIZE)
        out.seek(card.START * 512)
        out.write(disk.read(HEAP + (first - 2) * CLUSTER))
    card.verify_data(image, locations, volumes)
    return image, locations
