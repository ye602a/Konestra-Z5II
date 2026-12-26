#!/usr/bin/env python3
"""Paired stock power checks on physical I2C transactions. No user input or menu shims."""
import argparse
import os
from pathlib import Path

import boot
from build import ROOT
from native_menu import Display, Trace, save
import menu_replay as proof


class Thermal(Display):
    def survey(self, qmp, stats, ticks):
        return []   # The comparison and the power notification precede all keys.

    def finish(self, result, stats, manifest):
        self.annotate(result, stats)
        result.update(schema="fenestra-z5ii.power-check/v1", fixture=self.args.fixture)
        result["problems"] = proof.check_power(result, manifest, self.args.fixture)
        save(self.folder / "receipt.json", result)
        print(self.args.fixture, "comparison",
              [r[4:] for r in stats.ui if r[2] == "40c9049c"],
              "power", [r[4:6] for r in stats.ui if r[2] == "40d6a06c"],
              "PASS" if not result["problems"] else result["problems"], flush=True)
        return result


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("lab", "p0", "li", "poc", "out"):
        cli.add_argument("--" + name, type=Path, required=True)
    cli.add_argument("--fixture", choices=("ambient", "hot"), required=True)
    cli.add_argument("--multi", dest="single", action="store_false")
    args = cli.parse_args()
    args.lab, args.out = args.lab.resolve(), args.out.resolve()
    if args.out.is_relative_to(ROOT.resolve()) or args.out.exists():
        cli.error("use a new directory outside this project")
    if args.lab.parent not in (Path("/tmp"), Path("/var/tmp")):
        cli.error("use an isolated menu lab")
    args.mode = "stock"
    args.observe = True
    args.gui_shim = args.ui_fixture = args.menu = args.blank_nand = args.debug = False
    args.hold_ms, args.extra = 240, 0
    args.seconds = args.settle = 21
    os.umask(0o077)
    args.out.mkdir(parents=True)
    os.environ["Z5II_UI_TEMPERATURE"] = args.fixture
    result = boot.run(args, display=Thermal(args), stats_class=Trace)
    return int(bool(result["problems"]))


if __name__ == "__main__":
    raise SystemExit(main())
