# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""C120 Wave 1 offline contract. The offsets exclude the control page."""
import hashlib
import struct

RELEASE="v051-wave1-release"
DEV="v051-wave1-dev"
BASE=[31,46,51,60,71,98,207,214,215,228]
UNITS={RELEASE:BASE, DEV:sorted([*BASE,128])}
# The numeric index is the C context selector in wave.inc.
SITES={
    "keys_draw": (0x40625338,0x9baa2516),
    "keys_ok": (0x40625c28,0x9bab2148),
    "keys_touch": (0x40626f0c,0x9b082928),
    "keys_move": (0x40626fd4,0x9b082928),
    "pc_visibility": (0x403c0b80,0xa9427bf3),
    "pc_find": (0x403c0c98,0xa9bf7bf3),
    "pc_rank": (0x403c0ce8,0xf940000a),
    "preview": (0x40e4f490,0x97fffa58),
    "guides": (0x4047b418,0x97fe0ff1),
}
CALLS={"preview":0x40e4ddf0,"guides":0x403ff3dc}
ROUTES={k:(site,640+192*i,None if k in CALLS else 640+192*i+176)
        for i,(k,(site,_)) in enumerate(SITES.items())}
PAGES={
  0x40625000:"5cdfbca6b6b9c59f537112121a94214c9158ec32cf61c5af066a5af27176e143",
  0x40626000:"819c284a508479c120d5ef91cfff0a4aedcf3b2c66c04e006fba152965f1b45b",
  0x403c0000:"a04f0b7982766dc2261d1679e1a705c7b9c6958b6fec3dbd07ae2a622799bd44",
  0x40e4f000:"8bac8c4eb47a360fc4568d47edddc19a4afd95fb92928f857b1cdb7e9e9fedb3",
  0x4047b000:"498ab36a4bf7b806ba7a1098eb5edbfbcd91a38a16aa9179c54f2cd8e83f6081",
}


def check(eg):
    for page,digest in PAGES.items():
        off=page-0x40160000
        if hashlib.sha256(eg[off:off+4096]).hexdigest()!=digest:
            raise ValueError(f"C120 UX page drift {page:#x}")
    for address,word in SITES.values():
        if struct.unpack_from("<I",eg,address-0x40160000)[0]!=word:
            raise ValueError(f"C120 UX instruction drift {address:#x}")
