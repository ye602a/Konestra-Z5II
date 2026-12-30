#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Validate and stage local RC3 assets after build.py, wireless and .2A packing.

Use only local build products. Leave separately supplied models, sounds and
user configuration alone. Record staged assets separately from the builder
manifest so an old checkout cannot mistake these files for NOR inputs.
"""
import hashlib
import json
from pathlib import Path

from pack_emulora_2a import STOCKS, validate

BUILD = Path(__file__).resolve().parents[1] / "build"
HIF_SHA = "2fb26f8087eb08153a349d596db78249a7a233c4f684284db9eaef8d4bc1c5e2"


def info(blob):
    return dict(bytes=len(blob), sha256=hashlib.sha256(blob).hexdigest())


def assets():
    wifi = BUILD / "wireless"
    font = (BUILD / "v060-assets/FONT_V060.HIF").read_bytes()
    if len(font) != 42570 or info(font)["sha256"] != HIF_SHA:
        raise ValueError("unexpected Slot 1 font")
    sh = (wifi / "KBOOT.SH").read_bytes()
    if not (32 <= len(sh) <= 65536 and sh.startswith(b"sh eval ") and
            sh.rstrip().endswith(b"&") and sh.count(b"0x00000000") == 1):
        raise ValueError("KBOOT.SH violates the channel 0 contract")
    sendd = (wifi / "konestra-sendd-arm64").read_bytes()
    if not (1024 <= len(sendd) <= 2097152 and sendd[:6] == b"\x7fELF\x02\x01"
            and int.from_bytes(sendd[18:20], "little") == 183):
        raise ValueError("expected AArch64 SENDD")
    files = {"FONT_V060.HIF": font, "KBOOT.SH": sh, "SENDD.BIN": sendd}
    seen = set()
    for _, name in STOCKS:
        rel = "EMULORA/" + name
        data = (BUILD / "emulora_pack" / rel).read_bytes()
        words = validate(data)
        if any(words[:10]) or data in seen:
            raise ValueError("expected distinct recipes with native WB matrix: " + name)
        seen.add(data)
        files[rel] = data
    return files


def stage(profile, files):
    out = BUILD / profile
    root = out / "FENESTRA"
    manifest = json.loads((out / "manifest.json").read_bytes())
    if (manifest["m1_profile"] != profile or not manifest["experimental_no_go"]
            or manifest.get("candidate") != "RC3"):
        raise ValueError("unexpected profile or acceptance status")
    if any(p.name.lower() in ("demo.wlm", "hello.wlm") for p in root.rglob("*")):
        raise ValueError("remove sample modules before staging RC3")
    catalog = {}
    for name in ("BOOT.BIN", "PORTS/P_D6280B.BIN"):
        catalog[name] = info((root / name).read_bytes())
        if catalog[name] != manifest["files"]["FENESTRA/" + name]:
            raise ValueError("stale firmware " + name)
    for name, blob in files.items():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        if not path.is_file() or path.read_bytes() != blob:
            path.write_bytes(blob)
        if path.read_bytes() != blob:
            raise OSError("readback failed for " + name)
        catalog[name] = info(blob)
    result = dict(profile=profile, candidate=manifest["candidate"], build_tag=manifest["build_tag"], hardware_target=False,
                  files=catalog, plugin=info((out / (profile + ".zplugin")).read_bytes()))
    (out / "sd-assets.json").write_bytes((json.dumps(result, indent=2, sort_keys=True) + "\n").encode())
    print(profile, len(catalog), "files verified", result["plugin"]["sha256"])


if __name__ == "__main__":
    products = assets()
    for target in ("v060-release", "v060-dev"):
        stage(target, products)
