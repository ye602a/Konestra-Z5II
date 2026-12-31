#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Validate and stage local RC3 assets after build.py, wireless and .2A packing.

Use only local build products. Leave separately supplied models, sounds and
user configuration alone. Record staged assets separately from the builder
manifest so an old checkout cannot mistake these files for NOR inputs.
"""
import argparse
import struct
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


def reuse_rc3_boot(profile, baseline):
    """Use the original, already distributed loader with a smaller Port.

    build.py sizes a new loader to each exact mapping. The previous loader
    accepts any mapping <= its cap. Reject *all* other binary differences.
    """
    pins = {"v060-dev": "4931953ed492d3dda12be1081a26c924cce6586660d3190dedd7c20130dbee2d",
            "v060-release": "29b66ac43a7f1c93c989cf69eed22b5abe4ea34462fca1e907d4e387575f2b11"}
    name = "FENESTRA/BOOT.BIN"
    old = (baseline / ("sd_pack_" + profile[5:]) / name).read_bytes()
    root = BUILD / profile
    path = root / "manifest.json"
    manifest = json.loads(path.read_bytes())
    boot = (root / name).read_bytes()
    port = (root / "FENESTRA/PORTS/P_D6280B.BIN").read_bytes()
    rx, _, rw = struct.unpack_from("<III", port, 80)
    mapped = (rx + rw + 4095) & ~4095
    if info(old)["sha256"] != pins[profile] or info(boot) != manifest["files"][name]:
        raise ValueError("unrecognized RC3 loader")
    if mapped != manifest["ddr"]["port"]["mapped"] or mapped > 90 * 4096:
        raise ValueError("Port exceeds RC3 reserve")
    if boot == old:
        return
    # Pinned Core loads cap+4095 into w1 (MOVZ + MOVK) and compares
    # total_mem with cap (CMP w24,#pages,lsl #12). No code is patched.
    words = struct.unpack_from("<II", boot, 89184)
    if (words != (0x52800001 | (((mapped + 4095) & 65535) << 5),
                  0x72a00001 | (((mapped + 4095) >> 16) << 5)) or
            struct.unpack_from("<I", boot, 89724)[0] != 0x7140031f | ((mapped >> 12) << 10)):
        raise ValueError("unexpected Core cap instructions")
    if len(boot)!=len(old) or any(a!=b and not (20<=i<24 or 89184<=i<89192 or 89724<=i<89728)
                                  for i,(a,b) in enumerate(zip(boot,old))):
        raise ValueError("unrelated loader drift")
    manifest["files"][name] = info(old)
    manifest["port_reserve"] = 90*4096
    (root / name).write_bytes(old)
    path.write_bytes((json.dumps(manifest,indent=2,sort_keys=True)+"\n").encode())


def stage(profile, files):
    out = BUILD / profile
    root = out / "FENESTRA"
    manifest = json.loads((out / "manifest.json").read_bytes())
    if (manifest["m1_profile"] != profile or not manifest["experimental_no_go"]
            or manifest.get("candidate") != "BH-02e" or manifest.get("version") != "0.7.0"):
        raise ValueError("unexpected profile or acceptance status")
    if any(p.name.lower() in ("demo.wlm", "hello.wlm") for p in root.rglob("*")):
        raise ValueError("remove sample modules before staging BH-02e")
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
    cli = argparse.ArgumentParser()
    cli.add_argument("--reuse-rc3-boot", type=Path, metavar="HANDOFF_ROOT")
    args = cli.parse_args()
    products = assets()
    for target in ("v060-release", "v060-dev"):
        if args.reuse_rc3_boot:
            reuse_rc3_boot(target,args.reuse_rc3_boot)
        stage(target, products)
