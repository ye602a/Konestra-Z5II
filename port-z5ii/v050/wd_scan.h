/* Clean-room freestanding helpers for Z5II Pure-SD WebDrop photo selection
 * and KBOOT.SH Ch0 command validation/patching.
 * Zero libc dependencies so it compiles cleanly into RTOS Port and host ASan tests.
 */
#ifndef WD_SCAN_H
#define WD_SCAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static inline char wd_upper(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static inline size_t wd_strlen(const char *s, size_t max_len) {
    size_t n = 0;
    while (n < max_len && s[n]) n++;
    return n;
}

/* Case-insensitive ASCII lexicographical compare (>0 if a > b). */
static inline int wd_strcasecmp_ascii(const char *a, const char *b) {
    while (*a && *b) {
        int da = (unsigned char)wd_upper(*a);
        int db = (unsigned char)wd_upper(*b);
        if (da != db) return da - db;
        a++;
        b++;
    }
    return (unsigned char)wd_upper(*a) - (unsigned char)wd_upper(*b);
}

/* Match Nikon DCF directory name: 3 digits (100..999) + 5 alphanumeric chars (e.g. 100NCZ52). */
static inline bool wd_parse_dcf_dir(const char *name, uint32_t *out_num) {
    if (!name || !out_num) return false;
    size_t len = wd_strlen(name, 16);
    if (len != 8) return false;
    uint32_t num = 0;
    for (size_t i = 0; i < 3; i++) {
        if (name[i] < '0' || name[i] > '9') return false;
        num = num * 10u + (uint32_t)(name[i] - '0');
    }
    if (num < 100u || num > 999u) return false;
    for (size_t i = 3; i < 8; i++) {
        char c = wd_upper(name[i]);
        bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) return false;
    }
    *out_num = num;
    return true;
}

/* Match valid camera photo filename (*.JPG, *.HIF, and optionally *.NEF), rejecting hidden/dot/._* junk. */
static inline bool wd_is_photo_name_ext(const char *name, bool allow_raw) {
    if (!name) return false;
    size_t len = wd_strlen(name, 64);
    if (len < 5 || len >= 60) return false;
    if (name[0] == '.' || name[0] == '_') return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20u || c > 0x7Eu || c == '/' || c == '\\') return false;
    }
    const char *ext = name + len - 4;
    if (ext[0] != '.') return false;
    char e1 = wd_upper(ext[1]), e2 = wd_upper(ext[2]), e3 = wd_upper(ext[3]);
    if ((e1 == 'J' && e2 == 'P' && e3 == 'G') ||
        (e1 == 'H' && e2 == 'I' && e3 == 'F')) return true;
    return allow_raw && (e1 == 'N' && e2 == 'E' && e3 == 'F');
}

static inline bool wd_is_photo_name(const char *name) {
    return wd_is_photo_name_ext(name, false);
}

/* Validate & patch KBOOT.SH buffer in place:
 * - Enforces LaMainApp 36 B BSS safety guard: MUST begin with "sh eval " (4-byte first token!)
 * - Trims trailing CR/LF/space and enforces trailing '&' (non-blocking Ch0 execution)
 * - Replaces exact 10-char sentinel "0x00000000" with "0x%08x" (shm_off, page-aligned)
 * Returns patched string length (>0) on success, or 0 on validation failure.
 */
static inline size_t wd_patch_kboot_sh(char *buf, size_t len, uint32_t shm_off) {
    if (!buf || len < 32 || (shm_off & 0xFFFu) != 0) return 0;
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r' ||
                       buf[len - 1] == ' '  || buf[len - 1] == '\t')) {
        len--;
    }
    if (len < 32) return 0;
    buf[len] = '\0';
    /* Enforce "sh eval " prefix so LaMainApp 0x402BC8 copies only 5 bytes ("eval\0") into 36 B slot! */
    static const char prefix[] = "sh eval ";
    for (size_t i = 0; i < 8; i++) {
        if (buf[i] != prefix[i]) return 0;
    }
    if (buf[len - 1] != '&') return 0;
    /* Find exact sentinel "0x00000000" */
    static const char sentinel[] = "0x00000000";
    size_t pos = len;
    for (size_t i = 8; i + 10 <= len; i++) {
        bool match = true;
        for (size_t j = 0; j < 10; j++) {
            if (buf[i + j] != sentinel[j]) { match = false; break; }
        }
        if (match) { pos = i; break; }
    }
    if (pos == len) return 0;
    static const char hex[] = "0123456789abcdef";
    buf[pos + 0] = '0';
    buf[pos + 1] = 'x';
    for (unsigned i = 0; i < 8; i++) {
        buf[pos + 2 + i] = hex[(shm_off >> (28u - 4u * i)) & 0xFu];
    }
    return len;
}

/* Format IPv4 + port as "A.B.C.D:PORT" into dst (freestanding). */
static inline unsigned wd_fmt_u32(char *dst, unsigned pos, unsigned cap, uint32_t v) {
    char tmp[12];
    unsigned n = 0;
    do { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; } while (v && n < 12);
    while (n && pos + 1 < cap) dst[pos++] = tmp[--n];
    if (pos < cap) dst[pos] = '\0';
    return pos;
}

static inline unsigned wd_fmt_ip_port(char *dst, unsigned cap, uint32_t ip_be32, uint32_t port) {
    unsigned pos = 0;
    for (unsigned i = 0; i < 4; i++) {
        if (i && pos + 1 < cap) dst[pos++] = '.';
        pos = wd_fmt_u32(dst, pos, cap, (ip_be32 >> (24u - 8u * i)) & 0xFFu);
    }
    if (pos + 1 < cap) dst[pos++] = ':';
    pos = wd_fmt_u32(dst, pos, cap, port);
    return pos;
}

static inline uint32_t wd_parse_pin_u32(const char *pin) {
    if (!pin) return 0;
    uint32_t v = 0;
    unsigned digits = 0;
    for (unsigned i = 0; i < 10 && pin[i]; i++) {
        if (pin[i] < '0' || pin[i] > '9') return 0;
        v = v * 10u + (uint32_t)(pin[i] - '0');
        digits++;
    }
    return (digits >= 4 && digits <= 8) ? v : 0u;
}

/* R235 C-1 + R267 C-4 guard: NEVER free 256 KiB share_mem after Ch0 dispatch without a
 * release-ordered, exact-seq KSHM_STATE_EXITED acknowledgement from kboot!
 */
static inline bool wd_is_confirmed_exit_ack(uint32_t expected_seq, uint32_t magic,
                                            uint32_t ack_seq, uint32_t state) {
    return (magic == 0x4B535441u /* KSHM_STAT_MAGIC */) &&
           (ack_seq == expected_seq) &&
           (state == 6u /* KSHM_STATE_EXITED */);
}

static inline bool wd_can_free_shm(bool ch0_dispatched, bool kboot_up, bool exited_ack) {
    if (!ch0_dispatched) return true;
    return kboot_up && exited_ack;
}

/* R235 M-1 guard: Transient format/SAFE pauses must NOT terminate the worker thread. */
static inline bool wd_should_exit_worker(bool runtime_alive, bool card_ok) {
    (void)card_ok;
    return !runtime_alive;
}

/* R235 M-2 guard: Power-off drain completes only when no card IO or active session remains. */
static inline bool wd_drain_complete(uint32_t in_card_io, uint32_t active, uint32_t task_started) {
    return !in_card_io && !active && !task_started;
}

/* R230 Round 3/4 (WD_01b + R239-M2 fix) guard: Decide whether a W(0x6a8)==1 standby pause
 * may recover back to live mode (CAS W(0x6a8): 1->0 + re-arm routes).
 * Threshold is 1500 ms when saw_ev11==false so slow synchronous event 11 callbacks (350-1000 ms)
 * NEVER prematurely re-arm mid-event-11 or suppress NOR setting W(0x6cc)=1.
 * Returns:
 *   0 = stay paused (standby active: W(0x6cc)==1, or <1500ms settle window when saw_ev11==false)
 *   1 = recover (wake/cancel confirmed: W(0x6cc)==0, owner live, not aborted, producer not stopped)
 *  -1 = permanent retire (card aborted/lost, W(0x6a8)==2, or fatal stop)
 */
#define WD_STANDBY_FAST_BOUNCE_MS 1500u
#define WD_PRODUCER_STOP_TIMEOUT_MS 5000u

static inline int wd_standby_decision(uint32_t stop_req, uint32_t cc, bool saw_ev11,
                                      uint64_t elapsed_ms, bool owner_ok, bool aborted,
                                      uint8_t producer_stopped) {
    if (aborted || !owner_ok || stop_req > 1u) return -1;
#ifdef Z5_V060
    /* A producer-only pause may precede event 11 on a warm abort.
     * Escalate to full v060_shutdown_retire() if it persists past timeout. */
    if (producer_stopped) return elapsed_ms >= WD_PRODUCER_STOP_TIMEOUT_MS ? -1 : 0;
#else
    if (producer_stopped) return -1;
#endif
    if (stop_req != 1u) return -1;
    if (cc != 0u) return 0;
    if (saw_ev11 || elapsed_ms >= WD_STANDBY_FAST_BOUNCE_MS) return 1;
    return 0;
}

/* =========================================================================
 * Route 1 Phase 1: Pure-C Clean-Room Helpers (Freestanding & Host-Testable)
 *   1. FENESTRA/WIFI.CFG INI/line parser (up to 4 prioritized networks)
 *   2. ctrlWM BORROW vs OWNER arbitration & ordered NET_DOWN barrier
 *   3. +0U Playback Current Photo resolver (0xA0338AC30 / 0x4810 -> pair split -> path/size)
 *   4. Stage-1 WIFI: & Stage-2 URL QR payload formatters
 * ========================================================================= */

enum wd_cfg_mode {
    WD_CFG_AUTO   = 0,  /* Mode A STA -> 2.5s auto-fallback Mode B 5GHz AP */
    WD_CFG_STA    = 1,  /* Mode A STA only */
    WD_CFG_AP     = 2,  /* Mode B 5GHz AP + 2-stage QR (no CNA) */
    WD_CFG_PORTAL = 3   /* Mode B 5GHz AP + Legacy HTTP Captive Portal */
};

typedef struct {
    char     ssid[36];
    char     psk[68];
    uint32_t priority;
} WdWifiNet;

typedef struct {
    uint8_t   mode;            /* enum wd_cfg_mode */
    uint8_t   ap_band;         /* 0=auto(5G->2G), 1=5G, 2=2G */
    uint8_t   net_count;       /* 0..4 */
    uint8_t   has_country;
    uint8_t   p2f_mode;        /* R256: 0=off, 1=protect, 2=protect_or_star */
    uint8_t   has_p2f;         /* 1 if WIFI.CFG explicitly specified p2f= */
    uint8_t   pad_cfg[2];
    uint32_t  sta_timeout_ms;  /* default 2500 */
    uint32_t  regrev;          /* default 81 when country="XT" */
    char      country[4];      /* optional 2-char country code */
    char      ap_prefix[24];   /* default "Z5II-" */
    WdWifiNet nets[4];
} WdWifiCfg;

/* R246 M-1: Strictly restrict AP SSID prefix to [A-Za-z0-9_-] so WIFI: QR delimiters
 * (':', ',', ';', '\\', '"', etc.) can NEVER be injected. */
static inline bool wd_safe_ap_prefix(const char *s, size_t len) {
    if (!s || len == 0u || len > 16u) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

/* R246 C-1: Map optional 2-char country code ONLY to verified C120 ROM-resident
 * NUL-terminated strings (NEVER pass an SD Port RAM pointer into ctrlWM!).
 * Returns 0 (NULL -> stock AA/7) for unrecognized codes.
 */
static inline uintptr_t wd_rom_country_va(const char cc[3]) {
    if (!cc || !cc[0] || !cc[1] || cc[2] != '\0') return 0u;
    char a = wd_upper(cc[0]), b = wd_upper(cc[1]);
    if (a == 'U' && b == 'S') return 0x41C4B1E4ull;
    if (a == 'J' && b == 'P') return 0x42A07052ull;
    if (a == 'C' && b == 'N') return 0x41793128ull;
    if (a == 'G' && b == 'B') return 0x43A840DCull;
    if (a == 'D' && b == 'E') return 0x41C44FD4ull;
    if (a == 'E' && b == 'U') return 0x4171D9F4ull;
    if (a == 'A' && b == 'A') return 0x41906E2Cull;
    if (a == 'K' && b == 'R') return 0x4171D8E4ull;
    if (a == 'T' && b == 'W') return 0x402A16A3ull;
    return 0u;
}

/* R246 C-2: Validate playback object key volume slot BEFORE calling 0x4087758C / 0x40880BA0!
 * P0 0x40888128 extracts vol = (key >> 29) & 3; 0x40880BA0 dereferences
 * *(uintptr_t *)(0xA04A7FEC0 + vol*8) WITHOUT NULL check -> 0x00222138 Data Abort if NULL!
 * Phase 1 also enforces vol == (boot_drive - 'A') so cross-slot B:\ photos cannot bypass
 * the boot-slot eject guard.
 */
static inline bool wd_pb_vol_guard(uint32_t key, char boot_drive,
                                   uintptr_t vol0_ptr, uintptr_t vol1_ptr) {
    if (key == 0u) return false;
    uint32_t vol = (key >> 29) & 3u;
    if (vol > 1u) return false;
    char bd = wd_upper(boot_drive);
    if (bd != 'A' && bd != 'B') return false;
    if (vol != (uint32_t)(bd - 'A')) return false;
    uintptr_t slot_ptr = (vol == 0u) ? vol0_ptr : vol1_ptr;
    return slot_ptr != 0u;
}

static inline bool wd_safe_ascii_val(const char *s, size_t len, bool allow_space) {
    if (len == 0) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < (allow_space ? 0x20u : 0x21u) || c > 0x7Eu) return false;
        if (c == '"' || c == '\\' || c == ';' || c == '`') return false;
    }
    return true;
}

static inline bool wd_streq_ci(const char *a, size_t alen, const char *b) {
    size_t i = 0;
    while (i < alen && b[i]) {
        if (wd_upper(a[i]) != wd_upper(b[i])) return false;
        i++;
    }
    return i == alen && b[i] == '\0';
}

static inline uint32_t wd_parse_u32_slice(const char *s, size_t len, bool *ok) {
    if (!s || len == 0 || len > 10) { if (ok) *ok = false; return 0; }
    uint32_t v = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') { if (ok) *ok = false; return 0; }
        v = v * 10u + (uint32_t)(s[i] - '0');
    }
    if (ok) *ok = true;
    return v;
}

static inline void wd_wifi_cfg_init(WdWifiCfg *cfg) {
    if (!cfg) return;
    for (size_t i = 0; i < sizeof(*cfg); i++) ((uint8_t *)cfg)[i] = 0;
    cfg->mode = WD_CFG_AUTO;
    cfg->ap_band = 0u;
    cfg->sta_timeout_ms = 2500u;
    cfg->ap_prefix[0] = 'Z'; cfg->ap_prefix[1] = '5'; cfg->ap_prefix[2] = 'I';
    cfg->ap_prefix[3] = 'I'; cfg->ap_prefix[4] = '-'; cfg->ap_prefix[5] = '\0';
}

/* Parse FENESTRA/WIFI.CFG text buffer (<= 4 KiB). Supports [net1..4] sections or flat
 * ssid=/psk= pairs, global mode=auto|sta|ap|portal, ap_band=auto|5g|2g, ap_prefix=...,
 * sta_timeout_ms=..., country=XX, regrev=N. Sorts networks descending by priority.
 */
static inline void wd_parse_wifi_cfg(const char *buf, size_t len, WdWifiCfg *cfg) {
    wd_wifi_cfg_init(cfg);
    if (!buf || len == 0 || !cfg) return;
    if (len > 4096u) len = 4096u;

    int cur_net = -1;
    uint32_t next_default_prio = 100u;
    size_t pos = 0;
    while (pos < len) {
        size_t lstart = pos;
        while (pos < len && buf[pos] != '\n' && buf[pos] != '\r') pos++;
        size_t lend = pos;
        while (pos < len && (buf[pos] == '\n' || buf[pos] == '\r')) pos++;

        /* Trim leading/trailing spaces & tabs */
        while (lstart < lend && (buf[lstart] == ' ' || buf[lstart] == '\t')) lstart++;
        while (lend > lstart && (buf[lend - 1] == ' ' || buf[lend - 1] == '\t')) lend--;
        if (lstart >= lend || buf[lstart] == '#' || buf[lstart] == ';') continue;

        /* Section header [...] */
        if (buf[lstart] == '[' && buf[lend - 1] == ']') {
            size_t slen = (lend - 1) - (lstart + 1);
            const char *sname = buf + lstart + 1;
            if (wd_streq_ci(sname, slen, "global")) {
                cur_net = -1;
            } else if (slen >= 3 && wd_streq_ci(sname, 3, "net")) {
                if (cfg->net_count < 4u) {
                    cur_net = (int)cfg->net_count;
                    cfg->nets[cur_net].ssid[0] = '\0';
                    cfg->nets[cur_net].psk[0] = '\0';
                    cfg->nets[cur_net].priority = next_default_prio;
                    if (next_default_prio >= 10u) next_default_prio -= 10u;
                } else {
                    cur_net = 99; /* full */
                }
            }
            continue;
        }

        /* key=value */
        size_t eq = lstart;
        while (eq < lend && buf[eq] != '=') eq++;
        if (eq == lstart || eq >= lend) continue;
        size_t kstart = lstart, kend = eq;
        while (kend > kstart && (buf[kend - 1] == ' ' || buf[kend - 1] == '\t')) kend--;
        size_t vstart = eq + 1, vend = lend;
        while (vstart < vend && (buf[vstart] == ' ' || buf[vstart] == '\t')) vstart++;
        /* Strip inline comment only for non-psk/non-ssid keys */
        const char *k = buf + kstart;
        size_t klen = kend - kstart;
        const char *v = buf + vstart;
        size_t vlen = vend - vstart;

        if (wd_streq_ci(k, klen, "ssid")) {
            if (cur_net < 0 || (cur_net < 4 && cfg->nets[cur_net].ssid[0] != '\0')) {
                if (cfg->net_count < 4u) {
                    cur_net = (int)cfg->net_count;
                    cfg->nets[cur_net].priority = next_default_prio;
                    if (next_default_prio >= 10u) next_default_prio -= 10u;
                } else {
                    cur_net = 99;
                }
            }
            if (cur_net >= 0 && cur_net < 4 && vlen >= 1u && vlen <= 32u &&
                wd_safe_ascii_val(v, vlen, true)) {
                for (size_t i = 0; i < vlen; i++) cfg->nets[cur_net].ssid[i] = v[i];
                cfg->nets[cur_net].ssid[vlen] = '\0';
                if ((uint8_t)(cur_net + 1) > cfg->net_count) cfg->net_count = (uint8_t)(cur_net + 1);
            }
        } else if (wd_streq_ci(k, klen, "psk")) {
            if (cur_net >= 0 && cur_net < 4 && vlen >= 8u && vlen <= 63u &&
                wd_safe_ascii_val(v, vlen, true)) {
                for (size_t i = 0; i < vlen; i++) cfg->nets[cur_net].psk[i] = v[i];
                cfg->nets[cur_net].psk[vlen] = '\0';
            }
        } else if (wd_streq_ci(k, klen, "priority")) {
            bool ok = false;
            uint32_t pr = wd_parse_u32_slice(v, vlen, &ok);
            if (ok && cur_net >= 0 && cur_net < 4) cfg->nets[cur_net].priority = pr;
        } else if (wd_streq_ci(k, klen, "mode")) {
            if (wd_streq_ci(v, vlen, "auto")) cfg->mode = WD_CFG_AUTO;
            else if (wd_streq_ci(v, vlen, "sta")) cfg->mode = WD_CFG_STA;
            else if (wd_streq_ci(v, vlen, "ap")) cfg->mode = WD_CFG_AP;
            else if (wd_streq_ci(v, vlen, "portal")) cfg->mode = WD_CFG_PORTAL;
        } else if (wd_streq_ci(k, klen, "ap_band")) {
            if (wd_streq_ci(v, vlen, "auto")) cfg->ap_band = 0u;
            else if (wd_streq_ci(v, vlen, "5g")) cfg->ap_band = 1u;
            else if (wd_streq_ci(v, vlen, "2g")) cfg->ap_band = 2u;
        } else if (wd_streq_ci(k, klen, "sta_timeout_ms")) {
            bool ok = false;
            uint32_t t = wd_parse_u32_slice(v, vlen, &ok);
            if (ok && t >= 500u && t <= 15000u) cfg->sta_timeout_ms = t;
        } else if (wd_streq_ci(k, klen, "ap_prefix")) {
            if (wd_safe_ap_prefix(v, vlen)) {
                for (size_t i = 0; i < vlen; i++) cfg->ap_prefix[i] = v[i];
                cfg->ap_prefix[vlen] = '\0';
            }
        } else if (wd_streq_ci(k, klen, "country")) {
            if (vlen == 2u && wd_upper(v[0]) >= 'A' && wd_upper(v[0]) <= 'Z' &&
                wd_upper(v[1]) >= 'A' && wd_upper(v[1]) <= 'Z') {
                cfg->country[0] = wd_upper(v[0]);
                cfg->country[1] = wd_upper(v[1]);
                cfg->country[2] = '\0';
                cfg->has_country = 1u;
            }
        } else if (wd_streq_ci(k, klen, "regrev")) {
            bool ok = false;
            uint32_t rv = wd_parse_u32_slice(v, vlen, &ok);
            if (ok && rv <= 999u) cfg->regrev = rv;
        } else if (wd_streq_ci(k, klen, "p2f")) {
            if (wd_streq_ci(v, vlen, "off") || wd_streq_ci(v, vlen, "0")) {
                cfg->p2f_mode = 0u;
                cfg->has_p2f = 1u;
            } else if (wd_streq_ci(v, vlen, "protect") || wd_streq_ci(v, vlen, "1")) {
                cfg->p2f_mode = 1u;
                cfg->has_p2f = 1u;
            } else if (wd_streq_ci(v, vlen, "star") || wd_streq_ci(v, vlen, "both") ||
                       wd_streq_ci(v, vlen, "protect_or_star") || wd_streq_ci(v, vlen, "2")) {
                cfg->p2f_mode = 2u;
                cfg->has_p2f = 1u;
            }
        }
    }

    /* Compact out any network missing SSID or PSK, then sort descending by priority */
    uint8_t valid = 0;
    for (uint8_t i = 0; i < cfg->net_count && i < 4u; i++) {
        if (cfg->nets[i].ssid[0] && cfg->nets[i].psk[0]) {
            if (valid != i) cfg->nets[valid] = cfg->nets[i];
            valid++;
        }
    }
    cfg->net_count = valid;
    for (uint8_t i = 0; i < cfg->net_count; i++) {
        for (uint8_t j = (uint8_t)(i + 1u); j < cfg->net_count; j++) {
            if (cfg->nets[j].priority > cfg->nets[i].priority) {
                WdWifiNet tmp = cfg->nets[i];
                cfg->nets[i] = cfg->nets[j];
                cfg->nets[j] = tmp;
            }
        }
    }
}

/* Passive decision remains valid for every model and the SD kill switch.
 * Only the C120 v060 worker may acquire a fresh Wi-Fi lease below. */
static inline uint32_t wd_radio_arbitrate(uint8_t wm_init, uint8_t wm_flags,
                                          bool linux_suspended, bool no_autowifi_flg) {
    (void)no_autowifi_flg;
    if (linux_suspended) return 0u;
    if (wm_init != 0u && (wm_flags & 0x02u) != 0u) return 1u; /* BORROW: stock Wi-Fi UP */
    return 0u;
}

/* R266 [C-2]: Strict BORROW usability gate.
 * When radio_owner == BORROW (and !allow_lo), ONLY serve if KSHM_CMD_WIFI_QUERY with matching
 * ack_seq == expected_seq confirmed KSHM_WIFI_UP AND a non-zero, non-loopback IPv4 address!
 * Otherwise IMMEDIATELY return WD_STATE_NO_WIFI — NEVER fall through to STA/AP or NET_DOWN!
 */
static inline bool wd_borrow_query_usable(uint32_t expected_seq, uint32_t ack_seq,
                                          uint32_t wifi_state, uint32_t wlan_ip_be32) {
    return (ack_seq == expected_seq) &&
           (wifi_state == 1u /* KSHM_WIFI_UP */) &&
           (wlan_ip_be32 != 0u) &&
           (((wlan_ip_be32 >> 24) & 0xFFu) != 127u);
}

/* R237 R-2 ordered teardown barrier: NEVER call wm_radio_off unless we are OWNER
 * AND Linux kboot confirmed genuine KSHM_STATE_NET_DOWN (all daemons reaped & wlan0 down)!
 */
static inline bool wd_can_radio_off(uint32_t radio_owner, bool net_down_ack) {
    return (radio_owner == 2u) && net_down_ack;
}

/* R265 [P0-1] + R266 [C-3]: Strict 5-condition PMIC rail power-off guard.
 * 0x40D10CE4 -> 0x40D11C4C can power down BT alongside Wi-Fi! NEVER cut BCM43455 rail unless ALL 5 hold:
 *   (a) rail_owner == true (WE exclusively powered rail on)
 *   (b) radio_owner == WD_RADIO_OWNER_ON (2u)
 *   (c) net_down_ack == true (kboot confirmed genuine NET_DOWN)
 *   (d) radio_off_ok == true (radio_off completed cleanly & ctrlWM idle)
 *   (e) (wm_flags & 0x03u) == 0u (BOTH BT bit 0 AND Wi-Fi bit 1 strictly zero!)
 */
static inline bool wd_can_rail_off(bool rail_owner, uint32_t radio_owner,
                                   bool net_down_ack, bool radio_off_ok,
                                   uint8_t wm_flags) {
    return rail_owner &&
           (radio_owner == 2u) &&
           net_down_ack &&
           radio_off_ok &&
           ((wm_flags & 0x03u) == 0u);
}

#if defined(Z5_V060) && !defined(Z5_WD_QEMU_LOOPBACK)
/* C 1.20 40d10dd4 copies 40 bytes. No BT, BD address, GATT or borrowed
 * pointers. 40d11a04 substitutes stock AA/7 when country is NULL. */
typedef struct {
    uint8_t bt, wifi, pad[2];
    uint32_t mode;
    uint64_t country;
    uint32_t regrev;
    uint8_t phase, warm_bt, reserved[2];
    uint64_t bd_addr;
    uint8_t gatt, tail[7];
} WdWmOn;
_Static_assert(sizeof(WdWmOn)==40 && offsetof(WdWmOn,wifi)==1 &&
               offsetof(WdWmOn,mode)==4 && offsetof(WdWmOn,country)==8 &&
               offsetof(WdWmOn,regrev)==16 && offsetof(WdWmOn,phase)==20 &&
               offsetof(WdWmOn,warm_bt)==21 && offsetof(WdWmOn,bd_addr)==24 &&
               offsetof(WdWmOn,gatt)==32, "C120 ctrlWM request");

typedef struct {
    uint8_t rail, flags;
    bool busy, stopping;
} WdWmStatus;
typedef struct {
    bool rail_owner, radio_owner, sleep;
} WdWmLease;
enum { WD_WM_RAIL, WD_WM_ON, WD_WM_OFF };
typedef enum { WD_WM_SKIPPED, WD_WM_FAILED, WD_WM_OK } WdWmResult;
typedef struct {
    WdWmStatus (*read)(void);
    WdWmResult (*call)(unsigned command, const void *request);
    void (*inhibit)(bool on);
    bool (*cancelled)(void);
} WdWmOps;

/* Worker only. The ROM serializes dispatch, not the subsequent wait. A
 * live callback slot or a stock power transition vetoes a new command. */
static inline unsigned wd_wm_begin(WdWmLease *lease, const WdWmOps *ops,
                                   bool passive, uint8_t phase) {
    WdWmStatus s=ops->read();
    if (s.stopping || ops->cancelled()) return 0;
    unsigned borrow=wd_radio_arbitrate(s.rail,s.flags,false,passive);
    if (!borrow && (passive || s.busy || (!s.rail && s.flags))) return 0;
    ops->inhibit(true);
    lease->sleep=true;
    if (borrow) return borrow;
    s=ops->read();
    if (s.stopping || s.busy || (s.flags & 2) || ops->cancelled()) return 0;
    if (!s.rail) {
        const uint32_t on=0;
        if (s.flags || ops->call(WD_WM_RAIL,&on)!=WD_WM_OK) return 0;
        lease->rail_owner=true;
    }
    s=ops->read();
    if (!s.rail || s.stopping || s.busy || (s.flags & 2) || ops->cancelled()) return 0;
    const WdWmOn req={.wifi=1, .mode=1, .regrev=UINT32_MAX, .phase=phase};
    WdWmResult result=ops->call(WD_WM_ON,&req);
    if (result==WD_WM_SKIPPED) return 0;
    s=ops->read();
    /* 40d11adc also sets bit 1 on retry exhaustion. Clean up that partial
     * start, but never treat it as usable without a positive sync result. */
    lease->radio_owner=s.rail && (s.flags & 2);
    return result==WD_WM_OK && lease->radio_owner && !s.stopping && !ops->cancelled() ? 2u : 0u;
}

/* KBOOT appends four MAC digits but generates a fresh WPA key each
 * time. Distinguish default SSIDs so the phone cannot reuse a stale key.
 * This public tag is unrelated to the random key and download token. */
static inline void wd_ap_session_prefix(WdWifiCfg *cfg, uint32_t tag) {
    static const char hex[]="0123456789ABCDEF";
    static const char name[]="Z5II-";
    for (unsigned i=0;i<sizeof name;i++)
        if (cfg->ap_prefix[i]!=name[i]) return;
    for (unsigned i=0;i<4;i++) cfg->ap_prefix[5+i]=hex[(tag>>(12-4*i))&15u];
    cfg->ap_prefix[9]='-';
    cfg->ap_prefix[10]=0;
}

/* KBOOT outputs a generated WPA key and 4-byte hex URL token. Reject its
 * deterministic entropy-error sentinels before staging any photo. */
static inline bool wd_ap_ready(uint32_t wifi, uint32_t ip, const char *ssid,
                                const char *psk, const char *token) {
    return wifi==1u && ip==0xc0a82a01u && ssid[0] && wd_strlen(ssid,33)<=32u &&
           wd_strlen(psk,9)==8u && wd_strlen(token,9)==8u &&
           wd_strcasecmp_ascii(psk,"7K4M9P2R") && wd_strcasecmp_ascii(token,"a1b2c3d4");
}

/* Fail closed on either missing Linux barrier. No radio command on
 * standby/shutdown, even when the signal arrives between the two calls. */
static inline bool wd_wm_end(WdWmLease *lease, const WdWmOps *ops,
                             bool down, bool exited, bool fast) {
    bool ok=true;
    if (!fast && (lease->rail_owner || lease->radio_owner)) {
        WdWmStatus s=ops->read();
        ok=down && exited && !s.busy && !s.stopping;
        if (ok && lease->radio_owner && s.rail && (s.flags & 2)) {
            const uint8_t off[3]={0,1,0};
            ok=ops->call(WD_WM_OFF,off)==WD_WM_OK;
            s=ops->read();
            ok=ok && !(s.flags & 2);
        }
        if (ok && lease->rail_owner && s.rail && !s.flags && !s.busy && !s.stopping) {
            const uint32_t off=1;
            ok=ops->call(WD_WM_RAIL,&off)==WD_WM_OK && !ops->read().rail;
        }
    }
    if (lease->sleep) ops->inhibit(false);
    *lease=(WdWmLease){0};
    return ok;
}
#endif

/* R265 [P0-2]: Active BORROW preemption check — when stock Wi-Fi drops (e.g. PC USB-C PTP plug-in
 * triggers native wm_radio_off/LaIfCtrl CMD[1]), immediately tear down kboot + share_mem!
 */
static inline bool wd_should_preempt_borrow(uint32_t radio_owner, bool allow_lo,
                                            uint8_t wm_init, uint8_t wm_flags) {
    return !allow_lo && (radio_owner == 1u) && (wm_init == 0u || (wm_flags & 0x02u) == 0u);
}

/* R266 [H-1]: P2F DONE -> OFF resident connection teardown check.
 * When user toggles p2f_mode to OFF (0) while worker is idle with a resident kboot/OWNER conn,
 * tear down immediately instead of leaking kboot & share_mem!
 */
static inline bool wd_should_teardown_p2f_off(uint32_t p2f_mode, bool conn_resident,
                                              uint32_t wd_state, uint32_t start_req) {
    if (p2f_mode != 0u || !conn_resident || start_req != 0u) return false;
    return (wd_state == 6u /* DONE */ || wd_state == 0u /* OFF */ ||
            wd_state == 4u /* NO_WIFI */ || wd_state == 8u /* ERROR */);
}

/* R266 [H-1]: Single-writer toggle arbitration with strict stop-priority.
 * GUI calls this to decide request action WITHOUT mutating wd.state or clobbering stop_req!
 * Returns:
 *   0 = ignore (stop_req pending, BOOTING/STOPPING, teardown in flight, or start_req already pending)
 *   1 = set start_req = 1 (terminal state with stop_req == 0; DONE allows fresh start on resident P2F conn)
 *   2 = set stop_req = 1  (actively booting/streaming/serving/discovering session)
 */
static inline uint32_t wd_toggle_action(uint32_t state, uint32_t start_req,
                                        uint32_t stop_req, uint32_t active) {
    if (stop_req != 0u || state == 1u /* BOOTING */ || state == 7u /* STOPPING */) return 0u;
    bool terminal = (state == 0u /* OFF */ || state == 6u /* DONE */ ||
                     state == 8u /* ERROR */ || state == 4u /* NO_WIFI */);
    if (terminal) {
        if (start_req != 0u) return 0u;                   /* Start already queued */
        if (state != 6u /* DONE */ && active != 0u) return 0u; /* Prior teardown still draining */
        return 1u;                                        /* Fresh start */
    }
    return 2u;                                            /* Running/serving/discovering -> request stop */
}

/* R266 [M-2]: Auto-flip Stage 1 -> Stage 2 on DHCP lease AT MOST ONCE per session!
 * If the user manually flips back to Stage 1 via OK, subsequent polls MUST NOT snap back to Stage 2.
 */
static inline bool wd_should_auto_flip_s2(bool *auto_flipped_s2, uint32_t cur_stage,
                                          uint32_t ap_client_count, bool s2_ready) {
    if (!auto_flipped_s2 || *auto_flipped_s2) return false;
    if (cur_stage != 1u || ap_client_count == 0u || !s2_ready) return false;
    *auto_flipped_s2 = true;
    return true;
}

/* R237 §5.1 +0U Playback Current Photo Auto-Inheritance (testable with mock ops in host ASan tests).
 * Verified P0 C1.20 ABI:
 *   - 0xA0338AC30: cached playback object key 0x4810 saved by U57 0x40395A90 on MENU entry
 *   - 0x403F8D44(0x4810): live playback object key getter
 *   - 0x40888148(key): object type (0=JPG, 1=HIF, 2=NEF, 14=RAW+JPG/HIF pair)
 *   - 0x4087758C(&key) / 0x40880BA0(query, &out_key): pair splitter (returns 0x04320080 on OK)
 *   - 0x4088815C(key): single-file key validator (returns non-zero iff valid & type < 9)
 *   - 0x4087FA44(key, path_buf): resolves full ASCII path "A:\DCIM\..." (returns 0x04320080)
 *   - 0x40878018(key, &size64): resolves exact 64-bit file size (returns 0x04320080)
 */
#define WD_PB_STATUS_OK 0x04320080u

typedef struct {
    uint32_t (*read_menu_cache)(void *ctx);
    uint32_t (*prop_get_4810)(void *ctx);
    bool     (*vol_ready)(void *ctx, uint32_t key);
    uint32_t (*key_type)(void *ctx, uint32_t key);
    bool     (*split_pair)(void *ctx, uint32_t key, uint32_t mask, uint32_t *out_key);
    bool     (*key_valid)(void *ctx, uint32_t key);
    bool     (*resolve_path)(void *ctx, uint32_t key, char *out_path, size_t cap);
    bool     (*resolve_size)(void *ctx, uint32_t key, uint64_t *out_size);
    char     guard_drive; /* 'A' or 'B' (if non-zero, rejects cross-slot paths!) */
} WdPbOps;

typedef struct {
    uint32_t key;
    uint32_t type;        /* 0=JPG, 1=HIF, 2=NEF */
    uint64_t file_size;
    char     path[96];
    char     name[64];
    bool     was_pair;
} WdPbResolved;

static inline bool wd_extract_basename(const char *path, char *name_out, size_t cap) {
    if (!path || !name_out || cap < 6) return false;
    size_t len = wd_strlen(path, 95);
    if (len < 8) return false;
    if ((wd_upper(path[0]) != 'A' && wd_upper(path[0]) != 'B') ||
        path[1] != ':' || path[2] != '\\') return false;
    size_t last_sep = 0;
    for (size_t i = 0; i < len; i++) {
        if (path[i] == '\\' || path[i] == '/') last_sep = i;
    }
    const char *base = path + last_sep + 1;
    size_t blen = len - (last_sep + 1);
    if (blen < 5 || blen >= cap) return false;
    for (size_t i = 0; i < blen; i++) name_out[i] = base[i];
    name_out[blen] = '\0';
    return true;
}

static inline bool wd_resolve_playback_key(const WdPbOps *ops, void *ctx,
                                           uint32_t key, bool prefer_raw, WdPbResolved *out) {
    if (!ops || !out) return false;
    for (size_t i = 0; i < sizeof(*out); i++) ((uint8_t *)out)[i] = 0;

    if (key == 0u) return false;
    /* R246 C-2: Validate volume slot pointer & boot-slot match BEFORE calling pair split! */
    if (ops->vol_ready && !ops->vol_ready(ctx, key)) return false;

    uint32_t ktype = ops->key_type ? ops->key_type(ctx, key) : (key & 0xFu);
    if (ktype == 0x0Fu) ktype = 0x0Eu;
    if (ktype == 0x0Eu) {
        out->was_pair = true;
        uint32_t resolved_key = 0u;
        uint32_t pref_mask = prefer_raw ? 0x004u : 0x003u; /* bit2=NEF, bit0|bit1=JPG|HIF */
        bool split_ok = false;
        if (ops->split_pair) {
            split_ok = ops->split_pair(ctx, key, pref_mask, &resolved_key);
            if (!split_ok) split_ok = ops->split_pair(ctx, key, 0x1FFu, &resolved_key);
        }
        if (!split_ok || resolved_key == 0u) return false;
        key = resolved_key;
        if (ops->vol_ready && !ops->vol_ready(ctx, key)) return false;
        ktype = ops->key_type ? ops->key_type(ctx, key) : (key & 0xFu);
    }

    /* Accept JPG (0), HIF (1), NEF (2) only */
    if (ktype > 2u) return false;
    if (ops->key_valid && !ops->key_valid(ctx, key)) return false;

    char pbuf[96];
    pbuf[0] = '\0';
    if (!ops->resolve_path || !ops->resolve_path(ctx, key, pbuf, sizeof(pbuf))) return false;
    if (ops->guard_drive && wd_upper(pbuf[0]) != wd_upper(ops->guard_drive)) return false;
    char nbuf[64];
    if (!wd_extract_basename(pbuf, nbuf, sizeof(nbuf))) return false;
    if (!wd_is_photo_name_ext(nbuf, true)) return false;

    uint64_t fsz = 0;
    if (!ops->resolve_size || !ops->resolve_size(ctx, key, &fsz) || fsz == 0u || fsz > 0x7FFFFFFFull)
        return false;

    out->key = key;
    out->type = ktype;
    out->file_size = fsz;
    for (size_t i = 0; i < sizeof(out->path) - 1u && pbuf[i]; i++) out->path[i] = pbuf[i];
    for (size_t i = 0; i < sizeof(out->name) - 1u && nbuf[i]; i++) out->name[i] = nbuf[i];
    return true;
}

static inline bool wd_resolve_playback_photo(const WdPbOps *ops, void *ctx,
                                             bool prefer_raw, WdPbResolved *out) {
    if (!ops || !out) return false;
    for (size_t i = 0; i < sizeof(*out); i++) ((uint8_t *)out)[i] = 0;

    /* Prefer 0xA0338AC30 (cached on Playback->MENU entry); fallback to live 0x4810 */
    uint32_t key = ops->read_menu_cache ? ops->read_menu_cache(ctx) : 0u;
    if (key == 0u && ops->prop_get_4810) {
        key = ops->prop_get_4810(ctx);
    }
    return wd_resolve_playback_key(ops, ctx, key, prefer_raw, out);
}

/* Wi-Fi QR fields use the scanner escape rules. Never encode a truncated
 * credential or emit an unterminated field when the buffer fills. */
static inline unsigned wd_format_wifi_qr(char *dst, unsigned cap,
                                         const char *ssid, const char *psk) {
    if (!dst || !cap) return 0;
    dst[0]=0;
    if (!ssid || !ssid[0] || !psk || !psk[0]) return 0;
#ifdef Z5_V060
    const char *parts[]={"WIFI:T:WPA;S:",ssid,";P:",psk,";;"};
#else
    const char *parts[]={"WIFI:S:",ssid,";T:WPA;P:",psk,";;"};
#endif
    unsigned pos=0;
    for (unsigned i=0;i<5;i++) {
        for (const char *p=parts[i];*p;p++) {
            char c=*p;
            bool esc=(i&1u) && (c=='\\' || c==';' || c==',' || c==':' || c=='"');
            if ((unsigned char)c<32u || pos+1u+esc>=cap) { dst[0]=0; return 0; }
            if (esc) dst[pos++]='\\';
            dst[pos++]=c;
        }
    }
    dst[pos]=0;
    return pos;
}

/* Format Stage-2 WebDrop URL QR string: http://<ip>:<port>/?t=<token> (or without ?t= if empty) */
static inline unsigned wd_format_url_qr(char *dst, unsigned cap,
                                        uint32_t ip_be32, uint32_t port,
                                        const char *token) {
    if (!dst || cap < 32 || !ip_be32) return 0;
    static const char pre[] = "http://";
    unsigned pos = 0;
    for (unsigned i = 0; pre[i] && pos + 1 < cap; i++) dst[pos++] = pre[i];
    for (unsigned i = 0; i < 4; i++) {
        if (i && pos + 1 < cap) dst[pos++] = '.';
        pos = wd_fmt_u32(dst, pos, cap, (ip_be32 >> (24u - 8u * i)) & 0xFFu);
    }
    if (port && port != 80u) {
        if (pos + 1 < cap) dst[pos++] = ':';
        pos = wd_fmt_u32(dst, pos, cap, port);
    }
    if (token && token[0]) {
        static const char qt[] = "/?t=";
        for (unsigned i = 0; qt[i] && pos + 1 < cap; i++) dst[pos++] = qt[i];
        for (unsigned i = 0; token[i] && pos + 1 < cap; i++) dst[pos++] = token[i];
    }
    dst[pos] = '\0';
    return pos;
}

#endif /* WD_SCAN_H */
