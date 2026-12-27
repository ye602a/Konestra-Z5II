# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Exercise both packaged PTP routes and all ten U201 sites on C 1.20."""
import json
import os
from pathlib import Path
import struct

from m1_arm64 import (Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, X0, LR, SP, PC, pack, require)
from unicorn.arm64_const import UC_ARM64_REG_NZCV as NZCV
import m4_build
from unicorn import arm64_const as arm

ROOT = Path(__file__).resolve().parents[1] / "build/m4-furrykon"


def run():
    stock = pack.load_stock_eg(Path(os.environ["Z5II_P0"]))
    recipe = json.loads((ROOT / "qemu/recipe.json").read_bytes())
    image = pack.materialize(stock, (ROOT / "qemu/loader.fragment").read_bytes(), recipe, "m4-furrykon")
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    base = pack.EG_BASE_VA
    u.mem_map(base, (len(image)+4095) & ~4095)
    u.mem_write(base, image)
    u.mem_map(0xa02000000, 0x3000000)
    pool, req, buf, stack, end = 0xa1702b000, 0x20000000, 0x20001000, 0x2001fff0, 0x20004000
    u.mem_map(pool, 0x4000)
    u.mem_map(req, 0x20000)

    def put(va, value, n=4):
        u.mem_write(va, value.to_bytes(n, "little"))

    def get(va, n=4):
        return int.from_bytes(u.mem_read(va, n), "little")

    def call(va, *args, until=end, lr=end):
        u.reg_write(SP, stack)
        u.reg_write(LR, lr)
        u.reg_write(NZCV, 0xa0000000)
        for j, arg in enumerate(args):
            u.reg_write(X0+j, arg)
        u.emu_start(va, until, count=1000000)
        require(u.reg_read(PC)==until and u.reg_read(SP)==stack, "PC/SP at "+hex(va))
        return u.reg_read(X0)

    def intercept(va, callback):
        def hook(vm, pc, size, data):
            value = callback()
            vm.reg_write(X0, value or 0)
            vm.reg_write(PC, vm.reg_read(LR))
        u.hook_add(UC_HOOK_CODE, hook, None, va, va)

    lookup = pack.PTP_TAIL_SITE_VA
    codes = set()
    for table, count in ((0x43f7d860, 18), (0x43f7dd20, 156), (0x43f80460, 6)):
        for i in range(count):
            va = table+64*i
            code = get(va)
            require(call(lookup, code, 1)==va and stock[va-base:va-base+64]==u.mem_read(va,64), "stock")
            codes.add(code)
    require(len(codes)==180 and not call(lookup, 0xffff, 1), "180 opcodes")
    desc = call(lookup, 0x94f0, 1)
    check, execute = struct.unpack("<QQ", u.mem_read(desc+40, 16))
    responses, sent = [], []

    def send():
        require([u.reg_read(X0+i) for i in range(4)]==[req, buf, 4096, 0xffffffff], "data phase")
        sent.append(bytes(u.mem_read(buf, 4096)))
        return 1

    intercept(0x4080414c, lambda: buf)
    intercept(0x40804188, lambda: 4096)
    intercept(0x4080452c, send)
    intercept(0x4080423c, lambda: responses.append(u.reg_read(X0+1)))
    intercept(0x408d14c8, lambda: 0)
    volumes = 0xa04c59740
    intercept(0x408d1468, lambda: 0 if get(volumes+0x70+0xe0*u.reg_read(X0),1) else 0x80001003)
    put(0xa033664e0, pool+8192, 8)
    put(0xa033664e8, 16384)
    put(0xa033664f0, pool, 8)
    # Unicorn has no target SMP page tables. Supply the AT result at
    # the MRS boundary, but execute the actual guard, LDAR and both exits.
    probe = struct.pack("<I", 0xd5087809)  # AT S1E1R, x9
    observer = image[0x401d0000-base:0x401e0000-base]
    require(observer.count(probe)==1, "single shared translation probe")
    at = 0x401d0000 + observer.index(probe)
    par = 0xa1702b000

    def translation(vm, pc, size, data):
        require(vm.reg_read(X0+9)==0x401ff750, "AT slot")
        vm.reg_write(X0+12, par)
        vm.reg_write(PC, pc+12)

    u.hook_add(UC_HOOK_CODE, translation, None, at, at)
    put(0x401ff750, pool, 8)
    put(pool+0x80, 0x44534b46)
    put(pool+0x84, 1)
    put(pool+0xc8, pool, 8)
    put(pool+0x304, 0x44534b46)
    put(pool+0x280, 42)
    put(pool+0x380, pool, 8)
    u.mem_write(pool+0x800, b"X"*2048)
    for param in (0x46583130, 0, 0x46583131, 0x464b4233, 0x464b5344):
        u.mem_write(req, struct.pack("<IHHII", 16, 1, 0x94f0, 8, param))
        require(call(check, desc, req)==call(execute, desc, req)==1 and responses[-1]==0x2001, "dispatch")
        data = sent[-1]
        if param in (0x46583130, 0x46583131):
            require(data[:4]==b"FX10" and not any(data[0x748:]), "FX10 leak")
        else:
            require(data[:12]==struct.pack("<4sII", b"FKB3", 2, 4096) and data[12]&1 and
                    not any(data[0xc8:0xd0]+data[0x180:0x400]+data[0x800:]) and
                    data[256]==data[380]==42, "FKB3 projection")
    put(pool+0x300, 1)
    require(not call(execute, desc, req) and responses[-1]==0x2019, "unstable FKB3")
    put(pool+0x300, 0)
    put(req+12, 1)
    require(not call(execute, desc, req) and responses[-1]==0x201d and len(sent)==5, "bad param")
    print("PASS 180 descriptors, FX10/FX11, FKB3 zero/explicit/FKSD, odd sequence, invalid selector")

    ipu = pool+0x300
    gate = ipu+108
    sites = m4_build.SITES
    node = 0xa02fbaae0
    packet = pool+0x3000
    put(node+0x30, 0x40c8a318, 8)
    put(node+0x28, 0xa8)
    put(node+0x20, packet, 8)
    put(packet+0x1c, 9)
    u.reg_write(X0+19, node)
    u.reg_write(X0+26, node)

    present = True
    ready_value = 1

    def native_return(kind):
        if kind=="service" and present:
            require(get(ipu+116)==1, "service span")
        sp = u.reg_read(SP)
        if kind=="ready":
            require(u.reg_read(X0+8)==0xaf60, "ready displaced mov")
            return ready_value
        frame = 128 if kind=="service" else 32
        require(sp==stack-112-frame, "displaced frame")
        if kind!="service":
            require(get(sp, 8)==u.reg_read(X0+20), "displaced str")
        u.reg_write(SP, sp+frame)
        return 0

    for name in ("ready", "take", "post", "service"):
        intercept(sites[name][0]+4, lambda k=name: native_return(k))
    regs = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(31)]
    saved = bytes(u.mem_read(pool, 0x4000))
    slot = 0x401ff750
    for mode in ("unmapped", "NOR", "zero", "unaligned", "outside", "magic", "self", "live"):
        present = mode=="live"
        par = 1 if mode=="unmapped" else 0x401ff000 if mode=="NOR" else 0xa1702b000
        if mode=="unmapped":
            u.mem_unmap(0x401ff000, 4096)
        else:
            if mode=="NOR":
                u.mem_map(0x401ff000, 4096)
            put(slot, {"zero":0, "unaligned":pool+1, "outside":0xa00000000}.get(mode, pool), 8)
        u.mem_write(pool, saved)
        if mode=="magic":
            put(pool+0x80, 0)
        if mode=="self":
            put(pool+0xc8, 0, 8)
        u.mem_write(req, struct.pack("<IHHII",16,1,0x94f0,9,0))
        require(call(execute, desc, req)==1 and bool(sent[-1][12]&1)==present, "FKB3 "+mode)
        for name, (site, target) in sites.items():
            values = [0xcafe000000000000+i for i in range(31)]
            values[1], values[3], values[19], values[26] = 0xa013cc000, 1, node, node
            lr = 0x40c8951c if name=="ready" else end
            values[30] = lr
            for reg, value in zip(regs, values):
                u.reg_write(reg, value)
            if name in ("take","post") and present:
                put(gate,1)
            before = bytes(u.mem_read(ipu,120))
            wrapper = name in ("ready","take","post","service")
            call(site, lr=lr, until=lr if wrapper else target or site+4)
            if wrapper:
                values[0] = int(name=="ready")
            if name in ("ready","submit4","submit8"):
                values[8] = dict(ready=0xaf60,submit4=31,submit8=34)[name]
            if name=="complete":
                values[28] = get(node+0x30,8)
            if target:
                values[30] = site+4
            for i, reg in enumerate(regs):
                require(u.reg_read(reg)==values[i], f"{mode} {name} x{i}")
            require(u.reg_read(NZCV)==0xa0000000, mode+" flags "+name)
            if not present:
                require(before==u.mem_read(ipu,120), mode+" wrote observer")
    print("PASS unmapped/NOR/NULL/alignment/range/magic/self/live x 10, x0..30 + SP/NZCV, displaced effects, FKB3")
    u.mem_write(pool, saved)
    ready_value=0
    require(not call(sites["ready"][0], until=0x40c8952c, lr=0x40c8952c) and not get(gate), "not ready")
    ready_value=1
    call(sites["ready"][0])
    require(get(ipu+8), "unknown caller must poison")
    u.mem_write(pool, saved)
    u.reg_write(X0+19,node)
    u.reg_write(X0+26,node)
    for caller, expected in ((0x9518, 0), (0x9528, 1)):
        lr = 0x40c80004+caller
        require(call(sites["ready"][0], until=lr, lr=lr)==1 and get(gate)==expected, "reservation")
    call(sites["take"][0])
    require(not get(gate), "null take")
    call(sites["ready"][0], until=lr, lr=lr)
    call(sites["post"][0])
    call(sites["service"][0])
    require(not get(gate) and not get(ipu+116), "retirement")
    put(gate, 1<<31)
    require(not call(sites["ready"][0], until=lr, lr=lr) and get(gate+4)==1, "closed gate")
    put(gate, 1<<30)
    require(call(sites["ready"][0], until=lr, lr=lr)==1 and get(gate)==1<<30, "retired gate")
    put(gate, 0)
    for name in ("submit4", "complete", "submit8", "complete", "dma_boot", "dma_late", "reset"):
        site, target = sites[name]
        call(site, 0, 0xa013cc000, 0, 1, until=target or site+4)
        require(u.reg_read(LR)==(site+4 if target else end) and u.reg_read(NZCV)==0xa0000000,
                "LR/NZCV: "+name)
        require(get(ipu+12)==int(name.startswith("submit")), "pending: "+name)
    require([get(ipu+k) for k in (16,20,28,32,8)]==[2,2,2,1,1], "observer counters")
    u.mem_write(pool,saved)
    put(pool,2)
    put(pool+0x40,8200000)
    put(gate,1<<31)
    require(call(sites["ready"][0],until=lr,lr=lr)==1 and not get(gate+4),"RO denied native")
    put(gate,0)
    call(sites["ready"][0])
    for name in ("submit4","complete","submit8","complete","dma_boot","dma_late","reset"):
        site,target=sites[name]
        call(site,0,0xa013cc000,0,1,until=target or site+4)
    require([get(ipu+k) for k in (16,20,28,32,108,112,116)]==[2,2,2,1,0,0,0] and
            get(pool+0x44)==1, "RO observation")
    u.mem_write(req,struct.pack("<IHHII",16,1,0x94f0,10,0))
    require(call(execute,desc,req)==1 and struct.unpack_from("<4I",sent[-1],0x6c)==
            (0x4f52344d,2,1,8200000) and struct.unpack_from("<2I",sent[-1],0x160)==(2,2) and
            struct.unpack_from("<2I",sent[-1],0x170)==(2,1), "RO FKB3")
    print("PASS RO native admission, submit/complete/DMA/reset/unknown and FKB3 low")
    # Invoke the linked EL1 supervisor across a pending then accepted
    # secondary event. Only the secondary half of the generation changes.
    a, inp, out = 0x401ff000, req+0x6000, req+0x6100
    for va, value in ((0xa03057e18,20),(0xa02fbd820,15),(0xa028139f4,1)):
        put(va,value)
    def request_open():
        path = bytes(u.mem_read(u.reg_read(X0), 21)).split(b"\0")[0]
        require(path[1:]==b":\\FURRYKON\\Z5II.REQ", "unexpected supervision path")
        return 1 if path[0]==65+owner else 0x80000010

    def request_read():
        nonlocal reads
        reads += 1
        put(u.reg_read(X0+1), 51, 1)
        put(u.reg_read(X0+3), reads % 2)
        return 0

    intercept(0x402e6a04,request_open)
    intercept(0x402e6a64,lambda: 0)
    intercept(0x402e6bd4,request_read)
    put(0xa04c59708,1)
    for owner in (0,1):
        reads=0
        put(volumes+0x70,1,1)
        u.mem_write(volumes+0x10,bytes((65+owner,58,0)))
        u.mem_write(volumes+0xf0,bytes((66-owner,58,0)))
        u.mem_write(pool, bytes(0x4000))
        put(pool+0x8c,7)
        put(pool+0xd8,1)
        put(pool+0x2800,a,8)
        put(pool+0x281c,owner)
        put(pool+0x282c,1)
        put(pool+0x388,(owner<<8)|51)
        put(pool+0x98,1<<(owner*8))
        put(a+0x6a0,owner)
        put(a+4,8)
        put(a+0x758,1)
        for step in (1,2,3):
            gen = step<<(16*(1-owner))
            put(a+0x6ac,gen)
            put(volumes+0x150,int(step==2),1)
            for accepted in (get(pool+0x2828),gen,gen):
                u.mem_write(inp,struct.pack("<QQQIII",a,0,0,accepted,owner,0))
                require(not call(0x401d0000,inp,out) and get(out)==7 and not get(pool+0x2820)
                        and get(a+4)==8 and get(pool+0xd8), "secondary event disarmed active slot")
            require(reads==step*2 and get(pool+0x2828)==gen and get(pool+0x282c)==1,
                    "one accepted secondary rescan per event")
    print("PASS A/B secondary event generation + pending/accepted/heartbeat request counts, unknown caller and native not ready")
    print("PASS ten U201 hooks, ready probe/final, take-null/post/service, CLOSED/RETIRED, DMA and reset")
    # Disarmed Port must not re-enable stock writes after a VNVM failure.
    put(a+4,4)
    put(a+0x6b0,0,8)
    for name in ("write_block","write_schema","erase_block"):
        site, entry, _ = recipe["hooks"][name]
        put(a+0x748,0)
        require(call(site,0x57,until=entry+112)==0x57, "unlatched fallthrough "+name)
        put(a+0x748,1)
        require(call(site,0x57)==0, "post-disarm VNVM failure "+name)
    print("PASS disarmed VNVM failure latch suppresses block/schema/erase")


if __name__ == "__main__":
    run()
