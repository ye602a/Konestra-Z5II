#!/usr/bin/env python3
"""Cold boot an SD-only upgrade with a hash-pinned existing M1 NOR in RAM."""
import argparse
import json
from pathlib import Path
import struct
import tempfile
import zlib

import boot
import card
import native_menu
from build import (OUT, FK_SHA, M1_CORE_SHA, M1_HELLO_SHA, as_json, ensure, read_fk,
                   sha, verify)

FK = "FENESTRA/fk754.wlm"
MODEL = "FWEXT/PCNNP754.BIN"
PHYSICAL = "abb308a250f77d874f9b78355432a7e27d91341d56a5e4f85a37e4f3662918a9"
LOCAL = "3617cfbee1dec263a88d50e36cf73e75fc02bcb9bccaf1281155b27f74d5270e"


def synthetic():
    payload = bytes(1540614 - 64)
    header = struct.pack("<4s8I24x", b"Z8M1", 1, 4, 0, len(payload), zlib.crc32(payload), 0, 176, 754)
    return header + struct.pack("<I", zlib.crc32(header)) + payload


def nor_inputs(root, local):
    fragment = (root / card.FRAG).read_bytes()
    recipe = verify.profile(root / card.RECIPE)
    ensure(sha(fragment) == recipe["fragment_sha256"] in (PHYSICAL, LOCAL), "unexpected M1 fragment")
    if not local and sha(fragment) == LOCAL:
        # 4921333 changed only menu.c, which participates in the static tag.
        # Recover R114 in RAM only, requiring an exact full-fragment digest.
        fragment = fragment.replace(b"m1-9f9e9f87", b"m1-164b5e99")
        ensure(sha(fragment) == PHYSICAL, "R114 fragment mismatch")
        recipe.update(fragment_sha256=PHYSICAL, build_tag="m1-164b5e99")
    return {card.FRAG: fragment, card.RECIPE: as_json(recipe)}


def stage(root, args):
    manifest = verify.profile(root / "manifest.json")
    ensure(manifest["sd_only"] and manifest["m1_profile"] == "m1-menu" and
           manifest["nor_units"] == [31, 51, 128, 214] and
           manifest["external_module_sha256"] == FK_SHA, "wrong SD build")
    files = nor_inputs(args.nor, args.local)
    for name in (card.BOOT, card.PORT, card.HELLO):
        data = (root / name).read_bytes()
        ensure(manifest["files"][name] == dict(bytes=len(data), sha256=sha(data)), name)
        files[name] = data
    ensure(sha(files[card.BOOT]) == M1_CORE_SHA and sha(files[card.HELLO]) == M1_HELLO_SHA,
           "Core or hello mismatch")
    args.fk_digest = None
    if args.case != "hello":
        files[FK] = read_fk(args.fk754 or root / FK)
        args.fk_digest = sha(files[FK])
        if args.case == "corrupt":
            files[FK] = files[FK][:-1] + bytes([files[FK][-1] ^ 1])
        else:
            files[MODEL] = synthetic()
    print("NOR", sha(files[card.FRAG]), "case", args.case, flush=True)
    return files


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for arg in ("p0", "li", "lab"):
        ap.add_argument("--" + arg, type=Path, required=True)
    ap.add_argument("--nor", type=Path, default=OUT / "m1")
    ap.add_argument("--build", type=Path, default=OUT / "m2-sd")
    ap.add_argument("--fk754", type=Path)
    ap.add_argument("--exfat", action="store_true")
    ap.add_argument("--local", action="store_true", help="use the local fragment verbatim")
    ap.add_argument("--case", choices=("hello", "stream", "corrupt"), required=True)
    args = ap.parse_args()
    args.m1_build, args.m1_profile = args.build.resolve(), "m1-menu"
    args.m2_inputs = lambda root: stage(root, args)
    args.mode, args.seconds, args.settle = "full", 90, 12
    args.observe = args.single = True
    args.menu = args.ui_fixture = args.gui_shim = args.blank_nand = args.debug = False
    args.extra, args.hold_ms = 0, 240
    with tempfile.TemporaryDirectory(prefix="m2-screen-") as temp:
        args.out = Path(temp)
        display = native_menu.Display(args) if args.case == "hello" else None

        def make(tmp, volumes, mode):
            if args.exfat:
                import m2_exfat
                return m2_exfat.make(tmp, volumes, mode)
            return card.make(tmp, volumes, "folders" if MODEL in volumes else mode)

        d = boot.run(args, display=display, stats_class=native_menu.Trace if display else boot.Stats,
                     make_card=make)
        print(json.dumps({k: d.get(k) for k in ("control", "port", "sessions", "events", "m1_state",
              "power_polls", "power_snapshot", "cpu_exceptions", "first_rtos_fault", "coverage", "qemu", "wall_seconds",
              "linux_banner", "shell_banner", "li_units", "data_readback", "stops", "monitor_errors")}))
        ensure(d["completed"] and d["drained"] and not d["code"] and not d["monitor_errors"] and
               not d["first_rtos_fault"] and not d["stops"] and d["data_readback"] and
               all(cpu.get("IRQ") and set(cpu) <= {"IRQ", "SVC"} for cpu in d["cpu_exceptions"][:3]),
               "guest fault or incomplete run")
        if display:
            print("frames", len(d["menu"]), "last", d["menu"][-1]["ui"] if d["menu"] else None)
            failures = native_menu.proof.check(d, verify.profile(args.build / "manifest.json"),
                                               args.out, args.lab / "scanout")
            ensure(not failures, str(failures))
        elif args.case == "corrupt":
            ensure(d["control"]["result"] == 10 and not d.get("sessions") and
                   not d["port"]["prepared"], "corrupt package ran")
        else:
            ensure(d["port"]["prepared"] == 3 and d["control"]["gate"] == 42 and
                   d["port"]["short_alias"] == 0 and d["coverage"][FK] == [16, 16] and
                   d["power_polls"] > 1 and d["li_units"] == 13369, "module launch")
            row = d["sessions"][1]
            ensure(row["stage"] == 6 and not row["status"] and row["entries"] == row["exits"] ==
                   row["returns"] and not row["spsr"] & 15, "EL0 execution")
            if not args.exfat and row["open_status"] == 0x80001001:
                ensure(row["log_class"] == 8 and row["path_mask"] == 0x4f and row["absent"] == 4 and
                       row["requests"][9] == [22, 3, 1, 8] and d["coverage"][MODEL] == [0, 3010],
                       "ambiguous open")
                print("FAT32 rejected the path, no streaming")
            else:
                ensure(row["log_class"] == 3 and row["returns"] == 3040 and
                       row["open_status"] == 0x80000010 and row["path_mask"] == 0xfff and
                       (row["file_opens"], row["absent"], row["closes"]) == (20, 19, 1) and
                       d["coverage"][MODEL] == [3010, 3010], "incomplete stream")
        print("PASS", args.case)


if __name__ == "__main__":
    main()
