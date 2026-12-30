#!/usr/bin/env python3
"""Read-only Windows WPD diagnostics for Z5II operation 0x94F0.

FX10 and FX11 retain their existing 4,096-byte v1 envelope. Use --m5a1 for
the M5-A scalar projection, or --raw-file for offline M5A1, FX10 and raw
control-page dumps. --demo needs no WPD bridge. Live reads use a locally
compiled Z5iiPtpBridge.exe and return non-zero on invalid data or transport errors.
"""
from __future__ import annotations

import argparse
import base64
import json
import os
import pathlib
import re
import struct
import subprocess
import sys
import threading
import time

M5A1_PARAM = 0x4D354131
M5A1_HEADER = ("magic abi length build epoch_gate accepted live profile proof cancel intent "
               "reason stop_timeout stop_started").split()
M5A1_DIAG = ("phase cold hs blocked rx1 tx5 rx5 native irq close_us drain_us stop_us copy_us cold_us "
             "wait_us restores commits rejected veh_drops fi_drops dm_drops test ring driver owner stale "
             "conflict wolf seen_a seen_b reset dma flushed last_fault last_hs timeouts isr_seq tx_args "
             "tx_sent completed image_crc model_crc release_irq writes hs_epoch release_tick rx1_tick "
             "tx5_tick rx5_tick").split()
M5A1_LIVE = "reset ready wr rd a02813728 drv_free max_gate_us".split()
FX10_PTP_OPCODE = 0x94F0
FX10_PTP_PARAM1 = 0x46583130  # ASCII 'FX10'
FX10_FULL_PARAM = 0x46583131  # opt in, same 4096-byte FX10 v1 envelope
FULL_FIELDS = ("features", "errors", "phase", "lang_flag", "lang_ok", "icon_ok",
               "saves", "commit", "format_calls", "format_last_rc", "format_last_step")
POWER_FIELDS = ("valid", "battery_status", "usb_charge_state", "ac_power", "prop_4f00", "prop_5a00")
FX10_MAGIC = b"FX10"
FX10_WIRE_SIZE = 4096
BRIDGE_TIMEOUT = 10.0

TRACE_MAGIC = 0x5135535A  # 'ZS5Q'
MENU_MAGIC = 0x35554946   # 'FIU5'

BOOT_STATE_NAMES = {
    0: "NONE",
    1: "LOADING",
    2: "SKIPPED",
    3: "HANDED_OFF",
    4: "WORKER_RETURNED",
}

BOOT_STAGE_NAMES = {
    0: "NONE",
    1: "LOADER_READ",
    2: "CORE_ENTERED",
    3: "PORT_READ",
    4: "PORT_VALIDATE",
    5: "PORT_COPY",
    6: "PORT_INSTALL",
    7: "PORT_ATTACH",
    8: "COMPLETE",
    9: "ATTACH_DEFERRED",
}

BOOT_GATE_BITS = (
    (1 << 0, "AFTER"),
    (1 << 1, "ATTACHED"),
    (1 << 2, "ABORT"),
    (1 << 3, "READY"),
    (1 << 4, "COMMITTING"),
    (1 << 5, "COMMITTED"),
    (1 << 6, "ROLLBACK_FAILED"),
    (1 << 7, "COMMIT_UNCERTAIN"),
    (1 << 8, "BARRIER_EXPIRED"),
)

FX10_FLAG_BITS = (
    (1 << 0, "control_page_mapped"),
    (1 << 1, "changed_during_snapshot"),
    (1 << 2, "pool0_valid"),
    (1 << 3, "slim_menu_active"),
    (1 << 4, "card_mounted"),
)

PTP_STATUS_MAP = {
    0x2001: "ok",
    0x2003: "no_session",
    0x2005: "unsupported",
    0x2007: "general_error",
    0x200F: "denied_by_camera_mode",
    0x2019: "device_busy",
    0x201D: "invalid_param",
}


def _require(cond: bool, msg: str) -> None:
    if not cond:
        raise ValueError(msg)


def _decode_bits(mask: int, table: tuple[tuple[int, str], ...]) -> list[str]:
    return [name for bit, name in table if mask & bit]


def _read_cstr(buf: bytes) -> str:
    nul = buf.find(b"\x00")
    _require(nul >= 0, "ASCII field missing NUL terminator")
    _require(all(b == 0 for b in buf[nul:]), "Non-zero padding after NUL terminator")
    head = buf[:nul]
    _require(all(0x20 <= b <= 0x7E for b in head), "Non-printable ASCII in version/tag field")
    return head.decode("ascii")


def parse_control_block(buf: bytes, offset: int = 0) -> dict:
    """Parse the 48-byte Fenestra Layer-1 boot control block (`fenestra_boot_control.h`)."""
    vals = struct.unpack_from("<12I", buf, offset)
    state, gate, rsv0, rsv1, drive_word, stage, result, abi, flags, progress, alias_lo, alias_hi = vals
    alias_va = (alias_hi << 32) | alias_lo
    drive_chr = chr(drive_word & 0xFF) if (drive_word & 0xFFFFFF00) == 0x46584400 and 0x20 <= (drive_word & 0xFF) <= 0x7E else None
    return {
        "state": state,
        "state_name": BOOT_STATE_NAMES.get(state, f"UNKNOWN({state})"),
        "gate": gate,
        "gate_flags": _decode_bits(gate, BOOT_GATE_BITS),
        "reserve0": rsv0,
        "reserve1": rsv1,
        "drive_raw": f"0x{drive_word:08X}",
        "drive": drive_chr,
        "stage": stage,
        "stage_name": BOOT_STAGE_NAMES.get(stage, f"UNKNOWN({stage})"),
        "result": result,
        "abi": abi,
        "loader_flags": flags,
        "progress": progress,
        "alias_va": f"0x{alias_va:X}",
    }


def parse_port_trace(buf: bytes, offset: int = 0x100) -> dict | None:
    """Parse 136-byte Port `Trace` (`port-z5ii/port.c:35-44`)."""
    magic = struct.unpack_from("<I", buf, offset)[0]
    if magic == 0:
        return None
    _require(magic == TRACE_MAGIC, f"Bad Port Trace magic: 0x{magic:08X}")
    head = struct.unpack_from("<12I2Q", buf, offset)
    items = []
    cur = offset + 64
    for idx in range(2):
        sz, img, entry, kind, caps, prep, base = struct.unpack_from("<6IQ", buf, cur)
        cur += 32
        items.append({
            "slot": idx,
            "size": sz,
            "image": img,
            "entry": entry,
            "entry_kind": kind,
            "caps": f"0x{caps:X}",
            "prepared": prep,
            "base": f"0x{base:X}",
        })
    short_alias, inspected = struct.unpack_from("<2I", buf, cur)
    return {
        "magic": f"0x{head[0]:08X}",
        "version": head[1],
        "phase": head[2],
        "result": head[3],
        "dir_count": head[4],
        "seen": head[5],
        "prepared": head[6],
        "current": head[7],
        "native_error": f"0x{head[8]:08X}",
        "fault": head[9],
        "drive": chr(head[10]) if 0x20 <= head[10] <= 0x7E else head[10],
        "loader_flags": head[11],
        "core_va": f"0x{head[12]:X}",
        "port_va": f"0x{head[13]:X}",
        "items": items,
        "short_alias": short_alias,
        "inspected": inspected,
    }


def parse_session_trace(buf: bytes, offset: int) -> dict | None:
    """Parse 512-byte `SessionTrace` (`port-z5ii/session.h:4-11`)."""
    head = struct.unpack_from("<22I4Q", buf, offset)
    if not any(head):
        return None
    reqs = []
    cur = offset + 120
    for _ in range(24):
        op, sub, sub2, res = struct.unpack_from("<4I", buf, cur)
        cur += 16
        if op or sub or sub2 or res:
            reqs.append({"op": op, "sub": sub, "sub2": sub2, "result": res})
    path_mask, log_class = struct.unpack_from("<2I", buf, cur)
    return {
        "stage": head[0],
        "status": head[1],
        "returns": head[2],
        "interrupted": head[3],
        "sequence": head[4],
        "last_op": head[5],
        "last_sub": head[6],
        "last_reply": head[7],
        "ui_count": head[8],
        "app_phase": head[9],
        "file_opens": head[10],
        "absent": head[11],
        "closes": head[12],
        "task_id": head[13],
        "faults": head[14],
        "checks": head[15],
        "context_errors": head[16],
        "result": head[17],
        "entries": head[18],
        "exits": head[19],
        "spsr": f"0x{head[20]:08X}",
        "open_status": f"0x{head[21]:08X}",
        "base": f"0x{head[22]:X}",
        "esr": f"0x{head[23]:X}",
        "elr": f"0x{head[24]:X}",
        "far": f"0x{head[25]:X}",
        "requests": reqs,
        "path_mask": path_mask,
        "log_class": log_class,
    }


def parse_menu_log(buf: bytes, offset: int = 0x600) -> dict | None:
    """Parse 128-byte `Z5MenuLog` (`port-z5ii/menu.h:8-15`)."""
    magic = struct.unpack_from("<I", buf, offset)[0]
    if magic == 0:
        return None
    _require(magic == MENU_MAGIC, f"Bad Z5MenuLog magic: 0x{magic:08X}")
    v = struct.unpack_from("<32I", buf, offset)
    return {
        "magic": f"0x{v[0]:08X}",
        "publication": v[1],
        "reason": v[2],
        "stock_rows": v[3],
        "labels": v[4],
        "languages": v[5],
        "arena_bytes": v[6],
        "version": v[7],
        "setup_enter": v[8],
        "main_open": v[9],
        "hello_enter": v[10],
        "hello_open": v[11],
        "back": v[12],
        "close": v[13],
        "actions": v[14],
        "rejected": v[15],
        "queued": v[16],
        "delivered": v[17],
        "consumed": v[18],
        "counter": v[19],
        **({"af_rc2": dict(active=v[20], result=v[21], low=v[22], options=v[23])}
           if v[28] == 0x52433241 else {}),
        "module_stage": v[20],
        "serial": v[21],
        "control": v[22],
        "event": v[23],
        "revision": v[24],
        "repaint": v[25],
        "paint_error": v[26],
        "last_route": v[27],
        "last_seq": v[28],
        "task_error": v[29],
        "last_page": v[30],
        "stage_offset": v[31],
    }


def parse_fx10_diag(raw: bytes, *, allow_raw=False) -> dict:
    """Parse a 4,096-byte FX10 v1 PTP response OR a raw 4,096-byte 0x401FF000 control page."""
    _require(len(raw) == FX10_WIRE_SIZE, f"Expected {FX10_WIRE_SIZE} B payload, got {len(raw)}")
    if raw[:4] == FX10_MAGIC:
        # FX10 v1 sanitized envelope (4,096 B):
        #   0x000..0x07F: Header (128 B):
        #     +0x00 magic 'FX10', +0x04 ver=1, +0x08 len=4096, +0x0C flags
        #     +0x10 seq_begin (u32), +0x14 seq_end (u32), +0x18 pool0_tail_free (u64)
        #     +0x20 boot_step (u32), +0x24 mount_ready (u32), +0x28 reserved (16 B)
        #     +0x38 project_version (32 B ASCII), +0x58 build_tag (24 B ASCII), +0x70 reserved (16 B = 0)
        #   0x080..0x0AF: Control block (48 B, copied from 0x401FF000..+0x30)
        #   0x100..0x187: Port Trace (136 B, copied from 0x401FF100..+0x88)
        #   0x200..0x3FF: SessionTrace[0] (512 B)
        #   0x400..0x5FF: SessionTrace[1] (512 B)
        #   0x600..0x67F: Z5MenuLog (128 B)
        #   0x690..0x69b: v5 FX11 only, three scalar probe results
        #   0x700..0x747: optional M2F2 + 17 scalar words, all other tail bytes zero
        _, ver, total_len, flags, seq_begin, seq_end, pool0_free, boot_step, mount_ready = (
            struct.unpack_from("<4s5IQ2I", raw, 0)
        )
        _require(ver == 1, f"Unsupported FX10 version: {ver}")
        _require(total_len == FX10_WIRE_SIZE, f"Invalid FX10 length field: {total_len}")
        _require(not any(raw[0x70:0x80]), "Non-zero reserved header bytes 0x70..0x7F")
        _require(not any(raw[0x680:0x690]) and not any(raw[0x69c:0x700]) and not any(raw[0x748:]), "Non-zero reserved FX10 tail")
        extension = {}
        if any(raw[0x700:0x748]):
            _require(raw[0x700:0x704] == b"M2F2", "Unknown FX10 extension")
            full = dict(zip(FULL_FIELDS, struct.unpack_from("<11I", raw, 0x704), strict=True))
            power = dict(zip(POWER_FIELDS, struct.unpack_from("<6I", raw, 0x730), strict=True))
            _require(full["features"] <= 3 and full["phase"] <= 5 and
                     full["format_last_step"] <= 9 and power["valid"] <= 255, "Invalid M2F2 fields")
            extension = {"m2_full": full, "power_raw": power}
        proj_ver = _read_cstr(raw[0x38:0x58])
        build_tag = _read_cstr(raw[0x58:0x70])
        for a, b in ((0x28,0x38),(0x88,0x90),(0xa8,0x100),(0x130,0x140),
                     (0x158,0x160),(0x178,0x180),(0x188,0x200),(0x258,0x278),(0x458,0x478)):
            _require(not any(raw[a:b]), f"Reserved or pointer bytes at {a:#x}")
        _require(not flags & ~31 and mount_ready == int(bool(flags & 16)), "Invalid flags")
        _require(pool0_free <= 0xb00000 and (flags & 4 or not pool0_free), "Invalid pool")
        _require(proj_ver == "fenestra-z5ii v0.1.0-m1" and re.fullmatch(r"(?:m1|m5|v5)-[0-9a-f]{8}", build_tag),
                 "Unknown project version/tag")
        if any(raw[0x690:0x69c]):
            location,opened,detail = struct.unpack_from("<3I",raw,0x690)
            _require(build_tag.startswith("v5-") and 1<=location<=9,"Invalid FX11 probe span")
            extension["probe"] = dict(location=location,open_result=opened,
                                      close_result=detail if opened<0x80000000 else None,
                                      directory_result=detail if 5<=location<=8 and opened==0x80001001 else None)
        _require(flags & 1 or not any(raw[0x80:]), "Unmapped control page has data")
        _require(not flags & 8 or (flags & 1 and not raw[0x84] & 4 and
                                    struct.unpack_from("<II",raw,0x600) == (MENU_MAGIC,5)),
                 "Inconsistent slim-menu flag")
        consistent = (seq_begin == seq_end) and ((seq_begin & 1) == 0) and not (flags & (1 << 1))
        mapped = bool(flags & (1 << 0))
        return {
            "format": "fx10_v1",
            "project_version": proj_ver,
            "build_tag": build_tag,
            "flags": flags,
            "flags_decoded": _decode_bits(flags, FX10_FLAG_BITS),
            "seq_begin": seq_begin,
            "seq_end": seq_end,
            **extension,
            "snapshot_consistent": consistent,
            "pool0_valid": bool(flags & (1 << 2)),
            "pool0_tail_free_bytes": pool0_free if (flags & (1 << 2)) else None,
            "boot_step": boot_step,
            "mount_ready": mount_ready,
            "slim_menu_active": bool(flags & 8),
            "control": parse_control_block(raw, 0x80) if mapped else None,
            "port_trace": parse_port_trace(raw, 0x100) if mapped else None,
            "sessions": [parse_session_trace(raw, 0x200), parse_session_trace(raw, 0x400)] if mapped else [],
            "menu": parse_menu_log(raw, 0x600) if mapped else None,
        }

    _require(allow_raw, "Expected FX10 magic")
    _require(int.from_bytes(raw[:4], "little") <= 4, "Unknown raw control state")
    if not any(raw):
        return {"format": "raw_control_page", "uninitialized": True, "control": None,
                "port_trace": None, "sessions": [], "menu": None}
    return {
        "format": "raw_control_page",
        "uninitialized": False,
        "control": parse_control_block(raw, 0x000),
        "port_trace": parse_port_trace(raw, 0x100),
        "sessions": [parse_session_trace(raw, 0x200), parse_session_trace(raw, 0x400)],
        "menu": parse_menu_log(raw, 0x600),
    }


def parse_m5a1(raw: bytes) -> dict:
    _require(len(raw)==4096, "M5A1 length")
    magic, version, length, begin = struct.unpack_from("<4sIII",raw)
    _require((magic,version,length)==(b"M5A1",1,4096), "M5A1 header")
    _require(begin==struct.unpack_from("<I",raw,324)[0] and not begin&1, "M5A1 unstable sequence")
    _require(not any(raw[328:]), "M5A1 nonzero reserved bytes")
    state = dict(zip(M5A1_HEADER,struct.unpack_from("<4IQ8IQ",raw,16),strict=True))
    _require((state["magic"],state["abi"],state["length"])==(0x41355352,1,15064), "M5A1 state")
    return dict(format="m5a1_v1", snapshot_seq=begin, snapshot_consistent=True, state=state,
                diag=dict(zip(M5A1_DIAG,struct.unpack_from("<44I5Q",raw,80),strict=True)),
                live=dict(zip(M5A1_LIVE,struct.unpack_from("<7I",raw,296),strict=True)))


def make_demo_m5a1() -> bytes:
    raw = bytearray(4096)
    struct.pack_into("<4sIII4IQ",raw,0,b"M5A1",1,4096,6,0x41355352,1,15064,123,0x4000000000010000)
    struct.pack_into("<44I5Q",raw,80,*range(44),*(2**40+i for i in range(5)))
    struct.pack_into("<8I",raw,296,0,1,3,3,43,127,123456,6)
    return bytes(raw)


def make_demo_fx10_payload() -> bytes:
    raw = bytearray(FX10_WIRE_SIZE)
    flags = 0x1D
    struct.pack_into("<4s5IQ2I", raw, 0, FX10_MAGIC, 1, FX10_WIRE_SIZE, flags,
                     42, 42, 9_980_000, 20, 1)
    struct.pack_into("<32s24s", raw, 0x38, b"fenestra-z5ii v0.1.0-m1", b"m1-0123abcd")
    # Control block at 0x80: READY(4), gate=0x2A (ATTACHED|READY|COMMITTED), drive='A', stage=COMPLETE(8), abi=3
    struct.pack_into(
        "<12I", raw, 0x80,
        4, 0x2A, 0, 0, 0x46584441, 8, 0, 3, 0x7E, 19, 0, 0,
    )
    # Port Trace at 0x100
    struct.pack_into(
        "<12I2Q", raw, 0x100,
        TRACE_MAGIC, 2, 5, 0, 6, 3, 3, 1, 0, 0, ord("A"), 0x7E,
        0, 0,
    )
    struct.pack_into("<6IQ", raw, 0x140, 2244, 14328, 4696, 1, 0x100000, 1, 0)
    struct.pack_into("<6IQ", raw, 0x160, 7540, 26632, 8624, 1, 0x250000, 1, 0)
    struct.pack_into("<2I", raw, 0x180, 0, 3)
    # Z5MenuLog at 0x600 (slimmed < 150 KiB arena)
    struct.pack_into(
        "<32I", raw, 0x600,
        MENU_MAGIC, 5, 0, 51, 4, 29, 118_784, 1,
        1, 1, 1, 1, 1, 2, 3, 0,
        3, 3, 3, 3, 2, 3, 2, 1, 2,
        3, 0, 0, 9, 0, 1588, 14320,
    )
    return bytes(raw)


def discover_bridge_exe(explicit: pathlib.Path | None) -> pathlib.Path | None:
    if explicit is not None:
        return explicit if explicit.exists() else None
    env_val = os.environ.get("Z5II_PTP_BRIDGE_EXE")
    if env_val:
        p = pathlib.Path(env_val)
        if p.exists():
            return p
    here = pathlib.Path(__file__).resolve().parent
    candidates = [
        here / "Z5iiPtpBridge.exe",
        here / "bridge" / "Z5iiPtpBridge.exe",
        pathlib.Path.cwd() / "studio" / "bridge" / "Z5iiPtpBridge.exe",
    ]
    for c in candidates:
        if c.exists():
            return c
    return None


def read_live_fx10(bridge_exe: pathlib.Path, device_filter: str | None = None, *, full=False, m5a1=False) -> dict:
    argv = [str(bridge_exe)]
    if device_filter:
        argv.extend(["--device-b64", base64.b64encode(device_filter.encode("utf-8")).decode("ascii")])
    argv.append("serve")
    # Keep the v3 handshake before issuing the read. A single deadline covers
    # both lines (including partial lines) and shutdown, even on Windows pipes.
    with subprocess.Popen(
        argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
        text=True, encoding="utf-8", bufsize=1,
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    ) as proc:
        expired = threading.Event()

        def timeout():
            expired.set()
            proc.kill()

        timer = threading.Timer(BRIDGE_TIMEOUT, timeout)
        timer.start()
        try:
            result = _exchange(proc, full=full, m5a1=m5a1)
            proc.communicate("quit\n")
        except (OSError, ValueError, KeyError, TypeError) as exc:
            result = {"ok": False, "status": "transport_error", "resp": None, "error": type(exc).__name__}
        finally:
            timer.cancel()
            timer.join()
            if proc.poll() is None:
                proc.kill()
        if expired.is_set():
            return {"ok": False, "status": "transport_error", "resp": None, "error": "Bridge timed out"}
        return result


def _exchange(proc: subprocess.Popen, *, full=False, m5a1=False) -> dict:
    hello_line = proc.stdout.readline()  # type: ignore[union-attr]
    if not hello_line:
        return {"ok": False, "status": "transport_error", "resp": None, "error": "Bridge exited before hello"}
    hello = json.loads(hello_line)
    if not hello.get("ok"):
        return {"ok": False, "status": "transport_error", "resp": None, "error": "Bridge open failed"}
    if hello.get("bridge_protocol") != 3:
        return {"ok": False, "status": "transport_error", "resp": None, "error": "Outdated bridge protocol (need v3)"}
    proc.stdin.write(f"read 0x{FX10_PTP_OPCODE:04X} 0x{M5A1_PARAM if m5a1 else FX10_FULL_PARAM if full else FX10_PTP_PARAM1:08X}\n")  # type: ignore[union-attr]
    proc.stdin.flush()  # type: ignore[union-attr]
    line = proc.stdout.readline()  # type: ignore[union-attr]
    if not line:
        return {"ok": False, "status": "transport_error", "resp": None, "error": "Bridge closed during read"}
    reply = json.loads(line)
    if not reply.get("ok"):
        return {"ok": False, "status": "transport_error", "resp": None, "error": "Bridge read failed"}
    rc = int(reply["resp"], 16)
    status = PTP_STATUS_MAP.get(rc, "transport_error")
    if rc != 0x2001:
        return {"ok": False, "status": status, "resp": rc, "error": f"{status} (0x{rc:04X})"}
    raw = base64.b64decode(reply["data_b64"], validate=True)
    try:
        snap = parse_m5a1(raw) if m5a1 else parse_fx10_diag(raw)
    except ValueError as exc:
        return {"ok": False, "status": "invalid_payload", "resp": rc, "error": str(exc)}
    return {"ok": True, "status": "ok", "resp": rc, "error": None, "snapshot": snap}


def format_summary(result: dict) -> str:
    if not result["ok"]:
        return f"FX10 {result['status']} | {result['error']}"
    s = result["snapshot"]
    if s["format"]=="m5a1_v1":
        return "M5A1 " + json.dumps(s, ensure_ascii=False)
    lines: list[str] = []
    if s["format"] == "fx10_v1":
        lock = "CONSISTENT" if s["snapshot_consistent"] else "INCONSISTENT (discard)"
        pool = f"{s['pool0_tail_free_bytes']:,} B" if s["pool0_valid"] else "N/A"
        lines.append(
            f"FX10 v1 {s['project_version']} ({s['build_tag']}) | {lock} | "
            f"Pool0 free: {pool} | boot_step={s['boot_step']} mount={s['mount_ready']} | "
            f"flags=[{', '.join(s['flags_decoded'])}]"
        )
    else:
        lines.append(f"RAW 0x401FF000 dump | uninitialized={s.get('uninitialized')}")
    ctrl = s.get("control")
    if ctrl:
        lines.append(
            f"  Loader: state={ctrl['state_name']}({ctrl['state']}) stage={ctrl['stage_name']}({ctrl['stage']}) "
            f"result={ctrl['result']} drive={ctrl['drive'] or ctrl['drive_raw']} "
            f"gate=[{', '.join(ctrl['gate_flags']) or '-'}] alias={ctrl['alias_va']}"
        )
    probe = s.get("probe")
    if probe:
        location = probe["location"]
        path = "FENESTRA/BOOT.BIN" if location == 9 else (
            ("", "FWEXT/", "FENESTRA/", "FURRYKON/")[(location-1) % 4] +
            ("SAFE.FLG" if location <= 4 else "SAFE.FLAG"))
        close = probe["close_result"]
        directory = probe["directory_result"]
        lines.append(
            f"  FX11 probe {location} {path} Z5_OPEN=0x{probe['open_result']:08x} "
            + ("Z5_CLOSE=not-called" if close is None else f"Z5_CLOSE=0x{close:08x}")
            + ("" if directory is None else f" directory=0x{directory:08x}")
        )
    pt = s.get("port_trace")
    if pt:
        lines.append(
            f"  Port  : phase={pt['phase']} result={pt['result']} seen={pt['seen']} prep={pt['prepared']} "
            f"fault={pt['fault']} native_err={pt['native_error']} core={pt['core_va']} port={pt['port_va']}"
        )
    menu = s.get("menu")
    if menu:
        lines.append(
            f"  Menu  : pub={menu['publication']} stock={menu['stock_rows']} labels={menu['labels']} "
            f"arena={menu['arena_bytes']:,} B counter={menu['counter']} repaint={menu['repaint']} "
            f"last_page={menu['last_page']} task_err={menu['task_error']}"
        )
        if "af_rc2" in menu:
            af = menu["af_rc2"]
            lines.append(f"  AF RC2  active={af['active']} result={af['result']} "
                         f"low={af['low']:,} B options=0x{af['options']:x}")
    for key in ("m2_full", "power_raw"):
        if key in s:
            lines.append("  " + key + " " + " ".join(f"{k}={v}" for k, v in s[key].items()))
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--bridge-exe", type=pathlib.Path, default=None, help="Path to Z5iiPtpBridge.exe")
    ap.add_argument("--device", type=str, default=None, help="Optional Nikon model/PID filter")
    ap.add_argument("--raw-file", type=pathlib.Path, default=None, help="Parse a local 4,096 B raw, FX10 or M5A1 dump")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--m5a1", action="store_true", help="Read M5A1 scalar diagnostics (param 0x4D354131)")
    mode.add_argument("--full", action="store_true", help="Request M2.2 RC2 scalar diagnostics (param 0x46583131)")
    ap.add_argument("--demo", action="store_true", help="Decode a synthetic FX10 or M5A1 snapshot offline")
    ap.add_argument("--json", action="store_true", help="Emit structured JSON")
    ap.add_argument("--jsonl", type=pathlib.Path, default=None, help="Append JSON snapshot line to file")
    ap.add_argument("--watch", type=float, default=0.0, help="Poll interval in seconds (0 = single shot)")
    args = ap.parse_args(argv)

    def once() -> dict:
        if args.demo:
            return {"ok": True, "status": "ok", "resp": 0x2001, "error": None,
                    "snapshot": parse_m5a1(make_demo_m5a1()) if args.m5a1 else parse_fx10_diag(make_demo_fx10_payload())}
        if args.raw_file is not None:
            try:
                raw = args.raw_file.read_bytes()
                snap = parse_m5a1(raw) if args.m5a1 or raw.startswith(b"M5A1") else parse_fx10_diag(raw, allow_raw=True)
                return {"ok": True, "status": "ok", "resp": None, "error": None, "snapshot": snap}
            except (OSError, ValueError) as exc:
                return {"ok": False, "status": "invalid_payload", "resp": None, "error": str(exc)}
        bridge = discover_bridge_exe(args.bridge_exe)
        if bridge is None:
            return {
                "ok": False,
                "status": "transport_error",
                "resp": None,
                "error": "Z5iiPtpBridge.exe not found (pass --bridge-exe or set Z5II_PTP_BRIDGE_EXE)",
            }
        try:
            return read_live_fx10(bridge, device_filter=args.device, full=args.full, m5a1=args.m5a1)
        except (OSError, RuntimeError, ValueError) as exc:
            return {"ok": False, "status": "transport_error", "resp": None, "error": type(exc).__name__}

    while True:
        res = once()
        if args.jsonl is not None:
            args.jsonl.parent.mkdir(parents=True, exist_ok=True)
            with args.jsonl.open("a", encoding="utf-8") as fh:
                fh.write(json.dumps({"ts": round(time.time(), 3), **res}, ensure_ascii=False) + "\n")
        if args.json:
            print(json.dumps(res, indent=2, ensure_ascii=False))
        else:
            print(format_summary(res))
        if args.watch <= 0:
            if not res["ok"]:
                return 1
            snap = res["snapshot"]
            if snap.get("format") == "fx10_v1" and not snap.get("snapshot_consistent"):
                return 2
            return 0
        time.sleep(args.watch)


if __name__ == "__main__":
    raise SystemExit(main())
