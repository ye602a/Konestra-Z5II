# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Real P0 + LI, private virtual exFAT, no hardware. Requires upstream QEMU."""
import argparse
import json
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
import menu
import native_menu
import menu_replay as proof
import menu_settings
from build import OUT, ensure, sha, verify


class SettingsDisplay(m2_base.Display):
    """Read both M4 labels from the live guest native menu."""
    def __init__(self, args, crc):
        super().__init__(args)
        self.plan = self.plan[:11] + menu_settings.plan(3)
        self.crc = crc
        self.checked = False

    def matches(self, state, step):
        if step.page == proof.HELLO:
            if state.get("count") != 7 or state.get("rows") != [*range(0x7fa0, 0x7fa6), 0x7ff3]:
                return False
            state = dict(state, count=2)
        return super().matches(state, step)

    def frame_ready(self, frame, step):
        if step.page != proof.HELLO:
            return super().frame_ready(frame, step)
        if (frame["width"], frame["height"]) != (1280, 960) or not 72 <= frame["rows"] <= 77:
            return False
        if self.settings_top is None:
            self.settings_top = frame["top"]
        if not self.checked:
            labels = [self.native_text(i) for i in (0x7fa4, 0x7fa5)]
            print("Settings native", labels, flush=True)
            expected = (["754 Observe (RO)", "Blocked 0 Inflight 0 ROM ?"] if self.args.ro else
                        [f"754 Active CRC {self.crc:08X}", "Blocked 0 Inflight 0 ROM OK"])
            ensure(labels == expected,
                   "unexpected M4 readout")
            self.checked = True
        return abs(frame["top"] - (self.settings_top + 77 * step.row)) <= 3


class ChineseDisplay(m2_base.Display):
    """The virtual card carries a portable Hello with a UTF-8 action."""
    def __init__(self, args):
        super().__init__(args)
        self.plan = self.plan[:12]
        self.checked = False

    def frame_ready(self, frame, step):
        if step.name == "hello":
            locale = self.qmp.words(0xa03058e28, 1)[0]
            print("native locale", locale, flush=True)
            ensure(locale == 8, "Simplified Chinese locale inactive")
            label = self.native_text(0x7fa0)
            print("native UTF16", repr(label), "RGB", frame["rgb"], flush=True)
            ensure(label == "焦AF", "UTF-8 action was corrupted")
        return super().frame_ready(frame, step)

    def present(self, item):
        super().present(item)
        if item["name"] == "hello":
            # The English bank returns the same UTF-16 but draws a missing
            # character. Pin the verified Simplified Chinese scanout as well.
            from PIL import Image
            with Image.open(self.folder/item["png"]) as image:
                glyph = image.convert("RGB").crop((267, 320, 317, 380))
            digest = sha(glyph.tobytes())
            ensure(digest == "16d46b524616d89c1a51eedcb25633223ef93bd77eabcbffc96798228359e52e",
                   "Simplified Chinese glyph mismatch")
            print("PASS native glyph", digest)
            self.checked = True


class PtpDisplay(m2_base.Display):
    """Separate instrumented guest. Only transport is simulated, no USB."""
    def stage(self, images, manifest):
        from build_m1_zplugin import encode_arm64_b, decode_arm64_b
        super().stage(images, manifest)
        eg = bytearray(images["eg"])
        vector, fixture = 0x401d000c, 0x401dc000
        old = decode_arm64_b(vector, struct.unpack_from("<I", eg, vector-verify.BASE)[0])
        ensure(0x401d0000 <= old < fixture, "bad handoff")
        script = self.folder / "fixture.ld"
        script.write_text("ENTRY(vectors) SECTIONS { . = 0x401dc000; .text : { *(.fixture) *(.text*) } "
                          ".rodata : { *(.rodata*) } /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) } }")
        path = self.folder / "fixture.bin"
        subprocess.run(["clang", "--target=aarch64-none-elf", "-Oz", "-ffreestanding",
                        "-mgeneral-regs-only", "-nostdlib", "-fuse-ld=lld", f"-DORIGINAL={old}",
                        f"-Wl,-T,{script},--oformat=binary", Path(__file__).with_name("m4_ptp_fixture.c"),
                        "-o", path], check=True)
        blob = path.read_bytes()
        pos = fixture-verify.BASE
        ensure(len(blob) <= 4096 and not any(eg[pos:pos+4096]), "PTP probe overlap")
        eg[pos:pos+len(blob)] = blob
        for i, va in enumerate((vector, 0x4080414c, 0x40804188, 0x4080452c, 0x4080423c)):
            struct.pack_into("<I", eg, va-verify.BASE, encode_arm64_b(va, fixture+4*i))
        images["eg"] = bytes(eg)

    def survey(self, qmp, stats, ticks):
        # Track temporary native allocations independently of the Port
        # watermarks. Read-only QMP samples, no allocator interception.
        handle = menu.ptr(qmp.words(0xa033664e0, 2))
        ensure(menu.ddr(handle), "missing General handle")
        start = time.monotonic()
        previous = None
        while time.monotonic()-start < 85:
            current = (menu.ptr(qmp.words(handle+16, 2)), bool(stats.shell))
            if current != previous:
                print("PTP pool/sample", round(time.monotonic()-start, 2), *current, flush=True)
                previous = current
            if stats.first_error or (stats.shell and time.monotonic()-start >= 45):
                break
            time.sleep(.25)
        return []


def synthetic(p0):
    # Change one finite FP16 sign in the first variable span in memory only.
    eg = verify.read_eg(p0)
    start = 0x425f00b0 - verify.BASE
    body = bytearray(eg[start:start+1540550])
    ensure(zlib.crc32(body) == 0xa00b1350, "wrong ROM")
    body[59] ^= 0x80
    header = struct.pack("<4s8I24x", b"Z8M1", 1, 4, 0, len(body), zlib.crc32(body), 0, 176, 754)
    return header + struct.pack("<I", zlib.crc32(header)) + body


def run(args):
    args.profile = args.m1_profile = "m4-furrykon"
    pinned = args.case in ("Q3-m4-pinned", "Q3-m4-pinned-format", "Q3-m4-eject")
    eject = args.case == "Q3-m4-eject"
    chinese = args.case == "Q3-m4-cjk"
    args.m1_build = (OUT / "r158" / ("eject" if eject else "pinned")) if pinned else OUT / args.profile
    manifest = json.loads((args.m1_build / "manifest.json").read_bytes())
    safe = args.case in ("Q2", "Q2-long", "Q2-8k")
    formatting = args.case in ("Q3-m4-format", "Q3-m4-pinned-format")
    vnvm = args.case == "Q3-m4-vnvm"
    if formatting or vnvm:
        args.case = "Q3-format" if formatting else "Q3-vnvm"
    args.mode, args.seconds, args.settle = "full", 135, 85 if safe else 15
    args.ro = args.case in ("Q3-m4-observe", "Q3-m4-long")
    pool = args.case in ("Q3-m4-pool", "Q3-m4-trace")
    if args.case=="Q3-ptp" or pool:
        args.settle = 2
    args.observe = args.menu = args.ui_fixture = args.gui_shim = args.blank_nand = args.debug = False
    args.single = args.abstract_sockets = True
    args.extra, args.hold_ms, args.scratch = 0, 240, tempfile.gettempdir()
    package = synthetic(args.p0)
    args.fk_digest = sha(package)
    crc = zlib.crc32(package[64:])

    def stage(root):
        files = {}
        for name in (card.FRAG, card.RECIPE, card.BOOT, card.PORT, card.HELLO,
                     "FENESTRA/demo.wlm", "qemu/m3_probe.wlm"):
            data = (root / name).read_bytes()
            ensure(sha(data) == manifest["files"][name]["sha256"], name)
            files["FENESTRA/m3_probe.wlm" if name.endswith("probe.wlm") else name] = data
        if args.case=="Q3-upstream-wlm":
            del files[card.HELLO], files["FENESTRA/demo.wlm"]
            probe = files.pop("FENESTRA/m3_probe.wlm")
            for name, digest in m2_base.M3_GOLDEN.items():
                data = (args.golden_dir / name).read_bytes()
                ensure(sha(data)==digest and struct.unpack_from("<Q",data,108)[0]==0x370000,name)
                files["FENESTRA/"+name] = data
                print("verified", name, digest)
            files["FENESTRA/m3_probe.wlm"] = probe
        if chinese:
            import hashlib
            data = bytearray(files[card.HELLO])
            ensure(data.count(b"Press\0")==1, "unknown Hello action")
            data = data.replace(b"Press\0","焦AF\0".encode())
            data[56:88] = hashlib.sha256(data[128:]).digest()
            files[card.HELLO] = bytes(data)
            # C 1.20 language property 26 selects Simplified Chinese (index 8).
            # An English bank can show a missing glyph even for valid UTF-16.
            header = struct.pack("<4sII", b"LANG", 1, 4)
            value = struct.pack("<I", 26)
            files["FENESTRA/LANG.CFG"] = header + struct.pack("<I", zlib.crc32(header+value)) + value
        if args.ro:
            flag = "OBSERVE.FLAG" if args.case=="Q3-m4-long" else "OBSERVE.FLG"
            files["FURRYKON/"+flag] = b"1"
        files["FWEXT/PCNNP754.BIN"] = package
        files["FURRYKON/Z5II.REQ"] = b"3"
        if formatting:
            files["DCIM/100NCZ52/DSC_0001.JPG"] = b"test photo"
            files["MISC/TEST.DAT"] = b"test data"
            files["SAPPLED.BIN"] = b"keep"
        if vnvm:
            files["FENESTRA/VNVM.ON"] = b"1"
        if safe:
            files["SAFE.FLAG" if args.case == "Q2-long" else "SAFE.FLG"] = b"1"
        if formatting:
            args.original = {k:v for k,v in files.items() if k not in (card.FRAG, card.RECIPE)}
        return files

    def readback(qmp, state):
        if args.case=="Q3-ptp":
            state["ptp"] = qmp.words(boot.CTRL+0x800, 30)
        state["supervisor"] = qmp.words(boot.CTRL+0x7a0, 16)
        state["boot_stats"] = qmp.words(boot.CTRL+0x758, 10)
        state["writer_rc"] = qmp.words(boot.CTRL+0x780, 8) if formatting else qmp.words(boot.CTRL+0x6d4, 1)
        state["window"] = qmp.words(boot.CTRL+0x6d8, 1)
        pointer = menu.ptr(qmp.words(boot.CTRL+0x750, 2))
        state["observer"] = bool(pointer)
        if pointer and menu.ddr(pointer):
            state["model"] = qmp.words(pointer+0x80, 10)
            state["telemetry"] = qmp.words(pointer+0x280, 32)
            state["gate"] = qmp.words(pointer+0x36c, 3)
            state["staging"] = any(qmp.words(pointer+0x380, 2))
            state["nc_word"] = qmp.words(0xa013cc0b0+56, 1)
        if state.get("port"):
            port = int(state["port"]["port"], 16)
            meta = manifest["port"]
            state["services"] = qmp.words(port+meta["full_offsets"]["z5_full_diag"], 15)
            state["pools"] = qmp.words(port+meta["pools_offset"], 8)
            if "pool_sample_offset" in meta:
                state["pool_sample"] = qmp.words(port+meta["pool_sample_offset"], 3)
            state["probe"] = qmp.words(port+meta["extra_offset"], 22)
            for name, va in (("pool_free", 0xa033664e0), ("heap_free", 0xa03366500)):
                h = menu.ptr(qmp.words(va, 2))
                state[name] = menu.ptr(qmp.words(h+16, 2))

    def make_card(work, volumes, mode):
        sd, extents = m2_exfat.make(work, volumes, mode)
        (args.out / "written.img").hardlink_to(sd)
        return sd, extents

    args.m2_inputs, args.readback = stage, readback
    with tempfile.TemporaryDirectory() as tmp:
        args.out = Path(tmp)
        if args.case in ("Q3-m4-trace","Q3-m4-long"):
            plugin, log = args.out/"pool.so", args.out/"pool.log"
            flags = subprocess.check_output(["pkg-config","--cflags","glib-2.0"],text=True).split()
            subprocess.run(["gcc-13","-shared","-fPIC","-O2","-Wall","-Werror",
                            "-I",args.lab/"qemu/include/qemu",*flags,
                            Path(__file__).with_name("m4_pool_trace.c"),"-o",plugin],check=True)
            args.pool_trace = f"{plugin},out={log}"
        display = None if safe or args.case=="probe" else m2_base.Display(args)
        if args.case=="Q3-ptp":
            display = PtpDisplay(args)
        if chinese:
            display = ChineseDisplay(args)
        if eject:
            display.survey = lambda qmp, stats, ticks: []
        if pool:
            display.survey = PtpDisplay.survey.__get__(display)
        if args.case == "Q3-settings" or args.ro:
            display = SettingsDisplay(args, crc)
        if display:
            survey = display.survey

            def supervised(qmp, stats, ticks):
                print("startup", qmp.words(boot.CTRL+0x758,10),
                      "M4", qmp.words(boot.CTRL+0x7a0,16),flush=True)
                return survey(qmp,stats,ticks)

            display.survey = supervised
        d = boot.run(args, display=display, stats_class=native_menu.Trace if display else boot.Stats,
                     make_card=make_card)
        print(json.dumps({k: d.get(k) for k in (
            "qemu", "li_units", "shell_banner", "first_rtos_fault", "stops", "cpu_exceptions",
            "monitor_errors", "supervisor", "boot_stats", "writer_rc", "window", "coverage", "observer", "model", "telemetry", "gate", "staging",
            "nc_word", "services", "pools", "pool_sample", "probe", "pool_free", "heap_free", "control")}))
        if args.case=="Q3-ptp":
            print("Guest PTP response words", d["ptp"])
            ensure(d["model"][3]==5 and d["telemetry"][5:9]==[1, 1, 0xa00b1350, 0xa00b1350] and
                   not d["telemetry"][20] and d["telemetry"][23]&8 and not d["gate"][0] and
                   not d["staging"], "ROM recovery on injected stop")
            print("PASS supervisor stop -> verified ROM rollback and gate reopened")
            ensure(d["completed"] and not d["first_rtos_fault"] and not d["stops"] and
                   not d["monitor_errors"] and not d["code"], "guest fault")
            for i in range(5):
                reply = d["ptp"][i*6:i*6+6]
                identity = [int.from_bytes(b"FX10", "little"), 1] if i in (0, 2) else [0x33424b46, 2]
                ensure(reply[:3]==identity+[4096] and reply[4:]==[0, 0x2001], "bad guest PTP")
            return
        if pinned:
            tail = d["boot_stats"][4]
            ensure(8400000 <= tail <= 8574000 and d["supervisor"][14] == 0 and
                   d["boot_stats"][5:8] == [7,0,0] and d["supervisor"][11]==1,
                   "released stage not pinned at physical tail")
            print("Pinned after release",tail,"settled",d["supervisor"][15], flush=True)
        if eject:
            ensure(d["completed"] and not d["first_rtos_fault"] and not d["stops"] and
                   not d["monitor_errors"] and not d["code"] and d["boot_stats"][0]==2 and
                   d["model"][3]==5 and d["telemetry"][5:9]==[1,1,0xa00b1350,0xa00b1350] and
                   not d["telemetry"][20] and not d["gate"][0] and not d["staging"],
                   "active generation loss did not restore ROM")
            print("PASS active slot generation loss -> ROM", flush=True)
            return
        if getattr(args,"pool_trace",None):
            lines = log.read_text().splitlines()
            print(lines[-1])
            ensure(lines[-1].startswith("U29 stores=") and "stores=0 " not in lines[-1] and
                   lines[-1].endswith(" NC bytes=" + ("0" if args.ro else "1540550")),
                   "unexpected U29 NC store trace")
        if pool:
            if args.case=="Q3-m4-trace":
                print("\n".join(lines))
                ensure(any("delta=72240" in line for line in lines),"no 72240 allocation")
            ensure(d["completed"] and not d["first_rtos_fault"] and d["shell_banner"] and
                   not d["stops"] and not d["monitor_errors"] and not d["code"] and
                   d["control"]["result"]==0 and d["model"][3]==7 and d["telemetry"][5:7]==[1,0]
                   and d["boot_stats"][7]==0 and not d["staging"], "pool survey")
            return
        if args.case=="probe":
            ensure(d.get("model") and d["model"][3]==7, "probe inactive")
            return
        ensure(d["completed"] and d["drained"] and not d["code"] and not d["monitor_errors"] and
               not d["first_rtos_fault"] and not d["stops"] and d["data_readback"] and
               d["li_units"] == 13369 and d["shell_banner"] and
               all(cpu.get("IRQ") and set(cpu) <= {"IRQ", "SVC"} for cpu in d["cpu_exceptions"][:3]),
               "guest fault or incomplete run")
        if safe:
            ensure(d["control"]["gate"] == 4 and not d.get("port") and not d["observer"] and
                   all(not d["coverage"][name][0] for name in (card.BOOT, card.PORT, "FWEXT/PCNNP754.BIN")),
                   "SAFE bypass")
            return
        m2_base.vnvm_records(args.out / "written.img", None, probe=True)
        ensure(not display.failed and len(d["menu"]) == len(display.plan), "incomplete menu")
        if not (args.ro or chinese or args.case == "Q3-settings"):
            from PIL import Image, ImageChops
            one = Image.open(args.out/"first.png").convert("RGB")
            play = next(item for item in d["menu"] if item["name"]=="play")
            two = Image.open(args.out/play["png"]).convert("RGB")
            delta = ImageChops.difference(one,two)
            box = delta.getbbox()
            ensure(box and not any(play["frame"]["scene"][10:14]), "no OpenVG draw")
            delta.paste((0,0,0),(276,478,1094,786))
            ensure(not delta.getbbox(), "scene spill")
            print("PASS OpenVG changed pixels confined to", box)
        if pinned:
            ensure(d["control"]["gate"]==42 and not d["control"]["result"] and d["boot_stats"][1]==1,
                   "slim menu unavailable after pinned stage")
        if args.case == "Q3-settings" or args.ro or chinese:
            ensure(display.checked, "missing Settings readout")
        ensure(d["pools"][1] == d["pools"][3] == d["heap_free"] > 0, "Heap delta")
        diag = d["services"]
        if formatting:
            ensure(d["writer_rc"] == [0, 0x04320080, 42, 1]*2 and diag[12:] == [2, 0, 9]
                   and d["window"] == [0], "Safe Format returns")
            args.original["FENESTRA/DATA/M3_PROBE/CHECK.BIN"] = b"M3RW"
            m2_base.verify_format(args.out / "written.img", args.original)
        if vnvm:
            remaining, reserve = d["boot_stats"][-2:]
            ensure(reserve == m2_base.M3_VNVM_RESERVE + 1048576 and not d["pools"][6], "VNVM reserve/OOM")
            if diag[0] == 1:
                ensure(remaining < 7864320+reserve and not diag[10] and d["writer_rc"] == [0], "VNVM refusal")
                m2_base.vnvm_records(args.out / "written.img", None, refused=True)
                print("PASS VNVM low RAM refusal; no NVM output")
            else:
                ensure(diag[0]==3 and d["writer_rc"]==[257] and diag[10]>=2, "VNVM writes")
                m2_base.vnvm_records(args.out / "written.img", 0)
                print("PASS VNVM both records")
        # R141 uses z5_vnvm_alloc for the scene store even without VNVM.
        # Check its runtime floor separately from the stricter stage budget.
        ensure(min(d["pool_free"],d["pools"][2],d["supervisor"][7])>=7864320
               and not d["pools"][6], "M3 runtime floor/OOM")
        ensure(d["pools"][7]>= (7864320 if diag[0]==3 or d["supervisor"][13] else 8126464), "post-menu budget")
        if "pool_sample_offset" in manifest["port"]:
            total, largest, tail = d["pool_sample"]
            ensure(0 < max(largest, tail) <= total <= 0xb00000 and min(largest, tail)>0, "pool stats")
        ensure(diag[:3] == [3 if vnvm and diag[0]==3 else 1, 0, 1] and d["probe"][:3] == [6, 0, 37 if "pool_sample_offset" in manifest["port"] else 35], "M3 services")
        ro = d["supervisor"]
        ensure(ro[0]==0x4f52344d and ro[7] and ro[11]==1 and d["boot_stats"][0]==1, "supervisor")
        if args.ro:
            ensure(ro[1]==ro[9]==2 and not ro[8] and not any(d["gate"]) and
                   not any(d["telemetry"][5:7]) and not d["telemetry"][22] and
                   d["telemetry"][23]&256 and not d["coverage"]["FWEXT/PCNNP754.BIN"][0]
                   and not d["staging"] and d["nc_word"]==[struct.unpack_from("<I", package, 120)[0]^0x80000000],
                   "observe-only violation")
            return
        ensure(d["boot_stats"][7]==0 and ro[12]>0 and ro[13]>=8126464, "startup timing or budget")
        print("unmonitored_window_us",d["boot_stats"][7],"supervisor_lead_us",ro[12],"staging_free",ro[13])
        ensure(not ro[1] and ro[8:10]==[1,1] and d["boot_stats"][5:7]==[7,0], "supervised start")
        ensure(d["model"][3:6] == [7, 0, 0] and d["telemetry"][5:8] == [1, 0, crc] and
               not d["staging"] and d["nc_word"] == [struct.unpack_from("<I", package, 120)[0]],
               "754 commit/readback/release")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    for option in ("p0", "li", "lab", "qemu"):
        parser.add_argument("--"+option, type=Path, required=True)
    parser.add_argument("--golden-dir", type=Path)
    parser.add_argument("--case", choices=("Q3-m4-pinned","Q3-m4-pinned-format","Q3-m4-eject","Q3-m4-cjk","Q3-m4-pool", "Q3-m4-trace", "Q3-m4-observe",
                                           "Q3-m4-long", "Q3-upstream-wlm", "Q2-8k", "Q3-m4-format", "Q3-m4-vnvm", "Q2", "Q2-long", "Q3-settings", "Q3-m4-furrykon", "probe", "Q3-ptp"), required=True)
    options = parser.parse_args()
    case = options.case
    run(options)
    print("PASS", case)
