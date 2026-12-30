#!/usr/bin/env python3
"""Clean-room Route 1 Phase 1 deterministic build & +0U cmp=0 verifier."""
import base64
import gzip
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WBUILD = ROOT / 'build' / 'wireless'
PBUILD = ROOT / 'build' / 'v051-wave1-dev' / 'phase1'
PBUILD_QEMU = ROOT / 'build' / 'v051-wave1-dev' / 'phase1_qemu'

ZPLUGIN_EXPECT = '4856f74ce9f45afb38c952bc7455675a86cd3a9237ac006b29c70a69cdac954a'
BOOT_EXPECT = '992b905625af5e7e64844c5b6ef7fd6af1a734ad41977f2bfbe5e3522dea82d5'

# Forbidden ctrlWM write/trylock/list addresses that MUST NEVER appear in real-HW P_D6280B.BIN!
FORBIDDEN_CTRLWM_VAS = (
    0x40D0EDC8, 0x40D0EF40, 0x40D0EF78,
    0x40D10D88, 0x40D10DD4, 0x40D10E20,
    0x40D3191C, 0x40C7B6DC,
)

sys.path.insert(0, str(ROOT / 'wireless'))
import run_r230_qemu_e2e as r230


def sha256_file(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def verify_real_hw_port_clean(port_path: Path):
    blob = port_path.read_bytes()
    if not (b'WDLOOP.FLG' not in blob):
        raise AssertionError('REAL-HW P_D6280B.BIN MUST NOT contain WDLOOP.FLG!')
    import struct
    for va in FORBIDDEN_CTRLWM_VAS:
        pat = struct.pack('<I', va)
        if not (pat not in blob):
            raise AssertionError(f'REAL-HW P_D6280B.BIN contains forbidden ctrlWM VA {va:#x}!')
    print(f'  REAL-HW binary audit OK: zero WDLOOP.FLG, zero ctrlWM mutation VAs ({len(blob):,} B)', flush=True)


def main():
    P0 = Path(os.environ["Z5II_P0"])
    LI = Path(os.environ["LI"])
    WBUILD.mkdir(parents=True, exist_ok=True)
    pydeps = str(ROOT / 'build' / '_pydeps')
    env = dict(os.environ)
    env.pop('Z5_WD_QEMU_LOOPBACK', None)
    env['PYTHONPATH'] = pydeps + (os.pathsep + env['PYTHONPATH'] if env.get('PYTHONPATH') else '')
    env['Z5II_P0'] = str(P0)

    # 1. Build Phase 1 konestra-sendd (host ASan + arm64 camera ABI)
    print('[1/6] Building konestra-sendd (host-san + arm64)...', flush=True)
    subprocess.run(['make', '-C', str(ROOT / 'wireless' / 'sendd'), 'all'], check=True)
    sendd_arm64 = WBUILD / 'konestra-sendd-arm64'
    dyn = subprocess.check_output(['aarch64-linux-gnu-readelf', '-W', '-d', str(sendd_arm64)], text=True)
    needed = re.findall(r'\(NEEDED\).*?\[(.*?)\]', dyn)
    if not (set(needed) <= {'libssl.so.1.1', 'libcrypto.so.1.1', 'libc.so.6', 'ld-linux-aarch64.so.1'}):
        raise AssertionError(needed)
    if not ('RPATH' not in dyn and 'RUNPATH' not in dyn):
        raise AssertionError(dyn)
    print(f'  konestra-sendd-arm64: {sendd_arm64.stat().st_size:,} B sha256={sha256_file(sendd_arm64)}', flush=True)

    # 2. Build kboot (host ASan + arm64 linked against stock LI libc.so.6) + KBOOT.SH
    print('[2/6] Building kboot (host-asan + arm64 + KBOOT.SH)...', flush=True)
    subprocess.run([
        'gcc-13', '-std=c11', '-Wall', '-Wextra', '-Werror', '-O1', '-g',
        '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
        str(ROOT / 'wireless' / 'kboot.c'), '-o', str(WBUILD / 'kboot-host-asan'),
    ], check=True)

    cpio = r230.extract_li_initrd(LI.read_bytes())
    with tempfile.TemporaryDirectory(prefix='kboot_arm64_') as td:
        work = Path(td)
        libs = ['libc.so.6', 'ld-linux-aarch64.so.1']
        for name in libs:
            (work / name).write_bytes(r230.resolve_cpio(cpio, '/lib/' + name))
        kboot_out = WBUILD / 'kboot-aarch64'
        subprocess.run([
            'aarch64-linux-gnu-gcc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-Os',
            '-fstack-protector-strong', '-fPIE', '-pie', '-mcpu=cortex-a53', '-mno-outline-atomics',
            '-nodefaultlibs', '-Wl,-z,relro,-z,now,-z,noexecstack,--as-needed,-rpath-link,' + str(work),
            str(ROOT / 'wireless' / 'kboot.c'), *[str(work / n) for n in libs],
            '-lgcc', '-s', '-o', str(kboot_out),
        ], check=True)
        dyn = subprocess.check_output(['aarch64-linux-gnu-readelf', '-W', '-d', str(kboot_out)], text=True)
        needed = re.findall(r'\(NEEDED\).*?\[(.*?)\]', dyn)
        if not (set(needed) <= set(libs) and 'libc.so.6' in needed and 'RPATH' not in dyn and 'RUNPATH' not in dyn):
            raise AssertionError(needed)
        vers = subprocess.check_output(['aarch64-linux-gnu-readelf', '-W', '-V', str(kboot_out)], text=True)
        if not ('GLIBC_2.3' not in vers):
            raise AssertionError(vers)
        blob = kboot_out.read_bytes()
        b64 = base64.b64encode(gzip.compress(blob, compresslevel=9, mtime=0)).decode('ascii')
        ksh = (
            f'sh eval "mkdir -p /tmp/konestra && echo {b64} | base64 -d | gzip -d > /tmp/konestra/kboot.$$ '
            f'&& chmod 700 /tmp/konestra/kboot.$$ && mv -f /tmp/konestra/kboot.$$ /tmp/konestra/kboot '
            f'&& /tmp/konestra/kboot 0x00000000" </dev/null >/dev/null 2>&1 &\n'
        ).encode('ascii')
        (WBUILD / 'KBOOT.SH').write_bytes(ksh)
        print(f'  kboot-aarch64: {len(blob):,} B sha256={hashlib.sha256(blob).hexdigest()}', flush=True)
        print(f'  KBOOT.SH:      {len(ksh):,} B sha256={hashlib.sha256(ksh).hexdigest()}', flush=True)

    if sys.argv[1:]==["--wireless-only"]:
        return

    # 3. Build REAL-HW Production v051-wave1-dev Pure-SD Port (ZERO WDLOOP.FLG, ZERO ctrlWM writes!)
    print('[3/6] Building REAL-HW Production v051-wave1-dev Pure-SD Port...', flush=True)
    if PBUILD.exists():
        shutil.rmtree(PBUILD)
    subprocess.run([
        sys.executable, '-B', str(ROOT / 'host' / 'build.py'),
        '--p0', str(P0), '--profile', 'v051-wave1-dev', '--light-stacks', '--out', str(PBUILD),
    ], env=env, check=True)
    p_path = PBUILD / 'FENESTRA' / 'PORTS' / 'P_D6280B.BIN'
    verify_real_hw_port_clean(p_path)

    # 4. Build zplugin & assert STRICT +0U cmp=0 vs 47_/50_/56_!
    print('[4/6] Verifying +0U NOR zplugin & BOOT.BIN cmp=0...', flush=True)
    zplug = PBUILD / 'v051-wave1-dev.zplugin'
    subprocess.run([
        sys.executable, '-B', str(ROOT / 'host' / 'build_m1_zplugin.py'),
        '--p0', str(P0), '--profile', 'v051-wave1-dev', '--build', str(PBUILD), '--out', str(zplug),
    ], env=env, check=True)
    z_sha = sha256_file(zplug)
    b_sha = sha256_file(PBUILD / 'FENESTRA' / 'BOOT.BIN')
    p_sha = sha256_file(p_path)
    print(f'  zplugin:            {zplug.stat().st_size:,} B sha256={z_sha} (cmp=0: {z_sha == ZPLUGIN_EXPECT})', flush=True)
    print(f'  BOOT.BIN:           {(PBUILD / "FENESTRA/BOOT.BIN").stat().st_size:,} B sha256={b_sha} (cmp=0: {b_sha == BOOT_EXPECT})', flush=True)
    print(f'  P_D6280B.BIN (HW):  {p_path.stat().st_size:,} B sha256={p_sha}', flush=True)
    if not (z_sha == ZPLUGIN_EXPECT):
        raise AssertionError(f'zplugin drift! {z_sha} != {ZPLUGIN_EXPECT}')
    if not (b_sha == BOOT_EXPECT):
        raise AssertionError(f'BOOT.BIN drift! {b_sha} != {BOOT_EXPECT}')

    # 5. Unicorn ARM64 bounded ldaxr/stlxr verification on REAL-HW Production Port
    print('[5/6] Running Unicorn ARM64 v050_arm64.py verification (REAL-HW Port)...', flush=True)
    if pydeps not in sys.path:
        sys.path.insert(0, pydeps)
    sys.path.insert(0, str(ROOT / 'tests'))
    import v050_arm64
    p0_eg = P0.read_bytes()[0x160000 : 0x160000 + 79915381]
    with tempfile.TemporaryDirectory(prefix='v050_uc_') as td:
        link_root = Path(td)
        os.symlink(PBUILD, link_root / 'v051-wave1-dev')
        v050_arm64.trial(link_root, p0_eg, 'v051-wave1-dev')

    # 6. Build QEMU-ONLY E2E Test Port (-DZ5_WD_QEMU_LOOPBACK=1 -> P_D6280B_QEMU.BIN, NEVER packaged!)
    print('[6/6] Building QEMU-ONLY E2E Port (P_D6280B_QEMU.BIN, -DZ5_WD_QEMU_LOOPBACK=1)...', flush=True)
    if PBUILD_QEMU.exists():
        shutil.rmtree(PBUILD_QEMU)
    qenv = dict(env)
    qenv['Z5_WD_QEMU_LOOPBACK'] = '1'
    subprocess.run([
        sys.executable, '-B', str(ROOT / 'host' / 'build.py'),
        '--p0', str(P0), '--profile', 'v051-wave1-dev', '--light-stacks', '--out', str(PBUILD_QEMU),
    ], env=qenv, check=True)
    qzplug = PBUILD_QEMU / 'v051-wave1-dev.zplugin'
    subprocess.run([
        sys.executable, '-B', str(ROOT / 'host' / 'build_m1_zplugin.py'),
        '--p0', str(P0), '--profile', 'v051-wave1-dev', '--build', str(PBUILD_QEMU), '--out', str(qzplug),
    ], env=qenv, check=True)
    if not (sha256_file(qzplug) == ZPLUGIN_EXPECT):
        raise AssertionError('QEMU build zplugin drift!')
    if not (sha256_file(PBUILD_QEMU / 'FENESTRA' / 'BOOT.BIN') == BOOT_EXPECT):
        raise AssertionError('QEMU build BOOT.BIN drift!')
    qp_src = PBUILD_QEMU / 'FENESTRA' / 'PORTS' / 'P_D6280B.BIN'
    qp_dst = PBUILD_QEMU / 'FENESTRA' / 'PORTS' / 'P_D6280B_QEMU.BIN'
    shutil.copyfile(qp_src, qp_dst)
    qp_sha = sha256_file(qp_dst)
    print(f'  P_D6280B_QEMU.BIN:  {qp_dst.stat().st_size:,} B sha256={qp_sha}', flush=True)
    print('PHASE1_BUILD_AND_CMP0_ALL_OK', flush=True)


if __name__ == '__main__':
    main()
