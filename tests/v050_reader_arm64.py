# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Execute the packaged U31 m1_scan and optional diagnostic projection."""
import struct
from capstone import Cs, CS_ARCH_ARM64
from unicorn import UC_HOOK_CODE
from m1_arm64 import X0, PC, SP, LR, require
import fx10_diag
import v050


def check_reader(u,fragment,recipe,ctrl,stack,ret,req):
    pages=(0xa035b1000,0xa04a1c000,0xa03366000,0xa03057000)
    for page in pages:
        u.mem_map(page,4096)
    def invoke(addr,*args):
        for i,arg in enumerate(args):
            u.reg_write(X0+i,arg)
        u.reg_write(LR,ret)
        u.reg_write(SP,stack)
        u.emu_start(addr,ret,count=300000)
        require(u.reg_read(PC)==ret and u.reg_read(SP)==stack,f"loader ABI {addr:#x}")
        return u.reg_read(X0)
    hooks=[]
    def intercept(addr,fn):
        def leaf(vm,pc,size,unused):
            result=fn(*(vm.reg_read(X0+i) for i in range(4)))
            vm.reg_write(X0,result&0xffffffff)
            vm.reg_write(PC,vm.reg_read(LR))
        hooks.append(u.hook_add(UC_HOOK_CODE,leaf,None,addr,addr))

    dev=recipe["profile"] in (v050.DEV,v050.v051.DEV)
    raw=[]
    buf=req+4096
    if dev:
        desc=invoke(0x40803f68,0x94f0)
        execute,=struct.unpack("<Q",u.mem_read(desc+48,8))
        def translated(vm,pc,size,reg):
            vm.reg_write(reg,0xa10000000)
            vm.reg_write(PC,pc+4)
        dis=Cs(CS_ARCH_ARM64,0)
        dis.skipdata=True
        at=0
        for ins in dis.disasm(fragment,v050.ORIGIN):
            if ins.address>=0x401fd000: break
            if ins.mnemonic=="at": at=ins.address
            if ins.mnemonic=="mrs" and "par_el1" in ins.op_str and ins.address-at==8:
                reg=X0+int(ins.op_str.split(",")[0][1:])
                hooks.append(u.hook_add(UC_HOOK_CODE,translated,reg,ins.address,ins.address))
        require(len(hooks)>=2,"missing PAR probes")
        def transfer(r,p,n,timeout):
            require((r,p,n,timeout)==(req,buf,4096,0xffffffff),"FX10 transfer")
            raw.append(bytes(u.mem_read(buf,4096)))
            return 1
        intercept(0x4080414c,lambda *_:buf)
        intercept(0x40804188,lambda *_:4096)
        intercept(0x4080452c,transfer)
        intercept(0x4080423c,lambda *_:0)
    chosen=0
    opens=[]
    closes=[]
    def opened(ptr,flags,attr,_):
        p=bytes(u.mem_read(ptr,24)).split(b"\0")[0]
        require(not flags and not attr and p.startswith(b"B:\\") and
                p.split(b"\\")[-1] in (b"SAFE.FLG",b"SAFE.FLAG",b"BOOT.BIN"),"U31 mutating open")
        opens.append(p)
        return 17 if len(opens)==chosen else (0x80005000 if len(opens)==9 else 0x80000010)
    def closed(fd,*_):
        require(fd==17,"unexpected file handle")
        closes.append(fd)
        return close_rc
    def forbidden(*_):
        raise ValueError("U31 attempted SD mutation")
    for addr in (0x402e6c98,0x402e6f60,0x402e6f10):
        intercept(addr,forbidden)
    intercept(0x402e6a04,opened)
    intercept(0x402e6a64,closed)
    intercept(0x408d14c8,lambda *_:1)
    intercept(0x408d1468,lambda *_:0)
    u.mem_write(0xa035b14e0+104+5,b"\1")
    u.mem_write(0xa035b14e0+104+0x4c,struct.pack("<I",4))
    saved=bytes(u.mem_read(ctrl,4096))
    for chosen,close_rc in [*((i,0) for i in range(1,10)),(9,0x80005000),(0,0)]:
        opens.clear()
        closes.clear()
        u.mem_write(ctrl,bytes(4096))
        u.mem_write(ctrl+28,struct.pack("<I",3))
        u.mem_write(ctrl+40,struct.pack("<Q",ctrl))
        result=invoke(v050.ORIGIN+8,ctrl)
        expected=(chosen or 9,17 if chosen else 0x80005000,close_rc)
        require(result==int(chosen==9 and not close_rc) and len(opens)==(chosen or 9) and
                len(closes)==int(bool(chosen)) and
                struct.unpack("<3I",u.mem_read(ctrl+0x690,12))==expected,
                f"U31 read probe {chosen=} {close_rc=} {result=} {opens=}")
        if dev and (not chosen or close_rc or chosen==9):
            # Adjacent reserved bytes and pointer fields may never leak.
            u.mem_write(ctrl+0x69c,b"XXXX")
            for kind in (0x46583130,0x46583131):
                u.mem_write(req,struct.pack("<IHHII",16,1,0x94f0,37,kind))
                raw.clear()
                require(invoke(execute,desc,req)==1 and len(raw)==1,"FX10 reply")
                snap=fx10_diag.parse_fx10_diag(raw[0])
                require(snap["build_tag"]==recipe["build_tag"] and snap["snapshot_consistent"]
                        and "m2_full" not in snap,"early diagnostic envelope")
                if kind&1:
                    probe=snap["probe"]
                    require((probe["location"],probe["open_result"],probe["close_result"])==
                            (*expected[:2],close_rc if chosen else None),"FX11 scalar codes")
                else:
                    require("probe" not in snap and not any(raw[0][0x690:0x700]),"FX10 probe leak")
    for h in hooks:
        u.hook_del(h)
    for page in pages:
        u.mem_unmap(page,4096)
    u.mem_write(ctrl,saved)
    print("U31 pure RO 8 SAFE paths, BOOT.BIN, OPEN/CLOSE faults", "FX10/11 scalar-only" if dev else "Release")


def check_p0(stock):
    """Run the C120 wrappers and inner flag handling. Model the filesystem
    leaves explicitly; this is not evidence of real-card error frequency."""
    from m1_arm64 import Uc, UC_ARCH_ARM64, UC_MODE_ARM, pack
    u=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
    buf,sp,ret=0x11000000,0x1100e000,0x1100f000
    vol=0xa04c59740
    u.mem_map(buf,0x10000)
    u.mem_map(vol&~4095,4096)
    u.mem_write(vol+0xe0+0x72,b"\4")
    leaves=(0x408c2368,0x408c9bf4,0x408d3174,0x408c10bc,0x408cb994,0x408d2578)
    intercepted=(0x40d31238,0x40d311e4,0x408cc008,0x408cc0a0,0x408ca130,
                 0x408c7610,0x408d1d74,*leaves)
    for page in {a&~4095 for a in (*intercepted,0x402e6a04,0x408ca264,0x408cba80,0x408c2e08)}:
        u.mem_map(page,4096)
        pos=page-pack.EG_BASE_VA
        u.mem_write(page,bytes(stock[pos:pos+4096]))

    def invoke(pc,*args,end=ret):
        for i,arg in enumerate(args):
            u.reg_write(X0+i,arg)
        u.reg_write(SP,sp)
        u.reg_write(LR,ret)
        u.emu_start(pc,end,count=1024)
        require(u.reg_read(PC)==end and u.reg_read(SP)==sp,"C120 VFS return")
        return u.reg_read(X0)
    calls=[]
    def service(vm,addr,size,unused):
        calls.append(addr)
        regs=[vm.reg_read(X0+i) for i in range(6)]
        rc=0
        if addr==0x408cc008:
            for i,fmt,n in ((2,"Q",buf+0x4000),(3,"I",1),(4,"I",7),(5,"Q",buf)):
                vm.mem_write(regs[i],struct.pack("<"+fmt,n))
        elif addr==0x408cc0a0:
            require(regs[1:5]==[1,buf,0,0] and vm.reg_read(X0+25)==flags&0x208
                    and vm.mem_read(buf+2,1)[0]==bits,"pre-lookup mode")
            # The lower lookup sets bit 7 at 408cc0d8..e8.
            vm.mem_write(buf+2,bytes([bits|128]))
        elif addr==0x408ca130:
            require(regs[:2]==[1,7],"CLOSE handle")
            vm.mem_write(regs[2],struct.pack("<Q",buf))
        elif addr==fault:
            rc=0x80005000
        vm.reg_write(X0,rc)
        vm.reg_write(PC,vm.reg_read(LR))
    for addr in intercepted:
        u.hook_add(UC_HOOK_CODE,service,None,addr,addr)
    for flags,bits in ((0x101,0x12),(0x301,0x26),(0x302,0x27)):
        fault=0
        for size,attr,check in ((0,0,0),(13,0,0),(0,1,0),(0,8,0),(0,16,0),(0,0,1)):
            u.mem_write(buf,bytes(0x2200))
            u.mem_write(buf+0x48,struct.pack("<Q",size))
            u.mem_write(buf+0x209a,bytes([attr]))
            u.mem_write(buf+0x20c5,bytes([check]))
            calls.clear()
            fd=invoke(0x402e6a04,buf+0x4000,flags,0)
            reject=attr!=0 or (check and flags!=0x101)
            trunc=bool(size and flags!=0x101)
            require(fd==(0x80005000 if reject else 0x10007) and
                    (0x408c7610 in calls)==trunc and
                    struct.unpack("<Q",u.mem_read(buf+0x48,8))[0]==(0 if trunc else size),
                    f"OPEN flags={flags:x} {size=} {attr=} {check=} {fd=:x}")
        for fault in (0,*leaves):
            calls.clear()
            u.mem_write(buf,bytes([0,0,bits|128]))
            rc=invoke(0x402e6a64,0x10007)
            n=leaves.index(fault)+1 if fault else len(leaves)
            require(rc==(0x80005000 if fault else 0) and
                    tuple(a for a in calls if a in leaves)==leaves[:n],"CLOSE result")
        # Existing terminal lookup. Only bit 4 exits here with 80000002.
        u.mem_write(buf+2,bytes([bits|128]))
        u.reg_write(X0+22,buf)
        u.reg_write(X0+21,0)
        if flags==0x101:
            invoke(0x408c2e08,end=0x408c3138)
            require(u.reg_read(X0+21)==0x80000002,"exclusive existing file")
        else:
            invoke(0x408c2e08,end=0x408c2e14)
        print(f"P0 {flags:#x} pre-lookup={bits:#x} OPEN x6 CLOSE x7 existing lookup checked")
