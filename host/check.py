#!/usr/bin/env python3
"""Run the project's checks, using read-only private inputs on a Linux host."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import unittest

from deps import ROOT, LOCK, private_build
from build import OUT, CORE_ABI, POC_SHA, bindings, ensure, verify, sha

sys.path.insert(0, str(ROOT / "emulation"))
import card


def files(poc, out):
    f = card.inputs(poc, out)
    meta = verify.profile(out / "manifest.json")
    ensure(meta["external_module_sha256"] == POC_SHA and
           meta["target"] == "z5ii-c120" and meta["abi"] == verify.profile()["abi"] and
           set(meta["files"]) == set(f) - {card.POC}, "build manifest does not match files")
    ensure(struct.unpack_from("<5I", f[card.BOOT], 28) == (344064, 4, 96, 344068, 722),
           "reference FPI1 extent or relocation count changed")
    recipe = json.loads(f[card.RECIPE], object_pairs_hook=verify.unique)
    frag = f[card.FRAG]
    ensure(recipe["fragment_sha256"] == sha(frag) and recipe["firmware"] == verify.EG_SHA and
           recipe["policy"] == "mount-event-25" and recipe["origin"] == "0x401fd000" and
           recipe["site"] == verify.profile()["extensions"]["loader.system-dispatch"] and
           recipe["control"] == "0x401ff000" and recipe["missing_word_offset"] == 4 and
           8 <= len(frag) <= 8192 and frag[4:8] == bytes(4), "bad QEMU recipe")
    return f


def check_parser(tmp, out, poc, sanitizer):
    sdk = tmp / "sdk"
    sources = ["module", "core_port", "sha256", "memory", "card_payload"]
    flags = (["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer",
              "-g", "-O1", "-no-pie"] if sanitizer else ["-O2"])
    target = tmp / "check"
    cmd = ["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", *flags, "-I", tmp,
           "-I", sdk / "include", ROOT / "tests/abi.c",
           *(sdk / "src" / (s + ".c") for s in sources), "-o", target]
    subprocess.run(cmd, check=True)
    subprocess.run([target, out / card.BOOT, out / card.PORT, out / card.HELLO,
                    out / "examples/demo.wlm", poc], check=True)


def run(opts):
    out = opts.build.resolve()
    p0, poc = opts.p0.resolve(), opts.poc.resolve()
    records = opts.records.resolve()
    os.environ.update(Z5II_P0=str(p0), Z5II_RECORDS=str(records),
                      PYTHONDONTWRITEBYTECODE="1")
    data = files(poc, out)
    manifest = (out / "manifest.json").read_bytes()
    if not opts.host_only:
        ensure(manifest == (records/"manifest.json").read_bytes(), "recorded and local builds differ")
    with private_build() as tmp:
        p = verify.profile()
        checked = verify.verify(p, verify.read_eg(p0), tmp / "sdk/targets/z63-c201.json")
        bindings(tmp, p, {"core_abi_sha256": CORE_ABI}, data[card.HELLO])
        for sanitize in (False, True):
            check_parser(tmp, out, poc, sanitize)
    calls = json.loads(subprocess.check_output([sys.executable, "-B", ROOT/"tests/arm64_calls.py",
                                                "--p0", p0]))
    ensure(calls["functions"] == 80 and calls["count"] >= 451 and calls["auxiliaries"] >= 17, "ARM64 coverage fell")
    suite = unittest.defaultTestLoader.discover(str(ROOT/"tests"),
                                                pattern="test_profile.py" if opts.host_only else "test_*.py")
    status = unittest.TextTestRunner(verbosity=2 if opts.verbose else 1).run(suite)
    ensure(status.wasSuccessful() and not status.skipped, "failed or skipped local tests")
    ensure(manifest == (out/"manifest.json").read_bytes(), "build changed while testing")
    print(json.dumps(dict(schema="fenestra-z5ii.host/v1", sdk=LOCK["wl"]["revision"],
                          manifest=hashlib.sha256(manifest).hexdigest(), profile_checks=checked,
                          parser=["gcc", "gcc-asan-ubsan"], calls=calls, tests=status.testsRun,
                          replay=not opts.host_only, skipped=len(status.skipped), failed=len(status.failures)),
                     sort_keys=True))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--p0", type=Path, required=True)
    cli.add_argument("--poc", type=Path, required=True)
    cli.add_argument("--build", type=Path, default=OUT)
    cli.add_argument("--records", type=Path, default=ROOT / "docs/evidence/trials")
    cli.add_argument("--host-only", action="store_true", help="skip QEMU regression replay only")
    cli.add_argument("-v", "--verbose", action="store_true")
    run(cli.parse_args())
