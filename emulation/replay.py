#!/usr/bin/env python3
"""Check the complete multi-boot experiment offline using only the Python standard library."""
import argparse
import hashlib
import json
from pathlib import Path

from suite import PLAN, ROOT, audit
import verdict

EVIDENCE = ROOT / "docs/evidence/trials"
INPUTS = {
    "li": "59be11e23d53025c3fb1e5c6471b09911894effa061313aaa06627ed89f350ae",
    "loader": "13e95e6123337e8041ac5c2ac39bc2b3c8bbf25a15084793bd4eadcf1befe821",
    "poc": "fa66e4bdc94269e6c1a2b78307d8c5c9b3ecf077c5fb6547694f9f778dbcdf47"
}


def read(path):
    def unique(rows):
        item = dict(rows)
        if len(item) != len(rows):
            raise ValueError("duplicate field in " + path.name)
        return item

    return json.loads(path.read_bytes(), object_pairs_hook=unique)


def verify_case(label, d, manifest, *, sdhc=False):
    problems = audit(d, manifest)
    if problems:
        return problems
    _, mode, _, settle, flags = next(row for row in PLAN if row[0] == label)
    if sdhc:
        if label != "full":
            raise ValueError("unexpected SDHC scenario")
        settle = 35
    if d["mode"] != mode or d["observer"] != ("--observe" in flags) or d["single"] != ("--single" in flags):
        problems.append("scenario")
    if d["inputs"] != INPUTS:
        problems.append("private input identity")
    if d["wall_seconds"] - d["events"][-1][0] < settle - 0.3:
        problems.append("observation window")
    if d["ticks"][-1][1:] != [c["IRQ"] for c in d["cpu_exceptions"][:3]]:
        problems.append("final IRQ counters")
    if any(a[0] >= d["events"][-1][0] and b[0]-a[0] >= 4 and
           any(x >= y for x, y in zip(a[1:], b[1:])) for a, b in zip(d["ticks"], d["ticks"][1:])):
        problems.append("RTOS stalled during observation")
    if d["ticks"][-1][0] < d["events"][-1][0] or d["ticks"][-1][0] > d["wall_seconds"]:
        problems.append("timing")
    if any(not c.get("PC") or not c.get("SP") for c in d["cpu"]):
        problems.append("missing final PC/SP")
    if d["sectors"] < sum(item[0] for item in d["coverage"].values()):
        problems.append("media sector accounting")
    if d["observer"]:
        profile = read(ROOT / "targets/z5ii-c120.json")
        sites = {k for k, e in profile["evidence"].items() if e["kind"] in ("function", "probe")}
        if not set(d["hits"]) <= sites or d["site_count"] != len(sites):
            problems.append("observer binding")
    if d["mode"] in verdict.SUCCESS:
        t = d["port"]
        h, p = d["sessions"]
        if h["task_id"] == p["task_id"] or t["current"] != 1 or t["entries"] < 2:
            problems.append("task or directory")
        for row in (h, p):
            op, sub, _, status = row["requests"][-1]
            if (row["op"], row["sub"], row["reply"]) != (op, sub, status):
                problems.append("final service state")
        # Pinned universal Core FPI1 RX + RW memory from the host parser.
        # Session stack and guard layouts are separate from module images.
        if manifest["files"][verdict.BOOT]["sha256"] != "b83971e9705ef4333b5a9d92894065cdca1173219c3f9a0b92a89c286e1d7f8e":
            problems.append("Core layout not pinned")
        regions = sorted((int(addr, 16), size) for addr, size in [
            (t["core"], 344064 + 96), (t["port"], manifest["port"]["rx"] + manifest["port"]["rw"]),
            (h["base"], t["hello"]["image"]), (p["base"], t["furrykon"]["image"])])
        if any(a+n > b for (a, n), (b, _) in zip(regions, regions[1:])) or sum(regions[-1]) > 0xa40000000:
            problems.append("overlapping guest images")
    return problems


def replay(folder=EVIDENCE):
    summary = read(folder / "results.json")
    labels = [row[0] for row in PLAN]
    if [r["case"] for r in summary] != labels:
        raise ValueError("incomplete regression suite or unexpected ordering")
    manifest = read(folder / "manifest.json")
    lock = read(ROOT / "docs/upstream.lock.json")
    profile = read(ROOT / "targets/z5ii-c120.json")
    if (manifest["sdk"] != lock["wl"]["revision"] or manifest["target"] != profile["target"] or
            manifest["firmware"] != profile["sha256"] or manifest["abi"] != profile["abi"]):
        raise ValueError("unexpected SDK or firmware")
    results = {}
    for row in summary:
        label = row["case"]
        record = read(folder / (label + ".json"))
        errors = verify_case(label, record, manifest)
        if errors:
            raise ValueError(f"{label} failed: {errors}")
        if row != dict(case=label, mode=record["mode"], failures=[], terminal=record["events"][-1],
                       seconds=record["wall_seconds"], observer=record["observer"]):
            raise ValueError("outdated trial summary for " + label)
        results[label] = record
    if len({d["qemu"] for d in results.values()}) != 1 or results["stock"]["plugin"] != results["observed"]["plugin"]:
        raise ValueError("different QEMU or observation tools in the same suite")
    if any(results[a] == results[b] for i, a in enumerate(labels) for b in labels[i+1:]):
        raise ValueError("duplicated trial")
    return {"schema": "fenestra-z5ii.replay/v1", "cases": len(results),
            "complete": sum(d["mode"] in verdict.SUCCESS for d in results.values()),
            "controls": sum(d["mode"] in {"stock", "no-card"} for d in results.values()),
            "rejections": sum(d["mode"] in set(verdict.CHANGED) | set(verdict.SKIP) for d in results.values()),
            "guest_seconds": round(sum(d["wall_seconds"] for d in results.values()), 2),
            "rtos_svc": sum(c.get("SVC", 0) for d in results.values() for c in d["cpu_exceptions"][:3]),
            "rtos_irq": [sum(d["cpu_exceptions"][i]["IRQ"] for d in results.values()) for i in range(3)],
            "rtos_abort": 0, "qemu": results["full"]["qemu"],
            "manifest": hashlib.sha256((folder/"manifest.json").read_bytes()).hexdigest()}


def replay_sdhc(folder, manifest):
    """Verify both SDHC layouts without accessing the card images."""
    entries = {}
    for name, fragmented in (("contiguous", False), ("split", True)):
        d = read(folder/(name+".json"))
        trial = d["trial"]
        if (d["schema"] != "fenestra-z5ii.sdhc/v1" or d["card_bytes"] != 4 << 30 or
                d["fragmented"] != fragmented or not d["sdhc_attached"] or d["media_errors"] or
                d["adma2_hc1_16"] < 1 or set(d["layout"]) != set(verdict.NAMES) or
                trial["mode"] != "full" or trial["observer"] or trial["single"] or
                verify_case("full", trial, manifest, sdhc=True)):
            raise ValueError("SDHC environment or boot state " + name)
        total = 0
        used = set()
        # The card recipe allocates 8-sector clusters, with 4096 clusters
        # reserved at the upper end. Reconstruct the exact LBA order from
        # the continuous control's starts without retaining any media data.
        baseline = entries["contiguous"]["layout"] if fragmented else d["layout"]
        start = baseline[verdict.BOOT]["first"]
        next_high = (1 << 23) - ((1 << 23) - start) % 8 - (4096 + 2) * 8
        for key in verdict.NAMES:
            r = d["layout"][key]
            n = trial["coverage"][key][1]
            clusters = (n+7)//8
            high = sum(min(8, n-i*8) for i in range(1, clusters, 2)) if fragmented else 0
            if (r["total"] != n or r["high_sectors"] != high or
                    r["spans"] != (clusters if fragmented else 1) or
                    not 8192 <= r["first"] < (1 << 22) or
                    not max(r["first"], r["last"]) <= r["largest_lba"] < (1 << 23) or
                    (r["largest_lba"] >= (1 << 22)) != bool(high) or
                    not verdict.DIGEST.fullmatch(r["extent_sha256"])):
                raise ValueError("SDHC extent " + key)
            first = baseline[key]["first"]
            sectors = []
            for i in range(clusters):
                pos = first + 8*i
                if fragmented and i % 2:
                    pos = next_high
                    next_high -= 16
                sectors.extend(range(pos, pos + min(8, n-8*i)))
            digest = hashlib.sha256(json.dumps(sectors, separators=(",", ":")).encode()).hexdigest()
            if (first != r["first"] or (first-start) % 8 or r["extent_sha256"] != digest or
                    r["last"] != sectors[-1] or r["largest_lba"] != max(sectors) or
                    high != sum(s >= 1 << 22 for s in sectors) or used.intersection(sectors)):
                raise ValueError("SDHC sector sequence " + key)
            used.update(sectors)
            total += high
        if not total <= d["high_blocks"] <= trial["sectors"]:
            raise ValueError("SDHC high LBA count")
        entries[name] = d
    first, second = entries.values()
    if (first["trial"]["qemu"] != second["trial"]["qemu"] or
            first["trial"]["files"] != second["trial"]["files"] or any(
            (first["layout"][key]["extent_sha256"] == second["layout"][key]["extent_sha256"]) !=
            (key == verdict.HELLO) for key in verdict.NAMES)):
        raise ValueError("SDHC controls differ")
    return {"cases": 2, "high_payload_sectors": total, "high_blocks": second["high_blocks"],
            "rtos_abort": 0, "qemu": second["trial"]["qemu"]}


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("records", type=Path, default=EVIDENCE, nargs="?")
    cli.add_argument("--sdhc", type=Path, help="also check two 4 GiB virtual-card records")
    options = cli.parse_args()
    result = replay(options.records)
    if options.sdhc:
        result["sdhc"] = replay_sdhc(options.sdhc, read(options.records/"manifest.json"))
        if result["qemu"] != result["sdhc"]["qemu"]:
            raise ValueError("SDHC and standard runs use different QEMU executables")
    print(json.dumps(result, sort_keys=True))
