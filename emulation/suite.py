#!/usr/bin/env python3
"""One fresh QEMU instance and new private media per regression case."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

import verdict
ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
# label, card mode, wall-clock budget, terminal observation, options
PLAN = [
    ("full", "full", 120, 60, []),
    ("observed", "full", 90, 22, ["--observe"]),
    ("stock", "stock", 28, 18, ["--observe"]),
    ("single", "full", 120, 22, ["--single"]),
    *((mode, mode, 80, 16, []) for mode in ("safe", "safe-fwext", "safe-fenestra",
                                            "safe-furrykon", "folders")),
    *((mode, mode, 75, 15, []) for mode in ("bad-core", "bad-port", "bad-hello", "bad-poc",
                                            "omit-core", "omit-port", "omit-hello", "omit-poc")),
    ("no-card", "no-card", 25, 18, []),
    ("repeat", "full", 100, 30, []),
]


def json_file(path):
    return json.loads(path.read_bytes())


def audit(d, manifest):
    failures = verdict.check(d, manifest)
    profile = ROOT / "targets/z5ii-c120.json"
    lock = json_file(ROOT / "docs/upstream.lock.json")
    if d.get("revision") != lock["qemu"]["pr2"] or d.get("profile") != hashlib.sha256(profile.read_bytes()).hexdigest():
        failures.append("profile or software revision mismatch")
    if d.get("problems") != []:
        failures.append("boot runner reported failure")
    return failures


def save(path, record):
    tmp = path.with_suffix(".tmp")
    with tmp.open("x", encoding="utf-8", newline="\n") as f:
        json.dump(record, f, indent=2, sort_keys=True)
        f.write("\n")
    tmp.replace(path)


def run(opts):
    dest = opts.out.resolve()
    if not dest.is_relative_to(BUILD.resolve()) or dest == BUILD.resolve():
        raise ValueError("use a fresh subdirectory of build/")
    selected = set(opts.cases or (label for label, *_ in PLAN))
    dest.mkdir(mode=0o700, parents=True, exist_ok=False)
    manifest = json_file(BUILD / "manifest.json")
    save(dest/"manifest.json", manifest)
    results = []
    for label, mode, seconds, settle, flags in PLAN:
        if label not in selected:
            continue
        if label == "full" and opts.hold:
            settle = opts.hold
            seconds = settle + 60
        cmd = [sys.executable, "-B", str(ROOT/"emulation/boot.py"), "--mode", mode,
               "--seconds", str(seconds), "--settle", str(settle), *flags]
        for key in ("lab", "p0", "li", "poc"):
            cmd += ["--"+key, str(getattr(opts, key).resolve())]
        print("START", label, flush=True)
        proc = subprocess.run(cmd, stdout=subprocess.PIPE, text=True)
        try:
            trial = json.loads(proc.stdout.splitlines()[-1])
        except (IndexError, json.JSONDecodeError):
            results.append({"case": label, "failures": ["no final QEMU record"]})
            print("FAIL", label, "no final record", flush=True)
            continue
        errors = audit(trial, manifest)
        if proc.returncode:
            errors.append("child exit " + str(proc.returncode))
        if trial["mode"] != mode or trial["observer"] != ("--observe" in flags) or trial["single"] != ("--single" in flags):
            errors.append("wrong scenario")
        last = trial["events"][-1]
        if trial["wall_seconds"] - last[0] < settle - 0.3:
            errors.append("incomplete stability interval")
        save(dest/(label+".json"), trial)
        summary = {"case": label, "mode": mode, "failures": errors, "terminal": last,
                   "seconds": trial["wall_seconds"], "observer": trial["observer"]}
        results.append(summary)
        print("FAIL" if errors else "PASS", label, last, errors, flush=True)
        save(dest/"results.json", results)
    return int(any(rec["failures"] for rec in results) or len(results) != len(selected))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for key in ("p0", "li", "poc", "lab", "out"):
        cli.add_argument("--" + key, type=Path, required=True)
    cli.add_argument("--hold", type=int, help="terminal seconds for the first full boot")
    cli.add_argument("--cases", nargs="+", choices=[case[0] for case in PLAN])
    args = cli.parse_args()
    if args.hold is not None and not 60 <= args.hold <= 7000:
        cli.error("hold must be in 60..7000 seconds")
    raise SystemExit(run(args))
