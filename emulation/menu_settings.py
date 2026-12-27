# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Exercise the native Settings page across cold boots of one disposable card."""
import shutil
import struct
import subprocess
import card
import m2_exfat
import menu_replay as proof
from build import OUT, ensure

CASE = "Q3-menu-toggles"


def plan(phase):
    steps = []

    def add(name, key, row, page=proof.HELLO):
        steps.append(proof.Step(name, key, page, row, 0))

    add("select_demo", "down", 1, proof.MAIN)
    add("select_settings", "down", 2, proof.MAIN)
    add("settings", "right", 0)
    add("runtime", "down", 1)
    add("next", "down", 2)
    if phase < 3:
        add("enable" if phase == 1 else "disable", "ok", 2)
    if phase == 1:
        add("rescue", "down", 3)
        add("armed", "ok", 3)
        add("disarmed", "center", 3)
    add("parent", "left", 2, proof.MAIN)
    add("exit", "left", 0, proof.SETUP)
    return steps


def markers(image):
    # This fixture's short root and FENESTRA directories each fit one cluster.
    found = set()
    with image.open("rb") as disk:
        for prefix, cluster in (("", 4), ("FENESTRA/", 5)):
            disk.seek(card.START*512 + m2_exfat.HEAP + (cluster-2)*m2_exfat.CLUSTER)
            data = disk.read(m2_exfat.CLUSTER)
            for off in range(0, len(data), 32):
                if not data[off]:
                    break
                if data[off] != 0x85:
                    continue
                r = data[off:off+96]
                ensure(len(r) == 96 and r[32] == 0xc0 and r[64] == 0xc1, "directory record")
                name = r[66:66+2*min(15, r[35])].decode("utf-16le")
                if name.upper() in ("VNVM.ON", "SAFE.FLG"):
                    ensure(not r[4] & 16 and struct.unpack_from("<Q", r, 56)[0] == 0, "marker type/size")
                    found.add(prefix + name)
    return found


class Reboot:
    def __init__(self, folder):
        self.folder = folder
        self.phase = 0
        self.sd = None

    def mount(self, volumes):
        if self.sd is None:
            self.sd, self.extents = m2_exfat.make(self.folder, volumes, "full")
        card.verify_data(self.sd, self.extents, volumes)
        print("same card boot", self.phase, "inode", self.sd.stat().st_ino, flush=True)
        return self.sd, self.extents

    def capture(self, display, item):
        name = item["name"]
        if name not in ("settings", "enable", "disable", "armed", "disarmed"):
            return
        state = [display.native_text(0x7fa0+i) for i in range(4)]
        on = (self.phase == 2 and name != "disable") or (self.phase == 1 and name != "settings")
        armed = name == "armed"
        files = markers(self.sd)
        print(self.phase, name, state, sorted(files), flush=True)
        dest = OUT / "r136" / "r135" / CASE
        dest.mkdir(exist_ok=True)
        shutil.copyfile(display.folder/item["png"], dest / f"{self.phase}-{name}.png")
        ensure(state == ["Safe Format: Active",
                         "Virtual NVM: Active" if self.phase == 2 else "Virtual NVM: Standby (Off)",
                         "VNVM: On (Next Boot)" if on else "VNVM: Off (Next Boot)",
                         "Safe Mode: Armed (SAFE.FLG)" if armed else "Safe Mode: Off"], "settings projection")
        expected = {"FENESTRA/VNVM.ON"} if on else set()
        if armed:
            expected.add("SAFE.FLG")
        ensure(files == expected, "live marker location")

    def verify(self, d):
        ensure(d["full"][0] == (3 if self.phase == 2 else 1), "runtime feature changed")
        ensure(len(d["sessions"]) == 2 and not any(s["faults"] or s["status"] for s in d["sessions"]),
               "module fault")
        expected = {"FENESTRA/VNVM.ON"} if self.phase == 1 else set()
        ensure(markers(self.sd) == expected, "post-exit marker set")
        part = self.folder / "check.vol"
        subprocess.run(["dd", f"if={self.sd}", f"of={part}", "bs=1M", "iflag=skip_bytes",
                        f"skip={card.START*512}", "conv=sparse", "status=none"], check=True)
        subprocess.run(["fsck.exfat", "-n", part], check=True)
        part.unlink()
        print("PASS boot", self.phase, "features", d["full"][0], "markers", sorted(expected), flush=True)
