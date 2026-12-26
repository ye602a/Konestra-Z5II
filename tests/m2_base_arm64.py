# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Q4. Run the patched branches with an isolated ARM64 in-memory VFS and RAM."""
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from m1_arm64 import Uc, UC_ARCH_ARM64, UC_MODE_ARM, PC, LR, SP, X0, pack, require

ROOT = Path(__file__).resolve().parents[1]


def run():
    build = ROOT / "build/m2-base/qemu"
    recipe = json.loads((build / "recipe.json").read_bytes())
    eg = pack.load_stock_eg(Path(os.environ["Z5II_P0"]))
    image = pack.materialize(eg, (build / "loader.fragment").read_bytes(), recipe, "m2-base")
    vm = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    vm.mem_map(pack.EG_BASE_VA, (len(image)+4095) & ~4095)
    vm.mem_write(pack.EG_BASE_VA, image)
    vm.mem_map(0x20000000, 0x500000)
    with tempfile.TemporaryDirectory() as work:
        path = Path(work)
        link = path / "test.ld"
        link.write_text("""ENTRY(exercise)
SECTIONS {
 . = 0x20000000;
 .text : { *(.text*) }
 .rodata : { *(.rodata*) }
 .data : { *(.data*) }
 .bss : { *(.bss*) }
 ASSERT(. < 0x20400000, "test too large")
}
""")
        exe = path / "test.elf"
        subprocess.run(["clang", "-fuse-ld=lld", "-nostdlib", "--target=aarch64-none-elf", "-O2", "-ffreestanding",
                        "-fno-builtin", "-mgeneral-regs-only", "-DARM_TEST", "-Iport-z5ii",
                        "tests/m2_base_guard.c", "port-z5ii/z5_safe_format_vnvm.c",
                        "-Wl,-T,"+str(link), "-o", exe], cwd=ROOT, check=True)
        subprocess.run(["llvm-objcopy", "-O", "binary", exe, path / "test.bin"], check=True)
        vm.mem_write(0x20000000, (path / "test.bin").read_bytes())
        symbols = {line.split()[2]: int(line.split()[0], 16) for line in
                   subprocess.check_output(["llvm-nm", "--defined-only", exe], text=True).splitlines()}
    stack, end = 0x204ff000, 0x204ffff0
    ctrl = pack.CONTROL_PAGE_VA

    def start(site, args, until=end):
        vm.reg_write(SP, stack)
        vm.reg_write(LR, end)
        for i, value in enumerate(args):
            vm.reg_write(X0+i, value)
        vm.emu_start(site, until, timeout=30000000)
        require(vm.reg_read(PC) == until, "timeout or incorrect continuation")
        return vm.reg_read(X0) & 0xffffffff

    status = start(symbols["exercise"], [])
    require(not status, f"ARM64 guard exercise failed at line {status}")
    for op, (name, site, _) in enumerate(pack.m2_sites.guards()):
        args = [ord("A") if op < 2 else 0x4f, symbols["source"], 16, 33, 44, 55, 66, 77]
        if op in (4, 5):
            args[1] = symbols["desc"]
            vm.mem_write(args[1], struct.pack("<QI", symbols["dest" if op == 4 else "source"], 16))
        if op == 3:
            args[1] = symbols["dest"]
        for gate, callback, passthrough in ((0, 0, True), (46, symbols["route"], True),
                                             (42, symbols["route"], True), (42, symbols["route"], False)):
            vm.mem_write(ctrl+4, struct.pack("<I", gate))
            vm.mem_write(ctrl+0x6b0, struct.pack("<Q", callback))
            inputs = args.copy()
            if passthrough:
                if gate == 42:
                    inputs[0] = ord("B") if op < 2 else 8
                start(site, inputs, site+4)
                require([vm.reg_read(X0+i) for i in range(8)] == inputs, name+" arguments")
                require(vm.reg_read(LR) == end, name+" LR")
            else:
                require(start(site, inputs) == int(op >= 2), name+" return code")
                require(vm.reg_read(SP) == stack, name+" stack")
    print("PASS Q4 ARM64: 7 sites x 4 paths, 10 blocks, A/B recovery, both format commands")


if __name__ == "__main__":
    run()
