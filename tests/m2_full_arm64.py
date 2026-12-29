# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Run the packaged C 1.20 loader, tail and relocated Port with mock OS I/O."""
import ctypes
import json
import os
from pathlib import Path
import struct
import zlib

from m1_arm64 import (Cs, CS_ARCH_ARM64, Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE,
                      PC, LR, SP, X0, pack, require)

ROOT = Path(__file__).resolve().parents[1] / "build/m2-full"
CTRL, ALIAS, PORT, RAM = 0x401ff000, 0x70000000, 0xa10000000, 0xa1702b000
MSG, STACK, END = 0x20000000, 0x2001f000, 0x2001fff0


def run():
    stock = pack.load_stock_eg(Path(os.environ["Z5II_P0"]))
    recipe = json.loads((ROOT / "qemu/recipe.json").read_bytes())
    fragment = (ROOT / "qemu/loader.fragment").read_bytes()
    image = pack.materialize(stock, fragment, recipe, "m2-full")
    manifest = json.loads((ROOT / "manifest.json").read_bytes())
    meta = manifest["port"]
    sym = {k: PORT + v for k, v in meta["full_offsets"].items()}
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    base = pack.EG_BASE_VA
    u.mem_map(base, (len(image)+4095) & ~4095)
    u.mem_write(base, image)
    page = ctypes.create_string_buffer(4096)
    u.mem_unmap(CTRL, 4096)
    for va in (CTRL, ALIAS):
        u.mem_map_ptr(va, 4096, 3, ctypes.addressof(page))
    for va, size in [(MSG, 0x20000), (RAM, 0x300000), (PORT, 0x100000),
                     (0xa02000000, 0x2200000), (0xa04a1c000, 4096)]:
        u.mem_map(va, size)

    def put(addr, value, n=4):
        u.mem_write(addr, value.to_bytes(n, "little"))

    def get(addr, n=4):
        return int.from_bytes(u.mem_read(addr, n), "little")

    def call(addr, *args, until=END):
        u.reg_write(SP, STACK)
        u.reg_write(LR, END)
        for i, arg in enumerate(args):
            u.reg_write(X0+i, arg)
        u.emu_start(addr, until, count=30000000)
        require(u.reg_read(PC) == until, f"unexpected PC at {addr:#x}")
        if until == END:
            require(u.reg_read(SP) == STACK, "unbalanced frame")
        return u.reg_read(X0) & 0xffffffff

    def intercept(addr, fun):
        def hook(vm, pc, size, data):
            result = fun(*(vm.reg_read(X0+j) for j in range(5)))
            vm.reg_write(X0, result or 0)
            vm.reg_write(PC, vm.reg_read(LR))
        u.hook_add(UC_HOOK_CODE, hook, None, addr, addr)

    code = bytearray((ROOT / "FENESTRA/PORTS/P_D6280B.BIN").read_bytes())
    rx, _, rw, size, nreloc, imports, _, iat = struct.unpack_from("<8I", code, 80)
    require(rx == meta["rx"] and rw == meta["rw"] and imports == len(meta["imports"]), "Port header")
    for off, in struct.iter_unpack("<I", code[size:]):
        require(off+8 <= size and off % 8 == 0, "relocation")
        struct.pack_into("<Q", code, off, PORT+struct.unpack_from("<Q", code, off)[0])
    require(size + 4*nreloc == len(code), "relocation count")

    def copy(dst, src, count, *_):
        u.mem_write(dst, bytes(u.mem_read(src, count)))
        return dst

    def fill(dst, value, count, *_):
        u.mem_write(dst, bytes([value & 255])*count)
        return dst

    def reset_port():
        u.mem_write(PORT, bytes(code[:size]).ljust(rx+rw, b"\0"))
        for i, name in enumerate(meta["imports"]):
            if name in ("fx_memcpy", "memcpy", "fx_memset", "memset"):
                put(PORT+iat+8*i, MSG+0x1000+4*i, 8)
    for i, name in enumerate(meta["imports"]):
        if name in ("fx_memcpy", "memcpy", "fx_memset", "memset"):
            intercept(MSG+0x1000+4*i, copy if name.endswith("cpy") else fill)
    reset_port()

    def translate(vm, pc, size, pair):
        dst, src = pair
        va = vm.reg_read(src)
        vm.reg_write(dst, RAM if va in (CTRL, ALIAS) else va & ~4095)
        vm.reg_write(PC, pc+4)

    cs = Cs(CS_ARCH_ARM64, 0)
    cs.skipdata = True
    for data, origin in ((fragment, 0x401f8000), (bytes(code[:rx]), PORT)):
        probe = None
        for ins in cs.disasm(data, origin):
            if ins.mnemonic == "at":
                probe = ins.address, X0+int(ins.op_str.split(", x")[1])
            if (probe and ins.mnemonic == "mrs" and "par_el1" in ins.op_str and
                    ins.address - probe[0] <= 12):
                dst = X0+int(ins.op_str.split(",")[0][1:])
                u.hook_add(UC_HOOK_CODE, translate, (dst, probe[1]), ins.address, ins.address)
                probe = None

    args = [7, 2, 3, 4, 5, 6, 7, 8]
    for name, (site, entry, hole) in recipe["hooks"].items():
        if name == "ptp":
            desc = call(site, 0x94f0)
            require(get(desc) == 0x94f0, "PTP descriptor")
            call(site, 1, until=0x40803b7c)
            continue
        require(get(0x401f8000+hole) == int.from_bytes(stock[site-base:site-base+4], "little"),
                "wrong displaced word " + name)
        if name == "dispatch":
            continue
        for gate, callback in ((42, 0), (46, END)):
            put(CTRL+4, gate)
            for off in (0x6b0, 0x6b8, 0x6c0):
                put(CTRL+off, callback, 8)
            call(site, *args, until=site+4)
            require([u.reg_read(X0+i) for i in range(8)] == args and u.reg_read(LR) == END, name)
    flag = recipe["hooks"]["flag_get"][0]
    for gate, enabled, ident in ((42, 0, 16), (46, 1, 16), (42, 1, 17), (42, 1, 16)):
        put(CTRL+4, gate)
        put(CTRL+0x6b8, enabled)
        if enabled and ident == 16 and gate == 42:
            require(call(flag, ident) == 1, "flag hit")
        else:
            call(flag, ident, until=flag+4)
            require(u.reg_read(SP) == STACK-32 and u.reg_read(X0) == ident, "flag fallback")

    # Execute the original dispatch prologue. Only its body is external.
    def original(vm, pc, size, data):
        vm.reg_write(SP, vm.reg_read(SP)+64)
        vm.reg_write(PC, vm.reg_read(LR))
    at = pack.DISPATCH_SITE_VA+4
    u.hook_add(UC_HOOK_CODE, original, None, at, at)
    tasks, locks, opens = [], [], []
    cursor = RAM+4096
    allocations, freed = [], []
    fail_allocation = 0
    fail_task = fail_resume = False
    sd = manifest.get("m1_profile") == "m3-sd"
    removed = []
    card_b = 0xa035b14e0+104
    mount_delay = 0

    def delay(ms, *_):
        nonlocal mount_delay
        if mount_delay:
            require(ms == 50 and not opens, "early probe during staggered mount")
            mount_delay -= ms
            if not mount_delay:
                put(card_b+76, 4)
        return 0

    def allocate(n, pool, *_):
        nonlocal cursor
        require(pool == 0, "Heap allocation")
        allocations.append(n)
        if n == fail_allocation:
            return 0
        a = cursor
        cursor += (n+15) & ~15
        return a

    def mutex(desc, *_):
        require(get(desc) == 2, "mutex policy")
        locks.append(len(locks)+1)
        return locks[-1]

    def acquire(obj, *_):
        require(get(obj) in locks, "uninitialized mutex")
        return 1

    files, applied, pending = {}, [], bytearray()
    bad_syntax, dir_calls = set(), []
    reads, indices = [], []

    def read_file(fd, data, count, out, *_):
        if fd == 7:  # stop the boot worker at its first native payload read
            return 1
        require(fd == 8, "file descriptor")
        reads.append(count)
        part = pending[:count]
        del pending[:count]
        if part:
            u.mem_write(data, bytes(part))
        put(out, len(part))

    def opened(path, mode, *_):
        name = bytes(u.mem_read(path, 40)).split(b"\0")[0]
        opens.append(name)
        if name in bad_syntax:
            return 0x80001001
        if not mode and name in files:
            pending[:] = files[name]
            return 8
        create = 0x101 if sd else 0x301
        if mode == create:
            if sd:
                require(removed and removed.pop() == name and name not in files, "exclusive after unlink")
            files[name] = b""
        if name.endswith(b"BOOT.BIN") or mode == create:
            return 7
        return 0x80000010

    def written(fd, data, n, out, *_):
        require(fd == 7 and (files[opens[-1]] or bytes(u.mem_read(data, 4)) == b"FNVM"), "record")
        files[opens[-1]] += bytes(u.mem_read(data, n))
        put(out, n)

    intercept(0x40d3168c, allocate)
    intercept(0x40d316cc, lambda addr, *_: freed.append(addr))
    def submit(desc, *_):
        if fail_task and get(desc+32, 8) == 8192:
            return 0
        tasks.append(get(desc+16, 8))
        return len(tasks)

    if manifest.get("m1_profile") == "m3-sd":
        for addr in (0x40e87d68, 0x40e87d4c, 0x40e87e24, 0x406af528):
            intercept(addr, lambda *_: 0)
    intercept(0x4018507c, submit)
    intercept(0x401855f8, lambda *_: int(fail_resume and len(tasks)>1))
    intercept(0x40187b18, delay)
    intercept(0x4017f8dc, mutex)
    intercept(0x40d318f8, acquire)
    intercept(0x40d318e4, acquire)
    intercept(0x402e6a04, opened)
    intercept(0x402e6c98, written)
    intercept(0x402e6bd4, read_file)
    intercept(0x403f8d48, lambda prop, val, *_: applied.append((prop, val)) or 1)
    intercept(0x403fb0e4, lambda *_: applied.append("refresh"))
    for addr in (0x402e6a64, 0x402e70f0, 0x408d1468, 0x410bcfbc, 0x40c7a768):
        intercept(addr, lambda *_: 0)
    intercept(0x40c7a680, lambda *_: 1)
    directories, entries = {}, []

    def dir_open(path, fd, *_):
        name = bytes(u.mem_read(path, 40)).split(b"\0")[0]
        dir_calls.append(name)
        if name not in directories:
            return 0x80000010
        entries[:] = directories[name]
        put(fd, 13)

    def dir_next(fd, data, *_):
        require(fd == 13, "directory handle")
        if not entries:
            return 0x80000030
        name, attr = entries.pop(0)
        u.mem_write(data, name+b"\0")
        put(data+0x20e, attr, 1)

    def unlink(path, *_):
        name = bytes(u.mem_read(path, 40)).split(b"\0")[0]
        if sd and name[1:].startswith(b":\\FENESTRA\\NVM\\D6280B\\B_"):
            require(name[0] in (65, 66) and name[-2:] in (b".0", b".1") and
                    name[-4:-2] in b"07 0D 0E 0F 10 11 4C 4F 55 57".split(), "journal whitelist")
            removed.append(name)
            return 0 if files.pop(name, None) is not None else 0x80000010
        require(name == br"A:\DCIM\DSC.NEF", "unprotected file only")
        directories[br"A:\DCIM"].remove((b"DSC.NEF", 32))

    def index_of(path, *_):
        indices.append(get(path, 1))
        return indices[-1]-65

    intercept(0x408d14c8, index_of)
    intercept(0x402e7180, dir_open)
    intercept(0x402e7230, dir_next)
    intercept(0x402e7280, lambda *_: 0)
    intercept(0x402e6f60, unlink)
    intercept(0x40c7ab18, lambda *_: 0)
    for name in ("read_block", "read_schema"):
        intercept(recipe["hooks"][name][0]+4, lambda *_: 0)

    def event(cmd, slot):
        put(MSG+32, cmd)
        put(MSG+40, slot)
        call(pack.DISPATCH_SITE_VA, MSG, int(cmd not in (31, 32)))

    def published():
        return tuple(get(CTRL+i, 8) for i in (0x680, 0x6b0, 0x6b8, 0x6c0))

    def tick():
        # Execute the real monitor loop up to its first sleep.
        u.reg_write(SP, STACK)
        u.emu_start(tasks[-1], 0x40187b18, count=30000000)
        require(u.reg_read(PC) == 0x40187b18 and get(CTRL+4) == 42, "monitor tick")

    def boot(slot, free, opt=False, post_free=None):
        nonlocal cursor
        cursor = RAM+4096
        allocations.clear()
        freed.clear()
        tasks.clear()
        u.mem_write(CTRL, bytes(4096))
        reset_port()
        count = len(tasks)
        event(25, slot)
        event(25, 1-slot)
        require(len(tasks) == count+1 and get(CTRL+0x6a0) == slot, "single owner")
        put(CTRL+4, 42)
        u.mem_write(0xa035b14e0, bytes(208))
        card = 0xa035b14e0+slot*104
        put(card+5, 1, 1)
        put(card+8, 2)
        put(card+76, 4)
        drive = 65+slot
        opens.clear()
        require(call(0x401f8780, ALIAS) == drive and len(opens) == 9, "tail resolver")
        put(sym["z5_drive"], drive, 1)
        put(0xa033664e0, RAM, 8)
        put(0xa033664e8, 0xb00000)
        put(0xa033664f0, RAM, 8)
        put(RAM+16, free, 8)
        marker = bytes([drive])+br":\FENESTRA\VNVM.ON"
        if opt:
            files[marker] = b"1"
        else:
            files.pop(marker, None)
        result = call(sym["z5_full_start"], ALIAS)
        if fail_resume:
            require(result and len(tasks) == 2 and not freed and not any(published()) and
                    get(CTRL+4) & 4, "failed RESUME must pin the task stack and guard")
            return
        if fail_allocation or fail_task:
            require(result and len(set(freed)) == (2 if fail_task else 1)
                    and not any(published()), "partial-init cleanup")
            return
        require(result == 0 and allocations[-2:] == [360, 8192], "lightweight Port start")
        require(get(sym["z5_full_diag"]) == 1 and marker not in opens, "early VNVM")
        require(get(CTRL+0x700) == 0x3246324d and get(CTRL+0x704) == 1,
                "M2F2 before power poll or menu retries")
        if post_free is not None:
            put(RAM+16, post_free, 8)
        call(sym["z5_full_post_menu"])
        require(marker in opens, "post-menu opt-in probe")
        require(all(path[0] == drive for path in opens), "wrong drive")
        put(CTRL+0x680, END, 8)
        require(published() == (END, sym["z5_guard_entry"], 1, sym["z5_icon_entry"]), "publication")

    def fx10():
        req, buf = MSG+0x200, MSG+0x4000
        u.mem_write(req, struct.pack("<IHHII", 16, 1, 0x94f0, 37, 0x46583130))
        u.mem_write(buf, b"X"*4096)
        intercept(0x4080414c, lambda *_: buf)
        intercept(0x40804188, lambda *_: 4096)
        intercept(0x4080452c, lambda *_: 1)
        intercept(0x4080423c, lambda *_: 0)
        require(call(get(desc+48, 8), desc, req) == 1, "FX10")
        require(get(buf+12) & 1 and get(buf+132) == 42 and
                not any(u.mem_read(buf+0x680, 4096-0x680)), "legacy FX10 redaction")
        import fx10_diag
        put(req+12, 0x46583131)
        put(CTRL+0x700, 0)
        put(CTRL+0x730, 1)
        require(call(get(desc+48, 8), desc, req) == 1 and
                not any(u.mem_read(buf+0x700, 72)), "unpublished extension must be all zero")
        put(CTRL+0x700, 0x3246324d)
        require(call(get(desc+48, 8), desc, req) == 1, "FX10 extension")
        packet = bytes(u.mem_read(buf, 4096))
        snap = fx10_diag.parse_fx10_diag(packet)
        require(snap["m2_full"]["features"] == get(sym["z5_full_diag"]) and
                snap["power_raw"]["valid"] == 1 and not any(packet[0x680:0x700]) and not any(packet[0x748:]), "M2F2 redaction")

    if sd:
        fail_resume = True
        boot(0, 9500000)
        fail_resume = False
    fail_task = True
    boot(0, 9500000)
    fail_task = False
    fail_allocation = 8192
    boot(0, 9500000)
    fail_allocation = 0
    boot(1, 9500000, True, 7800000)
    require(get(sym["z5_full_diag"]) == 1 and 202808 not in allocations, "low headroom")
    if manifest.get("m1_profile") == "m3-sd":
        # Three resident blocks, one scene, and four handles per owner.
        threshold = 7864320 + 505824 + 131168 + 128 + 32768 + 32*128
        boot(1, 9500000, True, threshold - 1)
        require(get(sym["z5_full_diag"]) == 1 and 202808 not in allocations, "insufficient scene reserve")
        boot(1, 9500000, True, threshold)
        require(get(sym["z5_full_diag"]) == 3, "exact VNVM reserve")
        boot(1, 9500000, True, 8665392)
        require(get(sym["z5_full_diag"]) == 3, "two-module budget")
    boot(1, 9500000)
    require(202808 not in allocations, "default no scratch")
    fx10()
    require(get(sym["z5_full_diag"]) == 1, "Safe Format only")
    for event_id in (24, 26, 27, 28):
        put(CTRL+4, 42)
        for off in (0x680, 0x6b0, 0x6b8, 0x6c0):
            put(CTRL+off, 1, 8)
        old = get(CTRL+0x6ac)
        event(event_id, 0)
        require(all(published()) and get(CTRL+4) == 42 and get(CTRL+0x6ac) == old+1, "inactive")
        event(event_id, 1)
        require(not any(published()) and get(CTRL+4) == 46, "emergency")
    boot(0, 9500000, True)
    require(get(sym["z5_full_diag"]) == 3 and allocations[-3:] == [202808, 99896, 202736],
            "shutdown reservations")
    sites = {name: rec[0] for name, rec in recipe["hooks"].items()}
    for name in ("format", "format_mbr"):
        require(call(sites[name], 0x41f1c9f9) == 0x80005010, "uncertain root")
        call(sites[name], 0x4297c4f9, until=sites[name]+4)
    directories[b"A:\\"] = [(b"FENESTRA", 16), (b"DCIM", 16)]
    directories[br"A:\DCIM"] = [(b"DSC.NEF", 32)]
    directories[br"A:\FENESTRA"] = [(b"BOOT.BIN", 32)]
    initial = published()
    generation = get(CTRL+0x6ac)
    event(29, 0)
    put(0xa035b14e0+76, 2)
    tick()
    require(call(sites["format"], 0x41f1c9f9) == 0x80005010, "transient mount failure")
    event(25, 0)
    put(0xa035b14e0+76, 4)
    event(30, 0)
    tick()
    require(published() == initial and get(CTRL+4) == 42 and get(CTRL+0x6ac) == generation,
            "failed first click keeps dispatcher armed")
    event(29, 0)
    event(31, 0)
    require(call(sites["format"], 0x41f1c9f9) == 0, "ordered Safe Format")
    event(25, 0)
    tick()
    event(30, 0)
    event(32, 0)
    event(29, 0)
    require(call(sites["format_mbr"], 0x41f1c9f9) == 0, "second Safe Format")
    event(25, 0)
    event(30, 0)
    tick()
    require(not directories[br"A:\DCIM"] and directories[br"A:\FENESTRA"] == [(b"BOOT.BIN", 32)]
            and get(CTRL+0x6ac) == generation and not get(CTRL+4) & 4
            and get(CTRL+0x6b0, 8) and published() == initial, "preserved guard and FENESTRA")
    directories.clear()
    put(card_b+5, 1, 1)
    put(card_b+76, 2)
    event(23, 1)
    tick()
    require(get(CTRL+0x6ac) != get(CTRL+0x6c8) and published() == initial, "pending insert")
    reads.clear()
    indices.clear()
    pending[:] = b"t"*8193
    require(call(0x401f8004, 8, MSG+0x5000, 8193, MSG+0x4000) == 0
            and get(MSG+0x4000) == 8193 and bytes(u.mem_read(MSG+0x5000, 8193)) == b"t"*8193,
            "active DMA across pending insert")
    require(reads == [8192, 1] and not indices, "chunk size and cached VFS index")
    put(card_b+76, 4)
    event(25, 1)
    tick()
    require(get(CTRL+0x6ac) == get(CTRL+0x6c8) and published() == initial, "insert accepted")
    put(card_b+5, 0, 1)
    event(27, 1)
    tick()
    require(get(CTRL+0x6ac) == get(CTRL+0x6c8) and published() == initial, "removal isolated")
    buf = RAM+0x280000
    put(buf, 0x76543210)
    put(buf+128, buf, 8)
    put(buf+136, 16)
    for op in ("write_block", "write_schema", "erase_block"):
        require(call(sites[op], 0x4f, buf+128 if op.endswith("schema") else buf, 16) == 1, op)
    for op in ("read_block", "read_schema"):
        require(call(sites[op], 0x4f, buf+128 if op.endswith("schema") else buf, 16) == 0, op)
    for op in ("query_b", "query_a", "clear_a"):
        call(sites[op], *args, until=sites[op]+4)
        require([u.reg_read(X0+i) for i in range(4)] == args[:4], op)
    cookie, request, reply = buf+512, buf+640, buf+2048
    service = sym["z5_icon_resource"]
    require(call(service, 1, 1, cookie, 0, 0) == 0, "icon attach")
    require(call(service, 2, 3, cookie, request, reply) != 0, "wrong owner")
    put(request+32, 1, 8)
    put(request+40, 1, 8)
    require(call(service, 1, 3, cookie, request, reply) == 0, "enable")
    put(0xa02822518, 0x19f0)
    put(0xa03058e40, buf+256, 8)
    put(buf+256, 0x1693)
    for op, arg in (("lookup_ptr", buf+256), ("lookup_map", 0), ("lookup_direct", 0x1693)):
        require(call(sites[op], arg, buf+320, buf+336) == 0, op)
        ptr = get(buf+336, 8)
        require(PORT < ptr < PORT+rx and bytes(u.mem_read(ptr, 4)) == b"\x89PNG", op)
    # Advance the monitor's architectural clock without sleeping on the host.
    clock = {"cntpct_el0": 1000, "cntfrq_el0": 1000}
    def sample(vm, pc, size, pair):
        dst, counter = pair
        vm.reg_write(dst, clock[counter])
        vm.reg_write(PC, pc+4)
    clocks = []
    for ins in cs.disasm(bytes(code[:rx]), PORT):
        if ins.mnemonic == "mrs" and ins.op_str.split(", ")[-1] in clock:
            dst, counter = ins.op_str.split(", ")
            clocks.append(u.hook_add(UC_HOOK_CODE, sample, (X0+int(dst[1:]), counter),
                                     ins.address, ins.address))
    event(31, 0)
    tick()
    for elapsed, expected in ((14999, 2), (15000, 0)):
        clock["cntpct_el0"] = 1000+elapsed
        u.reg_write(X0, 0)
        u.emu_start(u.reg_read(LR), 0x40187b18, count=30000000)
        require(u.reg_read(PC) == 0x40187b18 and get(CTRL+0x6d8) == expected
                and published() == initial, "orphan async format watchdog")
    for handle in clocks:
        u.hook_del(handle)
    for cmd in (8, 11):
        event(cmd, 0)
        tick()
        require(published() == initial and get(CTRL+0x6a8) == 1 and get(CTRL+4) == 42, "shutdown drain")
        if sd:
            diag = PORT + meta["sd_log_offset"]
            require(get(diag+8) == (1 if cmd == 8 else 2) and not get(diag+12), "early shutdown pass")
        event(cmd+1, 0)
        tick()
        require(get(CTRL+0x6a8) == 0 and published() == initial and
                get(sym["z5_full_diag"]+8) == 1, "cancel recovery")
    put(card_b+5, 1, 1)
    event(25, 1)
    tick()
    event(8, 0)
    count = len(allocations)
    put(buf+136, 99896)
    require(call(sites["write_schema"], 0x10, buf+128, 0) == 1, "shutdown schema")
    put(card_b+5, 0, 1)
    event(27, 1)
    event(29, 0)
    event(31, 0)
    tick()
    require(get(CTRL+0x6d8) == 3 and published() == initial, "drain respects live sync format")
    event(30, 0)  # Drop the async end 32.
    tick()
    require(not get(CTRL+0x6d8), "stale async bit must not block drain")
    require(len(files[br"A:\FENESTRA\NVM\D6280B\B_10.0"]) == 99896+72, "early flush")
    event(11, 0)
    require(call(sites["write_block"], 0x57, buf, 202736) == 1, "late block")
    tick()
    require(len(files[br"A:\FENESTRA\NVM\D6280B\B_57.0"]) == 202736+72
            and count == len(allocations) and not get(sym["z5_full_diag"]+4) & 2, "dual drain")
    require(call(sites["write_block"], 0x4f, buf, 16) == 1, "final write")
    put(0xa03d34711, 1, 1)
    event(31, 0)  # A late async start must not block sealing either.
    u.reg_write(SP, STACK)
    u.emu_start(tasks[-1], 0x40185d98, count=30000000)
    require(u.reg_read(PC) == 0x40185d98 and get(CTRL+0x6a8) == 2 and
            not any(published()) and get(CTRL+4) == 46 and opens[-1].endswith(b"B_4F.1"), "drained")
    # Cold boot with the exact final record emitted by the task, plus
    # a v1 language request on B. The native calls must be ordered.
    rec = files[opens[-1]]
    files.clear()
    files[b"B"+opens[-1][1:]] = rec
    header = struct.pack("<4sII", b"LANG", 1, 4)
    value = struct.pack("<I", 35)
    files[br"B:\FENESTRA\LANG.CFG"] = header + struct.pack("<I", zlib.crc32(header+value)) + value
    put(0xa03d34711, 0, 1)
    boot(1, 9500000, True)
    require(get(0xa03f5daf8) == 0x76543210, "cold replay")
    require(applied == [(0x02001b00, 35), "refresh"], "language config")
    require(call(sites["format"], 0x4297c4f9) == 0x80005010, "B guarded")
    call(sites["format"], 0x41f1c9f9, until=sites["format"]+4)
    directories[b"B:\\"] = [(b"DCIM", 16)]
    for _ in range(2):
        require(call(sites["format"], 0x4297c4f9) == 0x80005010, "missing protection must fail closed")
        tick()
        require(all(published()) and get(CTRL+4) == 42, "guard retained on failed format")
    directories.clear()
    # Run the task address actually submitted by the loader. Its first
    # probe and the real open must both use B, without manually setting
    # the drive in the Port. Stop before loading proprietary OS services.
    u.mem_write(CTRL, bytes(4096))
    opens.clear()
    event(25, 1)
    call(tasks[-1], 0, until=0x40185d98)
    require(opens.count(br"B:\FENESTRA\BOOT.BIN") == 2 and
            all(path.startswith(b"B:") for path in opens), "B worker")
    u.mem_write(CTRL, bytes(4096))
    opens.clear()
    put(0xa035b14e0+5, 1, 1)
    put(0xa035b14e0+76, 4)
    put(card_b+76, 2)
    mount_delay = 200
    event(25, 0)
    call(tasks[-1], 0, until=0x40185d98)
    require(not mount_delay and opens.count(br"A:\FENESTRA\BOOT.BIN") == 2
            and br"B:\SAFE.FLAG" in opens, "staggered boot at 200 ms")
    boot(0, 9500000)
    put(card_b+5, 1, 1)
    put(card_b+76, 4)
    event(25, 1)
    files[br"B:\FENESTRA\SAFE.FLAG"] = b"1"
    u.reg_write(SP, STACK)
    u.emu_start(tasks[-1], 0x40185d98, count=2000000)
    require(u.reg_read(PC) == 0x40185d98 and not any(published()) and get(CTRL+4) & 4,
            "new inactive SAFE.FLAG must disarm")
    u.mem_write(CTRL, bytes(4096))
    put(card_b+5, 0, 1)
    event(25, 0)
    put(CTRL+4, 42)
    dir_calls.clear()
    directories[b"A:\\"] = [(b"IMAGE.NEF", 32)]*1050
    bad_syntax.update((br"A:\SAFE.FLAG", br"A:\FENESTRA\BOOT.BIN"))
    opens.clear()
    require(not call(0x401f8780, ALIAS) and get(CTRL+4) & 4
            and opens[-1] == br"A:\FENESTRA\BOOT.BIN" and dir_calls == [b"A:\\"],
            "long SAFE.FLAG scan must not turn a BOOT.BIN error into absence")
    print("PASS staggered boot, hot-swap, ordered format, cancel, dual drain, reservations")
    print("PASS 17 entry sites, FX10, relocated Port, A/B, low General, late write, drain,"
          " emergency, icons, B cold replay, LANG.CFG")


if __name__ == "__main__":
    run()
