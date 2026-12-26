#!/usr/bin/env python3
"""Check pinned Git objects. Use --fetch to create missing ignored checkouts."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

from deps import LOCK, ROOT

CACHE = ROOT / "work/upstream"


def git(path, *args):
    return subprocess.check_output(["git", "--no-optional-locks", "-c", f"safe.directory={path}",
                                    "-C", path, *args], text=True).strip()


def verify(path, refs):
    if not (path / ".git").is_dir():
        raise ValueError("missing independent Git checkout " + path.name)
    for sha in refs:
        if git(path, "rev-parse", "--verify", sha+"^{commit}") != sha:
            raise ValueError("wrong commit in " + path.name)


def prepare(name, fetch):
    item = LOCK[name]
    refs = [item["revision"]]
    if name == "qemu":
        refs.append(item["pr2"])
    if not re.fullmatch(r"[a-zA-Z0-9_-]+/[a-zA-Z0-9_-]+", item["repo"]) or not all(
            re.fullmatch("[0-9a-f]{40}", rev) for rev in refs):
        raise ValueError("invalid dependency lock")
    path = CACHE / name
    if path.resolve() != path or not path.is_relative_to(ROOT):
        raise ValueError("do not use symlinks in the ignored cache path")
    if not path.exists() and fetch:
        CACHE.mkdir(mode=0o700, parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=CACHE, prefix=".prepare-") as temp:
            stage = Path(temp) / name
            stage.mkdir(mode=0o700)
            git(stage, "init", "-q")
            git(stage, "remote", "add", "origin", "https://github.com/" + item["repo"] + ".git")
            for i, sha in enumerate(refs):
                git(stage, "fetch", "--no-tags", "--depth=1", "origin", sha)
                if i:
                    git(stage, "branch", "pr2", sha)
            verify(stage, refs)
            git(stage, "-c", "core.autocrlf=false", "checkout", "--detach", "-q", refs[0])
            if path.exists():
                raise FileExistsError("checkout arrived concurrently: " + name)
            stage.rename(path)
    verify(path, refs)
    print(name, *refs)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--fetch", action="store_true", help="network only for absent directories")
    cli.add_argument("--all", action="store_true", help="also check the two design references")
    opts = cli.parse_args()
    for k in (("wl", "m6", "z8", "qemu") if opts.all else ("wl", "qemu")):
        prepare(k, opts.fetch)
