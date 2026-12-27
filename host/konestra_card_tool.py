#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Offline Konestra-Z5II card manager. Python 3.7+, standard library only."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import struct
import sys
import tempfile
import zlib

# Z5II C 1.20, port-z5ii/z5_safe_format_vnvm_v2.c (z5_specs, z5_decode).
TARGET = bytes.fromhex("d6280b2678ec68883189520ebfb24e03f1371a5b44303c015d9ae5a5d556c44c")
SIZES = {0x07: 0x800C, 0x0D: 0xD1EC, 0x0E: 0x13B6C, 0x0F: 0x13B6C,
         0x10: 0x18638, 0x11: 0x23534, 0x4C: 0xFA70, 0x4F: 0x10,
         0x55: 0x12784, 0x57: 0x317F0}
HEADER = struct.Struct("<4sIII32sQIIII")
FEN = "FENESTRA"
RECORDS = FEN + "/NVM/D6280B"
BOOT = FEN + "/BOOT.BIN"
PORT = FEN + "/PORTS/P_D6280B.BIN"
VNVM = FEN + "/VNVM.ON"
FOLDERS = (FEN, "FWEXT", "FURRYKON")
FLAGS = tuple(prefix + name for name in ("SAFE.FLG", "SAFE.FLAG")
              for prefix in ("", "FWEXT/", "FENESTRA/", "FURRYKON/"))
FLOOR = 31 * 262144
VNVM_FLOOR_RC21 = 7 * 1024 * 1024
VNVM_FLOOR_M3 = 7864320
GATES = ("AFTER", "ATTACHED", "ABORT", "READY", "COMMITTING", "COMMITTED",
         "ROLLBACK_FAILED", "COMMIT_UNCERTAIN", "BARRIER_EXPIRED")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_node(path, directory, optional=False):
    try:
        info = path.lstat()
    except FileNotFoundError:
        if optional:
            return False
        raise
    # Reject name-surrogate reparse points (junctions and symlinks).
    attrs = getattr(info, "st_file_attributes", 0)
    tag = getattr(info, "st_reparse_tag", 0)
    redirect = attrs & 0x400 and (not tag or tag & 0x20000000)
    require(not redirect and not stat.S_ISLNK(info.st_mode), "Link refused: " + str(path))
    if directory:
        require(stat.S_ISDIR(info.st_mode), "Expected directory: " + str(path))
    else:
        require(stat.S_ISREG(info.st_mode) and info.st_nlink == 1,
                "Expected a regular file without hard links: " + str(path))
    return True


def root_path(value, card=False):
    path = Path(value)
    require(".." not in path.parts, "Use an explicit root without '..'")
    path = path.absolute()
    for item in (*reversed(path.parents), path):
        check_node(item, True)
    if card:
        blocked = {"dcim", "nvm", "fenestra", "fwext", "furrykon"}
        for item in (path, path.resolve(strict=True)):
            require(not any(x.rstrip(" .").casefold() in blocked for x in item.parts),
                    "Select the card root outside DCIM, NVM and application folders")
    return path


def child(base, rel, directory=False):
    """Walk controlled relative paths using card-style case matching, also on Linux."""
    here = base
    parts = rel.split("/")
    for i, part in enumerate(parts):
        require(part not in (".", "..") and re.fullmatch(r"[A-Za-z0-9_.-]+", part),
                "Unsafe component: " + repr(part))
        matches = [x for x in here.iterdir() if x.name.casefold() == part.casefold()]
        require(len(matches) <= 1, "Ambiguous card name: " + rel)
        if not matches:
            require(not check_node(here / part, directory or i < len(parts)-1, True),
                    "Unexpected filesystem alias: " + rel)
            return here.joinpath(*parts[i:])
        here = matches[0]
        check_node(here, directory or i < len(parts)-1)
        require(not os.path.ismount(here), "Nested mount refused: " + rel)
    return here


def filesystem(root):
    if os.name == "nt":
        import ctypes
        volume = ctypes.create_unicode_buffer(1024)
        name = ctypes.create_unicode_buffer(64)
        api = ctypes.windll.kernel32
        if (api.GetVolumePathNameW(str(root), volume, len(volume)) and
                api.GetVolumeInformationW(volume.value, None, 0, None, None, None, name, len(name))):
            return name.value
    elif sys.platform.startswith("linux"):
        best = ("", "unknown")
        with open("/proc/self/mountinfo", encoding="utf8", errors="replace") as mounts:
            for line in mounts:
                fields, _, tail = line.partition(" - ")
                mount = re.sub(r"\\([0-7]{3})", lambda m: chr(int(m[1], 8)), fields.split()[4])
                if (tail and len(mount) > len(best[0]) and
                        (root == Path(mount) or Path(mount) in root.parents)):
                    best = (mount, tail.split()[0])
        return best[1]
    return "unknown"


def record(path, block):
    require(block in SIZES, "unknown block")
    check_node(path, False)
    with path.open("rb") as fh:
        data = fh.read(HEADER.size + SIZES[block] + 1)
    require(len(data) >= HEADER.size, "short header")
    magic, ver, size, erased, target, gen, ident, length, crc, reserved = HEADER.unpack_from(data)
    require((magic, ver, size) == (b"FNVM", 1, 72), "bad FNVM v1 header")
    require(erased in (0, 1) and reserved == 0, "bad flags/reserved")
    require(target == TARGET, "wrong target SHA-256")
    require(gen > 0 and ident == block, "invalid generation or block ID")
    require(length == (0 if erased else SIZES[block]) and len(data) == 72 + length,
            "block size or file length mismatch")
    require(zlib.crc32(data[72:], zlib.crc32(data[:64])) == crc, "CRC32 mismatch")
    return gen, erased, crc


def verify(root):
    folder = child(root, RECORDS, True)
    bad = False
    active = {}
    seen = set()
    files = sorted(folder.iterdir(), key=lambda p: p.name.upper()) if folder.exists() else []
    for path in files:
        name = path.name.upper()
        if not name.startswith("B_"):
            continue
        try:
            match = re.fullmatch(r"B_([0-9A-F]{2})\.([01])", name)
            require(match, "invalid record filename")
            block, slot = int(match[1], 16), int(match[2])
            seen.add(block)
            require(child(root, RECORDS + "/" + name) == path, "ambiguous slot")
            gen, erased, crc = record(path, block)
            print("OK {} generation={} {} CRC32={:08X}".format(
                name, gen, "erased" if erased else "data", crc))
            # m2_guard_v2.c scans slot zero first and only accepts newer generations.
            if block not in active or gen > active[block][0]:
                active[block] = (gen, slot, erased)
        except (ValueError, OSError) as exc:
            bad = True
            print("INVALID", repr(path.name), exc)
    for block in sorted(seen):
        if block in active:
            gen, slot, erased = active[block]
            print("B_{:02X} active generation={} slot=.{} {}".format(
                block, gen, slot, "erased" if erased else "data"))
        else:
            print("B_{:02X} NO VALID SLOT".format(block))
    if not seen and not bad:
        print("No FNVM records found in", RECORDS)
    if bad:
        print("Keep both slots. Back up the card before investigating invalid records.")
    return int(bad)


def flags(root):
    found = []
    for rel in FLAGS:
        path = child(root, rel)
        if path.exists():
            print("WARNING: {} present. SAFE stops loading. Check both cards.".format(rel))
            found.append(path)
    return found


def modules(root):
    for rel in (FEN, FEN + "/PLUGINS"):
        folder = child(root, rel, True)
        if folder.exists():
            for path in sorted(folder.iterdir()):
                if path.suffix.lower() == ".wlm":
                    yield rel + "/" + path.name


def inspect(root):
    try:
        fs = filesystem(root)
    except OSError:
        fs = "unknown"
    print("Filesystem:", fs)
    if fs.lower() != "exfat":
        print("Caution: confirm exFAT. FAT32/vfat may reject long SAFE.FLAG. Prefer SAFE.FLG.")
    else:
        print("exFAT detected. Check the other slot too. FAT32 may reject SAFE.FLAG.")
    for rel in FOLDERS:
        folder = child(root, rel, True)
        print(rel + "/", sorted(x.name for x in folder.iterdir()) if folder.exists() else "missing")
    safe = flags(root)
    print("SAFE markers: {}/8 (read only)".format(len(safe)))
    print("VNVM.ON:", "requested" if child(root, VNVM).exists() else "absent",
          "(runtime unknown)")
    for rel in (BOOT, PORT):
        path = child(root, rel)
        print(rel, "present" if path.exists() and path.stat().st_size else "missing or empty")
    print("WLM:", list(modules(root)))
    return verify(root)


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(131072), b""):
            h.update(chunk)
    return h.hexdigest()


def read_json(path):
    with path.open("rb") as fh:
        raw = fh.read(4 * 1024 * 1024 + 1)
    require(len(raw) <= 4 * 1024 * 1024, "JSON exceeds 4 MiB")
    obj = json.loads(raw.decode("utf-8-sig"))
    require(isinstance(obj, dict), "Expected a JSON object")
    return obj


def plan(build, root, wanted):
    require(not (build.resolve() == root.resolve() or build.resolve() in root.resolve().parents
                 or root.resolve() in build.resolve().parents), "Build and card must be separate")
    manifest = child(build, "manifest.json")
    files = None
    module_limit = 65536
    if manifest.exists():
        metadata = read_json(manifest)
        if metadata.get("m1_profile") in ("m3-sd", "m4-furrykon"):
            module_limit = 1024 * 1024
        files = metadata.get("files")
        require(isinstance(files, dict), "Invalid build manifest")
    else:
        print("WARNING: no manifest. SHA-256 checks transfer only.")
    selected = set(wanted)
    found = set()
    targets = list(modules(root))
    names = []
    for rel in modules(build):
        name = rel.split("/")[-1]
        if selected and name not in selected:
            continue
        require(re.fullmatch(r"[a-z0-9_-]{1,59}\.wlm", name), "Invalid module: " + repr(name))
        require(not re.fullmatch(r"(?:aux|nul|prn|con|com[1-9]|lpt[1-9])\.wlm", name),
                "Reserved card filename: " + name)
        require(name not in found, "Duplicate build module: " + name)
        found.add(name)
        names.append(rel)
        require(all(other.split("/")[-1].lower() != name or other == rel for other in targets),
                "Existing module case or location conflicts: " + name)
    require(selected <= found, "Unknown module selection: " + repr(sorted(selected - found)))
    require(len(set(targets + names)) <= 8, "More than 8 modules would remain on card")
    for old in targets:
        if old not in names:
            print("WARNING: keeping existing module", repr(old))
    result = []
    for rel in names + [PORT, BOOT]:
        src = child(build, rel)
        check_node(src, False)
        size = src.stat().st_size
        require(size > 0, "Empty build file: " + rel)
        if rel.endswith(".wlm"):
            require(128 <= size <= module_limit, f"Module outside 128..{module_limit} bytes: " + rel)
        sha = digest(src)
        if files is not None:
            require(files.get(rel) == {"bytes": size, "sha256": sha}, "Manifest mismatch: " + rel)
        result.append((src, child(root, rel), sha))
    return result


def deploy(args):
    build = root_path(args.build)
    root = root_path(args.card, True)
    existing = flags(root)
    vnvm = child(root, VNVM)
    jobs = plan(build, root, args.module)
    staged = []
    try:
        for src, dst, sha in jobs:
            dst.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.NamedTemporaryFile(dir=str(dst.parent), delete=False,
                                             prefix="KCT", suffix=".tmp") as out:
                tmp = Path(out.name)
                staged.append((tmp, dst, sha))
                with src.open("rb") as fh:
                    for chunk in iter(lambda: fh.read(131072), b""):
                        out.write(chunk)
                out.flush()
                os.fsync(out.fileno())
            require(digest(tmp) == sha, "Staging SHA-256 mismatch: " + dst.name)
        if args.safe_flag and not child(root, FLAGS[0]).exists():
            (root / FLAGS[0]).touch(exist_ok=False)
        for tmp, dst, sha in staged:
            tmp.replace(dst)
            require(digest(dst) == sha, "Card SHA-256 mismatch: " + dst.name)
            print("Verified SHA-256", sha, dst.relative_to(root))
        if args.enable_vnvm and not vnvm.exists():
            vnvm.touch(exist_ok=False)
        if args.disable_vnvm and vnvm.exists():
            vnvm.unlink()
        if args.remove_safe_flag:
            for marker in existing:
                marker.unlink()
                print("Removed", marker.relative_to(root))
    finally:
        for tmp, _, _ in staged:
            try:
                tmp.unlink()
            except FileNotFoundError:
                pass
    print("VNVM.ON:", "requested" if vnvm.exists() else "absent")
    print("SAFE markers remaining:", len(flags(root)))
    print("Copy complete. Safely eject the card. No firmware was flashed.")
    return 0


def number(obj, key):
    value = obj.get(key)
    require(type(value) is int and 0 <= value <= 0xffffffff, "Invalid " + key)
    return value


def diagnose(path, profile="m3-sd"):
    doc = read_json(path)
    if doc.get("ok") is False:
        status = doc.get("status")
        tips = {"device_busy": "Wait until the camera is idle.",
                "denied_by_camera_mode": "Exit the current camera mode.",
                "invalid_payload": "Check the FX10 build and capture again.",
                "unsupported": "Check that the installed base supports FX10."}
        require(isinstance(status, str) and re.fullmatch("[a-z0-9_]+", status), "Invalid FX10 status")
        print("FX10 failed:", status, tips.get(status, "Check the USB bridge and PTP session."))
        return 1
    require("ok" not in doc or doc["ok"] is True, "Invalid FX10 response")
    snap = doc.get("snapshot", doc)
    require(isinstance(snap, dict) and snap.get("format") in ("fx10_v1", "raw_control_page"),
            "Expected fx10_diag.py JSON")
    raw = snap["format"] == "raw_control_page"
    issues = []
    if raw:
        print("Raw control page. Pool 0, mount and slim menu unknown.")
        issues.append("Capture a complete FX10 snapshot.")
    else:
        bits = number(snap, "flags")
        begin, end = number(snap, "seq_begin"), number(snap, "seq_end")
        if (snap.get("snapshot_consistent") is not True or begin != end or begin & 1 or bits & 2):
            print("Inconsistent snapshot. Discard and capture FX10 again while idle.")
            return 1
        require(bits <= 31 and snap.get("pool0_valid") is bool(bits & 4)
                and snap.get("slim_menu_active") is bool(bits & 8)
                and number(snap, "mount_ready") == int(bool(bits & 16))
                and bool(bits & 1) == (snap.get("control") is not None), "Contradictory FX10 flags")
        if bits & 4:
            free = number(snap, "pool0_tail_free_bytes")
            require(free <= 0xb00000, "Impossible Pool 0 reading")
            full = snap.get("m2_full", {})
            require(isinstance(full, dict), "Invalid m2_full")
            active = "m2_full" in snap and number(full, "features") & 2
            vnvm_floor = VNVM_FLOOR_M3 if profile == "m3-sd" else VNVM_FLOOR_RC21
            floor = vnvm_floor if active else FLOOR
            print(f"Pool 0 free {free} B | {profile} applied floor {floor} B margin {free-floor:+d} B | "
                  f"standard {FLOOR} B | VNVM RC2.1 {VNVM_FLOOR_RC21} B / M3 {VNVM_FLOOR_M3} B")
            if free < floor:
                issues.append("Below active floor. Reduce modules and recheck VNVM configuration.")
        else:
            print("Pool 0 unknown")
            issues.append("Capture valid Pool 0 telemetry.")
        print("Card:", "mounted" if bits & 16 else "not mounted")
        if not bits & 16:
            issues.append("Check both cards and their SAFE markers.")
        print("Slim menu:", "active" if bits & 8 else "inactive")
        if not bits & 8:
            issues.append("Check menu publication if the slim menu is expected.")
    # Accept either optional block independently. Never infer external power
    # from USB charge or AC property values alone.
    for key, fields in (
        ("m2_full", ("features", "errors", "phase", "lang_flag", "lang_ok", "icon_ok",
                     "saves", "commit", "format_calls", "format_last_rc", "format_last_step")),
        ("power_raw", ("valid", "battery_status", "usb_charge_state", "ac_power", "prop_4f00", "prop_5a00")),
    ):
        if key not in snap:
            continue
        require(isinstance(snap[key], dict), "Invalid " + key)
        values = {name: number(snap[key], name) for name in fields}
        if key == "m2_full":
            require(values["features"] <= 3 and values["phase"] <= 5 and
                    values["format_last_step"] <= 9, "Invalid M2F2 fields")
            print("Safe Format={} VNVM={}".format(*("on" if values["features"] & bit else "off"
                                                   for bit in (1, 2))))
            if values["errors"] or values["format_last_rc"]:
                issues.append("Check M2 guard errors and the last format result.")
        else:
            require(values["valid"] <= 255, "Invalid power validity")
        print(key, " ".join("{}={}".format(k, v) for k, v in values.items()))
    control = snap.get("control")
    if control is None:
        print("Gate: unknown")
        issues.append("Check the card layout, SAFE markers and base build.")
    else:
        require(isinstance(control, dict), "Invalid control")
        gate = number(control, "gate")
        decoded = [flag for i, flag in enumerate(GATES) if gate & (1 << i)]
        require(control.get("gate_flags") == decoded, "Contradictory gate flags")
        result = number(control, "result")
        stage = number(control, "stage")
        print("Gate:", hex(gate), ", ".join(decoded) or "none", "stage", stage, "result", result)
        if gate & (4 | 64 | 128 | 256) or gate > 511:
            issues.insert(0, "Stop testing. Preserve diagnostics and check both cards with inspect-card.")
        elif gate & 0x2a != 0x2a or gate & 16 or stage != 8 or result:
            issues.append("Loader incomplete. Check BOOT.BIN and port compatibility, then resample.")
    port = snap.get("port_trace")
    if port is not None:
        require(isinstance(port, dict), "Invalid port trace")
        fault, result = number(port, "fault"), number(port, "result")
        print("Port fault:", fault, "result:", result)
        if fault or result:
            issues.append("Check port and module versions.")
    else:
        print("Port: unknown")
        issues.append("Check whether the port started.")
    sessions = snap.get("sessions")
    require(isinstance(sessions, list), "Invalid sessions")
    for idx, session in enumerate(sessions):
        if session is None:
            continue
        require(isinstance(session, dict), "Invalid session")
        faults, errors = number(session, "faults"), number(session, "context_errors")
        interrupted, result = number(session, "interrupted"), number(session, "result")
        status = number(session, "status")
        print("Session", idx, "faults", faults, "status", status, "context errors", errors,
              "interrupted", interrupted, "result", result)
        if faults or errors or status or result:
            issues.append("Isolate module at session {} and retest.".format(idx))
        elif interrupted:
            print("Session resumed after interruption. Recheck if interruptions persist.")
    if not any(sessions):
        print("Session faults: no traces available")
    menu = snap.get("menu")
    if menu is not None:
        require(isinstance(menu, dict), "Invalid menu")
        pub, task, paint = (number(menu, k) for k in ("publication", "task_error", "paint_error"))
        print("Menu publication", pub, "task error", task, "paint error", paint)
        if task or paint or pub != 5:
            issues.append("Review menu task and rendering errors.")
    elif not raw and bits & 8:
        issues.append("Missing slim menu log. Recapture FX10.")
    if "m2_full" not in snap:
        print("VNVM runtime unknown (not exported). Check VNVM.ON with inspect-card and run verify-nvm.")
    for tip in issues or ["No reported faults in available traces. Check both cards before use."]:
        print("Next:", tip)
    return int(bool(issues))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    for name, help_text in (("inspect-card", "Inspect layout, safety markers and backups"),
                            ("verify-nvm", "Validate FNVM records and report active generations")):
        cmd = sub.add_parser(name, help=help_text)
        cmd.add_argument("card", metavar="CARD_ROOT")
    dep = sub.add_parser("deploy", help="Copy a build and verify SHA-256 (no firmware flash)")
    dep.add_argument("build", metavar="BUILD_DIR")
    dep.add_argument("card", metavar="CARD_ROOT")
    dep.add_argument("--module", action="append", default=[], metavar="NAME.wlm",
                     help="Select by filename, repeatable. Default: all build modules")
    group = dep.add_mutually_exclusive_group()
    group.add_argument("--enable-vnvm", action="store_true", help="Create FENESTRA/VNVM.ON")
    group.add_argument("--disable-vnvm", action="store_true", help="Remove VNVM.ON only")
    group = dep.add_mutually_exclusive_group()
    group.add_argument("--safe-flag", action="store_true", help="Create root SAFE.FLG")
    group.add_argument("--remove-safe-flag", action="store_true",
                       help="Remove ALL detected SAFE.FLG and SAFE.FLAG after verification")
    diag = sub.add_parser("diagnose-json", help="Explain an FX10 JSON snapshot")
    diag.add_argument("json")
    diag.add_argument("--profile", choices=("m3-sd", "m2-full"), default="m3-sd",
                      help="Installed SD payload (shared FX10 tag, defaults to stricter m3-sd)")
    args = parser.parse_args(argv)
    try:
        if args.command == "deploy":
            return deploy(args)
        if args.command == "diagnose-json":
            return diagnose(Path(args.json), args.profile)
        root = root_path(args.card, True)
        return inspect(root) if args.command == "inspect-card" else verify(root)
    except (OSError, ValueError, RecursionError) as exc:
        print("ERROR:", exc, file=sys.stderr)
        if args.command == "deploy":
            print("Do not boot a partial deployment. Check the card and repeat deployment.", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
