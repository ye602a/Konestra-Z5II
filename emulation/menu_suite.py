#!/usr/bin/env python3
"""Run 13 independent native camera boots. All images stay in the private output directory."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

import menu_replay as proof


def command(label, opts):
    c = proof.CASES[label]
    directory = Path(__file__).resolve().parent
    script = "menu_gates.py" if c.mask is not None else "native_menu.py"
    cmd = [sys.executable, "-B", "-u", directory / script, "--lab", opts.lab, "--p0", opts.p0,
           "--li", opts.li, "--poc", opts.poc, "--out", opts.out / label]
    if c.mask is not None:
        return cmd + ["--mask", str(c.mask)]
    cmd += ["--mode", c.mode, "--hold-ms", str(c.hold), "--extra", str(c.extra)]
    if c.multi:
        cmd.append("--multi")
    if c.window:
        cmd.append("--window-test")
    if not c.observer:
        cmd.append("--no-observe")
    return cmd


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("p0", "li", "poc", "lab", "out"):
        cli.add_argument("--" + name, type=Path, required=True)
    cli.add_argument("--case", dest="cases", choices=proof.CASES, action="append",
                     help="optional subset, repeat for multiple cases")
    args = cli.parse_args()
    args.out, args.lab = args.out.resolve(), args.lab.resolve()
    cases = args.cases or list(proof.CASES)
    if args.out.exists() or args.out.is_relative_to(proof.PROJECT) or len(set(cases)) != len(cases):
        cli.error("use a new directory outside the source tree and unique cases")
    if args.lab.parent not in (Path("/var/tmp"), Path("/tmp")):
        cli.error("dedicated QEMU laboratory required")
    os.umask(0o077)
    args.out.mkdir(parents=True)
    failures = []
    for label in cases:
        print(f"[{label}]", flush=True)
        code = subprocess.call(command(label, args))
        if code:
            failures.append(label)
            continue
        folder = args.out / label
        d = proof.replay.read(folder / "receipt.json")
        mf = proof.replay.read(folder / "manifest.json")
        errors = proof.verify_case(label, d, mf, folder, args.lab / "scanout")
        if errors:
            print(label, errors[:8], flush=True)
            failures.append(label)
    if failures:
        print("FAIL", ", ".join(failures))
        return 1
    if set(cases) == set(proof.CASES):
        result = proof.replay_menu(images=args.out, live_only=True)
        with (args.out / "results.json").open("x", encoding="ascii") as f:
            json.dump(result, f, sort_keys=True, indent=2)
            f.write("\n")
    print("PASS", len(cases), "independent cold boots")
    return 0


if __name__ == "__main__":
    sys.exit(main())
