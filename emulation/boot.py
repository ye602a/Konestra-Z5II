#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Launch a fresh, isolated QEMU guest. No writable firmware files or device I/O."""
import argparse
from collections import Counter, deque
from contextlib import ExitStack
import fcntl
import json
import os
from pathlib import Path
import re
import resource
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "host"))
from build import verify, ensure, sha, OUT, LOCK
import card
import verdict

LOADER_CODE_SHA = "547cd90db295a6f680f2cf70e02bf7bf64eab299a3d6af92e8adaae0a5cc1b10"
LOADER_CODE_SIZE = 0xE0000  # Units 0..13 (Unit 14..15 hold per-body DRAM training data)
LI_SHA = "59be11e23d53025c3fb1e5c6471b09911894effa061313aaa06627ed89f350ae"
CTRL = 0x401ff000
ALIAS = 0x70000000
CONTROL_NAMES = "state gate reserve0 reserve1 drive stage result abi flags progress alias_lo alias_hi".split()
TRACE_NAMES = "magic version phase result entries seen prepared current native_error fault drive loader_flags".split()
MODES = card.MODES


def guest_images(args, files):
    ensure(args.p0.stat().st_size == verify.P0_SIZE and args.li.stat().st_size == 27379712,
           "wrong P0 or LI length")
    with args.p0.open("rb") as source:
        loader = source.read(0x160000)
        eg = source.read(verify.END - verify.BASE)
        source.seek(0x5980000)
        snor = bytearray(source.read(0x2680000))
    ensure(len(loader) == 0x160000 and sha(loader[:LOADER_CODE_SIZE]) == LOADER_CODE_SHA
           and len(snor) == 0x2680000, "P0 loader code (Units 0..13) or SNOR_USER mismatch")
    p = verify.profile()
    verify.verify(p, eg)
    li = args.li.read_bytes()
    ensure(sha(li) == LI_SHA, "unrecognized C 1.20 LI")
    tools = args.lab / "patches_src" / "z5ii-tools"
    for filename, digest in (("snor_user_build.py", "e4cd719fc0c63ab3ea2ada8387c97afb6498fc9951dd34ac93187b073952d1b9"),
                             ("nand_provision.py", "55a05f6b2de202b5efe5fd3ae9e92cdb5be6afd422585850fbdbd574c71c3d46")):
        ensure(sha((tools/filename).read_bytes()) == digest, "unrecognized emulator fixture")
    sys.path.insert(0, str(tools))
    stock = eg
    import snor_user_build as sn
    for addr, blob in zip((sn.KERNEL_ADDR, sn.DTB_ADDR, sn.INITRD_ADDR), sn.split_li(li), strict=True):
        sn.put(snor, addr, blob, "LI member")
    if args.mode != "stock":
        recipe = json.loads(files[card.RECIPE], object_pairs_hook=verify.unique)
        frag = bytearray(files[card.FRAG])
        if recipe.get("schema") == "fenestra-z5ii.m1-fragment/v1":
            from build_m1_zplugin import materialize
            eg = materialize(eg, frag, recipe, args.m1_profile)
            return {"loader": loader, "eg": eg, "snor": snor, "stock": stock, "li": li}
        origin, site = int(recipe["origin"], 16), int(recipe["site"], 16)
        off = recipe["missing_word_offset"]
        ensure(recipe["firmware"] == verify.EG_SHA and recipe["fragment_sha256"] == sha(frag)
               and recipe["schema"] == "fenestra-z5ii.qemu-fragment/v1"
               and site == verify.number(p["extensions"]["loader.system-dispatch"])
               and origin == 0x401fd000 and int(recipe["control"], 16) == CTRL
               and 8 <= len(frag) <= CTRL-origin and off == 4 and frag[off:off+4] == bytes(4)
               and not any(verify.view(eg, origin, CTRL-origin)), "unusable emulation fragment")
        frag[off:off+4] = verify.view(eg, site, 4)
        image = bytearray(eg)
        image[origin-verify.BASE:origin-verify.BASE+len(frag)] = frag
        ensure(not (origin - site) % 4 and abs(origin-site) < 0x8000000, "branch reach")
        struct.pack_into("<I", image, site-verify.BASE, 0x14000000 | (((origin-site)//4) & 0x3ffffff))
        eg = image
    return {"loader": loader, "eg": eg, "snor": snor, "stock": stock, "li": li}


def sealed_files(stack, images):
    handles = {}
    for name, data in images.items():
        fd = os.memfd_create("z5-" + name, os.MFD_CLOEXEC | os.MFD_ALLOW_SEALING)
        stack.callback(os.close, fd)
        ensure(os.write(fd, data) == len(data), "short write to anonymous file")
        os.lseek(fd, 0, os.SEEK_SET)
        fcntl.fcntl(fd, fcntl.F_ADD_SEALS,
                    fcntl.F_SEAL_GROW | fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_WRITE | fcntl.F_SEAL_SEAL)
        handles[name] = fd
    return {k: f"/proc/self/fd/{v}" for k, v in handles.items()}, tuple(handles.values())


class QMP:
    def __init__(self, stack, path, child):
        self.s = stack.enter_context(socket.socket(socket.AF_UNIX, socket.SOCK_STREAM))
        self.s.settimeout(10)
        start = time.monotonic()
        while child.poll() is None:
            try:
                self.s.connect(str(path))
                break
            except OSError:
                if time.monotonic() - start > 20:
                    raise TimeoutError("QMP not listening")
                time.sleep(.04)
        else:
            raise RuntimeError("QEMU exited during startup")
        self.file = stack.enter_context(self.s.makefile("rb"))
        ensure("QMP" in json.loads(self.file.readline()), "invalid QMP")
        self.call("qmp_capabilities")

    def call(self, name, **args):
        self.s.sendall(json.dumps(dict(execute=name, arguments=args)).encode() + b"\n")
        while True:
            message = json.loads(self.file.readline())
            if "error" in message:
                raise RuntimeError(message["error"]["class"])
            if "return" in message:
                return message["return"]

    def hmp(self, command, cpu=0):
        return self.call("human-monitor-command", **{"command-line": command, "cpu-index": cpu})

    def words(self, address, count, cpu=0, physical=False):
        op = "xp" if physical else "x"
        reply = self.hmp(f"{op} /{count}wx 0x{address:x}", cpu)
        matches = re.findall(r"\b0x([0-9a-fA-F]{8})\b", reply)
        return [int(s, 16) for s in matches] if len(matches) == count else []

    def pc(self, cpu):
        regs = self.hmp("info registers", cpu)
        return {k: v for k, v in re.findall(r"\b(PC|X30|SP)\s*=([0-9a-fA-F]+)", regs)}


class Stats:
    def __init__(self):
        self.exc = [Counter() for _ in range(4)]
        self.dma = Counter()
        self.blocks = set()
        self.protocol = Counter()
        self.first_error = []
        self.stops = 0
        self.attached = self.linux = self.shell = self.handoff = False
        self.lines = deque(maxlen=20)
        self.hits = {}
        self.site_count = 0
        self.events = []
        self.errors = []
        self.started = time.monotonic()

    def drain(self, stream, handler):
        try:
            handler(stream)
        except Exception as exc:
            self.errors.append(type(exc).__name__)
        finally:
            stream.close()

    def monitor(self, stream):
        exc = re.compile(rb"Taking exception \d+ \[([^]]+)\] on CPU ([0-3])")
        read = re.compile(rb"sdcard_read_block addr 0x([0-9a-f]+) size 0x([0-9a-f]+)")
        dma = re.compile(rb"Z63_SD: DMA #\d+ CMD(\d+) arg=0x[0-9a-f]+ (READ|WRITE) \d+ B mode=(\w+)")
        extra = 0
        for line in stream:
            if line.startswith(b"Z5HIT "):
                _, name, *hits = line.decode("ascii").split()
                self.hits[name] = list(map(int, hits))
                continue
            if line.startswith(b"Z5DONE "):
                self.site_count = int(line.split()[1])
                continue
            if line.startswith(b"Z5OBS ") and len(self.events) < 200:
                parsed = line.decode().strip().split()[1:]
                if len(parsed) == 7:
                    self.events.append([round(time.monotonic()-self.started, 3), *parsed])
                continue
            if b"Taking exception" in line:
                m = exc.search(line)
                if not m and not self.errors:
                    self.errors.append("exception parse")
                if m:
                    kind, cpu = m[1].decode(), int(m[2])
                    self.exc[cpu][kind] += 1
                    if cpu < 3 and ("Abort" in kind or "Undefined" in kind) and not self.first_error:
                        self.first_error.append([cpu, kind])
                        extra = 6
            elif extra:
                extra -= 1
                if re.search(rb"(?:FAR |ELR |ESR |with ESR|to EL\d PC)", line):
                    self.first_error.append(line.strip().decode("ascii", "replace")[:100])
            if b"sdcard_read_block " in line:
                m = read.search(line)
                if m:
                    addr, n = int(m[1], 16), int(m[2], 16)
                    self.blocks.update(range(addr//512, (addr+n+511)//512))
            elif b"Z63_SD:" in line:
                if b"attached Slot 1" in line:
                    self.attached = True
                m = dma.search(line)
                if m:
                    self.dma[" ".join(x.decode() for x in m.groups())] += 1
                elif b"attached" not in line:
                    self.protocol["sd_other"] += 1
            elif b"Z63_LI_BOOT:" in line:
                self.handoff = True
            if b"Z63_STOP" in line or b"UNMODELLED" in line:
                self.stops += 1
            if b"qemu-system-aarch64:" in line and b"Taking exception" not in line and b"body " not in line:
                self.lines.append(line.decode(errors="replace").strip()[:200])

    def serial(self, stream):
        for line in stream:
            if b"Linux version" in line or b"Booting Linux" in line:
                self.linux = True
            if b"BusyBox" in line or b"starting pid" in line or b"Welcome to" in line:
                self.shell = True


def collect(qmp):
    # During the EL0 handoff, CPU0 can temporarily use private page tables.
    # Sample another RTOS core only on an unmapped virtual control page.
    for cpu in range(3):
        ctrl = qmp.words(CTRL, 12, cpu)
        if ctrl:
            break
    state = dict(zip(CONTROL_NAMES, ctrl))
    if state.get("abi") != 3:
        return {"state": state.get("state", -1)}
    res = {"state": state["state"], "control": state}
    words = qmp.words(CTRL + 256, 34, cpu)
    if words and words[0] == 0x5135535a:
        port = dict(zip(TRACE_NAMES, words))
        port["short_alias"], port["inspected"] = words[32:34]
        port.update(core=hex(words[12] | (words[13] << 32)), port=hex(words[14] | (words[15] << 32)))
        for name, i in (("hello", 16), ("furrykon", 24)):
            obj = dict(zip(("size", "image", "entry", "kind", "caps", "prepared"), words[i:i+6]))
            obj["base"] = hex(words[i+6] | (words[i+7] << 32))
            port[name] = obj
        res["port"] = port
        if port["phase"] >= 4:
            res["sessions"] = []
            for i in range(2):
                record = qmp.words(CTRL + 512*(i+1), 128, cpu)
                if len(record) != 128 or not record[0]:
                    continue
                cols = ("stage status returns interrupted sequence op sub reply ui_count app_phase file_opens "
                        "absent closes task_id faults checks context_errors result entries exits spsr open_status").split()
                row = dict(zip(cols, record))
                row["path_mask"], row["log_class"] = record[126:128]
                for k, pos in zip(("base", "esr", "elr", "far"), (22, 24, 26, 28)):
                    row[k] = hex(record[pos] | record[pos+1] << 32)
                row["requests"] = [record[j:j+4] for j in range(30, 126, 4) if record[j]]
                res["sessions"].append(row)
    return res


def shutdown(child):
    if child.poll() is None:
        child.terminate()
        try:
            child.wait(timeout=5)
        except subprocess.TimeoutExpired:
            child.kill()
            child.wait()


def run(args, *, make_card=card.make, stats_class=Stats, display=None):
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    os.umask(0o077)
    override = getattr(args, "qemu", None)
    exe = override.resolve(strict=True) if override else args.lab / "qemu" / "build" / "qemu-system-aarch64"
    root = getattr(args, "m1_build", None) or (OUT / "ui" if display else OUT)
    manifest = (root / "manifest.json").read_bytes()
    profile_id = verify.digest(verify.DEFAULT.read_bytes())
    m2 = getattr(args, "m2_inputs", None)
    files = m2(root) if m2 else card.inputs(args.poc, root)
    ensure(manifest == (root / "manifest.json").read_bytes(), "build changed during staging")
    stats = stats_class()
    with ExitStack() as stack:
        tmp = Path(stack.enter_context(tempfile.TemporaryDirectory(dir=getattr(args, "scratch", "/tmp"), prefix="fenestra-card-")))
        volumes = ({k: v for k, v in files.items() if not k.startswith("qemu/")}
                   if m2 else card.layout(files, args.mode))
        sd, extents = make_card(tmp, volumes, args.mode)
        images = guest_images(args, files)
        if display:
            display.stage(images, json.loads(manifest, object_pairs_hook=verify.unique))
        paths, fds = sealed_files(stack, images)
        loader_digest = sha(images["loader"])
        del images
        abstract = getattr(args, "abstract_sockets", False)
        qmp_path = tmp / "qmp.sock"
        qmp_option = f"unix:{qmp_path},server=on,wait=off" + (",abstract=on" if abstract else "")
        machine = (f"nikon-z63,loader={paths['loader']},snor-user={paths['snor']},"
                   "mcu-peer=on,mcu-capture-sync=on,mcu-camctl-reply=on,"
                   f"liveview-ready={'on' if args.gui_shim else 'off'},snor-user-save=off,power-off=continue")
        units = 0
        if not args.blank_nand:
            import nand
            image, units = nand.prepare(tmp, exe, paths, fds, abstract=abstract)
            machine += f",nand={image}"
        media = []
        if args.mode != "no-card":
            if getattr(args,"cfexpress",False):
                machine += ",cfexpress=on"
                media = ["-drive",f"if=none,id=cf,file={sd},format=raw",
                         "-device","nvme,drive=cf,serial=KONESTRA,bus=dw-pcie,addr=0"]
            else:
                machine += f",sd-card={sd}"
        if display:
            machine += display.machine(tmp)
        cmd = [str(exe), "-S", "-machine", machine, "-cpu", "cortex-a53", "-smp", "4",
               "-bios", paths["eg"], "-display", "none", "-monitor", "none", "-serial", "stdio",
               "-nic", "none", "-qmp", qmp_option, *media,
               "-d", "int", "-trace", "enable=sdcard_read_block"]
        if args.ui_fixture:
            ensure(args.mode == "stock" and not args.menu, "UI fixture requires a separate stock run")
            cmd.extend(["-gdb", f"unix:{tmp}/ui.sock,server=on,wait=off"])
        observer = args.lab / ("observe-timer.so" if getattr(display, "timer_trace", False) else "observe.so")
        if args.observe:
            cmd.extend(["-plugin", str(observer)])
        if getattr(args, "pool_trace", None):
            cmd.extend(["-plugin", args.pool_trace])
        if args.single:
            cmd.extend(["-accel", "tcg,thread=single"])
        child = subprocess.Popen(cmd, cwd=tmp, pass_fds=fds[:3], stdin=subprocess.DEVNULL,
                                 stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        stack.callback(shutdown, child)
        threads = [threading.Thread(target=stats.drain, args=(s, f), daemon=True)
                   for f, s in ((stats.monitor, child.stderr), (stats.serial, child.stdout))]
        for th in threads:
            th.start()
        try:
            qmp = QMP(stack, "\0"+str(qmp_path) if abstract else qmp_path, child)
            start = time.monotonic()
            stats.started = start
            qmp.call("cont")
            end = start + args.seconds
            done = False
            ticks = []
            next_tick = 0
            state, pc, samples = {}, [], []
            last = None
            reads = 0
            completed = False
            next_info = 0
            while time.monotonic() < end and child.poll() is None:
                state = collect(qmp)
                reads += 1
                elapsed = round(time.monotonic()-start, 2)
                if elapsed >= next_tick:
                    ticks.append([elapsed, *(cpu["IRQ"] for cpu in stats.exc[:3])])
                    next_tick = elapsed + 5
                c, t = state.get("control", {}), state.get("port", {})
                status = (state["state"], c.get("stage"), c.get("result"), c.get("gate"),
                          t.get("phase"), t.get("seen"), t.get("prepared"))
                if last != status or elapsed > next_info:
                    pc = [qmp.pc(i) for i in range(4)]
                    print(elapsed, status, "blocks", len(stats.blocks), "pcs",
                          [r.get("PC", "") for r in pc], flush=True)
                    next_info = elapsed + 5
                    if last != status:
                        samples.append([elapsed, *status])
                    last = status
                if not done and (c.get("state") in (2, 4) or stats.first_error):
                    end = min(end, time.monotonic() + args.settle)
                    done = True
                time.sleep(.1)
            pages = []
            if display and child.poll() is None:
                pages = display.survey(qmp, stats, ticks)
            elif args.menu and child.poll() is None:
                import menu
                pages = menu.survey(qmp)
            if args.ui_fixture and child.poll() is None:
                import ui_fixture
                pages = ui_fixture.survey(qmp, args.lab, tmp)
            if child.poll() is None:
                qmp.call("stop")
                state = collect(qmp)
                if getattr(args, "m1_build", None):
                    state["m1_state"] = qmp.words(CTRL + 0x688, 8)
                if m2:
                    if state.get("sessions"):
                        offset = json.loads(manifest)["port"]["power_cache_offset"]
                        power = qmp.words(int(state["port"]["port"], 16) + offset, 14)
                        state["power_polls"] = (power[0] | power[1] << 32) // 2
                        state["power_snapshot"] = power[2:]
                    state["nor_fragment"] = sha(files[card.FRAG])
                if hasattr(args, "readback"):
                    args.readback(qmp, state)
                pc = [qmp.pc(i) for i in range(4)]
                qmp.call("quit")
                completed = True
            child.wait(timeout=12)
        finally:
            shutdown(child)
            for th in threads:
                th.join(5)
            if args.debug:
                for line in stats.lines:
                    print(line)
        ticks.append([round(time.monotonic()-start, 2), *(cpu["IRQ"] for cpu in stats.exc[:3])])
        card.verify_data(sd, extents, volumes)
        result = {"schema": "fenestra-z5ii.trial/v2", "mode": args.mode, "data_readback": True,
                  "monitor_errors": stats.errors, "drained": all(not th.is_alive() for th in threads),
                  "completed": completed, "polls": reads, "observer": args.observe,
                  "hits": stats.hits, "site_count": stats.site_count, "ticks": ticks,
                  "plugin": sha(observer.read_bytes()) if args.observe else None,
                  "firmware": verify.EG_SHA, "profile": profile_id,
                  "manifest": sha(manifest), "sdk": LOCK["wl"]["revision"],
                  "inputs": {"li": LI_SHA, "loader": loader_digest,
                             "poc": sha(files[card.POC]) if not m2 else args.fk_digest},
                  "li_units": units, "single": args.single, "wall_seconds": round(time.monotonic() - start, 2),
                  "qemu": sha(exe.read_bytes()), "revision": None if override else LOCK["qemu"]["pr2"],
                  "code": child.returncode, "slot1": stats.attached, "dma_log_samples": stats.dma,
                  "sd_other": stats.protocol, "ui_fixture": args.ui_fixture, "gui_shim": args.gui_shim, "menu": pages, "sectors": len(stats.blocks), "events": samples, "observations": stats.events,
                  "coverage": {k: [len(set(v) & stats.blocks), len(v)] for k, v in extents.items()},
                  "files": {k: sha(v) for k, v in volumes.items()},
                  "flag": card.SAFE_PATHS[args.mode] + "SAFE.FLAG" if args.mode in card.SAFE_PATHS else None,
                  "file_bytes": {k: len(v) for k, v in volumes.items()},
                  "cpu_exceptions": stats.exc, "first_rtos_fault": stats.first_error,
                  "stops": stats.stops, "cpu": pc, "linux_handoff": stats.handoff,
                  "linux_banner": stats.linux, "shell_banner": stats.shell, **state}
        build = json.loads(manifest, object_pairs_hook=verify.unique)
        if display:
            return display.finish(result, stats, build)
        if getattr(args, "m1_build", None):
            return result
        result["problems"] = verdict.check(result, build)
        print(json.dumps(result, sort_keys=True), flush=True)
        return result


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for arg in ("p0", "li", "poc", "lab"):
        ap.add_argument("--" + arg, type=Path, required=True)
    ap.add_argument("--mode", choices=MODES, default="full")
    ap.add_argument("--seconds", type=float, default=90)
    ap.add_argument("--settle", type=float, default=18)
    ap.add_argument("--menu", action="store_true")
    ap.add_argument("--ui-fixture", action="store_true", help="stock-only upstream UI inspection")
    ap.add_argument("--gui-shim", action="store_true", help="separate UI experiment only")

    ap.add_argument("--observe", action="store_true")
    ap.add_argument("--single", action="store_true")
    ap.add_argument("--blank-nand", action="store_true")
    ap.add_argument("--debug", action="store_true", help="private local emulator diagnostics")
    args = ap.parse_args()
    args.lab = args.lab.resolve()
    if not (1 <= args.seconds <= 7200 and 0 <= args.settle <= args.seconds):
        ap.error("require 1..7200 seconds and a settle period within that time")
    r = run(args)
    return int(bool(r["problems"]))


if __name__ == "__main__":
    raise SystemExit(main())
