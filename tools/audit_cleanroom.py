#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Clean-room & licensing hygiene audit for Konestra-Z5II tracked and untracked source files."""
from __future__ import annotations

import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]

REQUIRED_FILES = (
    "LICENSE",
    "EXCEPTIONS.md",
    "NOTICE.md",
    "README.md",
    "docs/third-party/Fenestra/LICENSE",
    "docs/third-party/Fenestra/NOTICE",
    "docs/third-party/Fenestra/EXCEPTIONS.md",
)

REQUIRED_NOTICE_LINE = (
    "Required Notice: Fenestra (Copyright the Fenestra contributors). "
    "Not affiliated with or endorsed by Nikon or RED."
)

FORBIDDEN_PATTERNS = (
    ("camera_serial", re.compile(r"\b8017918\b")),
    ("private_onedrive", re.compile(r"(?i)onedrive|fpw参考|z5ii_antigravity_rd")),
    ("private_dump_name", re.compile(r"(?i)p0_read1\.bin")),
    ("private_host_path", re.compile(r"(?i)c:\\users\\hano|d:\\orca|/mnt/[dg]/|/root/ext_tools|z5ii-qemu-lab")),
    ("unlicensed_third_party", re.compile(r"(?i)skyworldp|z52-fxcore")),
)

BARE_ASSERT_RX = re.compile(r"^\s*assert\b", re.MULTILINE)


def audit() -> list[str]:
    errors: list[str] = []
    tracked = subprocess.check_output(
        ["git", "-C", str(ROOT), "ls-files", "--cached", "--others", "--exclude-standard"], text=True
    ).splitlines()
    tracked_set = set(tracked)

    for req in REQUIRED_FILES:
        if req not in tracked_set and not (ROOT / req).is_file():
            errors.append(f"missing required compliance file: {req}")

    notice_path = ROOT / "NOTICE.md"
    if notice_path.is_file():
        notice_txt = notice_path.read_text(encoding="utf-8")
        if REQUIRED_NOTICE_LINE not in notice_txt:
            errors.append("NOTICE.md missing verbatim Fenestra Required Notice line")

    license_path = ROOT / "LICENSE"
    if license_path.is_file():
        lic_txt = license_path.read_text(encoding="utf-8")
        if "PolyForm Noncommercial License 1.0.0" not in lic_txt:
            errors.append("LICENSE is not PolyForm Noncommercial License 1.0.0")

    for rel in tracked:
        path = ROOT / rel
        if not path.is_file():
            errors.append(f"tracked file missing on disk: {rel}")
            continue
        raw = path.read_bytes()
        if rel.startswith("docs/assets/") and rel.endswith(".png"):
            if not raw.startswith(b"\x89PNG\r\n\x1a\n") or len(raw) > 2 * 1024 * 1024:
                errors.append(f"invalid or oversized PNG asset: {rel} ({len(raw)} B)")
            continue
        if b"\x00" in raw:
            errors.append(f"binary tracked file forbidden in source repo: {rel} ({len(raw)} B)")
            continue
        if b"\r\n" in raw:
            errors.append(f"CRLF line endings found: {rel}")
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError as exc:
            errors.append(f"non-UTF-8 file: {rel} ({exc})")
            continue
        if rel != "tools/audit_cleanroom.py":
            for label, rx in FORBIDDEN_PATTERNS:
                if rx.search(text):
                    errors.append(f"forbidden pattern ({label}) in {rel}")
        if rel.endswith(".py") and BARE_ASSERT_RX.search(text):
            errors.append(f"bare Python assert found in {rel}")

    return errors


def main() -> int:
    errors = audit()
    tracked_count = len(
        subprocess.check_output(["git", "-C", str(ROOT), "ls-files", "--cached", "--others", "--exclude-standard"], text=True).splitlines()
    )
    if errors:
        for err in errors:
            print(f"FAIL: {err}", file=sys.stderr)
        print(f"Clean-room audit FAILED ({len(errors)} issue(s) across {tracked_count} files).", file=sys.stderr)
        return 1
    print(f"Clean-room audit PASS ({tracked_count} tracked and untracked files, 0 issues).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
