#!/usr/bin/env python3
"""Route 1 Phase 1 Real P0 + LI + Pure-SD Port QEMU End-to-End Verification Runner.

Boots REAL v051-wave1-dev NOR (4856f74c..., cmp=0 to 47_/50_/56_)
+ 100% UNMODIFIED stock li2270_0120i0.bi (01c556b8...9301)
+ virtual FAT32 SD card with BOOT.BIN (cmp=0), Phase 1 P_D6280B.BIN,
  KBOOT.SH, Phase 1 SENDD.BIN, SENDTEST.JPG, DCIM/105NZ5_2/DSC_4024.JPG (8,498,925 B),
  WIFI.CFG, and QEMU-only WDLOOP.FLG.

Verifies ALL 5 required Phase 1 scenarios end-to-end:
  1. +0U Playback photo auto-inheritance (0xA0338AC30 / 0x4810 -> pair split -> path/size) + fallback
  2. Mode A Auto-STA + LocalSend v2 gateway-unicast discovery + 8.5 MB upload (0-byte SHA-256 diff)
  3. Mode B Auto-5GHz AP (500ms NO-IR fallback -> 2.4GHz ch6) + Stage-1 QR -> DHCP lease ->
     Stage-2 auto-flip QR + Safari full-res <img> + token-auth 8.5 MB download (0-byte SHA-256 diff)
  4. Optional Legacy Captive Portal DNS (A/AAAA) + captive.apple.com + generate_204 +
     POST /api/konestra/cna-release -> <BODY>Success</BODY> + 204 No Content
  5. WD_01b resident-kboot standby/wake (shm_pinned == 0) + clean NET_DOWN teardown +
     Pool0 > 7.5 MiB + Port.fault == 0 + 0 zombies + /tmp/konestra removed.
"""
import contextlib
import hashlib
import json
import os
import re
import socket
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
QEMU = Path('/root/ext_tools/z5ii-qemu-sd-exp/qemu/build/qemu-system-aarch64')
NAND = Path('/root/ext_tools/z5ii-qemu-sd-exp/private/nand.img')
PBUILD = ROOT / 'build' / 'v051-wave1-dev' / 'phase1_qemu'
WBUILD = ROOT / 'build' / 'wireless'

sys.path.insert(0, str(ROOT / 'host'))
sys.path.insert(0, str(ROOT / 'wireless'))
import build_m1_zplugin as zpack
import fx10_diag
import run_r230_qemu_e2e as r230

WD_P1_FIELDS = (
    'cfg_mode', 'net_mode', 'radio_owner', 'ap_band', 'ap_channel',
    'qr_stage', 'qr_overlay_on', 'prefer_raw', 'switch_ap_req', 'push_peer_req',
    'peer_count', 'ap_client_count', 'wm_init_snap', 'wm_flags_snap', 'wm_phase_snap',
    'wm_no_autowifi', 'wm_on_ok', 'wm_off_ok', 'net_down_ok', 'photo_total_bytes',
    'pb_key_used',
)
WD_P2_FIELDS = (
    'p2f_mode', 'p2f_queued', 'p2f_sent', 'p2f_dedup_hits',
    'p2f_overflow_drops', 'p2f_busy_defers', 'p2f_seq', 'p2f_user_override',
)

PB_MENU_CACHE_VA = 0xA0338AC30
PB_PROP_GET_VA   = 0x403F8D44
PB_QUERY_OBJ_VA  = 0x40880BA0
PB_KEY_VALID_VA  = 0x4088815C
PB_OBJ_BUSY_VA   = 0x40875EB4


def read_wd_p1(h, wd_va):
    raw = h.qread(wd_va, 372 + 8 * 64 + 20 + 32)
    vals = struct.unpack_from('<20I', raw, 0)
    d = dict(zip(r230.WD_FIELDS, vals))
    d['pin_str'] = raw[80:96].split(b'\0', 1)[0].decode('ascii', errors='replace')
    d['photo_name'] = raw[96:160].split(b'\0', 1)[0].decode('ascii', errors='replace')
    d.update(dict(zip(r230.WD_R2_FIELDS, struct.unpack_from('<5I', raw, 160))))
    d.update(dict(zip(WD_P1_FIELDS, struct.unpack_from('<21I', raw, 180))))
    d['ap_ssid'] = raw[264:300].split(b'\0', 1)[0].decode('ascii', errors='replace')
    d['ap_psk'] = raw[300:316].split(b'\0', 1)[0].decode('ascii', errors='replace')
    d['url_token'] = raw[316:332].split(b'\0', 1)[0].decode('ascii', errors='replace')
    d['ap_client_ip'] = raw[332:352].split(b'\0', 1)[0].decode('ascii', errors='replace')
    d['gw_ip'] = raw[352:372].split(b'\0', 1)[0].decode('ascii', errors='replace')
    peers = []
    for i in range(min(d['peer_count'], 8)):
        off = 372 + i * 64
        alias = raw[off : off + 24].split(b'\0', 1)[0].decode('ascii', errors='replace')
        model = raw[off + 24 : off + 40].split(b'\0', 1)[0].decode('ascii', errors='replace')
        ip_be, port, is_https, _pad = struct.unpack_from('<IHBB', raw, off + 40)
        fp = raw[off + 48 : off + 64].split(b'\0', 1)[0].decode('ascii', errors='replace')
        ip_s = f'{(ip_be >> 24) & 0xFF}.{(ip_be >> 16) & 0xFF}.{(ip_be >> 8) & 0xFF}.{ip_be & 0xFF}'
        peers.append({'ip': ip_s, 'port': port, 'is_https': is_https, 'alias': alias, 'model': model, 'fp': fp})
    d['peers'] = peers
    r246 = struct.unpack_from('<5I', raw, 372 + 8 * 64)
    d['qr_stage_painted'], d['qr_repaint_req'], d['qr_repaint_posted'], d['qr_auto_repaints'], d['downloads_ok'] = r246
    d.update(dict(zip(WD_P2_FIELDS, struct.unpack_from('<8I', raw, 372 + 8 * 64 + 20))))
    return d


def write_p2f_mock(h, mock_va, enable, key, busy, prot, has_r, rating, fsize, path, name):
    pb = path.encode('ascii')[:95].ljust(96, b'\0')
    nb = name.encode('ascii')[:63].ljust(64, b'\0')
    blob = struct.pack('<5Ii2I', enable, key, busy, prot, has_r, rating, fsize, 0) + pb + nb
    h.qwrite(mock_va, blob)


def build_kpeer_phase1(cpio_files) -> bytes:
    with tempfile.TemporaryDirectory(prefix='p1_kpeer_') as td:
        work = Path(td)
        libs = ['libc.so.6', 'ld-linux-aarch64.so.1']
        for name in libs:
            (work / name).write_bytes(r230.resolve_cpio(cpio_files, '/lib/' + name))
        out = WBUILD / 'kpeer-phase1'
        subprocess.run([
            'aarch64-linux-gnu-gcc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-Os',
            '-fstack-protector-strong', '-fPIE', '-pie', '-mcpu=cortex-a53', '-mno-outline-atomics',
            '-nodefaultlibs', '-Wl,-z,relro,-z,now,-z,noexecstack,--as-needed,-rpath-link,' + str(work),
            str(ROOT / 'wireless' / 'kpeer_phase1.c'), *[str(work / n) for n in libs],
            '-lgcc', '-s', '-o', str(out),
        ], check=True)
        dyn = subprocess.check_output(['aarch64-linux-gnu-readelf', '-W', '-d', str(out)], text=True)
        needed = re.findall(r'\(NEEDED\).*?\[(.*?)\]', dyn)
        r230.need(set(needed) <= set(libs) and 'libc.so.6' in needed and 'RPATH' not in dyn and 'RUNPATH' not in dyn,
                  'kpeer_phase1 deps', needed)
        return out.read_bytes()


def install_qemu_wifi_shims(h):
    """Install QEMU-only mock Wi-Fi binaries in live RAM rootfs AFTER stock LI SHA-256 verification."""
    script = (
        "#!/bin/sh\n"
        "set -e\n"
        "mkdir -p /tmp/qorig\n"
        "for p in /usr/sbin/wpa_supplicant /usr/sbin/wpa_cli /sbin/udhcpc /usr/bin/hostapd /usr/sbin/udhcpd; do\n"
        "  b=$(basename \"$p\")\n"
        "  if [ -e \"$p\" ] && [ ! -e \"/tmp/qorig/$b\" ]; then mv \"$p\" \"/tmp/qorig/$b\"; fi\n"
        "done\n"
        "cat > /usr/sbin/wpa_supplicant << 'EOF'\n"
        "#!/bin/sh\n"
        "trap 'exit 0' TERM INT\n"
        "while true; do sleep 1; done\n"
        "EOF\n"
        "cat > /usr/sbin/wpa_cli << 'EOF'\n"
        "#!/bin/sh\n"
        "if [ -f /tmp/q_sta_allow ]; then echo 'wpa_state=COMPLETED'; echo 'ssid=Studio5G'; else echo 'wpa_state=SCANNING'; fi\n"
        "exit 0\n"
        "EOF\n"
        "cat > /sbin/udhcpc << 'EOF'\n"
        "#!/bin/sh\n"
        "script=''\n"
        "while [ $# -gt 0 ]; do\n"
        "  if [ \"$1\" = '-s' ]; then shift; script=\"$1\"; fi\n"
        "  shift\n"
        "done\n"
        "if [ -n \"$script\" ] && [ -x \"$script\" ]; then\n"
        "  interface=wlan0 ip=127.0.0.1 mask=8 router=127.0.0.2 \"$script\" bound\n"
        "fi\n"
        "exit 0\n"
        "EOF\n"
        "cat > /usr/bin/hostapd << 'EOF'\n"
        "#!/bin/sh\n"
        "trap 'exit 0' TERM INT\n"
        "if grep -q '^hw_mode=a' \"$1\" 2>/dev/null; then\n"
        "  echo 'wlan0: channel 36 (5180) is disabled (NO-IR)'\n"
        "  exit 1\n"
        "fi\n"
        "echo 'wlan0: AP-ENABLED'\n"
        "while true; do sleep 1; done\n"
        "EOF\n"
        "cat > /usr/sbin/udhcpd << 'EOF'\n"
        "#!/bin/sh\n"
        "trap 'exit 0' TERM INT\n"
        "while true; do sleep 1; done\n"
        "EOF\n"
        "chmod 755 /usr/sbin/wpa_supplicant /usr/sbin/wpa_cli /sbin/udhcpc /usr/bin/hostapd /usr/sbin/udhcpd\n"
        "echo QSHIMS_INSTALLED\n"
    ).encode('ascii')
    h.upload_file_serial(script, '/tmp/qshim_setup.sh')
    out = h.run_shell('/tmp/qshim_setup.sh && rm -f /tmp/qshim_setup.sh', timeout=30)
    r230.need('QSHIMS_INSTALLED' in out, 'shim install failed', out)


def restore_qemu_wifi_shims(h):
    cmd = (
        'for p in /usr/sbin/wpa_supplicant /usr/sbin/wpa_cli /sbin/udhcpc /usr/bin/hostapd /usr/sbin/udhcpd; do '
        'b=$(basename "$p"); if [ -e "/tmp/qorig/$b" ]; then mv -f "/tmp/qorig/$b" "$p"; fi; done; '
        'rm -rf /tmp/qorig /tmp/q_sta_allow /tmp/ls_res.txt /tmp/ls.log /tmp/kpeer_p1 && echo QSHIMS_RESTORED'
    )
    out = h.run_shell(cmd, timeout=20)
    r230.need('QSHIMS_RESTORED' in out, 'shim restore failed', out)


def run_phase1_e2e():
    WBUILD.mkdir(parents=True, exist_ok=True)
    p0_bytes = P0.read_bytes()
    r230.need(r230.sha256_bytes(p0_bytes) == r230.P0_SHA, 'P0 sha256')
    li_bytes = LI.read_bytes()
    r230.need(r230.sha256_bytes(li_bytes) == r230.LI_SHA, 'LI sha256')
    nand_bytes = NAND.read_bytes()

    zplugin_bytes = (PBUILD / 'v051-wave1-dev.zplugin').read_bytes()
    r230.need(r230.sha256_bytes(zplugin_bytes) == r230.ZPLUGIN_SHA, 'zplugin cmp=0 failed')
    boot_bytes = (PBUILD / 'FENESTRA/BOOT.BIN').read_bytes()
    r230.need(r230.sha256_bytes(boot_bytes) == r230.BOOT_SHA, 'BOOT.BIN cmp=0 failed')
    port_bytes = (PBUILD / 'FENESTRA/PORTS/P_D6280B_QEMU.BIN').read_bytes()
    demo_bytes = (PBUILD / 'FENESTRA/demo.wlm').read_bytes()
    hello_bytes = (PBUILD / 'FENESTRA/hello.wlm').read_bytes()
    kboot_sh_bytes = (WBUILD / 'KBOOT.SH').read_bytes()
    sendd_bytes = (WBUILD / 'konestra-sendd-arm64').read_bytes()
    manifest = json.loads((PBUILD / 'manifest.json').read_text(encoding='utf-8'))

    cpio_files = r230.extract_li_initrd(li_bytes)
    r230.need('/etc/init.d/rc.local' not in cpio_files, 'stock LI must lack rc.local')
    kpeer_p1_bytes = build_kpeer_phase1(cpio_files)
    del li_bytes, cpio_files

    jpg_bytes = r230.make_sample_jpeg(WBUILD / 'SENDTEST.JPG')
    big_jpg_bytes = r230.make_exact_8p5mb_jpeg(jpg_bytes, 8498925)
    big_jpg_sha = r230.sha256_bytes(big_jpg_bytes)
    # Phase 2 Scenario 6 second distinct multi-MB photo (2,621,440 B = 2.5 MiB, named DSC_4023.JPG
    # so DCIM newest fallback in Scenarios 1-4 still picks DSC_4024.JPG!)
    jpg2_seed = jpg_bytes[:-2] + b'\xff\xfe\x00\x0aP2F_PHOTO2' + b'\xff\xd9'
    photo2_bytes = r230.make_exact_8p5mb_jpeg(jpg2_seed, 2621440)
    photo2_sha = r230.sha256_bytes(photo2_bytes)
    r230.need(photo2_sha != big_jpg_sha and len(photo2_bytes) == 2621440, 'photo2 distinct')
    wifi_cfg_bytes = (
        b"mode=auto\n"
        b"sta_timeout_ms=2500\n"
        b"ap_band=auto\n"
        b"ap_prefix=Z5II-\n"
        b"p2f=protect\n"
        b"[net1]\n"
        b"ssid=Studio5G\n"
        b"psk=secretpass1234\n"
    )

    stock_eg = p0_bytes[0x160000 : 0x160000 + 79915381]
    patched_eg, zmeta = zpack.replay_saplugin_v6(zplugin_bytes, stock_eg)
    r230.need(zmeta['touched_phys_nor_units'] == [31, 46, 51, 60, 71, 98, 128, 207, 214, 215, 228], 'nor units')

    volumes = {
        'FENESTRA/BOOT.BIN': boot_bytes,
        'FENESTRA/PORTS/P_D6280B.BIN': port_bytes,
        'FENESTRA/demo.wlm': demo_bytes,
        'FENESTRA/hello.wlm': hello_bytes,
        'FENESTRA/KBOOT.SH': kboot_sh_bytes,
        'FENESTRA/SENDD.BIN': sendd_bytes,
        'FENESTRA/SENDTEST.JPG': jpg_bytes,
        'FENESTRA/WIFI.CFG': wifi_cfg_bytes,
        'FENESTRA/WDLOOP.FLG': b'1',
        'DCIM/105NZ5_2/DSC_4023.JPG': photo2_bytes,
        'DCIM/105NZ5_2/DSC_4024.JPG': big_jpg_bytes,
    }

    summary = {
        'inputs': {
            'zplugin_sha256': r230.ZPLUGIN_SHA,
            'boot_sha256': r230.BOOT_SHA,
            'port_bytes': len(port_bytes),
            'port_sha256': r230.sha256_bytes(port_bytes),
            'kboot_sh_bytes': len(kboot_sh_bytes),
            'kboot_sh_sha256': r230.sha256_bytes(kboot_sh_bytes),
            'sendd_bytes': len(sendd_bytes),
            'sendd_sha256': r230.sha256_bytes(sendd_bytes),
            'photo_bytes': len(big_jpg_bytes),
            'photo_sha256': big_jpg_sha,
        },
    }

    with contextlib.ExitStack() as hold:
        tmp_dir = Path(hold.enter_context(tempfile.TemporaryDirectory(prefix='p1_qemu_')))
        sd_path = r230.make_sd_card(tmp_dir, volumes)
        sd_sha_before = r230.sha256_bytes(sd_path.read_bytes())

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
        board_log = hold.enter_context(open(WBUILD / 'phase1_qemu_board.log', 'wb'))
        serial_log = hold.enter_context(open(WBUILD / 'phase1_qemu_uart.log', 'wb'))

        qmp_path = tmp_dir / 'qmp.sock'
        machine = (
            f'nikon-z63,loader={loader},snor-user={sn},snor-user-save=off,'
            f'nand={storage},sd-slot1={sd_path},sd-slot2=,mcu-peer=on,liveview-ready=on'
        )
        vm = subprocess.Popen(
            [str(QEMU), '-machine', machine, '-cpu', 'cortex-a53', '-smp', '4', '-bios', eg,
             '-display', 'none', '-serial', 'stdio', '-monitor', 'none', '-nic', 'none',
             '-action', 'shutdown=pause',
             '-qmp', f'unix:{qmp_path},server=on,wait=off',
             '-chardev', f'socket,id=qt0,fd={cqt.fileno()}', '-qtest', 'chardev:qt0', '-qtest-log', 'none',
             '-chardev', f'socket,id=dbg0,fd={cdbg.fileno()}', '-gdb', 'chardev:dbg0'],
            pass_fds=(cqt.fileno(), cdbg.fileno()),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=board_log,
        )
        cqt.close()
        cdbg.close()
        qmp = r230.QMPClient(qmp_path)
        hold.callback(qmp.close)
        h = r230.Harness(vm, qt, dbg, serial_log)

        try:
            t0 = time.monotonic()
            h.until(rb'BusyBox v1\.34\.1.*(?:ash|shell)', timeout=120)
            time.sleep(2.0)
            h.send_serial("stty -echo; export PS1=''; echo SERIAL_READY_P1\n")
            h.until(rb'SERIAL_READY_P1\r?\n', timeout=20)

            port_va = 0
            ctrl_words = []
            trace_words = []
            end = time.monotonic() + 60
            while time.monotonic() < end:
                cw = qmp.words(r230.CTRL_PA, 12)
                mw = qmp.words(r230.CTRL_PA + 0x600, 8)
                tw = qmp.words(r230.CTRL_PA + 0x100, 16)
                if len(cw) == 12 and len(mw) == 8 and len(tw) == 16:
                    if cw[0] == 4 and mw[0] == 0x35554946 and mw[1] == 5:
                        ctrl_words = cw
                        trace_words = tw
                        port_va = tw[14] | (tw[15] << 32)
                        break
                time.sleep(0.25)
            r230.need(port_va >= 0xA00000000, 'Port did not reach publication=5', ctrl_words)
            boot_sec = round(time.monotonic() - t0, 2)
            pool0_boot = h.read_pool0_free()
            r230.need(pool0_boot > r230.POOL0_FLOOR, 'Pool0 below floor', pool0_boot)
            r230.need(trace_words[9] == 0, 'Port.fault != 0 at boot!', trace_words)

            # Verify 100% unmodified stock LI in RAM BEFORE installing QEMU-only shims!
            inram_gz = h.qread(r230.INITRD_PA, r230.INITRD_LEN)
            r230.need(r230.sha256_bytes(inram_gz) == r230.GZ_SHA, 'in-RAM initrd modified!')
            del inram_gz
            pre = h.run_shell('test ! -e /etc/init.d/rc.local && echo RC_LOCAL_ABSENT; pidof LaMainApp')
            r230.need('RC_LOCAL_ABSENT' in pre, pre)
            lamain_pid = int(re.findall(r'\b(\d+)\b', pre.strip().splitlines()[-2])[0])
            ch0_ready = h.qread(r230.P0_READY_FLAG, 1)[0]
            r230.need(ch0_ready == 1, 'LinuxCh0 not ready', ch0_ready)

            slim = manifest['port']['slim']
            wd_va = port_va + slim['wd']
            toggle_va = port_va + slim['wd_request_toggle']
            stop_va = port_va + slim['wd_request_stop']
            cycle_mode_va = port_va + slim['wd_cycle_cfg_mode']
            cycle_p2f_va = port_va + slim['wd_cycle_p2f_mode']
            p2f_mock_va = port_va + slim['wd_p2f_mock']
            push_peer_va = port_va + slim['wd_request_push_peer']
            toggle_qr_overlay_va = port_va + slim['wd_toggle_qr_overlay']
            qr_ok_action_va = port_va + slim['wd_qr_ok_action']
            clear_qr_overlay_va = port_va + slim['wd_clear_qr_overlay']

            print(
                f'P1_BOOT_OK sec={boot_sec} port_va=0x{port_va:x} pool0={pool0_boot:,} B '
                f'LaMainApp={lamain_pid} ch0_ready={ch0_ready} fault={trace_words[9]}',
                flush=True,
            )
            summary['boot'] = {
                'boot_sec': boot_sec,
                'port_va': hex(port_va),
                'pool0_boot_bytes': pool0_boot,
                'lamain_pid': lamain_pid,
                'initrd_sha256': r230.GZ_SHA,
                'ch0_ready': ch0_ready,
                'port_fault': trace_words[9],
            }

            # R257 M-4: Verify FENESTRA/WIFI.CFG p2f=protect auto-armed P2F & worker on boot WITHOUT any menu click!
            wd_boot = None
            end_m4 = time.monotonic() + 8
            while time.monotonic() < end_m4:
                wd_boot = read_wd_p1(h, wd_va)
                if wd_boot['p2f_mode'] == 1 and wd_boot['task_started'] == 1:
                    break
                time.sleep(0.1)
            r230.need(wd_boot and wd_boot['p2f_mode'] == 1 and wd_boot['task_started'] == 1,
                      'R257 M-4: WIFI.CFG p2f=protect did NOT auto-arm at boot!', wd_boot)
            print('R257_M4_BOOT_AUTO_ARM_OK p2f_mode=1 task_started=1 (zero menu clicks!)', flush=True)
            summary['boot']['r257_m4_wifi_cfg_p2f_auto_armed'] = True

            h.upload_file_serial(kpeer_p1_bytes, '/tmp/kpeer_p1')
            install_qemu_wifi_shims(h)

            pool0_min = pool0_boot
            def track_pool0():
                nonlocal pool0_min
                v = h.read_pool0_free()
                if v < pool0_min:
                    pool0_min = v
                return v

            # ================================================================
            # SCENARIO 1 + 2: Playback Photo Inheritance (0xA0338AC30 / 0x4810)
            #               + Mode A Auto-STA + LocalSend v2 Gateway-Unicast + 8.5 MB Upload
            # ================================================================
            prop_4810 = h.call_cpu0(PB_PROP_GET_VA, 0x4810) & 0xFFFFFFFF
            pb_cache_before = h.read_u32s(PB_MENU_CACHE_VA, 1)[0]
            pb_valid = (h.call_cpu0(PB_KEY_VALID_VA, prop_4810) & 0xFFFFFFFF) if prop_4810 else 0
            print(
                f'SCENARIO1_PB_PROBE prop_4810=0x{prop_4810:08x} valid={pb_valid} '
                f'cache_0xA0338AC30=0x{pb_cache_before:08x}',
                flush=True,
            )
            # If stock P0 already indexed DSC_4024.JPG into prop 0x4810, mirror to 0xA0338AC30
            # (exact behavior of stock menu entry!) to verify WD_SRC_PLAYBACK live!
            if prop_4810 and pb_valid:
                h.qwrite(PB_MENU_CACHE_VA, struct.pack('<I', prop_4810))

            h.run_shell('touch /tmp/q_sta_allow && rm -f /tmp/ls_res.txt')
            h.run_shell(f'(/tmp/kpeer_p1 localsend-rx 127.0.0.2 53317 {len(big_jpg_bytes)} /tmp/ls_res.txt </dev/null >/tmp/ls.log 2>&1 &) && sleep 1')

            h.call_cpu0(toggle_va, 0)
            wd_st = None
            end = time.monotonic() + 90
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                track_pool0()
                if wd_st['state'] == 11 and wd_st['peer_count'] >= 1:  # WD_STATE_DISCOVER
                    break
                r230.need(wd_st['state'] != 8, 'Mode A entered ERROR', wd_st)
                time.sleep(0.15)
            r230.need(wd_st and wd_st['state'] == 11 and wd_st['peer_count'] >= 1,
                      'Mode A DISCOVER failed', wd_st)
            r230.need(wd_st['net_mode'] == 2, 'expected KSHM_NET_STA', wd_st)
            r230.need(wd_st['coh_rounds'] == 256 and wd_st['coh_err'] == 0, 'coh failed', wd_st)
            r230.need(wd_st['photo_name'] == 'DSC_4024.JPG', 'photo name mismatch', wd_st)
            r230.need(wd_st['peers'][0]['alias'] == 'iPhone-GW-Test' and
                      wd_st['peers'][0]['ip'] == '127.0.0.2' and wd_st['peers'][0]['port'] == 53317,
                      'gateway-unicast peer mismatch', wd_st['peers'])
            s1_photo_src = wd_st['photo_src']
            s1_pb_key = wd_st['pb_key_used']
            if prop_4810 and pb_valid:
                r230.need(s1_photo_src == 3 and s1_pb_key != 0, 'expected WD_SRC_PLAYBACK when key valid', wd_st)
            else:
                r230.need(s1_photo_src == 1, 'expected clean DCIM fallback (WD_SRC_DCIM=1)', wd_st)
            print(
                f'SCENARIO2_MODE_A_DISCOVER_OK photo_src={s1_photo_src} pb_key=0x{s1_pb_key:08x} '
                f'photo={wd_st["photo_name"]} gw={wd_st["gw_ip"]} peer0={wd_st["peers"][0]}',
                flush=True,
            )

            # User selects Peer #1 -> real RTOS pushes 8,498,925 B via LocalSend v2!
            h.call_cpu0(push_peer_va, 1)
            end = time.monotonic() + 120
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                track_pool0()
                if wd_st['state'] == 6 and wd_st['sessions_ok'] == 1:  # WD_STATE_DONE
                    break
                r230.need(wd_st['state'] != 8, 'Mode A push entered ERROR', wd_st)
                time.sleep(0.15)
            r230.need(wd_st['state'] == 6 and wd_st['sessions_ok'] == 1 and wd_st['bytes_sent'] == len(big_jpg_bytes),
                      'Mode A push did not finish', wd_st)
            ls_res = h.run_shell('cat /tmp/ls_res.txt')
            m_ls = re.search(r'KPEER_LOCALSEND_OK bytes=(\d+) sha256=([0-9a-f]{64}) usec=(\d+)', ls_res)
            r230.need(m_ls is not None and int(m_ls.group(1)) == len(big_jpg_bytes) and m_ls.group(2) == big_jpg_sha,
                      'Mode A LocalSend SHA-256 mismatch!', ls_res)
            print(
                f'SCENARIO2_MODE_A_UPLOAD_OK bytes={m_ls.group(1)} sha256={m_ls.group(2)[:16]}... '
                f'(0-byte diff!) usec={m_ls.group(3)}',
                flush=True,
            )
            summary['scenario1_playback_and_fallback'] = {
                'prop_4810': hex(prop_4810),
                'prop_4810_valid': pb_valid,
                'scenario1_photo_src': s1_photo_src,
                'scenario1_pb_key_used': hex(s1_pb_key),
                'photo_name': wd_st['photo_name'],
                'photo_bytes': len(big_jpg_bytes),
            }
            summary['scenario2_mode_a_localsend'] = {
                'net_mode': wd_st['net_mode'],
                'gw_ip': wd_st['gw_ip'],
                'discovered_peer': wd_st['peers'][0],
                'bytes': int(m_ls.group(1)),
                'sha256': m_ls.group(2),
                'sha256_match': True,
                'usec': int(m_ls.group(3)),
            }

            # ================================================================
            # SCENARIO 3: Mode A 2.5s Fast-Miss -> Mode B Auto-5GHz AP (NO-IR fallback!)
            #           + Stage-1 QR -> DHCP Lease -> Stage-2 Auto-Flip QR
            #           + Safari Full-Res <img> + Token-Auth 8.5 MB Download
            #           + Also verify invalid 0xA0338AC30=0xDEADBEEF falls back cleanly to DCIM!
            # ================================================================
            h.qwrite(PB_MENU_CACHE_VA, struct.pack('<I', 0xDEADBEEF))
            h.run_shell('rm -f /tmp/q_sta_allow')
            t_ap = time.monotonic()
            h.call_cpu0(toggle_va, 0)
            end = time.monotonic() + 60
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                track_pool0()
                if wd_st['state'] == 5:  # WD_STATE_SERVING
                    break
                r230.need(wd_st['state'] != 8, 'Mode B entered ERROR', wd_st)
                time.sleep(0.15)
            ap_sec = round(time.monotonic() - t_ap, 2)
            r230.need(wd_st['state'] == 5 and wd_st['net_mode'] == 3, 'Mode B not AP serving', wd_st)
            r230.need(wd_st['ap_band'] == 2 and wd_st['ap_channel'] == 6,
                      'expected 5GHz NO-IR fallback to 2.4GHz ch6!', wd_st)
            r230.need(wd_st['ap_ssid'].startswith('Z5II-') and len(wd_st['ap_psk']) == 8 and len(wd_st['url_token']) == 8,
                      'bad AP credentials', wd_st)
            r230.need(wd_st['qr_stage'] == 1, 'expected initial Stage-1 Wi-Fi QR!', wd_st)
            # Verify fallback when 0xA0338AC30=0xDEADBEEF -> clean DCIM (WD_SRC_DCIM=1) or valid 0x4810
            s3_src = wd_st['photo_src']
            r230.need(s3_src in (1, 3) and wd_st['photo_name'] == 'DSC_4024.JPG', 'fallback photo failed', wd_st)

            # Verify RFC 8910 option 0x72 unrestricted in udhcpd.conf
            uconf_qr = h.run_shell('cat /tmp/konestra/udhcpd.conf')
            r230.need('option 0x72 75726e3a696574663a706172616d733a636170706f72743a756e72657374726963746564' in uconf_qr,
                      'missing RFC 8910 option 0x72 unrestricted in 2-stage QR mode!', uconf_qr)

            # Verify FX11 M2F2 decoding (100% backward-compatible + ctrlWM packed)
            m2_words = qmp.words(r230.CTRL_PA + 0x700, 18)
            r230.need(len(m2_words) == 18 and m2_words[0] == 0x3246324D, 'M2F2 magic missing', m2_words[:4])
            fx_wd = fx10_diag.decode_wireless_m2f2(dict(zip(fx10_diag.FULL_FIELDS, m2_words[1:12])))
            r230.need(fx_wd and fx_wd['state_name'] == 'SERVING' and fx_wd['coh_rounds'] == 256 and 'ctrlwm' in fx_wd,
                      'FX11 Phase 1 decode failed', fx_wd)

            # R246 H-1: Enable QR overlay on Stage-1, then simulate phone DHCP lease WITHOUT any button press
            # and verify BOTH qr_stage == 2 AND automatic GUI repaint event posted (qr_repaint_posted >= 1)!
            h.call_cpu0(toggle_qr_overlay_va, 0)
            wd_ov = read_wd_p1(h, wd_va)
            r230.need(wd_ov['qr_overlay_on'] == 1, 'qr_overlay_on did not enable', wd_ov)
            posted_before = wd_ov['qr_repaint_posted']

            h.run_shell('echo "192.168.42.10 aa:bb:cc:dd:ee:ff iPhone" > /tmp/konestra/udhcpd.leases')
            end = time.monotonic() + 10
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                if wd_st['qr_stage'] == 2 and wd_st['ap_client_count'] >= 1 and wd_st['qr_repaint_posted'] > posted_before:
                    break
                time.sleep(0.1)
            r230.need(wd_st['qr_stage'] == 2 and wd_st['ap_client_ip'] == '192.168.42.10' and
                      wd_st['qr_repaint_posted'] > posted_before,
                      'R246 H-1: Stage-1 -> Stage-2 QR auto-flip + auto-repaint did not fire!', wd_st)
            print(
                f'SCENARIO3_MODE_B_AUTOFLIP_OK ap_sec={ap_sec}s ssid={wd_st["ap_ssid"]} '
                f'band={wd_st["ap_band"]}GHz(NO-IR_fallback) ch={wd_st["ap_channel"]} '
                f'qr_stage=1->2 repaint_posted={wd_st["qr_repaint_posted"]} client={wd_st["ap_client_ip"]} token={wd_st["url_token"]}',
                flush=True,
            )

            # R246 M-1: TWO sequential 8,498,925 B HTTP GETs (/photo/full + /photo/download) in the SAME session!
            wt_out = h.run_shell(
                f'/tmp/kpeer_p1 web-token-dual 53317 {wd_st["url_token"]} {len(big_jpg_bytes)} s2',
                timeout=180,
            )
            m_wt = re.search(
                r'KPEER_WEB_DUAL_OK s2 bytes1=(\d+) sha1=([0-9a-f]{64}) usec1=(\d+) '
                r'bytes2=(\d+) sha2=([0-9a-f]{64}) usec2=(\d+)',
                wt_out,
            )
            r230.need(m_wt is not None and
                      int(m_wt.group(1)) == len(big_jpg_bytes) and m_wt.group(2) == big_jpg_sha and
                      int(m_wt.group(4)) == len(big_jpg_bytes) and m_wt.group(5) == big_jpg_sha,
                      'R246 M-1: Mode B dual-GET Safari download SHA-256 mismatch!', wt_out)
            end = time.monotonic() + 30
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                if wd_st['state'] == 6 and wd_st['sessions_ok'] == 2:
                    break
                time.sleep(0.1)
            r230.need(wd_st['state'] == 6 and wd_st['sessions_ok'] == 2 and wd_st['downloads_ok'] == 2,
                      'Mode B dual-GET DONE timeout', wd_st)
            print(
                f'SCENARIO3_MODE_B_DUAL_GET_OK get1_bytes={m_wt.group(1)} ({int(m_wt.group(3))/1e6:.2f}s) '
                f'get2_bytes={m_wt.group(4)} ({int(m_wt.group(6))/1e6:.2f}s) sha256={m_wt.group(2)[:16]}... '
                f'(BOTH 0-byte diff! downloads_ok={wd_st["downloads_ok"]})',
                flush=True,
            )
            summary['scenario3_mode_b_ap_and_qr_flip'] = {
                'sta_miss_to_ap_sec': ap_sec,
                'ap_ssid': wd_st['ap_ssid'],
                'ap_band_after_noir_fallback': wd_st['ap_band'],
                'ap_channel': wd_st['ap_channel'],
                'rfc8910_option_0x72_present': True,
                'qr_stage_flipped_1_to_2': True,
                'qr_repaint_posted_without_keypress': wd_st['qr_repaint_posted'],
                'ap_client_ip': wd_st['ap_client_ip'],
                'get1_full_bytes': int(m_wt.group(1)),
                'get1_full_sha256_match': True,
                'get1_usec': int(m_wt.group(3)),
                'get2_download_bytes': int(m_wt.group(4)),
                'get2_download_sha256_match': True,
                'get2_usec': int(m_wt.group(6)),
                'downloads_ok': wd_st['downloads_ok'],
                'sha256': m_wt.group(2),
                'fx11_ctrlwm': fx_wd['ctrlwm'],
            }

            # ================================================================
            # SCENARIO 4: Optional Legacy Captive Portal (WD_CFG_PORTAL)
            #           DNS (A/AAAA) + captive.apple.com + generate_204 + cna_released Success
            # ================================================================
            h.call_cpu0(cycle_mode_va, 0)  # AUTO -> AP
            h.call_cpu0(cycle_mode_va, 0)  # AP -> PORTAL
            wd_m = read_wd_p1(h, wd_va)
            r230.need(wd_m['cfg_mode'] == 3, 'expected WD_CFG_PORTAL (3)', wd_m)

            h.call_cpu0(toggle_va, 0)
            end = time.monotonic() + 60
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                track_pool0()
                if wd_st['state'] == 5:
                    break
                r230.need(wd_st['state'] != 8, 'Captive Portal entered ERROR', wd_st)
                time.sleep(0.15)
            r230.need(wd_st['state'] == 5 and wd_st['net_mode'] == 4, 'expected KSHM_NET_AP_PORTAL (4)', wd_st)
            uconf_portal = h.run_shell('cat /tmp/konestra/udhcpd.conf')
            r230.need('opt router 192.168.42.1' in uconf_portal and 'opt dns 192.168.42.1' in uconf_portal and
                      'option 0x72' not in uconf_portal, 'portal udhcpd.conf mismatch!', uconf_portal)

            pt_out = h.run_shell('/tmp/kpeer_p1 portal-check 53 80 53317', timeout=30)
            r230.need('KPEER_PORTAL_OK dns_a=1 dns_aaaa=1 cna_pre=1 g204_302=1 rel=1 cna_ok=1 g204_204=1' in pt_out,
                      'Captive Portal check failed!', pt_out)
            # Complete the photo download on the portal session too!
            wt3 = h.run_shell(
                f'/tmp/kpeer_p1 web-token 53317 {wd_st["url_token"]} {len(big_jpg_bytes)} s3',
                timeout=120,
            )
            r230.need(f'KPEER_WEB_TOKEN_OK s3 bytes={len(big_jpg_bytes)} sha256={big_jpg_sha}' in wt3,
                      'Portal photo download failed!', wt3)
            end = time.monotonic() + 30
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                if wd_st['state'] == 6 and wd_st['sessions_ok'] == 3:
                    break
                time.sleep(0.1)
            r230.need(wd_st['state'] == 6 and wd_st['sessions_ok'] == 3, 'Portal DONE timeout', wd_st)
            print('SCENARIO4_CAPTIVE_PORTAL_OK dns_a=1 dns_aaaa=1 cna_pre=1 g204_302=1 rel=1 cna_ok=1 g204_204=1 + 8.5MB OK',
                  flush=True)
            summary['scenario4_captive_portal'] = {
                'net_mode': wd_st['net_mode'],
                'udhcpd_router_and_dns_set': True,
                'udhcpd_option_0x72_omitted': True,
                'dns_a_ok': True,
                'dns_aaaa_empty_noerror': True,
                'ios_cna_pre_release_ok': True,
                'android_generate_204_302_ok': True,
                'cna_release_post_ok': True,
                'ios_cna_post_release_success': True,
                'android_post_release_204': True,
                'photo_download_sha256_match': True,
            }

            # ================================================================
            # SCENARIO 6 (Phase 2 R256): Protect-to-Fly Zero-UI Burst E2E
            #   - 2 distinct multi-MB photos (DSC_4024.JPG 8.5 MB + DSC_4023.JPG 2.5 MB)
            #   - 1 busy-deferred trigger (deferred while busy=1, enqueued once busy=0)
            #   - 1 duplicate Protect trigger (skipped by 256-entry volatile RAM ring, dedup_hits >= 1)
            #   - GET /api/konestra/status updates cleanly (seq=1 -> seq=2)
            #   - 0-byte SHA-256 diff on BOTH photos + ZERO SD photo writes!
            # ================================================================
            # Probe real P0 0x40875EB4(0) safely on live CPU0
            p0_busy_zero = h.call_cpu0(PB_OBJ_BUSY_VA, 0) & 0xFFFFFFFF
            r230.need(p0_busy_zero == 0, 'P0 0x40875EB4(0) unexpected', p0_busy_zero)

            # Stop Scenario 4 Portal cleanly & switch cfg_mode PORTAL(3) -> AUTO(0) -> AP(2)
            h.call_cpu0(stop_va, 0)
            end = time.monotonic() + 20
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                if wd_st['state'] == 0 and wd_st['shm_off'] == 0:
                    break
                time.sleep(0.1)
            r230.need(wd_st['state'] == 0 and wd_st['shm_off'] == 0, 'Scenario 4 stop before Scenario 6 failed', wd_st)

            h.call_cpu0(cycle_mode_va, 0)  # PORTAL(3) -> AUTO(0)
            h.call_cpu0(cycle_mode_va, 0)  # AUTO(0) -> AP(2)
            # Also exercise R257 M-1 toggle cycle PROTECT(1) -> PROTECT_OR_STAR(2) -> OFF(0) -> PROTECT(1)
            h.call_cpu0(cycle_p2f_va, 0)   # 1 -> 2
            h.call_cpu0(cycle_p2f_va, 0)   # 2 -> 0 (OFF)
            time.sleep(0.2)
            wd_off = read_wd_p1(h, wd_va)
            r230.need(wd_off['p2f_mode'] == 0 and wd_off['p2f_queued'] == 0, 'R257 M-1 OFF clear check failed', wd_off)
            h.call_cpu0(cycle_p2f_va, 0)   # 0 -> 1 (PROTECT)
            wd_st = read_wd_p1(h, wd_va)
            r230.need(wd_st['cfg_mode'] == 2 and wd_st['p2f_mode'] == 1, 'P2F_PROTECT arm failed', wd_st)
            seq_base = wd_st['p2f_seq']
            expect_seq1 = seq_base + 1
            expect_seq2 = seq_base + 2

            key1 = (0 << 29) | (105 << 19) | (4024 << 5) | 0
            key2 = (0 << 29) | (105 << 19) | (4023 << 5) | 0

            # 1) Protect Photo #1 (DSC_4024.JPG, 8,498,925 B): 4 Hz poller + 300ms debounce auto-boots AP & serves!
            write_p2f_mock(h, p2f_mock_va, 1, key1, 0, 1, 0, 0, len(big_jpg_bytes),
                           'A:\\DCIM\\105NZ5_2\\DSC_4024.JPG', 'DSC_4024.JPG')
            end = time.monotonic() + 60
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                track_pool0()
                if wd_st['state'] == 5 and wd_st['p2f_seq'] == expect_seq1 and wd_st['photo_name'] == 'DSC_4024.JPG':
                    break
                r230.need(wd_st['state'] != 8, 'Scenario 6 Photo #1 entered ERROR', wd_st)
                time.sleep(0.15)
            r230.need(wd_st['state'] == 5 and wd_st['p2f_seq'] == expect_seq1 and wd_st['photo_name'] == 'DSC_4024.JPG',
                      'Scenario 6 Photo #1 auto-start failed', wd_st)
            p2f_tok = wd_st['url_token']
            r230.need(len(p2f_tok) == 8, 'bad P2F url_token', wd_st)

            # 2) Busy-deferred trigger on Photo #2 (busy=1): MUST defer (p2f_busy_defers >= 1, p2f_queued == 0)!
            write_p2f_mock(h, p2f_mock_va, 1, key2, 1, 1, 0, 0, len(photo2_bytes),
                           'A:\\DCIM\\105NZ5_2\\DSC_4023.JPG', 'DSC_4023.JPG')
            end = time.monotonic() + 10
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                if wd_st['p2f_busy_defers'] >= 2:
                    break
                time.sleep(0.15)
            r230.need(wd_st['p2f_busy_defers'] >= 2 and wd_st['p2f_queued'] == 0,
                      'Scenario 6 busy-deferred trigger was NOT deferred!', wd_st)

            # 3) Clear busy=0 on Photo #2 -> 300 ms debounce -> enqueued into 16-entry FIFO (p2f_queued == 1)!
            write_p2f_mock(h, p2f_mock_va, 1, key2, 0, 1, 0, 0, len(photo2_bytes),
                           'A:\\DCIM\\105NZ5_2\\DSC_4023.JPG', 'DSC_4023.JPG')
            end = time.monotonic() + 10
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                if wd_st['p2f_queued'] == 1:
                    break
                time.sleep(0.15)
            r230.need(wd_st['p2f_queued'] == 1, 'Scenario 6 Photo #2 not enqueued after busy cleared!', wd_st)

            # 4) Duplicate Protect trigger on Photo #1 (scroll back to key1) -> suppressed by inflight/dedup!
            write_p2f_mock(h, p2f_mock_va, 1, key1, 0, 1, 0, 0, len(big_jpg_bytes),
                           'A:\\DCIM\\105NZ5_2\\DSC_4024.JPG', 'DSC_4024.JPG')
            end = time.monotonic() + 10
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                if wd_st['p2f_dedup_hits'] >= 1:
                    break
                time.sleep(0.15)
            r230.need(wd_st['p2f_dedup_hits'] >= 1 and wd_st['p2f_queued'] == 1,
                      'Scenario 6 duplicate trigger was NOT suppressed!', wd_st)
            # Clear mock stimulus now that burst queue + dedup + busy-defer are proven
            write_p2f_mock(h, p2f_mock_va, 0, 0, 0, 0, 0, 0, 0, '', '')

            # Verify FX11 M2F2 P2F telemetry while Photo #2 is queued!
            m2_p2f = qmp.words(r230.CTRL_PA + 0x700, 18)
            fx_p2f_pre = fx10_diag.decode_wireless_m2f2(dict(zip(fx10_diag.FULL_FIELDS, m2_p2f[1:12])))
            r230.need(fx_p2f_pre and 'p2f' in fx_p2f_pre and
                      fx_p2f_pre['p2f']['mode_name'] == 'PROTECT' and
                      fx_p2f_pre['p2f']['queued'] == 1 and
                      fx_p2f_pre['p2f']['dedup_hits'] >= 1,
                      'FX11 Phase 2 P2F telemetry mismatch!', fx_p2f_pre)

            # 5) Download Photo #1 via R257 H-1 auth-gated GET /api/konestra/status (unauth 403 + auth 200) + GET /photo/download!
            p2f1_out = h.run_shell(
                f'/tmp/kpeer_p1 p2f-status-dl 53317 {p2f_tok} {expect_seq1} DSC_4024.JPG {len(big_jpg_bytes)} p2f1',
                timeout=120,
            )
            m_p1 = re.search(
                rf'KPEER_P2F_OK p2f1 seq={expect_seq1} unauth_403=1 bytes=(\d+) sha256=([0-9a-f]{{64}}) usec=(\d+) status=(\{{.*\}})',
                p2f1_out,
            )
            r230.need(m_p1 is not None and int(m_p1.group(1)) == len(big_jpg_bytes) and m_p1.group(2) == big_jpg_sha,
                      'Scenario 6 Photo #1 download/status/403 failed!', p2f1_out)

            # 6) RTOS automatically pops Photo #2 (DSC_4023.JPG, 2.5 MB) with SAME AP & SAME url_token!
            end = time.monotonic() + 40
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                track_pool0()
                if wd_st['state'] == 5 and wd_st['p2f_seq'] == expect_seq2 and wd_st['photo_name'] == 'DSC_4023.JPG':
                    break
                r230.need(wd_st['state'] != 8, 'Scenario 6 Photo #2 entered ERROR', wd_st)
                time.sleep(0.15)
            r230.need(wd_st['state'] == 5 and wd_st['p2f_seq'] == expect_seq2 and wd_st['p2f_sent'] == 1 and
                      wd_st['url_token'] == p2f_tok and wd_st['photo_name'] == 'DSC_4023.JPG',
                      'Scenario 6 Photo #2 auto-stream did not start!', wd_st)

            # 7) Download Photo #2 via auth-gated GET /api/konestra/status (unauth 403 + auth 200) + GET /photo/download!
            p2f2_out = h.run_shell(
                f'/tmp/kpeer_p1 p2f-status-dl 53317 {p2f_tok} {expect_seq2} DSC_4023.JPG {len(photo2_bytes)} p2f2',
                timeout=120,
            )
            m_p2 = re.search(
                rf'KPEER_P2F_OK p2f2 seq={expect_seq2} unauth_403=1 bytes=(\d+) sha256=([0-9a-f]{{64}}) usec=(\d+) status=(\{{.*\}})',
                p2f2_out,
            )
            r230.need(m_p2 is not None and int(m_p2.group(1)) == len(photo2_bytes) and m_p2.group(2) == photo2_sha,
                      'Scenario 6 Photo #2 download/status/403 failed!', p2f2_out)

            end = time.monotonic() + 30
            while time.monotonic() < end:
                wd_st = read_wd_p1(h, wd_va)
                if wd_st['state'] == 6 and wd_st['p2f_sent'] == 2 and wd_st['p2f_queued'] == 0:
                    break
                time.sleep(0.1)
            r230.need(wd_st['state'] == 6 and wd_st['p2f_sent'] == 2 and wd_st['p2f_queued'] == 0,
                      'Scenario 6 burst completion timeout', wd_st)
            m2_p2f_done = qmp.words(r230.CTRL_PA + 0x700, 18)
            fx_p2f_done = fx10_diag.decode_wireless_m2f2(dict(zip(fx10_diag.FULL_FIELDS, m2_p2f_done[1:12])))
            r230.need(fx_p2f_done and fx_p2f_done.get('p2f', {}).get('sent') == 2 and
                      fx_p2f_done['p2f']['queued'] == 0 and fx_p2f_done['p2f']['dedup_hits'] >= 1,
                      'FX11 P2F post-burst decode mismatch', fx_p2f_done)
            print(
                f'SCENARIO6_P2F_BURST_OK photo1={m_p1.group(1)}B(0-diff) photo2={m_p2.group(1)}B(0-diff) '
                f'busy_defers={wd_st["p2f_busy_defers"]} dedup_hits={wd_st["p2f_dedup_hits"]} '
                f'p2f_sent={wd_st["p2f_sent"]} fx11_p2f={fx_p2f_done["p2f"]}',
                flush=True,
            )
            summary['scenario6_p2f_burst'] = {
                'p0_0x40875EB4_zero_safe': True,
                'r257_h1_unauth_status_403': True,
                'r257_m1_off_clear_verified': True,
                'photo1_name': 'DSC_4024.JPG',
                'photo1_bytes': int(m_p1.group(1)),
                'photo1_sha256': m_p1.group(2),
                'photo1_sha256_match': True,
                'photo1_usec': int(m_p1.group(3)),
                'photo1_status_json': json.loads(m_p1.group(4)),
                'photo2_name': 'DSC_4023.JPG',
                'photo2_bytes': int(m_p2.group(1)),
                'photo2_sha256': m_p2.group(2),
                'photo2_sha256_match': True,
                'photo2_usec': int(m_p2.group(3)),
                'photo2_status_json': json.loads(m_p2.group(4)),
                'busy_defers': wd_st['p2f_busy_defers'],
                'dedup_hits': wd_st['p2f_dedup_hits'],
                'p2f_sent': wd_st['p2f_sent'],
                'p2f_queued_final': wd_st['p2f_queued'],
                'same_ap_token_reused': True,
                'fx11_p2f_pre': fx_p2f_pre['p2f'],
                'fx11_p2f_done': fx_p2f_done['p2f'],
            }

            # ================================================================
            # SCENARIO 5: WD_01b Resident-kboot Standby/Wake (shm_pinned == 0)
            #           + Clean NET_DOWN Teardown + Pool0 > 7.5 MiB + Port.fault == 0
            # ================================================================
            alias_va = h.read_u64(port_va + slim['alias'])
            alias_pa = qmp.gva2gpa(alias_va)
            r230.need(h.read_u32s(alias_pa, 1)[0] == ctrl_words[0], 'bad alias_pa')
            wd_pre = read_wd_p1(h, wd_va)
            r230.need(wd_pre['shm_off'] != 0 and wd_pre['kboot_pid'] > 0, 'kboot not resident before WD_01b!', wd_pre)
            freed_before = wd_pre['shm_freed']
            tptr0 = h.read_u64(alias_pa + 0x680)
            fptr0 = h.read_u64(alias_pa + 0x6B0)
            uptr0 = h.read_u64(alias_pa + 0x768)
            r230.need(tptr0 != 0 and fptr0 != 0 and uptr0 != 0, 'routes not armed')

            h.qwrite(alias_pa + 0x6CC, struct.pack('<I', 1))
            h.qwrite(alias_pa + 0x6A8, struct.pack('<I', 1))
            for slot_off in (0x680, 0x6B0, 0x6B8, 0x748, 0x760, 0x768):
                h.qwrite(alias_pa + slot_off, struct.pack('<Q', 0))
            time.sleep(2.0)

            wd_sb = read_wd_p1(h, wd_va)
            r230.need(h.read_u32s(alias_pa + 0x6A8, 1)[0] == 1, 'WD_01b retired early!')
            r230.need(wd_sb['shm_off'] == 0 and wd_sb['kboot_pid'] == 0 and
                      wd_sb['net_down_ok'] == 1 and
                      wd_sb['wm_off_ok'] == 0 and wd_sb['radio_owner'] == 0 and
                      wd_sb['shm_freed'] == freed_before + 1 and wd_sb['shm_pinned'] == 0,
                      'WD_01b / NET_DOWN / C-1 teardown check failed!', wd_sb)

            # Wake camera -> verify routes restored!
            h.qwrite(alias_pa + 0x6CC, struct.pack('<I', 0))
            end = time.monotonic() + 8
            woke_ok = False
            while time.monotonic() < end:
                if (h.read_u32s(alias_pa + 0x6A8, 1)[0] == 0 and
                    h.read_u64(alias_pa + 0x680) == tptr0 and
                    h.read_u64(alias_pa + 0x6B0) == fptr0 and
                    h.read_u64(alias_pa + 0x768) == uptr0):
                    woke_ok = True
                    break
                time.sleep(0.1)
            r230.need(woke_ok, 'WD_01b wake recovery failed!')

            pool0_after = track_pool0()
            tw_after = qmp.words(r230.CTRL_PA + 0x100, 16)
            r230.need(pool0_min > r230.POOL0_FLOOR and pool0_after > r230.POOL0_FLOOR,
                      'Pool0 dropped below 7.5 MiB!', pool0_min, pool0_after)
            r230.need(len(tw_after) == 16 and tw_after[9] == 0, 'Port.fault != 0!', tw_after)

            time.sleep(0.5)
            post = h.run_shell(
                'echo LAMAIN=$(pidof LaMainApp); '
                'echo KONESTRA_EXISTS=$(test -e /tmp/konestra && echo 1 || echo 0); '
                'echo DAEMON_CNT=$(ps | grep -E "[k]boot|[s]endd|[h]ostapd|[u]dhcpd|[w]pa_supplicant" | wc -l); '
                'echo ZOMBIE_CNT=$(ps | awk \'$4=="Z" || $3=="Z"{c++} END{print c+0}\')'
            )
            r230.need(f'LAMAIN={lamain_pid}' in post, 'LaMainApp PID changed!', post)
            r230.need('KONESTRA_EXISTS=0' in post, '/tmp/konestra leaked!', post)
            r230.need('DAEMON_CNT=0' in post, 'wireless daemons leaked!', post)
            r230.need('ZOMBIE_CNT=0' in post, 'zombies leaked!', post)

            # ================================================================
            # SCENARIO 7 (Round 3 R265): Single-Shot Auto-Teardown (P2F=OFF)
            #   + Stale Telemetry Clear + wd_qr_ok_action Stage Flip
            #   Proves 59_ [P0-2] Defect 1: single-shot DONE immediately tears
            #   down kboot/sendd/hostapd & frees 256 KiB share_mem WITHOUT Stop!
            # ================================================================
            h.call_cpu0(cycle_p2f_va, 0)  # PROTECT(1) -> PROTECT_OR_STAR(2)
            h.call_cpu0(cycle_p2f_va, 0)  # PROTECT_OR_STAR(2) -> OFF(0)
            wd_r3 = read_wd_p1(h, wd_va)
            r230.need(wd_r3['p2f_mode'] == 0 and wd_r3['cfg_mode'] == 2,
                      'Scenario 7 expected p2f_mode=0 & cfg_mode=2 (AP)', wd_r3)
            freed_before_r3 = wd_r3['shm_freed']
            sessions_before_r3 = wd_r3['sessions_ok']

            h.call_cpu0(toggle_va, 0)
            end = time.monotonic() + 60
            while time.monotonic() < end:
                wd_r3 = read_wd_p1(h, wd_va)
                track_pool0()
                if wd_r3['state'] == 5 and wd_r3['net_mode'] == 3:
                    break
                r230.need(wd_r3['state'] != 8, 'Scenario 7 AP entered ERROR', wd_r3)
                time.sleep(0.15)
            r230.need(wd_r3['state'] == 5 and wd_r3['net_mode'] == 3 and wd_r3['qr_stage'] == 1,
                      'Scenario 7 single-shot AP start failed', wd_r3)

            # Verify wd_qr_ok_action (Row 6 OK): open modal -> flip Stage 1->2 -> flip 2->1 -> clear
            r230.need(wd_r3['qr_overlay_on'] == 0, 'expected qr_overlay_on=0 before OK', wd_r3)
            h.call_cpu0(qr_ok_action_va, 0)
            wd_r3 = read_wd_p1(h, wd_va)
            r230.need(wd_r3['qr_overlay_on'] == 1 and wd_r3['qr_stage'] == 1,
                      'wd_qr_ok_action 1st OK did not open Stage 1', wd_r3)
            h.call_cpu0(qr_ok_action_va, 0)
            wd_r3 = read_wd_p1(h, wd_va)
            r230.need(wd_r3['qr_overlay_on'] == 1 and wd_r3['qr_stage'] == 2,
                      'wd_qr_ok_action 2nd OK did not flip Stage 1->2', wd_r3)
            h.call_cpu0(qr_ok_action_va, 0)
            wd_r3 = read_wd_p1(h, wd_va)
            r230.need(wd_r3['qr_overlay_on'] == 1 and wd_r3['qr_stage'] == 1,
                      'wd_qr_ok_action 3rd OK did not flip Stage 2->1', wd_r3)
            h.call_cpu0(clear_qr_overlay_va, 0)
            wd_r3 = read_wd_p1(h, wd_va)
            r230.need(wd_r3['qr_overlay_on'] == 0, 'wd_clear_qr_overlay failed', wd_r3)

            # Complete ONE single-shot 8.5 MB download WITHOUT calling stop_va!
            wt_r3 = h.run_shell(
                f'/tmp/kpeer_p1 web-token 53317 {wd_r3["url_token"]} {len(big_jpg_bytes)} r3_ss',
                timeout=120,
            )
            r230.need(f'KPEER_WEB_TOKEN_OK r3_ss bytes={len(big_jpg_bytes)} sha256={big_jpg_sha}' in wt_r3,
                      'Scenario 7 single-shot download SHA-256 mismatch!', wt_r3)

            # Assert automatic single-shot teardown (NO stop_va called!)
            end = time.monotonic() + 25
            while time.monotonic() < end:
                wd_r3 = read_wd_p1(h, wd_va)
                track_pool0()
                if (wd_r3['state'] == 6 and wd_r3['active'] == 0 and
                    wd_r3['shm_off'] == 0 and wd_r3['kboot_pid'] == 0):
                    break
                time.sleep(0.15)
            r230.need(wd_r3['state'] == 6 and wd_r3['active'] == 0 and
                      wd_r3['shm_off'] == 0 and wd_r3['kboot_pid'] == 0 and
                      wd_r3['sessions_ok'] == sessions_before_r3 + 1 and
                      wd_r3['bytes_sent'] == len(big_jpg_bytes) and
                      wd_r3['shm_freed'] == freed_before_r3 + 1 and
                      wd_r3['shm_pinned'] == 0 and wd_r3['net_down_ok'] == 1 and
                      wd_r3['qr_overlay_on'] == 0 and wd_r3['wifi_state'] == 0 and
                      wd_r3['wlan_ip'] == 0 and wd_r3['serve_port'] == 0 and
                      wd_r3['gw_ip'] == '',
                      'Scenario 7 R265 single-shot auto-teardown / stale telemetry clear FAILED!', wd_r3)

            time.sleep(1.5)
            post_r3 = h.run_shell(
                'echo LAMAIN=$(pidof LaMainApp); '
                'echo KONESTRA_EXISTS=$(test -e /tmp/konestra && echo 1 || echo 0); '
                'echo DAEMON_CNT=$(ps | grep -E "[k]boot|[s]endd|[h]ostapd|[u]dhcpd|[w]pa_supplicant" | wc -l); '
                'echo ZOMBIE_CNT=$(ps | awk \'$4=="Z" || $3=="Z"{c++} END{print c+0}\'); '
                'ps | awk \'$4=="Z" || $3=="Z"{print "ZOMBIE_LINE:" $0}\''
            )
            r230.need(f'LAMAIN={lamain_pid}' in post_r3, 'Scenario 7 LaMainApp PID changed!', post_r3)
            r230.need('KONESTRA_EXISTS=0' in post_r3, 'Scenario 7 /tmp/konestra leaked!', post_r3)
            r230.need('DAEMON_CNT=0' in post_r3, 'Scenario 7 daemons leaked after single-shot DONE!', post_r3)
            r230.need('ZOMBIE_CNT=0' in post_r3, 'Scenario 7 zombies leaked!', post_r3)
            pool0_after = track_pool0()
            tw_after = qmp.words(r230.CTRL_PA + 0x100, 16)
            r230.need(pool0_min > r230.POOL0_FLOOR and pool0_after > r230.POOL0_FLOOR,
                      'Scenario 7 Pool0 dropped below 7.5 MiB!', pool0_min, pool0_after)
            r230.need(len(tw_after) == 16 and tw_after[9] == 0, 'Scenario 7 Port.fault != 0!', tw_after)
            print(
                f'SCENARIO7_R265_SINGLESHOT_AUTOTEARDOWN_OK active=0 shm_off=0 kboot_pid=0 '
                f'wlan_ip=0 wifi_state=0 daemons=0 tmp_konestra=0 shm_freed={wd_r3["shm_freed"]} '
                f'qr_ok_flip=1->2->1 pool0_after={pool0_after:,} B',
                flush=True,
            )
            summary['scenario7_r265_singleshot_autoteardown'] = {
                'p2f_mode': 0,
                'qr_ok_action_open_flip_clear_ok': True,
                'single_shot_download_sha256_match': True,
                'auto_teardown_without_stop_ok': True,
                'active_after_done': wd_r3['active'],
                'shm_off_after_done': wd_r3['shm_off'],
                'kboot_pid_after_done': wd_r3['kboot_pid'],
                'shm_freed_total': wd_r3['shm_freed'],
                'shm_pinned': wd_r3['shm_pinned'],
                'stale_wlan_ip_cleared': wd_r3['wlan_ip'] == 0,
                'stale_wifi_state_cleared': wd_r3['wifi_state'] == 0,
                'stale_serve_port_cleared': wd_r3['serve_port'] == 0,
                'daemons_remaining': 0,
                'tmp_konestra_removed': True,
                'zombies': 0,
            }
            restore_qemu_wifi_shims(h)

            summary['scenario5_wd01b_netdown_and_health'] = {
                'resident_kboot_pid_before': wd_pre['kboot_pid'],
                'net_down_ok': wd_sb['net_down_ok'],
                'shm_freed': wd_sb['shm_freed'],
                'shm_pinned': wd_sb['shm_pinned'],
                'wake_routes_restored': True,
                'lamain_pid_preserved': lamain_pid,
                'tmp_konestra_removed': True,
                'daemons_remaining': 0,
                'zombies': 0,
                'pool0_boot_bytes': pool0_boot,
                'pool0_min_bytes': pool0_min,
                'pool0_after_bytes': pool0_after,
                'pool0_margin_above_7_5mib': pool0_min - r230.POOL0_FLOOR,
                'port_fault': tw_after[9],
            }
            sd_sha_after_pre_exit = r230.sha256_bytes(sd_path.read_bytes())
            sd_writes_verified = 0 if (sd_sha_after_pre_exit == sd_sha_before) else 1
            r230.need(sd_writes_verified == 0,
                      'SD CARD IMAGE MODIFIED! Absolute read-only red line violated!',
                      sd_sha_before, sd_sha_after_pre_exit)
            summary['verdict'] = 'PASS'
            summary['sd_readonly_zero_writes_verified'] = True
            summary['sd_image_sha256'] = sd_sha_before
            (WBUILD / 'phase2_qemu_e2e_summary.json').write_text(
                json.dumps(summary, indent=2, sort_keys=True) + '\n', encoding='utf-8'
            )
            print(
                f'PHASE2_ROUND3_QEMU_E2E_ALL_7_SCENARIOS_PASS '
                f'sessions=6 p2f_sent=2 sd_writes={sd_writes_verified} net_down_ok=1 shm_pinned=0 zombies=0 '
                f'pool0_min={pool0_min:,} B (floor={r230.POOL0_FLOOR:,} B) fault={tw_after[9]}',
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


if __name__ == '__main__':
    run_phase1_e2e()
