/* Clean-room 256 KiB Shared-Memory Streaming Protocol for Z5II RTOS <-> Linux.
 * Original design for R226 + R230 (Stage 1 Coherence Gate + Stage 2 Live WebDrop).
 * Freestanding C11 compatible (shared by RTOS Port and Linux kboot).
 */
#ifndef KSHM_PROTO_H
#define KSHM_PROTO_H

#include <stddef.h>
#include <stdint.h>

#define KSHM_TOTAL_SIZE          0x40000u  /* 256 KiB total window */
#define KSHM_CTRL_OFF            0x00000u  /* 64 B: RTOS -> Linux control header */
#define KSHM_STAT_OFF            0x00040u  /* 64 B: Linux -> RTOS status header */
#define KSHM_META_OFF            0x00080u  /* 1024 B: RTOS -> Linux session/stage metadata */
#define KSHM_OUT_OFF             0x00480u  /* 2048 B: Linux -> RTOS QR/PIN/URL/diagnostics */
#define KSHM_RING_OFF            0x10000u  /* 192 KiB: data ring [0x10000, 0x40000) */
#define KSHM_RING_SIZE           0x30000u  /* 196,608 B = 3 * 64 KiB */
#define KSHM_MAX_CHUNK           0x10000u  /* 64 KiB max chunk per DATA/STAGE command */

#define KSHM_CTRL_MAGIC          0x4B53484Du  /* "KSHM" */
#define KSHM_STAT_MAGIC          0x4B535441u  /* "KSTA" */
#define KSHM_VERSION             1u
#define KSHM_COH_REQUIRED_ROUNDS 256u
#define KSHM_DEFAULT_PORT        53317u

/* Meta request flags (kshm_meta_t.flags) */
#define KSHM_META_FLAG_ALLOW_LOOPBACK 0x00000001u
#define KSHM_META_FLAG_FORCE_CIVAC    0x00000002u
#define KSHM_META_FLAG_AP_PORTAL      0x00000004u  /* Legacy HTTP Captive Portal (DNS:53 + HTTP:80) */
#define KSHM_META_FLAG_AP_FORCE_2G    0x00000008u  /* Skip 5GHz probe, start 2.4GHz AP directly */
#define KSHM_META_FLAG_TOKEN_AUTH     0x00000010u  /* Enable ephemeral QR URL ?t= token auto-auth */
#define KSHM_META_FLAG_MOCK_NET       0x00000020u  /* QEMU/Host loopback mock Wi-Fi harness only */
#define KSHM_META_FLAG_HTTPS_PEER     0x00000040u  /* R246 M-1: Peer requires TLS; fail-closed if no cert */
#define KSHM_META_FLAG_P2F_FEED       0x00000080u  /* R256 Phase 2: Protect/Star-to-Fly continuous feed */
#define KSHM_META_FLAG_BORROW_ONLY    0x00000100u  /* R266 C-2: Passive BORROW mode; NEVER modify wlan0! */

/* KSHM_CMD_NET_DOWN ctrl.flags */
#define KSHM_NET_DOWN_FLAG_OWNER      0x00000001u  /* RTOS owns wlan0 radio -> allow kboot wlan0 down */

/* COH_PING ctrl.flags encoding: bits [15:0] = round index, bit 31 = force EL0 civac */
#define KSHM_COH_ROUND_MASK           0x0000FFFFu
#define KSHM_COH_FLAG_FORCE_CIVAC     0x80000000u

enum kshm_cmd {
    KSHM_CMD_NONE          = 0,
    KSHM_CMD_STAGE_BEGIN   = 1,
    KSHM_CMD_STAGE_CHUNK   = 2,
    KSHM_CMD_STAGE_FINISH  = 3,
    KSHM_CMD_SESS_START    = 4,
    KSHM_CMD_DATA_CHUNK    = 5,
    KSHM_CMD_DATA_EOF      = 6,
    KSHM_CMD_SESS_ABORT    = 7,
    KSHM_CMD_DAEMON_EXIT   = 8,
    KSHM_CMD_COH_PING      = 9,
    KSHM_CMD_WIFI_QUERY    = 10,
    /* Route 1 Phase 1: Smart Dual-Mode (Auto-STA + Auto-5GHz AP + Discovery + Ordered NET_DOWN) */
    KSHM_CMD_WIFI_STA_JOIN = 11,
    KSHM_CMD_WIFI_AP_START = 12,
    KSHM_CMD_DISCOVER      = 13,
    KSHM_CMD_POLL_STATUS   = 14,
    KSHM_CMD_NET_DOWN      = 15
};

enum kshm_state {
    KSHM_STATE_BOOT       = 0,
    KSHM_STATE_IDLE       = 1,
    KSHM_STATE_STAGING    = 2,
    KSHM_STATE_RUNNING    = 3,
    KSHM_STATE_ABORTED    = 4,
    KSHM_STATE_ERROR      = 5,
    KSHM_STATE_EXITED     = 6,
    KSHM_STATE_NO_WIFI    = 7,
    KSHM_STATE_STA_JOINED = 8,
    KSHM_STATE_STA_MISS   = 9,
    KSHM_STATE_AP_READY   = 10,
    KSHM_STATE_NET_DOWN   = 11,
    KSHM_STATE_REWIND     = 12
};

enum kshm_mode {
    KSHM_MODE_NONE           = 0,
    KSHM_MODE_WEBDROP        = 1,
    KSHM_MODE_LOCALSEND_TLS  = 2,
    KSHM_MODE_WEBDROP_PORTAL = 3
};

enum kshm_net_mode {
    KSHM_NET_NONE      = 0,
    KSHM_NET_BORROW    = 1,
    KSHM_NET_STA       = 2,
    KSHM_NET_AP        = 3,
    KSHM_NET_AP_PORTAL = 4
};

enum kshm_coh_mode {
    KSHM_COH_NONE      = 0,
    KSHM_COH_WB_DIRECT = 1,
    KSHM_COH_EL0_CIVAC = 2,
    KSHM_COH_FAIL      = 3
};

enum kshm_wifi_state {
    KSHM_WIFI_NO_WLAN0 = 0,
    KSHM_WIFI_UP       = 1,
    KSHM_WIFI_LOOPBACK = 2
};

enum kshm_err {
    KSHM_OK               = 0,
    KSHM_ERR_BAD_HDR      = -1,
    KSHM_ERR_BAD_SEQ      = -2,
    KSHM_ERR_BAD_SESSION  = -3,
    KSHM_ERR_BAD_RANGE    = -4,
    KSHM_ERR_BAD_CRC      = -5,
    KSHM_ERR_BAD_STATE    = -6,
    KSHM_ERR_BAD_HASH     = -7,
    KSHM_ERR_IO           = -8,
    KSHM_ERR_SPAWN        = -9,
    KSHM_ERR_ABORTED      = -10,
    KSHM_ERR_COH_FAIL     = -11,
    KSHM_ERR_COH_REQUIRED = -12,
    KSHM_ERR_NO_WIFI      = -13,
    KSHM_ERR_WATCHDOG     = -14
};

/* 64-byte cacheline-aligned RTOS -> Linux control block at offset 0x00000 */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t cmd;
    uint32_t seq;
    uint32_t session_id;
    uint32_t mode;
    uint32_t data_off;
    uint32_t data_len;
    uint64_t file_size;
    uint32_t chunk_crc32;
    uint32_t flags;
    uint64_t rtos_hb;
    uint32_t p2f_seq;      /* R257 L-2: full monotonic 32-bit P2F live-feed sequence */
    uint32_t reserved;
} kshm_rtos_ctrl_t;

/* 64-byte cacheline-aligned Linux -> RTOS status block at offset 0x00040 */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t state;
    uint32_t ack_seq;
    uint32_t session_id;
    int32_t  err_code;
    uint64_t bytes_rx;
    uint64_t bytes_tx;
    uint64_t linux_hb;
    uint32_t pid;
    uint32_t sendd_pid;
    uint32_t vm_rss_kb;
    uint32_t vm_hwm_kb;
} kshm_linux_stat_t;

#define KSHM_MAX_STA_NETS 4u
#define KSHM_MAX_PEERS    8u

typedef struct {
    char     ssid[36];
    char     psk[68];
    uint32_t priority;
} kshm_sta_net_t;
_Static_assert(sizeof(kshm_sta_net_t) == 108, "sta_net must be 108 B");

typedef struct {
    char     alias[24];
    char     model[16];
    uint32_t ip_be32;
    uint16_t port;
    uint8_t  is_https;
    uint8_t  reserved;
    char     fp_prefix[16];
} kshm_peer_t;
_Static_assert(sizeof(kshm_peer_t) == 64, "peer must be 64 B");

/* 1024-byte metadata block written by RTOS at offset 0x00080 */
typedef struct {
    char           filename[128];
    char           bind_ip[64];
    char           peer_ip[64];
    char           cert_sha256[80];
    char           stage_name[64];
    char           stage_sha256[80];
    uint64_t       stage_total_size;
    uint32_t       port;
    uint32_t       ttl;
    uint32_t       idle;
    uint32_t       flags;
    /* Route 1 Phase 1 fields (carved from old reserved[520], exact ABI preserved) */
    uint32_t       net_flags;
    uint32_t       sta_timeout_ms;
    uint8_t        sta_net_count;
    uint8_t        ap_band_pref;   /* 0=auto (5G->2G), 1=5G, 2=2G */
    uint8_t        _pad_meta[2];
    kshm_sta_net_t sta_nets[KSHM_MAX_STA_NETS]; /* 432 B */
    char           ap_prefix[24];  /* e.g. "Z5II-" */
    char           gw_ip[32];      /* optional gateway unicast probe IP */
    char           url_token[16];  /* optional RTOS-supplied or Linux-generated token */
    /* Route 1 Phase 2 (R256): exact 4 B replacing reserved[4], sizeof(kshm_meta_t) == 1024 unchanged */
    uint8_t        p2f_mode;       /* 0=off, 1=protect, 2=protect_or_star */
    uint8_t        p2f_queued;     /* remaining items in RTOS 16-entry FIFO */
    uint8_t        p2f_sent;       /* completed P2F photos in current run */
    uint8_t        p2f_seq;        /* low-byte fallback seq (1..255); full u32 is in ctrl.p2f_seq */
} kshm_meta_t;

/* 2048-byte diagnostics/output block written by Linux at offset 0x00480 */
typedef struct {
    char        pin[16];
    char        url[128];
    char        qr_rows[625];   /* 25x25 '0'/'1' matrix, no newlines */
    uint8_t     qr_pad[3];
    uint32_t    qr_len;
    char        staged_sha256[80];
    char        status_msg[256];
    uint32_t    zombies_reaped;
    uint32_t    tmp_files_left;
    uint32_t    sendd_write_bytes;
    uint32_t    self_vm_rss_kb;
    uint32_t    self_vm_hwm_kb;
    uint32_t    sendd_samples;
    uint64_t    memhelper_phys;
    uint64_t    memhelper_size;
    /* R230 Stage 1 Coherence + Stage 2 Stock-Wi-Fi telemetry (128 B carved from old reserved[896]) */
    uint8_t     coh_echo[64];
    uint32_t    coh_echo_crc;
    uint32_t    coh_rounds;
    uint32_t    coh_mode;
    uint32_t    coh_err;
    uint32_t    el0_cache_ok;
    uint32_t    wifi_state;
    uint32_t    wlan_ip_be32;
    uint32_t    serve_port;
    char        wlan_ip_str[32];
    uint32_t    sessions_ok;
    uint32_t    last_sendd_status;
    uint32_t    last_pipe_errno;
    /* Route 1 Phase 1 fields (carved from old reserved[756], exact ABI preserved) */
    char        ap_ssid[36];
    char        ap_psk[16];
    char        url_token[16];
    char        ap_client_ip[20];
    char        gw_ip_str[20];
    uint32_t    ap_band_actual;   /* 0=none, 2=2.4GHz, 5=5GHz */
    uint32_t    ap_channel;
    uint32_t    ap_client_count;
    uint32_t    net_mode_active;  /* enum kshm_net_mode */
    uint32_t    peer_count;       /* 0..KSHM_MAX_PEERS */
    kshm_peer_t peers[KSHM_MAX_PEERS]; /* 512 B */
    uint8_t     wlan0_present;    /* 1 if /sys/class/net/wlan0 exists (independent of IP) */
    uint8_t     downloads_ok;     /* completed HTTP downloads in current session */
    uint8_t     reserved[114];
} kshm_out_t;

_Static_assert(sizeof(kshm_rtos_ctrl_t) == 64, "ctrl must be 1 cacheline");
_Static_assert(sizeof(kshm_linux_stat_t) == 64, "stat must be 1 cacheline");
_Static_assert(sizeof(kshm_meta_t) == 1024, "meta must be 1024 B");
_Static_assert(sizeof(kshm_out_t) == 2048, "out must be 2048 B");
_Static_assert(KSHM_RING_OFF + KSHM_RING_SIZE == KSHM_TOTAL_SIZE, "ring fits 256 KiB");

/* /dev/oscom_memhelper ioctl(fd, 0x20, &req) ABI from oscom_memhelper.ko */
#define OSCOM_MEMHELPER_IOCTL_GET_ADDR 0x20u
typedef struct {
    char     name[32];
    uint64_t phys_addr;
    uint64_t size;
} oscom_memhelper_req_t;
_Static_assert(sizeof(oscom_memhelper_req_t) == 48, "oscom_memhelper ioctl struct is 48 B");

/* FX11 M2F2 backward-compatible Wireless Telemetry packing (uses 5 unused v051 words 0x710..0x723) */
#define WD_FX11_TAG     0x57u  /* 'W' in bits [31:24] of M2F2 lang_flag / errors */
#define WD_FX11_P2F_TAG 0x50u  /* 'P' in bits [31:24] of M2F2 format_last_rc when format_calls == 0 */

enum wd_rtos_state {
    WD_STATE_OFF      = 0,
    WD_STATE_BOOTING  = 1,
    WD_STATE_COH      = 2,
    WD_STATE_STAGING  = 3,
    WD_STATE_NO_WIFI  = 4,
    WD_STATE_SERVING  = 5,
    WD_STATE_DONE     = 6,
    WD_STATE_STOPPING = 7,
    WD_STATE_ERROR    = 8,
    /* Route 1 Phase 1 states (strictly backward compatible 0..8) */
    WD_STATE_RADIO_ON = 9,
    WD_STATE_STA_JOIN = 10,
    WD_STATE_DISCOVER = 11,
    WD_STATE_AP_WAIT  = 12
};

enum wd_photo_src {
    WD_SRC_NONE     = 0,
    WD_SRC_DCIM     = 1,
    WD_SRC_SENDTEST = 2,
    WD_SRC_PLAYBACK = 3
};

enum wd_radio_owner {
    WD_RADIO_NONE      = 0,
    WD_RADIO_BORROW    = 1,
    WD_RADIO_OWNER_ON  = 2,
    WD_RADIO_OWNER_OFF = 3
};

/* Pack Phase 1 ctrlWM + Dual-Mode diagnostic summary into M2F2 errors slot
 * (only tagged with 0x57 in bits[31:24]; 100% backward-compatible with WD_01/01b/02).
 */
static inline uint32_t wd_pack_fx11_ctrlwm(uint32_t net_mode, uint32_t radio_owner,
                                           uint32_t ap_band, uint32_t wm_flags_diag,
                                           uint32_t wm_phase) {
    uint32_t band_code = (ap_band == 5u) ? 2u : (ap_band == 2u ? 1u : 0u);
    return ((uint32_t)WD_FX11_TAG << 24) |
           ((net_mode & 0xFu) << 20) |
           ((radio_owner & 0x3u) << 18) |
           ((band_code & 0x3u) << 16) |
           ((wm_flags_diag & 0xFFu) << 8) |
           (wm_phase & 0xFFu);
}

/* Pack Phase 2 Protect/Star-to-Fly telemetry into M2F2 format_last_rc ONLY when format_calls == 0
 * (tagged with 0x50 'P' in bits[31:24]; 100% forward & backward-compatible with WD_01/01b/02 and 56_/57_!).
 */
static inline uint32_t wd_pack_fx11_p2f(uint32_t mode, uint32_t queued,
                                        uint32_t sent, uint32_t dedup_hits) {
    if (queued > 31u) queued = 31u;
    if (sent > 255u) sent = 255u;
    if (dedup_hits > 255u) dedup_hits = 255u;
    return ((uint32_t)WD_FX11_P2F_TAG << 24) |
           ((mode & 0x7u) << 21) |
           ((queued & 0x1Fu) << 16) |
           ((sent & 0xFFu) << 8) |
           (dedup_hits & 0xFFu);
}

static inline uint32_t wd_pack_fx11_hdr(uint32_t state, uint32_t coh_mode, int32_t last_err,
                                        uint32_t sessions_ok, uint32_t ch0_ready,
                                        uint32_t wifi_up, uint32_t loopback, uint32_t active) {
    uint32_t err_u8 = (uint32_t)(last_err & 0xFF);
    uint32_t s_ok = sessions_ok > 15u ? 15u : sessions_ok;
    return ((uint32_t)WD_FX11_TAG << 24) |
           ((state & 0xFu) << 20) |
           ((coh_mode & 0xFu) << 16) |
           (err_u8 << 8) |
           ((s_ok & 0xFu) << 4) |
           ((loopback ? 1u : 0u) << 3) |
           ((wifi_up ? 1u : 0u) << 2) |
           ((ch0_ready ? 1u : 0u) << 1) |
           (active ? 1u : 0u);
}

static inline uint32_t wd_pack_fx11_coh(uint32_t rounds, uint32_t errs) {
    return ((rounds & 0xFFFFu) << 16) | (errs & 0xFFFFu);
}

#define WD_FX11_ERR_DETAIL_FLAG 0x08000000u

static inline uint32_t wd_pack_fx11_pin(uint32_t pin_num, uint32_t photo_src) {
    if (pin_num > 99999999u) pin_num = 0u;
    return ((photo_src & 0xFu) << 28) | (pin_num & 0x0FFFFFFFu);
}

static inline uint32_t wd_pack_fx11_err_detail(uint32_t detail, uint32_t photo_src) {
    return ((photo_src & 0xFu) << 28) | WD_FX11_ERR_DETAIL_FLAG | (detail & 0x07FFFFFFu);
}

static inline uint32_t kshm_crc32(const uint8_t *buf, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

static inline void kshm_coh_fill(uint8_t out[64], uint32_t seed, uint32_t round) {
    uint32_t s = seed ^ (round * 0x9E3779B1u) ^ 0xA5C35A3Cu;
    for (size_t i = 0; i < 64; i++) {
        s = s * 1664525u + 1013904223u + (uint32_t)i;
        out[i] = (uint8_t)(s >> 24);
    }
}

static inline void kshm_coh_transform(const uint8_t in[64], uint8_t out[64], uint32_t round) {
    uint8_t mask = (uint8_t)(0xA5u ^ (round & 0xFFu));
    for (size_t i = 0; i < 64; i++) {
        out[i] = (uint8_t)(in[i] ^ mask ^ (uint8_t)(i * 3u));
    }
}

static inline int kshm_validate_ctrl(const kshm_rtos_ctrl_t *c,
                                     uint32_t last_ack_seq,
                                     uint32_t last_session_id) {
    if (!c) return KSHM_ERR_BAD_HDR;
    if (c->magic != KSHM_CTRL_MAGIC || c->version != KSHM_VERSION)
        return KSHM_ERR_BAD_HDR;
    if (c->cmd > KSHM_CMD_NET_DOWN)
        return KSHM_ERR_BAD_HDR;
    if (c->cmd == KSHM_CMD_NONE)
        return KSHM_OK;
    if (c->seq <= last_ack_seq)
        return KSHM_ERR_BAD_SEQ;
    if (c->cmd == KSHM_CMD_SESS_START) {
        if (c->session_id == 0 || c->session_id <= last_session_id)
            return KSHM_ERR_BAD_SESSION;
        if (c->mode != KSHM_MODE_WEBDROP && c->mode != KSHM_MODE_LOCALSEND_TLS &&
            c->mode != KSHM_MODE_WEBDROP_PORTAL)
            return KSHM_ERR_BAD_HDR;
        if (c->file_size == 0)
            return KSHM_ERR_BAD_RANGE;
    }
    if (c->cmd == KSHM_CMD_STAGE_CHUNK || c->cmd == KSHM_CMD_DATA_CHUNK) {
        if (c->data_len == 0 || c->data_len > KSHM_MAX_CHUNK)
            return KSHM_ERR_BAD_RANGE;
        if (c->data_off > KSHM_RING_SIZE || c->data_len > KSHM_RING_SIZE - c->data_off)
            return KSHM_ERR_BAD_RANGE;
    }
    if (c->cmd == KSHM_CMD_COH_PING) {
        if (c->data_len != 64u)
            return KSHM_ERR_BAD_RANGE;
        if (c->data_off > KSHM_RING_SIZE || 64u > KSHM_RING_SIZE - c->data_off)
            return KSHM_ERR_BAD_RANGE;
    }
    return KSHM_OK;
}

/* Clean-room FIPS 180-4 SHA-256 (zero external library dependencies) */
typedef struct {
    uint32_t h[8];
    uint64_t total_len;
    uint8_t  buf[64];
    size_t   buf_len;
} kshm_sha256_ctx;

static inline uint32_t kshm_rotr32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

static inline void kshm_sha256_compress(kshm_sha256_ctx *ctx, const uint8_t block[64]) {
#if defined(Z5_V060) && defined(__aarch64__)
    extern const uint32_t k_sha_k[64];
    const uint32_t *K=k_sha_k;
#else
    static const uint32_t K[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
#endif
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = kshm_rotr32(w[i - 15], 7) ^ kshm_rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = kshm_rotr32(w[i - 2], 17) ^ kshm_rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3];
    uint32_t e = ctx->h[4], f = ctx->h[5], g = ctx->h[6], h = ctx->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = kshm_rotr32(e, 6) ^ kshm_rotr32(e, 11) ^ kshm_rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + K[i] + w[i];
        uint32_t S0 = kshm_rotr32(a, 2) ^ kshm_rotr32(a, 13) ^ kshm_rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

static inline void kshm_sha256_init(kshm_sha256_ctx *ctx) {
    ctx->h[0] = 0x6a09e667u; ctx->h[1] = 0xbb67ae85u;
    ctx->h[2] = 0x3c6ef372u; ctx->h[3] = 0xa54ff53au;
    ctx->h[4] = 0x510e527fu; ctx->h[5] = 0x9b05688cu;
    ctx->h[6] = 0x1f83d9abu; ctx->h[7] = 0x5be0cd19u;
    ctx->total_len = 0;
    ctx->buf_len = 0;
}

static inline void kshm_sha256_update(kshm_sha256_ctx *ctx, const uint8_t *data, size_t len) {
    ctx->total_len += (uint64_t)len;
    while (len > 0) {
        if (ctx->buf_len == 0 && len >= 64) {
            kshm_sha256_compress(ctx, data);
            data += 64;
            len -= 64;
        } else {
            size_t take = 64 - ctx->buf_len;
            if (take > len) take = len;
            for (size_t i = 0; i < take; i++) ctx->buf[ctx->buf_len + i] = data[i];
            ctx->buf_len += take;
            data += take;
            len -= take;
            if (ctx->buf_len == 64) {
                kshm_sha256_compress(ctx, ctx->buf);
                ctx->buf_len = 0;
            }
        }
    }
}

static inline void kshm_sha256_final_hex(kshm_sha256_ctx *ctx, char out_hex[65]) {
    static const char hex[] = "0123456789abcdef";
    uint64_t bit_len = ctx->total_len * 8ULL;
    ctx->buf[ctx->buf_len++] = 0x80u;
    if (ctx->buf_len > 56) {
        for (size_t i = ctx->buf_len; i < 64; i++) ctx->buf[i] = 0;
        kshm_sha256_compress(ctx, ctx->buf);
        ctx->buf_len = 0;
    }
    for (size_t i = ctx->buf_len; i < 56; i++) ctx->buf[i] = 0;
    for (int i = 0; i < 8; i++)
        ctx->buf[56 + i] = (uint8_t)(bit_len >> (56 - 8 * i));
    kshm_sha256_compress(ctx, ctx->buf);
    for (int i = 0; i < 8; i++) {
        uint32_t v = ctx->h[i];
        for (int j = 0; j < 8; j++)
            out_hex[i * 8 + j] = hex[(v >> (28 - 4 * j)) & 0xfu];
    }
    out_hex[64] = '\0';
}

#endif /* KSHM_PROTO_H */
