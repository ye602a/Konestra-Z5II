# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Wave 1 package routes + relocated Port. Invoked from v050_arm64.trial."""
import struct
from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ
from unicorn.arm64_const import UC_ARM64_REG_NZCV as NZCV
from m1_arm64 import X0, PC, SP, LR, require, pack
import v051


def native_rows(u,sym,ddr,wr,rd,call):
    """Exercise the linked Port and unmodified P0 widget setters together."""
    arena=0xa04a00000
    page=arena+0x1000
    desc,rows=page+96,page+500
    objects,children=arena+0x3000,arena+0x4000
    wr(page+72,arena,"Q")
    wr(page+80,desc,"Q")
    wr(desc+16,rows,"Q")
    wr(arena+8,objects,"Q")
    wr(arena+16,children,"Q")
    wr(arena+4,2,"H")
    calls=[]
    def trace(uc,site,size,unused):
        calls.append((site,*(uc.reg_read(X0+i) for i in range(3))))
    hooks=[u.hook_add(UC_HOOK_CODE,trace,None,s,s) for s in
           (0x4051d61c,0x40402fc0,0x40402fe0,0x403ba900)]
    pill,value,link,radio=0x20901001,0x101008,0x101048,0x101000
    home=8 if "ux_preview_stats" in sym else 7
    pages=[
        (home,home,{0:link,1:link,3:link,5:pill}),
        (0,14,{**dict.fromkeys(range(9),radio),10:pill,11:pill}),
        (1,8,{0:pill,6:pill,**dict.fromkeys(range(1,6),value)}),
        (2,3,{0:value,1:pill}),
        (3,9,{0:pill,1:value,2:pill,3:pill,4:value}),
        (4,2,{0:pill}),
    ]
    expected_calls=0
    for category,n,kinds in pages:
        u.mem_write(rows,bytes(44*n))
        wr(desc+32,n,"H")
        call(ddr+sym["wave_descriptors"],page,category)
        for i in range(n):
            row=rows+44*i
            kind=kinds.get(i,0)
            require(rd(row+16)==kind and rd(row+20)==(0x1259 if kind==pill else 0),
                    f"descriptor {category=} {i=} {kind=:x}")
            if not kind:continue
            obj=arena+0x5000+i*0x800
            child,icon=obj+0x200,obj+0x400
            u.mem_write(obj,bytes(0x600))
            wr(row+24,0x7fa0+i)
            wr(objects+8*(2+i),obj,"Q")
            wr(children+72*i,child,"Q")
            wr(child,0x4b19)
            wr(child+0x120,icon,"Q")
            wr(icon,0x4b3e)
            for state in (0,1,0):
                arg=state if kind in (pill,radio) else 3015+i+state
                call(ddr+sym["wave_row"],page,i,arg)
                if kind==pill:
                    expected_calls+=1
                    require(calls[-1][:3]==(0x4051d61c,child,state) and
                            rd(icon+8)==(0x1259 if state else 0x125b),"switch")
                elif kind==radio:
                    expected_calls+=1
                    require(calls[-1]==(0x403ba900,page,0x7fa0+i,state) and
                            rd(obj+0x128,"B")==state,"AF checkmark")
                else:
                    expected_calls+=2
                    require(calls[-2]==(0x40402fc0,child,2,arg) and
                            calls[-1][:3]==(0x40402fe0,child,2) and
                            rd(child+8)==arg and rd(child+12)==rd(child+24)==2,"right value")
    count=len(calls)
    wr(page+72,0,"Q")
    call(ddr+sym["wave_row"],page,0,1)
    require(len(calls)==count==expected_calls,"retired page accessed a widget")
    for hook in hooks:u.hook_del(hook)
    print(f"P0 native rows: {expected_calls} verified widget calls across Home/AF/Emulora/Shoot/Wireless/System")


def menu_retirement(u,sym,ddr,ctrl,wr,rd,call,data):
    """Use original Setup in RAM, a dormant GUI and the linked text bank."""
    before=bytes(u.mem_read(ddr,0x80000))
    control=bytes(u.mem_read(ctrl,0x800))
    root=0xa028f9fc0
    setup,home,child=[root+96*k for k in (663,1458,1588)]
    data(setup,96)
    data(0xa028cdbc0,64)
    data(0xa0282251c,4)
    original=bytes(u.mem_read(0xa028cdbc0,64))
    wr(0xa0341ae20,root,"Q")
    roots=struct.pack("<4Q",0x438777c0,0x4319f36d,0x431f84f0,0x4388ce38)
    u.mem_write(0xa03058ef0,roots)
    pool=0xa17100000
    u.mem_map(pool,0x100000)
    u.mem_write(0xa033664e0,struct.pack("<3Q",pool,0xa00000,pool))
    wr(pool+16,0xa00000,"Q")
    next_block=pool+4096
    current=0
    def service(uc,site,size,unused):
        nonlocal next_block
        if site==0x40d3168c:
            out=next_block
            next_block+=(uc.reg_read(X0)+15)&~15
            require(next_block<pool+0x100000,"menu allocation bound")
        else:
            out=current if site==0x403e6fcc else 0
        uc.reg_write(X0,out)
        uc.reg_write(PC,uc.reg_read(LR))
    hooks=[u.hook_add(UC_HOOK_CODE,service,None,s,s) for s in
           (0x40d3168c,0x40d31238,0x40d311e4,0x403e6fcc)]
    call(ddr+sym["z5_menu_init"],ctrl+0x600)
    rc=call(ddr+sym["z5_menu_publish"])
    arena_bytes=rd(ctrl+0x618)
    require(rc==0 and rd(ctrl+0x604)==5 and 0<arena_bytes<250000 and
            rd(ctrl+0x680,"Q")==ddr+sym["text"] and
            rd(setup+80,"Q")==pool+4096 and rd(home+80,"Q") and rd(child+80,"Q") and
            u.mem_read(0xa03058ef0,32)!=roots,f"native menu publication {rc=:x} {arena_bytes=}")
    loans=[]
    def borrowed(uc,site,size,unused):
        if uc.reg_read(X0+1):
            loans.append((uc.reg_read(X0),uc.reg_read(X0+1)))
    hooks.append(u.hook_add(UC_HOOK_CODE,borrowed,None,ddr+sym["z5_loan"],ddr+sym["z5_loan"]))
    # FX_NATIVE_ROWS=34: LABEL_MAIN=3015, LABEL_FILM=3015+12+34+34+8=3103, LABEL_AF_VAL=3104, LABEL_WD_VAL=3105
    for ident in (3015,3103,3104,3105):
        call(ddr+sym["text"],16,ident,pool+32,pool+40)
        require(rd(pool+40)>0 and pool<=rd(pool+32,"Q")<next_block,f"private text loan {ident}")
    require(len(loans)==4 and all(rd(a,"Q")==v for a,v in loans),"title and right-cell leases")
    current=child
    call(ddr+sym["ux_retire"])
    require(not call(ddr+sym["v050_unpublish"]) and rd(child+80,"Q"),"freed visible child")
    current=0
    require(call(ddr+sym["v050_unpublish"])==1 and rd(setup+80,"Q")==0xa028cdbc0 and
            u.mem_read(0xa028cdbc0,64)==original and u.mem_read(0xa03058ef0,32)==roots and
            not rd(ctrl+0x680,"Q") and not any(u.mem_read(home,96)+u.mem_read(child,96)),
            "dangling Setup, page, text root or callback")
    require(all(not rd(a,"Q") for a,_ in loans),"dangling title or right-value loan")
    call(ddr+sym["text"],16,3103,pool+32,pool+40)
    require(not rd(pool+40) and not rd(rd(pool+32,"Q"),"H"),"held right-value callback")
    for hook in hooks:u.hook_del(hook)
    u.mem_unmap(pool,0x100000)
    u.mem_write(ddr,before)
    u.mem_write(ctrl,control)
    print(f"P0 Setup clone (arena_bytes={arena_bytes} < 250000), active child deferral, 4 loans and held callback OK")


def exercise(u,stock,sym,ddr,stack,ctrl,ret):
    has_em="em" in sym
    u.mem_map(0xa02000000,0x3000000)
    def wr(a,val,t="I"):
        u.mem_write(a,struct.pack("<"+t,val))
    def rd(a,t="I"):
        return struct.unpack("<"+t,u.mem_read(a,struct.calcsize("<"+t)))[0]
    def rom(a,n):
        a-=pack.EG_BASE_VA
        return bytes(stock[a:a+n])
    def data(a,n):
        raw=rom(0x42183000+a-0xa00000000,n)
        require(len(raw)==n,"native RAM initializer")
        u.mem_write(a,raw)
    def call(site,*args,end=ret,lr=ret):
        for i,arg in enumerate(args):
            u.reg_write(X0+i,arg)
        u.reg_write(SP,stack)
        u.reg_write(LR,lr)
        try:
            u.emu_start(site,end,count=3000000 if ("z5_menu_publish" in sym and site==ddr+sym["z5_menu_publish"]) else 180000)
        except Exception as exc:
            raise ValueError(f"{site:#x} failed at PC {u.reg_read(PC):#x} LR {u.reg_read(LR):#x}") from exc
        require(u.reg_read(PC)==end and u.reg_read(SP)==stack,f"ABI at {site:#x}")
        return u.reg_read(X0)
    ux=ddr+sym["ux"]
    route=ddr+sym["ux_route"]
    wr(ctrl+28,3)
    if has_em:
        menu_retirement(u,sym,ddr,ctrl,wr,rd,call,data)
    wr(ctrl+0x768,route,"Q")
    wr(ctrl+0x770,route,"Q")
    v051.check(stock)
    # Each key entry executes its actual MAD(D)/UMADDL and returns to stock.
    key=0x42a06262
    expected=b"0123456789QWERTYUIOPASDFGHJKL_ZXCVBNM \0"
    keys=0
    for (_, (site,_)),(base,idx,stride,out) in zip(list(v051.SITES.items())[:4],
              [(9,8,10,22),(8,10,11,8),(10,9,8,8),(10,9,8,8)],strict=True):
        for mode in [0,1,0]:
            wr(ux,mode)
            for kind in (*range(7),255):
                wr(0xa03515998,kind,"B")
                for page in range(3):
                    use=mode and 1<=kind<=4 and page<(1 if kind==2 else 2)
                    u.reg_write(X0+base,key)
                    u.reg_write(X0+idx,page)
                    u.reg_write(X0+stride,39)
                    u.reg_write(NZCV,0x90000000)
                    call(site,end=site+4)
                    addr=u.reg_read(X0+out)
                    want=(expected.lower() if page else expected) if use else rom(key+page*39,39)
                    require(u.mem_read(addr,39)==want and (use or addr==key+page*39)
                            and u.reg_read(NZCV)==0x90000000,f"U98 {site:x} {kind=} {page=} {addr=:x}")
                    keys+=1
    require(u.mem_read(key,117)==rom(key,117),"mutated K")
    print("U98",keys,"page comparisons, filename, Hex, IP and symbol pages intact")
    q=0xa03416d48
    rows=0xa028e2898
    model_slot=ux+2632  # UxRuntime, after the aligned tables, callbacks and visible[49]
    panel=[0xa028e3148,0xa028e3198,0xa028e3228,0xa028e3278]
    data(rows,44*49)
    for d in panel:
        data(d,40)
    for model,base in [(0xa02832270,0),(0xa028325b0,50)]:
        data(model,16*49)
        wr(q,model,"Q")
        wr(q+8,49)
        for i in range(49):
            require(rd(model+16*i+4)==base+i,"native PC id")
            wr(model+16*i,rd(rows+i*44+24))
            wr(model+16*i+10,1,"B")
        for mode in (0,2,0):
            wr(ux,mode)
            call(0x403c0b0c,q,q+16)
            keep=[i for i in range(49) if not mode or not 11<=i<=30]
            require([i for i in range(49) if rd(model+16*i+11,"B")]==keep,"49 row visibility")
            for i in range(49):
                rank=keep.index(i) if i in keep else 1
                require(call(0x403c0ce8,q,base+i,0)==rank and
                        call(0x403c0ce8,q,base+i,1)==i,"rank or Standard fallback")
        wr(ux,2)
        wr(model+26,0,"B")
        call(0x403c0b0c,q,q+16)
        require(all(rd(model+i*16+11,"B") for i in range(11,31)),"no Standard")
        wr(model+26,1,"B")
        for lr in (0x404b7d10,0x404c03a0):
            bl=0x94000000|(((0x403c0b0c-lr+4)//4)&0x3ffffff)
            require(rom(lr-4,4)==struct.pack("<I",bl),"P0 excluded BL target")
            call(0x403c0b0c,q,q+16,end=lr,lr=lr)
            require(all(rd(model+16*i+11,"B") for i in range(49)) and
                    not rd(model_slot,"Q"),f"excluded LR {lr:x}")
        call(0x403c0b0c,q,q+16)
        require(not any(rd(model+16*i+11,"B") for i in range(11,31)) and
                rd(model_slot,"Q")==model,"ordinary LR")
        wr(0xa0346cb20,1)
        for mode in (2,0):
            wr(ux,mode)
            call(0x403c0b0c,q,q+16,end=0x404b70c8,lr=0x404b70c8)
            for d in panel:
                dst=rd(d+16,"Q")
                keep=[i for i in range(49) if not mode or not 11<=i<=30]
                require(rd(d+32,"H")==len(keep) and
                        u.mem_read(dst,44*len(keep))==b"".join(u.mem_read(rows+i*44,44) for i in keep)
                        and (mode or dst==rows),"panel array or trailing slot")
            for i in range(49):
                found=call(0x403c0c98,q,base+i,end=0x404be1f4,lr=0x404be1f4)
                require(found==model+(1 if mode and 11<=i<=30 else i)*16 and
                        call(0x403c0c98,q,base+i)==model+i*16,"find caller filter")
            if mode:
                wr(ctrl+4,4)
                wr(ctrl+0x768,0,"Q")
                wr(ux,0)
                require(not call(ddr+sym["ux_gui_detach"],1),"active panel detached")
                call(0x403c0b0c,q,q+16,end=0x404b70c8,lr=0x404b70c8)
                require([i for i in range(49) if rd(model+16*i+11,"B")]==keep and
                        all(rd(d+32,"H")==29 and rd(d+16,"Q")==dst for d in panel) and
                        call(0x403c0ce8,q,base+48,0)==28 and call(0x403c0ce8,q,base+11,0)==1 and
                        call(0x403c0c98,q,base+11,end=0x404be1f4,lr=0x404be1f4)==model+16,
                        "panel/eject rank or Standard mismatch")
                wr(ctrl+4,0)
                wr(ctrl+0x768,route,"Q")
        wr(0xa0346cb20,0)
    print("U60 excluded LR 404b7d10 / 404c03a0, normal filter, pinned 29-row panel after revoke")
    # Execute the real control-ID lookup, mask writes, tick change and
    # selection relocation. Supply UI objects and skip widget paint only.
    scenes=[(0xa028fbee0,0xa028eb6a0,0xa028d1950,53,11,21,1),
            (0xa02901280,0xa028ed838,0xa028c43e0,54,12,21,2),
            (0xa0290d1c0,0xa028f3080,0xa028bf1b0,50,12,20,2)]
    for ctx,dispatch,desc,*_ in scenes:
        data(desc,40)
        data(dispatch,40)
        wr(ctx+40,dispatch,"Q")
        wr(ctx+80,desc,"Q")
    call(ddr+sym["ux_gui_attach"])
    require(rd(ux+24)==7,"scene install")
    widgets=0xa04200000
    def widget(machine,address,size,unused):
        if address==0x403a280c:
            machine.reg_write(X0,widgets+machine.reg_read(X0+2)*512)
        else:
            machine.reg_write(X0,0)
        machine.reg_write(PC,machine.reg_read(LR))
    mocks=[u.hook_add(UC_HOOK_CODE,widget,None,a,a)
           for a in (0x403a280c,0x403fe51c,0x403fe528,0x403fe544,0x403bae64)]
    for idx,(ctx,dispatch,desc,n,start,count,standard) in enumerate(scenes):
        cb=rd(ctx+40,"Q")
        require(cb!=dispatch and u.mem_read(cb+8,32)==u.mem_read(dispatch+8,32),"callback clone")
        rows=rd(desc+16,"Q")
        masks=[0xa0340fe00+rd(rows+44*i+24)-0x27f2 for i in range(n)]
        for selected in [0,standard,*range(start+count-20,start+count)]:
            wr(ctx+50,selected,"H")
            wr(ctx+88,0,"H")
            u.mem_write(widgets,bytes(512*n))
            wr(widgets+selected*512+0x128,1,"B")
            for mode in (2,0):
                wr(ux,mode)
                call(ddr+sym["ux_apply_scene"],idx,ctx)
                require([i for i,a in enumerate(masks) if rd(a,"B")]==
                        (list(range(start,start+count)) if mode else []),"scene filter")
                want=standard if start<=selected<start+count else selected
                require(rd(ctx+50,"H")+rd(ctx+88,"H")==want and
                        [i for i in range(n) if rd(widgets+i*512+0x128,"B")]==[want],
                        "Creative selection, Standard tick or Original")
        # Stub only the original scene's boot-time widget construction.
        # Exercise the installed clone while P0 still owns row lookup and
        # mask updates. The last native row must remain unavailable.
        initial=rd(dispatch,"Q")
        native=u.hook_add(UC_HOOK_CODE,widget,None,initial,initial)
        wr(masks[-1],1,"B")
        wr(ctx+50,0,"H")
        for mode in (2,0):
            wr(ux,mode)
            call(rd(cb,"Q"),ctx,0,0,0)
            hidden=[i for i,a in enumerate(masks) if rd(a,"B")]
            require(hidden==([*range(start,start+count),n-1] if mode else [n-1]),
                    "clone re-entry or native visibility")
        wr(masks[-1],0,"B")
        u.hook_del(native)
    for mock in mocks:
        u.hook_del(mock)
    # Exit the second panel with a live projection. Refuse cleanup while
    # a writer holds the gate or before returning to the native root.
    wr(ux,2)
    wr(0xa0346cb20,1)
    call(0x403c0b0c,q,q+16,end=0x404b70c8,lr=0x404b70c8)
    require(all(rd(d+32,"H")==29 for d in panel),"project before retire")
    wr(ctrl+4,4)
    call(ddr+sym["ux_retire"])
    wr(0xa0346cb20,0)
    require(not call(ddr+sym["ux_gui_detach"],0) and rd(ux+24)==7,"non-root detach")
    guard=ux+4812
    wr(guard,1)
    require(not call(ddr+sym["ux_gui_detach"],1) and rd(guard)==1,"writer detach")
    wr(guard,0)
    require(call(ddr+sym["ux_gui_detach"],1) and rd(guard)==2 and rd(ux+24)==0 and
            all(rd(ctx+40,"Q")==dispatch for ctx,dispatch,*_ in scenes) and
            not rd(model_slot,"Q") and all(rd(d+16,"Q")==0xa028e2898 and rd(d+32,"H")==49 for d in panel)
            and all(rd(model+16*i+11,"B") for i in range(49)),"scene or panel detach")
    wr(ctrl+4,0)
    wr(ctrl+0x768,route,"Q")
    wr(ux,2)
    call(0x403c0b0c,q,q+16)
    require(not rd(model_slot,"Q") and all(rd(model+16*i+11,"B") for i in range(49)),
            "late callback republished after terminal detach")
    print("U60 two 49-row models, 4 panel descriptors, 053/132/330, 60 Creative selections -> Standard")
    if has_em:
        native_rows(u,sym,ddr,wr,rd,call)
    # Native double correction follows B418. The stock pass replaces the
    # complete 32-byte scratch record at the start of each draw.
    v,g=0xa0338c650,0xa034607d4
    record=struct.pack("<hhIHHhhIHH4H",0,12,1280,270,3,20,0,854,400,3,1,2,3,4)
    wr(v+0x28,1)
    outputs=[0xa03064268+o for o in (0x1918,0x3250,0x4b88)]
    for display in range(3):
        u.mem_write(v+(16 if display==1 else 4),struct.pack("<6h",1280,854,0,0,1280,854))
        baseline=None
        for mode,blocked in ((0,0),(8,0),(16,0),(24,0),(0,0),(8,1),(16,2),(24,3)):
            wr(ux,mode)
            wr(ctrl+4,4 if blocked==1 else 0)
            wr(0xa03435e28,int(blocked==2),"B")
            u.mem_write(g,record)
            for i,value in enumerate([display,v,g,5 if blocked==3 else 6]):
                u.reg_write(X0+19+i,value)
            before=[bytes(u.mem_read(dst,32)) for dst in outputs]
            call(0x4047b418,g,end=0x403fca78)
            require([u.reg_read(X0+j) for j in range(3)]==[0x403fca14,16,1<<display],"notify ABI")
            got=bytes(u.mem_read(g,32))
            require(call(0x4034d72c,1<<display,widgets)==1 and u.mem_read(widgets,32)==got and
                    all(u.mem_read(dst,32)==(got if i==display else before[i])
                        for i,dst in enumerate(outputs)),"readback or cross-display contamination")
            if baseline is None:
                baseline=got
            if not mode or blocked:
                require(got==baseline,"grid restore")
            else:
                x,y,w,dy,n,a,b,h,dx,m=struct.unpack("<hhIHHhhIHH",got[:24])
                want={8:(0,160,534,0,160,1278),16:(0,192,470,0,192,1278),
                      24:(0,326,200,490,0,300)}[mode]
                require((x,y,dy,a,b,dx)==want and n==m==2 and got[24:]==baseline[24:] and
                        w==1280 and h=={8:536,16:472,24:854}[mode],
                        f"guide {mode} {(x,y,w,dy,a,b,h,dx)}")
    wr(ctrl+4,0)
    wr(0xa03435e28,0,"B")
    print("U71 OFF 239:100 XPan golden OFF revoke video other, native correction/copy/readback x24")
    # Reference -> override -> disable without reloading (negative) ->
    # explicit reload. Execute the original lock-scoped packer, dispatch
    # and shadow register writers. No DMA, cache or physical device.
    s,f,m,t,dev,shadow=0xa04000000,0xa04004000,0xa04010000,0xa04020000,0xa04030000,0xa04100000
    hits=[]
    masks=[]
    def service(machine,address,size,unused):
        hits.append(address)
        if address==0x40c0ebf0:
            require(machine.reg_read(X0+2)==1,"unexpected shadow submit")
            masks.append(machine.reg_read(X0+1))
        machine.reg_write(X0,0)
        machine.reg_write(PC,machine.reg_read(LR))
    services=(0x40d31238,0x40d30c4c,0x40c0ebf0,0x40d311e4)
    mocks=[u.hook_add(UC_HOOK_CODE,service,None,a,a) for a in services]
    wr(s+16,8)
    wr(s+0x54,0x101,"H")
    wr(s+0xa58,f,"Q")
    wr(f+0x4e0,0x3c2,"H")
    wr(f+0x4e8,0x43f728e0,"Q")
    u.mem_write(f+0x3f0,rom(0x43f728fc,80))
    wr(dev+8,shadow,"Q")
    wr(m+0x1e8,1,"H")
    if has_em:
        custom=struct.pack("<397H",1,*([257]*6+[0]*3+[257]*192+list(range(65))*3))
    else:
        custom=struct.pack("<397H",1,*([257]*6+[0]*3+[257]*192+[0]*58+[1]*7+[0]*130))
    u.mem_write(ux+64,custom)
    wr(ux+12,1)
    em=ddr+sym["em"] if has_em else 0
    def published(e):
        if not has_em: return ux+64
        state=em+12764+812*e
        return ux+0x1914-794*(2-e) if rd(state)&1 else state+16
    def diff(a,b):
        return sum(x!=y for x,y in zip(a,b,strict=True))
    # Unicorn has no C120 WB aliases. Replace only the hardware
    # translation result after each AT. The Port validates the actual
    # page list, PA domain, memory attributes and PAR fault bit.
    from capstone import Cs,CS_ARCH_ARM64,CS_MODE_ARM
    dis=Cs(CS_ARCH_ARM64,CS_MODE_ARM)
    dis.skipdata=True
    alias=0x51000000
    u.mem_map(alias,0x5000)
    u.mem_write(alias+4088,rom(0x43f728fc,64))
    translations=[]
    alias_hooks=[]
    answer={}
    def translate(machine,pc,size,regs):
        dest,source=regs
        page=machine.reg_read(source)
        translations.append(page)
        machine.reg_write(dest,answer.get(page,1))
        machine.reg_write(PC,pc+4)
    probe=None
    for ins in dis.disasm(bytes(u.mem_read(ddr+144,rd(ddr+80)-144)),ddr+144):
        if ins.mnemonic=="at" and ins.op_str.startswith("s1e1r, x"):
            probe=ins.address,X0+int(ins.op_str.split(", x")[1])
        if probe and ins.mnemonic=="mrs" and "par_el1" in ins.op_str and ins.address-probe[0]<=12:
            dest=X0+int(ins.op_str.split(",")[0][1:])
            alias_hooks.append(u.hook_add(UC_HOOK_CODE,translate,(dest,probe[1]),ins.address,ins.address))
            probe=None
    require(alias_hooks,"Port translation not linked")
    # PAR.ATTR, not just the PA, decides if unaligned reads are safe.
    # Include the relocated Core's fx_memcpy. Native submit may still
    # consume the original pointer when the hook declines to intervene.
    wb,nc=0xff<<56,0x44<<56
    core=ddr+0x80000
    port_end,core_end=ddr+rd(ddr+80),core+rd(core+40)
    reads=[]
    def accessed(machine,access,address,size,value,unused):
        pc=machine.reg_read(PC)
        if ddr<=pc<port_end or core<=pc<core_end:
            reads.append(address)
    monitor=u.hook_add(UC_HOOK_MEM_READ,accessed,None,alias,alias+8191)
    # A cached Core copy loop may predate the memory hook. Re-translate
    # once with instrumentation and keep the same hook for both engines.
    u.ctl_flush_tb()
    for engine,v in enumerate((0xa03ccae08,0xa03cca998)):
        wr(0xa03cc1309+0xb68*engine,1,"B")
        wr(0xa02fc56d8+8*engine,dev,"Q")
        wr(v+4,8)
        wr(v+0x458,s,"Q")
        wr(v+0x400,m,"Q")
        wr(v+0x418,t,"Q")
        u.mem_write(shadow,bytes(0x7000))
        y=0xa03cc1908+engine*0xb68
        def frame(mode,full,caller=None):
            hits.clear()
            masks.clear()
            wr(ux,mode)
            for j in (1,3,5,7,9,11,14,15,16):
                wr(t+0x3c6d+j,int(full),"B")
            if caller is None:
                caller=0x40e6353c if engine else 0x40e63508
            require(call(0x40e4f424,engine,v,end=caller,lr=caller)==1 and hits==list(services),
                    "native order lock/cache/submit/unlock")
            require(len(masks)==1,"missing submit mask")
            return bytes(u.mem_read(shadow,0x7000))
        ref=frame(0,True)
        require(frame(4,False)==ref and frame(4,True,0x40e6530c)==ref,"partial/foreign override")
        wr(f+0x2cc0,1,"B")
        require(frame(4,True)==ref,"unexpected mode")
        wr(f+0x2cc0,0,"B")
        wr(v+0x420,m,"Q")
        require(frame(4,True)==ref,"dual-path bypass")
        wr(v+0x420,0,"Q")
        wr(s+16,4)
        wr(v+4,4)
        require(frame(4,True)==ref,"foreign capture kind")
        wr(s+16,8)
        wr(v+4,8)
        on=frame(4,True)
        require(rd(y+0x318,"Q")==published(engine) and rd(ux+28+4*engine)==1,"preview ON")
        wr(ctrl+0x770,0,"Q")
        weak=frame(0,False)
        wr(ctrl+0x770,route,"Q")
        off=frame(0,False)
        delta=[diff(ref,img) for img in (on,weak,off)]
        want_delta=[588,576,0] if has_em else [403,391,0]
        require(delta==want_delta and rd(ux+28+4*engine)==0 and rd(ux+44+4*engine)==1,
                f"preview residual {delta}")
        require(frame(4,True)==on,"second ON")
        wr(ctrl+4,4)
        require(frame(4,False)==ref and rd(ux+28+4*engine)==0,"revoked cleanup")
        wr(ctrl+4,0)
        # Inject current-frame ROM and DDR slots after the native packer
        # has explicitly omitted the rest. No invocation of the C filter
        # is mocked. Check pointer identity, not just the resulting bytes.
        entry=0x401f8000+v051.ROUTES["preview"][1]+12
        for revoke in (0,4):
            require(frame(4,True)==on,"ROM recovery baseline")
            def supply(machine,address,size,unused):
                wr(y+0x390,0x43f728fc,"Q")
                wr(y+0x3a0,f+0x3f0,"Q")
            supplied=u.hook_add(UC_HOOK_CODE,supply,None,entry,entry)
            wr(ctrl+4,revoke)
            frame(revoke,False)
            wr(ctrl+4,0)
            u.hook_del(supplied)
            native=ux+864+engine*794
            require(rd(y+0x390,"Q")==0x43f728fc and rd(y+0x3a0,"Q")==f+0x3f0 and
                    rd(y+0x318,"Q")==m+0x1e8 and rd(y+0x3b0,"Q")==native+148 and
                    rd(y+0x408,"Q")==native+664 and not rd(ux+28+4*engine),"ROM/DDR or NULL merge")
        # Inject a cold ROM matrix and a ROM H table. The literal comes
        # from the stock Neutral descriptor, not a captured device frame.
        def counters():
            if "ux_preview_stats" not in sym:
                return None
            dest=0xa04050000
            call(ddr+sym["ux_preview_stats"],dest)
            return struct.unpack("<5I",u.mem_read(dest,20))
        def reason(mask):
            stats=counters()
            require(stats is None or stats[3]==mask,f"reject mask {stats} vs {mask:x}")
        for addr,fmt,mask in [(f+0x4e0,"H",15),(f+0x4e8,"Q",16),(f+0x4f0,"Q",17),
                              (f+0x3f0,"I",18),(s+0x54,"B",5),(s+0x55,"B",6)]:
            old=rd(addr,fmt)
            wr(addr,old^1,fmt)
            require(frame(4,True)==ref and not rd(ux+28+4*engine),"identity gate")
            reason(1<<mask)
            wr(addr,old,fmt)
        native_rom=0x43f728fc
        offsets=(0x318,0x390,0x3a0,0x3b0,0x3c0,0x3d0,0x3e0,0x3f8,0x400,0x408)
        flat=(0,20,84,148,212,276,340,404,534,664)
        def inject(machine,address,size,unused):
            wr(y+0x318,native_rom,"Q")
            wr(y+0x390,native_rom,"Q")
        supplied=u.hook_add(UC_HOOK_CODE,inject,None,entry,entry)
        stock_rom=frame(0,True)
        require(frame(4,True)==stock_rom and rd(y+0x318,"Q")==native_rom,"explicit control mismatch")
        reason(1<<19)
        previous=counters()
        wr(ux+64,0,"H")
        override=frame(4,True)
        ptr=rd(y+0x318,"Q")
        require(ux+2452<=ptr<ddr+0x100000 and
                all(rd(y+o,"Q")==ptr+delta2 for o,delta2 in zip(offsets,flat,strict=True)) and
                u.mem_read(ptr,794)==rom(native_rom,20)+custom[20:] and
                u.mem_read(ux+64,794)==bytes(2)+custom[2:] and override!=stock_rom,
                "inherited 20-byte matrix and nine private overrides")
        if previous:
            require(counters()==(*(n+1 for n in previous[:3]),1<<19,rd(native_rom,"H")),"Dev counts")
        require(frame(0,False)==stock_rom and not rd(ux+28+4*engine),"wildcard OFF residual")
        u.hook_del(supplied)
        require(u.mem_read(native_rom,80)==rom(native_rom,80),"modified ROM")
        wr(ux+64,1,"H")
        def crossing(machine,address,size,unused):
            wr(y+0x390,alias+4088,"Q")
        supplied=u.hook_add(UC_HOOK_CODE,crossing,None,entry,entry)
        cases=[(1,False),(wb|0x30000000,False),(wb|0xa00001000,True),(nc|0x43001000,True)]
        cases.extend(((attr<<56)|0xa00001000,False) for attr in range(16))
        latched=0
        for target,valid in cases:
            answer.update({alias:wb|0xa00000000,alias+4096:target})
            reads.clear()
            translations.clear()
            frame(4,True)
            require(translations==[alias,alias+4096] and rd(ux+28+4*engine)==valid,
                    f"alias page walk {translations} {target:x}")
            require(bool(reads)==valid,f"Port/Core read mismatch: PAR {target:x}, expected {valid}, reads {reads}")
            if not valid:
                latched=(1<<21)|(1<<23)
            reason(latched)
            require(u.mem_read(alias+4088,64)==rom(0x43f728fc,64),"alias input mutated")
            if valid:
                require(rd(y+0x390,"Q")==published(engine)+20,"alias publish")
                frame(0,True)
                latched=0
            require(rd(y+0x390,"Q")==alias+4088,"alias fallback")
        u.hook_del(supplied)
        print("U228 alias second page fault, MMIO reject, DDR and ROM accepted; Device 0..15 no loads, WB/NC OK")
        # F is a word-aligned frame record, not an array of QWORDs.
        for ctx in (f+0x6004,alias+0x2004):
            u.mem_write(ctx,bytes(u.mem_read(f,0x2cc1)))
            wr(s+0xa58,ctx,"Q")
            pages=[alias+0x2000+j*4096 for j in range(3)] if ctx<0x60000000 else []
            if pages:
                answer.update({a:wb|(0xa00000000+j*4096) for j,a in enumerate(pages)})
                answer[pages[-1]]=1
                require(frame(4,True)==ref and not rd(ux+28+engine*4),"F page fault")
                reason(1<<13)
                answer[pages[-1]]=wb|0xa00002000
            translations.clear()
            require(frame(4,True)==on and translations==pages,"word-aligned F or alias")
            require(frame(0,False)==ref,"F frame restore")
            wr(s+0xa58,f,"Q")
        print("U228 word-aligned F and three-page alias, translation fault rejected")
        # P0 live view can leave all nine table pointers NULL while M is
        # supplied. Use the actual alternate RAM store path, including the
        # stock bit packing, rather than inferring omitted data from T.
        ram=0xa04700000+engine*0x10000
        select=0xa02fc5788+engine*4
        ptr_slot=0xa028086e0+engine*24
        wr(ptr_slot,ram,"Q")
        wr(select,1)
        wr(ux+64,0,"H")
        points=[t+0x794+i for i in (0x40,0xc0,0x140,0x1c0,0x240,0x2c0,0x9de,0xa60,0xae2)]
        image=[ram+0x3040+128*j for j in range(6)]+[ram+0x4000+132*j for j in range(3)]
        chunks=[]
        for j,base in enumerate(points):
            n=32 if j<6 else 65
            raw=struct.pack("<"+"H"*n,*[k*(7 if j<6 else 55)+j+1 for k in range(n)])
            u.mem_write(base,raw)
            chunks.append(raw)
        frame(0,True)
        prior=bytes(u.mem_read(ram,0x7000))
        require(all(u.mem_read(a,len(raw))==raw for a,raw in zip(image,chunks,strict=True)),
                "P0 RAM shadow locations")
        for base,raw in zip(points,chunks,strict=True):
            u.mem_write(base,bytes(len(raw)))
        for fault in (image[0],image[6],image[-1]+130):
            old=rd(fault,"H")
            wr(fault,0x8000,"H")
            frame(4,False)
            require(not rd(ux+28+engine*4) and not rd(y+0x390,"Q"),"lossy packed baseline")
            wr(fault,old,"H")
        def check_lut(sending,count):
            ptrs=[rd(y+off,"Q") for off in offsets[1:]]
            require((all(ptrs) if sending else not any(ptrs)) and
                    masks[0]&0x18==(0x18 if sending else 8),f"LUT traffic {ptrs} {masks}")
            require(rd(ux+28+engine*4)==1 and rd(ux+36+engine*4)==count and
                    u.mem_read(native+20,774)==b"".join(chunks),"dirty, uploads or self-sampled LUT")
            require(b"".join(bytes(u.mem_read(a,len(raw))) for a,raw in
                           zip(image,chunks,strict=True))==custom[20:],"sparse RAM output")
        for shutdown in (0,4):
            count=rd(ux+36+engine*4)
            restores=rd(ux+44+engine*4)
            frame(4,False)
            check_lut(True,count+1)
            start_mask=masks[0]
            for _ in range(60):
                frame(4,False)
                check_lut(False,count+1)
                require(rd(y+0x318,"Q")==m+0x1e8,"wildcard replaced native M1")
            steady_mask=masks[0]
            # A background reset of payload words must be repaired on the
            # next job, without adopting the reset data as the stock LUT.
            for pos in (image[0]+26,image[6]+22):
                wr(pos,rd(pos,"H")^1,"H")
            frame(4,False)
            check_lut(True,count+2)
            require(rd(y+0x318,"Q")==m+0x1e8,"repair changed M1")
            repair_mask=masks[0]
            frame(4,False)
            check_lut(False,count+2)
            # Native rewrites take precedence even when RAM still matches.
            u.mem_write(points[4],chunks[4])
            def native_lane(machine,address,size,unused):
                wr(y+offsets[5],points[4],"Q")
            lane_hook=u.hook_add(UC_HOOK_CODE,native_lane,None,entry,entry)
            frame(4,False)
            u.hook_del(lane_hook)
            check_lut(True,count+3)
            native_mask=masks[0]
            require(rd(y+0x318,"Q")==m+0x1e8,"native refresh changed M1")
            frame(4,False)
            check_lut(False,count+3)
            wr(ctrl+4,shutdown)
            frame(shutdown,False)
            stop_mask=masks[0]
            require(stop_mask&16 and rd(ux+44+engine*4)==restores+1 and
                    all(rd(y+off,"Q")==native+delta for off,delta in zip(offsets[1:],flat[1:],strict=True)),
                    "missing single restore")
            frame(shutdown,False)
            wr(ctrl+4,0)
            require(not masks[0]&16 and not rd(ux+28+engine*4) and rd(ux+44+engine*4)==restores+1 and
                    u.mem_read(ram,0x7000)==prior,"sparse RAM residual or duplicate restore")
            print("U228 masks first/steady x60/repair/native/OFF/idle",
                  [hex(x) for x in (start_mask,steady_mask,repair_mask,native_mask,stop_mask,masks[0])],
                  "uploads 1+0+1+1 restore 1", "revoke" if shutdown else "OFF")
        wr(select,0)
        wr(ux+64,1,"H")
        # In direct mode the old RAM image still differs from the LUT.
        # It must not re-trigger uploads. Explicit M1 remains independent.
        count=rd(ux+36+engine*4)
        direct=frame(4,True)
        require(masks[0]&16 and rd(ux+36+engine*4)==count+1,"direct ON")
        require(frame(4,False)==direct and not masks[0]&16 and rd(y+0x318,"Q")==published(engine) and
                not any(rd(y+o,"Q") for o in offsets[1:]) and rd(ux+36+engine*4)==count+1 and
                u.mem_read(ram,0x7000)==prior,"direct selector or explicit matrix")
        frame(0,False)
        require(masks[0]&16 and not rd(ux+28+engine*4),"direct OFF")
        wr(ptr_slot,0,"Q")
        print("U228 direct selector, stale RAM ignored, explicit M1 preserved")
        print("U228 sparse M-only cold RAM 774 B captured, OFF and revoke 0/28672 B residual")
        print("U228 engine",engine,"first ROM ctrl",rd(native_rom,"H"),"inherit 20 + 774, restore 0 B",
              "Dev counters" if previous else "Release")
        print("U228 engine",engine,"ROM/DDR preserved, NULL backfilled on OFF and revoke")
        print("U228 engine",engine,"shadow 28672 B changed ON/weak OFF/reload OFF",delta,"abort=0")
    u.hook_del(monitor)
    for alias_hook in alias_hooks:
        u.hook_del(alias_hook)
    u.mem_unmap(alias,0x5000)
    # Run the stock single-job dispatcher and V constructor as well.
    # The job buffers and stock Neutral state are synthetic, but the
    # decisions on engine, mask, caller LR and all ten inputs are P0's.
    job=0xa04300000
    wr(job+16,s,"Q")
    wr(s+0x51,1,"B")
    wr(ux+64,0,"H")
    jm,jt=job+0x1bd8,job+0x20e8
    wr(jm+0x1e8,0x80,"H")
    for j in (1,3,5,7,9,11,14,15,16):
        wr(jt+0x3c6d+j,1,"B")
    for kind in range(5,13):
        engine=int(kind in (5,10,12))
        v=(0xa03ccae08,0xa03cca998)[engine]
        y=0xa03cc1908+engine*0xb68
        wr(s+16,kind)
        for mode in (0,4,0):
            wr(ux,mode)
            hits.clear()
            u.reg_write(X0+19,s)
            u.reg_write(X0+20,job)
            call(0x40e6349c,end=0x40e6353c)
            require(hits==list(services) and rd(v+4)==kind and rd(v+0x458,"Q")==s and
                    rd(v+0x400,"Q")==jm and rd(v+0x418,"Q")==jt,f"P0 job {kind} {hits}")
            change=bool(mode and kind<=11)
            require(rd(ux+28+engine*4)==change,f"job {kind} {mode} {counters()}")
            if change:
                require(u.mem_read(rd(y+0x318,"Q"),794)==u.mem_read(jm+0x1e8,20)+custom[20:],
                        "native job matrix")
            else:
                expect=[jm+0x1e8]+[jt+0x794+i for i in
                                  (0x40,0xc0,0x140,0x1c0,0x240,0x2c0,0x9de,0xa60,0xae2)]
                require([rd(y+o,"Q") for o in offsets]==expect,f"stock job pointers {kind}")
                if mode:
                    reason(1<<4)
    print("U228 P0 jobs 5..11 inherited, 12 excluded; stock M/T pointer chain x10")
    # Model the three-way update predicate at 40E6349C. Only flags and
    # input data are authored here. C120 constructs V, packs Y, writes the
    # engine shadow and supplies w1 to 40C0EBF0 on every dispatch.
    for engine,kind in enumerate((8,5)):
        v=(0xa03ccae08,0xa03cca998)[engine]
        y=0xa03cc1908+engine*0xb68
        ram=0xa04700000+engine*0x10000
        select=0xa02fc5788+engine*4
        ptr_slot=0xa028086e0+engine*24
        wr(ptr_slot,ram,"Q")
        wr(select,1)
        wr(s+16,kind)
        native=ux+864+engine*794
        dirty,uploads,restores=(ux+o+4*engine for o in (28,36,44))
        image=[ram+0x3040+128*j for j in range(6)]+[ram+0x4000+132*j for j in range(3)]
        for a,raw in zip(points,chunks,strict=True):
            u.mem_write(a-t+jt,raw)
        def payload():
            return b"".join(bytes(u.mem_read(a,len(raw))) for a,raw in zip(image,chunks,strict=True))
        def dispatch(flags,mode=4,tables=False):
            wr(s+0x54,flags&1,"B")
            wr(s+0x55,(flags>>1)&1,"B")
            wr(s+0x57,(flags>>2)&1,"B")
            for j in (1,3,5,7,9,11,14,15,16):
                wr(jt+0x3c6d+j,int(tables),"B")
            wr(ux,mode)
            hits.clear()
            masks.clear()
            u.reg_write(X0+19,s)
            u.reg_write(X0+20,job)
            call(0x40e6349c,end=0x40e6353c)
            require(hits==list(services) and len(masks)==1 and rd(v+0x458,"Q")==s and rd(v+4)==kind and
                    rd(v+0x400,"Q")== (jm if flags&1 else 0) and rd(v+0x418,"Q")== (jt if flags&2 else 0)
                    and rd(v+0x408,"Q")== (job+0x5d94 if flags&4 else 0),f"C120 M/T/third {flags} {hits}")
            return masks[0]
        require(dispatch(3,0,True)&16 and payload()==b"".join(chunks),"native sparse-job baseline")
        baseline=payload()
        wr(uploads,0)
        wr(restores,0)
        original=bytes(u.mem_read(native,794))
        for flags in (4,2):
            require(not dispatch(flags)&16 and not rd(y+0x318,"Q") and not rd(dirty) and
                    not rd(uploads) and not rd(restores) and payload()==baseline and
                    u.mem_read(native,794)==original,"cold job without M1 touched stock")
            reason(0)
        require(dispatch(3)&16 and rd(dirty)==rd(uploads)==1 and not rd(restores) and
                payload()==custom[20:] and u.mem_read(native+20,774)==baseline,"first complete Neutral")
        first=counters()
        seen=[]
        for j in range(60):
            flags=1<<(j%3)
            mask=dispatch(flags)
            seen.append(mask)
            require(not mask&16 and not any(rd(y+o,"Q") for o in offsets[1:]) and
                    rd(y+0x318,"Q")== (jm+0x1e8 if flags==1 else 0) and
                    rd(dirty)==rd(uploads)==1 and not rd(restores) and payload()==custom[20:] and
                    u.mem_read(native+20,774)==baseline,f"partial restore/reload {engine} {flags} {mask:#x}")
        require(seen==seen[:3]*20,"unstable partial submissions")
        if first:
            require(counters()==(first[0]+60,first[1]+60,first[2],0,first[4]),"partial counters")
        # Restore from an omitted M/T job, then stay OFF. The original
        # payload must come back even though this job carries no LUT.
        require(dispatch(4,0)&16 and not rd(dirty) and rd(restores)==1 and
                all(rd(y+o,"Q")==native+d for o,d in zip(offsets[1:],flat[1:],strict=True)) and
                payload()==baseline,"third-only OFF")
        require(not dispatch(4,0)&16 and rd(restores)==rd(uploads)==1 and payload()==baseline,
                "repeated restore on idle")
        reason(2)
        print("U228 partial engine",engine,"M/T/third",list(map(hex,seen[:3])),
              "x20, cold skipped, dirty 1 uploads 1 restores 0, OFF once residual 0/774")
        # Invalid identities must still restore on sparse jobs. Apply
        # each input fault after the packer, leaving the service ABI intact.
        for addr,fmt,value,bit in [(f+0x4e0,"H",0x3c0,15),(f+0x4e8,"Q",0x43f728e8,16),
                                   (f+0x4f0,"Q",8,17),(f+0x3f0,"I",rd(f+0x3f0)^1,18),
                                   (0xa03435e28,"B",1,12),(v+0x420,"Q",jm,7),
                                   (f+0x2cc0,"B",1,14),(v+0x400,"Q",jm,5),(v+0x418,"Q",jt,6)]:
            count=rd(restores)
            require(dispatch(3)&16 and payload()==custom[20:] and rd(dirty),"re-arm")
            saved=[]
            def mismatch(machine,address,size,unused):
                saved.append(rd(addr,fmt))
                wr(addr,value,fmt)
            def recover(machine,address,size,unused):
                wr(addr,saved.pop(),fmt)
            hook=u.hook_add(UC_HOOK_CODE,mismatch,None,entry,entry)
            undo=u.hook_add(UC_HOOK_CODE,recover,None,0x40e4f494,0x40e4f494)
            mask=dispatch(4)
            u.hook_del(hook)
            u.hook_del(undo)
            require(not saved,"unbalanced injection")
            require(mask&16 and not rd(dirty) and payload()==baseline and rd(restores)==count+1,
                    f"real exit {bit} did not restore")
            reason(1<<bit)
            require(not dispatch(4)&16 and rd(restores)==count+1 and not rd(dirty),"repeated real exit")
            reason(1<<bit)
            require(dispatch(3)&16 and rd(dirty) and payload()==custom[20:],"sticky recovery")
            reason(1<<bit)
            require(dispatch(4,0)&16 and rd(restores)==count+2 and payload()==baseline,"sticky OFF")
            reason(2)
        if has_em:
            other=bytes(u.mem_read(em+12764+812*(1-engine),812))
            def sample(mark):
                table=bytes(u.mem_read(published(engine),794))
                require(table[20:]==payload() and table[:20]==u.mem_read(native,20),mark)
                for i in range(3):
                    curve=struct.unpack_from("<65H",table,404+i*130)
                    require(all(a<b for a,b in zip(curve,curve[1:])) and curve[-1]<=4095,mark)
                    require(not rd(image[6+i]+130,"H"),"RGB alignment pad")
                return table
            def reset(reason_txt):
                before=rd(restores)
                require(dispatch(4)&16 and not rd(dirty) and rd(restores)==before+1 and
                        payload()==baseline and all(rd(y+o,"Q")==native+d for o,d in zip(offsets,flat,strict=True))
                        and u.mem_read(native,20)==u.mem_read(jm+0x1e8,20),reason_txt)
                require(not dispatch(4)&16 and rd(restores)==before+1 and payload()==baseline,"repeat "+reason_txt)
            wr(em+4,3)
            for i in range(2):
                lut=struct.pack("<397H",0,*([0]*9+[1023-i]*192+[k*(50+i) for k in range(65)]*3))
                u.mem_write(em+852+i*794,lut)
            wr(em,1)
            require(dispatch(3)&16,"second recipe")
            plain=sample("second recipe")
            bank=published(engine)
            wr(em,2)
            require(dispatch(4)&16 and published(engine)!=bank and sample("third recipe")!=plain and
                    u.mem_read(bank,794)==plain,"double buffered recipe switch")
            wr(em,1|(2<<4))
            require(dispatch(4)&16,"60 percent")
            blended=sample("60 percent")
            require(blended!=plain and struct.unpack_from("<H",blended,20)[0]==0,"signed blend")
            wr(em,rd(em)|(1<<7))
            require(dispatch(4)&16,"fade")
            faded=sample("fade")
            require(faded[404:]!=blended[404:],"tone unchanged")
            wr(em,rd(em)|(2<<9))
            require(dispatch(4)&16,"warmth")
            warm=sample("warmth")
            require(warm[404:534]!=faded[404:534] and warm[534:664]==faded[534:664] and
                    warm[664:]!=faded[664:],"warmth channels")
            wr(em,5<<4)
            reset("0 percent")
            wr(em,1|(1<<12))
            for i in range(9):
                wr(em+8+i,3 if i%2 else 0,"B")
                wr(f+0x4f0,0xa0495412c+0x248*i,"Q")
                require(dispatch(3)&16 and rd(dirty),"custom C"+str(i+1))
                require(sample("custom slot")[20:]==u.mem_read(em+852+(i%2)*794+20,774),"slot recipe")
            wr(f+0x4f0,0,"Q")
            reset("curve-less fallback")
            wr(f+0x4f0,0xa04954130,"Q")
            require(not dispatch(3)&16 and not rd(dirty) and payload()==baseline,"misaligned C")
            wr(f+0x4f0,0,"Q")
            wr(em,0)
            require(dispatch(3)&16 and rd(dirty),"Neutral re-arm")
            wr(ctrl+4,4)
            reset("hot eject")
            wr(ctrl+4,0)
            require(u.mem_read(em+12764+812*(1-engine),812)==other,"cross-engine write")
            print("Emulora engine",engine,"3 recipes, 60% fade warmth, C1..C9, 0%/ambiguous/eject residual 0/794")
        wr(select,0)
        wr(ptr_slot,0,"Q")
        print("U228 partial exit type/desc/curve/tuned/video/dual/pair/M/T, one restore and sticky mask x9")
    for mock in mocks:
        u.hook_del(mock)
    call(ddr+sym["ux_retire"])
    require(rd(ctrl+0x768,"Q")==0 and rd(ctrl+0x770,"Q")==route and not rd(ux),"retire")
    wr(ctrl+0x770,0,"Q")
