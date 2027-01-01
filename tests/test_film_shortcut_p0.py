# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""C120 shortcut dispatch + linked PORT. Stub only OS, widgets and stock entry edges.
Z5II_P0=... python3 tests/test_film_shortcut_p0.py build/v060-dev
"""
import hashlib
import json
import os
from pathlib import Path
import struct
import sys

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_X0 as X, UC_ARM64_REG_SP as SP
from unicorn.arm64_const import UC_ARM64_REG_X30 as LR, UC_ARM64_REG_PC as PC

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"host"))
import build_m1_zplugin as pkg

PORT, CORE, CTRL = 0x10000000, 0x10080000, 0x401ff000
STACK, STOP = 0x10180000, 0x101ff000
ORIGINAL, TABLE, SLOT = 0xa02848360, 0xa0345fd38, 0xa0345fe58
INIT, EXIT, EVENT, ACTION = 0x4046fe6c, 0x4046fe98, 0x404703c0, 0x4047043c
WRITERS = (0x404076f8, 0x40407aa4, 0x410819d4, 0x410b335c)


def replay(folder):
    p0 = Path(os.environ["Z5II_P0"])
    eg = pkg.load_stock_eg(p0)
    image, info = pkg.replay_saplugin_v6((folder/"v060-dev.zplugin").read_bytes(), eg)
    if not (len(info["touched_phys_nor_units"]) == 24):
        raise AssertionError('len(info["touched_phys_nor_units"]) == 24')
    meta = json.loads((folder/"manifest.json").read_bytes())
    sym = {k: PORT+v for k, v in meta["port"]["slim"].items()}
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    for base, size in ((pkg.EG_BASE_VA, (len(image)+4095)&~4095),
                       (PORT, 0x200000), (0xa02000000, 0x3000000)):
        u.mem_map(base, size)
    u.mem_write(pkg.EG_BASE_VA, image)
    u.mem_write(0xa02000000, eg[0x44183000-pkg.EG_BASE_VA:])

    def put(addr, value, fmt="I"):
        u.mem_write(addr, struct.pack("<"+fmt, value))

    def read(addr, n=4):
        return int.from_bytes(u.mem_read(addr, n), "little")

    def run(pc, *args, end=STOP):
        for i, a in enumerate(args):
            u.reg_write(X+i, a)
        u.reg_write(SP, STACK)
        u.reg_write(LR, STOP)
        try:
            u.emu_start(pc, end, count=300000)
        except Exception as exc:
            raise RuntimeError(f"PC={u.reg_read(PC):x} LR={u.reg_read(LR):x}") from exc
        if not (u.reg_read(PC) == end):
            raise AssertionError(hex(u.reg_read(PC)))
        if end == STOP:
            if not (u.reg_read(SP) == STACK):
                raise AssertionError('u.reg_read(SP) == STACK')
        return u.reg_read(X)

    port_name = "FENESTRA/PORTS/P_D6280B.BIN"
    port = (folder/port_name).read_bytes()
    if not (hashlib.sha256(port).hexdigest() == meta["files"][port_name]["sha256"]):
        raise AssertionError('hashlib.sha256(port).hexdigest() == meta["files"][port_name]["sha256"]')
    core = (folder/"FENESTRA/BOOT.BIN").read_bytes()
    size = struct.unpack_from("<I", port, 92)[0]
    u.mem_write(PORT, port[:size])
    for off, in struct.iter_unpack("<I", port[size:]):
        put(PORT+off, PORT+struct.unpack_from("<Q", port, off)[0], "Q")
    u.mem_write(CORE, core[:struct.unpack_from("<I", core, 40)[0]])
    n, ids, slots = struct.unpack_from("<3I", port, 100)
    for j in range(n):
        pos = core.index(port[ids+j*8:ids+j*8+8])
        put(PORT+slots+j*8, CORE+48+struct.unpack_from("<Q", core, pos+8)[0], "Q")
    for name, offset in (("gate", 4), ("alias", 0)):
        put(sym[name], CTRL+offset, "Q")
    put(sym["slim"]+4, 1)
    put(CTRL+4, 42)
    put(CTRL+28, 3)
    put(sym["ux"]+12, 1)
    put(sym["em"]+4, 10)
    put(0xa028321d0, 1200)
    put(0xa028321e0, 0x10110000, 'Q')
    entries, pools, pokes = [], [], []
    put(0x10112000, 0x1234, "Q")
    native = (0x404b6944, 0x404b7610, 0x404b7854, 0x404b910c)
    display = (0x403e68ac, 0x403e6e0c, 0x403ee718, 0x40394888, 0x403b88b8, 0x403fd2e8,
               0x403fe724, 0x403fd6f8, 0x403fe43c, 0x404bcd48, 0x4041ff0c, 0x4048750c,
               0x403fe62c, 0x406ab45c, 0x40434a70, 0x40424404, 0x40483b34, 0x40487750, 0x404adcb4)

    def visit(cpu, pc, length, unused):
        if not (pc not in WRITERS):
            raise AssertionError(f"Nikon PC writer {pc:#x}")
        result = 0
        if pc in native:
            entries.append((pc, u.reg_read(X)))
        elif pc == 0x403e6b9c:
            result = 0x10112000
        elif pc == 0x403e6c68:
            if not (cpu.reg_read(X) == 0x10112000 and cpu.reg_read(X+1) == 4):
                raise AssertionError('cpu.reg_read(X) == 0x10112000 and cpu.reg_read(X+1) == 4')
            pokes.append(cpu.reg_read(X+1))
        elif pc == 0x404b0c3c:
            result = 0
        elif pc == sym["z5_pool_remaining"]:
            result = 9000000
        elif pc == sym["film_labels"]:
            result = 1
        elif pc == 0x404be724:
            if not (not pools):
                raise AssertionError('not pools')
            pools.append(1)
        elif pc == 0x404bce4c:
            pools.pop()
        elif pc == 0x403a280c:
            result = 0x10100000 + cpu.reg_read(X+2)*0x118
        elif pc == 0x40415210:
            if not (u.reg_read(X) == 4 and u.reg_read(X+1) == (0x108000 if read(SLOT) == 33 else 0x100000)):
                raise AssertionError('u.reg_read(X) == 4 and u.reg_read(X+1) == (0x108000 if read(SLOT) == 33 else 0x100000)')
            cpu.reg_write(PC, EXIT)
            return
        else:
            if not (pc in display):
                raise AssertionError('pc in display')
        cpu.reg_write(X, result)
        cpu.reg_write(PC, cpu.reg_read(LR))

    for addr in (*WRITERS, *native, *display, 0x403e6b9c, 0x403e6c68, 0x404b0c3c, sym["film_labels"],
                 sym["z5_pool_remaining"], 0x404be724, 0x404bce4c, 0x403a280c, 0x40415210):
        u.hook_add(UC_HOOK_CODE, visit, begin=addr, end=addr)

    def slots_are(addr):
        return all(read(TABLE+8*i, 8) == addr for i in (2, 33))

    run(0x4046f9f4, 0x40415210)
    if not (slots_are(ORIGINAL)):
        raise AssertionError('slots_are(ORIGINAL)')
    baseline = bytes(u.mem_read(ORIGINAL, 80))
    for request, slot in ((0x100003, 2), (0x10800e, 33)):
        run(0x4046fec4, request, end=0x40470298)
        if not (read(SLOT) == slot):
            raise AssertionError('read(SLOT) == slot')
        run(INIT)
        run(EVENT, 2)
        run(EXIT)
        if not ([pc for pc, _ in entries] == list(native[:3:2])+[native[1]]):
            raise AssertionError('[pc for pc, _ in entries] == list(native[:3:2])+[native[1]]')
        if not (entries[1][1] == 2):
            raise AssertionError('entries[1][1] == 2')
        entries.clear()
        put(sym["film_enabled"], 1)
        if not (run(sym["pc_live"]) == 1):
            raise AssertionError('run(sym["pc_live"]) == 1')
        run(sym["pc_install"], 1)
        if not (slots_are(sym["pc_proxy"])):
            raise AssertionError('slots_are(sym["pc_proxy"])')
        put(sym["settings"], 2)
        run(INIT)
        if not (entries.pop()[0] == native[0]):
            raise AssertionError('entries.pop()[0] == native[0]')
        put(sym["settings"], 0)
        for cancel in (0x14, 0x15, 0x1d, 0x20):
            run(INIT)
            run(INIT)
            if not (read(sym["film_ui"]+4) == slot and len(pools) == 1):
                raise AssertionError('read(sym["film_ui"]+4) == slot and len(pools) == 1')
            run(EVENT, 2)
            run(EVENT, 5)
            run(EVENT, 5)
            run(EVENT, 2)
            if not (read(sym["film_draft"]) & 255 == 33):
                raise AssertionError('read(sym["film_draft"]) & 255 == 33')
            run(EVENT, cancel)
            if not (not pools and not read(sym["film_draft"]) and not read(sym["ux"]+4)):
                raise AssertionError('not pools and not read(sym["film_draft"]) and not read(sym["ux"]+4)')
        run(INIT)
        run(EVENT, 2)
        run(EVENT, 0x1c)
        # L-01: keep film_draft alive (minus FILM_OPEN bit 0x20000) until ux_tick commits.
        d_apply = read(sym["film_draft"])
        if not (not pools and d_apply and not (d_apply & 0x20000) and read(sym["ux"]+4) == 20 and not entries):
            raise AssertionError('not pools and d_apply and not (d_apply & 0x20000) and read(sym["ux"]+4) == 20 and not entries')
        put(sym["film_draft"], 0)
        put(sym["ux"]+4, 0)
        run(INIT)
        run(EVENT, 4)
        run(EVENT, 0x1c)
        run(EVENT, 3)
        run(EXIT)
        if not (not pools and [pc for pc, _ in entries] == [native[0], native[2], native[1]]):
            raise AssertionError('not pools and [pc for pc, _ in entries] == [native[0], native[2], native[1]]')
        if not (entries[1][1] == 3):
            raise AssertionError('entries[1][1] == 3')
        entries.clear()
        run(INIT)
        put(CTRL+0x6d8, 1)
        if not (not run(sym["pc_live"])):
            raise AssertionError('not run(sym["pc_live"])')
        pokes.clear()
        run(sym["pc_install"], 0)
        # flush_task must NOT call GUI teardown off-thread while open; it pokes
        # APPLV event bit 4 so the GUI task runs pc_refresh() -> pc_close() safely.
        if not (not read(sym["film_draft"]) and len(pools) == 1 and pokes == [4]):
            raise AssertionError('not read(sym["film_draft"]) and len(pools) == 1 and pokes == [4]')
        run(0x404703f8)
        if not (slots_are(ORIGINAL) and not pools and not read(sym["film_ui"]+4)):
            raise AssertionError('slots_are(ORIGINAL) and not pools and not read(sym["film_ui"]+4)')
        if not (bytes(u.mem_read(ORIGINAL, 80)) == baseline and not entries):
            raise AssertionError('bytes(u.mem_read(ORIGINAL, 80)) == baseline and not entries')
        put(CTRL+0x6d8, 0)
        put(sym["film_enabled"], 0)
        print(f"PASS {request:#x} -> slot {slot}: bypass, edit, cancel, OK, stock, eject, zero PC writes")


if __name__ == "__main__":
    replay(Path(sys.argv[1]))
