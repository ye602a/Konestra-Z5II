"""Build-time proof of the two unused native page slots and the SDK counter."""
from pathlib import Path
from hashlib import sha256
import struct
import subprocess

import verify_z5ii_profile as verify


def need(condition, message):
    if not condition:
        raise ValueError("menu profile: " + message)


ROOT = 0xA028F9FC0
PAGE = 96
PAGES = (1458, 1588)
NAV = (682, 683, 687, 688, 689, 690, 695, 713, 714, 715, 716, 730, 685, 819)
TERM = 54
STOCK_FONT = 0x4319F36D


def check(profile, eg):
    slots = profile["native_pages"]
    port, extra = profile["port"], profile["extensions"]
    need(slots["first"] == 76664864 and slots["stop"] == port["MENU_STAY_SELECTOR"] == 1762,
         "different page range")
    need(port["SETUP_PAGE_ID"] == 663 and port["STOCK_TEXT_COUNT"] == 3015 and
         port["STOCK_LANGUAGE_COUNT"] == 29, "different stock layout")
    start = verify.BASE + slots["first"]
    need(start - 0x4498B000 + 0xA02808000 == ROOT + PAGE, "unexpected page translation")
    for i in PAGES:
        data = verify.view(eg, start + PAGE * (i - 1), PAGE)
        need(i in slots["gaps"] and len(data) == PAGE and not any(data), f"occupied page {i}")
    # Additional evidence for the leaf-page redisplay call. The stock tap
    # routine dirties its row, passes the page in x0, then submits (3,7).
    for address, size, digest in (
        (0x403e69cc, 24, "9d95c9114f257e9f108409dced248b2b94723c67320cca997d9f37a907de984f"),
        (0x403a71e4, 92, "177385356b24fa7091088412a08b30fd87b7f14741b05ab921589e65e2f479ab"),
        (0x403be91c, 148, "cf95f90c94bce076cdaa2c8744ec03d00d754b44ec99c3d48cc70fd3e00873d3"),
        (0x403fc9e8, 44, "74067386d3a7827b64539fc80cfa3bfae822332a2a1e4dd3710a1d8f075ebdc3"),
    ):
        need(sha256(verify.view(eg, address, size)).hexdigest() == digest, f"redraw {address:#x}")
    # Watch the power transition only on this firmware. The timer and
    # explicit request paths each set a byte at 0xa03385470. Also pin its
    # consumer and its boot-time clear. No host write to the guest.
    for address, size, digest in (
        (0x40d57530, 40, "3d5c0377be55fb72b3657254a1d671a47cd7d93bc9f1b993625d26cdd258bfaf"),
        (0x40d57c44, 44, "24eff89367ad79d5fa7f4e03e1f5e8fbf3b307daa1030fa3e1c14d0fbbe13b45"),
        (0x40d58ea4, 32, "ad77793676bb0f09401076ecc9f5e45a0c568969153119d57da9cdfb2f85e51c"),
        (0x40d591dc, 32, "d6d60ffb5b56b8d608bb189d4a5be8dbdbf9836c54eab7caf1542a9d829a751c"),
    ):
        need(sha256(verify.view(eg, address, size)).hexdigest() == digest, f"power transition {address:#x}")
    nav = int(port["MENU_NAV_TABLE"], 16)
    for i, event in [*enumerate(NAV), (TERM, 1015)]:
        need(struct.unpack("<Q", verify.view(eg, nav + i * 32, 8))[0] == event, f"navigation {i}")
    # The ROM pool uses 3016 boundaries per language, UTF-16 without NUL.
    need(all(STOCK_FONT <= address for address in (int(extra["menu.text-offsets"], 16),
                                                  int(extra["menu.text-pools"], 16))), "map order")
    total = 0
    for l in range(29):
        def lookup(name):
            table = int(extra["menu.text-" + name], 16)
            return struct.unpack("<Q", verify.view(eg, table + l * 8, 8))[0]

        offsets = struct.unpack("<3016I", verify.view(eg, lookup("offsets"), 3016 * 4))
        need(offsets[0] == 0 and offsets[-1] <= 512 * 1024 and
             all(a <= b and not (b & 1) for a, b in zip(offsets, offsets[1:])), "pool boundaries")
        verify.view(eg, lookup("pools"), offsets[-1])
        verify.view(eg, lookup("attrs"), 3015)
        total += offsets[-1]
    need(total == 6812136, "stock text size")
    return total


def write(folder, profile, eg, elf: Path):
    total = check(profile, eg)
    p, ext = profile["port"], profile["extensions"]
    names = ("SETUP_PAGE_ID SETUP_DESCRIPTOR SETUP_HEADER SETUP_ROWS SETUP_EVENTS "
             "SETUP_STOCK_ROW_COUNT SETUP_TEMPLATE_ROW_INDEX SETUP_FIRST_TEXT_ID "
             "SETUP_TEMPLATE_TEXT_ID STOCK_TEXT_COUNT STOCK_LANGUAGE_COUNT PAGE_ROOTS "
             "TEXT_COUNT_ADDR LOCALE_INDEX_ADDR TEXT_POOL_ROOT FONT_MAP_ROOT TEXT_OFFSETS_ROOT "
             "TEXT_ATTR_ROOT MENU_NAV_TABLE MENU_STAY_SELECTOR MENU_BACK_SELECTOR GUI_MUTEX "
             "GUI_LOCK_FN GUI_UNLOCK_FN GUI_CURRENT_PAGE GUI_FIND_ROW GUI_ROW_CHILD "
             "GUI_MARK_DIRTY GUI_COMPOSITOR_SUBMIT GUI_COMPOSITOR_CTX GUI_VALUE_CHILD_ID").split()
    defs = {name: p[name] for name in names}
    for kind in ("pools", "offsets", "attrs"):
        defs["OLD_" + kind.upper()] = ext["menu.text-" + kind]
    defs.update(REDRAW_PAGE="0x403e69cc", OLD_FONTS=hex(STOCK_FONT), ROOT=hex(ROOT), MAIN=PAGES[0], HELLO=PAGES[1],
                TERM=TERM, TEXT_BYTES=total, ROW_DRAW=ext["gui.row-draw"])
    sym = subprocess.check_output(["llvm-nm", "-S", "--defined-only", elf], text=True)
    cells = {}
    for line in sym.splitlines():
        s = line.split()
        if len(s) == 4 and s[3] in ("presses", "stage") and s[2] == "b" and int(s[1], 16) == 4:
            cells[s[3]] = int(s[0], 16)
    need(cells == {"presses": 0x37f4, "stage": 0x37f0}, "check the exact unmodified SDK example")
    defs.update(PRESSES=hex(cells["presses"]), STAGE=hex(cells["stage"]))
    lines = [f"#define ZUI_{key} UINT64_C({v})" for key, v in defs.items()]
    lines.append("#define ZUI_PREFIX {" + ",".join(str(i) for i in NAV) + "}")
    (folder / "ui_profile.h").write_text("\n".join(lines) + "\n", encoding="ascii")
    return dict(pages=list(PAGES), hello_cells=cells, stock_text_bytes=total,
                setup=p["SETUP_PAGE_ID"], algorithm="native-ram-pages-v1")
