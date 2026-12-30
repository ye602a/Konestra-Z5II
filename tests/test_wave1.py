# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
import ast
import json
import os
import re
import struct
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"host"))
import sc_font
import v050
import v051


def f2_data():
    with Path(os.environ["Z5II_P0"]).open("rb") as f:
        f.seek(sc_font.F2_OFFSET)
        return f.read(sc_font.F2_BYTES)


def write_sc_map(tmp):
    path=Path(tmp)/"v050"
    path.mkdir()
    (path/"sc_map.h").write_text(sc_font.sc_header(f2_data()),encoding="ascii")


def sc_labels(wave,dev):
    """Project active menu literals, including Chinese-only Latin text."""
    defines=["Z5_V050","Z5_M3_SD","Z5_M2_FULL","Z5_DYNAMIC"]
    if wave:
        defines.append("Z5_WAVE1")
    if dev:
        defines.append("Z5_DEV")

    def project(name):
        src=(ROOT/"port-z5ii"/name).read_text(encoding="utf8")
        # Use the actual preprocessor for nested profile branches. Headers
        # with labels are projected explicitly, not via the camera SDK.
        src=re.sub(r"^\s*#\s*(include|pragma)\b.*","",src,flags=re.M)
        return subprocess.run(["gcc-13","-E","-P","-x","c",*["-D"+d for d in defines],"-"],
                              input=src,text=True,capture_output=True,check=True).stdout

    literal=r'"(?:[^"\\]|\\.)*"'
    def strings(text):
        return [ast.literal_eval(s) for s in re.findall(literal,text)]

    def chinese(text):
        # zh ? "SC" : "EN" and zh ? variable : "EN".
        return re.sub(r'\bzh\s*\?\s*('+literal+r'|\w+)\s*:\s*'+literal,r'\1',text)

    menu=project("m2_menu.c")
    labels=["0123456789"]  # slot, status and counter formatting
    labels.extend(re.findall(r'label\(LABEL_(?:MAIN|BACK),\s*"([^"]*)"\)',menu))
    if not wave:
        subject=menu.split("static void subject_labels(",1)[1].split("\n}",1)[0]
        labels.extend(strings(chinese(subject)))
    # Also catch new SC literals outside the existing subject subpage.
    labels.extend(s for s in strings(menu) if not s.isascii() and s not in labels)
    if wave:
        def select(bank):
            # A [language][...] initializer. Keep all entries of bank 1,
            # including strings with no Chinese characters at all.
            # Convert initializer braces only. Literal braces are among
            # the 18 unsupported ASCII characters and must survive intact.
            braces={"{":"[","}":"]"}
            values=re.sub(literal+r'|[{}]',lambda m:braces.get(m[0],m[0]),bank[1])
            en,zh=ast.literal_eval(values)
            if len(en)!=len(zh):
                raise ValueError("asymmetric menu bank")
            return json.dumps(zh,ensure_ascii=False)
        for name in ("wave_menu.h","wave_pages.inc","wave.inc"):
            src=project("v050/"+name)
            src=re.sub(r'static const char \*const \w+\[\][^=;]*=\s*(\{[^;]*\});',select,src)
            for s in strings(chinese(src)):
                # SD path and U98 key data are not rendered as menu text.
                if name=="wave.inc" and s in (r"A:\FENESTRA\PHOTO.2A",
                        "0123456789QWERTYUIOPASDFGHJKL_ZXCVBNM ",
                        "0123456789qwertyuiopasdfghjkl_zxcvbnm "):
                    continue
                if name=="wave_pages.inc" and s in ("demo","hello"):
                    continue  # module IDs
                labels.append(s)
    return [s for s in labels if s]


class Wave1(unittest.TestCase):
    def test_profiles(self):
        for profile in v051.UNITS:
            units=sorted({31,46,51,60,71,98,207,214,215,228}|({128} if profile==v051.DEV else set()))
            self.assertEqual(v050.UNITS[profile],units)
            self.assertEqual(sorted({31}|{(a>>16)&0xfff for a,_,_ in v050.hooks(profile).values()}),units)
        self.assertEqual(v050.SLOTS["tkhd"],0x760)
        self.assertNotIn(0x6c0,v050.SLOTS.values())
        self.assertEqual(len(v051.SITES),9)

    def test_sanitize_wave(self):
        with tempfile.TemporaryDirectory() as tmp:
            write_sc_map(tmp)
            exe=Path(tmp)/"wave"
            subprocess.run(["gcc-13","-std=c11","-Wall","-Wextra","-Werror","-g","-O1","-no-pie",
                            "-fsanitize=address,undefined,leak","-fno-sanitize-recover=all","-pthread",
                            "-I",tmp,"-DZ5_WAVE1","-DZ5_M3_SD","-I",ROOT/"port-z5ii",ROOT/"port-z5ii/z5_slim_menu_text.c",
                            ROOT/"tests/test_wave1.c","-o",exe],check=True)
            subprocess.run([exe],env=dict(os.environ,ASAN_OPTIONS="detect_leaks=1:halt_on_error=1",
                           LSAN_OPTIONS="exitcode=86"),check=True,timeout=30)

    def test_sc_coverage(self):
        font=f2_data()
        records=sc_font.parse_f2(font)
        self.assertEqual(len(records),937)
        # Independent cmap expansion pins the GID mapping, including the
        # secondary repertoire whose characters have no F2 records.
        def expand(start,end):
            return {c+i:g+i for c,g,n in struct.iter_unpack("<HHH",font[start:end]) for i in range(n)}
        primary=expand(0x58,0x145c)
        secondary=expand(0x145e,0xf348)
        self.assertEqual(records.keys(),primary.keys())
        self.assertEqual(len(secondary),27679)
        self.assertTrue(records.keys().isdisjoint(secondary))
        self.assertEqual([secondary[ord(c)] for c in "金QY"],[0x84f,0x33,0x3b])
        self.assertTrue(set(primary.values()).isdisjoint(secondary.values()))
        self.assertEqual(len(set(records.values())),936)  # space and NBSP share GID 2
        self.assertEqual(records[32],records[160])
        self.assertEqual(records[ord("黄")],0x42aa2ee4+0x14848)
        self.assertEqual(sum(0x4e00<=u<0xa000 for u in records),808)
        self.assertEqual(set(range(32,127))-records.keys(),
                         set(bytes.fromhex("24 26 27 3c 3d 40 51 59 5c 5e 5f 60 6a 71 7b 7c 7d 7e")))
        self.assertFalse(set(map(ord,"金QY厂刷撤旧")) & records.keys())
        self.assertTrue(set(map(ord,"卫国")) <= records.keys())
        for profile in v050.UNITS:
            wave=profile in v051.UNITS
            dev=profile in (v050.DEV,v051.DEV)
            labels=sc_labels(wave,dev)
            self.assertIn("Fenestra",labels)
            for s in ("默认飞机","已停用","切换中 按此更新","传统主体 754"):
                self.assertIn(s,labels)
            self.assertEqual("开发与测试" in labels,wave and dev)
            if wave:
                for s in ("PC 英文输入 开","PC 英文输入 关","0.618 比例","github.com/ye602a/Konestra-Z5II"):
                    self.assertIn(s,labels)
            used=set("".join(labels))
            self.assertGreater(len(used),100 if wave else 40)
            for label in labels:
                self.assertLess(len(label.encode()),48,label)
                for ch in label:
                    va=records.get(ord(ch),0x42aa2ee4)
                    self.assertGreater(va,0x42aa2ee4,(profile,label,ch))
                    self.assertLess(va,0x40000000+sc_font.F2_OFFSET+len(font),(profile,label,ch))
            print("F2",profile,len(labels),"labels",sum(map(len,labels)),"characters",
                  sum(c.isascii() for c in used),"ASCII",sum(not c.isascii() for c in used),
                  "non-ASCII, 0 missing, 0 placeholder")

    def test_f2_bad_tables(self):
        font=f2_data()
        with self.assertRaises(ValueError):
            sc_font.parse_f2(font[:-1])
        for offset,bad in ((0,0),(0x50,0),(0x5a,0),(0xf36e,0),(0xf376,65535),
                           (0xf37c,0),(0xf37e,208),(0xf434,0xffff),(0x10982,2)):
            corrupt=bytearray(font)
            struct.pack_into("<H",corrupt,offset,bad)
            with self.assertRaises(ValueError,msg=hex(offset)):
                sc_font.parse_f2(corrupt)

    def test_dev_home(self):
        with tempfile.TemporaryDirectory() as tmp:
            write_sc_map(tmp)
            exe=Path(tmp)/"dev"
            subprocess.run(["gcc-13","-std=c11","-O1","-no-pie","-Wall","-Wextra","-Werror",
                            "-fsanitize=address,undefined,leak","-fno-sanitize-recover=all","-pthread",
                            "-I",tmp,"-DZ5_WAVE1","-DZ5_DEV","-DZ5_M3_SD","-I",ROOT/"port-z5ii",
                            ROOT/"port-z5ii/z5_slim_menu_text.c",ROOT/"tests/test_wave1.c","-o",exe],check=True)
            subprocess.run([exe],check=True,timeout=30)

    def test_load_owner_gate(self):
        # Build the exact v5 projection of the frozen C routine. Model a
        # removed/replaced card on either read, including a failed read.
        src=v050.guard_load((ROOT/"port-z5ii/m2_full.c").read_text())
        projection=src[src.index("static bool owner_live(void);"):src.index("static int save(")]
        with tempfile.TemporaryDirectory() as tmp:
            temp=Path(tmp)
            (temp/"load.inc").write_text(projection)
            exe=temp/"owner"
            subprocess.run(["gcc-13","-std=c11","-O1","-no-pie","-Wall","-Wextra","-Werror",
                            "-fsanitize=address,undefined,leak","-fno-sanitize-recover=all",
                            "-I",temp,ROOT/"tests/test_wave_load.c","-o",exe],check=True)
            subprocess.run([exe],check=True,timeout=30)

    def test_readonly_matrix_inheritance(self):
        src=(ROOT/"port-z5ii/v050/preview.inc").read_text()
        # Use the actual state/descriptor checks on a synthetic job.
        # Replace only the EL1 translation and the engine RAM interface.
        body=(src[src.index("static bool ux_ddr"):src.index("static bool ux_read_page")]+
              src[src.index("static bool ux_readable"):src.index("static uintptr_t ux_lut_ram")]+
              src[src.index("static uintptr_t ux_lane"):src.index("static uintptr_t ux_prior_lane")]+
              src[src.index("#ifdef Z5_V052\nstatic unsigned ux_neutral"):])
        with tempfile.TemporaryDirectory() as tmp:
            temp=Path(tmp)
            (temp/"preview_host.inc").write_text(body)
            exe=temp/"preview"
            subprocess.run(["gcc-13","-std=c11","-O1","-no-pie","-Wall","-Wextra","-Werror",
                            "-fsanitize=address,undefined,leak","-fno-sanitize-recover=all",
                            "-DZ5_DEV","-I",temp,"-I",ROOT/"port-z5ii",
                            ROOT/"tests/test_wave_preview.c","-o",exe],check=True)
            subprocess.run([exe],check=True,timeout=30)
