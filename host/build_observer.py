#!/usr/bin/env python3
"""Build a read-only QEMU observation plugin from the exact verified inventory."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

from build import ROOT, ensure, sha, verify


def compile_plugin(base, p0, *, menu=False, timers=False):
    ensure(not timers or menu, "timer probe requires --menu")
    output = "observe-timer.so" if timers else "observe.so"
    base = base.resolve()
    ensure(base.parent in (Path("/tmp"), Path("/var/tmp")), "use an isolated WSL directory")
    include = base/"qemu/include/qemu"
    ensure((include/"qemu-plugin.h").is_file(), "QEMU headers missing")
    p = verify.profile()
    verify.verify(p, verify.read_eg(p0))
    entries = {k: verify.number(a) for k, a in verify.symbols(p).items()
               if p["evidence"][k]["kind"] in ("function", "probe")}
    ensure(all(re.fullmatch(r"[a-zA-Z0-9._-]+", k) for k in entries), "non-identifier")
    rows = [f'    {{ {a:#x}, "{k}", {{0}} }},' for k, a in sorted(entries.items(), key=lambda e: e[1])]
    with tempfile.TemporaryDirectory(dir=base) as tmp:
        path = Path(tmp)
        (path/"sites.inc").write_text("\n".join(rows) + "\n", encoding="ascii")
        flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "glib-2.0"], text=True).split()
        subprocess.run(["gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC",
                        *(["-DZ5_MENU_PROBE=1"] if menu else []),
                        *(["-DZ5_TIMER_PROBE=1"] if timers else []),
                        "-I"+str(include), "-I"+tmp, ROOT/"emulation/observe.c",
                        "-o", path/"observe.so", *flags], check=True)
        if menu and not timers:
            libs = subprocess.check_output(["pkg-config", "--cflags", "--libs", "libpng"], text=True).split()
            subprocess.run(["gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                            ROOT/"emulation/scanout.c", "-o", path/"scanout", *libs, *flags], check=True)
            (path/"scanout").replace(base/"scanout")
        (path/"observe.so").replace(base/output)
    print(len(rows), "guest locations, observer sha256", sha((base/output).read_bytes()))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--p0", type=Path, required=True)
    cli.add_argument("--lab", type=Path, required=True)
    cli.add_argument("--menu", action="store_true", help="include menu probes and scanout recorder")
    cli.add_argument("--timers", action="store_true", help="also build separate timer observer with --menu")
    args = cli.parse_args()
    if args.timers and not args.menu:
        cli.error("--timers requires --menu")
    compile_plugin(args.lab, args.p0, menu=args.menu)
    if args.timers:
        compile_plugin(args.lab, args.p0, menu=True, timers=True)
