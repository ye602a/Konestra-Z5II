// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* One loader owns the boot marker. Retain any preexisting entry, even
 * after a successful bypass. Only explicit operator removal permits retry. */
#ifdef Z5_V050
/* Retain the scalar diagnostic layout. No boot-marker service in v5. */
struct {
    uint32_t reserved[2], early, early_errors, spare;
} m3_sd_log;
#else
enum { M3_BOOT_NONE, M3_BOOT_ARMED, M3_BOOT_STALE, M3_BOOT_BLOCKED,
       M3_BOOT_CLEARED, M3_BOOT_RETAINED };
struct {
    uint32_t boot, error, early, early_errors;
} m3_sd_log;
static M3Media boot_card;
static char boot_path[]="A:\\FENESTRA\\B_D6280B.FLG";

static bool boot_writable(void) {
    return marker_ready(&boot_card) && m3_mutable(&boot_card)
#ifdef Z5_M4
        && !atomic_load(&format_requested) && allow754()
#endif
        ;
}
bool m3_boot_arm(void) {
    m3_sd_log.boot=M3_BOOT_BLOCKED;
    if (!m3_lock(true)) return false;
    boot_card=m3_media();
    boot_path[0]=boot_card.drive;
    int prior=marker_read(&boot_card,boot_path);
    if (prior==1) m3_sd_log.boot=M3_BOOT_STALE;
    else if (!prior && boot_writable()) {
        int32_t fd=FN(Z5_OPEN,Open)(boot_path,0x101,0);
        if (fd<0) m3_sd_log.error=(uint32_t)fd;
        else if (live(&boot_card)) {
            m3_sd_log.error=FN(Z5_CLOSE,Close)(fd);
            if (!m3_sd_log.error && marker_read(&boot_card,boot_path)==1)
                m3_sd_log.boot=M3_BOOT_ARMED;
        }
    }
    m3_unlock(true);
    return m3_sd_log.boot==M3_BOOT_ARMED;
}
void m3_boot_complete(void) {
    if (m3_sd_log.boot!=M3_BOOT_ARMED) return;
    m3_sd_log.boot=M3_BOOT_RETAINED;
    if (!m3_lock(true)) return;
    if (boot_writable()) {
        m3_sd_log.error=FN(Z5_UNLINK,uint32_t (*)(const char *))(boot_path);
        if (!m3_sd_log.error && marker_read(&boot_card,boot_path)==0)
            m3_sd_log.boot=M3_BOOT_CLEARED;
    }
    m3_unlock(true);
}
static void m3_shutdown_begin(void) {
    ++m3_sd_log.early;
    if (z5_flush_task(guard,now_ms())==Z5_IO_ERROR) ++m3_sd_log.early_errors;
}
#endif
