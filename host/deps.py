"""Stage pinned external inputs in a private temporary directory."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
from contextlib import contextmanager

ROOT = Path(__file__).resolve().parents[1]
LOCK = json.loads((ROOT / "docs" / "upstream.lock.json").read_text())


def stage(name, rev, destination):
    src = ROOT / "work" / "upstream" / name
    if not (src / ".git").is_dir():
        raise FileNotFoundError(f"need ignored checkout work/upstream/{name}")
    tag = LOCK[name][rev]
    command = ["git", "-c", f"safe.directory={src}", "-C", str(src)]
    resolved = subprocess.check_output([*command, "rev-parse", "--verify", tag + "^{commit}"], text=True).strip()
    if resolved != tag:
        raise ValueError("unexpected reference commit")
    destination.mkdir(mode=0o700)
    with tempfile.TemporaryFile(dir=destination.parent) as buf:
        subprocess.run([*command, "archive", "--format=tar", tag], stdout=buf, check=True)
        buf.seek(0)
        subprocess.run(["tar", "--extract", "--no-same-owner", "-C", destination], stdin=buf, check=True)


@contextmanager
def private_build():
    os.umask(0o077)
    with tempfile.TemporaryDirectory(dir="/tmp", prefix="fenestra-build-") as tmp:
        base = Path(tmp)
        stage("wl", "revision", base / "sdk")
        yield base
