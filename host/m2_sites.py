# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""C 1.20 entry fingerprints, independent of patch inputs."""

SITES = {
    "format": (0x402e73b0,
        "4ddbd9410bc3c07bcb7ded430610286d140e6f638f8adba4ddc96309a3f24102",
        "90a0411528787d3cbc968d83de1bd2d4fc010299fe35419bc755602931824a5d"),
    "format_mbr": (0x402ec668,
        "94b8f18dbe20550e7207323ee3d2039c5c9f823b42035e45d84f2bb76f23a87d",
        "6f66ac64b247e5e454e5af4e4ac0deab51bc475c14d9bde48d080d2465aa15e2"),
    "write_block": (0x40d6f484,
        "414ba3857864b252db99f73f4160f3fa8d91ff214d70b5ee5daf96b0817d0292",
        "45802a8ce6b0c283326694641a51f56ea06a52690122f36e731f9019df98f1d9"),
    "read_block": (0x40d6f634,
        "5bf749dff631a73282098c7a2bcffd193358e609a3822a0b0527f32112ce22c4",
        "757e60068e4b023dbb4119193ac1fab46b2b0dc2bab1255c15751febe168373e"),
    "read_schema": (0x40d6f870,
        "414ba3857864b252db99f73f4160f3fa8d91ff214d70b5ee5daf96b0817d0292",
        "a77226fc36e9d1434ee80e84b5b3ea8590f96b07d459b2ca7d607c9982547959"),
    "write_schema": (0x40d6f958,
        "f03724b374a87b84dda1f1181f63962707d5fef55af4128d5c0577e191cc1573",
        "d958e0d15d6cf88686b8ac2abc36b04bd42a05d81b0d0e2cc441477ae5b5e4fa"),
    "erase_block": (0x40d6fa2c,
        "65d7be87fbe0a91b733c788d77748f5daf157f72b7e1da7d33107d2f127ab55c",
        "9fed2d0a00900cde7b4e864bc4c5d1f175f60f19b4a09ae95fcc972c2605a86e"),
    "dispatch": (0x40d63c94,
        "90f0a19094d99d64fd16a94f4a89813b33637eea1a3d08c22a65f1f7368de5ec",
        "b39e78c5c6d3901399591d88292d9f75df9c50bb80c68864f38f2f1d8dbd69fd"),
    "text": (0x40339564,
        "eed5057639205c173a57660e55057cba4f0857165e91b4ad1082a741ee61bc41",
        "f05e08ba440814b57dab720513acf18cef788bb01d28b6471829135a802153a5"),
    "ptp": (0x40803f68,
        "7ec7b928bd80acdb512eca71bebd57be706e96ac330f043f98e6f74a46abd5f5",
        "f5506907b13dd3ff40cb3557e042e8ea4e434d5996b6f127d3041076baaaa54f"),
}


def guards():
    for index, (name, (site, _, _)) in enumerate(SITES.items()):
        if name not in ("dispatch", "text", "ptp"):
            yield name, site, 128 * (index + 1)
