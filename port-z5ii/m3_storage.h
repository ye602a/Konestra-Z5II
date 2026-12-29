// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Private to the SD supervisor. The caller holds the card lock, creates
 * parents first and rechecks the generation before each mutation. */
static bool m3_mutable(const M3Media *m) {
    return live(m) && !draining() && !atomic_load(W(0x6a8)) && !atomic_load(W(0x6d8)) &&
           !m3_power_file_refused(&m3_power);
}

static uint32_t m3_remove(const char *path) {
    uint32_t err=FN(Z5_UNLINK,uint32_t (*)(const char *))(path);
    return err==Z5_NO_FILE ? 0:err;
}

#ifndef Z5_V050
static bool m3_journal_path(const char *path) {
    char expected[32];
    for (unsigned i=0;i<Z5_COUNT;++i) {
        z5_path(expected,i,0);
        expected[0]=z5_drive;
        unsigned j=0;
        while (expected[j] && expected[j]==path[j]) ++j;
        if (!expected[j] && !path[j]) return true;
        if (expected[j]=='0' && !expected[j+1] && path[j]=='1' && !path[j+1]) return true;
    }
    return false;
}
#endif
