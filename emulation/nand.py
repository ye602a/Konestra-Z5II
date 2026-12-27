"""Private adapter to the pinned emulator's factory-empty NAND test fixture.

The upstream fixture needs the optional body MCU ROM and a loopback TCP stub.
Only change the fixture's QEMU launch and debugger transport. The measured
cold boot uses a separate, uninstrumented process with no debugger attached.
"""
import contextlib
import io
import json
import socket
import subprocess
import sys
import time
from types import SimpleNamespace
from build import ensure, sha


def prepare(tmp, binary, paths, fds, *, abstract=False):
    import nand_provision as fixture
    nand = tmp / "virtual.nand"
    endpoint = str(tmp / "nand.sock")
    processes = []

    class Local(fixture.Rsp):
        def __init__(self, ignored):
            self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            self.s.settimeout(60)
            deadline = time.monotonic() + 15
            while True:
                try:
                    self.s.connect("\0"+endpoint if abstract else endpoint)
                    break
                except OSError:
                    if time.monotonic() > deadline or processes[-1].poll() is not None:
                        raise RuntimeError("NAND fixture unavailable")
                    time.sleep(.05)
            self.buf = b""

    def start(command, **kwargs):
        ensure(command[0] == str(binary) and command.count("-machine") == 1, "unexpected fixture")
        i = command.index("-machine")+1
        ensure("mcu-image=virtual" in command[i], "bad fixture MCU option")
        command[i] = command[i].replace("mcu-image=virtual", "mcu-peer=on,snor-user-save=off")
        command[command.index("-gdb")+1] = "unix:" + endpoint + ",server=on,wait=off" + (",abstract=on" if abstract else "")
        proc = subprocess.Popen(command, pass_fds=fds, cwd=tmp, **kwargs)
        processes.append(proc)
        return proc

    # Supply only the verified anonymous images. All sidecar files and the
    # emulator's mutable NAND are removed with this single guest's directory.
    argv = ["nand", "--qemu", str(binary), "--eg", paths["stock"], "--loader", paths["loader"],
            "--mcu-image", "virtual", "--snor-user", paths["snor"], "--li", paths["li"],
            "--nand", str(nand)]
    before = fixture.Rsp, fixture.subprocess, sys.argv
    try:
        fixture.Rsp = Local
        fixture.subprocess = SimpleNamespace(Popen=start)
        sys.argv = argv
        with contextlib.redirect_stdout(io.StringIO()):
            fixture.main()
    finally:
        fixture.Rsp, fixture.subprocess, sys.argv = before
        for proc in processes:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
    record = json.loads((tmp / "virtual.nand.json").read_text())
    ensure(nand.stat().st_size == 138412032 and sha(nand.read_bytes()) == record["nand_sha256"],
           "virtual NAND readback")
    print("QEMU NAND fixture passed unit-0 readback,", record["units"], "LI units", flush=True)
    return nand, record["units"]
