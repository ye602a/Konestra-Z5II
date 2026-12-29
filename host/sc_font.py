# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""C120 Simplified Chinese menu font. Keep coverage only, never glyph data."""
import struct

F2_OFFSET = 0x2a9240a
F2_BYTES = 319432
DEFAULT_VA = 0x42aa2ee4


def parse_f2(font):
    """Return BMP code point -> non-default record VA for the F2 primary cmap."""
    def require(ok, detail):
        if not ok:
            raise ValueError("C120 F2 " + detail)

    require(len(font) == F2_BYTES and font[:4] == b"hif\x01", "header")
    cmap, loca, glyphs, end = struct.unpack_from("<III8xI", font, 0x28)
    require((cmap, loca, glyphs, end) == (0x40, 0xf36e, 0x10ada, 0x10986), "layout")
    # The first cmap subtable starts with an empty sentinel. Its length,
    # including the sentinel, determines where secondary table 80 starts.
    count, = struct.unpack_from("<H", font, cmap + 16)
    start = cmap + 18
    stop = start + 6 * count
    require(count == 855 and font[start:start+6] == bytes(6), "primary ranges")
    primary = {}
    previous = 0
    for code, gid, n in struct.iter_unpack("<HHH", font[start+6:stop]):
        require(previous <= code and n and code+n <= 65536 and gid and gid+n <= 65536,
                "invalid cmap range")
        primary.update((code+i, gid+i) for i in range(n))
        previous = code+n

    # loca records are <first GID, base offset, count, uint16 deltas[]>.
    # A zero delta is valid at the first GID only. GID 0 is the placeholder.
    segments, = struct.unpack_from("<H", font, loca)
    require(segments == 253, "loca segment count")
    pos, previous, last = loca+2, 0, -14
    records = {}
    for _ in range(segments):
        require(pos+8 <= end, "short loca header")
        gid, base, n = struct.unpack_from("<HIH", font, pos)
        pos += 8
        require(previous <= gid and n and gid+n <= 65536 and pos+2*n <= end, "loca range")
        for i, (delta,) in enumerate(struct.iter_unpack("<H", font[pos:pos+2*n])):
            if not i:
                require(delta == 0, "loca base")
            elif not delta:
                continue
            offset = base + delta
            # Even an empty outline (the space glyph) needs a 14-byte header.
            require(last+14 <= offset and glyphs+offset+14 <= len(font), "glyph offset")
            records[gid+i] = offset
            last = offset
        previous = gid+n
        pos += 2*n
    require(pos == end and records.pop(0, None) == 0, "loca end/default")
    require(len(primary) == 937 and len(records) == 936 and set(primary.values()) == records.keys(),
            "missing or orphaned glyph")
    require(sum(0x4e00 <= c < 0xa000 for c in primary) == 808 and
            sum(32 <= c < 127 for c in primary) == 77, "coverage")
    return {code: DEFAULT_VA + records[g] for code, g in primary.items()}


def sc_header(font):
    codes = sorted(parse_f2(font))
    rows = [",".join(map(str, codes[i:i+16])) for i in range(0, len(codes), 16)]
    return "static const uint16_t wave_sc_codes[]={\n" + ",\n".join(rows) + "\n};\n"
