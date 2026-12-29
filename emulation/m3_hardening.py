# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Serial P0+LI smoke and same-image Pool 0 measurements, no UI fixture."""
import argparse
import json
from pathlib import Path
import struct
import subprocess
import tempfile

import boot
import card
import m2_base
import m2_exfat as exfat
from build import RC21, RC21_FRAGMENT, RC21_RECIPE, ensure, sha

FLAG = "FENESTRA/B_D6280B.FLG"
CHECK = "FENESTRA/DATA/M3_PROBE/CHECK.BIN"
SHORT = "FENESTRA/debugb~1.wlm"
DEMO = "FENESTRA/demo.wlm"


def load(root, names):
    meta = json.loads((root / "manifest.json").read_bytes())
    ensure(meta["sd_only"] and not meta["nor_units"] and meta["base_plugin_sha256"] == RC21, "RC2.1")
    files = {}
    for path in (card.FRAG, card.RECIPE, card.BOOT, card.PORT, *names):
        key = "qemu/" + Path(path).name if path.endswith(".wlm") else path
        data = (root/key).read_bytes()
        ensure(meta["files"][key] == dict(bytes=len(data), sha256=sha(data)), key)
        files[path] = data
    ensure(sha(files[card.FRAG]) == RC21_FRAGMENT and sha(files[card.RECIPE]) == RC21_RECIPE, "NOR drift")
    return files, meta["port"]


def lookup(disk, path):
    folder, _, name = path.rpartition("/")
    cluster = {"FENESTRA": 5, "FENESTRA/PORTS": 6}[folder]
    start = card.START*512 + exfat.HEAP + (cluster-2)*exfat.CLUSTER
    disk.seek(start)
    data = disk.read(exfat.CLUSTER)
    for i in range(0, len(data)-95, 32):
        if data[i] == 0:
            break
        if data[i] == 0x85 and data[i+32] == 0xc0 and data[i+64] == 0xc1:
            leaf = data[i+66:i+66+2*data[i+35]].decode("utf-16le")
            if leaf.upper() == name.upper():
                return (start+i, *struct.unpack_from("<IQ", data, i+52))
    return None


class Volume:
    """Only edit known extents of the freshly created disposable exFAT image."""

    def __init__(self, work, fat):
        self.work, self.fat = work, fat
        self.image = None

    def mount(self, _, files, mode):
        if not self.image:
            self.image, self.locations = (card.make if self.fat else exfat.make)(self.work, files, mode)
            self.inode = self.image.stat().st_ino
            self.original = dict(files)
        else:
            ensure(self.inode == self.image.stat().st_ino and not self.fat and
                   self.original.keys() == files.keys(), "expected same image")
            card.verify_data(self.image, self.locations, self.original)
            with self.image.open("r+b") as disk:
                for path, blob in files.items():
                    if blob == self.original[path]:
                        continue
                    ensure(path in (card.PORT, card.HELLO, DEMO), "unexpected change")
                    offset, cluster, length = lookup(disk, path)
                    pos = card.START*512 + exfat.HEAP + (cluster-2)*exfat.CLUSTER
                    ensure(pos == self.locations[path][0]*512 and length == len(self.original[path]) and
                           (length-1)//exfat.CLUSTER == (len(blob)-1)//exfat.CLUSTER, "extent drift")
                    disk.seek(pos)
                    disk.write(blob)
                    disk.seek(offset)
                    disk.write(exfat.entry(Path(path).name, cluster, len(blob), False))
                    start = pos//512
                    self.locations[path] = list(range(start, start+(len(blob)+511)//512))
                    self.original[path] = blob
        card.verify_data(self.image, self.locations, files)
        # The only deliberately mutable fixture is validated by directory lookup and content.
        files.pop(CHECK, None)
        return self.image, self.locations

    def flag(self):
        if self.fat:
            spec = f"{self.image}@@{card.START*512}"
            short = subprocess.check_output(["mshortname", "-i", spec, "::/"+SHORT], text=True)
            ensure(short.strip().upper().endswith("/DEBUGB~1.WLM"), "wrong 8.3 fixture")
            names = subprocess.check_output(["mdir", "-b", "-i", spec, "::/FENESTRA"], text=True)
            return FLAG in names.upper()
        with self.image.open("rb") as disk:
            return lookup(disk, FLAG) is not None


def trial(cli, volume, case, root, files, offsets):
    def read(q, state):
        base = int(state["port"]["port"], 16)
        for key, size in (("pools", 8), ("rejected", 4), ("sd_log", 4), ("launch", 12)):
            if key+"_offset" in offsets:
                state[key] = q.words(base+offsets[key+"_offset"], size)
        for n, key in enumerate(("tail", "heap")):
            lo, hi = q.words(0xa033664e0+n*32, 2)
            state[key] = q.words((hi << 32)+lo+16, 1)[0]

    # Keep the same 10 s sample point for all three measurements. Other
    # cases use the standard boot harness settle time for the Linux shell.
    settle = 10 if case in ("base", "v2", "v3") else 18
    args = argparse.Namespace(**vars(cli), mode="full", single=True, observe=False, menu=False,
                              ui_fixture=False, gui_shim=False, blank_nand=False, debug=False,
                              seconds=100, settle=settle, abstract_sockets=True, scratch=tempfile.gettempdir(),
                              m1_build=root, m1_profile="m2-full", readback=read, m2_inputs=lambda _: files,
                              fk_digest=None)
    d = boot.run(args, make_card=volume.mount)
    report = {k:d.get(k) for k in ("li_units", "qemu", "shell_banner", "port", "sessions", "control",
                                    "pools", "rejected", "sd_log", "launch", "heap", "tail", "coverage",
                                    "cpu_exceptions", "first_rtos_fault", "monitor_errors", "stops", "files",
                                    "code", "completed", "drained", "data_readback", "wall_seconds")}
    print(json.dumps(dict(case=case, inode=volume.inode, **report)), flush=True)
    ensure(d["completed"] and d["drained"] and not d["code"] and not d["monitor_errors"] and
           not d["first_rtos_fault"] and not d["stops"] and d["data_readback"] and d["shell_banner"] and
           d["li_units"] == 13369 and all(cpu.get("IRQ") and set(cpu) <= {"IRQ", "SVC"}
                                        for cpu in d["cpu_exceptions"][:3]), "guest incomplete")
    ensure(d["control"]["gate"] == 42 and not d["port"]["fault"] and
           d["pools"][1] == d["pools"][3] == d["heap"] and
           min(d["pools"][2], d["tail"]) >= 7864320, "attach/heap/floor")
    stale = case == "stale"
    ensure(volume.flag() == stale, "boot flag lifecycle")
    if case != "base":
        ensure(d["sd_log"][:2] == [2 if stale else 4, 0], "marker owner")
    if stale:
        ensure(d["port"]["seen"] == 1 and d["port"]["inspected"] == 1 and
               not any(d["launch"]), "valid candidate must be bypassed before allocation")
    count = 0 if stale else 2 if case in ("base","v2","v3","mixed") else 1
    ensure(d["port"]["prepared"] == (1 << count)-1 and len(d["sessions"]) == count, "launch count")
    for s in d["sessions"]:
        ensure(s["stage"] == 6 and not s["status"] and not s["faults"] and not s["context_errors"] and
               not s["spsr"] & 15 and s["entries"] == s["exits"] == s["returns"] > 0, "EL0")
    ensure(d["rejected"][0] == (6 if case == "invalid" else 0), "isolation")
    if case == "probe":
        ensure(d["sessions"][0]["returns"] == 37, "private service probe")
        m2_base.vnvm_records(volume.image, None, probe=True)
    if case == "mixed":
        ensure(d["launch"][3] in (5,6) and d["launch"][9] in (5,6), "mixed module tables")
    if case == "short":
        hits, total = d["coverage"][SHORT]
        ensure(hits == total and total > 0, "short-name read")
    print("PASS", case, flush=True)
    return d


def run(cli, case, work):
    volume = Volume(work, case == "short")
    if case == "compare":
        results = []
        for label, root in (("base", cli.baseline), ("v2", cli.current), ("v3", cli.current)):
            files, offsets = load(root, [card.HELLO, DEMO])
            if label == "v3":
                slim, _ = load(cli.light, [card.HELLO, DEMO])
                for key in (card.HELLO, DEMO):
                    old = bytearray(files[key])
                    ensure(struct.unpack_from("<I", old, 8)[0] == 2, "v2 fixture")
                    struct.pack_into("<I", old, 8, 3)
                    struct.pack_into("<II", old, 120, 32768, 8192)
                    ensure(old == slim[key], "only version and stack words may differ")
                    files[key] = slim[key]
            results.append(trial(cli, volume, label, root, files, offsets))
        a, b, c = results
        pages = [b["launch"][i] for i in (3,9)]
        ensure(all(5 <= n <= 6 for n in pages) and pages == [c["launch"][i] for i in (3,9)], "page count")
        expected = sum(2*4096*(8-n) for n in pages)
        ensure(a["pools"][4]-b["pools"][4] == expected and b["pools"][4]-c["pools"][4] == 2*90112,
               "session accounting")
        for field in ("tail", "attach", "low", "allocated"):
            numbers = [x["tail"] if field=="tail" else x["pools"][{"attach":7,"low":2,"allocated":4}[field]]
                       for x in results]
            print(field, numbers, "v3-base", numbers[2]-numbers[0])
        return
    path = "FENESTRA/m3_probe.wlm" if case=="probe" else card.HELLO
    files, offsets = load(cli.light, [path])
    if case == "mixed":
        legacy, _ = load(cli.current, [DEMO])
        files[DEMO] = legacy[DEMO]
        ensure(files[path][8] == 3 and files[DEMO][8] == 2, "v3/v2 fixture")
    elif case == "short":
        files[SHORT] = files.pop(path)
    elif case == "stale":
        files[FLAG] = b"unclean"
    elif case == "probe":
        files[CHECK] = b"old-longer-than-M3RW"
    elif case == "invalid":
        good = files.pop(path)
        for i, pair in enumerate(((28672,8192), (32768,0), (32769,8192), (32768,8193),
                                  (0xffffffff,8192), (32768,8388608+4096))):
            bad = bytearray(good)
            struct.pack_into("<II", bad, 120, *pair)
            files[f"FENESTRA/bad{i}.wlm"] = bytes(bad)
        files[path] = good
    trial(cli, volume, case, cli.light, files, offsets)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("p0", "li", "qemu", "lab", "baseline", "current", "light"):
        parser.add_argument("--"+arg, type=Path, required=True)
    parser.add_argument("cases", nargs="+", choices=("compare","short","stale","probe","invalid","mixed"))
    options = parser.parse_args()
    for name in options.cases:
        with tempfile.TemporaryDirectory() as scratch:
            run(options, name, Path(scratch))
