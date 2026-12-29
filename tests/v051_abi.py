# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Sanitized LP64 parser checks for the two fixed profiles and both editions."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"host"))
from deps import private_build
import build
import v050


def run(root):
    fk=Path(os.environ["FK"])
    build.ensure(build.sha(fk.read_bytes())==build.FK_SHA,"reference WLM digest")
    with private_build() as tmp:
        sdk=tmp/"sdk"
        hello=(root/v050.v051.RELEASE/"FENESTRA/hello.wlm").read_bytes()
        build.bindings(tmp,build.verify.profile(),{"core_abi_sha256":build.CORE_ABI},hello,m2=True)
        dst=tmp/"abi"
        subprocess.run(["gcc-13","-std=c11","-O1","-g","-fno-omit-frame-pointer","-no-pie",
                        "-Wall","-Wextra","-Werror","-fsanitize=address,undefined,leak",
                        "-fno-sanitize-recover=all","-DZ5_V050","-I",tmp,"-I",sdk/"include",
                        ROOT/"tests/abi.c",*(sdk/"src"/(s+".c") for s in
                        ("module","core_port","sha256","memory","card_payload")),"-o",dst],check=True)
        for profile in v050.UNITS:
            files=root/profile/"FENESTRA"
            print(profile,flush=True)
            subprocess.run([dst,files/"BOOT.BIN",files/"PORTS/P_D6280B.BIN",files/"hello.wlm",
                            files/"demo.wlm",fk],cwd=tmp,check=True)


if __name__=="__main__":
    cli=argparse.ArgumentParser()
    cli.add_argument("--build-dir",type=Path,required=True)
    run(cli.parse_args().build_dir.resolve())
