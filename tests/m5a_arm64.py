# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Packaged M5-A offline differential; no guest hardware is assumed."""
import itertools
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from m1_arm64 import (Uc,UC_ARCH_ARM64,UC_MODE_ARM,UC_HOOK_CODE,X0,PC,SP,LR,require)
from unicorn import arm64_const as a
from unicorn import UC_HOOK_MEM_WRITE
from test_m5a import unpack, OUT, fw

REGS = [getattr(a,f"UC_ARM64_REG_X{i}") for i in range(31)]+[SP,a.UC_ARM64_REG_NZCV]
R, CTL, BH0, STACK, END = 0xa1702b000,0x401ff000,0xa04e1e000,0x2001f000,0x20000000
GATE, BH = R+0x2850,R+0x2880
ON = (1<<62)+65536
CTX, OBJ, ROW, DATA, AF = 0x20020000,0x20024000,0x20029000,0x20030000,0xa04aac4a8
BASE = 0x40160000


def setup():
    stock = Path(os.environ["Z5II_P0"]).read_bytes()[0x160000:0x4d96975]
    image = unpack((OUT/"m5a.zplugin").read_bytes(),stock)
    with tempfile.TemporaryDirectory() as tmp:
        blob,hooks = fw.link(Path(tmp),f"m5-{fw.identity():08x}")
        require(blob==(OUT/"qemu/loader.fragment").read_bytes()[0x7000:],"relink")
        symbols = {k:int(b,16) for b,_,k in (line.split() for line in subprocess.check_output(
            ["llvm-nm","--defined-only",Path(tmp)/"resident.elf"],text=True).splitlines())}
    u = Uc(UC_ARCH_ARM64,UC_MODE_ARM)
    u.mem_map(BASE,(len(image)+4095)&~4095)
    u.mem_write(BASE,image)
    for va,n in [(0xa00000000,0x5000000),(R,0x200000),(END,0x50000),(0x15d80000,4096)]:
        u.mem_map(va,n)
    def put(p,x,n=4):
        u.mem_write(p,x.to_bytes(n,"little"))
    def get(p,n=4):
        return int.from_bytes(u.mem_read(p,n),"little")
    def run(pc,end,count=40000):
        try:
            u.emu_start(pc,end,count=count,timeout=0 if count else 30000000)
        except Exception:
            print("guest fault",hex(pc),hex(u.reg_read(PC)),hex(u.reg_read(SP)),*(hex(u.reg_read(x)) for x in REGS))
            raise
        require(u.reg_read(PC)==end,(hex(pc),hex(u.reg_read(PC)),hex(end)))
    def intercept(pc,fn):
        u.hook_add(UC_HOOK_CODE,lambda *unused:fn(),None,pc,pc)
    at = 0x401d0000+blob.index(struct.pack("<I",0xd5087809))
    def translate():
        u.reg_write(X0+12,R)
        u.reg_write(PC,at+12)
    intercept(at,translate)
    put(CTL+0x750,R,8)
    put(CTL+0x758,1)
    put(CTL+0x7c4,1)
    put(R+0x80,0x44534b46)
    put(R+0x84,1)
    put(R+0xc8,R,8)
    put(R+0x304,0x44534b46)
    put(R+0x2800,CTL,8)
    u.mem_write(R+0x2840,struct.pack("<4I",0x41355352,1,15064,fw.identity()))
    return u,stock,image,symbols,put,get,run,intercept


def movement(env):
    u,stock,image,sym,put,get,run,hook = env
    def call(addr,*args):
        u.reg_write(SP,STACK)
        u.reg_write(LR,END)
        for i,x in enumerate(args):
            u.reg_write(X0+i,x)
        run(addr,END,0)
        require(u.reg_read(SP)==STACK,"stack")
        return u.reg_read(X0)
    hits = []
    hook(0x40c9a694,lambda:hits.append(1))
    def clean():
        u.reg_write(PC,u.reg_read(LR))
    hook(0x40d30c4c,clean)
    pos = 0x425f0000-BASE
    u.mem_write(0xa013cc000,stock[pos:pos+0x180000])
    u.mem_write(0xa00200000,b"\x5a"*524288)
    stage = R+0x10000
    u.mem_write(stage,Path(os.environ["M5A_PACKAGE"]).read_bytes()[64:])
    u.mem_write(stage+1540608+4,Path(os.environ["M5A_RANK"]).read_bytes())
    put(R+0x380,stage,8)
    for mode in (1,0):
        put(0xa02daefd8,3)
        put(0xa02daefdc,3)
        require(call(0x40c0c194)==0 and get(0x15d80084)&1,"stop")
        require(get(0xa02daefd8)==get(0xa02daefdc)==3,"ring")
        require(call(sym["m5_copy"],R,mode)==1,"resident verified copy")
        digests = [fw.sha(bytes(u.mem_read(p,n))) for p,n in
                   [(0xa013cc0b0,1540550),(0xa00200000,524288),(0xa0023e3ac,48068)]]
        require(digests==([fw.BODY,fw.BA2,fw.RANK] if mode else
                [fw.ROM,fw.STOCK,"3f5bb2f98df106cbaa2e0a3b7e4e4a282f675774138f88bf5496c12de2919a32"]),digests)
        require(call(0x40c0c218,0xa00200000,0x80000,0xa002e0000,0x1220000)==0 and not hits,"event 40")
        require([get(0x15d80084+4*i) for i in range(7)]==
                [0,9,0xe0200000,0x80000,9,0xc02e0000,0x1220000],"registers")
        print("PASS real C194/C218, A694=0, resident copy mode",mode,digests,flush=True)


def af(env,roi_base=fw.ROI):
    u,stock,image,sym,put,get,run,hook = env
    tables,constants = fw.reference()
    for pc,table in zip(fw.OLD,tables):
        u.mem_write(pc,struct.pack(f"<{len(table)}I",*table))
    gold = {p:w for p,_,w in constants["STAGE2C_BH02C_HOOKS"]}
    gold.update({p:w for p,_,w in constants["STAGE2A_PATCH1_WORDS"]})
    for key in ("STAGE2A_PATCH2_HOOK","STAGE2B2_ROI_HOOK"):
        p,_,w = constants[key]
        gold[p] = w
    def install(which):
        for p in set(fw.AF)|gold.keys():
            if p<0x40f00000:
                continue
            if which=="gold":
                put(p,gold[p])
            else:
                source = stock if which=="stock" else image
                u.mem_write(p,source[p-BASE:p-BASE+4])
            u.ctl_remove_cache(p,p+4)
        u.ctl_remove_cache(0x40fc453c,0x40fc45dc)
    # Native calls return through the actual LR. The same deterministic
    # return fixture is applied to the reference and relocated paths.
    for pc in (0x40fd5d58,0x40fd4bc4,0x4108da30,0x41017960,0x4124e400,0x4101776c,
               0x410d622c,0x410d5c78,0x40c7cbdc,0x40c7cbf8):
        hook(pc,lambda:u.reg_write(PC,u.reg_read(LR)))
    def reset(j=0):
        for k,reg in enumerate(REGS[:31]):
            u.reg_write(reg,0x500+k)
        u.reg_write(LR,END)
        u.reg_write(SP,STACK)
        u.reg_write(a.UC_ARM64_REG_NZCV,j<<28)
    def regs():
        return tuple(u.reg_read(x) for x in REGS)
    def gate():
        return get(GATE,8)
    def single(i,z):
        reset(z)
        u.reg_write(X0+24,CTX if i!=7 else int(z&1))
        u.reg_write(X0+25,OBJ)
        u.reg_write(X0+26,AF)
        u.reg_write(X0+9,DATA)
        u.reg_write(X0+4,12)
        u.mem_write(CTX,bytes(0x5000))
        put(DATA+48,8)
        ends = (fw.AF[0]+4,0x40fd5d58,0x4108da30,fw.AF[3]+4,fw.AF[4]+4,fw.AF[5]+4,
                0x410d34a4 if z&4 else 0x410d37ac,0x410d522c if z&1 else 0x410d5280,fw.AF[8]+4)
        run(fw.AF[i],ends[i])
        return regs(),get(CTX+0x58),get(OBJ+0x13c)
    install("stock")
    orig = {(i,z):single(i,z) for i in range(9) for z in range(16)}
    install("candidate")
    for value in (0,65536,1<<63,(1<<63)|ON):
        put(GATE,value,8)
        for key,expected in orig.items():
            require(single(*key)==expected and gate()==value,("stock path",key))
    print("PASS 9 x 16 x 4 stock AF incl both conditional branches")
    put(GATE,ON,8)
    for mode,k,z in itertools.product(range(4),range(13),range(16)):
        reset(z)
        u.reg_write(a.UC_ARM64_REG_X29,mode)
        u.reg_write(X0+4,k)
        u.reg_write(X0+9,DATA)
        put(DATA+4*k,8)
        run(fw.AF[0],fw.AF[0]+4)
        require(u.reg_read(X0+9)==(2 if mode==2 and k==12 else 8)
                and gate()==ON and u.reg_read(a.UC_ARM64_REG_NZCV)==z<<28,"2A1")
    print("PASS 2A1 832 vectors")
    def csel(mode,k):
        reset()
        u.reg_write(REGS[8],(3,5,6,1)[mode])
        u.reg_write(REGS[4],k)
        put(STACK+0xb0,OBJ,8)
        run(0x40fc453c,0x40fc45dc)
        require(u.reg_read(REGS[29])==mode,"W29 mapping")
        return u.reg_read(REGS[7])
    for ref,state in (("gold",ON),("stock",0),("stock",1<<63)):
        put(GATE,state,8)
        install(ref)
        values = {(mode,k):csel(mode,k) for mode in range(4) for k in range(13)}
        require(values[2,12]==(2 if state==ON else 8),"eye minimum")
        install("candidate")
        for key,val in values.items():
            require(csel(*key)==val,("full CSEL",key,ref))
    put(GATE,ON,8)
    print("PASS 2A1 real table and CSEL, 156 stock/closed/gold vectors 8/8/2 px")
    # The two branches into the middle of the native ROI helper return
    # through its LDP epilogue. The generation must survive that excursion.
    roi = 0xa04a1bdd0
    def resume():
        sp = u.reg_read(SP)
        for k,idx in enumerate((24,None,23,22,21,20,19,30)):
            if idx is not None:
                u.reg_write(REGS[idx],get(sp+8*k,8))
        u.reg_write(SP,sp+64)
        u.reg_write(PC,u.reg_read(LR))
    for addr in (0x41090434,0x410904d8):
        hook(addr,resume)
    def wide(dim,focus,valid):
        reset(9)
        u.mem_write(CTX,bytes(0x18000))
        u.mem_write(roi,bytes(0x100))
        for delta,x in [(0,4),(8,6),(0x1c,2),(0x20,focus),(0x2d,1),(0x30,17),(0x34,340),
                        (0x3a,384),(0x3c,256),(0x40,1)]:
            put(CTX+delta,x,2 if delta in (0x3a,0x3c,0x2d) else 4)
        put(OBJ+0x2cbc,6)
        put(OBJ+0x144,6)
        put(roi+0x10,valid)
        put(roi+0x60,dim[0])
        put(roi+0x68,dim[1])
        for k,value in ((0,CTX),(1,DATA),(19,CTX),(20,OBJ),(21,roi)):
            u.reg_write(REGS[k],value)
        run(fw.AF[2],0x4100fcd8 if valid and dim[0]!=0 else fw.AF[2]+4)
        require(gate()==ON,("ROI reference leak",dim,focus,valid,hex(gate())))
        values = list(regs())
        if valid and dim[0]:
            # LR after the last native BL, before the caller restores LR.
            require(values[30]==base+0x238,"ROI final BL return")
            values[30] -= base
        return tuple(values),get(DATA+24,8),bytes(u.mem_read(roi,256))
    dims = list(itertools.product(((1508,1008),(992,664),(648,440),(0,0)),(10,192),(0,1)))
    install("gold")
    base = fw.OLD[1]
    roi_out = [wide(*d) for d in dims]
    base = roi_base
    install("candidate")
    for key,val in zip(dims,roi_out):
        test = wide(*key)
        require(test==val,("ROI",key))
    print("PASS ROI alternate helper returns",len(dims))
    def sequence(index,p):
        n,mode,miss,action = index
        u.mem_write(p,bytes(4096))
        u.mem_write(CTX,bytes(0x28000))
        u.mem_write(AF,bytes(0x300))
        put(AF,CTX,8)
        put(CTX+0xa58,OBJ,8)
        put(OBJ+0x2cbc,6)
        put(OBJ+0x60,mode)
        put(CTX,ROW+0x1000,8)
        put(CTX+8,DATA,8)
        put(CTX+0xd8,6 if mode!=1 else 0)
        put(CTX+0x11c,mode)
        def invoke(i,values,exitpc=None,sp=STACK):
            reset()
            u.reg_write(SP,sp)
            for k,v in values.items():
                u.reg_write(REGS[k],v)
            run(fw.AF[i],exitpc or fw.AF[i]+4)
            return regs()
        events = [invoke(3,{24:AF,11:OBJ,14:6})]
        for frame in range(5):
            count = 1 if frame and frame<=miss and n==2 else n
            put(ROW+0x7d0,count)
            for j in range(min(count,100)):
                u.mem_write(ROW+20*j,struct.pack("<5I",j//2,(j+int(frame>0))%26,0,12,1))
            events.append(invoke(1,{24:CTX,22:ROW,20:0x8000,21:0,0:CTX}))
            events.append(invoke(4,{0:DATA}))
            events.append(invoke(5,{},sp=STACK-0x180))
            if frame==2:
                events.append(invoke(8,{25:AF,8:action}))
                if action==4:
                    events.append(invoke(3,{24:AF,11:OBJ,14:0}))
                    events.append(invoke(3,{24:AF,11:OBJ,14:6}))
        events.append(invoke(6,{3:0},END if gate()==ON else 0x410d37ac))
        events.append(invoke(7,{24:0,26:CTX},0x410d5280))
        events.append(invoke(2,{0:CTX,20:OBJ,1:DATA}))
        require(gate() in (ON,0),"leaked AF reference")
        return fw.sha(bytes(u.mem_read(p,4096))+bytes(u.mem_read(ROW,0x7d4))+
                      bytes(u.mem_read(AF,0x200))+repr(events).encode())
    cases = list(itertools.product((0,1,2,100,101),(6,3,4,12,1),range(5),range(5)))
    for status in ("gold","stock"):
        put(GATE,ON if status=="gold" else 0,8)
        install(status)
        expected = [sequence(case,BH0) for case in cases]
        install("candidate")
        for key,val in zip(cases,expected):
            require(sequence(key,BH)==val,("AF diff",status,key))
        print("PASS",status,len(expected),"x 5 frames",len(set(expected)),"distinct outcomes",flush=True)


def u201(env):
    u,_,_,sym,put,get,run,hook = env
    diag,ready = R+0x3880,0xa02fbaf64
    closed = (1<<63)+65536
    def step(addr,stop,regs):
        u.reg_write(SP,STACK)
        u.reg_write(LR,END)
        for k,v in regs.items():
            u.reg_write(REGS[k],v)
        run(addr,stop)
        require(u.reg_read(SP)==STACK,"U201 stack")
    def point(pc,regs):
        step(pc,pc+4,regs)
    def reset():
        u.mem_write(diag,bytes(216))
        put(ready,0,1)
        put(GATE,closed,8)
        put(diag,6)
        put(diag+8,1)
        put(diag+176,closed,8)
    for pc,regs in ((0x40c9a82c,{9:ready,10:1}), (0x40c9a808,{25:ready,20:1}),
                    (0x40c9a5c4,{24:ready,8:1,28:5})):
        reset()
        point(pc,regs)
        require(get(diag+8)==5 and get(diag+12)==1 and not get(ready,1),"false READY")
        put(GATE,0,8)
        point(pc,regs)
        require(get(ready,1)==1,"stock READY")
    print("PASS A82C event2, A808 rescue and solitary A5C4 rejected closed / stock READY preserved")
    for pc in (0x40d31238,0x40d311e4,0x40c00500):
        hook(pc,lambda:u.reg_write(PC,u.reg_read(LR)))
    put(0xa02daefd8,3)
    put(0xa02daefdc,2)
    step(0x40c0c194,END,{})
    require([get(0xa02daefd8),get(0xa02daefdc)]==[3,2],"RX indices rewritten")
    put(0xa02daefdc,3)
    put(0x15d8000c,1)
    u.reg_write(SP,STACK)
    u.reg_write(LR,END)
    u.emu_start(0x40c0c194,END,count=10000)
    require(0x40c0c14c<=u.reg_read(PC)<=0x40c0c164,"stuck FIFO control")
    print("PASS R165 unequal RX ring retained, stuck native FIFO at",hex(u.reg_read(PC)),"after 10000 instructions")
    put(0x15d8000c,0)
    fifo = []
    u.hook_add(UC_HOOK_MEM_WRITE,lambda vm,t,p,n,v,x:fifo.append(v),None,0x15d80004,0x15d80004)
    put(0xa02fbd818,0xa009e0000,8)
    def tx_preempted():
        if not pending:
            put(diag+32,get(diag+32)+1)
    hook(sym["hook13"]+36,tx_preempted)  # first instruction after bl native_send
    for pending in (0,1):
        reset()
        fifo.clear()
        step(0x40c0c194,END,{})
        step(0x40c0c218,END,{0:0xa00200000,1:524288,2:0xa002e0000,3:0x1220000})
        put(0x15d8000c,pending<<13)
        put(diag,5)  # the IRQ and RX1 preempt the still-running cold call
        point(0x40c9aa08,{1:0})
        step(0x40c9a5cc,0x40c9a5e4,{28:0x12340001})
        if pending:
            require(get(diag+8)==5 and not fifo,"TX enqueue only")
            continue
        require(fifo==[5,0x9e0000,10,0xa8] and get(diag+8)==3,("TX5",fifo,get(diag+8)))
        require(get(diag+32)==2 and get(diag+144)==1,"post-send IRQ not exercised")
        point(0x40c9a5c4,{24:ready,8:1,28:0x12340005})
        require(get(diag+8)==4 and not get(ready,1) and get(GATE,8)==closed,"early release")
    reset()
    point(0x40c9aa08,{1:0})
    step(0x40c9a5cc,0x40c9a5e4,{28:0x12342001})
    require(get(diag+8)==5,"bit13 admitted")
    print("PASS COLD IRQ, TX5 return IRQ, 0x12340001/5 high flags, bit13 rejected")
    print("PASS AA08 A5CC A5E0 A5C4 real TX5 FIFO 5/9e0000/a/a8 pending-only rejected")
    put(0x15d8000c,0)
    for i,(lr,k,n) in enumerate(((0x40c8a060,22,208),(0x40c8950c,21,52),
                                  (0x40c8a648,20,8),(0x40c8a7ec,19,8))):
        q,d = 0xa03300000,0xa03310000
        put(q+8,d,8)
        put(q+16,q+0x58,8)
        put(d+0x88,d+0x679c0,8)
        p = d+0x679c0 if not i else q+0x58
        u.mem_write(p-1,b"!"*(n+2))
        step(0x40c9ae10,lr,{30:lr,k:q})
        require(not u.reg_read(X0) and bytes(u.mem_read(p-1,n+2))==b"!"+bytes(n)+b"!",("aux",i))
    print("PASS VEH 208 / FI 52 / DM 8 both routes poisoned tails cleared with sentinels")
    reset()
    node = 0xa02fbaae0
    a,b,src,tail = (d+off for off in (0x200,0x400,0x800,0x900))
    events = []
    calls = []
    def ret():
        u.reg_write(PC,u.reg_read(LR))
    def post():
        events.append((u.reg_read(X0),u.reg_read(X0+1)))
        ret()
    def wake():
        require(events==[(u.reg_read(X0),u.reg_read(X0+1))] and events.pop()[1]==2,"event wake")
        u.reg_write(X0,1)
        ret()
    def queue_value(value):
        u.reg_write(X0,value)
        ret()
    hook(0x40c9a4f4,lambda:calls.append(u.reg_read(REGS[28])))
    hook(0x40d30f10,post)
    hook(0x40d31030,wake)
    for pc in (0x40c7ad84,0x40d318e4,0x40d318f8):
        hook(pc,ret)
    # Native AC4C still compares the dequeued descriptor against q+8.
    hook(0x40c7adec,lambda:queue_value(1))
    hook(0x40c7add4,lambda:queue_value(node))
    for i,(callback,task,wait,stop,reg,size) in enumerate((
            (0x40c8a318,0xa0280fbc0,0x40c8a0ac,0x40c8a228,22,16),
            (0x40c89c4c,0xa0280fab0,0x40c89568,0x40c89668,21,52),
            (0x40c8aab4,0xa0280fcd0,0x40c8a668,0x40c8a6c4,20,8))):
        for stale in (False,True):
            put(node+0x30,callback,8)
            put(node+0x38,task,8)
            put(node+0x20,d,8)
            put(q,0x2ee)
            put(q+8,d,8)
            put(q+(0x20 if not i else 0x10),q+0x58,8)
            put(d+0x40,0)
            put(d+0x50,src,8)
            put(d+0x78,b,8)
            put(d+0x88,d+0x679c0,8)
            put(d+8,a,8)
            put(d+16,b,8)
            put(a+0x68,src,8)
            put(b+0x88,tail,8)
            for p,n in ((d+0x679c0,208),(src,6),(tail,28),(b+0xc6,26),(q+0x58,size)):
                u.mem_write(p-1,b"!"*(n+2))
            put(GATE,ON,8)
            point(0x40c9ab9c,{0:node})
            if stale:
                put(GATE,closed+65536,8)
                if not i: put(d+0x40,5)
            step(0x40c9a4d4,0x40c9a4f8,{26:node,27:task,28:callback,29:q+0x300})
            require(calls.pop()==callback and events==[(task+0x68,2)],"native BLR")
            step(wait,stop,{reg:q,(21,22,22)[i]:task})
            result=bytes(u.mem_read(q+0x58,size))
            require(not events and get(q+0x57,1)==get(q+0x58+size,1)==33,"bounds")
            require((not any(result))==stale,(hex(callback),stale,result.hex()))
            if stale:
                require(get(diag+100)==i+1 and (i or not get(d+0x40)),"stale counter")
                if i==0: require(not any(u.mem_read(d+0x679c0,208)),"VEH source")
                if i==1: require(not any(u.mem_read(src,6)+u.mem_read(tail,28)),"FI sources")
                if i==2: require(not get(d+0x50,8),"DM source")
            print("PASS A4D4 -> A4F4 blr",hex(callback),"event 2 ->",hex(wait),hex(stop),
                  "stale" if stale else "live","q+58",result.hex())
    reset()
    limit = 0xa3ff00000
    u.mem_map(limit-4096,0x69000)
    for desc,valid in ((limit,True),(limit+8,False)):
        put(q+8,desc,8)
        put(desc+0x88,desc+0x679c0,8)
        p = desc+0x679c0
        u.mem_write(p-1,b"!"*210)
        step(0x40c9ae10,0x40c8a060,{30:0x40c8a060,22:q})
        require(u.mem_read(p-1,210)==b"!"+(bytes(208) if valid else b"!"*208)+b"!","DDR descriptor bound")
    # Stale FI dispatch exercises the independent halfword-aligned source check.
    put(node+0x30,0x40c89c4c,8)
    put(node+0x38,0xa0280fab0,8)
    put(node+0x20,d,8)
    u.mem_write(q+26*8,struct.pack("<3Q",node,0xa0280fab0,0x40c89c4c))
    for addr in (limit,limit+2,limit-1,0xfffffffffffffffe):
        put(b+0x88,addr,8)
        u.mem_write(limit-1,b"!"*32)
        step(sym["m5_dispatch"],END,{0:R,1:21,2:q})
        expected=b"!"+bytes(28)+b"!"*3 if addr==limit else b"!"*32
        require(u.mem_read(limit-1,32)==expected,"FI source boundary")
    print("PASS DDR 0xa3ff00000 VEH and FI, out-of-range, alignment and wrap rejected")
    reset()
    put(GATE,0,8)
    put(0xa02fbd798,0xa00200000,8)
    dma = []
    def copy_stub():
        dma.append(tuple(u.reg_read(X0+k) for k in (1,2,3)))
        u.reg_write(PC,u.reg_read(LR))
    hook(0x40cabfb8,copy_stub)
    step(0x40c9b5fc,END,{})
    require(dma==[(0xa00200000,0x41f40000,524288)] and
            [get(diag+i*4) for i in (7,31,39,32,24)]==[1,1,1,1,0],"native arbitration")
    put(GATE,ON,8)
    step(0x40c9b5fc,END,{})
    require(len(dma)==1 and get(GATE,8)==ON and not get(diag+96) and not get(diag+104),
            "suppressed native admission leaked owner")
    put(GATE,0,8)
    u.mem_write(q,struct.pack("<4Q",0,0xa00200000,0x41f40000,0x80000))
    step(sym["m5_dispatch"],END,{0:R,1:10,2:q})
    require(not get(diag+104) and not get(diag+96),"id boundary owner 0")
    print("PASS AB9C / A4D4 / A4F4 stale callbacks, B5FC / B668 / B67C ownership and conflicting DMA blocked")


if __name__=="__main__":
    context = setup()
    af(context)
    movement(context)
    u201(context)
