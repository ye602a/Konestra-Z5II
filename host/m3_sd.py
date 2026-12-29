# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Specialize only the disposable SD supervisor. m2_full.c is in the M5 build ID."""
from m3_core import once


def project(out, port, zsp):
    dest = out / "sd_full.c"
    src = (dest if zsp else port / "m2_full.c").read_text(encoding="utf-8")
    src = storage(src)
    src = once(src, "    int32_t fd=FN(Z5_OPEN,Open)(path,0x301,0);",
               """    /* z5_path names only the alternate journal slot. */
    if (!m3_journal_path(path) || atomic_load(W(0x6d8)) || !usable(g) ||
        m3_remove(path) || atomic_load(W(0x6d8)) || !usable(g)) return -1;
    int32_t fd=FN(Z5_OPEN,Open)(path,0x101,0);""")
    src = once(src, "    uint64_t last_power=now_ms();",
               "    uint64_t last_power=now_ms();\n    bool flushed_early=false;")
    src = once(src, "        settings_tick();",
               """        /* No VFS work from the firmware event hook. First safe
         * supervisor tick precedes model STOP and the producer fence. */
        if (!drain) flushed_early=false;
        else if (!flushed_early && !atomic_load(W(0x6d8)) && usable(guard) &&
                 z5_state(guard)==Z5_SHUTDOWN_DRAIN) {
            m3_shutdown_begin();
            flushed_early=true;
        }
        settings_tick();""")
    src = once(src, "    if (stack) {\n        (void)z5_lang_deactivate(&lang);",
               """    /* A failed RESUME can still leave a native task referencing
     * the stack and guard. Never infer non-ownership from phase alone. */
    if (task.id>0) { atomic_fetch_or(W(4),4); return r; }
    if (stack) {
        (void)z5_lang_deactivate(&lang);""")
    dest.write_text(src, encoding="utf-8", newline="\n")


def storage(src,*,slim=False):
    src = once(src, "static int32_t private_open(", '#include "m3_storage.h"\nstatic int32_t private_open(')
    src = once(src, "    return live(m) && !draining() ? FN(Z5_OPEN,Open)(path,flags,0) : -1;",
               """    if (flags==0x301u) {
        /* Only card.files can supply this canonical DATA path. */
        if (!m3_mutable(m)) return -1;
        uint32_t err=m3_remove(path);
        /* OPEN interprets every non-negative value as a handle. */
        if (err) return (int32_t)err<0 ? (int32_t)err:-1;
        if (!m3_mutable(m)) return -1;
        flags=0x101u;
    }
    return live(m) && !draining() ? FN(Z5_OPEN,Open)(path,flags,0) : -1;""")
    if slim:
        # The caller holds the card lock. 0x301 truncates existing files,
        # so require an explicit NO_FILE after any requested replacement.
        src = once(src, "        flags=0x101u;", """    }
    if (flags==0x101u || flags==0x301u || flags==0x102u) {
        if (!m3_mutable(m)) return -1;
        int32_t old=FN(Z5_OPEN,Open)(path,0,0);
        if (old>=0) {
            if (live(m)) (void)FN(Z5_CLOSE,uint32_t (*)(int32_t))(old);
            return -1;
        }
        if ((uint32_t)old!=Z5_NO_FILE || !m3_mutable(m)) return -1;
        flags=flags==0x102u ? 0x302u:0x301u;""")
        # marker_change already requires marker_read == NO_FILE before create.
        src = once(src, "0x301u,0); /* CREATE_EXCLUSIVE */", "0x301u,0); /* prechecked absent */")
    else:
        src = once(src, "0x301u,0); /* CREATE_EXCLUSIVE */", "0x101u,0); /* CREATE_EXCLUSIVE */")
    src = once(src, "static void settings_tick(void) {", '#include "m3_boot.h"\nstatic void settings_tick(void) {')
    return src
