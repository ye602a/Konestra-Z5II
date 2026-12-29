# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Serial P0 + LI trials for the fixed v0.5.0 veneers, with no host code or data writes."""
import argparse
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import time
import zlib

import boot
import card
import m2_base
import m2_exfat
import m3_hardening as hardening
import m5a
import menu
import menu_replay as proof
import native_menu
import zsp
import v050 as fw
from build import ensure, sha
import zsp_pack_tool as ksp

ANGLES={"cold":0,"zsp":90,"fault":180,"expanded":270,"Q3-format":90}
VIDEO={f"tk{i}":i for i in (0,90,180,270)}
ANGLES.update(VIDEO)
VIDEO["tk-off"]=0
RESIDENT={"pc-eject":(83,27),"main-eject":(1458,27),"settings-wake":(1588,8),
          "main-wake":(1458,8),"settings-eject":(1588,27),"ux-eject":(1588,27)}
EARLY={"start8":8,"start11":11,"start89":8}
OBSERVE=("observe","observe-long","observe-alias")
EVENTS={"af-eject":27,"drain31":8,"shutdown":8,"eject":27,"peer":27,"wake":8,"generation":23,"lost32":31,
        **{key:v[1] for key,v in RESIDENT.items()},**EARLY}
BUSY={"busy":101,"busy-short":3}
UX_ERRORS=("ux-full","ux-rename")
UX_SETTINGS=("ux","ux-zh",*UX_ERRORS)
CASES=("af","af-busy","af-eject",*BUSY,*UX_SETTINGS,"ux-neutral","ux-invalid","ux-bad-lut",*VIDEO,*RESIDENT,*EARLY,"drain31","generation","lost32","persist","low","observe-long","observe-alias","cold","zsp","fault","expanded","Q3-format","no-card","safe","crash","stale-zero","plugins",
       "observe","help","slider","bad-config","vnvm","strict","corrupt","shutdown","eject","stale","s02","rich","bad-key","short","mixed","invalid","probe","peer","wake")
FLOOR=7864320


def pool(q):
    handle=menu.ptr(q.words(0xa033664e0,2))
    ensure(menu.ddr(handle),"invalid Pool 0 handle")
    value=menu.ptr(q.words(handle+16,2))
    ensure(menu.ptr(q.words(0xa033664e0,2))==handle and 0<value<=0xb00000,"unstable pool")
    return value


def matrix(angle,w,h):
    a,b,c,d,x,y={0:(1,0,0,1,0,0),90:(0,1,-1,0,h,0),
                 180:(-1,0,0,-1,w,h),270:(0,-1,1,0,0,w)}[angle]
    return struct.pack(">9i",a<<16,b<<16,0,c<<16,d<<16,0,x<<16,y<<16,1<<30)


def enlarged(raw):
    """Turn zero-fill into an initialized section and append a private RW canary."""
    rx,rw,mem,n,count=struct.unpack_from("<5I",raw,80)
    ensure(n==rx+rw and n+4*count==len(raw) and rw<=mem,"PIE probe")
    data=bytearray(raw[:n])+bytes(mem-rw)+bytes([0x5a])*16384+raw[n:]
    struct.pack_into("<III",data,84,mem+16384,mem+16384,rx+mem+16384)
    struct.pack_into("<I",data,12,zlib.crc32(data[16:],zlib.crc32(data[:12])))
    ensure(len(data)>114688,"probe must cross old cap")
    return bytes(data)


def vectors(folder):
    one,two=(p.read_bytes() for p in zsp.vectors("m4-furrykon",folder,2))
    original=one[-ksp.MODEL:]
    fixed=next(b for a,b,c in ksp.spans() if c>b)
    mutable=next(a for a,b,c in ksp.spans() if b>a)
    def changed(index,pos,patch):
        data=bytearray(original)
        data[pos:pos+len(patch)]=patch
        return ksp.assemble([(1,f"bad.{index}".encode()),(2,b"Other"),(3,"其他".encode()),(11,data)],0)
    # Structural faults have recomputed header and body checksums.
    graph=changed(3,fixed,bytes([original[fixed]^1]))
    nan=changed(4,mutable,b"\x01\x7e")
    inf=changed(5,mutable,b"\x00\x7c")
    crc=bytearray(two)
    crc[56]^=1
    struct.pack_into("<I",crc,60,zlib.crc32(crc[:60]))
    digest=bytearray(two)
    digest[24]^=1
    struct.pack_into("<I",digest,60,zlib.crc32(digest[:60]))
    return [one,two,graph,nan,inf,one,bytes(crc),bytes(digest)]


def lang_list(q):
    count,=q.words(0xa02bb3180,1)
    ensure(0<count<=4096,"property table")
    for i in range(0,count,10):
        block=q.words(0xa0294e0c8+i*40,min(count-i,10)*10)
        for j in range(0,len(block)-9,10):
            if block[j]==0x02001b00:
                ptr=menu.ptr(block,j+4)
                ensure(menu.ddr(ptr) and 0<block[j+2]<=36,"language list")
                return q.words(ptr,block[j+2])
    raise ValueError("language descriptor missing")


class Trial(zsp.Trial):
    def stage(self,images,manifest):
        # M5-A baseline uses stock contents and no accelerator fake.
        m2_base.Display.stage(self,images,manifest)
        self.initial_rx=0
        if self.args.case in ("af","af-eject"):
            self.stage_responses(images)
        if self.args.case in (*VIDEO,*EVENTS,"af","help","persist","low","ux-zh","ux-rename") or (self.args.case in BUSY and not self.args.replay):
            self.stage_input(images,manifest["port"])
        if self.args.case=="ux-neutral":
            self.stage_neutral(images,manifest["port"]["slim"])
        # Include every code page in U31 and the PTP page. Keep the data
        # page 0x401ff000 out of this check. Capture anonymous input
        # producers after setup, before the QEMU process can execute.
        pages=(*fw.PAGES,*(fw.v051.PAGES if self.args.profile in fw.WAVE else ()),0x403e6000,0x40d63000,0x40803000,*range(0x401f8000,0x401ff000,4096))
        if self.args.case=="ux-neutral":
            pages=(*pages,0x40ca3000)
        if self.args.profile in fw.v052.UNITS:
            import m4_build, m5a_build
            sites=(*fw.v052.ICONS,*m5a_build.SITES,*(v[0] for v in m4_build.SITES.values()))
            pages=(*pages,*range(0x401f0000,0x401f8000,4096),*(site&~4095 for site in sites))
        self.fixed={page:sha(images["eg"][page-0x40160000:page-0x40160000+4096]) for page in pages}

    def stage_responses(self,images):
        # The disposable triplet below is never passed to a builder.
        from m5a_build import branch
        image=bytearray(images["eg"])
        entry=0x401c9000
        pos=entry-0x40160000
        with tempfile.TemporaryDirectory() as tmp:
            elf=Path(tmp)/"responses.elf"
            src=Path(__file__).with_name("v052_responses.c")
            subprocess.run(["clang-21","--target=aarch64-none-elf","-Oz","-Wall","-Werror",
                            "-ffreestanding","-mgeneral-regs-only","-nostdlib","-fuse-ld=lld",
                            "-I",src.parents[1]/"port-z5ii","-DM5_BUILD=0x05200001u",
                            f"-Wl,-Ttext={entry:#x},--defsym=rx_continue=0x40c9a5e8,-e,initial_rx",
                            src,"-o",elf],check=True)
            subprocess.run(["llvm-objcopy","-O","binary",elf,elf.with_suffix(".bin")],check=True)
            blob=elf.with_suffix(".bin").read_bytes()
            listing=subprocess.check_output(["llvm-nm","--defined-only",elf],text=True).splitlines()
            symbols={name:int(a,16) for a,_,name in (line.split() for line in listing)}
        ensure(len(blob)<=4096 and not any(image[pos:pos+4096]),"anonymous reply space")
        image[pos:pos+len(blob)]=blob
        for site,original,dst in ((0x40c9a5e4,0x129bffe8,"boot_return"),
                                  (0x40c0c2a4,0xd65f03c0,"cold_rx"),
                                  (0x40c9ae24,0xd65f03c0,"unavailable")):
            index=site-0x40160000
            ensure(struct.unpack_from("<I",image,index)[0]==original,"RX continuation")
            struct.pack_into("<I",image,index,branch(site,symbols[dst]))
        self.initial_rx=symbols["initial_rx"]
        print("anonymous synthetic IPU responses",len(blob),sha(blob),flush=True)
        images["eg"]=bytes(image)

    def stage_neutral(self,images,symbols):
        # Sparse jobs, the mask observer and a single RAM reset are confined to this
        # anonymous trial. Never repackage the test image as a plugin.
        image=bytearray(images["eg"])
        entry=0x401fc000
        start=entry-0x40160000
        site=0x40ca3300-0x40160000
        source=0x40e4f488-0x40160000
        ensure(struct.unpack_from("<3I",image,source-4)==(0x940ffc6f,0xaa1503e0,0xaa1603e1),
               "Neutral C120 packer arguments")
        ensure(struct.unpack_from("<3I",image,site-8)==(0x2a0003f3,0x97fffd9e,0xd28adb08),
               "Neutral C120 return site")
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/"fixture.bin"
            subprocess.run(["clang-21","-fuse-ld=lld","--target=aarch64-none-elf","-Oz","-ffreestanding",
                            "-mgeneral-regs-only","-nostdlib",f"-DUX_DELTA={symbols['ux']-symbols['ux_route']}",
                            f"-Wl,-Ttext={entry:#x},--oformat=binary,-e,probe",
                            Path(__file__).with_name("v051_neutral.c"),"-o",path],check=True)
            blob=path.read_bytes()
        ensure(0<len(blob)<=4096 and not any(image[start:start+len(blob)]) and
               struct.unpack_from("<I",blob)[0]==0xf81f0ffe,"Neutral probe space or entry")
        image[start:start+len(blob)]=blob
        ensure(struct.unpack_from("<I",blob,8)[0]==0xf81f0ffe,"Neutral fixture pre-pack entry")
        struct.pack_into("<I",image,source,0x94000000|(((start+8-source)//4)&0x3ffffff))
        struct.pack_into("<I",image,site,0x14000000|(((start-site)//4)&0x3ffffff))
        images["eg"]=bytes(image)
        print("anonymous Neutral submit probe",len(blob),sha(blob),flush=True)

    def stage_input(self,images,port):
        # Anonymous boot-only event source. No controller, GDB writes,
        # guest code replacement or synchronization after start.
        entry=0x401fc000
        image=bytearray(images["eg"])
        start=entry-0x40160000
        delta=port["slim"].get("v050_help",port["slim"]["v050_format"])-port["slim"]["v050_format"]
        ready=port["slim"]["slim"]+160-port["slim"]["v050_format"]
        request=port["slim"]["m3_settings_request"]-port["slim"]["v050_format"]
        case=self.args.case
        event=EVENTS.get(case,0)
        resident=RESIDENT.get(case,(0,))[0]
        startup=case in EARLY or case=="low" or case in BUSY
        symbols=port["slim"]
        defines=[f"-D{key}_DELTA={symbols[name]-symbols['v050_format']}" for key,name in
                 (("POWER","m3_power"),("LOCK","m3_lock"),("UNLOCK","m3_unlock"),
                  ("SAVE","save_slot"),("SELECT","zsp_select"))]
        if self.initial_rx:
            defines.append(f"-DINITIAL_RX={self.initial_rx}")
            if self.args.af_controls:
                for key,offset in (("TOGGLE",port["af"]["af_toggle"]),("LOG",port["subjects"]["diag"]),
                                   ("FLAGS",port["af"]["af_options"])):
                    defines.append(f"-DAF_{key}={offset-symbols['v050_format']}")
        defines+= [f"-DBUSY={BUSY.get(case,0)}",f"-DCJK={int(case=='ux-zh')}",
                    f"-DREJECT_UX={int(case=='ux-rename')}",
                    f"-DPUBLISH_DELTA={symbols['z5_menu_publish']-symbols['v050_format']}"]
        word,=struct.unpack_from("<I",image,start+0x1004)
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/"fixture.bin"
            subprocess.run(["clang-21","-fuse-ld=lld","--target=aarch64-none-elf","-Oz","-ffreestanding",
                            "-mgeneral-regs-only","-nostdlib",f"-DHELP_DELTA={delta}",f"-DREADY_DELTA={ready}",
                            f"-DVIDEO={int(self.args.case in VIDEO)}",
                            f"-DPEER={int(case=='peer')}",f"-DWAKE={int(case in ('wake','start89') or case.endswith('-wake'))}",
                            f"-DDRAIN31={int(case=='drain31')}",
                            *defines,f"-DRESIDENT={resident}",f"-DROW={int(resident==1588)}",
                            f"-DSTARTUP={int(startup)}",f"-DLOW={int(case=='low')}",f"-DPERSIST={int(case=='persist')}",
                            f"-DEVENT={event}",f"-DREQUEST_DELTA={request}",f"-DSTOCK={word:#x}",
                            f"-Wl,-Ttext={entry:#x},--oformat=binary,-e,fixture",
                            Path(__file__).with_name("v050_input.c"),"-o",path],check=True)
            blob=path.read_bytes()
        ensure(0<len(blob)<=4096 and not any(image[start:start+len(blob)]),"fixture space")
        signature=bytes.fromhex("08b38b520803a87200013fd6")
        ensure(image.count(signature,start+4096,start+12288)==1,"anonymous worker exit")
        site=image.index(signature,start+4096,start+12288)+8
        if not startup and case!="ux-rename":
            struct.pack_into("<I",image,site,0x94000000|(((start-site)//4)&0x3ffffff))
        def intercept(va,displaced,slot=64):
            off=va-0x40160000
            ensure(image[off:off+4]==struct.pack("<I",displaced),"test preimage")
            struct.pack_into("<I",image,off,0x14000000|(((start+slot-off)//4)&0x3ffffff))
        if case=="ux-zh":
            for i,(va,word) in enumerate(((0x402e6a04,0xf81d0ff6),(0x402e6a64,0xf81e0ff4),
                                         (0x402e6f10,0xa9be53f5),(0x402e6f60,0xf81e0ff4),
                                         (0x402e6c98,0xf81a0ffc)),1):
                intercept(va,word,i*64)
        if startup:
            intercept(0x403e6fcc,0xf81f0ffe)
        if case in ("persist","ux-rename"):
            intercept(0x402e6f10,0xa9be53f5)
        if resident:
            # Trap before a stock offsets lookup with an extension ID.
            intercept(0x40339568,0xd284a388)
        image[start:start+len(blob)]=blob
        if event:
            # Return only the tagged test event at the original handler.
            # All genuine SysC messages continue at the stock instruction.
            struct.pack_into("<I",image,start+0x1004,0x14000000|((-4096//4)&0x3ffffff))
        images["eg"]=bytes(image)
        print("anonymous event fixture",event,len(blob),sha(blob))

    def check_fixed(self,q):
        for page,digest in self.fixed.items():
            ensure(sha(m5a.mem(q,page,4096))==digest,f"runtime page change {page:#x}")
        print("fixed pages",len(self.fixed),"match pre-boot image")

    def model(self,q,index):
        generation=q.words(self.base+52,1)[0]
        ptr=menu.ptr(q.words(self.base+64,2))
        ensure(self.port+self.meta["rx"]<=ptr<=self.port+self.meta["rx"]+self.meta["rw"]-840 and
               not ptr%4 and q.words(self.base+200,3)==[ksp.MODEL,ksp.MODEL%65536,24],
               "DDR record or chunk span")
        raw=self.files[zsp.SUBJECT.format(index)]
        model=raw[-ksp.MODEL:]
        digest=sha(model)
        record=m5a.mem(q,ptr,24*32+72)
        chunks=b"".join(bytes.fromhex(sha(model[i:i+65536])) for i in range(0,len(model),65536))
        print("guest SD model",index,hex(ptr),digest,"block hashes",sha(chunks),"tail",pool(q))
        ensure(record==chunks+bytes.fromhex(digest+sha(raw[:64]))+struct.pack("<II",index,generation) and
               m5a.mem(q,self.base+72,64)==bytes.fromhex(digest)*2,"live selection or second read")
        ensure(generation and menu.ptr(q.words(self.base+64,2))==ptr and
               q.words(self.base+52,1)==[generation] and pool(q)>=FLOOR,"unstable publication or low Pool 0")

    def finish(self,result,stats,manifest):
        return result

    def controls(self,q,state,expected=0x125b):
        d=int(state["descriptor"],16)
        rows=menu.ptr(q.words(d+16,2))
        events=menu.ptr(q.words(d+24,2))
        table=menu.ptr(q.words(events+3*8,2))
        slider=q.words(rows+3*44+8,1)
        entries=[]
        for i in range(18):
            e=q.words(table+i*32,8)
            if menu.ptr(e)==1015:
                break
            if menu.ptr(e)==0x2dc:
                entries.append(menu.ptr(e,2))
        print("Settings",slider,"? handlers",len(entries),flush=True)
        ensure(slider==[expected] and entries==[self.port+self.meta["slim"]["v050_help"]],"private slider/help")

    def matches(self,state,step):
        if self.args.profile in fw.WAVE and step.page==proof.HELLO:
            ids=[*range(0x7fa0,0x7faa),0x7ff3]
            if state.get("count")!=11 or state.get("rows")!=ids:
                return False
            return proof.matches(dict(state,count=2,first=0,selected=state["first"]+state["selected"]),step,True)
        return super().matches(state,step)

    @staticmethod
    def pc_clean(q):
        dispatch=[menu.ptr(q.words(a+40,2)) for a in (0xa028fbee0,0xa02901280,0xa0290d1c0)]
        panels=[(menu.ptr(q.words(a+16,2)),q.words(a+32,1)[0]&65535)
                for a in (0xa028e3148,0xa028e3198,0xa028e3228,0xa028e3278)]
        print("PC restored",list(map(hex,dispatch)),panels,flush=True)
        ensure(dispatch==[0xa028eb6a0,0xa028ed838,0xa028f3080] and panels==[(0xa028e2898,49)]*4,
               "leaked PC callback or panel")

    def pc_scene(self,q,stats):
        self.stats,self.qmp=stats,q
        ensure(self.key(q,stats,""),"MCU startup")
        def view():
            s=native_menu.page_state(q,True)
            print("PC",s.get("id"),s.get("selected"),s.get("first"),s.get("scroll"),
                  s.get("count"),s.get("depth"),pool(q),flush=True)
            return s
        def press(key):
            self.tap(q,stats,key)
            time.sleep(.42)
            ensure(not self.failed and not stats.first_error and not stats.stops,"PC navigation")
            return view()
        s=view()
        # A transient empty snapshot is not a prompt for another MENU.
        # Wait for a stable preview / tab before retrying a navigation key.
        deadline=time.monotonic()+26
        again=0
        while s.get("id")!=26 and time.monotonic()<deadline:
            if time.monotonic()>=again and (s.get("id")==1590 or
                                            s.get("id")==1 and s.get("selected")==0):
                s=press("menu" if s["id"]==1590 else "right")
                again=time.monotonic()+4
            else:
                time.sleep(.15)
                s=native_menu.page_state(q,True)
        ensure(s.get("id")==26,"photo menu missing")
        print("photo rows",s["rows"],flush=True)
        for _ in range(24):
            ix=s["selected"]+s["first"]
            if ix<len(s["rows"]) and s["rows"][ix]==0x2994: break
            s=press("down")
        ensure(s["rows"][ix]==0x2994,"PC entry missing")
        print("Setup untouched",q.words(proof.ROOT+96*proof.SETUP+24,4),flush=True)
        ensure(q.words(proof.ROOT+96*proof.SETUP+24,4)==[0]*4,"Setup already used")
        s=press("ok")
        if self.args.case=="ux-neutral":
            import v051_menu
            return v051_menu.neutral(self,q,press,s)
        until=time.monotonic()+12
        while time.monotonic()<until and q.words(boot.CTRL+0x7c0,1)!=[27]:
            time.sleep(.12)
        time.sleep(.5)
        receipt=q.words(boot.CTRL+0x7c0,6)
        cur=view()
        print("PC retirement",receipt,cur["rows"],q.words(self.ux,7),q.words(boot.CTRL+0x768,5),flush=True)
        ensure(receipt==[27,0x7d5a,0,1,83,10] and cur["id"]==83 and q.words(self.ux+24,1)==[7] and
               not q.words(self.base+8,1)[0],"PC detached during scene")
        ids=[q.words(0x43c98f98+44*i+24,1)[0] for i in range(53)]
        def hidden():
            return [int.from_bytes(m5a.mem(q,(0xa0340fe00+v-0x27f2)&~3,4),"little")>>
                    ((v-0x27f2)%4*8)&255 for v in ids[11:32]]
        ensure(all(hidden()),"mask removed before exit")
        cur=press("down")
        ensure(cur["id"]==83 and all(hidden()) and q.words(self.ux+24,1)==[7],"live row/mask mismatch")
        s=press("left")
        for _ in range(3):
            if s.get("id")==proof.PREVIEW: break
            s=press("menu")
        ensure(s.get("id")==proof.PREVIEW,"no safe root")
        self.pc_masks=hidden

    def navigate(self,q,stats):
        if self.args.profile in fw.WAVE:
            import v051_menu
            return v051_menu.navigate(self,q,stats,pool)
        self.stats,self.qmp=stats,q
        ensure(self.key(q,stats,""),"MCU startup")
        plan=self.plan[:12] if self.args.case=="strict" else self.plan
        if self.args.case=="help":
            plan=self.plan[:15]+[proof.Step("help-row","up",proof.HELLO,2,0),
                                 proof.Step("help-refresh","ok",proof.HELLO,2,0)]
        if self.args.case=="slider":
            plan=self.plan[:15]+[proof.Step("slider-on","ok",proof.HELLO,3,0),
                                 proof.Step("slider-off","ok",proof.HELLO,3,0)]
        if self.args.case in RESIDENT:
            plan=plan[:11 if RESIDENT[self.args.case][0]==proof.MAIN else 13]
        back=[proof.Step(name,key,page,row,0) for name,key,page,row in
                        (("leave","left",proof.MAIN,0),("back","left",proof.SETUP,0),
                         ("tabs2","menu",proof.TABS,4),("clear","menu",proof.PREVIEW,0))]
        if self.args.case in RESIDENT and RESIDENT[self.args.case][0]==proof.MAIN:
            back=back[1:]
        for step in plan+back:
            if step.key:
                self.tap(q,stats,step.key)
                ensure(not self.failed,self.failed)
                time.sleep(.35)
            deadline=time.monotonic()+25
            again=time.monotonic()+4
            while True:
                state=native_menu.page_state(q,True)
                if step.page==proof.SETUP and state.get("id")==proof.SETUP:
                    # The historical proof matcher expects 40 stock rows +
                    # Fenestra. Check the additional Language row explicitly.
                    if self.language:
                        if state.get("count")!=42 or state.get("rows",[])[:3]!=[0x7ffe,14140,14771]:
                            if time.monotonic()>=deadline:
                                raise ValueError(("missing Language row",state))
                            time.sleep(.1)
                            continue
                        state=dict(state,count=41)
                if self.matches(state,step):
                    break
                if step.name=="photo" and state.get("id")==proof.PREVIEW and time.monotonic()>=again:
                    self.tap(q,stats,"menu")
                    again=time.monotonic()+4
                # The first Settings paint may consume a DOWN while the page
                # is settling. Retry only unchanged navigation. Never repeat OK.
                if (step.key=="down" and step.page==proof.HELLO and state.get("id")==proof.HELLO
                        and state["selected"]+state["first"]==step.row-1 and time.monotonic()>=again):
                    print("unchanged Settings row",step.row-1,flush=True)
                    self.tap(q,stats,"down")
                    ensure(not self.failed,self.failed)
                    again=time.monotonic()+4
                if (step.name=="settings" and step.key=="right" and state.get("id")==proof.MAIN
                        and not state["ui"]["hello_enter"] and time.monotonic()>=again):
                    self.tap(q,stats,"right")
                    again=time.monotonic()+4
                again=self.retry_stock_tab(q,stats,step,state,again)
                if time.monotonic()>=deadline or stats.first_error or stats.stops:
                    raise ValueError((step,state))
                time.sleep(.12)
            print(step.name,state["id"],state["selected"],pool(q),
                  hex(menu.ptr(q.words(proof.ROOT+96*proof.SETUP+80,2))),flush=True)
            if self.args.case in RESIDENT and step is plan[-1]:
                page,event=RESIDENT[self.args.case]
                end=time.monotonic()+12
                while time.monotonic()<end and not q.words(boot.CTRL+0x7c0,1)[0]:
                    time.sleep(.05)
                receipt=q.words(boot.CTRL+0x7c0,6)
                current=native_menu.page_state(q,True)
                print("resident retirement",receipt,"current",current.get("id"),"row",current.get("selected"))
                ensure(receipt==[event,0x7d5a,0,1,page,10] and current.get("id")==page and
                       not stats.first_error and not stats.stops,"extension lookup or current page")
                ensure(all(q.words(boot.CTRL+off,2)==[0,0] for off in fw.SLOTS.values()),
                       "live route on retired page")
            if step.name=="settings":
                self.controls(q,state)
                if self.args.case=="help":
                    title=self.native_text(0x7fa2)
                    print("before selecting row 3",repr(title),q.words(self.base+148,1),flush=True)
                    ensure(title=="Safe Mode help (?)" and q.words(self.base+148,1)==[0],"initial help text")
            if step.name in ("slider-on","slider-off"):
                enabled=step.name=="slider-on"
                title="Safe Mode: "+("ON" if enabled else "OFF")
                end=time.monotonic()+6
                while time.monotonic()<end and self.native_text(0x7fa3)!=title:
                    time.sleep(.12)
                label=self.native_text(0x7fa3)
                print("native slider",label,flush=True)
                ensure(label==title,"unrefreshed slider text")
                self.controls(q,state,0x1259 if enabled else 0x125b)
            if step.name=="safe" and self.args.case=="help":
                end=time.monotonic()+8
                while time.monotonic()<end and q.words(boot.CTRL+0x7c0,1)!=[2]:
                    time.sleep(.05)
                ensure(q.words(boot.CTRL+0x7c0,1)==[2] and q.words(self.base+148,1)==[1],"help dispatch")
                print("Settings 0x02DC handler invoked once",flush=True)
            if step.name=="help-refresh":
                title=self.native_text(0x7fa2)
                print("native help",title,flush=True)
                ensure(title=="SAFE.FLG blocks startup","native help label")
            if step.name=="subjects":
                time.sleep(.7)
                titles=[self.native_text(0x7fa0+i) for i in range(3)]
                print("catalogue",titles,flush=True)
                ensure("Suit 1" in titles[1] and "Suit 2" in titles[2],"subject names")
                if self.args.case=="stale":
                    self.damage()
            if step.name=="select":
                log=self.port+self.meta["subjects"]["diag"]
                time.sleep(.5)
                deadline=time.monotonic()+55
                while time.monotonic()<deadline:
                    values=q.words(log,22)
                    if not values[2]:
                        break
                    time.sleep(.025)
                print("selection",values,flush=True)
                if self.args.case=="stale":
                    ensure(values[1]==1 and values[3] and values[5]==1,"previous selection lost")
                    self.model(q,1)
                else:
                    ensure(values[1:7]==[2,0,0,0,2,1],"selection or saved KAC1")
                    self.model(q,2)
        time.sleep(1.5)
        for page in (proof.SETUP,proof.MAIN,proof.HELLO):
            p=q.words(proof.ROOT+96*page,24)
            print("after GUI",page,hex(menu.ptr(p,6)),hex(menu.ptr(p,8)),hex(menu.ptr(p,20)),flush=True)

    def survey(self,q,stats,ticks):
        case=self.args.case
        deadline=time.monotonic()+105
        self.meta=self.manifest["port"]
        prod=self.args.profile in fw.UNITS
        last=None
        while time.monotonic()<deadline and not stats.first_error:
            state=boot.collect(q)
            if prod and state.get("control",{}).get("gate")==42:
                descriptors=tuple(menu.ptr(q.words(proof.ROOT+96*page+80,2))
                                  for page in (proof.SETUP,proof.MAIN,proof.HELLO))
                if last!=descriptors:
                    print("descriptors",tuple(hex(n) for n in descriptors),
                          "ui",q.words(boot.CTRL+1536,4),"shell",stats.shell,flush=True)
                    last=descriptors
            if stats.shell:
                if case in EARLY and q.words(boot.CTRL+0x7c0,1)[0]:
                    break
                if not prod or "port" not in state or state["control"]["result"]:
                    break
                self.port=int(state["port"]["port"],16)
                self.base=self.port+self.meta["slim"]["slim"]
                if q.words(self.base+160,1)[0]:
                    break
            time.sleep(.12)
        state=boot.collect(q)
        print("settled",state.get("control"),pool(q),"shell",stats.shell,"exceptions",stats.first_error,flush=True)
        if stats.first_error:
            print("fault",stats.first_error,[q.pc(i) for i in range(3)],flush=True)
            raise ValueError("guest fault before publication")
        if case in ("no-card","safe","corrupt"):
            ensure("port" not in state,"unexpected Port")
            self.check_fixed(q)
            return []
        if case in EARLY:
            receipt=q.words(boot.CTRL+0x7c0,5)
            for _ in range(3):
                time.sleep(.3)
                ui=q.words(boot.CTRL+0x600,4)
                stop=q.words(boot.CTRL+0x6a8,1)
                print("before publication",receipt,"ui",ui,"stop",stop)
                ensure(receipt==[EARLY[case],0x7d5a,4,0,1] and ui[1]==4 and stop==[2],
                       "shutdown at the last GUI lock")
                ensure(all(q.words(boot.CTRL+off,2)==[0,0] for off in fw.SLOTS.values()) and
                       menu.ptr(q.words(proof.ROOT+96*proof.SETUP+80,2))==0xa028cdbc0 and
                       all(q.words(proof.ROOT+96*p,24)==[0]*24 for p in (proof.MAIN,proof.HELLO)),
                       "menu resurrection")
            self.check_fixed(q)
            return []
        if case in BUSY and not self.args.replay:
            count=q.words(boot.CTRL+0x7c0,1)[0]
            print("FX_BUSY",count,state.get("control"),state.get("port"),q.words(boot.CTRL+0x7c4,1))
            ensure(count==BUSY[case] and q.words(boot.CTRL+0x7c4,1)==[0],"UX route during BUSY")
            if case=="busy":
                if self.args.profile in fw.WAVE:
                    self.pc_clean(q)
                    ensure(q.words(boot.CTRL+0x768,4)==[0]*4 and q.words(boot.CTRL+0x7c4,1)==[0],
                           "UX exposed during failed publication")
                ensure(state["control"]["result"]==5 and not state["port"]["fault"] and
                       menu.ptr(q.words(proof.ROOT+96*proof.SETUP+80,2))==0xa028cdbc0,
                       "busy-only early exit")
                self.check_fixed(q)
                return []
        ensure(state["control"]["gate"]==42 and not state["port"]["fault"],"boot gate")
        port=int(state["port"]["port"],16)
        meta=self.manifest["port"]
        mem=q.words(port+meta["pools_offset"],8)
        expected=3 if case in ("plugins","mixed") else 1 if case in ("short","invalid","probe") else 0
        print("Pool 0",mem,"tail",pool(q),"prepared",state["port"]["prepared"],flush=True)
        ensure(state["port"]["seen"]==state["port"]["prepared"]==expected and mem[1]==mem[3],"WLM or Heap")
        if not prod:
            diag=q.words(port+meta["full_offsets"]["z5_full_diag"],15)
            admission=q.words(port+meta["subjects"]["admission"],8)
            print("12U controls",diag,admission,flush=True)
            ensure(diag[0]==(3 if case=="vnvm" else 1),"baseline VNVM activation")
            if case=="plugins":
                ensure(admission[2]==FLOOR and admission[4]>0,"baseline VNVM admission")
            return []
        self.check_fixed(q)
        starts=q.words(port+meta["launch_offset"],12)
        print("M3 launches",starts,"read-only v5 startup",q.words(boot.CTRL+0x690,3))
        ensure(q.words(port+meta["sd_log_offset"],2)==[0,0] and
               self.manifest["sd_modules"]["boot_marker"] is None,"legacy marker in v5")
        if case=="low":
            power=q.words(port+meta["slim"]["m3_power"]+152,1)
            marker=q.words(port+meta["sd_log_offset"],5)
            print("3% charge, floor 20%, refusals",power,"boot",marker)
            ensure(marker==[0]*5,
                   "low-battery startup mutation")
        rejected=q.words(port+meta["rejected_offset"],4)
        if case in ("short","mixed","invalid","probe"):
            print("WLM",case,"sessions",state.get("sessions"),"rejected",rejected)
            ensure(rejected[0]==(6 if case=="invalid" else 0),"invalid module isolation")
            if case=="mixed":
                ensure(starts[3] in (5,6) and starts[9] in (5,6),"mixed layout")
        self.language=bool(q.words(self.base+12,1)[0])
        mapping=fw.memory(self.files[card.BOOT],self.files[card.PORT])
        mapping_rx=mapping["port"]["rx"]
        ranges=[]
        for name,layout in mapping.items():
            lo=int(state["port"][name],16)
            hi=lo+layout["mapped"]
            print("DDR",name,hex(lo),hex(hi),layout["mapped"],flush=True)
            ensure(menu.ddr(lo) and not lo%4096 and menu.ddr(hi-8) and
                   q.words(lo,1) and len(q.words(hi-8,2))==2,"PIE range")
            ranges.append((lo,hi))
        ensure(ranges[0][1]<=ranges[1][0] or ranges[1][1]<=ranges[0][0],"PIE overlap")
        if case=="Q3-format":
            while time.monotonic()<deadline and q.words(boot.CTRL+0x79c,1)!=[1]:
                time.sleep(.15)
            result=q.words(boot.CTRL+0x780,8)
            diag=q.words(port+meta["full_offsets"]["z5_full_diag"],15)
            print("format",result,diag,flush=True)
            ensure(result==[0,0x04320080,42,1]*2 and diag[12:]==[2,0,9],"format twice")
        if case in VIDEO:
            end=time.monotonic()+10
            while time.monotonic()<end and not q.words(boot.CTRL+0x7c0,1)[0]:
                time.sleep(.1)
            result=q.words(boot.CTRL+0x7c0,13)
            raw=struct.pack("<9I",*result[4:])
            print("C120 40CF22F8 through 40CF23A0",result[:4],raw.hex(),flush=True)
            ensure(result[0]==1 and raw==matrix(VIDEO[case],3840,2160),"original BL or stock epilogue")
        s=q.words(self.base,54)
        ensure(s[34]==(0x94f0 if self.args.profile in (fw.DEV,fw.v051.DEV,fw.v052.DEV) else 0),"PTP lookup/check")
        log=q.words(port+meta["subjects"]["diag"],22)
        print("runtime",s[:16],s[34:],"ZSP",log,flush=True)
        ensure(s[35:37]==[0x125b,0x1259] and s[40] and min(mem[2],s[40],pool(q))>=FLOOR,"slider or floor")
        if case in ("af","af-busy","af-eject"):
            owner=menu.ptr(q.words(boot.CTRL+0x780,2))
            ensure(0xa1702b000<=owner<0xa17b2a000,"missing AF observer")
            probe=port+meta["af"]["af_probe"]
            counters=q.words(probe,34)
            diag=q.words(owner+0x3880,43)
            print("AF owner",hex(owner),"stage free",log[7],"BHP1",counters,
                  "handshake",diag,"ready",q.words(0xa02fbaf64,1),"reset",q.words(0x15d80084,1),
                  "boot",q.words(0xa03057e18,1),q.words(0xa02fbd820,1),q.words(0xa028139f4,1),flush=True)
            if case=="af-busy":
                ensure(log[:6]==[1,0,0,17,0,0] and log[7]>FLOOR and log[9]==0 and
                       not any(counters[1:]) and not any(diag) and not q.words(0xa02fbaf64,1)[0]&255,
                       "unavailable IPU must leave stock untouched")
                print("PASS real P0 with no accelerator replies, staged and refused safely")
                return []
            print("synthetic responses",q.words(boot.CTRL+0x900,4),flush=True)
            ensure(log[:6]==[1,1,0,0,0,1] and log[7]>7864320 and log[9]==0,
                   "V4.1 card not applied through the IPU handshake")
            ensure(counters[0]%2==0 and counters[1:3]==[1,1] and diag[2]==4 and diag[16]==1,
                   "missing BHP1 generation or RX5")
            if self.files[zsp.SUBJECT.format(1)][:4]==b"ZSP2":
                ensure(diag[41]==0x2ad63642,"model readback CRC")
        if case=="expanded":
            rx,_,rw=struct.unpack_from("<III",self.files[card.PORT],80)
            ensure(m5a.mem(q,port+rx+rw-16384,16384)==bytes([0x5a])*16384,"expanded RW canary")
        if case in ANGLES:
            angle=ANGLES[case]
            ensure(s[4]==angle and s[12]==1+int(case in VIDEO) and m5a.mem(q,self.base+164,36)==matrix(angle,1920,1080),"tkhd")
        else:
            ensure(s[4]==0xffffffff and not s[12],"disabled orientation")
        langs=lang_list(q)
        print("languages",langs,flush=True)
        mapping=q.words(0x429a9604,58)
        valid=sorted(set(range(36))-{14,21,25,31,32,33,34})
        ensure(mapping[::2]==valid and sorted(mapping[1::2])==list(range(29)),"C120 language resources")
        if s[3]:
            ensure(s[6:8]==[29,1] and langs==list(range(36)),"language getter/list")
        else:
            ensure(s[6:8]==[0,0],"disabled language")
        pointers={k:menu.ptr(q.words(boot.CTRL+off,2)) for k,off in fw.SLOTS.items()}
        print("route slots",{k:hex(v) for k,v in pointers.items()})
        # AArch64 code is word-aligned. The slot itself is eight-byte aligned.
        ensure(port<=pointers["text"]<port+mapping_rx and not pointers["text"]%4,
               "text slot outside Port RX")
        for key,symbol,enabled in (("flag_get","v050_language",self.language),
                    ("tkhd","v050_copy",case in ANGLES),("format","v050_format",True),
                    ("format_mbr","v050_format_mbr",True)):
            ensure(pointers[key]==(port+meta["slim"][symbol] if enabled else 0),key+" route")
        if case in ("zsp","stale","eject","s02","rich"):
            index=2 if case=="s02" or self.args.replay else 1
            ensure(log[0:6]==[1,index,0,0,0,1],"cold subject")
            self.model(q,index)
            if case=="zsp":
                ensure(log[9:17]==[0,0,12,13,13,14,5,6],"damaged subject admitted")
            if case in ("zsp","stale") and not self.args.replay:
                self.navigate(q,stats)
        if case=="bad-key":
            ensure(log[:7]==[1,0,0,15,0,0,0] and log[9:11]==[0,0] and
                   q.words(self.base+64,2)==[0,0],"valid KAC1 with wrong slot key")
        if case=="strict":
            ensure(log[9:11]==[0,18],"strict policy")
            self.navigate(q,stats)
        if self.args.profile in fw.WAVE:
            self.ux=port+meta["slim"]["ux"]
            status=q.words(self.ux,7)
            print("Wave 1",status,flush=True)
            want=15 if (case=="ux" and self.args.replay) or case=="ux-eject" else 4 if case=="ux-neutral" else 2 if case in ("pc-eject","busy","busy-short",*UX_ERRORS) else 0
            route=port+meta["slim"]["ux_route"]
            ensure(status[0]==want and status[6]==7 and status[3]==int(bool(want&4))
                   and status[2]==(2 if case=="ux-bad-lut" else 0)
                   and all(menu.ptr(q.words(boot.CTRL+off,2))==route for off in (0x768,0x770))
                   and q.words(boot.CTRL+0x778,1)==[0],"UX intent, routes or native scene registration")
            if case=="ux-eject":
                buf=m5a.mem(q,self.ux+64,796)[:794]
                ensure(buf==self.files["FENESTRA/PHOTO.2A"][12:],"SD LUT differs from active 794 B slot")
                print("active LUT bytes",len(buf),sha(buf))
            if case=="ux-zh":
                lang=q.words(0xa03058e28,1)
                print("native Chinese bank",lang,q.words(boot.CTRL+0x7c0,1),flush=True)
                ensure(lang==[8] and q.words(boot.CTRL+0x7c0,1)==[1],"Chinese property")
            if case=="ux-neutral":
                self.pc_scene(q,stats)
            if case in (*UX_SETTINGS,"plugins") and not self.args.replay:
                self.navigate(q,stats)
                if case=="ux-rename":
                    calls=q.words(boot.CTRL+0x7c4,1)
                    print("rejected UX.TM1 -> UX.CFG",calls,flush=True)
                    ensure(calls==[1],"missing UX.TM1 fallback or duplicate selection")
        if case in ("help","slider"):
            self.navigate(q,stats)
        if case in OBSERVE:
            if self.args.profile in (fw.DEV,fw.v051.DEV,fw.v052.DEV):
                ensure(log[4] and not log[5],"observe mode")
            else:
                ensure(log[0]==1 and not log[4],"Dev marker affected Release")
        if case=="vnvm":
            features=q.words(port+meta["full_offsets"]["z5_full_diag"],1)
            ensure(features==[1],"VNVM marker affected Release")
        if case in ("persist","lost32"):
            end=time.monotonic()+100
            while time.monotonic()<end:
                receipt=q.words(boot.CTRL+0x7c0,7)
                latest=q.words(port+meta["subjects"]["diag"],8)
                if receipt[0] and not latest[2]:
                    break
                time.sleep(.1)
            recovery=q.words(self.base+216,5)
            print("persistence and format window",receipt,"counts",recovery,"log",latest)
            if case=="persist":
                ensure(receipt[:2]==[4096,13] and recovery[2:4]==[12,0] and latest[6]==1,
                       "12 failed renames and retry")
            else:
                ensure(receipt[:5]==[31,0x7d5a,0,0,2] and 15000<=receipt[5]<20000 and
                       receipt[6]==1 and recovery[1]==1 and latest[1:7]==[2,0,0,0,2,1] and
                       q.words(boot.CTRL+0x6d8,1)==[0],"lost event 32")
                self.model(q,2)
        if case=="peer":
            end=time.monotonic()+75
            while time.monotonic()<end and q.words(boot.CTRL+0x7c0,1)!=[27]:
                time.sleep(.1)
            time.sleep(2)
            last=q.words(self.base,16)
            ctrl=q.words(boot.CTRL+0x6a0,12)
            print("peer event",q.words(boot.CTRL+0x7c0,4),"state",last,"ctrl",ctrl,
                  "setup",hex(menu.ptr(q.words(proof.ROOT+96*proof.SETUP+80,2))),flush=True)
            ensure(q.words(boot.CTRL+0x7c0,4)==[27,0x7d5a,0,0] and ctrl[0]==0 and ctrl[1]==1 and
                   ctrl[3]==ctrl[10] and ctrl[3]>>16>=1 and q.words(self.base+216,1)[0]>=1 and
                   last[1:3]==[1,0] and
                   all(menu.ptr(q.words(boot.CTRL+off,2))==pointers[k] for k,off in fw.SLOTS.items()),
                   "unrelated slot retired a live session")
        if case=="pc-eject":
            self.pc_scene(q,stats)
        elif case in RESIDENT:
            self.navigate(q,stats)
        if case not in ("af-eject","shutdown","drain31","eject","wake","generation",*RESIDENT):
            self.check_fixed(q)
            return []
        end=time.monotonic()+60
        while time.monotonic()<end and q.words(self.base+8,1)!=[1] and not stats.first_error:
            time.sleep(.1)
        print("drain",q.words(self.base,16),"event",q.words(boot.CTRL+0x7c0,4),
              "ctrl",q.words(boot.CTRL+0x6a0,12),"early",q.words(port+meta["sd_log_offset"],4))
        if case=="drain31":
            drained=(q.words(boot.CTRL+0x7d0,1),q.words(boot.CTRL+0x6d8,1),q.words(self.base+220,1))
            print("shutdown during lost 32",drained)
            ensure(drained==([2],[0],[1]),"format window not drained on shutdown")
        if case=="generation":
            ctrl=q.words(boot.CTRL+0x6a0,12)
            ensure((ctrl[3]^ctrl[10])&0xffff and q.words(self.base+232,1)==[1] and
                   state["control"]["gate"]==42,"live owner generation")
        ensure(q.words(self.base+8,1)==[1] and q.words(boot.CTRL+0x7c0,1)==[EVENTS[case]],
               "missing retirement")
        ensure(q.words(boot.CTRL+0x7c8,2)==[int(case in ("shutdown","drain31")),int(case!="generation")],
               "settings request or synchronous slot revocation")
        ensure(all(q.words(boot.CTRL+off,2)==[0,0] for off in fw.SLOTS.values()) and
               q.words(self.base+64,2)==[0,0],"routes or selection still published")
        if self.args.profile in fw.WAVE:
            slots=q.words(boot.CTRL+0x768,5)
            print("retired UX",q.words(self.ux,7),"routes",slots)
            self.pc_clean(q)
            if case=="pc-eject":
                ensure(not any(self.pc_masks()),"PC mask leak")
            ensure(slots[:2]==[0,0] and menu.ptr(slots[2:4])==route and not slots[4]
                   and q.words(self.ux,2)==[0,0],"retained override or lost 2A cleanup")
        ensure(q.words(port+meta["sd_log_offset"]+8,2)==[int(EVENTS[case]==8),0],"shutdown drain")
        self.check_fixed(q)
        for page in (proof.MAIN,proof.HELLO):
            ensure(q.words(proof.ROOT+96*page,24)==[0]*24,"extension page still published")
        ensure(menu.ptr(q.words(proof.ROOT+96*proof.SETUP+80,2))==0xa028cdbc0,"Setup root")
        after=lang_list(q)
        print("post-rollback languages",after,flush=True)
        ensure(after==[29],"stock language list not restored")
        ensure(q.words(boot.CTRL+0x6a8,1)==[2 if EVENTS[case]==8 else 0] and
               q.words(boot.CTRL+0x6b0,6)==[0]*6,"hooks not disarmed")
        retired=q.words(port+meta["subjects"]["diag"],7)
        ensure(retired[1]==0 and retired[4],"active slot after drain")
        if case=="af-eject":
            checks=q.words(owner+0x3880,43)
            print("eject diagnostics",checks,"owner",q.words(owner+0x2850,12),
                  "BHP",q.words(probe,4),"event",q.words(boot.CTRL+0x900,4),
                  "ready",q.words(0xa02fbaf64,1),"reset",q.words(0x15d80084,1),
                  "retired",retired,"queues",q.words(owner+0x300,20),flush=True)
            if self.args.af_controls:
                rows=[q.words(boot.CTRL+0x960+i*24,6) for i in range(4)]
                print("AF.CFG switch records",rows,flush=True)
                ensure(rows==[[0,n+1,int(n==0),0x31504842,int(n!=0),opts]
                             for n,opts in enumerate((2,3,1,3))],"switch persistence")
            ensure(checks[15:17]==[1,3 if self.args.af_controls else 1] and checks[2]==4 and not checks[27]&1 and
                   not q.words(probe+8,1)[0] and not q.words(owner+0x2850+4,1)[0]&0xc0000000,
                   "incomplete IPU/AF/wolf rollback")
        print("after retirement",pool(q),q.words(boot.CTRL+0x680,2),q.words(port+meta["subjects"]["diag"],7),flush=True)
        return []


def ux_foreign(case):
    return {"UX.TM"+suffix:b"foreign-"+suffix.encode() for suffix in ("P123456789" if case=="ux-full" else "P")}


def ux_cfg(image,case="ux"):
    expected={} if case=="ux-neutral" else ux_foreign(case)
    temps={}
    with image.open("rb") as f:
        f.seek(card.START*512+m2_exfat.HEAP+3*m2_exfat.CLUSTER)
        directory=f.read(m2_exfat.CLUSTER)
        found=[]
        for pos in range(0,len(directory),32):
            if not directory[pos]:
                break
            if directory[pos]!=0x85:
                continue
            entry=directory[pos:pos+96]
            name=entry[66:66+2*entry[35]].decode("utf-16le")
            if name.startswith("UX.TM"):
                cluster,size=struct.unpack_from("<IQ",entry,52)
                ensure(name in expected and name not in temps and cluster>=2 and size==len(expected[name]),
                       "unexpected temp name, size or duplicate")
                f.seek(card.START*512+m2_exfat.HEAP+(cluster-2)*m2_exfat.CLUSTER)
                temps[name]=f.read(size)
            if name=="UX.CFG":
                cluster,size=struct.unpack_from("<IQ",entry,52)
                ensure(cluster>=2 and size==16,"UX card directory")
                f.seek(card.START*512+m2_exfat.HEAP+(cluster-2)*m2_exfat.CLUSTER)
                found.append(f.read(size))
    ensure(temps==expected,"foreign temp changed")
    head=struct.pack("<4sII",b"UX51",1,0 if case=="ux-neutral" else 2 if case in UX_ERRORS else 15)
    print("exFAT UX.CFG",found,"preserved",sorted(temps))
    ensure(found==[head+struct.pack("<I",zlib.crc32(head))],"UX.CFG readback")


def run(args,volume):
    args.replay=bool(volume)
    args.m1_profile=args.profile
    args.mode,args.seconds,args.settle="full",60,4
    args.observe=args.menu=args.ui_fixture=args.gui_shim=args.blank_nand=args.debug=False
    args.single=args.abstract_sockets=args.no_accel=True
    args.extra,args.hold_ms,args.scratch=0,240,tempfile.gettempdir()
    args.out=Path(tempfile.mkdtemp(prefix="trial-"))
    root=args.m1_build=args.build_dir/args.profile
    if args.case=="strict":
        root=args.m1_build=args.build_dir/"strict"/args.profile
    manifest=json.loads((root/"manifest.json").read_bytes())
    ensure(manifest["hardware_target"] is False and manifest["m1_profile"]==args.profile,"profile")
    files={k:(root/k).read_bytes() for k in (card.FRAG,card.RECIPE,card.BOOT,card.PORT)}
    if args.case in ("plugins","mixed","invalid","short"):
        for name in ((card.HELLO,hardening.DEMO) if args.case in ("plugins","mixed") else (card.HELLO,)):
            files[name]=(root/name).read_bytes()
    for k,v in files.items():
        ensure(sha(v)==manifest["files"][k]["sha256"],k)
    case=args.case
    print("inputs",args.profile,case,sha(files[card.FRAG]),sha(files[card.PORT]),flush=True)
    if case in ("af","af-busy","af-eject"):
        ensure(args.profile in fw.v052.UNITS,"requires v052")
        folder=args.subject_dir or args.build_dir/"v052-tests/cards/ZSP2"
        for path in sorted(folder.rglob("*")):
            if path.is_file():
                key=path.relative_to(folder).as_posix()
                ensure(key in ("FURRYKON/AF.CFG","FENESTRA/SUBJECT/S01.ZSP",
                               "FENESTRA/SUBJECT/S01.RNK","FENESTRA/SUBJECT/S01.CRC"),"card input")
                files[key]=path.read_bytes()
        ensure("FURRYKON/AF.CFG" in files and zsp.SUBJECT.format(1) in files,"missing subject")
    if case=="short":
        files[hardening.SHORT]=files.pop(card.HELLO)
    if case=="mixed":
        legacy=bytearray(files[hardening.DEMO])
        ensure(files[card.HELLO][8]==legacy[8]==3,"v3 fixture")
        struct.pack_into("<I",legacy,8,2)
        struct.pack_into("<II",legacy,120,0,0)
        files[hardening.DEMO]=bytes(legacy)
    if case=="invalid":
        hello=files.pop(card.HELLO)
        for i,pair in enumerate(((28672,8192),(32768,0),(32769,8192),(32768,8193),
                                 (0xffffffff,8192),(32768,8388608+4096))):
            bad=bytearray(hello)
            struct.pack_into("<II",bad,120,*pair)
            files[f"FENESTRA/bad{i}.wlm"]=bytes(bad)
        files[card.HELLO]=hello
    if case=="probe":
        probe="FENESTRA/m3_probe.wlm"
        fixture,_=hardening.load(args.m3_fixture,[probe])
        files[probe]=fixture[probe]
        files[hardening.CHECK]=b"old-longer-than-M3RW"
    if case in ANGLES:
        files["FENESTRA/VORIENT.CFG"]=str(ANGLES[case]).encode()
    if case in ("zsp","fault","shutdown","stale","eject","peer","wake","Q3-format","ux-zh"):
        lang=struct.pack("<4sII",b"LANG",1,4)
        value=struct.pack("<I",26)
        files["FENESTRA/LANG.CFG"]=lang+struct.pack("<I",zlib.crc32(lang+value))+value
    elif case=="bad-config":
        files["FENESTRA/LANG.CFG"]=bytes(20)
        files["FENESTRA/VORIENT.CFG"]=b"91"
    if case in ("zsp","s02","stale","eject","strict","rich","bad-key","persist","lost32"):
        samples=([p.read_bytes() for p in zsp.vectors(m5a.PROFILE,args.out,2)]
                 if case=="rich" else vectors(args.out))
        for i,v in enumerate(samples if case=="zsp" else samples[:2],1):
            files[zsp.SUBJECT.format(i)]=v
        if case!="strict":
            chosen=2 if case=="s02" or args.replay else 1
            key_slot=2 if case=="bad-key" else chosen
            files[ksp.CFG]=ksp.marker(chosen,bytes.fromhex(sha(samples[key_slot-1][:64])))
    if case=="persist":
        files["FURRYKON/ACTIVE.TMP"]=b"preserve"
    if case in UX_SETTINGS:
        files.update({"FENESTRA/"+k:v for k,v in ux_foreign(case).items()})
    if case in ("ux","ux-eject","ux-bad-lut","ux-zh","ux-neutral"):
        table=struct.pack("<397H",0,*([0]*201),*list(range(65))*3)
        crc=zlib.crc32(table)^int(case=="ux-bad-lut")
        files["FENESTRA/PHOTO.2A"]=struct.pack("<4sII",b"2A51",len(table),crc)+table
        if case not in ("ux","ux-zh"):
            head=struct.pack("<4sII",b"UX51",1,4 if case in ("ux-bad-lut","ux-neutral") else 15)
            files["FENESTRA/UX.CFG"]=head+struct.pack("<I",zlib.crc32(head))
    if case in ("pc-eject","busy","busy-short",*UX_ERRORS) and args.profile in fw.WAVE:
        head=struct.pack("<4sII",b"UX51",1,2)
        files["FENESTRA/UX.CFG"]=head+struct.pack("<I",zlib.crc32(head))
    if case=="ux-invalid":
        files["FENESTRA/UX.CFG"]=b"UX51"+bytes(12)
    if case=="expanded":
        files[card.PORT]=enlarged(files[card.PORT])
        print("expanded",fw.memory(files[card.BOOT],files[card.PORT]),flush=True)
    if case=="corrupt":
        files[card.PORT]=enlarged(files[card.PORT])[:-1]
    marker={"safe":"SAFE.FLG","crash":"FENESTRA/B_D6280B.FLG","observe":"FURRYKON/OBSERVE.FLG",
            "observe-long":"FURRYKON/OBSERVE.FLAG","observe-alias":"FURRYKON/OBSERVE.FLA",
            "vnvm":"FENESTRA/VNVM.ON"}.get(case)
    if marker:
        files[marker]=b"1"
    if case=="stale-zero":
        files["FENESTRA/B_D6280B.FLG"]=b""
    if args.profile==m5a.PROFILE and case=="plugins":
        files["FENESTRA/VNVM.ON"]=b"1"
    args.m2_inputs=lambda _:dict(files)
    args.fk_digest=sha(files[card.PORT])
    trial=Trial(args,manifest,files)
    if case=="no-card":
        args.mode="no-card"
        args.seconds=30
    extra=hardening.Volume(args.out,case=="short")
    def mount(tmp,volumes,mode):
        if case in ("short","probe"):
            return extra.mount(tmp,volumes,mode)
        if args.replay:
            disk,extents=volume["card"]
            ensure(disk.stat().st_ino==volume["inode"],"same exFAT image")
            if case=="ux":
                ux_cfg(disk)
            elif case=="zsp":
                ensure(zsp.read_cfg(disk)=={"ACTIVE.CFG":volumes[ksp.CFG]},"cold KAC1")
        else:
            disk,extents=m2_exfat.make(args.out,volumes,"full")
        if case in ("busy",*UX_SETTINGS):
            volume["card"]=disk,extents
            volume["inode"]=disk.stat().st_ino
            print("same image",volume["inode"],"cold" if args.replay else "initial",flush=True)
        if case in ("persist","lost32"):
            volumes.pop(ksp.CFG)
        if case=="zsp":
            volume["card"]=disk,extents
            volume["inode"]=disk.stat().st_ino
            volumes.pop(ksp.CFG)
            card.verify_data(disk,extents,volumes)
            print("same image",volume["inode"],"cold" if args.replay else "switch",flush=True)
        def damage():
            name=zsp.SUBJECT.format(2)
            raw=volumes[name]
            changed=raw[:-1]+bytes([raw[-1]^1])
            with disk.open("r+b",buffering=0) as f:
                f.seek(extents[name][0]*512+len(raw)-1)
                ensure(f.write(changed[-1:])==1,"test card corruption")
            volumes[name]=changed
        trial.damage=damage
        return disk,extents
    d=boot.run(args,display=trial,stats_class=zsp.Trace,make_card=mount)
    print({k:d.get(k) for k in ("qemu","code","events","li_units","shell_banner","first_rtos_fault",
                               "stops","monitor_errors","wall_seconds")})
    ensure(d["completed"] and d["drained"] and not d["code"] and not d["monitor_errors"] and
           not d["first_rtos_fault"] and not d["stops"] and d["data_readback"] and
           d["li_units"]==13369 and d["shell_banner"] and
           all(cpu.get("IRQ") and set(cpu)<={"IRQ","SVC"} for cpu in d["cpu_exceptions"][:3]),"guest fault")
    if case=="no-card":
        ensure(not d.get("control") and not d["slot1"] and not d["sectors"],"no-card guard")
    if case=="safe":
        expected=[2,0,13,4]
        ensure([d["control"][key] for key in ("state","stage","result","gate")]==expected,
               "unexpected handoff")
    if case=="corrupt":
        ensure([d["control"][key] for key in ("state","stage","result","gate")]==[4,4,10,0],
               "truncated Port was not rejected at image validation")
    if case in ("short","mixed","invalid","probe"):
        ensure(len(d["sessions"])==(2 if case=="mixed" else 1),"unexpected sessions")
        for session in d["sessions"]:
            ensure(session["stage"]==6 and not session["status"] and not session["faults"] and
                   not session["context_errors"] and not session["spsr"]&15 and
                   session["entries"]==session["exits"]==session["returns"]>0,"EL0 session")
        if case=="short":
            hits,total=d["coverage"][hardening.SHORT]
            ensure(hits==total and total and not extra.flag(),"8.3 read or boot flag")
            print("FAT32 short name",hardening.SHORT,hits,total)
        if case=="probe":
            ensure(d["sessions"][0]["returns"]==37,"private service probe")
            m2_base.vnvm_records(extra.image,None,probe=True)
    if args.profile in fw.UNITS and case not in ("no-card","short"):
        sd=volume["card"][0] if case in ("zsp","busy",*UX_SETTINGS) else args.out/"slot1.img"
        if args.af_controls:
            from pack_v41b_subject import config
            ensure(zsp.read_cfg(sd,"AF",16)=={"AF.CFG":config(1)},"AFC1 disk readback")
        with sd.open("rb") as disk:
            if case in ("shutdown","drain31","eject","wake","slider","ux-zh"):
                disk.seek(card.START*512+m2_exfat.HEAP+2*m2_exfat.CLUSTER)
                root=disk.read(m2_exfat.CLUSTER)
                safe=[root[i+66:i+66+2*root[i+35]].decode("utf-16le")
                      for i in range(0,len(root)-96,32) if root[i]==0x85]
                print("exFAT SAFE.FLG",safe.count("SAFE.FLG"))
                ensure(safe.count("SAFE.FLG")==int(case in ("shutdown","drain31")),"missing on-card setting")
            disk.seek(card.START*512+m2_exfat.HEAP+3*m2_exfat.CLUSTER)
            raw=disk.read(m2_exfat.CLUSTER)
        names=[]
        for off in range(0,len(raw),32):
            if not raw[off]:
                break
            if raw[off]==0x85:
                names.append(raw[off+66:off+66+2*raw[off+35]].decode("utf-16le"))
        print("exFAT B_D6280B.FLG",names.count("B_D6280B.FLG"),flush=True)
        tombstones=raw.count("B_D6280B.FLG".encode("utf-16le"))
        print("all exFAT boot-marker names including deleted entries",tombstones)
        ensure(tombstones==names.count("B_D6280B.FLG")==int(case in ("crash","stale-zero")),
               "unexpected boot marker mutation")
        if case=="stale-zero":
            old=m2_exfat.entry("B_D6280B.FLG",0,0,False)
            ensure(raw.count(old)==1,"zero-byte boot marker was altered")
            print("original 96-byte empty-file entry intact")
    if case in ("persist","lost32"):
        actual=zsp.read_cfg(args.out/"slot1.img")
        expected={"ACTIVE.CFG":ksp.marker(2,bytes.fromhex(sha(files[zsp.SUBJECT.format(2)][:64])))}
        if case=="persist":
            expected["ACTIVE.TMP"]=b"preserve"
        print("on-card intents",actual)
        ensure(actual==expected,"temporary leak or lost committed intent")
    if case=="zsp":
        actual=zsp.read_cfg(volume["card"][0])
        ensure(actual=={"ACTIVE.CFG":ksp.marker(2,bytes.fromhex(sha(files[zsp.SUBJECT.format(2)][:64])))},
               "saved KAC1")
    if case in UX_SETTINGS:
        ux_cfg(volume["card"][0],case)
    if case=="ux-neutral":
        ux_cfg(args.out/"slot1.img",case)
    print("PASS",args.profile,case+"-replay" if args.replay else case)

if __name__=="__main__":
    cli=argparse.ArgumentParser()
    cli.add_argument("profile",choices=(*fw.UNITS,m5a.PROFILE))
    cli.add_argument("case",choices=CASES)
    cli.add_argument("--cold-repeat",type=int,default=0,help="repeat a cold boot on the same exFAT image after zsp, busy or ux")
    cli.add_argument("--build-dir",type=Path,required=True)
    cli.add_argument("--af-controls",action="store_true",help="AF switches before af-eject")
    cli.add_argument("--subject-dir",type=Path)
    cli.add_argument("--m3-fixture",type=Path,default=Path("build/m3-sd"))
    for name,env in (("p0","Z5II_P0"),("li","LI"),("qemu","QEMU"),("lab","LAB")):
        cli.add_argument("--"+name,type=Path,default=os.environ.get(env))
    # The card and clock are isolated, but never contend two TCG guests
    # for host time during the deadline-sensitive C120 trials.
    import fcntl
    with (Path(__file__).resolve().parents[1]/"build"/"v050-guest.lock").open("a") as lock:
        fcntl.flock(lock,fcntl.LOCK_EX)
        args=cli.parse_args()
        if args.af_controls and args.case!="af-eject":
            cli.error("--af-controls requires af-eject")
        if args.cold_repeat<0 or args.cold_repeat and (args.case not in ("zsp","busy","ux") or args.profile not in fw.UNITS):
            cli.error("--cold-repeat requires a fixed bundle and zsp, busy or ux")
        volume={}
        run(args,volume)
        for index in range(args.cold_repeat):
            print("cold boot",index+1,flush=True)
            run(args,volume)
