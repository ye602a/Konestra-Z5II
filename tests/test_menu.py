"""CPU-only tests. Each damaged receipt must fail an independent check."""
import copy
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "emulation"))
import menu_accept as audit
import menu_replay as ui
import verdict
from replay import read


class MenuTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = read(ui.EVIDENCE / "manifest.json")
        cls.full = read(ui.EVIDENCE / "cases/full.json")
        cls.landscape = read(audit.FINAL / "extra/landscape.json")

    def reject(self, edit, source=None):
        d = copy.deepcopy(source or self.full)
        self.assertEqual(ui.check(d, self.build), [])
        edit(d)
        self.assertTrue(ui.check(d, self.build))

    def test_all(self):
        result = audit.accept()
        self.assertEqual((result["first"], result["final"], result["f12"], result["mapped_windows"],
                          result["diagnostic_starts"]), (13, 13, 72, 54, 46))
        self.assertEqual((result["scripted_frames"], result["paired_frames"]), (749, 108))
        self.assertEqual((result["timer_frames"], result["idle_pairs"]), (78, 2))
        self.assertEqual((result["closing_pairs"], result["launcher_frames"]), (36, 31))
        self.assertEqual(result["additional"][-1]["hello"], 10)
        self.assertEqual(result["additional"][-1]["svc"], 37)

    def test_streams_remain_separate(self):
        self.assertTrue(verdict.check(self.full, self.build))
        self.assertTrue(ui.check(read(ROOT / "docs/evidence/trials/full.json"), self.build))
        self.assertTrue(ui.check(read(ui.EVIDENCE / "cases/gate-19.json"), self.build))
        self.assertTrue(ui.check_gate(self.full, self.build))
        self.assertTrue(ui.verify_case("multi", self.full, self.build))

    def test_fixture_flags(self):
        for key in ("gui_shim", "ui_fixture"):
            self.reject(lambda d: d.update({key: True}))
        self.reject(lambda d: d["native"].update(ready_masks=[19]))
        self.reject(lambda d: d["native"].update(vr_unchanged=False))
        self.reject(lambda d: d["native"]["sensor"].update(raw="0"*64))
        self.reject(lambda d: d["menu"][0]["ready"].__setitem__(1, 1))
        self.reject(lambda d: d["native"].update(imu_mg=[1000, 0, 0]))
        self.reject(lambda d: d["native"].pop("imu_mg"), self.landscape)

    def test_mcu_frame(self):
        self.reject(lambda d: d["native"]["keys"].pop(2))
        self.reject(lambda d: d["native"]["clocked"].pop(2))
        self.reject(lambda d: d["native"]["peer"][1].__setitem__(4, 0))
        self.reject(lambda d: d["native"]["retries"].append([6, 33, 9]))
        self.reject(lambda d: d["menu"][2].update(released=d["menu"][2]["pressed"]))
        self.reject(lambda d: d["native"]["clocked"][2].__setitem__(2, 1))

    def test_no_observer_still_checks_delivery(self):
        d = read(ui.EVIDENCE / "cases/no-probe.json")
        self.reject(lambda x: x["native"]["clocked"].clear(), d)
        self.reject(lambda x: x["native"]["trace"].append([20, 0, "40ff69c8", "0", 67, 1, 6]), d)

    def test_observed_guest_flow(self):
        for pc in ("4038e544", "40ff69c8", "4051412c"):
            def mutate(d):
                t = next(t for t in d["native"]["trace"] if t[2] == pc and t[4] and t[5] != 677)
                t[5] += 1
            self.reject(mutate)
        self.reject(lambda d: d["native"]["trace"].append([8, 0, "40d6a06c", "40d592e8", 0x5020102, 3, 0]))

    def test_ui_identity(self):
        self.reject(lambda d: d["menu"][7]["rows"].pop(0))
        self.reject(lambda d: d["menu"][7].update(count=40))
        self.reject(lambda d: d["menu"][11].update(pointer="0xa028f9fc0"))
        self.reject(lambda d: d["menu"][11].update(selected=1))
        self.reject(lambda d: d["menu"][11]["ui"].update(stage_offset=0x37f4))
        self.reject(lambda d: d["menu"][-1]["ui"].update(close=5))

    def test_el0_independent_counter(self):
        self.reject(lambda d: d["menu"][12].update(module=[2, 0]))
        self.reject(lambda d: d["menu"][12]["ui"].update(delivered=0))
        self.reject(lambda d: d["menu"][13]["ui"].update(consumed=1))
        self.reject(lambda d: d["menu"][23].update(module=[2, 0]))
        self.reject(lambda d: d["sessions"][0]["requests"].pop())
        self.reject(lambda d: d["cpu_exceptions"][0].update(SVC=17))
        self.reject(lambda d: d["sessions"][0].update(faults=1))
        self.reject(lambda d: d["sessions"][0].update(spsr=5))

    def test_screens(self):
        for i in (0, 2, 7, 10, 11, 12, 13, 14, 19, 20, 30):
            self.reject(lambda d: d["menu"][i]["frame"].update(rgb="2"*64))
        self.reject(lambda d: d["menu"][12].update(frame=copy.deepcopy(d["menu"][11]["frame"])))
        self.reject(lambda d: d["menu"][23]["frame"].update(seq=1))
        self.reject(lambda d: d["menu"][12].update(png="../image.png"))
        self.reject(lambda d: d["menu"][-1].update(pools=[700, 1]))
        self.reject(lambda d: d["menu"][-1].update(app=ui.APPMENU))

    def test_bad_png(self):
        with tempfile.TemporaryDirectory() as folder:
            dest = Path(folder)
            (dest / "00_preview.png").write_bytes(b"truncated")
            self.assertTrue(ui.check(self.full, self.build, dest))

    def test_counters_and_completion(self):
        self.reject(lambda d: d["menu"].pop())
        self.reject(lambda d: d["cpu_exceptions"][1].update(Abort=1))
        self.reject(lambda d: d["ticks"][-1].__setitem__(3, 0))
        self.reject(lambda d: d["coverage"][verdict.HELLO].__setitem__(0, 0))
        self.reject(lambda d: d["sessions"][1].update(log_class=2))
        self.reject(lambda d: d["inputs"].update(loader="1"*64))

    def test_fallback(self):
        for name in ("bad-hello", "omit-hello", "stock"):
            d = read(ui.EVIDENCE / "cases" / (name + ".json"))
            self.reject(lambda x: x["menu"][7].update(count=41), d)
            self.reject(lambda x: x["menu"][7].update(ui={"publication": 5}), d)

    def test_gates(self):
        for mask in ui.MASKS:
            d = read(ui.EVIDENCE / "cases" / f"gate-{mask}.json")
            self.assertEqual(ui.check_gate(d, self.build), [])
            d["menu"][0]["ready"][1] ^= 1
            self.assertTrue(ui.check_gate(d, self.build))
        d = read(ui.EVIDENCE / "cases/gate-19.json")
        d["native"]["trace"] = [t for t in d["native"]["trace"] if t[2] != "40432b8c"]
        self.assertTrue(ui.check_gate(d, self.build))

    def test_temperature(self):
        for fixture in ("hot", "ambient"):
            d = read(ui.EVIDENCE / ("power-" + fixture + ".json"))
            self.assertEqual(ui.check_power(d, self.build, fixture), [])
            d["native"]["temperature"][0][2] = 0
            self.assertTrue(ui.check_power(d, self.build, fixture))
        self.reject(lambda d: d["native"].pop("temperature"), self.landscape)
        d = read(ui.EVIDENCE / "power-series.json")
        d[-1]["average"][0] += 1
        with self.assertRaisesRegex(ValueError, "average"):
            audit.power_series(d)

    def test_gui(self):
        window = read(ui.EVIDENCE / "window.json")
        checks = read(ui.EVIDENCE / "window_checks.json")
        self.assertEqual(ui.verify_free(window, checks, self.full, self.build), [])
        checks[2][3] = checks[1][3]
        self.assertTrue(ui.verify_free(window, checks, self.full, self.build))
        steps = read(audit.FINAL / "window_checks.json")
        frames = read(audit.FINAL / "display.json")
        frames[4]["camera_rgb"] = frames[1]["camera_rgb"]
        with self.assertRaisesRegex(ValueError, "window view"):
            audit.panel_view(frames, steps, self.full, 1)

    def test_c3_timer_input(self):
        for fixture in ("20s", "5m", "stock", "hello"):
            d = read(audit.FINAL / "timers" / (fixture + ".json"))
            self.assertEqual(audit.delay.check(d, self.build, fixture), [])
            if fixture in ("20s", "5m"):
                d["menu"][16]["frame"]["rgb"] = d["menu"][13]["frame"]["rgb"]
            else:
                d["native"]["trace"] = [r for r in d["native"]["trace"] if r[2] != "40d56110"]
            self.assertTrue(audit.delay.check(d, self.build, fixture))

    def test_uninterrupted_idle(self):
        d = read(audit.FINAL / "timers/5m.json")
        clocked = d["native"]["clocked"]
        clocked[51][2] = clocked[50][2] + 1_000_000_000
        self.assertIn("insufficient virtual time", audit.delay.check(d, self.build, "5m"))
        with self.assertRaises(ValueError):
            audit.delay.plan("unknown")

    def test_pause_resume(self):
        window, steps, holds = (read(audit.FINAL / "idle" / p)
                                for p in ("window.json", "window_checks.json", "rests.json"))
        audit.check_idle(None, window, steps, holds)
        window["native"]["window"]["pauses"][1]["reports"] += 2
        with self.assertRaisesRegex(ValueError, "pause/resume"):
            audit.check_idle(None, window, steps, holds)

    def test_plan_bounds(self):
        for params in (("full", 8), ("stock", 1), ("other", 0), ("full", 0, 11),
                       ("full", 1, 1), ("stock", 0, 1)):
            with self.assertRaises(ValueError):
                ui.scenario(*params)
        plan = ui.scenario("full", cycles=10)
        self.assertEqual(sum(x.page == ui.PREVIEW for x in plan), 11)
        self.assertEqual(sum(x.name.startswith("hello_first") for x in plan), 3)
        self.assertEqual(plan[-1].presses, 10)


if __name__ == "__main__":
    unittest.main()
