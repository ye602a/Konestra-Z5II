# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Private C120 SD-only test. Run the two boots serially on one disposable image."""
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
import m5a
import menu
import menu_replay as proof
import native_menu
from build import OUT, ensure, sha
import zsp_pack_tool as z

SUBJECT = "FENESTRA/SUBJECT/S0{}.ZSP"


def vectors(profile, folder, count=3):
    """Use an explicitly synthetic second and third finite coefficient, not trained models."""
    m5 = profile == m5a.PROFILE
    body = Path(os.environ["M5A_PACKAGE"]).read_bytes()[64:]
    rank = Path(os.environ["M5A_RANK"]).read_bytes()
    ensure(sha(body) == m5a.fw.BODY and sha(rank) == m5a.fw.RANK, "private pair")
    subjects = []
    for i in range(1,count+1):
        model = bytearray(body)
        if 1 < i <= 3:
            a = next(a for a, b, _ in z.spans() if b > a+4)
            model[a:a+2] = bytes([i, 56])
        parts = [(1, ("test."+str(i)).encode()), (2, ("Suit "+str(i)).encode()), (3, ("兽装"+str(i)).encode())]
        if m5:
            parts.extend([(4, z.af_bytes(dict(bh02d_enable=True), True)), (5, rank), (6, b"\1\x20"+bytes(199))])
            parts.extend((tag, z.png(tag, bytes([i*30 if i<=3 else 30])*w*h)) for tag, (w, h) in z.ICONS.items())
        parts.append((11, bytes(model)))
        path = folder/f"S0{i}.ZSP"
        path.write_bytes(z.assemble(parts, 7 if m5 else 0))
        subjects.append(path)
    return subjects


def read_cfg(image):
    with image.open("rb") as f:
        f.seek(card.START*512 + m2_exfat.HEAP + 6*m2_exfat.CLUSTER)
        raw = f.read(m2_exfat.CLUSTER)
        found = {}
        for offset in range(0, len(raw), 32):
            if raw[offset] == 0:
                break
            if raw[offset] != 0x85:
                continue
            entry = raw[offset:offset+96]
            name = entry[66:66+2*entry[35]].decode("utf-16le")
            if name not in ("ACTIVE.CFG", "ACTIVE.TMP"):
                continue
            cluster, size = struct.unpack_from("<IQ", entry, 52)
            ensure(size == 48 and cluster >= 2 and name not in found, "KAC1 entry")
            f.seek(card.START*512 + m2_exfat.HEAP + (cluster-2)*m2_exfat.CLUSTER)
            found[name] = f.read(size)
        print("exFAT", {k:v.hex() for k,v in found.items()}, flush=True)
        return found


def sample(q, manifest):
    state = boot.collect(q)
    out = dict(ctrl=state.get("control"), boot=q.words(boot.CTRL+0x758, 10))
    if "port" in state:
        p = int(state["port"]["port"], 16)
        meta = manifest["port"]
        r = menu.ptr(q.words(boot.CTRL+0x750, 2))
        out.update(log=q.words(p+meta["subjects"]["diag"], 17),
                   admission=q.words(p+meta["subjects"]["admission"], 8),
                   pools=q.words(p+meta["pools_offset"], 8),
                   full=q.words(p+meta["full_offsets"]["z5_full_diag"], 15),
                   tail=menu.ptr(q.words(menu.ptr(q.words(0xa033664e0, 2))+16, 2)))
        if r:
            out.update(state=q.words(r+0x80, 10), telemetry=q.words(r+0x280, 24),
                       retained=menu.ptr(q.words(r+0x380, 2)))
            if "m5a" in manifest:
                out.update(diag=q.words(r+0x3880, 44), epoch=q.words(r+0x2850, 2))
    return out


class Trace(native_menu.Trace):
    def monitor(self, stream):
        def observed():
            for line in stream:
                if any(s in line for s in (b"Z63_STOP",b"UNMODELLED",b"Z63_UNMAPPED",b"fatal")):
                    print(line[:240],flush=True)
                yield line
        try:
            super().monitor(observed())
        finally:
            if self.stops: print("stopped",self.stops,self.first_error,list(self.lines)[-2:],flush=True)


class Trial(m2_base.Display):
    def __init__(self, args, manifest, files):
        super().__init__(args)
        self.manifest, self.files = manifest, files
        self.plan = self.plan[:11]
        for name, key, row in (("settings","right",0), ("runtime","down",1), ("vnvm","down",2),
                               ("safe","down",3), ("model","down",4), ("subjects","ok",4),
                               ("third","up",3), ("second","up",2)):
            self.plan.append(proof.Step(name, key, proof.HELLO, row, 0))
        if args.case == "bad":
            self.plan.pop()  # S03 is present and valid at catalogue time.
        if args.case == "reboot":
            self.plan.extend([proof.Step("first","up",proof.HELLO,1,0), proof.Step("stock","up",proof.HELLO,0,0)])
        self.plan.append(proof.Step("select","ok",proof.HELLO,self.plan[-1].row,0))
        if args.case == "eight":
            self.plan=self.plan[:-3]
        if args.case == "low":
            self.plan=self.plan[:11]+[proof.Step("demo","down",proof.MAIN,1,0),
                    proof.Step("options","down",proof.MAIN,2,0),
                    proof.Step("settings","right",proof.HELLO,0,0)]

    def stage(self, images, manifest):
        super().stage(images, manifest)
        if self.args.profile == m5a.PROFILE and self.args.case not in ("safe", "observe"):
            m5a.inject(self.args, images)

    def matches(self, state, step):
        if step.page in (proof.MAIN, proof.HELLO):
            expected = ([0x7ff1, m2_base.HUD_ROW, 0x7ff3] if step.page == proof.MAIN else
                        [*range(0x7fa0, 0x7fa6), 0x7ff3])
            if self.args.case=="eight" and step.page==proof.HELLO:
                expected=[*range(0x7fa0,0x7fab),0x7ff3]
            if self.args.case=="low" and step.page==proof.MAIN:
                expected=[0x7f70,0x7f71]+expected
            if state.get("rows") != expected or state.get("count") != len(expected):
                return False
            return proof.matches(dict(state, count=2), step, True)
        return super().matches(state, step)

    def present(self, item):
        if item["name"]=="settings" and self.args.case=="low":
            label=self.native_text(0x7fa1)
            print("VNVM native",label,flush=True)
            short=self.before["admission"][4]
            ensure(short and label==f"VNVM Low RAM - short {short} B","diagnostic vs native deficit")
        if item["name"] in ("model","subjects","select"):
            labels = [self.native_text(0x7fa0+i) for i in range(6)]
            print(item["name"],labels,flush=True)
            if item["name"] == "subjects":
                if self.args.case=="eight":
                    labels.extend(self.native_text(0x7fa0+i) for i in range(6,11))
                    print("all eight",labels,flush=True)
                    ensure("Stock Airplane" in labels[0] and labels[8].startswith("*") and
                           all("Suit "+str(i) in labels[i] for i in range(1,9)),"eight slots")
                    return
                lang=self.qmp.words(0xa03058e28,1)[0]
                zh=self.args.profile==m5a.PROFILE and self.args.case in ("switch","reboot")
                print("native language",lang,flush=True)
                ensure((lang==8)==zh and ("原厂飞机" if zh else "Stock Airplane") in labels[0] and
                       all((("兽装" if zh else "Suit ")+str(i)) in labels[i] for i in (1,2)) and
                       (("Suit 3" in labels[3] or "兽装3" in labels[3]) == (self.args.case=="bad")),
                       "subject catalogue")
                if self.args.case == "bad":
                    self.qmp.call("stop")
                    try:
                        self.damage()
                    finally:
                        self.qmp.call("cont")

    def survey(self, q, stats, ticks):
        end = time.monotonic()+90
        while not stats.shell and not stats.first_error and time.monotonic()<end:
            time.sleep(.2)
        q.call("stop")
        try:
            first = sample(q,self.manifest)
            if self.args.case in ("switch", "reboot", "bad"):
                index = 2 if self.args.case == "reboot" else 1
                first["body"] = sha(m5a.mem(q,0xa013cc0b0,z.MODEL))
                ensure(first["body"] == sha(self.files[SUBJECT.format(index)][-z.MODEL:]),"cold live model")
        finally:
            q.call("cont")
        self.before = first
        print("before",json.dumps(first),flush=True)
        if self.args.case == "zsp-eject":
            end=time.monotonic()+45
            while q.words(boot.CTRL+0x804,1)!=[2] and time.monotonic()<end and not stats.first_error:
                time.sleep(.25)
            ensure(q.words(boot.CTRL+0x804,1)==[2],"event 27 and rollback")
        if self.args.case == "Q3-format":
            # The card worker sleeps 2500 ticks before invoking format twice.
            # Reaching the shell alone does not mean either request has run.
            end = time.monotonic()+45
            while time.monotonic()<end and not stats.first_error:
                if q.words(boot.CTRL+0x79c,1)==[1] and sample(q,self.manifest)["telemetry"][6]:
                    break
                time.sleep(.25)
            else:
                raise ValueError("second format completion and ROM rollback not observed")
        if self.args.case not in ("switch","reboot","bad","eight","low") or not first.get("log",[0])[0]:
            return []
        self.stats = stats
        self.qmp = q
        ensure(self.key(q,stats,""),"MCU startup")
        frames = []
        for step in self.plan:
            if step.key:
                self.tap(q,stats,step.key)
                ensure(not self.failed, self.failed)
                time.sleep(.36)
            deadline=time.monotonic()+45
            next_key=time.monotonic()+4
            while True:
                state=native_menu.page_state(q,True)
                if self.matches(state,step):
                    break
                if step.name=="photo" and state.get("id")==proof.PREVIEW and time.monotonic()>=next_key:
                    print("retry MENU",state.get("ready"),stats.now(),flush=True)
                    self.tap(q,stats,"menu")
                    next_key=time.monotonic()+4
                if time.monotonic()>=deadline or stats.first_error or stats.stops:
                    raise ValueError((step,state))
                time.sleep(.18)
            if step.name in ("model","subjects","select","settings"):
                time.sleep(.85)
            print(step.name,state.get('id'),state.get('selected'),sample(q,self.manifest)["tail"],flush=True)
            self.present(dict(state,name=step.name))
            frames.append(state)
        end = time.monotonic()+35
        while time.monotonic()<end and sample(q,self.manifest)["log"][2]:
            time.sleep(.3)
        time.sleep(1)
        return frames


def run(args, volume, case, subjects):
    args.case = case
    args.out = Path(tempfile.mkdtemp(prefix=case+"-", dir=OUT/"zsp"))
    print("evidence",args.out,flush=True)
    m5 = args.profile == m5a.PROFILE
    root = args.m1_build = args.build_dir or OUT/args.profile
    manifest = json.loads((root/"manifest.json").read_bytes())
    files = {k:(root/k).read_bytes() for k in (card.FRAG,card.RECIPE,card.BOOT,card.PORT)}
    for k,v in files.items():
        ensure(sha(v) == manifest["files"][k]["sha256"], k)
    keys = [bytes.fromhex(sha(v[:64])) for v in subjects]
    ensure(manifest["port"]["subjects"]["keys"] == [k.hex() for k in keys], "approval mismatch")
    files[z.REQ] = b"3"
    if m5 and case in ("switch","reboot"):
        lang = struct.pack("<4sII",b"LANG",1,4)
        value = struct.pack("<I",26)
        files["FENESTRA/LANG.CFG"] = lang+struct.pack("<I",zlib.crc32(lang+value))+value
    legacy = case in ("legacy", "legacy-tmp")
    if legacy:
        if case == "legacy-tmp":
            files["FURRYKON/ACTIVE.TMP"] = z.marker(0)
        files[z.LEGACY] = Path(os.environ["M5A_PACKAGE"]).read_bytes()
        if m5:
            files[m5a.TABLE] = Path(os.environ["M5A_RANK"]).read_bytes()
    else:
        for i, v in enumerate(subjects, 1):
            files[SUBJECT.format(i)] = v if i != 3 or case in ("bad","eight") else v[:-1]+bytes([v[-1]^1])
        files[z.CFG] = z.marker(1, keys[0])
        if case == "eight":
            files[z.CFG] = z.marker(8,keys[7])
        if case == "low":
            for name in (card.HELLO,"FENESTRA/demo.wlm","qemu/m3_probe.wlm"):
                blob=(root/name).read_bytes()
                ensure(sha(blob)==manifest["files"][name]["sha256"], name)
                files[name.replace("qemu/","FENESTRA/")]=blob
        if case == "safe":
            files["SAFE.FLG"] = b"1"
        if case == "observe":
            files["FURRYKON/OBSERVE.FLG"] = b"1"
        if case == "zero":
            files[z.CFG] = z.marker(0)
            files[z.LEGACY] = Path(os.environ["M5A_PACKAGE"]).read_bytes()
            if m5:
                files[m5a.TABLE] = Path(os.environ["M5A_RANK"]).read_bytes()
        if case in ("telemetry","low"):
            files["FENESTRA/VNVM.ON"] = b"1"
        if not m5 and case!="eight":
            with tempfile.TemporaryDirectory() as work:
                files[SUBJECT.format(4)] = vectors(m5a.PROFILE,Path(work))[0].read_bytes()
    args.fk_digest = sha(subjects[0])
    args.m2_inputs = lambda _: dict(files)
    def mount(_, volumes, mode):
        if not hasattr(volume,"sd"):
            volume.sd,volume.extents = m2_exfat.make(volume.path,volumes,mode)
        # Check every immutable extent through boot.run. The path-bound
        # 48-byte record is separately re-resolved after each boot.
        volumes.pop(z.CFG,None)
        def damage():
            # The sole mutation is in a new disposable exFAT data extent,
            # after the GUI displayed the previously valid third entry.
            key=SUBJECT.format(3)
            data=volumes[key]
            pos=512*volume.extents[key][0]+len(data)-1
            with volume.sd.open("r+b", buffering=0) as f:
                f.seek(pos)
                ensure(f.read(1)==data[-1:],"fault location")
                f.seek(pos)
                data=data[:-1]+bytes([data[-1]^1])
                ensure(f.write(data[-1:])==1,"fault injection")
            volumes[key]=data
            print("damaged S03 after discovery",flush=True)
        trial.damage=damage
        card.verify_data(volume.sd,volume.extents,volumes)
        print("same image",volume.sd.stat().st_ino,flush=True)
        return volume.sd,volume.extents

    def read(q,state):
        snap = state["snap"] = sample(q,manifest)
        if case=="Q3-format":
            snap["format"]=q.words(boot.CTRL+0x780,8)
        snap["body"] = sha(m5a.mem(q,0xa013cc0b0,z.MODEL))
        snap["image"] = sha(m5a.mem(q,0xa00200000,524288))
        if m5 and snap.get("diag"):
            snap["handshake"] = q.words(boot.CTRL+0xbc0,6)
            icons = q.words(boot.CTRL+0x800,18)
            snap["icons"] = [sha(m5a.mem(q,menu.ptr(icons[i+2:i+4]),icons[i+1]))
                             for i in range(2,18,4) if not icons[i] and icons[i+1]]
        print("after",json.dumps(snap),flush=True)

    args.readback = read
    trial = Trial(args,manifest,files)
    with tempfile.TemporaryDirectory() as td:
        plugin = Path(td)/"trace.so"
        log = args.out/"u29.log"
        cflags = subprocess.check_output(["pkg-config","--cflags","glib-2.0"],text=True).split()
        subprocess.run(["gcc-13","-shared","-fPIC","-O2","-Wall","-Werror","-I",args.lab/"qemu/include/qemu",
                        *cflags,Path(__file__).with_name("m5a_trace.c"),"-o",plugin],check=True)
        args.pool_trace = f"{plugin},out={log}"
        d = boot.run(args,display=trial,stats_class=Trace,make_card=mount)
    trace = log.read_text().strip()
    print(trace,flush=True)
    counts = {k:int(n) for k,n in (field.split("=") for field in trace.split()[1:])}
    print({k:d.get(k) for k in ("qemu","code","events","li_units","shell_banner","first_rtos_fault","stops","monitor_errors","wall_seconds")})
    ensure(d["completed"] and d["drained"] and not d["code"] and not d["monitor_errors"] and
           not d["first_rtos_fault"] and not d["stops"] and d["data_readback"] and
           d["li_units"]==13369 and d["shell_banner"] and
           all(cpu.get("IRQ") and set(cpu)<={"IRQ","SVC"} for cpu in d["cpu_exceptions"][:3]), "guest fault")
    s = d["snap"]
    cfg = read_cfg(volume.sd)
    writes = 2 if case in ("switch","reboot","zsp-eject","Q3-format") else int(case not in ("safe","observe","zero"))
    ensure(counts["model"]==z.MODEL*writes and not counts["ring"] and not counts["A694"] and
           not counts["A7B4"],"U29 write accounting")
    if m5:
        ensure(counts["C194"]==counts["C218"]==writes and
               counts["ba2"]==524288*writes+48269*(writes-int(case in ("reboot","zsp-eject","Q3-format"))),
               "BA2 / native event 40 accounting")
        if case not in ("safe","observe"):
            ensure(s["handshake"]==[1,0,0,0,5,1],"native initial handshake")
    else:
        ensure(not counts["ba2"],"M4 touched BA2")
    if case == "safe":
        ensure(s["ctrl"]["gate"]==4 and "log" not in s, "SAFE")
    else:
        ensure(s["pools"][2] >= 7864320 and s["tail"]>=7864320 and not s["retained"], "Pool 0 / release")
    if not m5 and not legacy and case not in ("safe","observe","eight"):
        ensure(s["log"][12]==18, "M4 must explicitly decline S04 with RANK and BH-02d")
    if case in ("switch","reboot"):
        before, after = (1,2) if case=="switch" else (2,0)
        ensure(trial.before["log"][1]==before and trial.before["log"][8+3]==5, "cold choice / bad S03")
        ensure(not trial.failed and len(d["menu"])==len(trial.plan), "native menu")
        ensure(s["log"][1:7]==[after,0,0,0,2,1], "publication/persistence")
        ensure(cfg=={"ACTIVE.CFG":z.marker(after,keys[1] if after else bytes(32))}, "disk choice")
        ensure(s["telemetry"][5:7]==([2,0] if after else [1,1]), "no intermediate stock")
        if m5:
            ensure(s["diag"][1]==2 and s["diag"][4:7]==[2,2,2], "M5 handshake count")
    elif case=="bad":
        ensure(trial.before["log"][11]==0 and s["log"][1:7]==[1,0,5,0,1,0] and
               cfg=={"ACTIVE.CFG":z.marker(1,keys[0])} and s["telemetry"][5:7]==[1,0],
               "changed S03 must leave the first choice and publication intact")
    elif case=="zsp-eject":
        ensure(s["log"][1]==0 and s["log"][4]==1 and s["state"][3]==5 and
               s["telemetry"][5:7]==[1,1] and s["diag"][1]==2 and s["diag"][4:7]==[2,2,2],
               "event 27 did not restore stock")
    elif case=="Q3-format":
        ensure(s["format"]==[0,0x04320080,42,1]*2 and s["full"][12:15]==[2,0,9] and
               s["log"][4] and not s["log"][1] and s["telemetry"][5:7]==[1,1],
               "Safe Format did not revoke and restore")
    elif case=="eight":
        ensure(s["log"][1]==8 and s["log"][8:]==[0]*9 and cfg=={"ACTIVE.CFG":z.marker(8,keys[7])},
               "eight-slot catalogue")
    elif case in ("telemetry","low"):
        tail,reserve,floor,passed,*deficits=s["admission"]
        need=[floor+reserve-1048576+x for x in (1048576,131072,196608,262144)]
        ensure(tail and [tail,reserve]==s["boot"][8:10] and
               deficits==[max(0,x-tail) for x in need] and
               passed==sum(1<<i for i,x in enumerate(need) if x<=tail) and
               (not deficits[0] or s["full"][0]==1),"single VNVM sample")
    elif legacy:
        uncommitted = {"ACTIVE.TMP":z.marker(0)} if case=="legacy-tmp" else {}
        ensure(s["state"][3]==7 and s["log"][1]==9 and s["telemetry"][5:7]==[1,0]
               and cfg==uncommitted, "legacy replay")
    elif case in ("observe","zero"):
        ensure(not any(s["telemetry"][5:7]) and not s["log"][1], "suppressed request")
    live = 2 if case=="switch" else int(legacy or case in ("cold","telemetry","bad","eight","low"))
    expected = sha(subjects[live-1][-z.MODEL:]) if live else m5a.fw.ROM
    ensure(s["body"]==expected and s["image"]==(m5a.fw.BA2 if live and m5 else m5a.fw.STOCK), "actual pair")
    if live and m5 and not legacy:
        expected = [sha(z.png(tag,bytes([live*30])*w*h)) for tag,(w,h) in z.ICONS.items()]
        ensure(s["icons"] == expected,"live PNGs")
    print("PASS",case,flush=True)


def main():
    cli=argparse.ArgumentParser()
    cli.add_argument("profile",choices=("m4-furrykon",m5a.PROFILE))
    for option in ("p0","li","lab","qemu"):
        cli.add_argument("--"+option,type=Path,required=True)
    cli.add_argument("cases",nargs="+",choices=("cold","switch","bad","zsp-eject","legacy","legacy-tmp","safe","observe","zero","telemetry","Q3-format","eight","low"))
    cli.add_argument("--build-dir",type=Path)
    cli.add_argument("--prepare",action="store_true",help="build a disposable test bundle in a new build directory")
    args=cli.parse_args()
    if "eight" in args.cases and len(args.cases)>1:
        cli.error("eight uses a separate eight-key Port")
    if "zsp-eject" in args.cases and args.profile!=m5a.PROFILE:
        cli.error("the injected event 27 scenario uses the M5-A fixture")
    count=8 if "eight" in args.cases else 3
    if args.prepare:
        import build
        ensure(args.build_dir and args.build_dir.resolve().is_relative_to(OUT.resolve()) and
               not args.build_dir.exists(), "use a new --build-dir under build/")
        with tempfile.TemporaryDirectory() as work:
            approved=vectors(args.profile,Path(work),count)
            build.publish(args.build_dir, build.build(args.p0,m1=args.profile,approved=approved))
    args.m1_profile=args.profile
    args.mode,args.seconds,args.settle="full",110,3
    args.observe=args.menu=args.ui_fixture=args.gui_shim=args.blank_nand=args.debug=False
    args.single=args.abstract_sockets=args.no_accel=True
    args.extra,args.hold_ms,args.scratch=0,240,tempfile.gettempdir()
    (OUT/"zsp").mkdir(exist_ok=True)
    for case in args.cases:
        with tempfile.TemporaryDirectory() as tmp:
            volume=argparse.Namespace(path=Path(tmp))
            subjects=[p.read_bytes() for p in vectors(args.profile,volume.path,count)]
            run(args,volume,case,subjects)
            if case=="switch":
                run(args,volume,"reboot",subjects)


if __name__=="__main__":
    main()
