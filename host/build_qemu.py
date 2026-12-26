#!/usr/bin/env python3
"""Build the pinned upstream 79-patch emulator in a fresh local WSL staging area."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess

from deps import LOCK, stage


def build(base: Path, jobs: int, *, menu=False, shared_i2c=False):
    os.umask(0o077)
    base = base.resolve()
    if base.parent not in (Path("/tmp"), Path("/var/tmp")):
        raise ValueError("supply a dedicated directory under /tmp or /var/tmp")
    ref = LOCK["qemu"]
    tar = base / ("qemu-" + ref["base"] + ".tar.xz")
    if hashlib.sha256(tar.read_bytes()).hexdigest() != ref["tar_sha256"]:
        raise ValueError("unrecognized upstream QEMU archive")
    src = base / "qemu"
    src.mkdir(mode=0o700)
    patches = base / "patches_src"
    stage("qemu", "pr2", patches)
    diff = sorted((patches / "patches").glob("*.patch"))
    if [p.name[:4] for p in diff] != [f"{i:04}" for i in range(1, 80)]:
        raise ValueError("incomplete patch series")

    def run(*args):
        subprocess.run(args, cwd=src, check=True)

    run("tar", "-xf", tar, "--strip-components=1", "--no-same-owner")
    for patch in diff:
        print("Applying", patch.name, flush=True)
        run("git", "apply", "--whitespace=nowarn", patch)
    if menu:
        import qemu_menu
        qemu_menu.apply(src, shared_i2c=shared_i2c)
    run("./configure", "--target-list=aarch64-softmmu", "--enable-plugins",
        "--disable-pvg", "--disable-docs", "--disable-werror", "--disable-download",
        "--disable-gtk", "--disable-sdl", "--disable-vnc", "--disable-slirp")
    run("ninja", "-C", "build", "-j", str(jobs), "qemu-system-aarch64")
    exe = src / "build" / "qemu-system-aarch64"
    machine = subprocess.check_output([exe, "-machine", "nikon-z63,help"], text=True)
    if "sd-card" not in machine:
        raise ValueError("Slot 1 virtual SD backend unavailable")
    print("SD backend present, QEMU sha256", hashlib.sha256(exe.read_bytes()).hexdigest())


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("base", type=Path, help="fresh directory containing the locked tar.xz")
    cli.add_argument("-j", "--jobs", type=int, choices=range(1, 33), default=8)
    cli.add_argument("--menu", action="store_true", help="separate menu test build with synthetic peer pacing")
    cli.add_argument("--shared-i2c", action="store_true", help="reproduce the pre-fix touch alias, diagnostic only")
    args = cli.parse_args()
    if args.shared_i2c and not args.menu:
        cli.error("--shared-i2c requires --menu")
    build(args.base, args.jobs, menu=args.menu, shared_i2c=args.shared_i2c)
