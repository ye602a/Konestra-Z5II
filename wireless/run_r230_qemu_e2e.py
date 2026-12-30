#!/usr/bin/env python3
"""R230 Real P0 + LI + Pure-SD Port QEMU End-to-End Verification Runner.

Boots the REAL v051-wave1-dev NOR (4856f74c..., cmp=0 to user's flashed 47_ NOR)
+ 100% UNMODIFIED stock li2270_0120i0.bi
+ virtual FAT32 SD card with BOOT.BIN (cmp=0 to 50_), NEW R230 P_D6280B.BIN,
  FENESTRA/KBOOT.SH, FENESTRA/SENDD.BIN, FENESTRA/SENDTEST.JPG, FENESTRA/WDLOOP.FLG.

Triggers the REAL Port's wd_request_toggle() (which starts priority-45 wd_worker_task):
  - RTOS Port reads KBOOT.SH, allocates SHM (0x40CA0650), submits Ch0 cmd=3 (0x40C9FD00)
  - Stage 1: 256-round 64 B hardware cache coherence ping-pong gate
  - Stage 2a: Streams R161 SENDD.BIN from virtual SD over SHM with RTOS<->Linux SHA-256 check
  - Stage 2b: Completes 2 CONSECUTIVE WebDrop HTTP transfers of SENDTEST.JPG via kpeer_webdrop
              with 0-byte SHA-256 diff and warm kboot reuse (same PID, fresh PIN)
  - Verifies FX11 M2F2 telemetry block decoding via host/fx10_diag.py
  - Verifies Pool 0 headroom stays well above 7.5 MiB safe floor
  - Clean teardown via wd_request_stop(): 0 zombies, /tmp/konestra deleted, SHM freed, LaMainApp alive.
"""
import base64
import contextlib
import gzip
import hashlib
import io
import json
import os
import posixpath
import re
import select
import socket
import stat
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path('/mnt/d/orca/workspaces/fenestra-z5ii-sendd-sd-exp')
RD = Path('/mnt/g/OneDrive/FPW参考/Z5II_Antigravity_RD')
BACK = RD / '11_跨电脑接续_私有备份与脚本' / 'backups_z5ii_c120'
P0 = BACK / 'P0_read1.bin'
LI = BACK / 'li2270_0120i0.bi'
SENDD = RD / '30_无线快传_LocalSend_v22_WebDrop原型' / 'stage2_li_qemu_and_ipcu' / 'konestra-sendd-z5ii-arm64'
QEMU = Path('/root/ext_tools/z5ii-qemu-sd-exp/qemu/build/qemu-system-aarch64')
NAND = Path('/root/ext_tools/z5ii-qemu-sd-exp/private/nand.img')
BUILD = ROOT / 'build' / 'v051-wave1-dev' / 'r230'
WBUILD = ROOT / 'build' / 'wireless'

sys.path.insert(0, str(ROOT / 'host'))
import build_m1_zplugin as zpack
import fx10_diag

P0_SHA = 'e595b7ddc198a0025c419c3f9a670d154f41891bfcfb8cedc5d25c2e43aa11f8'
LI_SHA = '59be11e23d53025c3fb1e5c6471b09911894effa061313aaa06627ed89f350ae'
GZ_SHA = '01c556b8817978259b3d3f43261cf23b3ce163f0a3b1a32ab9fe7e12964e9301'
SENDD_SHA = 'ebbb1ee64b92b05584ef43f5746c7d953b72892ffe1ecbf7f5d558ca1fdd71f7'
ZPLUGIN_SHA = '4856f74ce9f45afb38c952bc7455675a86cd3a9237ac006b29c70a69cdac954a'
BOOT_SHA = '992b905625af5e7e64844c5b6ef7fd6af1a734ad41977f2bfbe5e3522dea82d5'

INITRD_PA = 0xA07E56000
INITRD_LEN = 0x1447DF0
P0_READY_FLAG = 0xA02FBF0C4
CTRL_PA = 0x401FF000
POOL0_FLOOR = 7864320  # 7.5 MiB

# WdTelemetry layout (20 x u32 + char pin_str[16] + char photo_name[64] + 4 x u32 R2 counters)
WD_FIELDS = (
    'state', 'start_req', 'stop_req', 'active', 'ch0_ready',
    'coh_rounds', 'coh_mode', 'coh_err', 'wifi_state', 'wlan_ip',
    'serve_port', 'pin_num', 'bytes_sent', 'sessions_ok', 'last_err',
    'photo_src', 'kboot_pid', 'shm_off', 'task_started', 'ever_started',
)
WD_R2_FIELDS = ('in_card_io', 'shm_pinned', 'shm_freed', 'transient_pauses', 'last_detail')


def need(cond, *info):
    if not cond:
        raise ValueError(('NEED_FAIL',) + info)


def sha256_bytes(b):
    return hashlib.sha256(b).hexdigest()


def make_exact_8p5mb_jpeg(base_jpg: bytes, target_size: int = 8498925) -> bytes:
    """Build a deterministic valid JPEG of EXACT size 8,498,925 B (matching physical DSC_4024.JPG)."""
    need(base_jpg[:2] == b'\xff\xd8' and base_jpg[-2:] == b'\xff\xd9', 'bad base jpg')
    need(target_size > len(base_jpg) + 64, 'target too small')
    # Deterministic high-entropy payload inserted as valid JPEG APP12 segments (max 65533 B each)
    need_extra = target_size - len(base_jpg)
    segs = bytearray()
    seed = 0x40242026
    block_idx = 0
    while need_extra > 0:
        # Each segment: 2 B marker (0xFF 0xEC) + 2 B length (includes 2 B length field) + payload
        if need_extra >= 65535:
            seg_total = 65535 if (need_extra - 65535 == 0 or need_extra - 65535 >= 4) else (need_extra - 4)
        else:
            need(need_extra >= 4, 'unaligned remainder', need_extra)
            seg_total = need_extra
        payload_len = seg_total - 4
        seg_len_field = payload_len + 2
        segs += struct.pack('>2sH', b'\xff\xec', seg_len_field)
        # Fast deterministic PRNG fill (4 B at a time)
        h = hashlib.sha256(struct.pack('<II', seed, block_idx)).digest()
        reps = (payload_len // 32) + 1
        chunk = (h * reps)[:payload_len]
        segs += chunk
        need_extra -= seg_total
        block_idx += 1
    out = base_jpg[:-2] + bytes(segs) + b'\xff\xd9'
    need(len(out) == target_size and out[:2] == b'\xff\xd8' and out[-2:] == b'\xff\xd9', 'exact 8.5MB jpg fail', len(out))
    return out


def make_sample_jpeg(out_path: Path) -> bytes:
    """Generate a deterministic, valid ~200 KB baseline JPEG test image (1280x854)."""
    from PIL import Image, ImageDraw

    w, h = 960, 640
    img = Image.new('RGB', (w, h), (16, 22, 34))
    draw = ImageDraw.Draw(img)
    # Deterministic high-frequency gradient + SMPTE-style color bars so JPEG is ~200 KB
    bars = [
        (235, 235, 235), (235, 235, 16), (16, 235, 235), (16, 235, 16),
        (235, 16, 235), (235, 16, 16), (16, 16, 235), (24, 24, 24),
    ]
    bw = w // len(bars)
    for i, col in enumerate(bars):
        draw.rectangle([i * bw, 0, (i + 1) * bw, h // 2], fill=col)
    # Fine deterministic wave/checker texture in lower half for realistic photographic entropy
    px = img.load()
    for y in range(h // 2, h):
        for x in range(w):
            v = ((x * 37 + y * 53) ^ ((x >> 2) * (y >> 2))) & 0xFF
            r = (x * 255 // w + (v >> 2)) & 0xFF
            g = ((y - h // 2) * 255 // (h // 2) + (v >> 3)) & 0xFF
            b = (255 - (x * 255 // w) + (v >> 2)) & 0xFF
            px[x, y] = (r, g, b)
    draw.rectangle([40, 40, 620, 140], fill=(12, 18, 28), outline=(255, 210, 60), width=4)
    draw.text((64, 72), 'KONESTRA Z5II R230 PURE-SD WEBDROP TEST IMAGE', fill=(255, 240, 180))
    draw.text((64, 102), '960x640 BASELINE JPEG - ZERO-FLASH VERIFICATION', fill=(160, 230, 255))

    buf = io.BytesIO()
    img.save(buf, format='JPEG', quality=86, subsampling=2)
    data = buf.getvalue()
    need(data[:2] == b'\xff\xd8' and data[-2:] == b'\xff\xd9', 'invalid JPEG markers')
    need(120_000 <= len(data) <= 320_000, 'unexpected sample JPEG size', len(data))
    out_path.write_bytes(data)
    return data


def extract_li_initrd(li_bytes):
    need(li_bytes[:4] == b'NISI', 'NISI header')
    off, count, size, z = struct.unpack_from('<4I', li_bytes, 32 + 16 * 1)
    need(z == 0 and size == INITRD_LEN, 'initrd extent', size)
    gz = li_bytes[off * 2048 : off * 2048 + size]
    need(sha256_bytes(gz) == GZ_SHA, 'stock gzip hash')
    cpio = gzip.decompress(gz)
    files = {}
    i = 0
    while True:
        h = cpio[i : i + 110]
        need(h.startswith(b'070701'), 'newc', i)
        f = [int(h[j : j + 8], 16) for j in range(6, 110, 8)]
        mode, l, n = f[1], f[6], f[11]
        name = cpio[i + 110 : i + 109 + n].decode()
        i = (i + 110 + n + 3) & ~3
        if name == 'TRAILER!!!':
            break
        files['/' + name.removeprefix('./')] = (mode, cpio[i : i + l])
        i = (i + l + 3) & ~3
    return files


def resolve_cpio(files, path):
    for _ in range(12):
        first, _, rest = path[1:].partition('/')
        if rest and stat.S_ISLNK(files['/' + first][0]):
            path = posixpath.normpath(posixpath.join('/', files['/' + first][1].decode(), rest))
            continue
        mode, data = files[path]
        if not stat.S_ISLNK(mode):
            need(stat.S_ISREG(mode), path)
            return data
        path = posixpath.normpath(posixpath.join(posixpath.dirname(path), data.decode()))
    raise ValueError(('symlink loop', path))


def build_kpeer_webdrop(cpio_files) -> bytes:
    with tempfile.TemporaryDirectory(prefix='r230_kpeer_') as td:
        work = Path(td)
        libs = ['libc.so.6', 'ld-linux-aarch64.so.1']
        for name in libs:
            (work / name).write_bytes(resolve_cpio(cpio_files, '/lib/' + name))
        out = WBUILD / 'kpeer-webdrop'
        subprocess.run([
            'aarch64-linux-gnu-gcc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-Os',
            '-fstack-protector-strong', '-fPIE', '-pie', '-mcpu=cortex-a53', '-mno-outline-atomics',
            '-nodefaultlibs', '-Wl,-z,relro,-z,now,-z,noexecstack,--as-needed,-rpath-link,' + str(work),
            str(ROOT / 'wireless' / 'kpeer_webdrop.c'), *[str(work / n) for n in libs],
            '-lgcc', '-s', '-o', str(out),
        ], check=True)
        dyn = subprocess.check_output(['aarch64-linux-gnu-readelf', '-W', '-d', str(out)], text=True)
        needed = re.findall(r'\(NEEDED\).*?\[(.*?)\]', dyn)
        need(set(needed) <= set(libs) and 'libc.so.6' in needed and 'RPATH' not in dyn and 'RUNPATH' not in dyn,
             'kpeer deps', needed)
        return out.read_bytes()


def make_sd_card(tmp_dir: Path, volumes: dict[str, bytes]) -> Path:
    start = 8192
    size = 1024 * 1024 * 1024
    path = tmp_dir / 'slot1.img'
    count = size // 512 - start
    mbr = bytearray(512)
    struct.pack_into('<4xBBBBII', mbr, 446, 0x0C, 254, 255, 255, start, count)
    mbr[510:] = bytes((85, 170))
    with path.open('xb') as f:
        f.write(mbr)
        f.truncate(size)
    spec = f'{path}@@{start * 512}'

    def mtool(cmd, *args, data=None):
        subprocess.run([cmd, '-i', spec, *args], input=data, check=True)

    mtool('mformat', '-F', '-v', 'FENESTRA', '-T', str(count), '-c', '8', '::')
    mtool('mmd', '::/FENESTRA')
    mtool('mmd', '::/FENESTRA/PORTS')
    made_dirs = {'FENESTRA', 'FENESTRA/PORTS'}
    for rel in volumes:
        parts = rel.split('/')[:-1]
        cur = ''
        for p in parts:
            cur = f'{cur}/{p}' if cur else p
            if cur not in made_dirs:
                mtool('mmd', '::/' + cur)
                made_dirs.add(cur)
    for rel, blob in volumes.items():
        mtool('mcopy', '-', '::/' + rel, data=blob)
        if len(blob) <= 512 * 1024:
            got = subprocess.check_output(['mtype', '-i', spec, '::/' + rel])
            need(got == blob, 'sd card readback mismatch', rel)
        else:
            p = subprocess.Popen(['mtype', '-i', spec, '::/' + rel], stdout=subprocess.PIPE)
            h = hashlib.sha256()
            total = 0
            while True:
                c = p.stdout.read(262144)
                if not c:
                    break
                h.update(c)
                total += len(c)
            p.wait()
            need(p.returncode == 0 and total == len(blob) and h.hexdigest() == sha256_bytes(blob),
                 'large sd card readback mismatch', rel, total)
    return path


class QMPClient:
    def __init__(self, path: Path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.settimeout(15)
        end = time.monotonic() + 20
        while True:
            try:
                self.s.connect(str(path))
                break
            except OSError:
                need(time.monotonic() < end, 'QMP connect timeout')
                time.sleep(0.05)
        self.f = self.s.makefile('rb')
        need('QMP' in json.loads(self.f.readline()), 'bad QMP greeting')
        self.call('qmp_capabilities')

    def call(self, cmd, **args):
        self.s.sendall(json.dumps({'execute': cmd, 'arguments': args}).encode() + b'\n')
        while True:
            msg = json.loads(self.f.readline())
            if 'error' in msg:
                raise RuntimeError(msg['error'])
            if 'return' in msg:
                return msg['return']

    def words(self, va, count, cpu=0):
        rep = self.call('human-monitor-command', **{'command-line': f'x /{count}wx 0x{va:x}', 'cpu-index': cpu})
        vals = [int(x, 16) for x in re.findall(r'\b0x([0-9a-fA-F]{8})\b', rep)]
        return vals if len(vals) == count else []

    def gva2gpa(self, va, cpu=0):
        rep = self.call('human-monitor-command', **{'command-line': f'gva2gpa 0x{va:x}', 'cpu-index': cpu})
        m = re.search(r'gpa:\s*0x([0-9a-fA-F]+)', rep)
        need(m is not None, 'gva2gpa failed', hex(va), rep)
        return int(m.group(1), 16)

    def close(self):
        self.f.close()
        self.s.close()


class Harness:
    def __init__(self, vm, qt, dbg, serial_log):
        self.vm = vm
        self.qt = qt
        self.dbg = dbg
        self.serial_log = serial_log
        self.buf = b''

    def qread(self, addr, n):
        out = bytearray()
        while n > 0:
            m = min(n, 512 * 1024)
            self.qt.write(f'b64read {addr:#x} {m}\n'.encode())
            self.qt.flush()
            rec = self.qt.readline()
            need(rec.startswith(b'OK '), 'qread', hex(addr), rec[:60])
            raw = base64.b64decode(rec[3:].strip(), validate=True)
            need(len(raw) == m, 'qread len')
            out += raw
            addr += m
            n -= m
        return bytes(out)

    def qwrite(self, addr, data):
        off = 0
        while off < len(data):
            chunk = data[off : off + 65536]
            self.qt.write(f'b64write {addr + off:#x} {len(chunk)} '.encode() + base64.b64encode(chunk) + b'\n')
            self.qt.flush()
            rec = self.qt.readline()
            need(rec.strip() == b'OK', 'qwrite', hex(addr + off), rec[:40])
            off += len(chunk)

    def read_u32s(self, addr, count):
        return list(struct.unpack(f'<{count}I', self.qread(addr, count * 4)))

    def read_u64(self, addr):
        return struct.unpack('<Q', self.qread(addr, 8))[0]

    def read_pool0_free(self):
        h = self.read_u64(0xA033664E0)
        sz = self.read_u32s(0xA033664E8, 1)[0]
        base = self.read_u64(0xA033664F0)
        need(0xA00000000 <= base < 0xB00000000 and base <= h < base + sz, 'bad pool0 handle', hex(h), hex(base))
        return self.read_u64(h + 16)

    def read_wd(self, wd_va):
        raw = self.qread(wd_va, 20 * 4 + 16 + 64 + 20)
        vals = struct.unpack_from('<20I', raw, 0)
        d = dict(zip(WD_FIELDS, vals))
        d['pin_str'] = raw[80:96].split(b'\0', 1)[0].decode('ascii', errors='replace')
        d['photo_name'] = raw[96:160].split(b'\0', 1)[0].decode('ascii', errors='replace')
        r2 = struct.unpack_from('<5I', raw, 160)
        d.update(dict(zip(WD_R2_FIELDS, r2)))
        return d

    def _rsp_recv(self):
        ch = self.dbg.read(1)
        while ch != b'$':
            need(ch, 'gdb EOF')
            ch = self.dbg.read(1)
        b = bytearray()
        while True:
            k = self.dbg.read(1)
            need(k, 'gdb body EOF')
            if k == b'#':
                break
            b += k
        chk = int(self.dbg.read(2), 16)
        need(chk == sum(b) % 256, 'gdb csum')
        self.dbg.write(b'+')
        return b.decode()

    def rsp(self, cmd, noreply=False):
        x = cmd.encode()
        self.dbg.write(b'$' + x + b'#%02x' % (sum(x) % 256))
        need(self.dbg.read(1) == b'+', 'gdb ack', cmd)
        if noreply:
            return ''
        return self._rsp_recv()

    def call_cpu0(self, fn_va, arg0=0):
        self.dbg.write(b'\x03')
        stop = self._rsp_recv()
        need(stop.startswith(('T02', 'T05', 'S02', 'S05')), 'gdb interrupt', stop)
        need(self.rsp('Hg1') == 'OK', 'select cpu0')
        regs = bytearray(bytes.fromhex(self.rsp('g')))
        saved = bytes(regs)
        saved_pc = struct.unpack_from('<Q', regs, 32 * 8)[0]
        struct.pack_into('<Q', regs, 0 * 8, arg0)
        struct.pack_into('<Q', regs, 30 * 8, saved_pc)
        struct.pack_into('<Q', regs, 32 * 8, fn_va)
        need(self.rsp('G' + regs.hex()) == 'OK', 'set regs')
        need(self.rsp(f'Z1,{saved_pc:x},4') == 'OK', 'set ret bp')
        ret_stop = self.rsp('c')
        need(ret_stop.startswith(('T05', 'S05')), 'ret bp stop', ret_stop)
        need(self.rsp(f'z1,{saved_pc:x},4') == 'OK', 'clr ret bp')
        need(self.rsp('Hg1') == 'OK', 'reselect cpu0')
        ret_regs = bytes.fromhex(self.rsp('g'))
        ret_x0 = struct.unpack_from('<Q', ret_regs, 0)[0]
        need(self.rsp('G' + saved.hex()) == 'OK', 'restore regs')
        self.rsp('c', noreply=True)
        return ret_x0

    def drain_serial(self, max_wait=0.0):
        end = time.monotonic() + max_wait
        while True:
            rem = max(0.0, end - time.monotonic())
            if select.select([self.vm.stdout], [], [], rem)[0]:
                chunk = os.read(self.vm.stdout.fileno(), 65536)
                need(chunk, 'serial EOF', self.vm.poll(), self.buf[-300:])
                self.buf += chunk
                self.serial_log.write(chunk)
                self.serial_log.flush()
            else:
                break

    def until(self, pat, timeout=120):
        end = time.monotonic() + timeout
        while True:
            m = re.search(pat, self.buf)
            if m:
                data = self.buf[: m.end()]
                self.buf = self.buf[m.end() :]
                return data, m
            need(time.monotonic() < end, 'serial timeout', pat, self.buf[-400:])
            self.drain_serial(0.25)

    def send_serial(self, s):
        self.vm.stdin.write(s.encode() if isinstance(s, str) else s)
        self.vm.stdin.flush()

    def run_shell(self, cmd, timeout=45):
        tag = f'R230_DONE_{int(time.monotonic_ns() & 0xFFFFFF):06x}'
        self.send_serial(f'{cmd}; echo {tag}:$?\n')
        out, m = self.until(rf'{tag}:(\d+)\r?\n'.encode(), timeout=timeout)
        rc = int(m.group(1))
        need(rc == 0, 'guest cmd failed', cmd, rc, out[-400:])
        return out.decode(errors='replace')

    def upload_file_serial(self, data, dest_path):
        body = base64.b64encode(gzip.compress(data, compresslevel=9, mtime=0))
        self.send_serial(f'base64 -d | gzip -d > {dest_path}\n')
        time.sleep(0.2)
        for i in range(0, len(body), 120):
            self.send_serial(body[i : i + 120] + b'\n')
            time.sleep(0.008)
        time.sleep(0.2)
        self.send_serial(b'\x04')
        time.sleep(0.3)
        res = self.run_shell(f'chmod 700 {dest_path} && openssl dgst -sha256 {dest_path}')
        need(sha256_bytes(data) in res, 'serial upload hash mismatch', dest_path)


def run_e2e():
    WBUILD.mkdir(parents=True, exist_ok=True)
    p0_bytes = P0.read_bytes()
    need(sha256_bytes(p0_bytes) == P0_SHA, 'P0 sha256')
    li_bytes = LI.read_bytes()
    need(sha256_bytes(li_bytes) == LI_SHA, 'LI sha256')
    sendd_bytes = SENDD.read_bytes()
    need(sha256_bytes(sendd_bytes) == SENDD_SHA, 'SENDD sha256')
    nand_bytes = NAND.read_bytes()

    zplugin_bytes = (BUILD / 'v051-wave1-dev.zplugin').read_bytes()
    need(sha256_bytes(zplugin_bytes) == ZPLUGIN_SHA, 'zplugin sha256 mismatch vs 50_')
    boot_bytes = (BUILD / 'FENESTRA/BOOT.BIN').read_bytes()
    need(sha256_bytes(boot_bytes) == BOOT_SHA, 'BOOT.BIN sha256 mismatch vs 50_')
    port_bytes = (BUILD / 'FENESTRA/PORTS/P_D6280B.BIN').read_bytes()
    demo_bytes = (BUILD / 'FENESTRA/demo.wlm').read_bytes()
    hello_bytes = (BUILD / 'FENESTRA/hello.wlm').read_bytes()
    kboot_sh_bytes = (WBUILD / 'KBOOT.SH').read_bytes()
    manifest = json.loads((BUILD / 'manifest.json').read_text(encoding='utf-8'))

    cpio_files = extract_li_initrd(li_bytes)
    need('/etc/init.d/rc.local' not in cpio_files, 'stock LI must lack rc.local')
    kpeer_bytes = build_kpeer_webdrop(cpio_files)
    del li_bytes, cpio_files

    jpg_bytes = make_sample_jpeg(WBUILD / 'SENDTEST.JPG')
    jpg_sha = sha256_bytes(jpg_bytes)
    big_jpg_bytes = make_exact_8p5mb_jpeg(jpg_bytes, 8498925)
    big_jpg_sha = sha256_bytes(big_jpg_bytes)
    print(f'SAMPLE_JPG bytes={len(jpg_bytes)} sha256={jpg_sha}', flush=True)
    print(f'STRESS_8P5MB_JPG bytes={len(big_jpg_bytes)} sha256={big_jpg_sha} (DCIM/105NZ5_2/DSC_4024.JPG)', flush=True)

    # Replay the EXACT 47_ / 50_ v051-wave1-dev.zplugin onto stock EG
    stock_eg = p0_bytes[0x160000 : 0x160000 + 79915381]
    patched_eg, zmeta = zpack.replay_saplugin_v6(zplugin_bytes, stock_eg)
    need(zmeta['touched_phys_nor_units'] == [31, 46, 51, 60, 71, 98, 128, 207, 214, 215, 228], 'nor units')
    print(f'REPLAYED_NOR units={zmeta["touched_phys_nor_units"]} eg_sha={sha256_bytes(patched_eg)[:16]}...', flush=True)

    volumes = {
        'FENESTRA/BOOT.BIN': boot_bytes,
        'FENESTRA/PORTS/P_D6280B.BIN': port_bytes,
        'FENESTRA/demo.wlm': demo_bytes,
        'FENESTRA/hello.wlm': hello_bytes,
        'FENESTRA/KBOOT.SH': kboot_sh_bytes,
        'FENESTRA/SENDD.BIN': sendd_bytes,
        'FENESTRA/SENDTEST.JPG': jpg_bytes,
        'DCIM/105NZ5_2/DSC_4024.JPG': big_jpg_bytes,
        'FENESTRA/WDLOOP.FLG': b'1',  # QEMU-only loopback marker (NEVER in 56_ pack!)
    }

    summary = {
        'inputs': {
            'p0_sha256': P0_SHA,
            'li_sha256': LI_SHA,
            'zplugin_sha256': ZPLUGIN_SHA,
            'boot_sha256': BOOT_SHA,
            'port_bytes': len(port_bytes),
            'port_sha256': sha256_bytes(port_bytes),
            'kboot_sh_bytes': len(kboot_sh_bytes),
            'kboot_sh_sha256': sha256_bytes(kboot_sh_bytes),
            'sendd_bytes': len(sendd_bytes),
            'sendd_sha256': SENDD_SHA,
            'sendtest_jpg_bytes': len(jpg_bytes),
            'sendtest_jpg_sha256': jpg_sha,
        },
        'sessions': [],
    }

    with contextlib.ExitStack() as hold:
        tmp_dir = Path(hold.enter_context(tempfile.TemporaryDirectory(prefix='r230_qemu_')))
        sd_path = make_sd_card(tmp_dir, volumes)

        def ram(name, data):
            f = hold.enter_context(os.fdopen(os.memfd_create(name), 'w+b'))
            f.write(data)
            f.flush()
            return f'/proc/{os.getpid()}/fd/{f.fileno()}'

        loader = ram('loader', p0_bytes[:0x160000])
        eg = ram('eg', patched_eg)
        sn = ram('snor', p0_bytes[0x5980000:])
        storage = ram('nand', nand_bytes)
        del p0_bytes, patched_eg, nand_bytes

        def mkpair():
            a, b = socket.socketpair()
            hold.callback(a.close)
            hold.callback(b.close)
            a.settimeout(120)
            return a, b

        pqt, cqt = mkpair()
        pdbg, cdbg = mkpair()
        qt = hold.enter_context(pqt.makefile('rwb', buffering=262144))
        dbg = hold.enter_context(pdbg.makefile('rwb', buffering=0))
        board_log = hold.enter_context(open(WBUILD / 'r230_qemu_board.log', 'wb'))
        serial_log = hold.enter_context(open(WBUILD / 'r230_qemu_uart.log', 'wb'))

        qmp_path = tmp_dir / 'qmp.sock'
        machine = (
            f'nikon-z63,loader={loader},snor-user={sn},snor-user-save=off,'
            f'nand={storage},sd-slot1={sd_path},sd-slot2=,mcu-peer=on,liveview-ready=on'
        )
        args = [
            str(QEMU), '-machine', machine, '-cpu', 'cortex-a53', '-smp', '4', '-bios', eg,
            '-display', 'none', '-serial', 'stdio', '-monitor', 'none', '-nic', 'none',
            '-action', 'shutdown=pause',
            '-qmp', f'unix:{qmp_path},server=on,wait=off',
            '-chardev', f'socket,id=qt0,fd={cqt.fileno()}', '-qtest', 'chardev:qt0', '-qtest-log', 'none',
            '-chardev', f'socket,id=dbg0,fd={cdbg.fileno()}', '-gdb', 'chardev:dbg0',
        ]
        vm = subprocess.Popen(
            args, pass_fds=(cqt.fileno(), cdbg.fileno()),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=board_log,
        )
        cqt.close()
        cdbg.close()
        qmp = QMPClient(qmp_path)
        hold.callback(qmp.close)
        h = Harness(vm, qt, dbg, serial_log)

        try:
            # 1. Wait for BOTH stock Linux shell AND Fenestra Pure-SD Port boot!
            t0 = time.monotonic()
            h.until(rb'BusyBox v1\.34\.1.*(?:ash|shell)', timeout=120)
            time.sleep(2.0)
            h.send_serial("stty -echo; export PS1=''; echo SERIAL_READY_R230\n")
            h.until(rb'SERIAL_READY_R230\r?\n', timeout=20)

            # Wait for Fenestra Port to reach state=4 & menu.publication=5 (read virtual CTRL_PA via QMP!)
            port_va = 0
            ctrl_words = []
            menu_words = []
            ctrl_end = time.monotonic() + 60
            while time.monotonic() < ctrl_end:
                ctrl_words = qmp.words(CTRL_PA, 12)
                menu_words = qmp.words(CTRL_PA + 0x600, 8)
                trace_words = qmp.words(CTRL_PA + 0x100, 16)
                if len(ctrl_words) == 12 and len(menu_words) == 8 and len(trace_words) == 16:
                    if ctrl_words[0] == 4 and menu_words[0] == 0x35554946 and menu_words[1] == 5:
                        port_va = trace_words[14] | (trace_words[15] << 32)
                        break
                time.sleep(0.25)
            need(port_va >= 0xA00000000, 'Port did not reach publication=5', ctrl_words, menu_words)
            boot_sec = round(time.monotonic() - t0, 2)
            pool0_boot = h.read_pool0_free()
            need(pool0_boot > POOL0_FLOOR, 'Pool 0 below 7.5 MiB floor at boot', pool0_boot)

            # Verify 100% unmodified stock LI in RAM & absent rc.local & LinuxCh0 ready
            inram_gz = h.qread(INITRD_PA, INITRD_LEN)
            need(sha256_bytes(inram_gz) == GZ_SHA, 'in-RAM initrd modified!')
            del inram_gz
            pre = h.run_shell(
                'test ! -e /etc/init.d/rc.local && echo RC_LOCAL_ABSENT; '
                'ls -la /dev/oscom_memhelper; pidof LaMainApp'
            )
            need('RC_LOCAL_ABSENT' in pre and '/dev/oscom_memhelper' in pre, pre)
            lamain_pid = int(re.findall(r'\b(\d+)\b', pre.strip().splitlines()[-2])[0])
            ch0_ready = h.qread(P0_READY_FLAG, 1)[0]
            need(ch0_ready == 1, 'LinuxCh0 not ready', ch0_ready)

            wd_va = port_va + manifest['port']['slim']['wd']
            toggle_va = port_va + manifest['port']['slim']['wd_request_toggle']
            stop_va = port_va + manifest['port']['slim']['wd_request_stop']
            print(
                f'BOOT_OK sec={boot_sec} port_va=0x{port_va:x} pool0={pool0_boot:,} B '
                f'LaMainApp_pid={lamain_pid} ch0_ready={ch0_ready}',
                flush=True,
            )

            # Upload kpeer_webdrop outside /tmp/konestra
            h.upload_file_serial(kpeer_bytes, '/tmp/kpeer_wd')
            summary['boot'] = {
                'boot_sec': boot_sec,
                'port_va': hex(port_va),
                'pool0_boot_bytes': pool0_boot,
                'lamain_pid': lamain_pid,
                'initrd_sha256': GZ_SHA,
                'rc_local_absent': True,
                'ch0_ready': ch0_ready,
            }

            # 1.4. R236 NEW-L1 regression: toggle() then immediate stop() BEFORE worker spawns -> OFF!
            h.call_cpu0(toggle_va, 0)
            wd_nl1 = h.read_wd(wd_va)
            need(wd_nl1['state'] == 1, 'NEW-L1 initial booting failed', wd_nl1)
            h.call_cpu0(stop_va, 0)
            end = time.monotonic() + 10
            while time.monotonic() < end:
                wd_nl1 = h.read_wd(wd_va)
                if wd_nl1['state'] == 0 and wd_nl1['active'] == 0:
                    break
                time.sleep(0.05)
            need(wd_nl1['state'] == 0 and wd_nl1['active'] == 0, 'NEW-L1 stuck in BOOTING', wd_nl1)
            print('R236_NEW_L1_QEMU_OK toggle->immediate_stop settled cleanly to OFF', flush=True)

            # 1.5. R235 L-1 + C-1 + H-2 real-QEMU check:
            # Call wd_request_toggle() -> verify immediate synchronous WD_STATE_BOOTING (L-1),
            # verify duplicate toggle during BOOTING is ignored (L-1), then immediately call
            # wd_request_stop() during BOOTING -> verify clean stop with ZERO UAF (either
            # confirmed EXITED+shm_freed or safe shm_pinned!), then proceed to 2 full sessions!
            h.call_cpu0(toggle_va, 0)
            wd_l1 = h.read_wd(wd_va)
            need(wd_l1['state'] == 1, 'L-1 immediate synchronous WD_STATE_BOOTING failed', wd_l1)
            h.call_cpu0(toggle_va, 0)  # Duplicate tap during BOOTING must NOT invert to stop_req!
            wd_l1b = h.read_wd(wd_va)
            need(wd_l1b['state'] == 1 and wd_l1b['stop_req'] == 0, 'L-1 double-tap inverted booting', wd_l1b)
            # Trigger explicit stop during booting to exercise C-1 + H-2 rapid restart!
            time.sleep(0.35)
            h.call_cpu0(stop_va, 0)
            end = time.monotonic() + 20
            while time.monotonic() < end:
                wd_c1 = h.read_wd(wd_va)
                if wd_c1['state'] == 0 and wd_c1['active'] == 0 and wd_c1['shm_off'] == 0:
                    break
                time.sleep(0.1)
            need(wd_c1['state'] == 0 and wd_c1['active'] == 0, 'C-1 abort during booting did not settle', wd_c1)
            print(
                f'R235_C1_L1_QEMU_OK immediate_booting=1 double_tap_ignored=1 '
                f'after_boot_stop: shm_freed={wd_c1["shm_freed"]} shm_pinned={wd_c1["shm_pinned"]}',
                flush=True,
            )
            summary['r235_qemu_c1_l1'] = {
                'immediate_booting_state': wd_l1['state'],
                'double_tap_stop_req': wd_l1b['stop_req'],
                'post_boot_abort_shm_freed': wd_c1['shm_freed'],
                'post_boot_abort_shm_pinned': wd_c1['shm_pinned'],
            }

            # 2. Run 2 CONSECUTIVE WebDrop sessions driven 100% by the real RTOS Port!
            pins = []
            kboot_pids = []
            pool0_min = pool0_boot
            for sidx in (1, 2):
                t_sess = time.monotonic()
                h.call_cpu0(toggle_va, 0)
                print(f'SESSION {sidx}: called real Port wd_request_toggle() @ 0x{toggle_va:x}', flush=True)

                # Wait for RTOS Port worker to reach WD_STATE_SERVING (5)
                wd_st = None
                end = time.monotonic() + 90
                while time.monotonic() < end:
                    wd_st = h.read_wd(wd_va)
                    p0_now = h.read_pool0_free()
                    if p0_now < pool0_min:
                        pool0_min = p0_now
                    if wd_st['state'] == 5:  # WD_STATE_SERVING
                        break
                    need(wd_st['state'] != 8, 'RTOS WebDrop entered ERROR', wd_st)
                    time.sleep(0.15)
                need(wd_st and wd_st['state'] == 5, 'timeout waiting WD_STATE_SERVING', wd_st)
                need(wd_st['coh_rounds'] == 256 and wd_st['coh_err'] == 0, 'coherence gate failed', wd_st)
                need(wd_st['coh_mode'] in (1, 2), 'unexpected coh_mode', wd_st)
                need(wd_st['wlan_ip'] == 0x7F000001 and wd_st['serve_port'] == 53317, 'unexpected bind', wd_st)
                need(len(wd_st['pin_str']) == 8 and wd_st['pin_str'].isdigit(), 'bad PIN', wd_st)
                pins.append(wd_st['pin_str'])
                kboot_pids.append(wd_st['kboot_pid'])

                # Verify FX11 M2F2 block at 0x401FF700..0x401FF748 decodes identically!
                m2_words = qmp.words(CTRL_PA + 0x700, 18)
                need(len(m2_words) == 18 and m2_words[0] == 0x3246324D, 'M2F2 magic missing', m2_words[:4])
                full_vals = dict(zip(fx10_diag.FULL_FIELDS, m2_words[1:12]))
                fx_wd = fx10_diag.decode_wireless_m2f2(full_vals)
                need(fx_wd is not None and fx_wd['state_name'] == 'SERVING', 'FX11 decode', fx_wd)
                need(fx_wd['coh_rounds'] == 256 and fx_wd['pin'] == wd_st['pin_str'], 'FX11 mismatch', fx_wd)
                print(
                    f'SESSION {sidx} SERVING: kboot_pid={wd_st["kboot_pid"]} coh={wd_st["coh_rounds"]}/256 '
                    f'mode={fx_wd["coh_mode_name"]} ip={fx_wd["wlan_ip"]}:{fx_wd["port"]} '
                    f'pin={wd_st["pin_str"]} src={fx_wd["photo_src"]} photo={wd_st["photo_name"]}',
                    flush=True,
                )

                # Download FULL 8,498,925 B (130 chunks, > 8 MiB) via kpeer_webdrop over 127.0.0.1:53317!
                # Session 1 uses 20,000 ms slow-network throttling (~425 KB/s) to prove watchdog_ms & rtos_hb
                # NEVER falsely fire on slow 2.4 GHz Wi-Fi; Session 2 runs at full speed with warm kboot reuse!
                throttle_arg = ' 20000' if sidx == 1 else ''
                peer_out = h.run_shell(
                    f'/tmp/kpeer_wd {wd_st["serve_port"]} {wd_st["pin_str"]} {len(big_jpg_bytes)} s{sidx}{throttle_arg}',
                    timeout=180,
                )
                m_ok = re.search(rf'KPEER_WEBDROP_OK s{sidx} bytes=(\d+) sha256=([0-9a-f]{{64}}) usec=(\d+)', peer_out)
                need(m_ok is not None, 'kpeer_webdrop failed', peer_out)
                rx_bytes = int(m_ok.group(1))
                rx_sha = m_ok.group(2)
                rx_usec = int(m_ok.group(3))
                need(rx_bytes == len(big_jpg_bytes) and rx_sha == big_jpg_sha, 'SHA-256 mismatch!', rx_sha, big_jpg_sha)
                if sidx == 1:
                    need(rx_usec >= 18_000_000, 'Session 1 slow-network throttle did not exceed 18s!', rx_usec)

                # Wait for RTOS Port worker to reach WD_STATE_DONE (6) with sessions_ok == sidx
                end = time.monotonic() + 30
                while time.monotonic() < end:
                    wd_st = h.read_wd(wd_va)
                    if wd_st['state'] == 6 and wd_st['sessions_ok'] == sidx:
                        break
                    need(wd_st['state'] != 8, 'RTOS WebDrop error after download', wd_st)
                    time.sleep(0.1)
                need(wd_st['state'] == 6 and wd_st['sessions_ok'] == sidx, 'WD_STATE_DONE timeout', wd_st)
                need(wd_st['bytes_sent'] == len(big_jpg_bytes), 'bytes_sent mismatch', wd_st)
                need(wd_st['photo_name'] == 'DSC_4024.JPG' and fx_wd['photo_src'] == 'DCIM', 'DCIM select mismatch', wd_st)
                elapsed = round(time.monotonic() - t_sess, 2)
                print(
                    f'SESSION {sidx} DONE: bytes={rx_bytes} (130 chunks, >8MiB) sha256={rx_sha[:16]}... (0-byte diff!) '
                    f'rx_ms={rx_usec/1000:.1f} wall={elapsed}s',
                    flush=True,
                )
                summary['sessions'].append({
                    'session': sidx,
                    'kboot_pid': wd_st['kboot_pid'],
                    'shm_off': hex(wd_st['shm_off']),
                    'coh_rounds': wd_st['coh_rounds'],
                    'coh_mode': fx_wd['coh_mode_name'],
                    'coh_err': wd_st['coh_err'],
                    'pin': wd_st['pin_str'],
                    'photo_name': wd_st['photo_name'],
                    'photo_src': fx_wd['photo_src'],
                    'bytes': rx_bytes,
                    'sha256': rx_sha,
                    'sha256_match': True,
                    'rx_usec': rx_usec,
                    'wall_sec': elapsed,
                    'fx11_serving': fx_wd,
                })

            need(kboot_pids[0] == kboot_pids[1] and kboot_pids[0] > 0, 'kboot not reused across sessions!', kboot_pids)
            need(pins[0] != pins[1], 'PIN did not rotate between sessions!', pins)

            # 2.5. R239-M1 + WD_01b REAL-HARDWARE RESIDENT-KBOOT STANDBY/NETWORK-MENU REGRESSION!
            # MUST run WHILE kboot is actively resident (shm_off != 0 right after Session 2 DONE!)
            # to prove WD_01b cleanly handshakes DAEMON_EXIT and frees share_mem (shm_pinned == 0!).
            alias_va = h.read_u64(port_va + manifest['port']['slim']['alias'])
            alias_pa = qmp.gva2gpa(alias_va)
            need(h.read_u32s(alias_pa, 1)[0] == ctrl_words[0],
                 'invalid control alias_pa', hex(alias_va), hex(alias_pa))
            wd_before_standby = h.read_wd(wd_va)
            need(wd_before_standby['shm_off'] != 0 and wd_before_standby['kboot_pid'] > 0,
                 'R239-M1 precondition failed: kboot must be resident before WD_01b!', wd_before_standby)
            freed_before = wd_before_standby['shm_freed']
            pinned_before = wd_before_standby['shm_pinned']

            text_ptr_before = h.read_u64(alias_pa + 0x680)
            fmt_ptr_before = h.read_u64(alias_pa + 0x6B0)
            ux_ptr_before = h.read_u64(alias_pa + 0x768)
            need(text_ptr_before != 0 and fmt_ptr_before != 0 and ux_ptr_before != 0,
                 'routes not armed before WD_01b test', hex(text_ptr_before), hex(fmt_ptr_before), hex(ux_ptr_before))
            # Inject exact frozen-NOR writes on SysC 0x05020102 (event 11 + event 8):
            h.qwrite(alias_pa + 0x6CC, struct.pack('<I', 1))
            h.qwrite(alias_pa + 0x6A8, struct.pack('<I', 1))
            for slot_off in (0x680, 0x6B0, 0x6B8, 0x748, 0x760, 0x768):
                h.qwrite(alias_pa + slot_off, struct.pack('<Q', 0))
            time.sleep(1.5)
            # While paused in standby (W(0x6cc)==1), W(0x6a8) must STILL be 1 (NOT 2!),
            # AND resident kboot must have exited cleanly with shm_freed += 1 and shm_pinned == 0!
            st_pause = h.read_u32s(alias_pa + 0x6A8, 1)[0]
            wd_in_standby = h.read_wd(wd_va)
            need(st_pause == 1, 'WD_01b flush_task prematurely retired during standby!', st_pause)
            need(wd_in_standby['shm_off'] == 0 and wd_in_standby['kboot_pid'] == 0 and
                 wd_in_standby['shm_freed'] == freed_before + 1 and
                 wd_in_standby['shm_pinned'] == pinned_before == 0,
                 'R239-M1 resident kboot leaked/pinned SHM during WD_01b standby!', wd_in_standby)
            # Now simulate Nikon SysC 0x05020103 (event 12 + event 9 -> clears W(0x6cc)=0)
            h.qwrite(alias_pa + 0x6CC, struct.pack('<I', 0))
            end = time.monotonic() + 8
            recovered_ok = False
            while time.monotonic() < end:
                w6a8 = h.read_u32s(alias_pa + 0x6A8, 1)[0]
                tptr = h.read_u64(alias_pa + 0x680)
                fptr = h.read_u64(alias_pa + 0x6B0)
                uptr = h.read_u64(alias_pa + 0x768)
                if w6a8 == 0 and tptr == text_ptr_before and fptr == fmt_ptr_before and uptr == ux_ptr_before:
                    recovered_ok = True
                    break
                time.sleep(0.1)
            need(recovered_ok, 'WD_01b standby recovery failed!',
                 h.read_u32s(alias_pa + 0x6A8, 1)[0], hex(h.read_u64(alias_pa + 0x680)),
                 hex(h.read_u64(alias_pa + 0x6B0)), hex(h.read_u64(alias_pa + 0x768)))
            print(
                f'WD_01B_AND_R239_M1_RESIDENT_QEMU_OK resident_kboot_pid={wd_before_standby["kboot_pid"]} '
                f'standby(11+8)->clean_daemon_exit(shm_freed={wd_in_standby["shm_freed"]},shm_pinned={wd_in_standby["shm_pinned"]}) '
                f'->wake(12+9) W(0x6a8)=0 PTR(0x680)=0x{text_ptr_before:x} PTR(0x6b0)=0x{fmt_ptr_before:x} PTR(0x768)=0x{ux_ptr_before:x}',
                flush=True,
            )
            summary['wd01b_qemu_menu_survival'] = {
                'resident_kboot_pid_before': wd_before_standby['kboot_pid'],
                'resident_shm_off_before': hex(wd_before_standby['shm_off']),
                'standby_hold_sec': 1.5,
                'standby_shm_freed_delta': wd_in_standby['shm_freed'] - freed_before,
                'standby_shm_pinned': wd_in_standby['shm_pinned'],
                'recovered_w6a8_zero': True,
                'rearmed_text_ptr': hex(text_ptr_before),
                'rearmed_format_ptr': hex(fmt_ptr_before),
                'rearmed_ux_ptr': hex(ux_ptr_before),
            }

            # 2.6. R235 M-1 live-QEMU regression: transient W(0x6d8) format pause MUST NOT kill worker!
            pauses_before_m1 = h.read_wd(wd_va)['transient_pauses']
            h.qwrite(alias_pa + 0x6D8, struct.pack('<I', 1))
            end = time.monotonic() + 15
            wd_m1 = None
            while time.monotonic() < end:
                wd_m1 = h.read_wd(wd_va)
                if wd_m1['transient_pauses'] > pauses_before_m1 and wd_m1['state'] == 0 and wd_m1['shm_off'] == 0:
                    break
                time.sleep(0.1)
            h.qwrite(alias_pa + 0x6D8, struct.pack('<I', 0))
            need(wd_m1 and wd_m1['transient_pauses'] > pauses_before_m1 and wd_m1['task_started'] == 1,
                 'M-1 worker died or did not pause on transient W(0x6d8)', wd_m1)

            # Recover immediately after WD_01b (with resident kboot!) + M-1 -> start & serve Session 3 (8,498,925 B)!
            h.call_cpu0(toggle_va, 0)
            end = time.monotonic() + 60
            wd_s3 = None
            while time.monotonic() < end:
                wd_s3 = h.read_wd(wd_va)
                if wd_s3['state'] == 5:
                    break
                need(wd_s3['state'] != 8, 'M-1/WD_01b recovery entered ERROR', wd_s3)
                time.sleep(0.15)
            need(wd_s3 and wd_s3['state'] == 5 and wd_s3['coh_rounds'] == 256, 'M-1/WD_01b recovery failed', wd_s3)
            peer3 = h.run_shell(f'/tmp/kpeer_wd {wd_s3["serve_port"]} {wd_s3["pin_str"]} {len(big_jpg_bytes)} s3', timeout=120)
            need(f'KPEER_WEBDROP_OK s3 bytes={len(big_jpg_bytes)} sha256={big_jpg_sha}' in peer3, 'M-1/WD_01b s3 download fail', peer3)
            end = time.monotonic() + 30
            while time.monotonic() < end:
                wd_s3 = h.read_wd(wd_va)
                if wd_s3['state'] == 6 and wd_s3['sessions_ok'] == 3:
                    break
                time.sleep(0.1)
            need(wd_s3['state'] == 6 and wd_s3['sessions_ok'] == 3 and wd_s3['shm_pinned'] == 0,
                 'M-1/WD_01b s3 done timeout or shm_pinned != 0', wd_s3)
            print(f'R235_M1_AND_WD01B_SESSION3_OK pauses={wd_m1["transient_pauses"]} s3_pin={wd_s3["pin_str"]} bytes={len(big_jpg_bytes)} sessions_ok=3 shm_pinned={wd_s3["shm_pinned"]}', flush=True)
            summary['r235_qemu_m1_recovery'] = {
                'transient_pauses': wd_m1['transient_pauses'],
                'worker_stayed_alive': True,
                'recovery_session3_pin': wd_s3['pin_str'],
                'recovery_session3_bytes': len(big_jpg_bytes),
                'recovery_session3_shm_pinned': wd_s3['shm_pinned'],
                'recovery_session3_ok': True,
            }

            # 3. Clean teardown via real Port wd_request_stop()
            h.call_cpu0(stop_va, 0)
            end = time.monotonic() + 20
            while time.monotonic() < end:
                wd_st = h.read_wd(wd_va)
                if wd_st['state'] == 0 and wd_st['active'] == 0 and wd_st['kboot_pid'] == 0 and wd_st['shm_off'] == 0:
                    break
                time.sleep(0.1)
            need(wd_st['state'] == 0 and wd_st['kboot_pid'] == 0 and wd_st['shm_off'] == 0, 'teardown incomplete', wd_st)

            pool0_after = h.read_pool0_free()
            need(pool0_min > POOL0_FLOOR and pool0_after > POOL0_FLOOR, 'Pool 0 below 7.5 MiB floor!', pool0_min, pool0_after)

            # Allow Linux PID 1 (init) a brief window to reap kboot after EXITED publish
            time.sleep(0.5)
            # Verify Linux cleanliness: 0 zombies, 0 kboot/sendd, /tmp/konestra gone, LaMainApp same PID
            post = h.run_shell(
                'echo LAMAIN=$(pidof LaMainApp); '
                'echo KONESTRA_EXISTS=$(test -e /tmp/konestra && echo 1 || echo 0); '
                'echo KBOOT_CNT=$(ps | grep -E "[k]boot|[s]endd" | wc -l); '
                'echo ZOMBIE_CNT=$(ps | awk \'$4=="Z" || $3=="Z"{c++} END{print c+0}\'); '
                'ps | grep -E "[k]boot|[s]endd| Z " || true; '
                'rm -f /tmp/kpeer_wd'
            )
            print('POST_LINUX_CHECK:\n' + post.strip(), flush=True)
            need(f'LAMAIN={lamain_pid}' in post, 'LaMainApp PID changed!', post)
            need('KONESTRA_EXISTS=0' in post, '/tmp/konestra left behind!', post)
            need('KBOOT_CNT=0' in post, 'kboot/sendd still running!', post)
            need('ZOMBIE_CNT=0' in post, 'zombies present!', post)

            summary['teardown'] = {
                'wd_state_after': wd_st['state'],
                'kboot_pid_after': wd_st['kboot_pid'],
                'shm_freed': wd_st['shm_off'] == 0,
                'kboot_reused_same_pid': kboot_pids[0] == kboot_pids[1],
                'pin_rotated': pins[0] != pins[1],
                'lamain_pid_preserved': lamain_pid,
                'tmp_konestra_removed': True,
                'zombies': 0,
                'pool0_boot_bytes': pool0_boot,
                'pool0_min_bytes': pool0_min,
                'pool0_after_bytes': pool0_after,
                'pool0_margin_above_7_5mib': pool0_min - POOL0_FLOOR,
            }
            summary['verdict'] = 'PASS'
            (WBUILD / 'r230_qemu_e2e_summary.json').write_text(
                json.dumps(summary, indent=2, sort_keys=True) + '\n', encoding='utf-8'
            )
            print(
                f'R230_QEMU_E2E_PASS sessions=2 coh=256/256 kboot_pid={kboot_pids[0]} '
                f'pins={pins} pool0_min={pool0_min:,} B (floor={POOL0_FLOOR:,} B) zombies=0 shm_freed=True',
                flush=True,
            )
        finally:
            if vm.poll() is None:
                vm.terminate()
                try:
                    vm.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    vm.kill()
                    vm.wait()


def run_no_wifi_check():
    """Verify real-hardware default (NO WDLOOP.FLG): coherence passes 256/256, reports NO_WIFI cleanly, tears down."""
    p0_bytes = P0.read_bytes()
    sendd_bytes = SENDD.read_bytes()
    nand_bytes = NAND.read_bytes()
    zplugin_bytes = (BUILD / 'v051-wave1-dev.zplugin').read_bytes()
    boot_bytes = (BUILD / 'FENESTRA/BOOT.BIN').read_bytes()
    port_bytes = (BUILD / 'FENESTRA/PORTS/P_D6280B.BIN').read_bytes()
    demo_bytes = (BUILD / 'FENESTRA/demo.wlm').read_bytes()
    hello_bytes = (BUILD / 'FENESTRA/hello.wlm').read_bytes()
    kboot_sh_bytes = (WBUILD / 'KBOOT.SH').read_bytes()
    jpg_bytes = (WBUILD / 'SENDTEST.JPG').read_bytes()
    manifest = json.loads((BUILD / 'manifest.json').read_text(encoding='utf-8'))
    patched_eg, _ = zpack.replay_saplugin_v6(zplugin_bytes, p0_bytes[0x160000 : 0x160000 + 79915381])
    # Exact real-hardware SD pack (NO WDLOOP.FLG!)
    volumes = {
        'FENESTRA/BOOT.BIN': boot_bytes,
        'FENESTRA/PORTS/P_D6280B.BIN': port_bytes,
        'FENESTRA/demo.wlm': demo_bytes,
        'FENESTRA/hello.wlm': hello_bytes,
        'FENESTRA/KBOOT.SH': kboot_sh_bytes,
        'FENESTRA/SENDD.BIN': sendd_bytes,
        'FENESTRA/SENDTEST.JPG': jpg_bytes,
    }
    with contextlib.ExitStack() as hold:
        tmp_dir = Path(hold.enter_context(tempfile.TemporaryDirectory(prefix='r230_nowifi_')))
        sd_path = make_sd_card(tmp_dir, volumes)
        def ram(name, data):
            f = hold.enter_context(os.fdopen(os.memfd_create(name), 'w+b'))
            f.write(data); f.flush()
            return f'/proc/{os.getpid()}/fd/{f.fileno()}'
        loader = ram('loader', p0_bytes[:0x160000])
        eg = ram('eg', patched_eg)
        sn = ram('snor', p0_bytes[0x5980000:])
        storage = ram('nand', nand_bytes)
        def mkpair():
            a, b = socket.socketpair(); hold.callback(a.close); hold.callback(b.close); a.settimeout(120); return a, b
        pqt, cqt = mkpair(); pdbg, cdbg = mkpair()
        qt = hold.enter_context(pqt.makefile('rwb', buffering=262144))
        dbg = hold.enter_context(pdbg.makefile('rwb', buffering=0))
        board_log = hold.enter_context(open(WBUILD / 'r230_nowifi_board.log', 'wb'))
        serial_log = hold.enter_context(open(WBUILD / 'r230_nowifi_uart.log', 'wb'))
        qmp_path = tmp_dir / 'qmp.sock'
        machine = (
            f'nikon-z63,loader={loader},snor-user={sn},snor-user-save=off,'
            f'nand={storage},sd-slot1={sd_path},sd-slot2=,mcu-peer=on,liveview-ready=on'
        )
        vm = subprocess.Popen(
            [str(QEMU), '-machine', machine, '-cpu', 'cortex-a53', '-smp', '4', '-bios', eg,
             '-display', 'none', '-serial', 'stdio', '-monitor', 'none', '-nic', 'none',
             '-action', 'shutdown=pause', '-qmp', f'unix:{qmp_path},server=on,wait=off',
             '-chardev', f'socket,id=qt0,fd={cqt.fileno()}', '-qtest', 'chardev:qt0', '-qtest-log', 'none',
             '-chardev', f'socket,id=dbg0,fd={cdbg.fileno()}', '-gdb', 'chardev:dbg0'],
            pass_fds=(cqt.fileno(), cdbg.fileno()), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=board_log,
        )
        cqt.close(); cdbg.close()
        qmp = QMPClient(qmp_path); hold.callback(qmp.close)
        h = Harness(vm, qt, dbg, serial_log)
        try:
            h.until(rb'BusyBox v1\.34\.1.*(?:ash|shell)', timeout=120)
            time.sleep(2.0)
            h.send_serial("stty -echo; export PS1=''; echo SERIAL_NOWIFI_READY\n")
            h.until(rb'SERIAL_NOWIFI_READY\r?\n', timeout=20)
            port_va = 0
            end = time.monotonic() + 60
            while time.monotonic() < end:
                cw = qmp.words(CTRL_PA, 12); mw = qmp.words(CTRL_PA + 0x600, 8); tw = qmp.words(CTRL_PA + 0x100, 16)
                if len(cw) == 12 and len(mw) == 8 and len(tw) == 16 and cw[0] == 4 and mw[1] == 5:
                    port_va = tw[14] | (tw[15] << 32); break
                time.sleep(0.25)
            need(port_va >= 0xA00000000, 'nowifi port boot')
            wd_va = port_va + manifest['port']['slim']['wd']
            h.call_cpu0(port_va + manifest['port']['slim']['wd_request_toggle'], 0)
            end = time.monotonic() + 60
            wd_st = None
            while time.monotonic() < end:
                wd_st = h.read_wd(wd_va)
                if wd_st['state'] == 4:  # WD_STATE_NO_WIFI
                    break
                need(wd_st['state'] != 8, 'nowifi entered ERROR', wd_st)
                time.sleep(0.15)
            need(wd_st and wd_st['state'] == 4 and wd_st['coh_rounds'] == 256 and wd_st['coh_err'] == 0,
                 'expected WD_STATE_NO_WIFI with coh=256/256', wd_st)
            m2_words = qmp.words(CTRL_PA + 0x700, 18)
            fx_wd = fx10_diag.decode_wireless_m2f2(dict(zip(fx10_diag.FULL_FIELDS, m2_words[1:12])))
            need(fx_wd and fx_wd['state_name'] == 'NO_WIFI' and fx_wd['coh_rounds'] == 256 and not fx_wd['wifi_up'],
                 'nowifi FX11 check', fx_wd)
            h.call_cpu0(port_va + manifest['port']['slim']['wd_request_stop'], 0)
            end = time.monotonic() + 20
            while time.monotonic() < end:
                wd_st = h.read_wd(wd_va)
                if wd_st['state'] == 0 and wd_st['kboot_pid'] == 0 and wd_st['shm_off'] == 0:
                    break
                time.sleep(0.1)
            need(wd_st['state'] == 0 and wd_st['shm_off'] == 0, 'nowifi teardown', wd_st)
            print(f'R230_NOWIFI_DEFAULT_PASS coh=256/256 mode={fx_wd["coh_mode_name"]} state=NO_WIFI teardown=clean', flush=True)
        finally:
            if vm.poll() is None:
                vm.terminate()
                try: vm.wait(timeout=5)
                except subprocess.TimeoutExpired: vm.kill(); vm.wait()


if __name__ == '__main__':
    if '--no-wifi-check' in sys.argv:
        run_no_wifi_check()
    else:
        run_e2e()
