# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Execute linked C120 routes in an isolated Unicorn process. No camera access."""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import struct
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
from unicorn import UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_X19 as X19
from m1_arm64 import Uc, UC_ARCH_ARM64, UC_MODE_ARM, X0, PC, SP, LR, require, pack
import v050

DDR, HOLDER, STACK, RET = 0x10000000, 0x10100000, 0x10180000, 0x101ff000
CTRL = 0x401ff000


def trial(root,stock,profile):
    base = root/profile
    recipe = json.loads((base/"qemu/recipe.json").read_bytes())
    meta = json.loads((base/"manifest.json").read_bytes())
    fragment = (base/"qemu/loader.fragment").read_bytes()
    image = pack.materialize(stock,fragment,recipe,profile)
    data = (base/"FENESTRA/PORTS/P_D6280B.BIN").read_bytes()
    require(hashlib.sha256(data).hexdigest()==meta["files"]["FENESTRA/PORTS/P_D6280B.BIN"]["sha256"],
            "Port mismatch")
    u = Uc(UC_ARCH_ARM64,UC_MODE_ARM)
    u.mem_map(pack.EG_BASE_VA,(len(image)+4095)&~4095)
    u.mem_write(pack.EG_BASE_VA,image)
    # Unicorn has no RTOS memory service. Stub that one leaf only. The
    # outer C120 call and return ABI run here, the service runs under QEMU.
    def service(machine,address,size,context):
        dst,src,n = [machine.reg_read(X0+i) for i in range(3)]
        require(dst==HOLDER+0x12c and n==36 and STACK-512<=src<=STACK+32,"copy service ABI")
        machine.mem_write(dst,bytes(machine.mem_read(src,n)))
        machine.reg_write(X0,1)
        machine.reg_write(PC,machine.reg_read(LR))
    u.hook_add(UC_HOOK_CODE,service,begin=0x40ce6590,end=0x40ce6590)
    u.mem_map(DDR,0x200000)
    from v050_reader_arm64 import check_reader
    check_reader(u,fragment,recipe,CTRL,STACK,RET,HOLDER)
    rx,rwf,rwm,size,num = struct.unpack_from("<5I",data,80)
    require(size==rx+rwf and rwf<=rwm and size+4*num==len(data),"PIE layout")
    body = bytearray(data[:size])
    for off, in struct.iter_unpack("<I",data[size:]):
        require(not off%8 and off+8<=size,"relocation")
        struct.pack_into("<Q",body,off,DDR+struct.unpack_from("<Q",body,off)[0])
    u.mem_write(DDR,bytes(body))
    sym = meta["port"]["slim"]
    block = DDR+sym["slim"]
    def put(ptr,val,fmt="<I"):
        u.mem_write(ptr,struct.pack(fmt,val))
    def invoke(site,*args,end=RET):
        for i,arg in enumerate(args):
            u.reg_write(X0+i,arg)
        u.reg_write(SP,STACK)
        u.reg_write(LR,RET)
        u.emu_start(site,end,count=40000)
        require(u.reg_read(PC)==end,f"did not return {site:x}")
        return u.reg_read(X0)
    if profile in (v050.DEV,*v050.PTP):
        d = invoke(0x40803f68,0x94f0)
        require(v050.ORIGIN<=d<0x401fd000 and u.mem_read(d,8)==struct.pack("<II",0x94f0,1),"lookup")
        check, = struct.unpack("<Q",u.mem_read(d+40,8))
        for kind in (0x46583130,0x46583131):
            u.mem_write(HOLDER,struct.pack("<4I",16,0x94f00001,1,kind))
            require(invoke(check,d,HOLDER)==1,"FX10/FX11 validator")
    else:
        p = 0x40800000-pack.EG_BASE_VA
        require(image[p:p+65536]==stock[p:p+65536],"release U128")
    dis = Cs(CS_ARCH_ARM64,CS_MODE_ARM)
    dis.detail = True
    for cell,value in (("alias",CTRL),("gate",CTRL+4)):
        require(size<=sym[cell]<rx+rwm-7,cell+" range")
        put(DDR+sym[cell],value,"<Q")
    put(block+4,1)
    # Model the system register result only. The real AT and the save
    # and restore of both privileged registers also execute in QEMU.
    probe = v050.ORIGIN+384
    off=probe-pack.EG_BASE_VA
    window = list(dis.disasm(image[off:off+36],probe))
    loads = list(dis.disasm(image[off+64:off+64+(88 if profile in v050.WAVE else 76)],probe+64))
    require([i.mnemonic for i in window]==["mrs","msr","mrs","at","isb","mrs","msr","isb","b"]
            and window[5].op_str=="x17, par_el1" and window[6].op_str=="par_el1, x10"
            and window[8].operands[0].imm==probe+64 and
            [i.mnemonic for i in loads if i.mnemonic in ("ldar","msr","isb","br")]==
            ["ldar"]*4+["msr","isb","br"] and loads[-3].op_str=="daif, x9","translation guard")
    pa = 0xa10000000
    def translate(machine,address,size,context):
        machine.reg_write(X0+17,pa)
        machine.reg_write(PC,address+4)
    u.hook_add(UC_HOOK_CODE,translate,begin=probe+20,end=probe+20)
    if profile in v050.WAVE:
        from v051_arm64 import exercise
        # Resolve the same compact Core ABI as the SD loader. In particular,
        # the UX projection and restore paths use the real fx_memcpy.
        core=(base/"FENESTRA/BOOT.BIN").read_bytes()
        n,ids,slots=struct.unpack_from("<3I",data,100)
        csize=struct.unpack_from("<I",core,40)[0]
        require(n==meta["core_exports"] and csize<len(core) and slots+8*n<=rx+rwm,"Core ABI")
        u.mem_write(DDR+0x80000,core[:csize])
        cheader=struct.unpack_from("<I",core,4)[0]
        require(cheader==48,"BOOT header")
        for j in range(n):
            ident=data[ids+j*8:ids+j*8+8]
            pos=core.index(ident)
            target=cheader+struct.unpack_from("<Q",core,pos+8)[0]
            require(core.count(ident)==1 and 48<=target<csize,"Core export")
            put(DDR+slots+j*8,DDR+0x80000+target,"<Q")
        if profile in v050.v052.UNITS:
            import v052_arm64
            v052_arm64.exercise(u,stock,image,recipe,meta['port'],DDR)
        exercise(u,stock,sym,DDR,STACK,CTRL,RET)
    # These are the bytes from the package. Only slot data may change.
    for name,(site,entry,word) in v050.ROUTES.items():
        branch=pack.encode_arm64_b(site,v050.ORIGIN+entry)
        if name=="tkhd": branch |= 1<<31
        require(u.mem_read(site,4)==struct.pack("<I",branch),"uninstalled veneer")
        if word:
            require(u.mem_read(v050.ORIGIN+word,4)==stock[site-pack.EG_BASE_VA:site-pack.EG_BASE_VA+4],
                    "wrong stock continuation")
            invoke(site,16,3014,end=site+4)
    def empty_text(site):
        for ident in (3015,3270,3271,0xffff,0xffffffff):
            put(HOLDER,0,"<Q")
            put(HOLDER+8,9999)
            invoke(site,16,ident,HOLDER,HOLDER+8)
            ptr,n=struct.unpack("<QI",u.mem_read(HOLDER,12))
            require(ptr and n==0 and u.mem_read(ptr,2)==bytes(2),"extension text not empty")
        invoke(site,16,3015,0,0)
    def forbid(machine,address,size,context):
        require(machine.reg_read(X0+1)&0xffffffff<3015,"stock offsets overrun")
    u.hook_add(UC_HOOK_CODE,forbid,begin=0x40339568,end=0x40339568)
    empty_text(0x40339564)
    put(CTRL+0x6b8,DDR+sym["v050_language"],"<Q")
    for abi in (0,1,2,4):
        put(CTRL+28,abi)
        require(invoke(0x40d74230,16,end=0x40d74234)==16,"control ABI")
    put(CTRL+28,3)
    for pa in (1,0x401ff000,0x9fffff000,0xa40000000):
        require(invoke(0x40d74230,16,end=0x40d74234)==16,"unmapped, NOR or wrong DDR")
    for pa in (0xa00000000,0xa3ffff000,0xa10000000):
        require(invoke(0x40d74230,16)==1,"getter 16")
    for gate,stop in ((0,1),(0,2),(4,0)):
        put(CTRL+4,gate)
        put(CTRL+0x6a8,stop)
        put(CTRL+0x680,DDR+sym["text"],"<Q")
        require(invoke(DDR+sym["z5_aborted"])==1 and not invoke(DDR+sym["v050_running"]),"shutdown guard")
        empty_text(0x40339564)
        empty_text(DDR+sym["text"])
    put(CTRL+4,0)
    put(CTRL+0x6a8,0)
    put(CTRL+0x680,0,"<Q")
    require(invoke(DDR+sym["z5_aborted"])==0,"live getter")
    for key in (0,15,17,255):
        require(invoke(0x40d74230,key,end=0x40d74234)==key and u.reg_read(SP)==STACK-32,
                "non-target getter")
    put(CTRL+0x6b8,0,"<Q")
    require(invoke(0x40d74230,16,end=0x40d74234)==16,"getter off")
    # Use the unmodified stock entry, checking every slot on both transitions.
    icon = HOLDER+0x2000
    put(HOLDER+0x120,icon,"<Q")
    for value in (0,1,0,1):
        invoke(0x4051d61c,HOLDER,value)
        first = 0x1259 if value else 0x125b
        require(struct.unpack("<I",u.mem_read(icon+8,4))==(first,) and
                struct.unpack("<5I",u.mem_read(icon+0xd0,20))==(first,first+1,first+1,first,0),
                "slider")
    for parity in (() if profile in v050.WAVE else (1,0)):
        require(invoke(DDR+sym["v050_help"],HOLDER)==1 and
                invoke(DDR+sym["v050_help_visible"])==parity,"help toggle")
    put(CTRL+v050.SLOTS["tkhd"],DDR+sym["v050_copy"],"<Q")
    def matrix(a,b,c,d,x,y):
        return struct.pack(">9i",a<<16,b<<16,0,c<<16,d<<16,0,x<<16,y<<16,1<<30)
    original = matrix(1,0,0,1,0,0)
    cases = {0:original,90:matrix(0,1,-1,0,1080,0),180:matrix(-1,0,0,-1,1920,1080),
             270:matrix(0,-1,1,0,0,1920)}
    for tag,angle,gate,width,src,expected in [
        *((b"tkhd",angle,0,1920,original,result) for angle,result in cases.items()),
        (b"mvhd",90,0,1920,original,original),(b"tkhd",90,4,1920,original,original),
        (b"tkhd",90,0,0,original,original),(b"tkhd",45,0,1920,original,original),
        (b"tkhd",90,0,1920,cases[180],cases[180])]:
        put(block+16,angle)
        put(CTRL+4,gate)
        u.reg_write(X19,HOLDER)
        u.mem_write(HOLDER+0xfc,struct.pack(">I",92)+tag)
        u.mem_write(HOLDER+0x518,struct.pack("<II",width,1080))
        u.mem_write(HOLDER+0x128,b"\xaa"*44)
        u.mem_write(STACK+32,src)
        require(invoke(0x40cf22f8,end=0x40cf2308)==HOLDER+0x12c,"native copy return")
        require(u.mem_read(HOLDER+0x128,44)==b"\xaa"*4+expected+b"\xaa"*4 and
                u.mem_read(STACK+32,36)==src,"isolated tkhd")
    require(struct.unpack("<I",u.mem_read(block+48,4))==(4,),"unexpected route entry")
    # The guest loader maintains a writable alias of the same control
    # page. Exercise its real SysC hook and the displaced prologue.
    shared=ctypes.create_string_buffer(4096)
    alias=0x70000000
    u.mem_unmap(CTRL,4096)
    for va in (CTRL,alias):
        u.mem_map_ptr(va,4096,3,ctypes.addressof(shared))
    dis.skipdata=True
    probe=None
    def result(machine,pc,size,regs):
        dst,src=regs
        addr=machine.reg_read(src)
        machine.reg_write(dst,0xa1702b000 if addr in (CTRL,alias) else addr&~4095)
        machine.reg_write(PC,pc+4)
    for i in dis.disasm(fragment[0x5000:0x7000],0x401fd000):
        if i.mnemonic=="at":
            probe=i.address,X0+int(i.op_str.split(", x")[1])
        if probe and i.mnemonic=="mrs" and "par_el1" in i.op_str and i.address-probe[0]<=12:
            reg=X0+int(i.op_str.split(",")[0][1:])
            u.hook_add(UC_HOOK_CODE,result,(reg,probe[1]),i.address,i.address)
            probe=None
    # Scan the whole linked RX, then prove the publication routine's
    # exact control flow, including the register implementing the budget.
    ops=list(dis.disasm(data[144:rx],144))
    pairs=0
    reservations={}
    index={i.address:i for i in ops}
    wanted={"v050_arm":("cbnz",), "z5_compare32":("cmp","b.ne"),
            "z5_compare64":("cmp","b.ne"), "z5_loan":(), "z5_update32":("and","orr","add")}
    require(sum(op.mnemonic.startswith(("ldaxr","ldxr")) for op in ops)==len(wanted) and
            sum(op.mnemonic.startswith("stlxr") for op in ops)==len(wanted),
            "unexpected byte, relaxed or unpaired reservation")
    for op in ops:
        if op.mnemonic!="ldaxr":
            continue
        # LLVM may place the success block *before* its reservation.
        # Follow both sides of each conditional until CLREX or STLXR.
        work=[op.address+4]
        seen=set()
        stores=0
        while work:
            pc=work.pop()
            if pc in seen:
                continue
            seen.add(pc)
            require(len(seen)<=32,"unbounded exclusive region")
            inst=index[pc]
            if inst.mnemonic=="stlxr":
                stores+=1
                continue
            if inst.mnemonic=="clrex":
                continue
            require(not inst.mnemonic.startswith(("ld","st","bl","ret")),"memory access inside reservation")
            if inst.mnemonic.startswith(("b.","cb","tb")) or inst.mnemonic=="b":
                work.append(inst.operands[-1].imm)
            if inst.mnemonic!="b":
                work.append(pc+4)
        require(stores==1,"orphan exclusive load")
        owner=max((k for k in wanted if sym[k]<op.address),key=sym.get)
        require(owner not in reservations and op.address-sym[owner]<=96,"unaccounted reservation")
        middle=wanted[owner]
        sequence=["mov","ldaxr",*middle,"stlxr","cbz","subs","b.ne","clrex"]
        fragment_ops=[index[op.address-4+4*i] for i in range(len(sequence))]
        require([t.mnemonic for t in fragment_ops]==sequence,owner+" reservation")
        init=fragment_ops[0]
        store,success,sub,retry,clear=fragment_ops[-5:]
        budget=init.operands[0].reg
        require(init.operands[1].imm==8 and budget==sub.operands[0].reg==sub.operands[1].reg
                and sub.operands[2].imm==1 and retry.operands[0].imm==op.address
                and store.operands[0].reg==success.operands[0].reg
                and store.operands[2].mem.base==op.operands[1].mem.base
                and success.operands[1].imm==clear.address+(8 if middle in (("cmp","b.ne"),("cbnz",)) else 4),
                owner+" counter, address or termination")
        if middle in (("cmp","b.ne"),("cbnz",)):
            require(fragment_ops[-6].operands[-1].imm==clear.address,owner+" abandoned reservation")
        reservations[owner]=store
        pairs+=1
    require(set(reservations)==set(wanted),"missing bounded primitive")
    start=sym["v050_arm"]
    seq="mov ldaxr cbnz stlxr cbz subs b.ne clrex mov".split()
    ops=list(dis.disasm(data[start:start+128],start))
    windows=[ops[k:k+len(seq)] for k in range(len(ops)-len(seq))
             if [op.mnemonic for op in ops[k:k+len(seq)]]==seq]
    require(len(windows)==1 and pairs>0,"one shared bounded publication loop")
    loop=windows[0]
    reg=loop[0].operands[0].reg
    require(loop[0].operands[1].imm==8 and loop[5].operands[0].reg==reg==loop[5].operands[1].reg
            and loop[5].operands[2].imm==1 and loop[6].operands[0].imm==loop[1].address
            and loop[2].operands[1].imm==loop[7].address and loop[4].operands[1].imm==loop[-1].address+4,
            "unbounded or wrong exclusive retry")
    require([op.mnemonic for op in ops if op.address<loop[0].address].count("ldar")==2 and
            [op.mnemonic for op in ops if op.address>loop[-1].address][:12].count("ldar")==2,
            "missing pre/post acquire")
    print("RX pairs",pairs,"intermediate LDAR=0; arm offset",hex(start),"limits=8 each",
          {k:hex(v.address) for k,v in reservations.items()})
    def arm_text(ok):
        result=invoke(DDR+start,alias+0x680,DDR+sym["text"])
        require(result==ok and u.mem_read(CTRL+0x680,8)==struct.pack("<Q",DDR+sym["text"] if ok else 0),
                "exclusive publication after abort")
    arm_text(True)
    require(not invoke(DDR+start,alias+0x680,HOLDER) and
            u.mem_read(CTRL+0x680,8)==struct.pack("<Q",DDR+sym["text"]),"replaced another owner")
    put(CTRL+0x680,0,"<Q")
    def race(machine,addr,size,ctx):
        put(CTRL+ctx[0],ctx[1])
    for off,val in ((4,4),(0x6a8,1)):
        pc=DDR+loop[4].address
        h=u.hook_add(UC_HOOK_CODE,race,(off,val),pc,pc)
        arm_text(False)
        u.hook_del(h)
        put(CTRL+off,0)
    attempts=[]
    def fail(machine,addr,size,ctx):
        attempts.append(addr)
        machine.reg_write(X0+int(ctx.op_str.split(",")[0][1:]),1)
        machine.reg_write(PC,addr+4)
    pc=DDR+loop[3].address
    h=u.hook_add(UC_HOOK_CODE,fail,loop[3],pc,pc)
    arm_text(False)
    u.hook_del(h)
    require(len(attempts)==8,"exclusive store failure did not terminate on attempt eight")
    addr,expected=HOLDER+0x700,HOLDER+0x708
    for name in ("z5_compare32","z5_compare64","z5_loan","z5_update32"):
        compare=name.startswith("z5_compare")
        word=name in ("z5_compare32","z5_update32")
        old=123 if word else 0xa03012340
        new=149 if word else 0xa03012350
        args=(addr,expected,new) if compare else ((addr,new) if not word else (addr,0,100,49))
        start_pc=DDR+sym[name]
        put(addr,old,"<Q")
        put(expected,old,"<Q")
        require(invoke(start_pc,*args)==(1 if compare else old) and
                u.mem_read(addr,8)==struct.pack("<Q",new),name+" success")
        if compare:
            require(invoke(start_pc,*args)==0 and u.mem_read(expected,8)==struct.pack("<Q",new),
                    name+" mismatch")
        put(addr,old,"<Q")
        put(expected,old,"<Q")
        attempts.clear()
        store=reservations[name]
        pc=DDR+store.address
        h=u.hook_add(UC_HOOK_CODE,fail,store,pc,pc)
        result=invoke(start_pc,*args)
        u.hook_del(h)
        require(len(attempts)==8 and result==(0xffffffffffffffff if name=="z5_update32" else 0)
                and u.mem_read(addr,8)==struct.pack("<Q",old)
                and u.mem_read(CTRL+0x778,4)==struct.pack("<I",int(not compare))
                and u.mem_read(CTRL+0x6a8,4)==struct.pack("<I",0 if compare else 2),
                name+" budget, prior object or terminal gate")
        put(CTRL+0x778,0)
        put(CTRL+0x6a8,0)
    print("Forced STLXR failure x8 on all five sequences; no ninth attempt, protected data intact")
    arm_text(True)
    put(CTRL+0x680,0,"<Q")
    put(CTRL+0x6a8,2)
    arm_text(False)
    def dispatch(event,slot):
        u.mem_write(HOLDER+32,struct.pack("<III",event,0,slot))
        invoke(pack.DISPATCH_SITE_VA,HOLDER,0,end=pack.DISPATCH_SITE_VA+4)
    for event in (8,11,24,26,27,28):
        u.mem_write(CTRL,bytes(4096))
        u.mem_write(CTRL,struct.pack("<8I",4,42,1,10,0,8,0,3))
        put(CTRL+40,alias,"<Q")
        for offset in v050.SLOTS.values():
            put(CTRL+offset,0xa17159000,"<Q")
        put(CTRL+0x6c0,0xa17151000,"<Q")
        put(CTRL+0x768,0xa1715b000,"<Q")
        put(CTRL+0x770,0xa1715c000,"<Q")
        dispatch(27,1)
        require(u.mem_read(CTRL+0x768,16)==struct.pack("<2Q",0xa1715b000,0xa1715c000),
                "unrelated card retired Wave 1")
        require(all(u.mem_read(CTRL+off,8)==struct.pack("<Q",0xa17159000)
                    for off in v050.SLOTS.values()),"unrelated card")
        dispatch(event,0)
        require(u.mem_read(CTRL+0x6c0,8)==struct.pack("<Q",0xa17151000),"Pool B tombstone cleared")
        require(u.mem_read(CTRL+0x768,16)==struct.pack("<2Q",0,0xa1715c000),
                "ordinary Wave 1 route stayed up or cleanup route dropped")
        require(invoke(DDR+sym["z5_aborted"]) and not invoke(DDR+sym["v050_running"]),
                "pending shutdown still admitted")
        arm_text(False)
        if event in (8,11):
            require(u.mem_read(CTRL+0x6a8,4)==struct.pack("<I",1),"shutdown request")
            dispatch(9 if event==8 else 12,0)
            require(u.mem_read(CTRL+0x6a8,4)==struct.pack("<I",1),"retirement cancelled")
            require(invoke(DDR+sym["z5_aborted"]) and not invoke(DDR+sym["v050_running"]),
                    "cancel re-opened publication")
            arm_text(False)
        else:
            require(u.mem_read(CTRL+4,1)[0]&4,"no abort")
        empty_text(0x40339564)
        empty_text(DDR+sym["text"])
        require(all(u.mem_read(CTRL+off,8)==bytes(8) for off in v050.SLOTS.values()),
                "slot resurrection")
    print("PASS",profile,"ABI/PA/DAIF, exclusive menu publication x10, U128, bounded text + held callback, language, slider x4, profile-specific help, tkhd x9, retire x6")


if __name__=="__main__":
    cli = argparse.ArgumentParser()
    cli.add_argument("--build-dir",type=Path,required=True)
    cli.add_argument("--profile",choices=tuple(v050.UNITS),action="append")
    args = cli.parse_args()
    stock = pack.load_stock_eg(Path(os.environ["Z5II_P0"]))
    v050.check_pages(stock)
    from v050_reader_arm64 import check_p0
    check_p0(stock)
    changed=bytearray(stock)
    changed[0x402e6f10-pack.EG_BASE_VA]^=1
    try:
        v050.check_pages(changed)
    except ValueError as exc:
        require("0x402e6000" in str(exc),"wrong preimage guard")
    else:
        raise ValueError("mutable rename preimage")
    for profile in args.profile or v050.UNITS:
        trial(args.build_dir,stock,profile)
