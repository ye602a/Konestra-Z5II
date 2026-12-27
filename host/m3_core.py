# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Build the 7U SD Core without dormant communication state.

The four profiles in port.c have no backends. Only the private runtime
translation unit sees the layout. Keep every public SDK type and the full
service descriptor, refuse the build if one of the four users becomes live.
"""
import hashlib
import re
import struct

FIELDS = (
    ("FxRtos", "rtos", "RTOS"),
    ("FxLinuxBridge", "linux_bridge", "LINUX"),
    ("FxPtp", "ptp", "PTP"),
    ("FxStartupFiles", "startup_files", "STARTUP_FILES"),
)
SOURCE = "src/core_runtime.c"
HEADER = "internal/core_runtime_internal.h"


def require(ok, what):
    if not ok:
        raise ValueError("M3 Core: " + what)


def checked(path, digest):
    raw = path.read_bytes()
    require(hashlib.sha256(raw).hexdigest() == digest, path.name + " changed")
    return raw.decode("utf-8")


def once(text, old, new):
    require(text.count(old) == 1, "expected one " + old.strip())
    return text.replace(old, new)


def compose(sdk, dest, port):
    """Create separate inputs under the private build, never edit the SDK."""
    profiles = port.read_text(encoding="utf-8")
    for ty, name in (("FxNativeRtosProfile", "rtos"), ("FxNativeLinuxProfile", "ipc"),
                     ("FxNativePtpProfile", "ptp"), ("FxStartupFileProfile", "startup")):
        require(f"static const {ty} {name} = {{0}};" in profiles, "profile in use: " + name)
    require(".comm = {.ptp = &ptp, .linux_ipc = &ipc, .rtos = &rtos, .startup_files = &startup}" in profiles,
            "unexpected communication binding")
    impl = checked(sdk / SOURCE, "31461d05f9b679ab5a8c3eb867432d4982db4a9a45c78990ea3b47f2e07b2bfe")
    layout = checked(sdk / "src" / HEADER, "5e06681dc7ff9edfd5a8290307c71868272cacff5e23857784d2abab474ae40b")
    for ty, name, sub in FIELDS:
        layout = once(layout, f"    {ty} {name};\n", "")
        entry = f"offsetof(FxCoreRuntime, {name})"
        require(re.search(rf"\[FX_CORE_SUB_{sub}\]\s*=\s*\(uint32_t\){re.escape(entry)},", impl), name)
        impl = once(impl, entry, "UINT32_MAX")
    # A missing subobject can never alias offset zero or the next field.
    lookup = "    return (void *)((uint8_t *)runtime + fx_core_sub_offsets[kind]);"
    impl = once(impl, lookup, "    if (fx_core_sub_offsets[kind] == UINT32_MAX) return 0;\n" + lookup)
    layout += '\n_Static_assert(sizeof(FxCoreRuntime)==77872, "M3 Core layout");\n'
    dest.mkdir()
    (dest / "internal").mkdir()
    src = dest / "core_runtime.c"
    notice = "// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0\n"
    for path, text in ((src, impl), (dest / HEADER, layout)):
        path.write_text(notice + text, encoding="utf-8", newline="\n")
    return src


def verify_port(image, rx, relocs):
    """Check the four linked, immutable v3 profiles before dropping storage."""
    require(192+144 <= rx <= len(image) and 136 in relocs, "Port service relocation")
    table, = struct.unpack_from("<Q", image, 136)
    require(table % 8 == 0 and 144 <= table <= rx-192 and
            struct.unpack_from("<II", image, table) == (3, 192), "Port service ABI")
    start = table+152
    addresses = struct.unpack_from("<4Q", image, start)
    for i, (address, size) in enumerate(zip(addresses, (112, 160, 96, 72))):
        require(start+8*i in relocs and 144 <= address <= rx-size and address % 8 == 0,
                "communication profile address")
        require(not any(address <= p < address+size for p in relocs)
                and not any(image[address:address+size]), "nonempty communication profile")


def verify_link(symbols, imports):
    inactive = {"fx_core_" + key.lower() for _, _, key in FIELDS}
    require(not inactive.intersection(symbols) and not inactive.intersection(imports), "linked inactive accessor")
    live = ("fx_core_runtime_init", "fx_core_runtime_bind", "fx_core_services",
            "fx_core_nor_cpu", "fx_native_mappings", "fx_native_hooks", "fx_native_module_bus")
    require(all(name in symbols and symbols[name][1] for name in live), "missing runtime function")
    return {name: symbols[name][0] for name in live}
