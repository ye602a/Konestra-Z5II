#!/usr/bin/env python3
"""Run only the pinned AArch64 fk754.wlm with a synthetic, copied SDK exchange."""
import argparse
from pathlib import Path
import struct
import sys

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn import arm64_const as reg

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / sub) for sub in ("host", "emulation")]
from build import ensure, read_fk
from m2_sd import synthetic

BASE, STACK, API, EXCHANGE, STOP = 0x100000, 0x200000, 0x300000, 0x301000, 0x302000
MODEL = "A:/FWEXT/PCNNP754.BIN"
FLAGS = [f"A:/{folder}SAFE.{ext}" for ext in ("FLG", "FLAG")
         for folder in ("", "FWEXT/", "FENESTRA/", "FURRYKON/")]


def run(pkg, files, expected, ambiguous=False):
    m = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    m.mem_map(BASE, 0x7000)
    m.mem_map(STACK, 0x10000)
    m.mem_map(API, 0x3000)
    entry, segments, relocs = struct.unpack_from("<3I", pkg, 96)
    ensure((entry, segments, relocs) == (8488, 3, 1), "unexpected module layout")
    for i in range(segments):
        offset, start, size = struct.unpack_from("<3I", pkg, 128 + i * 24)
        m.mem_write(BASE + offset, pkg[start:start+size])
    target, kind, addend = struct.unpack_from("<IIQ", pkg, 128 + segments * 24)
    ensure(kind == 1, "not relative")
    m.mem_write(BASE + target, struct.pack("<Q", BASE + addend))
    m.mem_write(API, struct.pack("<IIQQ4IQQII", 1, 64, 0, 0, 1, 2, 1, 0x250000, 1, EXCHANGE, 2, 0))
    name = log = None
    pos = total = 0
    paths = []
    for n in range(1, 8193):
        m.reg_write(reg.UC_ARM64_REG_SP, STACK + 0x10000)
        m.reg_write(reg.UC_ARM64_REG_X0, API)
        m.reg_write(reg.UC_ARM64_REG_LR, STOP)
        m.emu_start(BASE + entry, STOP, count=2000000)
        ensure(m.reg_read(reg.UC_ARM64_REG_PC) == STOP and not m.reg_read(reg.UC_ARM64_REG_X0),
               f"module return {n}")
        q = bytes(m.mem_read(EXCHANGE, 816))
        seq, op, gen, size, sub, token, call, _ = struct.unpack_from("<4I4Q", q)
        ensure(seq == n and gen == 1 and size <= 768, "wire header")
        data, out, values, result = q[48:48+size], b"", [0]*4, 0
        if op == 24 and sub == 2:
            ensure(name is None and log == expected, f"expected {expected}, got {log}, paths {paths}")
            if expected == "FK754 NO_MAP":
                ensure(paths[:8] == paths[-8:] == FLAGS and total == 1540614, "stream or safety probes")
            print(log, n, total, paths[8:10])
            return paths
        if op == 24 and sub == 1:
            pass
        elif op == 3:
            values[0] = 1
        elif op == 22 and sub == 1:
            ensure(data.rstrip(b"\0") == b"card.files", "wrong binding")
            values[:3] = [7, 4, 4]
        elif op == 22 and sub == 0:
            values[:3] = [4, 4, 1]
            out = bytes(16)
        elif op == 22 and sub == 3 and token == 7:
            if call == 6:
                out = struct.pack("<8I", 1, 32, 86, 688, 26872, 256, 0x41, 0)
            else:
                handle, count, mode, path = struct.unpack("<QII64s", data)
                if call == 1:
                    ensure(not mode and not handle and name is None, "non-read-only or overlapping open")
                    path = path.rstrip(b"\0").decode().replace("\\", "/")
                    paths.append(path)
                    if path in files:
                        name, pos, values[0] = path, 0, 9
                    elif ambiguous and path.endswith(".FLAG"):
                        result, values[3] = 8, 0x80001001
                    else:
                        result, values[3] = 12, 0x80000010
                elif call == 2 and name and handle == 9:
                    ensure(0 < count <= 512, "oversize chunk")
                    out = files[name][pos:pos+count]
                    values[0] = len(out)
                    pos += len(out)
                    if name == MODEL:
                        total += len(out)
                elif call == 4 and name and handle == 9:
                    name = None
                else:
                    raise ValueError("unexpected file call")
        elif op == 22 and sub == 2:
            ensure(name is None, "file still open")
        elif op == 2:
            log = data.decode()
        else:
            raise ValueError((op, sub, call))
        reply = struct.pack("<4I4Q", n, result, len(out), 0, *values) + out
        m.mem_write(EXCHANGE + 816, reply.ljust(816, b"\0"))
    raise ValueError("invocation limit")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("module", type=Path)
    package = read_fk(parser.parse_args().module)
    primary, legacy = "A:/FURRYKON/FK754.REQ", "A:/FURRYKON/Z5II.REQ"
    model = synthetic()
    run(package, {}, "FK754 MISSING")
    run(package, {}, "FK754 IO", ambiguous=True)
    for flag in FLAGS:
        run(package, {flag: b""}, "FK754 SAFE")
    run(package, {primary: b"2", legacy: b"3"}, "FK754 BAD_REQ")
    run(package, {MODEL: model}, "FK754 NO_MAP")
    names = run(package, {MODEL: model, primary: b"1", legacy: b"2"}, "FK754 NO_MAP")
    ensure(legacy not in names, "policy precedence")
    names = run(package, {MODEL: model, legacy: b"3"}, "FK754 NO_MAP")
    ensure(names[8:10] == [primary, legacy], "legacy fallback")
