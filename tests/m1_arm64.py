# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Run the final M1 branch sites in Unicorn against local C 1.20 EG."""
import argparse
import ctypes
import json
from pathlib import Path
import struct
import sys

from capstone import Cs, CS_ARCH_ARM64
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import (UC_ARM64_REG_X0 as X0, UC_ARM64_REG_PC as PC,
                                 UC_ARM64_REG_SP as SP, UC_ARM64_REG_LR as LR)
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"host"))
import build_m1_zplugin as pack
import fx10_diag


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def run(root, stock):
    recipe = json.loads((root/"qemu/recipe.json").read_bytes())
    image = pack.materialize(stock,(root/"qemu/loader.fragment").read_bytes(),recipe,recipe["profile"])
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    base = pack.EG_BASE_VA
    u.mem_map(base,(len(image)+4095)&~4095)
    u.mem_write(base,image)
    for a in (0xa04a1c000,0xa03366000,0xa03057000):
        u.mem_map(a,4096)
    req, buf, end = 0x20000000, 0x20001000, 0x20003000
    u.mem_map(req,0x20000)
    u.reg_write(SP,req+0x1fff0)

    def invoke(site,*args):
        for i,v in enumerate(args):
            u.reg_write(X0+i,v)
        u.reg_write(LR,end)
        u.emu_start(site,end,count=500000)
        require(u.reg_read(PC)==end,"did not return")
        return u.reg_read(X0)

    lookup = pack.PTP_TAIL_SITE_VA
    ops = set()
    for table,count in ((0x43f7d860,18),(0x43f7dd20,156),(0x43f80460,6)):
        for i in range(count):
            p = table+64*i
            code, = struct.unpack_from("<I",stock,p-base)
            require(code and image[p-base:p-base+64]==stock[p-base:p-base+64],"descriptor")
            require(invoke(lookup,code,1)==p,"stock opcode")
            ops.add(code)
    require(len(ops)==180 and invoke(lookup,0xffff,1)==0,"lookup set")
    desc = invoke(lookup,0x94f0,1)
    check, execute = struct.unpack("<QQ",u.mem_read(desc+40,16))
    data, replies = [], []

    def native(vm,addr,size,ctx):
        regs = [vm.reg_read(X0+i) for i in range(5)]
        if addr==0x4080452c:
            require(regs[:4]==[req,buf,4096,0xffffffff],"data ABI")
            data.append(bytes(vm.mem_read(buf,4096)))
        if addr==0x4080423c:
            require(regs[0]==req and regs[2:4]==[0,0],"response ABI")
            replies.append((regs[1],regs[4]))
        vm.reg_write(X0,ctx)
        vm.reg_write(PC,vm.reg_read(LR))

    for a,value in ((0x4080414c,buf),(0x40804188,4096),(0x4080452c,1),
                    (0x4080423c,0),(0x408d14c8,0),(0x408d1468,0x80001003)):
        u.hook_add(UC_HOOK_CODE,native,value,a,a)
    u.mem_write(buf,b"X"*4096)
    for param in (0,0x46583130):
        u.mem_write(req,struct.pack("<IHHII",16,1,0x94f0,37,param))
        require(invoke(check,desc,req)==int(bool(param)),"check")
    require(invoke(execute,desc,req)==1 and replies==[(0x201d,2),(0x2001,0)] and len(data)==1,"exec")
    snap=fx10_diag.parse_fx10_diag(data[0])
    require(snap["build_tag"]==recipe["build_tag"] and not snap["flags"] and
            snap["snapshot_consistent"],"unmounted FX10")
    # Supply a deterministic EL1 translation result. Keep the actual AT
    # instruction, substituting only PAR readback after each probe.
    probes = []
    def translated(vm,addr,size,reg):
        probes.append(addr)
        vm.reg_write(reg,0xa10000000)
        vm.reg_write(PC,addr+4)

    dis=Cs(CS_ARCH_ARM64,0)
    dis.skipdata=True
    fragment=(root/"qemu/loader.fragment").read_bytes()
    last_at=0
    code = list(dis.disasm(fragment,0x401f8000))
    tail_at = [n for n,i in enumerate(code) if i.mnemonic=="at" and i.address<0x401fd000]
    require(len(tail_at)==1,"FX10 translation probe")
    n = tail_at[0]
    window = code[n-3:n+7]
    require([i.mnemonic for i in window]==["mrs","msr","mrs","at","isb","mrs","msr","isb","msr","isb"]
            and window[0].op_str.endswith(", daif") and window[1].op_str in ("daifset, #0xf","daifset, #15")
            and window[2].op_str.endswith(", par_el1") and window[5].op_str.endswith(", par_el1")
            and window[6].op_str=="par_el1, "+window[2].op_str.split(",")[0]
            and window[8].op_str=="daif, "+window[0].op_str.split(",")[0],"DAIF/PAR protection")
    for ins in code:
        if ins.mnemonic=="at":
            last_at=ins.address
        if ins.mnemonic=="mrs" and "par_el1" in ins.op_str and ins.address-last_at<=12:
            reg=X0+int(ins.op_str.split(",")[0][1:])
            u.hook_add(UC_HOOK_CODE,translated,reg,ins.address,ins.address)
    ctrl,alias=0x401ff000,0x70000000
    # Model both virtual views of one DDR page, with the real dispatcher
    # executing through the displaced word; no worker executes in this test.
    page = ctypes.create_string_buffer(4096)
    u.mem_unmap(ctrl,4096)
    for va in (ctrl,alias):
        u.mem_map_ptr(va,4096,3,ctypes.addressof(page))
    u.mem_write(ctrl,struct.pack("<8I",4,42,1,10,0,8,0,3))
    u.mem_write(ctrl+40,struct.pack("<Q",alias))
    u.mem_write(ctrl+0x688,struct.pack("<I",256))
    u.mem_write(ctrl+0x600,struct.pack("<II",0x35554946,5))
    u.mem_write(ctrl+0x680,b"X"*8)
    pool=0xa1702b000
    u.mem_map(pool,4096)
    u.mem_write(0xa033664e0,struct.pack("<QQQ",pool,4096,pool))
    u.mem_write(pool+16,struct.pack("<Q",2048))
    require(invoke(execute,desc,req)==1 and len(data)==2,"mapped response")
    mapped=fx10_diag.parse_fx10_diag(data[-1])
    require(mapped["pool0_tail_free_bytes"]==2048 and mapped["seq_end"]==2 and
            mapped["control"]["alias_va"]=="0x0" and mapped["snapshot_consistent"] and
            mapped["slim_menu_active"],"mapped control")
    u.mem_write(ctrl+0x680,bytes(8))
    require(invoke(execute,desc,req)==1 and len(data)==3 and
            not fx10_diag.parse_fx10_diag(data[-1])["slim_menu_active"],"revoked callback")

    def dispatch(event,slot):
        u.mem_write(req+32,struct.pack("<IIQ",event,0,slot))
        u.reg_write(X0,req)
        u.reg_write(X0+1,0)
        u.reg_write(SP,req+0x1fff0)
        u.emu_start(pack.DISPATCH_SITE_VA,pack.DISPATCH_SITE_VA+4,count=10000)
        require(u.reg_read(PC)==pack.DISPATCH_SITE_VA+4,"stock dispatch continuation")

    services = []
    def task_service(vm,addr,size,result):
        services.append(addr)
        vm.reg_write(X0,result)
        vm.reg_write(PC,vm.reg_read(LR))
    alloc,create,resume = 0x40d3168c,0x4018507c,0x401855f8
    for addr,result in ((alloc,req+0x4000),(create,1),(resume,0)):
        u.hook_add(UC_HOOK_CODE,task_service,result,addr,addr)
    u.mem_write(ctrl,bytes(4096))
    probes.clear()
    dispatch(25,1)
    require(not probes and not services and not any(u.mem_read(ctrl,4096)),"slot 1 started boot")
    dispatch(25,0)
    require(probes and services==[alloc,create,resume] and u.mem_read(ctrl,4)==struct.pack("<I",1)
            and not any(u.mem_read(ctrl+0x6a0,4)),"slot 0 did not claim boot")
    u.mem_write(alias+0x680,b"Y"*8)
    if recipe["profile"] == "m2-dynamic":
        dispatch(24, 1)
        require(u.mem_read(ctrl+0x680,8)==b"Y"*8 and not u.mem_read(ctrl+4,1)[0]&4,
                "other card removal aborted boot")
    dispatch(27,1)
    require(u.mem_read(ctrl+0x680,8)==b"Y"*8 and not u.mem_read(ctrl+4,1)[0]&4
            and u.mem_read(ctrl,4)==struct.pack("<I",1),"other slot aborted boot")
    dispatch(27,0)
    require(not any(u.mem_read(ctrl+0x680,8)) and u.mem_read(ctrl+4,1)[0]&4
            and u.mem_read(ctrl,4)==struct.pack("<I",2),"boot slot did not abort")
    events = [8, 11, 26, 28]
    if recipe["profile"] == "m2-dynamic":
        events.append(24)
    for event in events:
        u.mem_write(alias+4,struct.pack("<I",42))
        u.mem_write(alias+0x680,b"Y"*8)
        dispatch(event,int(event in (8,11)))
        require(u.mem_read(alias+4,1)[0]&4 and not any(u.mem_read(alias+0x680,8)),"abort gate")
    if "text" in recipe["hooks"]:
        # Use the real C 1.20 ROM tables. Observe the continuation and
        # compare sentinel output to the stock non-empty ID 0 result.
        u.mem_map(0xa03058000,4096)
        u.mem_map(0xa02822000,4096)
        u.mem_write(0xa03058ef0,struct.pack("<Q",0x438777c0))
        u.mem_write(0xa03058f00,struct.pack("<Q",0x431f84f0))
        u.mem_write(0xa0282251c,struct.pack("<I",65535))
        stock_path = []
        site = pack.TEXT_SITE_VA
        u.hook_add(UC_HOOK_CODE,lambda vm,a,n,c: stock_path.append(vm.reg_read(X0+1)),
                   None,site+4,site+4)
        def text_result(index):
            u.mem_write(req,b"X"*12)
            invoke(site,0,index,req,req+8)
            return struct.unpack("<QI",u.mem_read(req,12))
        first = text_result(0)
        require(first[1]>0 and text_result(65535)==first,"stock sentinel fallback")
        limit = 3271 if recipe["profile"] in ("m2-base", "m2-dynamic") else 3019
        for index in range(3015,limit):
            ptr,n=text_result(index)
            require(not n and not any(u.mem_read(ptr,2)),"empty extended text")
        require(stock_path==[0,65535],"unexpected stock text path")
        print(f"PASS stock sentinel 65535 -> ID 0, extended 3015..{limit-1}")
    print("PASS",recipe["profile"],len(ops),"stock descriptors, DAIF/PAR, slot 1 first, slot 0 owner, power/slot aborts, revoked/mapped/unmapped FX10",len(data[0]),snap["build_tag"])


if __name__=="__main__":
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--p0",type=Path,required=True)
    ap.add_argument("build",nargs="+",type=Path)
    args=ap.parse_args()
    eg=pack.load_stock_eg(args.p0)
    for path in args.build:
        run(path,eg)
