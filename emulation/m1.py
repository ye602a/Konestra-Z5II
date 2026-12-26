#!/usr/bin/env python3
"""Cold-boot the exact offline M1 materialization. Discard guest files and frames."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

import boot
import card
import native_menu
import verdict
from build import ensure


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for arg in ("p0", "li", "poc", "lab", "build"):
        ap.add_argument("--"+arg, type=Path, required=True)
    ap.add_argument("--mode", choices=("full","no-card","safe-flg","safe","omit-poc"), default="full")
    args = ap.parse_args()
    args.m1_build = args.build.resolve()
    manifest = json.loads((args.m1_build / "manifest.json").read_bytes())
    args.m1_profile = manifest["m1_profile"]
    menu = args.m1_profile == "m1-menu"
    ensure(not menu or args.mode=="full", "use m1-core for negative controls")
    flag = args.mode=="safe-flg"
    if flag:
        args.mode="full"

    def make(tmp, volumes, mode):
        path, extents = card.make(tmp, volumes, mode)
        if flag:
            spec = f"{path}@@{card.START*512}"
            subprocess.run(["mcopy","-i",spec,"-","::/SAFE.FLG"],input=b"",check=True)
            subprocess.run(["mtype","-i",spec,"::/SAFE.FLG"],check=True)
        return path, extents

    args.seconds, args.settle = 32, 12
    args.observe = args.single = True
    args.menu = args.ui_fixture = args.gui_shim = args.blank_nand = args.debug = False
    args.extra, args.hold_ms = 0, 240
    with tempfile.TemporaryDirectory(prefix="m1-screen-") as temp:
        args.out = Path(temp)
        if menu:
            d = boot.run(args, display=native_menu.Display(args), stats_class=native_menu.Trace)
            failures = native_menu.proof.check(d,manifest,args.out,args.lab/"scanout")
            if d["menu"]:
                print("final UI",d["menu"][-1].get("ui"))
            if (args.out/"stop.json").exists():
                print((args.out/"stop.json").read_text())
        else:
            d = boot.run(args,make_card=make)
            failures = []
            if flag or args.mode=="safe":
                if not (d["state"]==2 and d["control"]["gate"]&4 and
                        d["m1_state"][2]==(1 if flag else 5) and (d["m1_state"][3]<2**31 or (not flag and d["m1_state"][4]==1)) and
                        not d.get("port") and not d.get("sessions") and not any(
                            c.get("SVC") for c in d["cpu_exceptions"][:3])):
                    failures.append("Safe Mode did not find the flag and stop before Core")
            elif args.mode=="omit-poc":
                if not (d["control"]["gate"]==42 and d["control"]["stage"]==8 and
                        d["port"]["prepared"]==1 and len(d["sessions"])==1 and
                        d["sessions"][0]["requests"]==verdict.expected_calls("full")[0]):
                    failures.append("hello-only boot")
            else:
                failures = verdict.check(d,manifest)
    print(json.dumps({k:d.get(k) for k in ("control","port","events","m1_state","cpu_exceptions",
          "first_rtos_fault","coverage","qemu","wall_seconds","linux_banner","shell_banner")}))
    print("SysC",[(o[0],o[4]) for o in d["observations"] if int(o[2],16)==0x40d63c94 and int(o[4]) in (8,11,25,26,27,28)])
    ensure(d["completed"] and d["drained"] and not d["code"] and not d["monitor_errors"] and
           not d["first_rtos_fault"] and not d["stops"] and d["data_readback"] and
           all(cpu.get("IRQ") and set(cpu)<={"IRQ","SVC"} for cpu in d["cpu_exceptions"][:3]),
           "guest fault or incomplete run")
    if args.mode != "no-card":
        ensure(not d["m1_state"][0] & 255 and d["m1_state"][5] == 1, "writer or slot left active")
        if not flag and args.mode in ("full","omit-poc"):
            events = [int(o[4]) for o in d["observations"] if int(o[2],16)==0x40d63c94
                      and o[0]<d["events"][-1][0] and int(o[4]) in (25,27)]
            ensure(events[:2]==[25,27] and d["m1_state"][6:8]==[0,1],
                   "SysC did not advance to slot 1 unmount before ready")
    ensure(not failures,str(failures))
    print("PASS",args.m1_profile,"safe-flg" if flag else args.mode)


if __name__=="__main__":
    main()
