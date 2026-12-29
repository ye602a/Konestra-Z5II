#!/bin/bash
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
set -euo pipefail
ulimit -c 0
: "${P0:?set P0}" "${MODEL:?set MODEL}" "${M5A_RANK:?set M5A_RANK}"
R="${E7_RFC:-build/rfc}"
D=build/v052-tests
mkdir -p "$D/tmp"
export TMPDIR="$PWD/$D/tmp"
AF=port-z5ii/e7_af_bh02d
flags=(-std=c11 -Wall -Wextra -Werror -I"$R/include" -I"$AF" -Iport-z5ii -g -O1
       -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie)
gcc-13 --version | head -1
(cd "$R/include" && sha256sum -c -) < port-z5ii/v052/rfc.lock
python3 -B tests/v052_f2.py
gcc-13 "${flags[@]}" tests/test_v052_switch.c -o "$D/switch"
"$D/switch"
for t in contracts eyes furrykon switching; do
    gcc-13 "${flags[@]}" "$R/tests/$t.c" -o "$D/$t"
    "$D/$t"
    echo "PASS upstream $t"
done
python3 -B "$AF/vectors.py" >"$D/vectors.c"
gcc-13 "${flags[@]}" "$D/vectors.c" "$AF/bh02d.c" -o "$D/vectors"
"$D/vectors"
python3 -B host/pack_v41b_subject.py --model "$MODEL" --rank "$M5A_RANK" --p0 "$P0" --out "$D/cards" >"$D/cards.json"
gcc-13 "${flags[@]}" -DZ5_V050 -DZ5_V052 tests/test_v052.c \
    port-z5ii/zsp/zsp_catalog.c port-z5ii/zsp/zsp_geometry.c -o "$D/packages"
"$D/packages" "$P0" "$MODEL" "$D/cards/"{ZSP2,KSP1}"/FENESTRA/SUBJECT/S01.ZSP" "$M5A_RANK" \
    "$(dirname "$MODEL")/PCNNP754_V4.BIN"
python3 -B -c '
import subprocess, sys, tempfile
from pathlib import Path
sys.path.insert(0, "host")
from deps import stage
with tempfile.TemporaryDirectory() as td:
    w = Path(td)
    for n in ("wl", "m6"): stage(n, "revision", w / n)
    m6 = w / "m6/src/platform/z63_c201/module_services"
    exe = w / "power_floor"
    subprocess.run(["gcc-13", "-std=c11", "-Wall", "-Wextra", "-Werror", "-g", "-O1", "-no-pie",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    "-DZ5_DYNAMIC", "-DZ5_V052", "-Iport-z5ii",
                    "-I", str(w / "wl/include"), "-I", str(m6 / "port_abi"),
                    "tests/test_v052_power_floor.c", "port-z5ii/m3_power_status_compat.c",
                    "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
'
