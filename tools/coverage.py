#!/usr/bin/env python3
"""Join profile roles, host ABI probes and paired stock/Port QEMU counters."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"emulation"))
import replay

HOST = ROOT/"docs/evidence/host.json"
KIND = {"function": "函数", "probe": "观测点", "rom": "只读数据", "rw-init": "初始数据", "bss": "零初始化区"}
LEVEL = {"LIVE_VERIFIED": "既有实机", "STATIC_HIGH": "静态高", "STATIC_MEDIUM": "静态中", "MISSING": "缺失"}


def build(host=HOST, records=replay.EVIDENCE):
    summary = replay.replay(records)
    h = replay.read(host)
    profile = replay.read(ROOT/"targets/z5ii-c120.json")
    port, stock = (replay.read(records/f"{mode}.json") for mode in ("observed", "stock"))
    if (h["calls"]["firmware"] != profile["sha256"] or h["manifest"] != summary["manifest"]
            or h["failed"] or h["skipped"] or not h["replay"]):
        raise ValueError("host or guest evidence does not match this build")
    calls = h["calls"]["calls"]
    if not (set(profile["functions"]) <= set(calls) <= set(profile["evidence"])):
        raise ValueError("unknown or untested platform function")
    rows = []
    for group in ("functions", "tables", "extensions"):
        for name, raw in profile[group].items():
            value = raw[0] if group == "tables" else raw
            ev = profile["evidence"][name]
            live = ev["kind"] in ("function", "probe")
            def count(guest):
                return sum(guest["hits"].get(name, ())) if live else None
            rows.append(dict(group=group, name=name, value=value, level=ev["level"], kind=ev["kind"],
                             length=ev["bytes"], sha256=ev.get("sha256"), basis=ev["basis"],
                             arguments=ev.get("inputs"), scope=ev.get("test", ev["use"]),
                             references=ev.get("references", []), edges=ev.get("edges", []),
                             isolated=calls.get(name, 0) if live else None, stock=count(stock),
                             guest=count(port)))
    for key, val in profile["port"].items():
        ev = profile["port_evidence"][key]
        rows.append(dict(group="port", name=key, value=val, level=ev["level"], basis=ev["source"],
                         kind="alias" if key in profile["port_aliases"] else "parameter"))
    counts = {}
    for group in ("functions", "tables", "extensions", "port"):
        part = [e for e in rows if e["group"] == group]
        totals = dict(entries=len(part), levels=dict(Counter(r["level"] for r in part)))
        counts[group] = {**totals, **{k:sum(bool(r.get(k)) for r in part)
                                     for k in ("isolated", "stock", "guest")}}
    return {"schema":"fenestra-z5ii.coverage/v1", "profile":port["profile"], "summary":summary,
            "inventory":counts, "observed_seconds":port["wall_seconds"], "stock_seconds":stock["wall_seconds"],
            "host_sha256":hashlib.sha256(host.read_bytes()).hexdigest(), "rows":rows}


def table(data, *, short=False):
    """Compact human-readable register. No firmware bytes or data payloads."""
    lines = [
        "L 沿用提供方既有实机记录，H 为静态高置信，M 为静态中置信，? 为缺失。本轮没有接入实机。",
        "",
        f"隔离列计直接调用次数。原厂列与移植列分别来自 {data['stock_seconds']:.2f} 秒、"
        f"{data['observed_seconds']:.2f} 秒的独立观测，计 CPU0–2 入口命中。时长不同，不能按次数差计算性能。",
        "",
        "0 表示没有观察到该入口，— 表示数据或参数不适用。地址按十六进制，长度按字节。"
        "指纹列为 SHA-256 的前 12 位，@ 后面是零初始化区引用指令地址。完整指纹见目标清单。",
    ]
    levels = dict(zip(LEVEL, "LHM?"))
    def count(r, k):
        return "—" if r[k] is None else str(r[k])
    for title, group in (("平台函数","functions"),("数据表","tables"),("扩展入口与数据","extensions")):
        lines.extend(["", f"### {title}", "",
                      "| 名称 | VA | 级 | 长度 | 隔离 | 原厂 | 移植 | 指纹或引用 |" + ("" if short else " 寄存器参数 |"),
                      "|---|---|---|---:|---:|---:|---:|---|" + ("" if short else "---|")])
        for r in data["rows"]:
            if r["group"] != group:
                continue
            mark = r["sha256"][:12] if r["sha256"] else "@"+r["references"][0]["at"]
            cols = [r["name"], r["value"], levels[r["level"]], r["length"],
                    count(r, "isolated"), count(r, "stock"), count(r, "guest"), mark]
            if not short:
                cols.append(", ".join(r["arguments"] or []) or "—")
            lines.append("|"+"|".join(map(str,cols))+"|")
    lines.extend(["", "### Port 字段", "", "43 个地址别名与 25 个参数合计 68 项，单独列示。"
                  "字段来源列指向上表名称或约束说明。", "",
                  "| 名称 | 值 | 级 | 来源 |", "|---|---|---|---|"])
    for r in data["rows"]:
        if r["group"] == "port":
            lines.append(f"|{r['name']}|{r['value']}|{levels[r['level']]}|{r['basis']}|")
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--host", type=Path, default=HOST)
    cli.add_argument("--records", type=Path, default=replay.EVIDENCE)
    cli.add_argument("--markdown", action="store_true")
    opts = cli.parse_args()
    result = build(opts.host, opts.records)
    if opts.markdown:
        print("# C 1.20 符号对照\n\n" + table(result), end="")
    else:
        print(json.dumps(result, indent=2, ensure_ascii=False))
