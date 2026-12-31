# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Execute the linked low veneers, the relocated Port and the U128 reader."""
import struct
from capstone import Cs, CS_ARCH_ARM64
from unicorn import UC_HOOK_CODE, UC_PROT_READ, UC_PROT_EXEC
from m1_arm64 import Uc, UC_ARCH_ARM64, UC_MODE_ARM, X0, PC, SP, LR, require
import m5a_arm64 as m
import m5a_build
import v052

R, CTRL, G, BANK, END, S = m.R, m.CTL, m.GATE, m.BH, m.END, m.STACK
T=0x20100000


def exercise(original,stock,image,recipe,port,ddr):
    # Use a separate VM. Do not leak the reference comparison or RTOS mocks
    # into the existing Wave 1 tests.
    u=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
    for base,size in [(m.BASE,(len(image)+4095)&~4095),(ddr,0x200000),
                      (0xa00000000,0x5000000),(R,0x200000),(END,0x900000),(0x15d80000,4096)]:
        u.mem_map(base,size)
    u.mem_write(m.BASE,image)
    u.mem_write(ddr,bytes(original.mem_read(ddr,0x100000)))
    u.mem_protect(0x401f0000,0xf000,UC_PROT_READ|UC_PROT_EXEC)
    u.mem_protect(0x401d0000,65536,UC_PROT_READ|UC_PROT_EXEC)
    def put(addr,x,n=4):
        u.mem_write(addr,x.to_bytes(n,"little"))
    def get(addr,n=4):
        return int.from_bytes(u.mem_read(addr,n),"little")
    def run(site,end,count=1000000):
        try:
            u.emu_start(site,end,count=count)
        except Exception:
            print("AF guest fault",hex(site),hex(u.reg_read(PC)),hex(u.reg_read(SP)))
            raise
        require(u.reg_read(PC)==end,(hex(site),hex(u.reg_read(PC)),hex(end)))
    hooks=[]
    def hook(site,fn):
        hooks.append(u.hook_add(UC_HOOK_CODE,lambda *unused:fn(),None,site,site))
    def invoke(pc,regs=None,end=END,sp=S):
        for i in range(30):
            u.reg_write(m.REGS[i],0)
        u.reg_write(LR,END)
        u.reg_write(SP,sp)
        for k,v in (regs or {}).items():
            u.reg_write(m.REGS[k],v)
        run(pc,end)
        return u.reg_read(X0)
    a={k:ddr+v for k,v in port["af"].items()}
    u.mem_write(CTRL,bytes(4096))
    put(CTRL+28,3)
    put(CTRL+40,CTRL,8)
    # Only the Pool 0 allocator service is modeled. Bind the actual native
    # icon table against stock PNGs and publish every route with v050_arm.
    heap=R+0x100000
    u.mem_write(0xa033664e0,struct.pack("<3Q",heap,0xaff000,R))
    put(heap+16,0x980000,8)
    def ret(val):
        u.reg_write(X0,val)
        u.reg_write(PC,u.reg_read(LR))
    def allocate():
        require(u.reg_read(X0)==15064+63 and not u.reg_read(X0+1),"observer extent")
        ret(R)
    hook(0x40d3168c,allocate)
    require(invoke(a["af_install"])==1 and get(CTRL+0x780,8)==R,"initial AF install")
    for off,k in [(0x788,"af_dispatch"),(0x790,"af_snapshot"),(0x798,"af_icon_entry")]:
        require(get(CTRL+off,8)==a[k],k)
    require(get(a["af_owner"],8)==R and get(a["af_options"])==3,"AF owner")
    put(a["af_advanced"],1)
    def translate(reg,pc):
        u.reg_write(reg,R)
        u.reg_write(PC,pc+4)
    low=recipe["v052"]["checked"]
    hook(low+28,lambda:translate(X0+12,low+28))
    vector=v052.VEC+4*13
    symbols=dict(hook13=m5a_build.target(vector,get(vector)),m5_dispatch=a["af_dispatch"])
    env=(u,stock,image,symbols,put,get,run,hook)
    permanent=len(hooks)
    put(G,m.ON,8)
    put(0xa02822518,0x19f0)
    put(0xa03058e38,0x4316beb8,8)
    key=T+0x4000
    put(key,0x1693)
    hook(0x40c7a768,lambda:ret(1))
    hook(0x40c7a680,lambda:ret(0))
    hook(0x40c7ab18,lambda:ret(key))
    def next_icon():
        put(u.reg_read(X0+1),0,8)
        ret(key)
    hook(0x40c7a8d4,next_icon)
    for options,removed in [(3,False),(1,False),(3,False),(3,True)]:
        put(a["af_options"],options)
        put(CTRL+4,4 if removed else 0)
        put(key,0x1693)
        invoke(0x402fb5f0,end=0x402fb5f4)
        require(get(key)==0xffffffff,"U47 stale pool B key survived")
        for ident in (0x1693,0x169f,0x16a0,0x16a1):
            invoke(0x40339164,{0:ident,1:T+72,2:T+80})
            n,p=get(T+72),get(T+80,8)
            expected=0x4316beb8+24*ident
            if removed or options==1:
                require((n,p)==(get(expected+4),get(expected+16,8)),"airplane fallback")
            else:
                require(ddr<=p<ddr+port["rx"] and n>32 and u.mem_read(p+1,3)==b"PNG","wolf lookup")
    put(CTRL+4,0)
    while len(hooks)>permanent:
        u.hook_del(hooks.pop())
    u.ctl_flush_tb()
    print("PASS U47/U51 four wolf overrides ON/OFF and synchronous eject -> stock")
    m.af(env,v052.ROI)
    while len(hooks)>permanent:
        u.hook_del(hooks.pop())
    u.ctl_flush_tb()
    put(G,m.ON,8)
    probe=a["af_probe"]
    u.mem_write(probe,struct.pack("<34I",0,1,1,*([0]*31)))
    init=0x4498b000-m.BASE
    u.mem_write(0xa02808000,stock[init:init+0x3c6000])
    geometry(u,put,get,invoke,hook)
    u.mem_write(0xa02808000,bytes(0x3c6000))
    while len(hooks)>permanent:
        u.hook_del(hooks.pop())
    u.ctl_flush_tb()
    desc=invoke(0x40803f68,{0:0x94f0})
    check,execute=struct.unpack("<QQ",u.mem_read(desc+40,16))
    req,buf=T+0x8000,T+0x9000
    dis=Cs(CS_ARCH_ARM64,0)
    dis.skipdata=True
    at=0
    for i in dis.disasm(bytes(u.mem_read(0x401f8000,0x5000)),0x401f8000):
        if i.mnemonic=="at":
            at=i.address
        if i.mnemonic=="mrs" and "par_el1" in i.op_str and i.address-at==8:
            reg=X0+int(i.op_str.split(",")[0][1:])
            hook(i.address,lambda r=reg,p=i.address:translate(r,p))
    sent=[]
    def send():
        size=u.reg_read(X0+2)
        sent.append(bytes(u.mem_read(buf,size)))
        ret(1)
    hook(0x4080414c,lambda:ret(buf))
    hook(0x40804188,lambda:ret(4096))
    hook(0x4080452c,send)
    hook(0x4080423c,lambda:ret(0))
    head=0xa02daf0f8
    put(head,head,8)
    put(head+8,head,8)
    for selector in (0x4d354131,0x42485031):
        u.mem_write(req,struct.pack("<IHHII",16,1,0x94f0,37,selector))
        require(invoke(check,{0:desc,1:req})==1,"M5A1/BHP1 validation")
        if selector==0x4d354131:
            require(invoke(execute,{0:desc,1:req})==1 and len(sent)==1,"M5A1 transfer")
            scalar=struct.unpack("<1024I",sent.pop())
            require(scalar[:3]==(0x3141354d,1,4096) and scalar[3]==scalar[81] and
                    not any(scalar[82:]),"M5A1 projection or private pointer leak")
            print("PASS U128 M5A1 4096 bytes via 94F0, fixed scalar projection")
    require(invoke(execute,{0:desc,1:req})==1 and len(sent)==1,"BHP1 transfer")
    wire=struct.unpack("<34I",sent[0])
    require(wire[:4]==(0x31504842,1,30,1),"BHP1 envelope")
    counts=wire[4:]
    require([counts[i] for i in (22,12,13,14,21,15,16,17,18,19)]==
            [6,6,6,6,2,4,4,3,1,1],("BHP1 direct",counts))
    put(probe,1)
    invoke(execute,{0:desc,1:req})
    require(len(sent)==1,"busy seqlock leaked a snapshot")
    put(probe,2)
    print("PASS U128 BHP1 136 bytes via 94F0, entry/capture/area/publish/compare/opposite/hold/fourth/swap",counts[12:23])
    u.mem_write(0xa02808000,stock[init:init+0x3c6000])
    geometry(u,put,get,invoke,hook,True)
    require(get(probe+16+20*4)==1,"missing R228 fallback counter")
    u.mem_write(0xa02808000,bytes(0x3c6000))
    while len(hooks)>permanent:
        u.hook_del(hooks.pop())
    u.ctl_flush_tb()
    m.u201(env)
    require(u.mem_read(0x401d0000,65536)==stock[0x70000:0x80000],"U29 changed")
    print("PASS immutable U31 and untouched U29")


def native_frames(u,put,get,invoke,hook):
    # R228 paired-eye geometry. Leave the AP, role and selection calls intact.
    pool,group,task,rows,ctx,param,obj=(T+x for x in
        (0x100000,0x200000,0x300000,0x310000,0x400000,0x500000,0x600000))
    head,eyes,ids,out,af=pool+0x25640,pool+0x38160,group+32,obj+4096,m.AF
    now=500000
    def tick():
        put(u.reg_read(X0),now,8)
        u.reg_write(PC,u.reg_read(LR))
    hook(0x40c7cbdc,tick)
    def track(a,x,kind):
        for off,val in [(0x2b0,kind),(0x2b4,7),(0x298,1),(0x2a0,1),(0x2c8,2),(0xdc,now)]:
            put(a+off,val)
        put(a+0xe0,now,8)
        u.mem_write(a+0xd0,struct.pack("<6H",x,100,20,20,500,1))
    for a,n in [(pool,0x50000),(group,4096),(task,4096),(rows,4096),(obj,8192),
                (af,0x4000),(BANK,4096),(S-4096,8192)]:
        u.mem_write(a,bytes(n))
    for a,val in [(af,ctx),(ctx+0xa58,param),(task+8,pool),(task,group)]:
        put(a,val,8)
    for a,val in [(param+0x2cbc,6),(task+0xd8,6),(param+0x60,6),(task+0x11c,6),
                  (group+0x34,2),(group+0x54,2),(group+0x58,44),(af+0x70,44),(af+0x6c,1),
                  (af+0xa0,44),(af+0xd0,44)]:
        put(a,val)
    put(ids,(1<<112)-1,14)
    put(ids+8,0,1)
    put(ids+12,0,1)
    put(af+0x20,1024,2)
    put(af+0x22,1024,2)
    invoke(0x410d29e4,{24:af,11:param,14:6},0x410d29e8)
    track(eyes,80,12)
    put(eyes+20,2)
    put(eyes+0x2ac,0)
    put(task+0x5b,1,1)
    def cycle(boxes,mid=102,width=100,stamp=None,head_y=100,second=None):
        nonlocal now
        now=now+33333 if stamp is None else stamp
        track(head,mid,8)
        put(head+20,2)
        put(head+16,5,1)
        put(head+210,head_y,2)
        put(head+212,width,2)
        put(head+214,width,2)
        if second:
            # Second live group and head track, with no previously bound eye.
            u.mem_write(head+736,bytes(u.mem_read(head,736)))
            u.mem_write(head+736+0xd0,struct.pack("<5h",*second))
            put(head+736+0x2ac,1)
            u.mem_write(ids+0x50,bytes(u.mem_read(ids,0x50)))
            put(ids+0x58,1,1)
            put(ids+0x5c,0xff,1)
            put(ids+0x60,1)
            put(ids+0x88,45)
        put(group+0x844,now)
        put(eyes+218,0,2)
        put(eyes+0x2a0,1)
        put(rows+2000,0)
        put(eyes+0x4ac0,len(boxes)+1)
        for j,box in enumerate(boxes):
            entry=eyes+(j+1)*736
            track(entry,box[0],12)
            put(entry+20,0)
            put(entry+0x2ac,0xffffffff)
            u.mem_write(entry+0xd0,struct.pack("<5h",*box))
        put(S+64,rows,8)
        invoke(0x40fc7910,{24:task,20:0x25640,23:44,26:obj},0x40fc7938)
        require(get(rows+2000)<=100,"native row overflow")
        indices=[get(rows+20*j) for j in range(get(rows+2000))]
        u.emu_start(0x40fc7938,0x40fc7958,count=1000000)
        require(u.reg_read(PC)==0x40fc7958,"native row continuation")
        put(S+256,task,8)
        invoke(0x40fc7c80,{21:pool,19:task},0x40fc7d18)
        invoke(0x410d3a84,{0:obj+0x600,1:group,2:pool,6:out},sp=S+0x1b0)
        require(get(G,8)==m.ON and not get(BANK),"paired-frame reference")
        return get(out+32,2),indices
    return cycle


def geometry(u,put,get,invoke,hook,fallback=False):
    cycle=native_frames(u,put,get,invoke,hook)
    positions=[]
    for frame in range(2 if fallback else 6):
        if fallback and frame==1:
            put(BANK+0xffc,0)
        xs=(80,128) if frame in (0,5) else (128,)
        x,_=cycle([(x,100,10,10,500) for x in xs],102+int(frame==5))
        positions.append(x)
    if fallback:
        print("R228 fallback sequence",positions)
        return
    require(positions==[80,80,80,80,128,128],("R228",positions))
    print("PASS R228 eye selection",positions)
