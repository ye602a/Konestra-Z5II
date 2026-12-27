# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""SD-only virtual guest instrumentation. Never publish either fixture to the card tree."""
import argparse
import json
from pathlib import Path
import shutil
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"host"))
import build
from build import ensure

# Leave an ordinary allocation live above the stage. The real allocator
# decides whether to serve it from a bin or the top. Never edit its state.
PIN = """
    if (p && n==1540608u) {
        for (unsigned i=0;i<16;++i) {
            unsigned left=z5_pool_remaining();
            if (left<=8534416u+32u || left>8700000u) break;
            if (!z5_general(left-8534416u-16u,0)) break;
        }
    }
"""
# The active card Event 27 increments this 16-bit epoch. Simulate the
# resulting generation, leaving the real flush_task and U29 to recover.
EJECT = """
    if (initial&M3_READY) atomic_fetch_add(W(0x6ac),1u<<(16u*atomic_load(W(0x6a0))));
"""


def fixture(p0, kind):
    base = build.OUT / "m4-furrykon"
    old = build.PORT, build.boot_fragment
    with tempfile.TemporaryDirectory(dir=Path(tempfile.gettempdir())) as tmp:
        try:
            build.PORT = Path(tmp)/"port"
            shutil.copytree(old[0],build.PORT)
            def inject(name,needle,code):
                path = build.PORT/name
                data = path.read_text()
                ensure(data.count(needle)==1, "fixture site moved")
                path.write_text(data.replace(needle,needle+code))
            inject("m4_monitor.inc","void *p=z5_general(n,pool);",PIN)
            if kind=="eject":
                inject("m2_full.c","if (initial&M3_READY) atomic_store(W(0x75c),1);",EJECT)
            build.boot_fragment = lambda *args: ((base/"qemu/loader.fragment").read_bytes(),
                                                  json.loads((base/"qemu/recipe.json").read_bytes()))
            files = build.build(p0,m1="m4-furrykon")
        finally:
            build.PORT,build.boot_fragment=old
    for name,data in files.items():
        if name not in ("manifest.json","FENESTRA/PORTS/P_D6280B.BIN"):
            ensure(data==(base/name).read_bytes(), "non-Port change")
    build.publish(build.OUT/"r158"/kind,files)
    print("PASS virtual SD fixture",kind)


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--p0",type=Path,required=True)
    parser.add_argument("kind",choices=("pinned","eject"))
    options=parser.parse_args()
    fixture(options.p0,options.kind)
