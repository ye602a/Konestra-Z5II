#!/usr/bin/env python3
"""Run a disposable archive of the pinned SDK's host tests in WSL."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from deps import private_build, LOCK


def run(args):
    env = os.environ.copy()
    env["PATH"] = "/usr/lib/llvm-21/bin:" + str(args.lab.resolve() / "qemu/build") + ":" + env["PATH"]
    with private_build() as tmp:
        sdk = tmp / "sdk"
        # Upstream expects a host page table below 2^39. Win64 supplies a
        # low hint. mmap(NULL) on Linux x86_64 is usually above this bound.
        if args.windows_r17:
            # Execute the original tests unmodified. Cross-compile only
            # their address-space harnesses as native Win64 tests. WSL
            # interop runs the resulting .exe while unittest stays on Linux.
            driver = tmp/"clang"
            driver.write_bytes(Path(__file__).with_name("clang-host.sh").read_bytes())
            driver.chmod(0o700)
            for var in ("VC_DIR", "KIT_DIR", "KIT_VERSION"):
                if not env.get(var):
                    raise ValueError("missing Windows compiler input " + var)
            env["WIN_TARGETS"] = str(tmp/"targets")
            env["PATH"] = str(tmp) + ":" + env["PATH"]
        elif args.low_map:
            # Optional Linux-only fixture change for machines without Win64.
            test = sdk / "tests/test_r17_perf_and_about.py"
            text = test.read_text()
            before = "MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);"
            if text.count(before) != 1 or os.uname().machine != "x86_64":
                raise ValueError("unexpected R17 address-space harness or host ISA")
            test.write_text(text.replace(before, "MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);"))
        if args.mounts:
            env["FENESTRA_TEST_MOUNTS"] = "1"
        cmd = (["unshare", "--mount", "--propagation", "private"] if args.mounts else []) + [
            sys.executable, "-Bu", "host/run_tests_parallel.py", "--workers", str(args.jobs),
            "--tmp-dir", str(tmp / "suites"), "--timeout", "1100",
            "--pattern", args.pattern, "--log", str(tmp / "summary.log")]
        result = subprocess.run(cmd, cwd=sdk, env=env)
        source = (tmp / "summary.log").read_text()
        m = re.search(r"TOTAL_MODULES=(\d+) TOTAL_RAN=(\d+) TOTAL_SKIPPED=(\d+) FAILED=(\d+)", source)
        if not m:
            raise RuntimeError("no host test result")
        summary = dict(zip(("files", "ran", "skipped", "failed_files"), map(int, m.groups())))
        summary.update(sdk=LOCK["wl"]["revision"], linux_x64_low_map=args.low_map,
                       separate_mount_namespace=args.mounts, pattern=args.pattern,
                       skipped_tests=re.findall(r"^(\w+) \([^)]+\) \.\.\. skipped ", source, re.M))
        if args.windows_r17:
            log = tmp/"targets"
            targets = sorted(log.read_text().splitlines()) if log.is_file() else []
            summary.update(windows_harnesses=targets)
            if targets != ["addr_single_z63_c201.c", "addr_single_z9_c532.c"]:
                raise RuntimeError("not all Windows harnesses compiled")
        print(json.dumps(summary, sort_keys=True))
        return result.returncode


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--lab", type=Path, required=True)
    cli.add_argument("-j", "--jobs", type=int, default=3)
    cli.add_argument("--mounts", action="store_true", help="use a private Linux mount namespace")
    cli.add_argument("--pattern", default="test_*.py")
    harness = cli.add_mutually_exclusive_group()
    harness.add_argument("--low-map", action="store_true", help="adapt the archived x86_64 mmap fixture only")
    harness.add_argument("--windows-r17", action="store_true", help="unaltered Win64 VirtualAlloc fixture in WSL")
    raise SystemExit(run(cli.parse_args()))
