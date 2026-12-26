#!/usr/bin/env python3
"""Replay the acceptance checks against one or more compact QEMU trial records."""
import argparse
import hashlib
import json
from pathlib import Path
import re

BOOT = "FENESTRA/BOOT.BIN"
PORT = "FENESTRA/PORTS/P_D6280B.BIN"
HELLO = "FENESTRA/hello.wlm"
POC = "FENESTRA/furrykon_fenestra_poc.wlm"
NAMES = [BOOT, PORT, HELLO, POC]
FLAG = {"safe": 1, "safe-fwext": 2, "safe-fenestra": 3, "safe-furrykon": 4}
SUCCESS = {"full", "folders", *FLAG}
# Final loader state, stage, result, gate, port phase, seen, prepared.
END = {
    "stock": (0, None, None, None, None, None, None),
    "no-card": (0, None, None, None, None, None, None),
    "omit-core": (2, 1, 12, 0, None, None, None),
    "bad-core": (2, 1, 10, 0, None, None, None),
    "omit-port": (4, 3, 12, 0, None, None, None),
    "bad-port": (4, 4, 10, 0, None, None, None),
    "omit-hello": (4, 7, 12, 34, 2, 2, 0),
    "omit-poc": (4, 7, 12, 34, 2, 1, 0),
    "bad-hello": (4, 7, 10, 34, 3, 3, 0),
    "bad-poc": (4, 7, 10, 34, 3, 3, 0),
    **{name: (4, 8, 0, 42, 5, 3, 3) for name in SUCCESS},
}
SKIP = {"omit-core": BOOT, "omit-port": PORT, "omit-hello": HELLO, "omit-poc": POC}
CHANGED = {"bad-core": BOOT, "bad-port": PORT, "bad-hello": HELLO, "bad-poc": POC}
READ = {"stock": 0, "no-card": 0, "omit-core": 0, "bad-core": 1, "omit-port": 1,
        "bad-port": 2, "omit-hello": 2, "omit-poc": 2, "bad-hello": 3, "bad-poc": 4}
DIGEST = re.compile(r"[0-9a-f]{64}\Z")


def expected_calls(mode):
    hello = [[23, 0, 0, 0], [23, 0, 0, 0], [23, 4, 0, 12]]
    poc = [[24, 1, 0, 0], [3, 0, 0, 0], [22, 1, 0, 0], [22, 0, 0, 0], [22, 3, 6, 0]]
    if mode in FLAG:
        poc += [[22, 3, 1, 12]] * (FLAG[mode] - 1) + [[22, 3, 1, 0], [22, 3, 4, 0]]
    else:
        poc += [[22, 3, 1, 12]] * 6
    return hello, poc + [[22, 2, 0, 0], [2, 0, 0, 0], [24, 2, 0, 0]]


def evaluate(d, manifest, *, minimum=8.0, interactive_presses=None, ui_variant=None):
    errors = []

    def require(ok, label):
        if not ok:
            errors.append(label)

    def mapped(addr):
        v = int(addr, 16)
        return 0xa02800000 <= v < 0xa40000000 and v % 4096 == 0

    mode = d["mode"]
    schemas = {None: "fenestra-z5ii.trial/v2", "gate": "fenestra-z5ii.no-sensor/v1",
               "free": "fenestra-z5ii.free-window/v1"}
    require(ui_variant in schemas and d["schema"] == schemas[ui_variant] and mode in END,
            "trial schema or mode")
    if ui_variant is not None:
        require(interactive_presses is not None and mode == ("stock" if ui_variant == "gate" else "full"),
                "wrong UI variant")
    if errors:
        return errors
    require(d["code"] == 0 and d["completed"] and d["drained"] and not d["monitor_errors"],
            "QEMU or monitor did not finish cleanly")
    require(not d["first_rtos_fault"] and not d["stops"], "RTOS exception or unmodelled stop")
    require(len(d["cpu_exceptions"]) == len(d["cpu"]) == 4 and d["polls"] >= 20, "CPU evidence")
    for i, cpu in enumerate(d["cpu_exceptions"][:3]):
        require(cpu.get("IRQ", 0) > 0 and set(cpu) <= {"IRQ", "SVC"}, f"unexpected RTOS CPU{i} state")
    ticks = d["ticks"]
    require(len(ticks) >= 3 and all(len(t) == 4 for t in ticks) and
            all(a[0] < b[0] and all(x <= y for x, y in zip(a[1:], b[1:])) for a, b in zip(ticks, ticks[1:]))
            and all(a < b for a, b in zip(ticks[-3][1:], ticks[-1][1:])), "RTOS IRQ progress")
    if d["observer"]:
        require(d["site_count"] >= 80 and DIGEST.fullmatch(d["plugin"]) and
                all(len(counts) == 3 and min(counts) >= 0 and sum(counts) > 0 for counts in d["hits"].values()),
                "observation plugin")
        if mode in SUCCESS:
            required = {"rtos.task.create", "rtos.task.resume", "rtos.task.delay", "rtos.memory.allocate",
                        "rtos.memory.release", "camera.card.open", "camera.card.read", "camera.card.close",
                        "camera.card.directory.open", "camera.card.directory.next", "camera.card.directory.close",
                        "loader.system-dispatch", "card.drive-status", "card.drive-index"}
            require(required <= set(d["hits"]), "missing runtime entry trace")
            require(any(int(o[2], 16) == 0x40d63c94 and int(o[4]) == 25 and
                        list(map(int, o[-2:])) == [1, 1] for o in d["observations"]), "mount event or volume")
    else:
        require(not d["hits"] and not d["observations"] and not d["site_count"] and
                d["plugin"] is None, "unrequested observer")
    expect_flag = ("", "FWEXT/", "FENESTRA/", "FURRYKON/")[FLAG[mode]-1] + "SAFE.FLAG" if mode in FLAG else None
    require(d["flag"] == expect_flag, "test card flag")
    require(d["li_units"] == 13369 and d["linux_handoff"] and d["linux_banner"] and d["shell_banner"],
            "LI installation or Linux startup")
    if interactive_presses is None:
        require(not d["gui_shim"] and not d["ui_fixture"] and not d["menu"], "separate UI experiment")
    else:
        require(type(interactive_presses) is int and 0 <= interactive_presses <= 10 and
                (mode in SUCCESS or interactive_presses == 0) and manifest.get("native_menu") and
                d.get("native") and d["menu"] and not d["ui_fixture"] and d["gui_shim"] is (ui_variant == "gate"),
                "invalid interactive trial")
        if errors:
            return errors
    require(d["slot1"] == (mode != "no-card") and d["data_readback"], "slot or post-boot data")
    if d["slot1"]:
        require(any(k.endswith(" READ ADMA2") and n > 0 for k, n in d["dma_log_samples"].items()),
                "no Slot 1 ADMA2 read evidence")
    else:
        require(d["sectors"] == 0 and not d["dma_log_samples"], "unexpected media I/O")
    build_bytes = (json.dumps(manifest, sort_keys=True, indent=2) + "\n").encode("ascii")
    require(hashlib.sha256(build_bytes).hexdigest() == d["manifest"], "wrong manifest digest")
    require(d["firmware"] == manifest["firmware"] and d["sdk"] == manifest["sdk"] and
            d["inputs"]["poc"] == (None if manifest.get("sd_only") else manifest["external_module_sha256"]) and
            manifest["emulation_only"] is True and manifest["abi"] ==
            {"loader": 3, "core_port": 3, "wlm": 2, "el0_service": 1}, "build or input identity")
    require(all(DIGEST.fullmatch(d[k]) for k in ("qemu", "profile", "manifest")), "missing digests")
    m2_hello = manifest.get("sd_only") is True and mode == "full" and interactive_presses is not None
    expected = set(NAMES[:3]) if m2_hello else set(NAMES) - {SKIP.get(mode)}
    require(set(d["coverage"]) == set(d["files"]) == set(d["file_bytes"]) == expected, "card inventory")
    for name in expected:
        meta = manifest["files"][name] if name != POC else {
            "bytes": 7540, "sha256": manifest["external_module_sha256"]}
        require(d["file_bytes"][name] == meta["bytes"] and DIGEST.fullmatch(d["files"][name]) and
                (d["files"][name] != meta["sha256"]) == (name == CHANGED.get(mode)), "file pin " + name)
        size = (meta["bytes"] + 511) // 512
        require(d["coverage"][name] == [size if name in NAMES[:READ.get(mode, 4)] else 0, size],
                "wrong sector coverage " + name)
    c, t = d.get("control", {}), d.get("port", {})
    observed = (d["state"], c.get("stage"), c.get("result"), c.get("gate"),
                t.get("phase"), t.get("seen"), t.get("prepared"))
    end = (4, 8, 0, 42, 5, 1, 1) if m2_hello else END[mode]
    require(observed == end, "unexpected final state")
    events = d["events"]
    require(events and tuple(events[-1][1:]) == end and events[0][1] == 0 and
            all(a[0] <= b[0] for a, b in zip(events, events[1:])), "startup sequence")
    require(d["wall_seconds"] - events[-1][0] >= minimum, "short terminal observation")
    if c:
        require((c["state"], c["flags"], c["abi"], c["alias_hi"], c["alias_lo"]) ==
                (d["state"], 0x7e, 3, 0, 0x70000000), "Loader ABI or mapping")
    if t:
        require(t["magic"] == 0x5135535a and t["version"] == 2 and t["result"] == c["result"] and
                not t["fault"] and not t["native_error"] and t["drive"] == 65 and
                t["loader_flags"] == c["flags"] and mapped(t["core"]) and mapped(t["port"]),
                "Port trace or Core bounds")
    svc = sum(cpu.get("SVC", 0) for cpu in d["cpu_exceptions"][:3])
    if mode not in SUCCESS:
        require(not d.get("sessions") and not svc and
                not any(e[2] == 8 or ((e[4] or 0) & 8) for e in events), "unexpected launch")
        if t:
            require(t["inspected"] == int(mode == "bad-poc"), "inspection boundary")
        return errors

    require((t["inspected"], t["short_alias"], c["progress"]) ==
            ((1, 0, 18) if m2_hello else (3, 2, 19)), "catalog or progress")
    calls = expected_calls(mode)
    if interactive_presses is not None:
        calls[0].extend([[23, 4, 0, 0], [23, 4, 0, 12]] * interactive_presses)
    if m2_hello:
        calls = calls[:1]
        require(d["power_polls"] > 1 and d["power_snapshot"][0] == 0x300001 and not d["m1_state"][0] & 255 and
                d["m1_state"][5:] == [1, 0, 1], "power polling or M1 ownership")
    require(len(d["sessions"]) == len(calls) and svc == sum(map(len, calls)), "EL0 session or SVC count")
    addresses = {t["core"], t["port"]}
    for i, key in enumerate(("hello", "furrykon")[:len(calls)]):
        row, obj = d["sessions"][i], t[key]
        addresses.add(row["base"])
        n = len(calls[i])
        require(obj["prepared"] == obj["kind"] == 1 and obj["base"] == row["base"] and
                obj["size"] == d["file_bytes"][NAMES[i+2]] and
                obj["caps"] == (0x250000 if i else 0x100000) and
                0 <= obj["entry"] < obj["image"] <= 65536 and mapped(row["base"]),
                key + " mapping or permissions")
        require(row["stage"] == 6 and row["status"] == row["result"] == row["context_errors"] ==
                row["faults"] == 0 and not row["spsr"] & 15 and row["task_id"] > 0 and
                all(int(row[k], 16) == 0 for k in ("esr", "elr", "far")), key + " EL0 state")
        require(row["requests"] == calls[i] and row["app_phase"] == i+1 and
                row["checks"] >= n+1 and row["sequence"] == row["returns"] == row["entries"] ==
                row["exits"] == n, key + " service transcript")
    require(len(addresses) == len(calls) + 2, "image overlap")
    h = d["sessions"][0]
    require(h["ui_count"] == 2 and not h["file_opens"] and not h["path_mask"], "hello controls")
    if m2_hello:
        return errors
    p = d["sessions"][1]
    count = FLAG.get(mode, 6)
    safe = mode in FLAG
    require(p["file_opens"] == count and p["path_mask"] == (1 << count) - 1 and
            p["absent"] == count - int(safe) and p["closes"] == int(safe) and
            p["open_status"] == (0 if safe else 0x80000010) and p["log_class"] == (2 if safe else 1),
            "PoC path set or final log")
    return errors


def check(record, manifest, **kwargs):
    try:
        return evaluate(record, manifest, **kwargs)
    except (KeyError, TypeError, IndexError, ValueError, AttributeError) as exc:
        return ["incomplete trial record (" + type(exc).__name__ + ")"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", required=True, type=Path)
    parser.add_argument("trials", type=Path, nargs="+")
    args = parser.parse_args()
    build = json.loads(args.manifest.read_bytes())
    failed = 0
    for path in args.trials:
        failures = check(json.loads(path.read_bytes()), build)
        print(path.name, failures or "PASS")
        failed += bool(failures)
    raise SystemExit(int(failed > 0))
