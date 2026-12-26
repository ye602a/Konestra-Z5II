#!/usr/bin/env python3
"""Repeat the host-only WPD marshalling tests that are skipped on Linux."""
import importlib.metadata
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import tempfile

from deps import ROOT, LOCK


def run():
    if sys.platform != "win32" or sys.version_info < (3, 12):
        raise SystemExit("requires Windows and Python 3.12+")
    version = importlib.metadata.version("comtypes")
    if version != "1.4.13":
        raise SystemExit("tested with comtypes==1.4.13")
    revision = LOCK["wl"]["revision"]
    src = ROOT / "work/upstream/wl"
    with tempfile.TemporaryDirectory(prefix="fenestra-wpd-") as name:
        path = Path(name)
        with tempfile.TemporaryFile(dir=path) as buf:
            subprocess.run(["git", "-C", src, "archive", "--format=tar", revision],
                           stdout=buf, check=True)
            buf.seek(0)
            with tarfile.open(fileobj=buf, mode="r:") as repo:
                repo.extractall(path, filter="data")
        env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")
        result = subprocess.run([sys.executable, "-B", "-m", "unittest", "discover", "-s", "tests",
                                 "-p", "test_ptp_client.py", "-v"], cwd=path, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if result.returncode:
            print(result.stdout, file=sys.stderr)
            raise SystemExit(result.returncode)
        found = re.findall(r"^(test_\w+) \(test_ptp_client\.(\w+)\.\w+\) \.\.\. ok\s*$", result.stdout, re.M)
        wpd = [test for test, owner in found if owner == "WpdLocalTests"]
        if len(found) != 8 or len(wpd) != 3 or "skipped" in result.stdout:
            raise RuntimeError("incomplete WPD test run")
        print(json.dumps(dict(sdk=revision, python=sys.version.split()[0], comtypes=version,
                              scope="Windows host-only WPD, no camera", passed=len(found),
                              failed=0, skipped=0, tests=[test for test, _ in found],
                              windows_specific=wpd), sort_keys=True))


if __name__ == "__main__":
    run()
