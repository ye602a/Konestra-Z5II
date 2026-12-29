# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Real P0/LI guest. Synthetic cold replies only in disposable anonymous RAM."""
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
import m4
import m5a_build as fw
import menu
import native_menu
from build import OUT, ROOT, ensure, sha

MODEL = "FWEXT/PCNNP754.BIN"
TABLE = "FURRYKON/RANK754.BIN"
PROFILE = "m5a-furrykon"
PNG = (0x43064ba0,0x43065a0c,0x43065b00,0x43065c69)
LENGTHS = (394,244,361,367)


def mem(q, addr, size):
    with tempfile.TemporaryDirectory() as tmp:
        dest = Path(tmp)/"mem"
        for cpu in range(3):
            msg = q.hmp(f'memsave 0x{addr:x} {size} "{dest}"',cpu)
            if not msg and dest.exists() and dest.stat().st_size==size:
                return dest.read_bytes()
        raise ValueError((hex(addr),size,msg))


def snapshot(q, state, manifest):
    p = menu.ptr(q.words(boot.CTRL+0x750,2)) if state.get("control") else 0
    s = dict(resident=hex(p), ba2=sha(mem(q,0xa00200000,524288)),
             body=sha(mem(q,0xa013cc0b0,1540550)), rank=sha(mem(q,0xa0023e3ac,48068)))
    if p and menu.ddr(p):
        s.update(diag=q.words(p+0x3880,54), header=q.words(p+0x2840,16),
                 model=q.words(p+0x80,10), telemetry=q.words(p+0x280,32),
                 ipu=q.words(p+0x36c,3), boot=q.words(boot.CTRL+0x758,10),
                 supervisor=q.words(boot.CTRL+0x7a0,16), bh=sha(mem(q,p+0x2880,4096)),
                 retained=menu.ptr(q.words(p+0x380,2)))
    if state.get("port"):
        port = int(state["port"]["port"],16)
        s["pools"] = q.words(port+manifest["port"]["pools_offset"],8)
        s["tail"],s["heap"] = [menu.ptr(q.words(menu.ptr(q.words(h,2))+16,2))
                               for h in (0xa033664e0,0xa03366500)]
    print("guest",json.dumps(s),flush=True)
    return s


def run(args):
    args.profile = args.m1_profile = PROFILE
    args.no_accel = not args.allow_unanswered_jobs
    args.m1_build = OUT/PROFILE
    manifest = json.loads((args.m1_build/"manifest.json").read_bytes())
    ensure(manifest["m5a"]==fw.metadata() and manifest["experimental_no_go"] is True and
           manifest["hardware_target"] is False,"M5-A manifest")
    args.mode = "no-card" if args.case=="no-card" else "full"
    args.seconds, args.settle = (90,15) if args.case!="safe" else (130,85)
    args.observe = args.menu = args.ui_fixture = args.gui_shim = args.blank_nand = args.debug = False
    args.single = args.abstract_sockets = True
    args.extra, args.hold_ms, args.scratch = 0,240,tempfile.gettempdir()
    args.ro = args.case=="observe"
    if args.case in ("bad-rank","short-rank","bad-req"):
        args.settle = 45
    injected = args.case in ("active","stock","cjk","eject")
    args.out = OUT/"r166_r2b"/args.case
    if args.out.exists():
        args.out = Path(tempfile.mkdtemp(prefix=args.case+"-",dir=args.out.parent))
    args.out.mkdir(exist_ok=True)
    print("evidence",args.out,flush=True)
    package = Path(os.environ["M5A_PACKAGE"]).read_bytes()
    table = Path(os.environ["M5A_RANK"]).read_bytes()
    ensure(sha(package[64:])==fw.BODY and sha(table)==fw.RANK,"input identity")
    args.fk_digest = sha(package)

    def stage(root):
        result = {}
        for name in (card.FRAG,card.RECIPE,card.BOOT,card.PORT,card.HELLO,
                     "FENESTRA/demo.wlm","qemu/m3_probe.wlm"):
            data = (root/name).read_bytes()
            ensure(sha(data)==manifest["files"][name]["sha256"],name)
            result[name.replace("qemu/m3_probe","FENESTRA/m3_probe")] = data
        if args.case=="stock":
            result["FURRYKON/BA2_STOCK.FLG"] = b"3"
        else:
            result.update({MODEL:package,TABLE:table,"FURRYKON/Z5II.REQ":b"3"})
        if args.case=="bad-rank":
            result[TABLE] = table[:-1]+bytes([table[-1]^1])
        if args.case=="short-rank":
            result[TABLE] = table[:-1]
        if args.case=="bad-req":
            result["FURRYKON/Z5II.REQ"] = b"0"
        if args.ro:
            result["FURRYKON/OBSERVE.FLG"] = b"1"
        if args.case=="safe":
            result["SAFE.FLG"] = b"1"
        if args.case=="cjk":
            hello = bytearray(result[card.HELLO])
            ensure(hello.count(b"Press\0")==1,"CJK fixture")
            hello = hello.replace(b"Press\0","焦AF\0".encode())
            hello[56:88] = bytes.fromhex(sha(hello[128:]))
            result[card.HELLO] = bytes(hello)
            lang = struct.pack("<4sII",b"LANG",1,4)
            value = struct.pack("<I",26)
            result["FENESTRA/LANG.CFG"] = lang+struct.pack("<I",zlib.crc32(lang+value))+value
        return result

    def readback(q,state):
        state["snap"] = snapshot(q,state,manifest)
        if injected:
            raw = mem(q,boot.CTRL+0xa00,91*4)
            ptp = list(struct.unpack("<91I",raw))
            print("PTP 94F0 M5A1 + FX10 + FX11 + FKB3",ptp,flush=True)
            state["ptp"] = ptp
            state["boot_rx"] = q.words(boot.CTRL+0xbc0,6)
            print("synthetic boot RX1 -> native TX5 -> RX5 via 40C9A414",state["boot_rx"],flush=True)
            (args.out/"M5A1.bin").write_bytes(raw[:328]+bytes(4096-328))
            print("per-cycle Phase 4 us",q.words(boot.CTRL+0xb80,10),flush=True)
            print("synthetic unavailable count",q.words(boot.CTRL+0x8a0,1),
                  "last polls",q.words(boot.CTRL+0x800,2),"PC",[q.pc(i).get("PC") for i in range(4)],flush=True)
        state["icons"] = [sha(mem(q,va,n)) for va,n in zip(PNG,LENGTHS)]
        with args.p0.open("rb") as f:
            for actual,va,n in zip(state["icons"],PNG,LENGTHS):
                f.seek(va-0x40000000)
                ensure(sha(f.read(n))==actual,"stock icon source")

    args.readback,args.m2_inputs = readback,stage
    print(args.case,"injected handshake",injected,"synthetic generation loss",args.case=="eject",flush=True)
    display = m4.SettingsDisplay(args,0) if args.ro else None
    if injected:
        args.settle = 2
        display = instrument(args,manifest)
    with tempfile.TemporaryDirectory() as folder:
        plugin = Path(folder)/"stores.so"
        log = args.out/"u29.log"
        cflags = subprocess.check_output(["pkg-config","--cflags","glib-2.0"],text=True).split()
        subprocess.run(["gcc-13","-shared","-fPIC","-O2","-Wall","-Werror",
                        "-I",args.lab/"qemu/include/qemu",*cflags,
                        Path(__file__).with_name("m5a_trace.c"),"-o",plugin],check=True)
        args.pool_trace = f"{plugin},out={log}"
        d = boot.run(args,display=display,stats_class=native_menu.Trace if display else boot.Stats,
                     make_card=lambda tmp,v,mode:m2_exfat.make(tmp,v,"full"))
    trace = log.read_text().strip()
    print(trace)
    counts = {k:int(n) for k,n in (field.split("=") for field in trace.split()[1:])}
    print(json.dumps({k:d.get(k) for k in ("qemu","li_units","shell_banner","first_rtos_fault","stops",
              "cpu_exceptions","monitor_errors","coverage","control","slot1","sectors","icons","wall_seconds")}))
    ensure(d["completed"] and d["drained"] and not d["code"] and not d["monitor_errors"] and
           not d["first_rtos_fault"] and not d["stops"] and d["data_readback"] and
           d["li_units"]==13369 and d["shell_banner"] and
           all(cpu.get("IRQ") and set(cpu)<={"IRQ","SVC"} for cpu in d["cpu_exceptions"][:3]),"guest fault")
    s = d["snap"]
    reloads = {"stock":3,"eject":2}.get(args.case,int(injected))
    bodies = 0 if args.case=="stock" else reloads
    # A5C4 replays its one boot READY store in U29. Failed CLOSE
    # attempts without ownership must contribute no READY stores.
    if injected:
        ensure(d["boot_rx"]==[1,0,0,0,5,1],"native boot handshake")
        ensure(not s["diag"][17],"unexpected rejection during smoke test")
    ensure(counts["model"]==1540550*bodies and
           counts["ba2"]==524288*reloads+48269*int(bodies>0) and
           counts["ring"]==counts["A694"]==counts["A7B4"]==0 and
           counts["ready"]==2*reloads+int(injected) and
           (not injected or counts["C194"]==counts["C218"]==reloads),"U29 writes or event 40")
    if args.case=="no-card":
        ensure(not d.get("control") and not d["slot1"] and not d["sectors"],"no card")
    if args.case=="safe":
        ensure(d["control"]["gate"]==4 and not d.get("port") and s["resident"]=="0x0" and
               not any(d["coverage"][k][0] for k in (card.BOOT,card.PORT,MODEL,TABLE)), "SAFE")
    if args.ro:
        ensure(display.checked and not s["supervisor"][8] and not any(s["diag"]) and
               not d["coverage"][MODEL][0] and not d["coverage"][TABLE][0] and
               not any(s["telemetry"][5:7]),"OBSERVE writes")
    if args.case in ("bad-rank","short-rank","bad-req"):
        expected = {"bad-rank":[6,11],"short-rank":[6,7],"bad-req":[5,4]}[args.case]
        ensure(s["model"][3:5]==expected and not any(s["diag"]) and not s["retained"] and
               not s["supervisor"][8] and not s["ipu"][0],"negative input was not cleanly rejected")
    if not injected:
        ensure(s["body"]==fw.ROM and s["ba2"]==fw.STOCK,"factory image")
    else:
        verify_active(args,display,d)
    print("PASS",args.case,flush=True)


def inject(args, images):
    # Relink the private symbols, requiring byte equality before injecting any event.
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        blob, _ = fw.link(work, f"m5-{fw.identity():08x}")
        ensure(blob==(args.m1_build/card.FRAG).read_bytes()[0x7000:],"resident identity")
        def symbols(elf):
            lines = subprocess.check_output(["llvm-nm","--defined-only",elf],text=True).splitlines()
            return {k:int(a,16) for a,_,k in (line.split() for line in lines)}
        sym = symbols(work/"resident.elf")
        entry = 0x401c9000
        script = work/"anon.ld"
        asm = work/"resume.S"
        script.write_text(f"dispatch = {sym['m5_dispatch']}; rx_continue = 0x40c9a5e8;\n"
                          f"SECTIONS {{ . = {entry}; .text : {{ *(.text*) }} .rodata : {{ *(.rodata*) }} "
                          "/DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) } }\n")
        eg = bytearray(images["eg"])
        # Supply the missing accelerator's initial RX packets, with a
        # scratch descriptor on the stack. Return before the driver ACK
        # only for our synthetic RX frame, identified by its status word.
        parts = ["""
.global boot_rx, boot_return
boot_rx:
    stp x24, x25, [sp, #-128]!
    stp x26, x27, [sp, #16]
    stp x28, x29, [sp, #32]
    str x30, [sp, #48]
    ldr x24, =0xa02fbaf64
    add x25, sp, #64
    stp xzr, xzr, [x25, #32]
    mov w28, w0
    ldr x29, =0x70000bb0
    ldr x8, =0x40c9a414
    br x8
boot_return:
    ldr x8, =0x70000bb0
    eor x8, x8, x29
    cbnz x8, 1f
    ldr x30, [sp, #48]
    ldp x28, x29, [sp, #32]
    ldp x26, x27, [sp, #16]
    ldp x24, x25, [sp], #128
    ret
1:  .inst 0x129bffe8
    b rx_continue
"""]
        pairs = (("step","m5_step","synthetic"),("tick","m4_tick","poll"))
        for dst,src,_ in pairs:
            va = sym[src]
            word, = struct.unpack_from("<I",eg,va-boot.verify.BASE)
            ensure(word&0xffc003ff in (0xa98003fd,0xd10003ff),"unexpected first instruction")
            parts.append(f".global {dst}\n{dst}:\n.inst {word}\nldr x16, ={va+4}\nbr x16\n")
        # C120 normally issues live-view requests once READY is high. This
        # lab has no accelerator and those requests would never complete.
        # Keep the stock READY store, the M5 hook, and the worker intact.
        # Return native "unavailable" at the query RET in this guest alone.
        if args.no_accel:
            parts.append("""
.global no_accel
no_accel:
    cbz w0, 1f
    stp x9, x10, [sp, #-16]!
    ldr x9, =0x401ff028
    ldr x9, [x9]
    add x9, x9, #0x8a0
    ldr w10, [x9]
    add w10, w10, #1
    str w10, [x9]
    ldp x9, x10, [sp], #16
    mov w0, wzr
1:  ret
""")
        asm.write_text(".text\n"+"\n".join(parts))
        elf = work/"anon.elf"
        subprocess.run(["clang","--target=aarch64-none-elf","-Oz","-ffreestanding","-nostdlib",
                        "-mgeneral-regs-only","-fuse-ld=lld",f"-Wl,-T,{script},-e,synthetic",
                        "-I",ROOT/"port-z5ii","-DZ5_M5A=1",f"-DM5_BUILD={fw.identity()}u",
                        f"-DEJECT={2 if args.case=='zsp-eject' else int(args.case=='eject')}",
                        f"-DZSP_CAPTURE={int(args.case in ('switch','repeat','lost-ack','reboot'))}",
                        f"-DZSP_MISSING_ACK={int(args.case=='lost-ack')}",
                        f"-DZSP_BUSY={2 if args.case=='busy-stuck' else int(args.case=='busy')}",asm,Path(__file__).with_name("m5a_fixture.c"),
                        *([Path(__file__).with_name("m5a_paint.c")] if args.case=="eject" else []),
                        "-o",elf],check=True)
        subprocess.run(["llvm-objcopy","-O","binary",elf,work/"anon.bin"],check=True)
        stub = (work/"anon.bin").read_bytes()
        p = entry-boot.verify.BASE
        ensure(len(stub)<=4096 and not any(eg[p:p+4096]),"QEMU fixture range")
        eg[p:p+len(stub)] = stub
        va = 0x40c9a5e4
        pos = va-boot.verify.BASE
        ensure(struct.unpack_from("<I",eg,pos)[0]==0x129bffe8,"native RX continuation")
        struct.pack_into("<I",eg,pos,fw.branch(va,symbols(elf)["boot_return"]))
        for _,src,dst in pairs:
            va = sym[src]
            struct.pack_into("<I",eg,va-boot.verify.BASE,fw.branch(va,symbols(elf)[dst]))
        for va,fn in zip((0x4080414c,0x40804188,0x4080452c,0x4080423c),
                         ("buffer","capacity","send_data","response")):
            struct.pack_into("<I",eg,va-boot.verify.BASE,fw.branch(va,symbols(elf)[fn]))
        if args.case=="eject":
            for va in (0x40336664,0x40328a3c):
                pos = va-boot.verify.BASE
                ensure(struct.unpack_from("<I",eg,pos)[0]==(fw.branch(va,0x402fa424)|0x80000000),
                       "PNG native draw")
                struct.pack_into("<I",eg,pos,fw.branch(va,symbols(elf)["paint"])|0x80000000)
        if args.no_accel:
            va = 0x40c9ae24
            off = va-boot.verify.BASE
            ensure(struct.unpack_from("<I",eg,off)[0]==0xd65f03c0,"READY RET")
            struct.pack_into("<I",eg,off,fw.branch(va,symbols(elf)["no_accel"]))
        print("anonymous QEMU fixture",len(stub),sha(stub),"synthetic no-accelerator query",args.no_accel,flush=True)
        images["eg"] = bytes(eg)


def pixels(q,args,wolf):
    import io
    from PIL import Image
    label = "wolf" if wolf else "plane"
    evidence = q.words(boot.CTRL+(0x900 if wolf else 0xc00),40)
    print("Pool B",label,evidence,flush=True)
    ensure(evidence[1:5]==[1]*4 and evidence[5],"native B cache miss")
    for i,(_,_,name,w,h,*_) in enumerate(sorted(fw.reference()[1]["ICON_SPECS"])):
        x = evidence[8+i*8:16+i*8]
        stride = (w+15)&~15
        ensure(x[0]==[0x1693,0x169f,0x16a0,0x16a1][i] and x[4]==w+h*65536 and
               x[5]==stride*((h+7)&~7),"cache metadata")
        raw = mem(q,menu.ptr(x[2:4]),x[5])
        if wolf:
            png = (fw.F/"assets/icons"/name).read_bytes()
        else:
            with args.p0.open("rb") as original:
                original.seek(PNG[i]-0x40000000)
                png = original.read(LENGTHS[i])
        with Image.open(io.BytesIO(png)) as src:
            expected = src.tobytes()
        actual = b"".join(raw[j*stride:j*stride+w] for j in range(h))
        print("decoded",label,hex(x[0]),w,h,sha(actual),sha(expected),actual==expected,flush=True)
        ensure(actual==expected,"Pool B stale pixels")
        (args.out/f"{label}-{x[0]:04x}.pixels").write_bytes(actual)


def instrument(args,manifest):
    base = m4.ChineseDisplay if args.case=="cjk" else m2_base.Display
    class Trial(base):
        def stage(self,images,meta):
            super().stage(images,meta)
            inject(args,images)

        def survey(self,q,stats,ticks):
            end = time.monotonic()+65
            while time.monotonic()<end and not stats.first_error:
                log = q.words(boot.CTRL+0x800,34)
                first_state = q.words(boot.CTRL+0x76c,2)
                if (log and log[0]>0) or (first_state and first_state[0] in (4,5,6,8)):
                    break
                time.sleep(.25)
            q.call("stop")
            try:
                self.first = snapshot(q,boot.collect(q),manifest)
                self.icons = q.words(boot.CTRL+0x800,34)
                print("fixture icon lookup",self.icons,flush=True)
                if self.icons and self.icons[0]:
                    expected = fw.reference()[1]["DEFAULT_ICON_SHA256"]
                    actual = [sha(mem(q,menu.ptr(self.icons[i+2:i+4]),self.icons[i+1]))
                              for i in range(2,18,4) if not self.icons[i] and self.icons[i+1]]
                    ensure(actual==list(expected.values()),"wolf PNGs")
                    print("4 live wolf PNGs",actual,flush=True)
            finally:
                q.call("cont")
            if args.case=="eject":
                ensure(self.key(q,stats,""),"MCU start")
                for wolf in (True,False):
                    marker = boot.CTRL+(0x914 if wolf else 0xc14)
                    end = time.monotonic()+55
                    next_key = time.monotonic()+3
                    while time.monotonic()<end and not stats.first_error:
                        logged = q.words(marker,1)
                        if logged and logged[0]:
                            break
                        if stats.shell and time.monotonic()>next_key:
                            print("draw wait",wolf,q.words(boot.CTRL+0x800,2),
                                  q.words(boot.CTRL+0x900,6),q.words(boot.CTRL+0xc00,6),flush=True)
                            self.tap(q,stats,"menu")
                            next_key = time.monotonic()+3
                        time.sleep(.15)
                    q.call("stop")
                    try:
                        pixels(q,args,wolf)
                        print("icon entry",q.words(boot.CTRL+0x6c0,2),flush=True)
                        if not wolf:
                            ensure(q.words(boot.CTRL+0x6c0,2)==[0,0],"late detach")
                    finally:
                        q.call("cont")
            if args.case in ("eject","stock") or not self.first.get("diag",[0,0])[1]:
                end = time.monotonic()+60
                while time.monotonic()<end and not stats.first_error:
                    if stats.shell and (args.case!="eject" or q.words(boot.CTRL+0x804,1)==[2]):
                        break
                    time.sleep(.25)
                self.final = q.words(boot.CTRL+0x800,34)
                print("fixture after",self.final,flush=True)
                return []
            end = time.monotonic()+65
            while not stats.shell and not stats.first_error and time.monotonic()<end:
                time.sleep(.25)
            pages = super().survey(q,stats,ticks)
            print("menu",len(pages),"failure",self.failed,flush=True)
            return pages
    return Trial(args)


def verify_active(args,display,d):
    s = d["snap"]
    first = display.first
    diag = s["diag"]
    count = {"stock":3,"eject":2}.get(args.case,1)
    ptp = d["ptp"]
    ensure(ptp[:3]==[0x3141354d,1,4096] and ptp[3]==ptp[81] and not ptp[3]&1 and
           ptp[82:]==[0,0x3141354d,0x30315846,0x30315846,0x33424b46]+4*[0x2001],"PTP projection")
    print("PASS M5A1 64+216 bytes, 6 live scalars, zero padding and legacy selectors")
    ensure(diag[0]==0 and diag[1]==count and diag[2:7]==[4,0,count,count,count] and
           not s["ipu"][0] and not s["retained"],"cold handshake")
    if args.case=="stock":
        ensure(s["ba2"]==fw.STOCK and s["body"]==fw.ROM and diag[21]==3 and not diag[27] and
               diag[43]==524288 and not display.final[0],"stock-only reload")
        return
    ensure(first["body"]==fw.BODY and first["rank"]==fw.RANK and first["ba2"]==fw.BA2 and
           first["header"][5]==0x40000000 and first["diag"][27]&1 and display.icons[0],"activation")
    if args.case=="eject":
        ensure(s["ba2"]==fw.STOCK and s["body"]==fw.ROM and s["bh"]==sha(bytes(4096)) and
               s["telemetry"][5:9]==[1,1,0xa00b1350,0xa00b1350] and diag[27]==4 and diag[29]==2 and
               s["header"][4:6]==[0x20000,0] and display.final[1]==2 and
               all(display.final[i:i+4]==[0xffffffff,n,p,0]
                   for i,n,p in zip(range(18,34,4),LENGTHS,PNG)),"full rollback")
        return
    ensure(not display.failed and len(d["menu"])==len(display.plan),"navigation")
    ensure(s["pools"][1]==s["pools"][3]==s["heap"] and
           min(s["tail"],s["pools"][2],s["supervisor"][7])>=7864320 and not s["pools"][6],"pools")
    if args.case=="cjk":
        ensure(display.checked,"CJK")
    else:
        from PIL import Image, ImageChops
        a = Image.open(args.out/"first.png").convert("RGB")
        play = next(v for v in d["menu"] if v["name"]=="play")
        delta = ImageChops.difference(a,Image.open(args.out/play["png"]).convert("RGB"))
        box = delta.getbbox()
        delta.paste((0,0,0),(276,478,1094,786))
        ensure(box and not delta.getbbox() and not any(play["frame"]["scene"][10:14]),"OpenVG")
        print("OpenVG",box)


if __name__=="__main__":
    cli = argparse.ArgumentParser()
    cli.add_argument("--allow-unanswered-jobs", action="store_true")
    for option in ("p0","li","lab","qemu"):
        cli.add_argument("--"+option, type=Path, required=True)
    cli.add_argument("case",choices=("no-card","safe","observe","active","stock","cjk","eject","bad-rank","short-rank","bad-req"))
    run(cli.parse_args())
