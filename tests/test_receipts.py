"""Offline regression and fault injection against the compact guest evidence."""
import copy
import os
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "emulation"))
import replay
import verdict


class GuestEvidence(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.path = Path(os.environ.get("Z5II_RECORDS", replay.EVIDENCE))
        cls.manifest = replay.read(cls.path / "manifest.json")
        cls.full = replay.read(cls.path / "full.json")

    def reject(self, patch, label="full"):
        d = copy.deepcopy(self.full) if label == "full" else replay.read(self.path / (label + ".json"))
        self.assertEqual(replay.verify_case(label, d, self.manifest), [])
        patch(d)
        self.assertTrue(replay.verify_case(label, d, self.manifest))

    def test_all(self):
        r = replay.replay(self.path)
        self.assertEqual((r["cases"], r["complete"], r["rejections"], r["controls"]), (19, 9, 8, 2))

    def test_sdhc(self):
        report = replay.replay_sdhc(ROOT / "docs/evidence/sdhc", self.manifest)
        self.assertEqual((report["cases"], report["high_payload_sectors"]), (2, 375))
        baseline = replay.read(replay.EVIDENCE / "full.json")
        self.assertEqual(report["qemu"], baseline["qemu"])

    def reject_sdhc(self, mutate, error):
        def read_test_record(path):
            trial = saved(path)
            if path.stem == "split":
                mutate(trial)
            return trial
        saved = replay.read
        with patch.object(replay, "read", side_effect=read_test_record):
            with self.assertRaisesRegex(ValueError, error):
                replay.replay_sdhc(ROOT / "docs/evidence/sdhc", self.manifest)

    def test_high_sector_omission(self):
        self.reject_sdhc(lambda d: d.update(high_blocks=374), "high LBA")

    def test_sector_chain(self):
        for name in verdict.NAMES:
            self.reject_sdhc(lambda d: d["layout"][name].update(extent_sha256="1"*64), "sector sequence")
        self.reject_sdhc(lambda d: d["layout"][verdict.PORT].update(first=25274), "sector sequence")
        self.reject_sdhc(lambda d: d["layout"][verdict.BOOT].update(largest_lba=8355833), "sector sequence")

    def test_sdhc_sessions_and_heartbeat(self):
        self.reject_sdhc(lambda d: d["trial"]["sessions"][1].update(
            task_id=d["trial"]["sessions"][0]["task_id"]), "environment or boot state")
        self.reject_sdhc(lambda d: d["trial"]["cpu_exceptions"][0].update(IRQ=1), "environment or boot state")
        self.reject_sdhc(lambda d: d["trial"]["cpu"][0].update(PC=""), "environment or boot state")

    def test_identifiers(self):
        for key in ("manifest", "firmware", "profile", "revision", "sdk"):
            self.reject(lambda d: d.update({key: "1"*64}))
        for key in ("li", "loader", "poc"):
            self.reject(lambda d: d["inputs"].update({key: "1"*64}))

    def test_files(self):
        for k in verdict.NAMES:
            self.reject(lambda d: d["files"].update({k: "0"*64}))
            self.reject(lambda d: d["coverage"][k].__setitem__(0, d["coverage"][k][0]-1))
        self.reject(lambda d: d.update(data_readback=False))
        self.reject(lambda d: d.update(sectors=100))

    def test_gate(self):
        self.reject(lambda d: d["control"].update(gate=34))
        self.reject(lambda d: d["control"].update(flags=0x7f))
        self.reject(lambda d: d["port"].update(inspected=1))
        self.reject(lambda d: d["port"].update(prepared=1))

    def test_session(self):
        for key, value in (("spsr", 5), ("context_errors", 1), ("faults", 1), ("entries", 2),
                           ("returns", 2), ("ui_count", 1), ("elr", "0x1")):
            self.reject(lambda d: d["sessions"][0].update({key: value}))
        self.reject(lambda d: d["sessions"][1].update(task_id=d["sessions"][0]["task_id"]))
        self.reject(lambda d: d["sessions"][1]["requests"][5].__setitem__(3, 8))
        self.reject(lambda d: d["port"]["furrykon"].update(caps=0xFFFFFFFF))
        self.reject(lambda d: d["port"].update(port=hex(int(d["port"]["hello"]["base"], 16)-4096)))
        self.reject(lambda d: d["port"].update(core="0xa17199001"))

    def test_telemetry(self):
        self.reject(lambda d: d["cpu_exceptions"][0].update(SVC=16))
        for cpu in range(3):
            self.reject(lambda d: d["cpu_exceptions"][cpu].update({"Data Abort": 1}))
            self.reject(lambda d: d["cpu_exceptions"][cpu].update({"Prefetch Abort": 1}))
        self.reject(lambda d: d["ticks"][-1].__setitem__(3, 0))
        self.reject(lambda d: d.update(ticks=d["ticks"][-2:]))
        self.reject(lambda d: d["ticks"][6].__setitem__(2, d["ticks"][5][2]))
        self.reject(lambda d: d.update(wall_seconds=d["events"][-1][0]+7))
        self.reject(lambda d: d.update(drained=False))
        self.reject(lambda d: d.update(linux_banner=False))
        self.reject(lambda d: d.update(gui_shim=True))
        self.reject(lambda d: d.update(completed=False))

    def test_linux_is_separate(self):
        d = copy.deepcopy(self.full)
        d["cpu_exceptions"][3]["Data Abort"] += 1
        self.assertFalse(replay.verify_case("full", d, self.manifest))

    def test_flag_cases(self):
        for mode in verdict.FLAG:
            self.reject(lambda d: d["sessions"][1].update(path_mask=0), mode)
            self.reject(lambda d: d["sessions"][1].update(closes=0), mode)
            self.reject(lambda d: d["sessions"][1].update(log_class=1), mode)
            self.reject(lambda d: d.update(flag=None), mode)

    def test_observation(self):
        self.reject(lambda d: d["hits"].pop("camera.card.read"), "observed")
        self.reject(lambda d: d.update(observations=[]), "observed")
        self.reject(lambda d: d.update(site_count=80), "observed")
        self.reject(lambda d: d.update(single=False), "single")

    def test_refusal(self):
        for mode in [*verdict.CHANGED, *verdict.SKIP, "stock", "no-card"]:
            self.reject(lambda d: d["cpu_exceptions"][0].update(SVC=1), mode)
            self.reject(lambda d: d.update(sessions=self.full["sessions"]), mode)
        self.reject(lambda d: d["port"].update(inspected=0), "bad-poc")
        self.reject(lambda d: d.update(slot1=True), "no-card")


if __name__ == "__main__":
    unittest.main()
