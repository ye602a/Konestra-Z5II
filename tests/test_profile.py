"""Host checks of the private image's static witnesses, including negative controls."""
import copy
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import verify_z5ii_profile as v
sys.path.insert(0, str(ROOT / "host"))
import menu_profile as native


class InputTests(unittest.TestCase):
    def test_canonical_numbers(self):
        for item in (False, 4.0, "0X10", "12", "0x01", "+0x10", "-0x1"):
            with self.assertRaises(ValueError):
                v.number(item)
        self.assertEqual(v.number("0xa00000000"), 0xa00000000)

    def test_duplicate(self):
        with self.assertRaisesRegex(v.Invalid, "duplicate"):
            json.loads('{"functions":{"f":1,"f":2}}', object_pairs_hook=v.unique)

    def test_small_image(self):
        with tempfile.TemporaryDirectory() as tmp:
            wrong = Path(tmp) / "empty"
            wrong.touch()
            with self.assertRaisesRegex(v.Invalid, "length"):
                v.read_eg(wrong)

    def test_extra_key_rejected(self):
        d = v.profile()
        d["functions"]["bogus"] = 0
        with self.assertRaises(v.Invalid):
            v.inventory(d)

    def test_empty_port_claim(self):
        d = v.profile()
        d["port"]["CARD_OPEN"] = None
        with self.assertRaises(v.Invalid):
            v.inventory(d)

    def test_alias_grade(self):
        d = v.profile()
        d["port_evidence"]["HEAP_ALLOCATE"]["level"] = "STATIC_HIGH"
        with self.assertRaisesRegex(v.Invalid, "provenance"):
            v.inventory(d)

    def test_version_layout(self):
        for key in ("core_port", "loader", "wlm", "el0_service"):
            d = v.profile()
            d["abi"][key] += 1
            with self.assertRaises(v.Invalid):
                v.inventory(d)


@unittest.skipUnless(os.environ.get("Z5II_P0"), "private input supplied by host/check.py")
class ImageTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.d = v.profile()
        cls.eg = v.read_eg(os.environ["Z5II_P0"])
        cls.cs = v.disassembler()
        cls.names = v.symbols(cls.d)

    def reject_row(self, name, change):
        e = copy.deepcopy(self.d["evidence"][name])
        change(e)
        with self.assertRaises(v.Invalid):
            v.verify_row(self.cs, self.eg, name, self.names[name], e, self.names)

    def test_template(self):
        template = os.environ.get("Z5II_TEMPLATE", ROOT / "work/upstream/wl/targets/z63-c201.json")
        results = v.verify(self.d, self.eg, Path(template))
        self.assertEqual(sum(results["functions"].values()), 80)
        self.assertEqual(sum(results["tables"].values()), 6)
        self.assertEqual(sum(results["port"].values()), 68)
        self.assertEqual(results["functions"]["MISSING"], 0)

    def test_wrong_digest(self):
        self.reject_row("camera.card.open", lambda e: e.update(sha256="0"*64))

    def test_stack(self):
        self.reject_row("camera.card.open", lambda e: e["aapcs64"].update(stack_alloc=[[0, 15]]))

    def test_registers(self):
        self.reject_row("camera.card.read", lambda e: e["aapcs64"]["register_reads"].pop("x1"))

    def test_disconnected_edge(self):
        self.reject_row("rtos.mmu.map", lambda e: e["edges"][0].update(to="rtos.mmu.unmap"))

    def test_bss_reference_hash(self):
        self.reject_row("camera.menu.page-roots", lambda e: e["references"][0].update(sha256="0"*64))

    def test_table_size(self):
        self.reject_row("camera.ui.editor.template", lambda e: e.update(bytes=95))

    def test_never_invent_live(self):
        self.reject_row("camera.menu.page.get", lambda e: e.update(level="LIVE_VERIFIED"))

    def test_missing_with_an_address(self):
        self.reject_row("camera.card.write", lambda e: e.update(level="MISSING"))

    def test_alignment_and_bounds(self):
        for va in (v.RX-4, v.RX+1, v.RX_END-8):
            with self.assertRaises(v.Invalid):
                v.observe(self.cs, self.eg, va, 32)
        with self.assertRaises(v.Invalid):
            v.view(self.eg, v.END-1, 2)

    def test_wrong_global_pin(self):
        d = copy.deepcopy(self.d)
        d["model"] += " (test)"
        with self.assertRaisesRegex(v.Invalid, "semantic"):
            v.verify(d, self.eg)

    def test_dynamic_contract(self):
        d = copy.deepcopy(self.d)
        d["evidence"]["camera.card.read"]["inputs"][1] = "w1 pointer"
        with self.assertRaisesRegex(v.Invalid, "incompatible input"):
            v.verify(d, self.eg, pin=False)

    def test_wrong_directory(self):
        d = copy.deepcopy(self.d)
        d["functions"]["camera.card.directory.next"] = "0x402e7234"
        with self.assertRaises(v.Invalid):
            v.directory_contract(d, self.eg, self.cs)

    def test_auxiliary_consumers(self):
        for name in ("font.select", "ptp.header", "card.format-mbr", "rtos.printf", "boot.legacy-callee"):
            d = copy.deepcopy(self.d)
            d["extensions"][name] = hex(v.number(self.names[name]) + 4)
            with self.assertRaisesRegex(v.Invalid, "optional entry"):
                v.auxiliary_contract(d, self.eg, self.cs)

    def test_bad_gui_fields(self):
        for field in ("GUI_VALUE_STRIDE", "GUI_ROW_STRIDE", "GUI_TITLE_CHILD_ID", "GUI_ARROW_CHILD_ID",
                      "GUI_VALUE_CHILD_ID", "MENU_BACK_SELECTOR", "MENU_BACK_CALLBACK"):
            d = copy.deepcopy(self.d)
            d["port"][field] += 1
            with self.assertRaises(v.Invalid, msg=field):
                v.gui_contract(d, self.eg, self.cs)

    def test_menu_condition_register(self):
        d = copy.deepcopy(self.d)
        d["ui_condition_abi"]["source_page"] = "x0"
        with self.assertRaisesRegex(v.Invalid, "condition call"):
            v.menu_contract(d, self.eg, self.cs)

    def test_transposed_main_rows(self):
        d = copy.deepcopy(self.d)
        d["menu_audit"]["shared_text_ids"][5] = 0
        with self.assertRaisesRegex(v.Invalid, "main menu texts"):
            v.menu_contract(d, self.eg, self.cs)

    def test_unchecked_icon_limit(self):
        d = copy.deepcopy(self.d)
        d["menu_audit"]["icon_records"] = 65535
        with self.assertRaisesRegex(v.Invalid, "icon extent"):
            v.menu_contract(d, self.eg, self.cs)

    def test_poll_contract(self):
        d = copy.deepcopy(self.d)
        d["ui_dispatch_sites"]["poll_sp_offsets"][0] += 16
        with self.assertRaisesRegex(v.Invalid, "instruction contract"):
            v.menu_contract(d, self.eg, self.cs)

    def test_event_digest(self):
        d = copy.deepcopy(self.d)
        d["sysc_events"]["port"]["EVT_SHUTDOWN"]["sha256"] = "0"*64
        with self.assertRaisesRegex(v.Invalid, "SYS EVT_SHUTDOWN"):
            v.layout_checks(d, self.eg)

    def test_nor_layout(self):
        d = copy.deepcopy(self.d)
        d["nor_layout_offset"] = hex(v.number(d["nor_layout_offset"]) - 8)
        with self.assertRaisesRegex(v.Invalid, "NOR layout"):
            v.layout_checks(d, self.eg)

    def test_wrong_displaced_site(self):
        d = copy.deepcopy(self.d)
        d["displaced_sites"]["fx_z63_system_original"] = "boot.legacy-call"
        with self.assertRaisesRegex(v.Invalid, "displaced site coverage"):
            v.inventory(d)

    def test_bad_setup_dimensions(self):
        d = copy.deepcopy(self.d)
        d["port"]["SETUP_STOCK_ROW_COUNT"] += 1
        with self.assertRaisesRegex(v.Invalid, "setup size"):
            v.layout_checks(d, self.eg)

    def test_native_resources(self):
        self.assertEqual(native.check(self.d, self.eg), 6812136)

    def test_native_witnesses(self):
        view = v.view
        port = self.d["port"]
        page1 = v.BASE + self.d["native_pages"]["first"]
        text = v.word(self.eg, int(self.d["extensions"]["menu.text-offsets"], 16), 8)
        for address, why in (
                (page1+(native.PAGES[0]-1)*96, "occupied page"),
                (page1+(native.PAGES[1]-1)*96, "occupied page"),
                (0x403e69cc, "redraw"),
                (0x40d57530, "power transition"),
                (0x40d57c44, "power transition"),
                (0x40d58ea4, "power transition"),
                (0x40d591dc, "power transition"),
                (int(port["MENU_NAV_TABLE"], 16)+native.TERM*32, "navigation"),
                (text, "pool boundaries")):
            def changed(data, at, size):
                span = view(data, at, size)
                if at == address:
                    return bytes([span[0] ^ 1]) + span[1:]
                return span
            with patch.object(v, "view", changed), self.assertRaisesRegex(ValueError, why):
                native.check(self.d, self.eg)

    def test_wrong_image_identity(self):
        d = copy.deepcopy(self.d)
        with self.assertRaisesRegex(v.Invalid, "identity"):
            v.verify(d, self.eg[:-1], pin=False)


if __name__ == "__main__":
    unittest.main()
