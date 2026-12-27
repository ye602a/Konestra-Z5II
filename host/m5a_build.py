# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Local-only M5-A composer. Read pinned v1.4.0 data, never import its builder."""
import ast
import os
from pathlib import Path
import struct
import subprocess

import m4_build as m4
from build_m1_zplugin import EG_BASE_VA, _require, encode_arm64_b as branch, sha256_hex as sha

SRC = m4.PORT / "m5a"
F = Path(os.getenv("FK_SD_LOADER", m4.PORT.parents[1] / "FurryKON/z5ii/sd_loader")).parent
PIN = "cc870a7956e429d81d5ba24175382747e07395d421b0448d0e4039bbf8d455a4"
BODY = "60467b53e0e0d4c9001206962cb16581cb69cef99ca94d9efbadeea310573134"
RANK = "e3cb29170a1dafd9e69c4a845281111a3e2fbb839bcbc6e234a068b1f8b03821"
BA2 = "dd2611fb7292c1418685b5a1e197217bf3104e18715d165614f444f7fed8bb92"
STOCK = "8a24b5ccf79e549bea5a9c701db641cf4f266c6bc17740141ea09201ae99ac53"
ROM = "66a34f2456804699256b3c9d79da3bb241e2d5b617877b18948c37bdd898d32d"
AP, ROI, BH = 0x401d8b00, 0x401d8e00, 0x401d9100
OLD = (0x401c8c00, 0x401ca000, 0x401cb000)
VEC = 0x401dab00
AF = (0x40fc45d0, 0x40fc7934, 0x4100fc58, 0x410d29e4, 0x410d3ae8,
      0x410d4bbc, 0x410d34a0, 0x410d5228, 0x410d5a04)
IPU = tuple(0x40c90000+i for i in (
    0xb5fc, 0xb668, 0xb67c, 0xa5cc, 0xa5e0, 0xa5c4, 0xa82c, 0xa808,
    0xa914, 0xaa08, 0xae20, 0xab9c, 0xa4d4))
SITES = AF + IPU
STATE = (0x70, 0x264, 0x664, 0x7ac, 0x94c, 0xa64, 0xde4, 0x1284, 0x16e8)


def identity():
    files = [Path(__file__), m4.PORT/"m4_resident.c", m4.PORT/"m2_full.c",
             m4.PORT/"m4_monitor.inc", m4.PORT/"m1_fx10.c", m4.PORT/"m1_static_tail.S",
             m4.PORT/"m4_vectors.S", m4.PORT/"m2_events.h", m4.PORT/"m4.h", *sorted(SRC.glob("*.*"))]
    return int(sha(b"".join(f.read_bytes().replace(b"\r\n", b"\n") for f in files))[:8], 16)


def metadata():
    return dict(version=1, build=identity(), v140=PIN, pc754=BODY, rank754=RANK, ba2=BA2,
                selftest="FURRYKON/BA2_STOCK.FLG", epoch=0x2850, bh=0x2880, diag=0x3880,
                resident_bytes=15064, staging_bytes=1588736, ptp_selector=0x4d354131,
                sites=list(SITES), synthetic_handshake=False)


def reference():
    raw = (F/"build_z5ii_zplugin.py").read_bytes().replace(b"\r\n", b"\n")
    _require(sha(raw) == PIN, "wrong v1.4.0 reference")
    values = {}
    for node in ast.parse(raw).body:
        if not isinstance(node, (ast.Assign, ast.AnnAssign)):
            continue
        target = node.target if isinstance(node, ast.AnnAssign) else node.targets[0]
        if not isinstance(target, ast.Name):
            continue
        key = target.id
        if key == "STAGE2D_BH02D_WORDS":
            changes = values["STAGE2D_BH02D_BRANCHES"]
            words = values["STAGE2C_BH02C_WORDS"]
            values[key] = tuple(changes.get(OLD[2]+4*i, w)
                                for i, w in enumerate(words)) + ast.literal_eval(node.value.right)
        elif key.startswith("STAGE2") or key.startswith("ICON") or key == "DEFAULT_ICON_SHA256":
            values[key] = ast.literal_eval(node.value)
    caves = [list(values[k+"_WORDS"]) for k in
             ("STAGE2A_PATCH2", "STAGE2B2_ROI", "STAGE2D_BH02D")]
    for words, n, key in zip(caves, (183, 145, 1634),
                             ("STAGE2A_PATCH2_TRAMPOLINE", "STAGE2B2_ROI_CAVE", "STAGE2D_BH02D_CAVE")):
        _require(len(words)==n and sha(struct.pack(f"<{n}I", *words))==values[key+"_SHA256"], key)
    for va, _, word in values["STAGE2C_BH02C_HOOKS"]:
        if va in (OLD[0]+0x14, OLD[0]+0x2d4):
            caves[0][(va-OLD[0])//4] = word
    return caves, values


def target(pc, word):
    return pc + (((word & 0x3ffffff) ^ 0x2000000)-0x2000000)*4


def icons(out):
    _, v = reference()
    lines = ["// Local FurryKON v1.4.0 assets, CC BY-NC-SA 4.0 with EXCEPTIONS.md"]
    lengths = []
    for j, (_, _, name, w, h, *_) in enumerate(sorted(v["ICON_SPECS"])):
        b = (F/"assets/icons"/name).read_bytes()
        _require(sha(b) == v["DEFAULT_ICON_SHA256"][name] and
                 struct.unpack_from(">II", b, 16) == (w, h), "wolf "+name)
        lengths.append(len(b))
        lines.append(f"static const uint8_t flight{j}[]={{" + ",".join(map(str, b)) + "};")
    _require(lengths == [379, 237, 279, 365], "wolf PNGs")
    (out/"flight.h").write_text("\n".join(lines)+"\n")


def pair_header(out):
    _, v = reference()
    parts = slices(v)
    lines = ["// FurryKON v1.4.0, CC BY-NC-SA 4.0 with EXCEPTIONS.md"]
    for name, value in (("body", BODY), ("rank", RANK), ("ba", BA2), ("rom", ROM), ("stock", STOCK)):
        lines.append("static const uint8_t m5_"+name+"_sha[]={"+
                     ",".join(map(str, bytes.fromhex(value)))+"};")
    lines.append("static const struct { uint16_t off, n; const uint8_t *data; } m5_parts[]={")
    for off, _, b in parts:
        lines.append(f"{{{off},{len(b)},(const uint8_t[]){{"+",".join(map(str, b))+"}},")
    (out/"pair.h").write_text("\n".join(lines)+"\n};\n")


def slices(v):
    parts = [(p-0x1f40000, pre, bytes.fromhex(data))
             for p, n, pre, data in v["STAGE2B1_BA2_TOP32_SLICES"] if n*2==len(data)]
    _require(all(p+len(b)<=q for (p,_,b),(q,_,_) in zip(parts,parts[1:])), "slice order")
    _require(len(parts)==14 and sum(len(b) for _, _, b in parts)==201
             and all(0 <= pos < pos+len(b) <= 65536 for pos, _, b in parts), "Top-32")
    return parts


# One reference for every external operation, released on *each* terminal
# branch, including tail calls and RETs. A frame retains its reference at +918.
# ROI +1b8/+1bc tail-call native helpers with LR still pointing inside ROI.
EXITS = ({0x0c, 0x2d8}, {0x1a0, 0x1cc, 0x240},
         {0x710, 0x9a4, 0x9ac, 0xafc, 0x105c, 0x1064, 0x1090, 0x1094, 0x1300, 0x1788})


def relocate(out):
    caves, _ = reference()
    bridges = []
    constants = {}

    def absolute(va):
        constants[f"orig_{va:x}"] = va
        return f"orig_{va:x}"

    for i, (old, new, words) in enumerate(zip(OLD, (AP, ROI, BH), caves)):
        for j, w in enumerate(words):
            offset = j*4
            b = w & 0x7c000000 == 0x14000000
            if b:
                dest = target(old+offset, w)
                for a, p, table in zip(OLD, (AP, ROI, BH), caves):
                    if a <= dest < a+4*len(table):
                        dest += p-a
                        break
                words[j] = branch(new+offset, dest) | (w & 0x80000000)
            if offset in EXITS[i]:
                _require(w==0xd65f03c0 or (b and not w>>31), "terminal branch")
                addr = new+offset
                words[j] = branch(addr, VEC+4*(len(SITES)+len(bridges)))
                bridges.append("observe5 30\n    restore5\n    " +
                               ("ret" if w==0xd65f03c0 else "b "+absolute(dest)))
        if i==2:
            _require(words[0x5bc//4:0x5c4//4]==[0xd291831e, 0xf2a8039e], "BH LR")
            words[0x5bc//4] = 0xd280001e | (((AP+24)&65535)<<5)
            words[0x5c0//4] = 0xf2a0001e | ((AP>>16)<<5)
            for index, offset in enumerate(STATE):
                reg = (17,)*7+(9, 8)
                n, k = reg[index], offset//4
                _require(words[k:k+3]==[0xd2800000 | (0xe000<<5) | n,
                                        0xf2a00000 | (0x04e1<<5) | n,
                                        0xf2c00000 | (10<<5) | n], "BH state")
                words[k:k+3] = [branch(BH+offset, VEC+4*(len(SITES)+len(bridges))),
                                 0xd503201f, 0xd503201f]
                bridges.append(f"adrp x{n}, control_page\n    ldr x{n}, [x{n}, #0x750]\n"
                               f"    add x{n}, x{n}, #2, lsl #12\n    add x{n}, x{n}, #0x880\n"
                               f"    b {absolute(BH+offset+12)}")
        (out/f"af{i}.bin").write_bytes(struct.pack(f"<{len(words)}I", *words))
    body = ['.section .m5vec,"ax"']
    body.extend(f"b hook{i}" for i in range(len(SITES)))
    body.extend(f"b bridge{i}" for i in range(len(bridges)))
    body.extend(f"bridge{i}:\n    {code}" for i, code in enumerate(bridges))
    (out/"bridges.inc").write_text("\n".join(body)+"\n")
    return constants


def stage(out):
    m4.stage(out)
    pair_header(out)
    loader = (out/"worker.inc").read_text()
    tx = (out/"fk_transaction.inc").read_text()
    # 1,769 ordered runs use only 36 distinct triples. Store one copy
    # of each and check exact reconstruction before compiling the cursor.
    spans = (out/"fk_spans.inc").read_text().splitlines()
    table = sorted(set(spans))
    index = [1+table.index(line) for line in spans]
    _require(len(spans)==1769 and len(table)==36 and
             [table[i-1] for i in index]==spans, "span dictionary")
    (out/"fk_spans.inc").write_text("\n".join(table)+"\n")
    # Preserve the pinned M4 projection, list walkers, observer and reader.
    # No M4 writer, busy reopen or same-byte shortcut is linked into M5.
    crc = tx[tx.index("static inline uint32_t readback_crc"):tx.index("/* Volatile NC accesses")]
    crc = crc.replace("static inline uint32_t readback_crc",
                      "static inline __attribute__((always_inline)) uint32_t readback_crc")
    tx = (tx[:tx.index("static int drain(")] +
          tx[tx.index("static void isolate_unhealthy("):tx.index("static int transfer(")])
    tx = tx.replace("    t->gate_state = FK_GATE_FAULT_ISOLATED;",
                    "    m5_revoke(&((Resident *)c)->m);\n    t->gate_state = FK_GATE_FAULT_ISOLATED;")
    (out/"fk_transaction.inc").write_text(tx + crc + """
static int noop_matches_rom(struct fk_control *c) { (void)c; return 0; }
#include "m5a/native.inc"
""")
    for old, new in [
        ('_Static_assert(sizeof(spans) == 10614, "754 RLE geometry");',
         "static const uint8_t order[]={"+",".join(map(str,index))+"};"),
        ("s->row >= sizeof(spans)/sizeof(*spans)", "s->row >= sizeof order"),
        ("spans + s->row++;", "spans + (order[s->row++]-1);"),
        ("spans[s->row-1].skip", "spans[order[s->row-1]-1].skip"),
        ("spans[s->row-1].fixed", "spans[order[s->row-1]-1].fixed"),
        ("c->staging_raw = api->alloc((FK_PAYLOAD + 63u) & ~63u, 0);",
         "c->staging_raw = api->alloc(M5_STAGE_BYTES, 0);"),
        ("    if (c->activated || !requests) {",
         "    if (!c->activated && m5_selftest(c,api)) return;\n    if (c->activated || !requests) {"),
        ("    error = scan(c, api, &final_requests);",
         """    error=m5_stage(c,api);
    if (error) { record(c,FK_REJECTED,error); return; }
    error = scan(c, api, &final_requests);"""),
    ]:
        _require(loader.count(old)==1, "loader contract")
        loader = loader.replace(old, new)
    (out/"worker.inc").write_text(loader)


def link(out, tag):
    stage(out)
    symbols = relocate(out)
    symbols.update(ap=AP, roi=ROI, bh=BH, control_page=0x401ff000, original_ap=0x40fd5d58,
                   original_roi=0x4108da30, role_ne=0x410d37ac, role_zero=0x410d5280,
                   native_dma=0x40cabfb8, native_h=0x40c9c094, native_send=0x40c0c3f0,
                   native_sync=0x40d30c4c, native_start=0x40c0bf40)
    symbols.update({f"cont{i}": p+4 for i, p in enumerate(SITES)})

    def run(*args):
        return subprocess.check_output(args, cwd=out, text=True)

    flags = ["--target=aarch64-none-elf", "-Oz", "-Wall", "-Wextra", "-Werror",
             "-ffreestanding", "-fno-builtin", "-mgeneral-regs-only", "-mstrict-align",
             "-fno-stack-protector", "-fno-pic", "-DFK_SD_ENABLE_754_WRITE=1",
             f'-DFK_BUILD_TAG="{tag}"', "-I.", "-I", m4.PORT, "-DZ5_M5A=1",
             f"-DM5_BUILD=0x{identity():08x}"]
    for unit in ("observer.S", "projection.c", m4.PORT/"m4_resident.c",
                 m4.PORT/"m4_vectors.S", SRC/"bridges.S"):
        run("clang", *flags, "-c", unit, "-o", Path(unit).stem+".o")
    (out/"resident.ld").write_text("\n".join(f"{k} = {v:#x};" for k, v in symbols.items())+"""
ENTRY(m4_start)
SECTIONS {
  . = 0x401d0000;
  .text : { *(.text.vectors) *(.text.ipu) *(.text*) }
  ASSERT(. <= 0x401d8b00, "U29 low overflow")
  .ap 0x401d8b00 : { *(.m5ap) }
  .roi 0x401d8e00 : { *(.m5roi) }
  .bh 0x401d9100 : { *(.m5bh) }
  .id 0x401daaf0 : { *(.m5id) }
  .vec 0x401dab00 : { *(.m5vec) *(.m5code) }
  .rodata : { *(.rodata*) }
  .data : { *(.data*) *(.got*) *(.bss*) *(COMMON) }
  ASSERT(. <= 0x401dffc0, "U29 high overflow")
  ASSERT(SIZEOF(.data) == 0, "writable U29")
  /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
}
""")
    run("ld.lld", "--no-undefined", "-T", "resident.ld", "m4_vectors.o", "observer.o",
        "projection.o", "m4_resident.o", "bridges.o", "-o", "resident.elf")
    _require(not run("llvm-nm", "-u", "resident.elf").strip() and
             "no relocations" in run("llvm-readelf", "-r", "resident.elf"), "dynamic U29")
    run("llvm-objcopy", "-O", "binary", "resident.elf", "resident.bin")
    syms = {k: int(a, 16) for a, _, k in
            (line.split() for line in run("llvm-nm", "--defined-only", "resident.elf").splitlines())}
    _require(syms["m4_start"]==m4.CAVE, "vector origin")
    hooks = {name: [syms["fk_hook_"+name], syms["fk_resume_"+name]] for name in m4.SITES}
    return (out/"resident.bin").read_bytes(), hooks


def materialize(stock, fragment, recipe):
    _require(recipe.get("profile")=="m5a-furrykon" and
             recipe.get("build_tag")==f"m5-{identity():08x}", "M5-A ABI")
    image = bytearray(m4.materialize(stock, fragment, dict(recipe, profile="m4-furrykon")))
    off = m4.CAVE-EG_BASE_VA
    _require(struct.unpack_from("<I", image, off+0xaaf0)[0]==identity() and
             len(fragment)<=0x7000+0xffc0, "wrong resident")
    ptp, = struct.unpack_from("<I", image, off+0xaaf4)
    _require(ptp>>26==5 and m4.CAVE+964 < target(m4.CAVE+0xaaf4, ptp) < AP, "M5A1 vector")
    rom = stock[0x41f40000-EG_BASE_VA:0x41fc0000-EG_BASE_VA]
    _require(sha(rom)==STOCK, "BA2 base")
    for p, digest, data in slices(reference()[1]):
        _require(sha(rom[p:p+len(data)])==digest, "BA2 slice preimage")
    for i, pc in enumerate(SITES):
        dest = VEC+4*i
        code, = struct.unpack_from("<I", image, dest-EG_BASE_VA)
        _require(code>>26==5 and VEC < target(dest,code) < m4.CAVE+len(fragment)-0x7000, "vector")
        pos = pc-EG_BASE_VA
        _require(stock[pos:pos+4]==image[pos:pos+4], "site collision")
        link = (1<<31) if i in (1, 2, 10, 12, 13, 17) else 0
        struct.pack_into("<I", image, pos, branch(pc,dest) | link)
    return bytes(image)
