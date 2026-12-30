# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Check the stock simplified Chinese bank, including shared Latin AF labels."""
from pathlib import Path
import os
import re
import sys
import subprocess

root=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(root/"host"))
from sc_font import parse_f2,F2_OFFSET,F2_BYTES

with Path(os.environ["P0"]).open("rb") as f:
    f.seek(F2_OFFSET)
    valid=parse_f2(f.read(F2_BYTES))
labels=[]
for name in ("wave_menu.h","wave_pages.inc"):
    src=(root/"port-z5ii/v050"/name).read_text(encoding="utf-8")
    # Only labels emitted in this profile can reach the stock F2 bank.
    src=subprocess.check_output(["gcc-13","-E","-P","-x","c","-DZ5_V052","-DZ5_WAVE1","-"],
        input=re.sub(r"^\s*#include[^\n]*","",src,flags=re.M),text=True)
    labels.extend(s for s in re.findall(r'"([^"\n]*)"',src)
                  if any(ord(c)>=0x4e00 for c in s) or
                  s.startswith(("FurryKON","BHP1","Wolf Icon","Konestra Z5II",
                                "Emulora","LocalSend","P2F")))
labels.append("0123456789 P H")
missing=sorted({c for s in labels for c in s if ord(c) not in valid})
if missing or ord("兽") in valid or "FurryKON BH-02d" not in labels or "无线快传 (WebDrop)" not in labels:
    raise AssertionError(f"stock F2 label audit failed: {missing}")
print(f"PASS C120 F2 {len(labels)} Chinese and shared labels, zero missing glyphs")
