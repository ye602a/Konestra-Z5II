"""Optional stock-only UI survey, separate from every Loader and Port test.

Use the pinned upstream QEMU UI helper's menu transition in a throwaway
guest. Use a private Unix socket, omit screenshots and never save settings.
"""
import ast
import subprocess
import time
from build import ensure, sha
import menu


def survey(qmp, lab, tmp):
    src = lab / "patches_src/z5ii-tools/z5ii_qemu_ui.py"
    data = src.read_bytes()
    ensure(sha(data) == "644a4ab59ee09293c36b56dd0700ed3be9418270f4b63bc49ab1aa5a0962b764",
           "unexpected upstream UI helper")
    text = data.decode()
    ensure(text.count("target remote :{PORT}") == 3, "unexpected UI transport")
    text = text.replace("target remote :{PORT}", "target remote " + str(tmp / "ui.sock"))
    text = text.replace("/tmp/z5ui-", str(tmp / "probe-"))
    tree = ast.parse(text)
    names = {"gdb_call", "open_menu"}
    parts = [n for n in ast.walk(tree) if isinstance(n, ast.FunctionDef) and n.name in names]
    ensure(sorted(n.name for n in parts) == sorted(names), "missing UI helper functions")
    env = {"GDB": "gdb-multiarch", "time": time}

    class Local:
        DEVNULL = subprocess.DEVNULL

        @staticmethod
        def run(cmd, **kwargs):
            ensure(cmd[:3] == ["gdb-multiarch", "-batch", "-x"] and
                   cmd[-1].startswith(str(tmp / "probe-")), "ambiguous UI command")
            return subprocess.run([cmd[0], "-nx", "-q", *cmd[1:]], cwd=tmp, **kwargs)

    env["subprocess"] = Local
    exec(compile(ast.Module(parts, []), "locked-ui-fixture", "exec"), env)

    def snapshot(label):
        qmp.call("stop")
        try:
            return dict(button=label, **menu.snapshot(qmp))
        finally:
            qmp.call("cont")

    samples = [snapshot("initial")]
    if not samples[-1].get("depth"):
        env["open_menu"]()
        samples.append(snapshot("transition"))
    if not samples[-1].get("depth"):
        env["open_menu"]()
        samples.append(snapshot("retry"))
    return samples
