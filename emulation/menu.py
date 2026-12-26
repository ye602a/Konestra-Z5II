"""Optional read-only object survey after a synthetic QEMU MENU key report."""
import time


def ptr(w, i=0):
    return w[i] | (w[i+1] << 32) if len(w) > i+1 else 0


def ddr(a):
    return 0xa00000000 <= a < 0xa40000000 and a % 8 == 0


def children(qmp, addr, limit):
    if not ddr(addr):
        return []
    header = qmp.words(addr, 6)
    if len(header) != 6 or not 0 < header[4] <= 512:
        return []
    node = ptr(header)
    seen, out = set(), []
    for _ in range(min(header[4], limit)):
        if not ddr(node) or node in seen:
            break
        seen.add(node)
        data = qmp.words(node, 6)
        obj = ptr(data, 4)
        if not ddr(obj):
            break
        meta = qmp.words(obj, 20)
        if len(meta) != 20:
            break
        draw = ptr(meta, 18)
        if not (0 <= meta[0] < 0x10000 and (not draw or 0x40168000 <= draw < 0x41647000)):
            break
        out.append((obj, meta[0], draw))
        node = ptr(data, 2)
    return out


def pool_state(qmp):
    """Only count in-use slots. Do not log raw application memory."""
    out = []
    for i, (count, size) in enumerate(((1200, 376), (145, 456))):
        block = qmp.words(0xa028321d0 + 24*i, 6)
        if len(block) != 6 or block[0] & 65535 != count or block[1] & 65535 != size:
            continue
        array, bitmap = ptr(block, 2), ptr(block, 4)
        if not ddr(array) or bitmap != array + count*size:
            continue
        words = qmp.words(bitmap, (count+3)//4)
        active = sum(b != 0 for b in b"".join(x.to_bytes(4, "little") for x in words)[:count])
        out.append({"slots": count, "bytes": size, "in_use": active})
    return out


def snapshot(qmp):
    root = ptr(qmp.words(0xa0341aea8, 2))
    app = ptr(qmp.words(0xa0338a9b8, 2))
    info = dict(root=hex(root), pools=pool_state(qmp), app=hex(app))
    for key, addr in (("current", app), ("preview", 0xa028342c8)):
        if ddr(addr):
            info[key] = qmp.words(addr + 0xd0, 1)
    if not ddr(root):
        return info
    stack = qmp.words(root, 6)
    if len(stack) == 6:
        info.update(stride=stack[0], depth=stack[2], slots=hex(ptr(stack, 4)))
    if len(stack) != 6 or not (0 < stack[2] < 128 and 0 < stack[0] < 4096 and ddr(ptr(stack, 4))):
        return info
    page = ptr(qmp.words(ptr(stack, 4) + stack[0]*(stack[2]-1), 2))
    info["pointer"] = hex(page)
    if not ddr(page):
        return info
    p = qmp.words(page, 24)
    if len(p) != 24:
        return info
    info.update(depth=stack[2], page=p[0], count=p[12] & 0xffff)
    for k, pos in (("surface", 6), ("content", 8)):
        obj = ptr(p, pos)
        group = []
        for row, ident, draw in children(qmp, obj+0xc8, 16):
            entry = dict(address=hex(row), id=ident, draw=hex(draw))
            entry["children"] = [[hex(a), i, hex(d)] for a, i, d in children(qmp, row+0x130, 10)]
            group.append(entry)
        info[k] = group
    return info


def survey(qmp):
    def key(value):
        qmp.call("qom-set", path="/machine", property="mcu-keys", value=value)

    def capture():
        qmp.call("stop")
        try:
            return snapshot(qmp)
        finally:
            qmp.call("cont")

    key("")
    time.sleep(.35)
    reports = [capture()]
    for button in ("menu", "down", "menu", "left", "down", "right"):
        key(button)
        time.sleep(.45)
        key("")
        time.sleep(1.4)
        reports.append(dict(button=button, **capture()))
    return reports
