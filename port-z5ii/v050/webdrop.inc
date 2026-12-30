// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Route 1 Phase 1: Pure-SD One-Tap Auto-5GHz Wi-Fi + Smart Dual-Mode
 * (Mode A Auto-STA LocalSend v2 + Mode B Auto-5GHz SoftAP + Auto-Flipping OpenVG QR
 *  + Optional Legacy HTTP Captive Portal) + +0U Playback Current Photo Inheritance.
 *
 * Strictly built on top of R230 Round 4 (R240 GO):
 *  - ZERO NOR changes (+0U), ZERO BOOT.BIN changes (0 new Core imports), ZERO LI changes.
 *  - Dedicated low-priority RTOS worker task (priority 45 > WTDG 40).
 *  - Hybrid ctrlWM BORROW/OWNER arbitration + strict ordered NET_DOWN -> wm_radio_off barrier.
 *  - Safe runtime diagnostic fallback gate: FENESTRA/NO_AUTOWIFI.FLG stays passive BORROW-only.
 */
#ifdef Z5_V052
#include "kshm_proto.h"
#include "wd_scan.h"
#include "wd_p2f.h"
#include "qr_min.h"
#include "qr_modal_ui.h"

#define WD_LINUX_CH0_READY 0xA02FBF0C4ull
#define WD_LINUX_SUSPENDED 0x40C9EB84ull
#define WD_LINUX_SHM_BASE  0xA14C00000ull
#define WD_LINUX_SHM_SIZE  0xFFF000ull
#define WD_LINUX_SHM_ALLOC 0x40CA0650ull
#define WD_LINUX_SHM_FREE  0x40CA0800ull
#define WD_CH0_SEND_CMD3   0x40C9FD00ull
#define WD_DCACHE_CLEAN    0x40D30B3Cull
#define WD_DCACHE_INVAL    0x40D30BC4ull

/* Verified Z5II C 1.20 P0 READ-ONLY ctrlWM & property addresses (R267 C-1/C-2):
 * Real-HW builds are strictly passive BORROW-ONLY and NEVER call ctrlWM mutation routines
 * (0x40D0EDC8/EF40/EF78, 0x40D10D88/DD4/E20, 0x40D3191C, 0x40C7B6DC are 100% absent!).
 */
#define WD_WM_STATE_BASE   0xA03318360ull  /* Read-only status: +0x00 wm_init, +0x0B wm_flags */
#define WD_PROP_GET_U32    0x40FE72ACull   /* Lockless read-only stock property getter */
#define WD_PROP_WIFI_PHASE 0x3A09u         /* Read-only stock Wi-Fi phase property ID */

/* Verified Z5II C 1.20 P0 Playback Photo Inheritance addresses (R237 §5.1 & local disasm) */
#define WD_PB_PROP_GET     0x403F8D44ull
#define WD_PB_MENU_CACHE   0xA0338AC30ull
#define WD_PB_VOL_TABLE    0xA04A7FEC0ull /* R246 C-2: 2 x uintptr_t volume ptr table */
#define WD_PB_KEY_TYPE     0x40888148ull
#define WD_PB_KEY_VALID    0x4088815Cull
#define WD_PB_SPLIT_PAIR   0x4087758Cull /* Real prologue (0x408775AC is inner BL 0x40888148) */
#define WD_PB_QUERY_OBJ    0x40880BA0ull
#define WD_PB_RESOLVE_PATH 0x4087FA44ull
#define WD_PB_FILE_SIZE    0x40878018ull

/* Verified Z5II C 1.20 P0 Read-Only Metadata Cache addresses (R256 independent disasm proof):
 *   - 0x408786DC / 0x408786F8: cache mutex lock / unlock (0xA04A7D388 + 0x12C4)
 *   - 0x40875C34(key) -> obj* / 0x40875DD0(obj): ref-counted cache lookup / release
 *     (on miss calls 0x4088060C -> UNGUARDED 0xA04A7FEC0[vol], so ALWAYS enforce wd_pb_vol_guard!)
 *   - 0x40875EB4(key) -> bool: write-in-progress busy check (obj+0x70 in {4, 9}, incl. siblings)
 *   - 0x40877018(obj) -> bool: 100% READ-ONLY Protect bit 0 getter (rec+0x11 bit 0; NEVER call 0x40877044!)
 *   - 0x40877530(obj) -> ext*: extended metadata ptr (obj+0x50; +0x16 bit 7 = has_rating, (int8_t)+0x17 = rating)
 */
#define WD_PB_META_LOCK    0x408786DCull
#define WD_PB_META_UNLOCK  0x408786F8ull
#define WD_PB_OBJ_GET      0x40875C34ull
#define WD_PB_OBJ_PUT      0x40875DD0ull
#define WD_PB_OBJ_BUSY     0x40875EB4ull
#define WD_PB_OBJ_PROTECT  0x40877018ull
#define WD_PB_OBJ_EXT      0x40877530ull

#define WD_TASK_PRIO       45u     /* Strictly >= 41 (below WTDG_C1/C2/C3 prio 40) */
#define WD_TASK_STACK      16384u  /* Bounded Pool 0 stack, allocated once on demand */

enum wd_err_code {
    WD_ERR_NONE          = 0,
    WD_ERR_CH0_NOT_READY = 1,
    WD_ERR_NO_KBOOT_SH   = 2,
    WD_ERR_BAD_KBOOT_SH  = 3,
    WD_ERR_SHM_ALLOC     = 4,
    WD_ERR_KBOOT_TIMEOUT = 5,
    WD_ERR_COH_FAIL      = 6,
    WD_ERR_NO_SENDD      = 7,
    WD_ERR_STAGE_FAIL    = 8,
    WD_ERR_NO_PHOTO      = 9,
    WD_ERR_SESS_START    = 10,
    WD_ERR_STREAM_IO     = 11,
    WD_ERR_EOF_FAIL      = 12,
    WD_ERR_EJECTED       = 13,
    WD_ERR_TASK_START    = 14,
    /* Round 3 granular streaming diagnostics */
    WD_ERR_DMA_LOCK      = 20,
    WD_ERR_DMA_CARD      = 21,
    WD_ERR_DMA_READ      = 22,
    WD_ERR_DMA_SHORT     = 23,
    WD_ERR_ACK_TMO       = 24,
    WD_ERR_KBOOT_IO      = 25,
    WD_ERR_KBOOT_CRC     = 26,
    WD_ERR_KBOOT_WD      = 27,
    WD_ERR_KBOOT_STATE   = 28,
    /* Route 1 Phase 1 ctrlWM / Dual-Mode diagnostics */
    WD_ERR_RADIO_ON_FAIL = 30,
    WD_ERR_AP_START_FAIL = 31,
    WD_ERR_NET_DOWN_TMO  = 32,
    WD_ERR_PUSH_FAIL     = 33
};

extern FxResult fx_port_task_start_ex(FxPortTaskScope *s, void (*entry)(void *),
                                      void *context, void *stack, uint32_t bytes,
                                      uint32_t priority, uint32_t processor,
                                      uint32_t affinity);
extern unsigned z5_present_qr(const QrMinMatrix *qr, const WdQrCardInfo *info);

typedef struct {
    /* First 25 fields keep exact R230 Round 4 binary layout! */
    _Atomic uint32_t state;
    _Atomic uint32_t start_req;
    _Atomic uint32_t stop_req;
    _Atomic uint32_t active;
    _Atomic uint32_t ch0_ready;
    _Atomic uint32_t coh_rounds;
    _Atomic uint32_t coh_mode;
    _Atomic uint32_t coh_err;
    _Atomic uint32_t wifi_state;
    _Atomic uint32_t wlan_ip;
    _Atomic uint32_t serve_port;
    _Atomic uint32_t pin_num;
    _Atomic uint32_t bytes_sent;
    _Atomic uint32_t sessions_ok;
    _Atomic uint32_t last_err;
    _Atomic uint32_t photo_src;
    _Atomic uint32_t kboot_pid;
    _Atomic uint32_t shm_off;
    _Atomic uint32_t task_started;
    _Atomic uint32_t ever_started;
    char pin_str[16];
    char photo_name[64];
    _Atomic uint32_t in_card_io;
    _Atomic uint32_t shm_pinned;
    _Atomic uint32_t shm_freed;
    _Atomic uint32_t transient_pauses;
    _Atomic uint32_t last_detail;
    /* Route 1 Phase 1 telemetry & interactive control state (appended cleanly at tail) */
    _Atomic uint32_t cfg_mode;        /* enum wd_cfg_mode (user-selectable in menu) */
    _Atomic uint32_t net_mode;        /* enum kshm_net_mode */
    _Atomic uint32_t radio_owner;     /* enum wd_radio_owner */
    _Atomic uint32_t ap_band;         /* 0, 2, or 5 */
    _Atomic uint32_t ap_channel;
    _Atomic uint32_t qr_stage;        /* 0=none, 1=Stage-1 WIFI, 2=Stage-2 URL */
    _Atomic uint32_t qr_overlay_on;   /* 1 when OpenVG QR overlay is active */
    _Atomic uint32_t prefer_raw;      /* 0=JPG/HIF preferred, 1=NEF/RAW preferred */
    _Atomic uint32_t switch_ap_req;   /* user requested switch from STA -> Mode B AP */
    _Atomic uint32_t push_peer_req;   /* 1..8 (1-indexed peer push request) */
    _Atomic uint32_t peer_count;      /* 0..8 discovered LocalSend peers */
    _Atomic uint32_t ap_client_count; /* >0 triggers Stage-1 -> Stage-2 QR auto-flip */
    _Atomic uint32_t wm_init_snap;
    _Atomic uint32_t wm_flags_snap;
    _Atomic uint32_t wm_phase_snap;
    _Atomic uint32_t wm_no_autowifi;
    _Atomic uint32_t wm_on_ok;
    _Atomic uint32_t wm_off_ok;
    _Atomic uint32_t net_down_ok;
    _Atomic uint32_t photo_total_bytes;
    _Atomic uint32_t pb_key_used;
    char ap_ssid[36];
#ifdef Z5_V060
    char ap_psk[65];
#else
    char ap_psk[16];
#endif
    char url_token[16];
    char ap_client_ip[20];
    char gw_ip[20];
    kshm_peer_t peers[KSHM_MAX_PEERS];
    /* R246 H-1 & M-1 telemetry (appended at tail after peers[8]) */
    _Atomic uint32_t qr_stage_painted;
    _Atomic uint32_t qr_repaint_req;
    _Atomic uint32_t qr_repaint_posted;
    _Atomic uint32_t qr_auto_repaints;
    _Atomic uint32_t downloads_ok;
    /* Route 1 Phase 2 (R256) Protect/Star-to-Fly telemetry (appended at tail) */
    _Atomic uint32_t p2f_mode;           /* enum wd_p2f_mode */
    _Atomic uint32_t p2f_queued;         /* current pending items in 16-entry FIFO */
    _Atomic uint32_t p2f_sent;           /* total photos streamed via P2F */
    _Atomic uint32_t p2f_dedup_hits;     /* duplicate triggers suppressed by 256-entry RAM ring */
    _Atomic uint32_t p2f_overflow_drops; /* drop-newest count when 16-entry FIFO full */
    _Atomic uint32_t p2f_busy_defers;    /* polls deferred due to Nikon write-in-progress */
    _Atomic uint32_t p2f_seq;            /* monotonic P2F live-feed photo sequence */
    _Atomic uint32_t p2f_user_override;  /* 1 if user toggled P2F in menu (overrides WIFI.CFG) */
} WdTelemetry;

#ifdef Z5_WD_QEMU_LOOPBACK
/* QEMU-only test harness P2F stimulus (compiled ONLY into P_D6280B_QEMU.BIN, NEVER real HW!) */
typedef struct {
    volatile uint32_t enable;
    volatile uint32_t key;
    volatile uint32_t busy;
    volatile uint32_t protected_bit;
    volatile uint32_t has_rating;
    volatile int32_t  rating;
    volatile uint32_t file_size;
    volatile uint32_t reserved;
    char path[96];
    char name[64];
} WdP2fMock;
WdP2fMock wd_p2f_mock;
#endif

WdTelemetry wd;
#ifdef Z5_V060
typedef struct {
    WdP2fEngine p2f;
    uint8_t qr[4][QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE];
} WdSession;
static WdSession *wd_session;
#define wd_p2f (wd_session->p2f)
void *v060_qr_workspace(void) { return wd_session ? wd_session->qr : NULL; }
bool v060_qr_claim(unsigned bytes) { return pool0_qr_begin(&pool0,z5_pool_remaining(),bytes); }
void v060_qr_release(void) { pool0_qr_end(&pool0); }
static void wd_release_session(void) {
    if (wd_session) FN(Z5_FREE,void (*)(void *))(wd_session);
    wd_session=NULL;
}
#else
static WdP2fEngine wd_p2f;
#endif
static FxPortTaskScope wd_task_scope;
static void *wd_task_stack;
/* R266/R267 [C-4]: Explicit worker lifecycle, shutdown latch, lock-free fast-exit hint,
 * and non-overwriting pinned-SHM reclaim table. */
static _Atomic uint32_t wd_worker_state;    /* 0=IDLE, 1=RUNNING, 2=DRAINING */
static _Atomic uint32_t wd_shutdown_latched;
static _Atomic uintptr_t wd_active_shm_va;  /* Published while kboot_up for lock-free fast-exit */
static _Atomic uint32_t wd_active_sess_id;
static _Atomic uint32_t wd_active_cmd_seq;
static _Atomic uint32_t wd_fast_exit_sent;

typedef struct {
    void    *raw;
    uint8_t *shm;
    uint32_t exit_seq;
    uint8_t  occupied;
    uint8_t  pad[3];
} WdPinnedShm;
static WdPinnedShm wd_pinned_shm[8];
static _Atomic uint32_t wd_pinned_active;

/* R266/R267 [M-1]: Immutable session+generation-bound QR snapshot under seqlock! */
typedef struct {
    uint32_t     session_id;
    uint32_t     gen;
    uint8_t      s1_ready;
    uint8_t      s2_ready;
    uint8_t      pad[2];
    QrMinMatrix  m1;
    QrMinMatrix  m2;
    WdQrCardInfo card;
} WdQrSnapshot;

static WdQrSnapshot wd_qr_snap;
static _Atomic uint32_t wd_qr_seq;          /* even=stable, odd=writing (seqlock) */
static _Atomic uint32_t wd_qr_s1_ready;
static _Atomic uint32_t wd_qr_s2_ready;
static _Atomic uint32_t wd_qr_active_sess;  /* 0 when invalidated; matches wd_qr_snap.session_id */
static _Atomic uint32_t wd_qr_gen;          /* monotonic snapshot generation */
static _Atomic uint32_t wd_qr_painted_sess;
static _Atomic uint32_t wd_qr_painted_gen;

/* R246 C-1: ZERO SD Port callbacks or RAM buffers are ever registered in ctrlWM!
 * wm_radio_on/wm_radio_off always receive NULL callback + ROM-resident country pointer.
 */

/* R246 H-1: Post Nikon native Z5_SCENE_EVENT so GUI thread executes z5_scene_gui_draw()
 * -> wd_gui_check_qr_repaint() safely without any button press or cross-thread OpenVG call! */
static void wd_post_gui_repaint(void) {
    if (z5_aborted()) return;
    (void)((unsigned (*)(unsigned))0x403ee780)(Z5_SCENE_EVENT);
    atomic_thread_fence(memory_order_seq_cst);
    uintptr_t flag = ((uintptr_t (*)(void))0x403e6b9c)();
    ((void (*)(uintptr_t, unsigned))0x403e6c68)(flag, 4u);
    z5_add(&wd.qr_repaint_posted, 1u);
}

static inline void wd_dcache_clean(const void *va, uint32_t len) {
    FN(WD_DCACHE_CLEAN, int (*)(const void *, uint32_t))(va, len);
}

static inline void wd_dcache_inval(const void *va, uint32_t len) {
    FN(WD_DCACHE_INVAL, int (*)(const void *, uint32_t))(va, len);
}

static void wd_snapshot_ctrlwm(void) {
    const volatile uint8_t *wm = (const volatile uint8_t *)WD_WM_STATE_BASE;
    atomic_store(&wd.wm_init_snap, wm[0x000]);
    atomic_store(&wd.wm_flags_snap, wm[0x00B]);
    uint8_t phase = (uint8_t)FN(WD_PROP_GET_U32, uint32_t (*)(uint32_t))(WD_PROP_WIFI_PHASE);
    atomic_store(&wd.wm_phase_snap, phase ? phase : wm[0x078]);
}

static void wd_publish_fx11(void) {
    if (!atomic_load(&wd.ever_started)) return;
    uint32_t st = atomic_load(&wd.state);
    uint32_t cm = atomic_load(&wd.coh_mode);
    int32_t err = (int32_t)atomic_load(&wd.last_err);
    uint32_t sok = atomic_load(&wd.sessions_ok);
    uint32_t ch0 = atomic_load(&wd.ch0_ready);
    uint32_t ws = atomic_load(&wd.wifi_state);
    uint32_t act = atomic_load(&wd.active);
    atomic_store(&z5_full_diag[FLAG],
                 wd_pack_fx11_hdr(st, cm, err, sok, ch0,
                                  ws == KSHM_WIFI_UP, ws == KSHM_WIFI_LOOPBACK, act));
    atomic_store(&z5_full_diag[LANG_OK],
                 wd_pack_fx11_coh(atomic_load(&wd.coh_rounds), atomic_load(&wd.coh_err)));
    atomic_store(&z5_full_diag[ICON_OK], atomic_load(&wd.wlan_ip));
    uint32_t psrc = atomic_load(&wd.photo_src);
    uint32_t detail = atomic_load(&wd.last_detail);
    uint32_t pin_word = (st == WD_STATE_ERROR && (detail & WD_FX11_ERR_DETAIL_FLAG) != 0u)
                            ? wd_pack_fx11_err_detail(detail, psrc)
                            : wd_pack_fx11_pin(atomic_load(&wd.pin_num), psrc);
    atomic_store(&z5_full_diag[SAVES], pin_word);
    atomic_store(&z5_full_diag[COMMIT], atomic_load(&wd.bytes_sent));

    /* Pack Phase 1 ctrlWM + Dual-Mode summary into M2F2 errors slot when unused or already 0x57-tagged */
    uint32_t cur_err_slot = atomic_load(&z5_full_diag[ERRORS]);
    if (cur_err_slot == 0u || ((cur_err_slot >> 24) & 0xFFu) == WD_FX11_TAG) {
        uint32_t wf = (atomic_load(&wd.wm_flags_snap) & 0x0Fu) |
                      ((atomic_load(&wd.wm_init_snap) ? 1u : 0u) << 7) |
                      ((atomic_load(&wd.wm_no_autowifi) ? 1u : 0u) << 6) |
                      ((atomic_load(&wd.wm_on_ok) ? 1u : 0u) << 5) |
                      ((atomic_load(&wd.net_down_ok) ? 1u : 0u) << 4);
        atomic_store(&z5_full_diag[ERRORS],
                     wd_pack_fx11_ctrlwm(atomic_load(&wd.net_mode),
                                         atomic_load(&wd.radio_owner),
                                         atomic_load(&wd.ap_band),
                                         wf,
                                         atomic_load(&wd.wm_phase_snap)));
    }
    /* Pack Phase 2 Protect/Star-to-Fly telemetry into unused FORMAT_RC when format_calls == 0
     * (keeps format_last_step <= 9 so even legacy 56_/57_ fx10_diag.py parses cleanly!) */
    uint32_t p2f_m = atomic_load(&wd.p2f_mode);
    uint32_t p2f_q = atomic_load(&wd.p2f_queued);
    uint32_t p2f_s = atomic_load(&wd.p2f_sent);
    uint32_t p2f_d = atomic_load(&wd.p2f_dedup_hits);
    if ((p2f_m != 0u || p2f_q != 0u || p2f_s != 0u || p2f_d != 0u) &&
        atomic_load(&z5_full_diag[FORMAT_CALLS]) == 0u) {
        uint32_t cur_rc = atomic_load(&z5_full_diag[FORMAT_RC]);
        if (cur_rc == 0u || ((cur_rc >> 24) & 0xFFu) == WD_FX11_P2F_TAG) {
            atomic_store(&z5_full_diag[FORMAT_RC],
                         wd_pack_fx11_p2f(p2f_m, p2f_q, p2f_s, p2f_d));
        }
    }
    publish_diag();
}

static bool wd_runtime_alive(void) {
    return !(atomic_load(W(4)) & 4) && !atomic_load(&slim.stop) &&
           atomic_load(&slim.live) == 1 && owner_live() &&
           atomic_load(W(0x6a8)) != 2u;
}

static bool wd_is_terminal_shutdown(void) {
    return !wd_runtime_alive() ||
           (*(const volatile uint8_t *)0xa03d34711 == 1u) ||
           (FN(WD_LINUX_SUSPENDED, uint8_t (*)(void))() != 0u);
}

static void wd_clear_session_telemetry(bool keep_done_bytes) {
    atomic_store(&wd.wifi_state, 0u);
    atomic_store(&wd.wlan_ip, 0u);
    atomic_store(&wd.serve_port, 0u);
    atomic_store(&wd.pin_num, 0u);
    atomic_store(&wd.net_mode, KSHM_NET_NONE);
    atomic_store(&wd.ap_band, 0u);
    atomic_store(&wd.ap_channel, 0u);
    atomic_store(&wd.peer_count, 0u);
    atomic_store(&wd.ap_client_count, 0u);
    atomic_store(&wd.qr_stage, 0u);
    atomic_store(&wd.qr_overlay_on, 0u);
    atomic_store(&wd.qr_stage_painted, 0u);
    atomic_store(&wd.qr_repaint_req, 0u);
    if (!keep_done_bytes) {
        atomic_store(&wd.bytes_sent, 0u);
    }
    wd.pin_str[0] = '\0';
    wd.ap_ssid[0] = '\0';
    wd.ap_psk[0] = '\0';
    wd.url_token[0] = '\0';
    wd.ap_client_ip[0] = '\0';
    wd.gw_ip[0] = '\0';
}

static bool wd_card_ok(void) {
    return wd_runtime_alive() && v050_running() && usable(guard) &&
           !atomic_load(W(0x6d8)) && !atomic_load(&format_requested) &&
           !(atomic_load(&settings) & M3_SAFE);
}

static bool wd_should_abort(void) {
    if (wd_is_terminal_shutdown()) {
        atomic_store(&wd.stop_req, 1u);
        return true;
    }
    return atomic_load(&wd.stop_req) != 0 || !wd_card_ok();
}

static bool wd_card_lock(void) {
    atomic_store(&wd.in_card_io, 1);
    if (!m3_lock(true)) {
        atomic_store(&wd.in_card_io, 0);
        return false;
    }
    return true;
}

static void wd_card_unlock(void) {
    m3_unlock(true);
    atomic_store(&wd.in_card_io, 0);
}

static void wd_copy_str(char *dst, size_t cap, const char *src) {
    size_t i = 0;
    while (i + 1 < cap && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static bool wd_file_exists_locked(const char *path) {
    if (!wd_card_ok()) return false;
    int32_t fd = FN(Z5_OPEN, Open)(path, 0, 0);
    if (fd < 0) return false;
    if (same_card(NULL)) (void)FN(Z5_CLOSE, Close)(fd);
    return true;
}

static int32_t wd_open_size_locked(const char *path, uint64_t *out_size) {
    if (!wd_card_ok()) return -1;
    int32_t fd = FN(Z5_OPEN, Open)(path, 0, 0);
    if (fd < 0) return -1;
    M3Media card = m3_media();
    uint64_t sz = 0, pos = 1;
    if (private_seek(&card, fd, 0, FX_SEEK_END, &sz) ||
        private_seek(&card, fd, 0, FX_SEEK_SET, &pos) || pos != 0 || sz == 0) {
        if (same_card(NULL)) (void)FN(Z5_CLOSE, Close)(fd);
        return -1;
    }
    *out_size = sz;
    return fd;
}

static void wd_load_wifi_cfg(WdWifiCfg *cfg) {
    wd_wifi_cfg_init(cfg);
    char cpath[] = "A:\\FENESTRA\\WIFI.CFG";
    cpath[0] = z5_drive;
#ifdef Z5_V060
    if (z5_pool_remaining()<P0_FLOOR+P0_RESERVE+4159) return;
    void *cfg_raw=z5_general(4159,0);
    if (!cfg_raw) return;
    char *cfg_buf=(char *)(((uintptr_t)cfg_raw+63)&~(uintptr_t)63);
#else
    static _Alignas(64) char cfg_buf[4096];
#endif
    uint32_t got = 0;
    bool ok = false;
    if (wd_card_lock()) {
        uint64_t csz = 0;
        int32_t fd = wd_open_size_locked(cpath, &csz);
        if (fd >= 0) {
            if (csz > 0 && csz < 4096u) {
                if (!z5_dma_read(fd, cfg_buf, (uint32_t)csz, &got) && got == (uint32_t)csz) {
                    cfg_buf[got] = '\0';
                    ok = true;
                }
            }
            if (same_card(NULL)) (void)FN(Z5_CLOSE, Close)(fd);
        }
        wd_card_unlock();
    }
    if (ok) wd_parse_wifi_cfg(cfg_buf, (size_t)got, cfg);
#ifdef Z5_V060
    FN(Z5_FREE,void (*)(void *))(cfg_raw);
#endif
    /* Allow menu cfg_mode override when user explicitly toggled mode */
    uint32_t ui_mode = atomic_load(&wd.cfg_mode);
    if (ui_mode > WD_CFG_AUTO && ui_mode <= WD_CFG_PORTAL) {
        cfg->mode = (uint8_t)ui_mode;
    }
    if (cfg->has_p2f && !atomic_load(&wd.p2f_user_override)) {
        atomic_store(&wd.p2f_mode, cfg->p2f_mode);
    }
}

/* =========================================================================
 * +0U Playback Current Photo Auto-Inheritance (R237 §5.1)
 * ========================================================================= */
static uint32_t wd_pb_read_cache(void *ctx) {
    (void)ctx;
    return *(const volatile uint32_t *)WD_PB_MENU_CACHE;
}

static uint32_t wd_pb_prop_4810(void *ctx) {
    (void)ctx;
    return FN(WD_PB_PROP_GET, uint32_t (*)(uint32_t))(0x4810u);
}

/* R246 C-2: Validate vol == (z5_drive - 'A') AND *(uintptr_t *)(0xA04A7FEC0 + vol*8) != 0
 * BEFORE calling 0x4087758C / 0x40880BA0 (prevents 0x00222138 NULL Data Abort and B:\ eject race). */
static bool wd_pb_vol_ready(void *ctx, uint32_t key) {
    (void)ctx;
    const volatile uintptr_t *vol_tbl = (const volatile uintptr_t *)WD_PB_VOL_TABLE;
    return wd_pb_vol_guard(key, z5_drive, vol_tbl[0], vol_tbl[1]);
}

static uint32_t wd_pb_key_type(void *ctx, uint32_t key) {
    (void)ctx;
    return FN(WD_PB_KEY_TYPE, uint32_t (*)(uint32_t))(key);
}

static bool wd_pb_split_pair(void *ctx, uint32_t key, uint32_t mask, uint32_t *out_key) {
    (void)ctx;
    if (!out_key) return false;
    if (mask == 0x1FFu) {
        uint32_t k = key;
        if (FN(WD_PB_SPLIT_PAIR, uint32_t (*)(uint32_t *))(&k) != 0u && k != 0u) {
            *out_key = k;
            return true;
        }
    }
    /* Exact 24-byte query struct verified at 0x408775C4..0x40877608 */
    typedef struct {
        uint32_t vol;     /* +0 */
        uint16_t dir;     /* +4 */
        uint16_t z0;      /* +6 */
        uint16_t z1;      /* +8 */
        uint8_t  z2;      /* +10 */
        uint8_t  pad0;    /* +11 */
        uint32_t mask;    /* +12 */
        uint16_t flags;   /* +16 */
        uint16_t pad1;    /* +18 */
        uint32_t count;   /* +20 */
    } PbQuery;
    _Static_assert(sizeof(PbQuery) == 24, "PbQuery ABI");
    PbQuery q;
    memset(&q, 0, sizeof(q));
    q.vol = (key >> 29) & 3u;
    q.dir = (uint16_t)((key >> 19) & 0x3FFu);
    q.mask = mask;
    q.flags = 7u;
    q.count = 1u;
    uint32_t res_key = key;
    uint32_t rc = FN(WD_PB_QUERY_OBJ, uint32_t (*)(const PbQuery *, uint32_t *))(&q, &res_key);
    if (rc == WD_PB_STATUS_OK && res_key != 0u) {
        *out_key = res_key;
        return true;
    }
    return false;
}

static bool wd_pb_key_valid(void *ctx, uint32_t key) {
    (void)ctx;
    return FN(WD_PB_KEY_VALID, uint32_t (*)(uint32_t))(key) != 0u;
}

static bool wd_pb_resolve_path(void *ctx, uint32_t key, char *out_path, size_t cap) {
    (void)ctx;
    if (cap < 64) return false;
    char tmp[96];
    memset(tmp, 0, sizeof(tmp));
    uint32_t rc = FN(WD_PB_RESOLVE_PATH, uint32_t (*)(uint32_t, char *))(key, tmp);
    if (rc != WD_PB_STATUS_OK || !tmp[0]) return false;
    wd_copy_str(out_path, cap, tmp);
    return true;
}

static bool wd_pb_resolve_size(void *ctx, uint32_t key, uint64_t *out_size) {
    (void)ctx;
    uint64_t sz = 0;
    uint32_t rc = FN(WD_PB_FILE_SIZE, uint32_t (*)(uint32_t, uint64_t *))(key, &sz);
    if (rc != WD_PB_STATUS_OK || sz == 0u) return false;
    *out_size = sz;
    return true;
}

/* =========================================================================
 * Route 1 Phase 2 (R256): 100% Read-Only Protect / Rating Metadata Poller
 *   - NEVER modifies Protect bit or Rating XMP/FAT metadata on SD card!
 *   - ALWAYS runs inside wd_card_lock() with wd_pb_vol_guard() pre-check!
 * ========================================================================= */
typedef struct {
    bool allow_lo;
} WdP2fRtCtx;

static uint32_t wd_p2f_rt_read_key(void *vctx) {
#ifdef Z5_WD_QEMU_LOOPBACK
    WdP2fRtCtx *rc = (WdP2fRtCtx *)vctx;
    if (rc && rc->allow_lo && wd_p2f_mock.enable == 1u) {
        return wd_p2f_mock.key;
    }
#else
    (void)vctx;
#endif
    uint32_t k = wd_pb_prop_4810(NULL);
    if (k == 0u) k = wd_pb_read_cache(NULL);
    return k;
}

static bool wd_p2f_rt_vol_ready(void *vctx, uint32_t key) {
#ifdef Z5_WD_QEMU_LOOPBACK
    WdP2fRtCtx *rc = (WdP2fRtCtx *)vctx;
    if (rc && rc->allow_lo && wd_p2f_mock.enable == 1u) {
        uintptr_t v0 = (z5_drive == 'A') ? 1u : 0u;
        uintptr_t v1 = (z5_drive == 'B') ? 1u : 0u;
        return wd_pb_vol_guard(key, z5_drive, v0, v1);
    }
#else
    (void)vctx;
#endif
    return wd_pb_vol_ready(NULL, key);
}

static bool wd_p2f_rt_resolve_photo(void *vctx, uint32_t raw_key, bool prefer_raw, WdPbResolved *out) {
#ifdef Z5_WD_QEMU_LOOPBACK
    WdP2fRtCtx *rc = (WdP2fRtCtx *)vctx;
    if (rc && rc->allow_lo && wd_p2f_mock.enable == 1u) {
        memset(out, 0, sizeof(*out));
        if (raw_key == 0u || wd_p2f_mock.file_size == 0u || !wd_p2f_mock.path[0] || !wd_p2f_mock.name[0])
            return false;
        if (wd_upper(wd_p2f_mock.path[0]) != wd_upper(z5_drive)) return false;
        if (!wd_file_exists_locked(wd_p2f_mock.path)) return false;
        out->key = raw_key;
        out->type = raw_key & 0xFu;
        out->file_size = wd_p2f_mock.file_size;
        wd_copy_str(out->path, sizeof(out->path), wd_p2f_mock.path);
        wd_copy_str(out->name, sizeof(out->name), wd_p2f_mock.name);
        return true;
    }
#else
    (void)vctx;
#endif
    WdPbOps pb_ops = {
        .read_menu_cache = wd_pb_read_cache,
        .prop_get_4810   = wd_pb_prop_4810,
        .vol_ready       = wd_pb_vol_ready,
        .key_type        = wd_pb_key_type,
        .split_pair      = wd_pb_split_pair,
        .key_valid       = wd_pb_key_valid,
        .resolve_path    = wd_pb_resolve_path,
        .resolve_size    = wd_pb_resolve_size,
        .guard_drive     = z5_drive,
    };
    return wd_resolve_playback_key(&pb_ops, NULL, raw_key, prefer_raw, out) &&
           wd_file_exists_locked(out->path);
}

static bool wd_p2f_rt_query_meta(void *vctx, uint32_t raw_key, uint32_t resolved_key, WdP2fMeta *out) {
#ifdef Z5_WD_QEMU_LOOPBACK
    WdP2fRtCtx *rc = (WdP2fRtCtx *)vctx;
    if (rc && rc->allow_lo && wd_p2f_mock.enable == 1u) {
        out->busy          = (wd_p2f_mock.busy != 0u);
        out->protected_bit = (wd_p2f_mock.protected_bit != 0u);
        out->has_rating    = (wd_p2f_mock.has_rating != 0u);
        out->rating        = (int8_t)wd_p2f_mock.rating;
        return true;
    }
#else
    (void)vctx;
#endif
    /* Double-check vol_guard right before calling 0x40875EB4 / 0x40875C34! */
    if (!wd_pb_vol_ready(NULL, raw_key) || !wd_pb_vol_ready(NULL, resolved_key)) return false;

    uint32_t busy = FN(WD_PB_OBJ_BUSY, uint32_t (*)(uint32_t))(raw_key);
    if (!busy && resolved_key != raw_key) {
        busy = FN(WD_PB_OBJ_BUSY, uint32_t (*)(uint32_t))(resolved_key);
    }
    if (busy) {
        out->busy = true;
        out->protected_bit = false;
        out->has_rating = false;
        out->rating = 0;
        return true;
    }

    void *obj = FN(WD_PB_OBJ_GET, void *(*)(uint32_t))(resolved_key);
    if (!obj) return false;

    uint32_t prot = FN(WD_PB_OBJ_PROTECT, uint32_t (*)(void *))(obj);
    uint32_t obj_state = 0u;
    uint8_t ext_b22 = 0u;
    int8_t ext_b23 = 0;
    FN(WD_PB_META_LOCK, void (*)(void))();
    obj_state = *(const volatile uint32_t *)((const uint8_t *)obj + 0x70u);
    const uint8_t *ext = FN(WD_PB_OBJ_EXT, const uint8_t *(*)(void *))(obj);
    if (ext) {
        ext_b22 = ext[0x16];
        ext_b23 = (int8_t)ext[0x17];
    }
    FN(WD_PB_META_UNLOCK, void (*)(void))();
    FN(WD_PB_OBJ_PUT, void (*)(void *))(obj);

    out->busy          = (obj_state == 4u || obj_state == 9u);
    out->protected_bit = (prot & 1u) != 0u;
    out->has_rating    = ((ext_b22 >> 7) & 1u) != 0u;
    out->rating        = ext_b23;
    return true;
}

static void wd_p2f_sync_telemetry(void) {
    atomic_store(&wd.p2f_queued, wd_p2f.q_count);
    atomic_store(&wd.p2f_sent, wd_p2f.sent_total);
    atomic_store(&wd.p2f_dedup_hits, wd_p2f.dedup_hits);
    atomic_store(&wd.p2f_overflow_drops, wd_p2f.overflow_drops);
    atomic_store(&wd.p2f_busy_defers, wd_p2f.busy_defers);
}

static void wd_p2f_poll_once(bool allow_lo) {
    uint32_t mode = atomic_load(&wd.p2f_mode);
    if (mode == WD_P2F_OFF) return;
    if (!wd_card_ok() || atomic_load(&wd.stop_req) != 0u || atomic_load(W(0x6a8)) != 0u) return;

    uint32_t prev_q = wd_p2f.q_count;
    uint32_t prev_d = wd_p2f.dedup_hits;
    uint32_t prev_o = wd_p2f.overflow_drops;
    uint32_t prev_b = wd_p2f.busy_defers;

    if (!wd_card_lock()) return;
    if (wd_card_ok()) {
        WdP2fRtCtx rctx = { .allow_lo = allow_lo };
        WdP2fOps pops = {
            .read_live_key = wd_p2f_rt_read_key,
            .vol_ready     = wd_p2f_rt_vol_ready,
            .resolve_photo = wd_p2f_rt_resolve_photo,
            .query_meta    = wd_p2f_rt_query_meta,
        };
        uint32_t mgen = (uint32_t)m3_media().generation;
        bool prefer_raw = atomic_load(&wd.prefer_raw) != 0u;
        (void)wd_p2f_poll_step(&wd_p2f, &pops, &rctx, mode, prefer_raw, mgen, now_ms());
    }
    wd_card_unlock();

    wd_p2f_sync_telemetry();
    if (wd_p2f.q_count != prev_q || wd_p2f.dedup_hits != prev_d ||
        wd_p2f.overflow_drops != prev_o || wd_p2f.busy_defers != prev_b) {
        wd_publish_fx11();
    }
}

static void wd_extract_dirent_ascii(const uint8_t *rec, char *out, size_t cap) {
    size_t n = 0;
    if (rec[14] || rec[15]) {
        for (size_t i = 0; i < 63 && n + 1 < cap; i++) {
            uint16_t ch = (uint16_t)((unsigned)rec[14 + 2 * i] | ((unsigned)rec[15 + 2 * i] << 8));
            if (!ch) break;
            if (ch < 0x20u || ch > 0x7Eu) { out[0] = '\0'; return; }
            out[n++] = (char)ch;
        }
    } else {
        for (size_t i = 0; i < 14 && n + 1 < cap; i++) {
            uint8_t ch = rec[i];
            if (!ch) break;
            if (ch < 0x20u || ch > 0x7Eu) { out[0] = '\0'; return; }
            out[n++] = (char)ch;
        }
    }
    out[n] = '\0';
}

/* Priority 0: +0U Playback Current Photo Auto-Inheritance (0xA0338AC30 / 0x4810)
 * Priority 1: newest *.JPG / *.HIF (or *.NEF if prefer_raw) in <drive>:\DCIM\<highest DCF dir>\
 * Priority 2: fallback <drive>:\FENESTRA\SENDTEST.JPG
 * Caller must NOT hold m3_lock(true).
 */
static bool wd_select_photo(char path_out[96], char name_out[64], uint32_t *src_out) {
    path_out[0] = '\0';
    name_out[0] = '\0';
    *src_out = WD_SRC_NONE;
    atomic_store(&wd.pb_key_used, 0);
    bool prefer_raw = atomic_load(&wd.prefer_raw) != 0u;

    /* Priority 0: Playback current photo inheritance (R246 C-2: entire call inside wd_card_lock()
     * with NULL volume-table guard + boot-drive match so VFS stat 0x40878018 & B:\ never race!) */
    if (wd_card_lock()) {
        if (wd_card_ok()) {
            WdPbOps pb_ops = {
                .read_menu_cache = wd_pb_read_cache,
                .prop_get_4810   = wd_pb_prop_4810,
                .vol_ready       = wd_pb_vol_ready,
                .key_type        = wd_pb_key_type,
                .split_pair      = wd_pb_split_pair,
                .key_valid       = wd_pb_key_valid,
                .resolve_path    = wd_pb_resolve_path,
                .resolve_size    = wd_pb_resolve_size,
                .guard_drive     = z5_drive,
            };
            WdPbResolved pb;
            if (wd_resolve_playback_photo(&pb_ops, NULL, prefer_raw, &pb) &&
                wd_file_exists_locked(pb.path)) {
                wd_copy_str(path_out, 96, pb.path);
                wd_copy_str(name_out, 64, pb.name);
                *src_out = WD_SRC_PLAYBACK;
                atomic_store(&wd.pb_key_used, pb.key);
                atomic_store(&wd.photo_total_bytes, (uint32_t)pb.file_size);
                wd_card_unlock();
                return true;
            }
        }
        wd_card_unlock();
    }

    if (!wd_card_lock()) return false;
    bool found = false;
    if (wd_card_ok()) {
        char dcim[] = "A:\\DCIM";
        dcim[0] = z5_drive;
        int32_t dfd = -1;
        uint32_t rc = FN(Z5_DIR_OPEN, uint32_t (*)(const char *, int32_t *))(dcim, &dfd);
        char best_dir[16] = {0};
        uint32_t best_dnum = 0;
        if (!rc && dfd >= 0) {
            for (unsigned i = 0; i < 512 && wd_card_ok(); i++) {
                memset(record, 0, sizeof record);
                rc = FN(Z5_DIR_NEXT, uint32_t (*)(int32_t, void *))(dfd, record);
                if (rc) break;
                if ((record[0x20e] & 0x10u) == 0 || (record[0x20e] & 0x08u)) continue;
                char dname[32];
                wd_extract_dirent_ascii(record, dname, sizeof dname);
                uint32_t num = 0;
                if (wd_parse_dcf_dir(dname, &num) && num >= best_dnum) {
                    if (num > best_dnum || wd_strcasecmp_ascii(dname, best_dir) > 0) {
                        best_dnum = num;
                        wd_copy_str(best_dir, sizeof best_dir, dname);
                    }
                }
            }
            if (same_card(NULL)) (void)FN(Z5_DIR_CLOSE, Close)(dfd);
        }

        if (best_dir[0] && wd_card_ok()) {
            char sub[32];
            sub[0] = z5_drive; sub[1] = ':'; sub[2] = '\\';
            sub[3] = 'D'; sub[4] = 'C'; sub[5] = 'I'; sub[6] = 'M'; sub[7] = '\\';
            wd_copy_str(sub + 8, sizeof sub - 8, best_dir);
            int32_t pfd = -1;
            rc = FN(Z5_DIR_OPEN, uint32_t (*)(const char *, int32_t *))(sub, &pfd);
            char best_file[64] = {0};
            if (!rc && pfd >= 0) {
                for (unsigned i = 0; i < 2048 && wd_card_ok(); i++) {
                    memset(record, 0, sizeof record);
                    rc = FN(Z5_DIR_NEXT, uint32_t (*)(int32_t, void *))(pfd, record);
                    if (rc) break;
                    if (record[0x20e] & 0x18u) continue;
                    uint64_t fsz = 0;
                    for (unsigned k = 0; k < 8; k++) fsz |= (uint64_t)record[0x218 + k] << (8u * k);
                    if (fsz == 0 || fsz > 0x7FFFFFFFull) continue;
                    char fname[64];
                    wd_extract_dirent_ascii(record, fname, sizeof fname);
                    if (wd_is_photo_name_ext(fname, prefer_raw)) {
                        if (!best_file[0] || wd_strcasecmp_ascii(fname, best_file) > 0) {
                            wd_copy_str(best_file, sizeof best_file, fname);
                        }
                    }
                }
                if (same_card(NULL)) (void)FN(Z5_DIR_CLOSE, Close)(pfd);
            }
            if (best_file[0]) {
                size_t sl = wd_strlen(sub, sizeof sub);
                wd_copy_str(path_out, 96, sub);
                if (sl + 1 < 96) {
                    path_out[sl] = '\\';
                    wd_copy_str(path_out + sl + 1, 96 - sl - 1, best_file);
                }
                wd_copy_str(name_out, 64, best_file);
                *src_out = WD_SRC_DCIM;
                found = true;
            }
        }

        if (!found && wd_card_ok()) {
            char fallback[] = "A:\\FENESTRA\\SENDTEST.JPG";
            fallback[0] = z5_drive;
            if (wd_file_exists_locked(fallback)) {
                wd_copy_str(path_out, 96, fallback);
                wd_copy_str(name_out, 64, "SENDTEST.JPG");
                *src_out = WD_SRC_SENDTEST;
                found = true;
            }
        }
    }
    wd_card_unlock();
    return found;
}

typedef struct {
    void *shm_raw;
    uint8_t *shm;
    uint32_t shm_off;
    uint32_t seq;
    uint32_t sess_id;
    uint64_t hb;
    bool ch0_dispatched;  /* R235 C-1: set BEFORE WD_CH0_SEND_CMD3! */
    bool kboot_up;
    bool coh_ok;
    bool sendd_staged;
    uint32_t radio_owner; /* enum wd_radio_owner */
    bool rail_owner;      /* R265 [P0-1]: true ONLY when WE powered BCM43455 rail via 0x40D0EDC8 */
    bool net_started;     /* true when kboot launched STA or AP daemons */
    /* Route 1 Phase 2 (R256): persistent transport across P2F burst without Wi-Fi reconnect */
    bool allow_lo;
    bool transport_ready;
    bool auto_flipped_s2;     /* R266 M-2: auto-flip Stage 1->2 AT MOST ONCE per session! */
    uint32_t active_sess_mode;
    uint32_t active_sess_flags;
    char locked_peer_ip[24];
    uint32_t locked_peer_port;
    bool locked_peer_https;
    uint32_t pending_p2f_seq; /* R257 L-2: full 32-bit monotonic seq passed in ctrl.p2f_seq */
    bool p0_claimed;          /* M1: Pool 0 P0_WIRELESS mutual exclusion with P0_SWAP/P0_SCAN */
} WdConn;

static void wd_issue_cmd_raw(WdConn *c, uint32_t cmd, uint32_t sess, uint32_t mode,
                             uint32_t off, uint32_t len, uint64_t fsize,
                             uint32_t crc, uint32_t flags) {
    volatile kshm_rtos_ctrl_t *ctrl = (volatile kshm_rtos_ctrl_t *)(c->shm + KSHM_CTRL_OFF);
    c->seq++;
    c->hb++;
    ctrl->magic       = KSHM_CTRL_MAGIC;
    ctrl->version     = KSHM_VERSION;
    ctrl->cmd         = cmd;
    ctrl->session_id  = sess;
    ctrl->mode        = mode;
    ctrl->data_off    = off;
    ctrl->data_len    = len;
    ctrl->file_size   = fsize;
    ctrl->chunk_crc32 = crc;
    ctrl->flags       = flags;
    ctrl->rtos_hb     = c->hb;
    ctrl->p2f_seq     = (cmd == KSHM_CMD_SESS_START) ? c->pending_p2f_seq : 0u;
    ctrl->reserved    = 0u;
    __asm__ volatile("dmb sy" ::: "memory");
    ctrl->seq         = c->seq;
    atomic_store_explicit(&wd_active_cmd_seq, c->seq, memory_order_release);
    wd_dcache_clean((const void *)ctrl, sizeof(*ctrl));
}

/* R267 [C-3]: Lock-free, zero-sleep one-shot DAEMON_EXIT hint for terminal shutdown (< 1 ms).
 * Atomic CAS on wd_fast_exit_sent prevents duplicate seq writes between flush_task & worker. */
static void wd_send_fast_exit_once(void) {
    uintptr_t shm_va = atomic_load_explicit(&wd_active_shm_va, memory_order_acquire);
    if (!shm_va) return;
    uint32_t zero = 0u;
    if (!z5_compare32(&wd_fast_exit_sent, &zero, 1u)) return;
    volatile kshm_rtos_ctrl_t *ctrl = (volatile kshm_rtos_ctrl_t *)(shm_va + KSHM_CTRL_OFF);
    uint32_t next_seq = atomic_load_explicit(&wd_active_cmd_seq, memory_order_acquire) + 1u;
    uint32_t sess = atomic_load_explicit(&wd_active_sess_id, memory_order_acquire);
    ctrl->magic       = KSHM_CTRL_MAGIC;
    ctrl->version     = KSHM_VERSION;
    ctrl->cmd         = KSHM_CMD_DAEMON_EXIT;
    ctrl->session_id  = sess;
    ctrl->mode        = 0u;
    ctrl->data_off    = 0u;
    ctrl->data_len    = 0u;
    ctrl->file_size   = 0u;
    ctrl->chunk_crc32 = 0u;
    ctrl->flags       = 0u;
    ctrl->rtos_hb     = ctrl->rtos_hb + 1u;
    ctrl->p2f_seq     = 0u;
    ctrl->reserved    = 0u;
    __asm__ volatile("dmb sy" ::: "memory");
    ctrl->seq         = next_seq;
    atomic_store_explicit(&wd_active_cmd_seq, next_seq, memory_order_release);
    wd_dcache_clean((const void *)ctrl, sizeof(*ctrl));
}

static bool wd_check_external_preempt(WdConn *c);

static bool wd_issue_cmd(WdConn *c, uint32_t cmd, uint32_t sess, uint32_t mode,
                         uint32_t off, uint32_t len, uint64_t fsize,
                         uint32_t crc, uint32_t flags) {
    /* R267 [C-3]: ZERO post-abort dispatch! Check terminal shutdown on all non-EXIT cmds,
     * and check wd_should_abort() + wd_check_external_preempt() before every business cmd! */
    if (cmd != KSHM_CMD_DAEMON_EXIT && wd_is_terminal_shutdown()) {
        atomic_store(&wd.stop_req, 1u);
        return false;
    }
    if (cmd != KSHM_CMD_DAEMON_EXIT && cmd != KSHM_CMD_SESS_ABORT && cmd != KSHM_CMD_NET_DOWN) {
        if (wd_should_abort() || wd_check_external_preempt(c)) return false;
    }
    wd_issue_cmd_raw(c, cmd, sess, mode, off, len, fsize, crc, flags);
    return true;
}

static void wd_bump_hb(WdConn *c) {
    volatile kshm_rtos_ctrl_t *ctrl = (volatile kshm_rtos_ctrl_t *)(c->shm + KSHM_CTRL_OFF);
    c->hb++;
    ctrl->rtos_hb = c->hb;
    __asm__ volatile("dmb sy" ::: "memory");
    wd_dcache_clean((const void *)ctrl, sizeof(*ctrl));
}

static bool wd_check_external_preempt(WdConn *c) {
    if (wd_is_terminal_shutdown()) {
        atomic_store(&wd.stop_req, 1u);
        return true;
    }
    if (!c || c->allow_lo || !c->kboot_up) return false;
    wd_snapshot_ctrlwm();
    uint8_t wm_init = (uint8_t)atomic_load(&wd.wm_init_snap);
    uint8_t wm_flags = (uint8_t)atomic_load(&wd.wm_flags_snap);
    if (wd_should_preempt_borrow(c->radio_owner, c->allow_lo, wm_init, wm_flags)) {
        atomic_store(&wd.stop_req, 1u);
        return true;
    }
    return false;
}

/* R267 [C-4/H-2]: Acquire-ordered ACK wait; zeros *st_out on entry and requires exact
 * ack_seq == c->seq (never accepts stale/out-of-order EXITED for exit confirmation!). */
static bool wd_wait_ack(WdConn *c, uint32_t timeout_ms, bool abortable,
                        kshm_linux_stat_t *st_out) {
    memset(st_out, 0, sizeof(*st_out));
    volatile kshm_linux_stat_t *stat_shm = (volatile kshm_linux_stat_t *)(c->shm + KSHM_STAT_OFF);
    uint64_t t0 = now_ms(), last_hb = t0;
    while (now_ms() - t0 < timeout_ms) {
        if (wd_is_terminal_shutdown()) {
            atomic_store(&wd.stop_req, 1u);
            return false;
        }
        if (abortable && wd_should_abort()) return false;
        wd_dcache_inval((const void *)stat_shm, sizeof(*stat_shm));
        uint32_t aseq = stat_shm->ack_seq;
        __asm__ volatile("dmb sy" ::: "memory");
        if (stat_shm->magic == KSHM_STAT_MAGIC && aseq == c->seq) {
            wd_dcache_inval((const void *)stat_shm, sizeof(*stat_shm));
            __asm__ volatile("dmb sy" ::: "memory");
            memcpy(st_out, (const void *)stat_shm, sizeof(*st_out));
            if (st_out->magic == KSHM_STAT_MAGIC && st_out->ack_seq == c->seq) {
                return true;
            }
        } else if (abortable && stat_shm->magic == KSHM_STAT_MAGIC &&
                   stat_shm->state == KSHM_STATE_EXITED) {
            /* Unexpected kboot watchdog/crash exit during normal command -> abort cleanly */
            memcpy(st_out, (const void *)stat_shm, sizeof(*st_out));
            return true;
        }
        uint64_t now = now_ms();
        if (now - last_hb >= 200u) {
            if (abortable && wd_check_external_preempt(c)) return false;
            wd_bump_hb(c);
            last_hb = now;
        }
        if (fx_port_task_delay_ticks(2) != FX_OK) return false;
    }
    return false;
}

static void wd_read_out(WdConn *c, kshm_out_t *out) {
    const void *src = c->shm + KSHM_OUT_OFF;
    wd_dcache_inval(src, sizeof(*out));
    __asm__ volatile("dmb sy" ::: "memory");
    memcpy(out, src, sizeof(*out));
}

/* R267 [C-4]: Non-overwriting pinned SHM table + background reclaim on confirmed exit ACK */
static void wd_try_reclaim_pinned_shm(void) {
    if (atomic_load(&wd_pinned_active) == 0u || wd_is_terminal_shutdown()) return;
    for (unsigned i = 0; i < 8u; i++) {
        if (!wd_pinned_shm[i].occupied) continue;
        volatile kshm_linux_stat_t *stat_shm =
            (volatile kshm_linux_stat_t *)(wd_pinned_shm[i].shm + KSHM_STAT_OFF);
        wd_dcache_inval((const void *)stat_shm, sizeof(*stat_shm));
        uint32_t aseq = stat_shm->ack_seq;
        __asm__ volatile("dmb sy" ::: "memory");
        if (wd_is_confirmed_exit_ack(wd_pinned_shm[i].exit_seq, stat_shm->magic, aseq, stat_shm->state)) {
            FN(WD_LINUX_SHM_FREE, void (*)(void *))(wd_pinned_shm[i].raw);
            wd_pinned_shm[i].raw = NULL;
            wd_pinned_shm[i].shm = NULL;
            wd_pinned_shm[i].exit_seq = 0u;
            wd_pinned_shm[i].occupied = 0u;
            uint32_t cur = atomic_load(&wd_pinned_active);
            if (cur > 0u) atomic_store(&wd_pinned_active, cur - 1u);
            z5_add(&wd.shm_freed, 1u);
        }
    }
}

static void wd_record_pinned_shm(void *raw, uint8_t *shm, uint32_t exit_seq) {
    for (unsigned i = 0; i < 8u; i++) {
        if (!wd_pinned_shm[i].occupied) {
            wd_pinned_shm[i].raw = raw;
            wd_pinned_shm[i].shm = shm;
            wd_pinned_shm[i].exit_seq = exit_seq;
            wd_pinned_shm[i].occupied = 1u;
            break;
        }
    }
    atomic_store(&wd_pinned_active, atomic_load(&wd_pinned_active) + 1u);
    z5_add(&wd.shm_pinned, 1u);
}

/* R266/R267 [M-1]: Invalidate session+generation-bound QR snapshot under seqlock. */
static void wd_invalidate_qr_snapshot(void) {
    atomic_store_explicit(&wd_qr_active_sess, 0u, memory_order_release);
    atomic_store_explicit(&wd_qr_s1_ready, 0u, memory_order_release);
    atomic_store_explicit(&wd_qr_s2_ready, 0u, memory_order_release);
    uint32_t seq = atomic_load_explicit(&wd_qr_seq, memory_order_relaxed);
    atomic_store_explicit(&wd_qr_seq, (seq + 1u) | 1u, memory_order_release);
    atomic_thread_fence(memory_order_release);
    wd_qr_snap.session_id = 0u;
    wd_qr_snap.gen = 0u;
    wd_qr_snap.s1_ready = 0u;
    wd_qr_snap.s2_ready = 0u;
    atomic_thread_fence(memory_order_release);
    atomic_store_explicit(&wd_qr_seq, (seq + 2u) & ~1u, memory_order_release);
    atomic_store(&wd_qr_painted_sess, 0u);
    atomic_store(&wd_qr_painted_gen, 0u);
}

/* R246 H-1 + R267 M-1: Publish immutable QR matrices + card metadata bound to (session_id, gen)
 * atomically under seqlock so GUI never observes torn or cross-session QR data! */
static void wd_publish_qr_snapshot(uint32_t session_id, const char *ssid, const char *psk,
                                   uint32_t ip_be32, uint32_t port, const char *token) {
#ifdef Z5_V060
    char s1[224], s2[96];
#else
    char s1[96], s2[96];
#endif
    uint32_t r1 = 0u, r2 = 0u;
    uint32_t next_gen = atomic_load_explicit(&wd_qr_gen, memory_order_relaxed) + 1u;
    if (!next_gen) next_gen = 1u;
    atomic_store_explicit(&wd_qr_active_sess, 0u, memory_order_release);
    atomic_store_explicit(&wd_qr_s1_ready, 0u, memory_order_release);
    atomic_store_explicit(&wd_qr_s2_ready, 0u, memory_order_release);
    uint32_t seq = atomic_load_explicit(&wd_qr_seq, memory_order_relaxed);
    atomic_store_explicit(&wd_qr_seq, (seq + 1u) | 1u, memory_order_release);
    atomic_thread_fence(memory_order_release);

    memset(&wd_qr_snap, 0, sizeof(wd_qr_snap));
    wd_qr_snap.session_id = session_id;
    wd_qr_snap.gen = next_gen;
    if (ssid && ssid[0] && psk && psk[0]) {
        wd_format_wifi_qr(s1, sizeof(s1), ssid, psk);
        r1 = qr_min_encode_text(s1, QR_ECC_L, &wd_qr_snap.m1) ? 1u : 0u;
    }
    if (ip_be32) {
        wd_format_url_qr(s2, sizeof(s2), ip_be32, port ? port : KSHM_DEFAULT_PORT, token);
        r2 = qr_min_encode_text(s2, QR_ECC_L, &wd_qr_snap.m2) ? 1u : 0u;
    }
    wd_qr_snap.s1_ready = (uint8_t)r1;
    wd_qr_snap.s2_ready = (uint8_t)r2;
    wd_qr_snap.card.net_mode    = atomic_load(&wd.net_mode);
    wd_qr_snap.card.ap_band     = atomic_load(&wd.ap_band);
    wd_qr_snap.card.ip_be32     = ip_be32;
    wd_qr_snap.card.port        = port ? port : KSHM_DEFAULT_PORT;
    wd_qr_snap.card.photo_total = atomic_load(&wd.photo_total_bytes);
    wd_qr_snap.card.p2f_mode    = atomic_load(&wd.p2f_mode);
    wd_qr_snap.card.p2f_queued  = atomic_load(&wd.p2f_queued);
    wd_qr_snap.card.p2f_sent    = atomic_load(&wd.p2f_sent);
    wd_qr_snap.card.has_s1      = (uint8_t)r1;
    wd_qr_snap.card.has_s2      = (uint8_t)r2;
    wd_copy_str(wd_qr_snap.card.ssid, sizeof(wd_qr_snap.card.ssid), ssid ? ssid : "");
    wd_copy_str(wd_qr_snap.card.psk, sizeof(wd_qr_snap.card.psk), psk ? psk : "");
    wd_copy_str(wd_qr_snap.card.pin, sizeof(wd_qr_snap.card.pin), wd.pin_str);
    wd_copy_str(wd_qr_snap.card.photo_name, sizeof(wd_qr_snap.card.photo_name), wd.photo_name);
    wd_copy_str(wd_qr_snap.card.client_ip, sizeof(wd_qr_snap.card.client_ip), wd.ap_client_ip);

    atomic_thread_fence(memory_order_release);
    atomic_store_explicit(&wd_qr_seq, (seq + 2u) & ~1u, memory_order_release);
    atomic_store_explicit(&wd_qr_gen, next_gen, memory_order_release);
    atomic_store_explicit(&wd_qr_s1_ready, r1, memory_order_release);
    atomic_store_explicit(&wd_qr_s2_ready, r2, memory_order_release);
    atomic_store_explicit(&wd_qr_active_sess, session_id, memory_order_release);
}

static void wd_update_qr_snapshot_client(uint32_t session_id, const char *client_ip) {
    if (session_id == 0u || atomic_load_explicit(&wd_qr_active_sess, memory_order_acquire) != session_id)
        return;
    uint32_t next_gen = atomic_load_explicit(&wd_qr_gen, memory_order_relaxed) + 1u;
    if (!next_gen) next_gen = 1u;
    uint32_t seq = atomic_load_explicit(&wd_qr_seq, memory_order_relaxed);
    atomic_store_explicit(&wd_qr_seq, (seq + 1u) | 1u, memory_order_release);
    atomic_thread_fence(memory_order_release);
    if (wd_qr_snap.session_id == session_id) {
        wd_qr_snap.gen = next_gen;
        wd_copy_str(wd_qr_snap.card.client_ip, sizeof(wd_qr_snap.card.client_ip), client_ip ? client_ip : "");
        wd_qr_snap.card.p2f_mode   = atomic_load(&wd.p2f_mode);
        wd_qr_snap.card.p2f_queued = atomic_load(&wd.p2f_queued);
        wd_qr_snap.card.p2f_sent   = atomic_load(&wd.p2f_sent);
    }
    atomic_thread_fence(memory_order_release);
    atomic_store_explicit(&wd_qr_seq, (seq + 2u) & ~1u, memory_order_release);
    atomic_store_explicit(&wd_qr_gen, next_gen, memory_order_release);
}

/* =========================================================================
 * R267 [C-1 / C-2]: 100% Read-Only Passive BORROW Radio Check
 *   - NEVER mutates ctrlWM or PMIC rails on physical Nikon Z5II!
 *   - Eliminates ALL ctrlWM slot/callback races and BT SnapBridge rail risks
 *     by construction (zero calls to 0x40D0EDC8/EF40/EF78 or 0x40D10D88/DD4/E20).
 * ========================================================================= */
static bool wd_ctrlwm_check_borrow(WdConn *c, bool allow_lo) {
    wd_snapshot_ctrlwm();
    uint8_t wm_init = (uint8_t)atomic_load(&wd.wm_init_snap);
    uint8_t wm_flags = (uint8_t)atomic_load(&wd.wm_flags_snap);
    bool linux_susp = FN(WD_LINUX_SUSPENDED, uint8_t (*)(void))() != 0u;
    uint32_t arb = wd_radio_arbitrate(wm_init, wm_flags, linux_susp, false);

    if (arb == 1u) {
        c->radio_owner = WD_RADIO_BORROW;
        c->rail_owner = false;
        atomic_store(&wd.radio_owner, WD_RADIO_BORROW);
        wd_publish_fx11();
        return true;
    }
    c->radio_owner = WD_RADIO_NONE;
    c->rail_owner = false;
    atomic_store(&wd.radio_owner, WD_RADIO_NONE);
    wd_publish_fx11();
    return allow_lo; /* Real HW: allow_lo is always false -> clean WD_STATE_NO_WIFI! */
}

/* R267 [C-1..C-4 / M-1] Strict Ordered Teardown Barrier:
 *   1. Terminal shutdown -> fast_shutdown (< 1 ms, zero locks/waits, lock-free DAEMON_EXIT hint).
 *   2. Real-HW BORROW: NEVER calls NET_DOWN or ctrlWM writes; sends SESS_ABORT + DAEMON_EXIT only!
 *   3. QEMU-only mock AP/STA: sends NET_DOWN when net_started && radio_owner != BORROW.
 *   4. Frees 256 KiB share_mem ONLY on release-ordered exact-seq EXITED ACK; otherwise records
 *      in non-overwriting wd_pinned_shm[] for later safe reclaim!
 */
static void wd_teardown(WdConn *c, bool fast_shutdown) {
    wd_invalidate_qr_snapshot();
    if (!c->shm_raw) {
        if (c->p0_claimed) {
            (void)pool0_wireless_end(&pool0);
            c->p0_claimed = false;
        }
        wd_clear_session_telemetry(false);
        return;
    }
    bool fast = fast_shutdown || wd_is_terminal_shutdown();
    atomic_store(&wd.state, WD_STATE_STOPPING);
    atomic_store(&wd.qr_overlay_on, 0);
    atomic_store(&wd.qr_stage, 0);
    atomic_store(&wd.qr_stage_painted, 0);
    atomic_store(&wd.qr_repaint_req, 0);
    wd_publish_fx11();

    bool exited_ack = false;
    uint32_t exit_seq = 0u;
    bool standby_pause = (!fast && atomic_load(W(0x6a8)) == 1u);

    if (c->kboot_up && !fast) {
        kshm_linux_stat_t st;
        if (wd_issue_cmd(c, KSHM_CMD_SESS_ABORT, c->sess_id, 0, 0, 0, 0, 0, 0)) {
            (void)wd_wait_ack(c, standby_pause ? 300u : 1200u, false, &st);
        }
#ifdef Z5_WD_QEMU_LOOPBACK
        if (c->net_started && c->radio_owner != WD_RADIO_BORROW && !wd_is_terminal_shutdown()) {
            if (wd_issue_cmd(c, KSHM_CMD_NET_DOWN, 0, 0, 0, 0, 0, 0, 0) &&
                wd_wait_ack(c, standby_pause ? 700u : 2500u, false, &st) &&
                st.ack_seq == c->seq &&
                st.state == KSHM_STATE_NET_DOWN) {
                atomic_store(&wd.net_down_ok, 1u);
            }
            c->net_started = false;
        }
#endif
        if (!wd_is_terminal_shutdown()) {
            wd_issue_cmd_raw(c, KSHM_CMD_DAEMON_EXIT, c->sess_id, 0, 0, 0, 0, 0, 0);
            exit_seq = c->seq;
            if (wd_wait_ack(c, standby_pause ? 700u : 2500u, false, &st) &&
                wd_is_confirmed_exit_ack(exit_seq, st.magic, st.ack_seq, st.state)) {
                exited_ack = true;
            }
        } else {
            wd_send_fast_exit_once();
            exit_seq = atomic_load_explicit(&wd_active_cmd_seq, memory_order_acquire);
        }
    } else if (c->kboot_up && fast) {
        /* R267 [C-3]: Non-blocking lock-free single-shot exit directly; zero waits! */
        wd_send_fast_exit_once();
        exit_seq = atomic_load_explicit(&wd_active_cmd_seq, memory_order_acquire);
    } else if (c->ch0_dispatched && !fast) {
        volatile kshm_linux_stat_t *stat_shm = (volatile kshm_linux_stat_t *)(c->shm + KSHM_STAT_OFF);
        uint64_t t0 = now_ms();
        uint32_t wait_ms = standby_pause ? 800u : 1500u;
        while (now_ms() - t0 < wait_ms && !wd_is_terminal_shutdown()) {
            wd_dcache_inval((const void *)stat_shm, sizeof(*stat_shm));
            __asm__ volatile("dmb sy" ::: "memory");
            if (stat_shm->magic == KSHM_STAT_MAGIC && stat_shm->state == KSHM_STATE_IDLE) {
                c->kboot_up = true;
                kshm_linux_stat_t st;
                wd_issue_cmd_raw(c, KSHM_CMD_DAEMON_EXIT, 0, 0, 0, 0, 0, 0, 0);
                exit_seq = c->seq;
                if (wd_wait_ack(c, standby_pause ? 700u : 2000u, false, &st) &&
                    wd_is_confirmed_exit_ack(exit_seq, st.magic, st.ack_seq, st.state)) {
                    exited_ack = true;
                }
                break;
            }
            if (fx_port_task_delay_ticks(2) != FX_OK) break;
        }
    }

    atomic_store_explicit(&wd_active_shm_va, 0u, memory_order_release);
    atomic_store_explicit(&wd_active_sess_id, 0u, memory_order_release);

    if (wd_can_free_shm(c->ch0_dispatched, c->kboot_up, exited_ack)) {
        FN(WD_LINUX_SHM_FREE, void (*)(void *))(c->shm_raw);
        z5_add(&wd.shm_freed, 1);
    } else {
        /* R267 [C-4]: Record in non-overwriting pinned table for safe background reclaim! */
        wd_record_pinned_shm(c->shm_raw, c->shm, exit_seq);
    }

    c->shm_raw = NULL;
    c->shm = NULL;
    c->ch0_dispatched = false;
    c->kboot_up = false;
    c->coh_ok = false;
    c->sendd_staged = false;
    c->net_started = false;
    c->radio_owner = WD_RADIO_NONE;
    c->rail_owner = false;
    c->transport_ready = false;
    c->auto_flipped_s2 = false;
    c->active_sess_mode = 0u;
    c->active_sess_flags = 0u;
    c->locked_peer_ip[0] = '\0';
    c->locked_peer_port = 0u;
    c->locked_peer_https = false;
    wd_p2f_clear_queue(&wd_p2f);
    wd_p2f_sync_telemetry();
    atomic_store(&wd.kboot_pid, 0);
    atomic_store(&wd.shm_off, 0);
    if (c->p0_claimed) {
        (void)pool0_wireless_end(&pool0);
        c->p0_claimed = false;
    }
    wd_clear_session_telemetry(false);
}

static bool wd_boot_kboot(WdConn *c) {
    atomic_store(&wd.state, WD_STATE_BOOTING);
    wd_publish_fx11();

    /* R267 [C-4]: Reclaim any confirmed pinned SHM; refuse new boot if unconfirmed kboot remains! */
    wd_try_reclaim_pinned_shm();
    if (atomic_load(&wd_pinned_active) != 0u) {
        atomic_store(&wd.last_err, WD_ERR_SHM_ALLOC);
        return false;
    }

    uint8_t ready = *(const volatile uint8_t *)WD_LINUX_CH0_READY;
    atomic_store(&wd.ch0_ready, ready == 1u ? 1u : 0u);
    if (ready != 1u) {
        atomic_store(&wd.last_err, WD_ERR_CH0_NOT_READY);
        return false;
    }

    if (!pool0_wireless_begin(&pool0, z5_pool_remaining())) {
        atomic_store(&wd.last_err, WD_ERR_SHM_ALLOC);
        return false;
    }
    c->p0_claimed = true;

    void *raw = FN(WD_LINUX_SHM_ALLOC, void *(*)(uint32_t))(KSHM_TOTAL_SIZE + 0x1000u);
    if (!raw) {
        (void)pool0_wireless_end(&pool0);
        c->p0_claimed = false;
        atomic_store(&wd.last_err, WD_ERR_SHM_ALLOC);
        return false;
    }
    uintptr_t aligned = ((uintptr_t)raw + 0xFFFull) & ~(uintptr_t)0xFFFull;
    if (aligned < WD_LINUX_SHM_BASE ||
        aligned + KSHM_TOTAL_SIZE > WD_LINUX_SHM_BASE + WD_LINUX_SHM_SIZE) {
        FN(WD_LINUX_SHM_FREE, void (*)(void *))(raw);
        (void)pool0_wireless_end(&pool0);
        c->p0_claimed = false;
        atomic_store(&wd.last_err, WD_ERR_SHM_ALLOC);
        return false;
    }
    c->shm_raw = raw;
    c->shm = (uint8_t *)aligned;
    c->shm_off = (uint32_t)(aligned - WD_LINUX_SHM_BASE);
    c->seq = 0;
    c->sess_id = 0;
    c->hb = 1;
    c->ch0_dispatched = false;
    c->kboot_up = false;
    c->net_started = false;
    memset(c->shm, 0, KSHM_TOTAL_SIZE);
    wd_dcache_clean(c->shm, KSHM_TOTAL_SIZE);
    atomic_store(&wd.shm_off, c->shm_off);

    char kpath[] = "A:\\FENESTRA\\KBOOT.SH";
    kpath[0] = z5_drive;
    uint64_t ksize = 0;
    char *cmd_buf = NULL;
    uint32_t got = 0;
    bool read_ok = false;
    if (wd_card_lock()) {
        int32_t fd = wd_open_size_locked(kpath, &ksize);
        if (fd >= 0) {
            if (ksize >= 32u && ksize <= 65536u) {
                cmd_buf = FN(WD_LINUX_SHM_ALLOC, void *(*)(uint32_t))((uint32_t)ksize + 64u);
                if (cmd_buf) {
                    if (!z5_dma_read(fd, cmd_buf, (uint32_t)ksize, &got) && got == (uint32_t)ksize) {
                        cmd_buf[got] = '\0';
                        read_ok = true;
                    }
                }
            }
            if (same_card(NULL)) (void)FN(Z5_CLOSE, Close)(fd);
        }
        wd_card_unlock();
    }
    if (!read_ok || !cmd_buf) {
        if (cmd_buf) FN(WD_LINUX_SHM_FREE, void (*)(void *))(cmd_buf);
        atomic_store(&wd.last_err, WD_ERR_NO_KBOOT_SH);
        return false;
    }

    size_t patched = wd_patch_kboot_sh(cmd_buf, (size_t)got, c->shm_off);
    if (patched == 0) {
        FN(WD_LINUX_SHM_FREE, void (*)(void *))(cmd_buf);
        atomic_store(&wd.last_err, WD_ERR_BAD_KBOOT_SH);
        return false;
    }
    wd_dcache_clean(cmd_buf, (uint32_t)patched + 1u);

    c->ch0_dispatched = true;
    __asm__ volatile("dmb sy" ::: "memory");
    (void)FN(WD_CH0_SEND_CMD3, int (*)(void *))(cmd_buf);

    volatile kshm_linux_stat_t *stat_shm = (volatile kshm_linux_stat_t *)(c->shm + KSHM_STAT_OFF);
    uint64_t t0 = now_ms();
    while (now_ms() - t0 < 15000u) {
        if (wd_should_abort()) {
            atomic_store(&wd.last_err, WD_ERR_EJECTED);
            return false;
        }
        wd_dcache_inval((const void *)stat_shm, sizeof(*stat_shm));
        if (stat_shm->magic == KSHM_STAT_MAGIC && stat_shm->state == KSHM_STATE_IDLE) {
            c->kboot_up = true;
            atomic_store_explicit(&wd_fast_exit_sent, 0u, memory_order_release);
            atomic_store_explicit(&wd_active_cmd_seq, c->seq, memory_order_release);
            atomic_store_explicit(&wd_active_sess_id, c->sess_id, memory_order_release);
            atomic_store_explicit(&wd_active_shm_va, (uintptr_t)c->shm, memory_order_release);
            atomic_store(&wd.kboot_pid, stat_shm->pid);
            wd_bump_hb(c);
            return true;
        }
        if (fx_port_task_delay_ticks(5) != FX_OK) return false;
    }
    atomic_store(&wd.last_err, WD_ERR_KBOOT_TIMEOUT);
    return false;
}

static bool wd_run_coherence_gate(WdConn *c) {
    atomic_store(&wd.state, WD_STATE_COH);
    atomic_store(&wd.coh_rounds, 0);
    atomic_store(&wd.coh_err, 0);
    wd_publish_fx11();

    uint32_t seed = (uint32_t)now_ms() ^ 0x5A352026u;
    uint8_t pat[64], exp[64];
    kshm_linux_stat_t st;
    kshm_out_t out;

    for (uint32_t r = 0; r < KSHM_COH_REQUIRED_ROUNDS; r++) {
        if (wd_should_abort()) {
            atomic_store(&wd.last_err, WD_ERR_EJECTED);
            return false;
        }
        uint32_t off = (r < 128u) ? 0u : ((r & 3u) * 64u);
        kshm_coh_fill(pat, seed, r);
        kshm_coh_transform(pat, exp, r);
        uint32_t crc_in = kshm_crc32(pat, 64);
        uint32_t crc_exp = kshm_crc32(exp, 64);
        uint8_t *slot = c->shm + KSHM_RING_OFF + off;
        memcpy(slot, pat, 64);
        wd_dcache_clean(slot, 64);

        if (!wd_issue_cmd(c, KSHM_CMD_COH_PING, 0, 0, off, 64, 0, crc_in, r) ||
            !wd_wait_ack(c, 5000u, true, &st) || st.state != KSHM_STATE_IDLE || st.err_code != KSHM_OK) {
            wd_read_out(c, &out);
            atomic_store(&wd.coh_mode, out.coh_mode ? out.coh_mode : KSHM_COH_FAIL);
            atomic_store(&wd.coh_err, out.coh_err ? out.coh_err : 1u);
            atomic_store(&wd.last_err, WD_ERR_COH_FAIL);
            wd_publish_fx11();
            return false;
        }
        wd_read_out(c, &out);
        bool match = (out.coh_echo_crc == crc_exp) && (out.coh_rounds == r + 1u);
        for (unsigned i = 0; match && i < 64; i++) {
            if (out.coh_echo[i] != exp[i]) match = false;
        }
        if (!match) {
            atomic_store(&wd.coh_mode, KSHM_COH_FAIL);
            atomic_store(&wd.coh_err, atomic_load(&wd.coh_err) + 1u);
            atomic_store(&wd.last_err, WD_ERR_COH_FAIL);
            wd_publish_fx11();
            return false;
        }
        atomic_store(&wd.coh_rounds, r + 1u);
        atomic_store(&wd.coh_mode, out.coh_mode);
        if ((r & 63u) == 63u) wd_publish_fx11();
    }
    c->coh_ok = true;
    wd_publish_fx11();
    return true;
}

static bool wd_stage_sendd(WdConn *c) {
    atomic_store(&wd.state, WD_STATE_STAGING);
    wd_publish_fx11();

    char spath[] = "A:\\FENESTRA\\SENDD.BIN";
    spath[0] = z5_drive;
    uint64_t ssize = 0;
    int32_t fd = -1;
    if (wd_card_lock()) {
        fd = wd_open_size_locked(spath, &ssize);
        wd_card_unlock();
    }
    if (fd < 0 || ssize < 1024u || ssize > 2u * 1024u * 1024u) {
        if (fd >= 0 && wd_card_lock()) {
            if (same_card(NULL)) (void)FN(Z5_CLOSE, Close)(fd);
            wd_card_unlock();
        }
        atomic_store(&wd.last_err, WD_ERR_NO_SENDD);
        return false;
    }

    kshm_meta_t *meta = (kshm_meta_t *)(c->shm + KSHM_META_OFF);
    memset(meta, 0, sizeof(*meta));
    wd_copy_str(meta->stage_name, sizeof meta->stage_name, "sendd");
    meta->stage_total_size = ssize;
    wd_dcache_clean(meta, sizeof(*meta));

    kshm_linux_stat_t st;
    if (!wd_issue_cmd(c, KSHM_CMD_STAGE_BEGIN, 0, 0, 0, 0, 0, 0, 0) ||
        !wd_wait_ack(c, 5000u, true, &st) || st.state != KSHM_STATE_STAGING) {
        if (wd_card_lock()) {
            if (same_card(NULL)) (void)FN(Z5_CLOSE, Close)(fd);
            wd_card_unlock();
        }
        atomic_store(&wd.last_err, WD_ERR_STAGE_FAIL);
        return false;
    }

    kshm_sha256_ctx rtos_sha;
    kshm_sha256_init(&rtos_sha);
    uint64_t sent = 0;
    unsigned slot_idx = 0;
    bool ok = true;
    while (sent < ssize) {
        if (wd_should_abort()) { ok = false; break; }
        uint32_t want = (ssize - sent > KSHM_MAX_CHUNK) ? KSHM_MAX_CHUNK : (uint32_t)(ssize - sent);
        uint32_t off = (slot_idx % 3u) * KSHM_MAX_CHUNK;
        uint8_t *dst = c->shm + KSHM_RING_OFF + off;
        uint32_t got = 0;
        if (!wd_card_lock()) { ok = false; break; }
        uint32_t rrc = wd_card_ok() ? z5_dma_read(fd, dst, want, &got) : 1u;
        wd_card_unlock();
        if (rrc || got != want) { ok = false; break; }
        kshm_sha256_update(&rtos_sha, dst, got);
        uint32_t crc = kshm_crc32(dst, got);
        wd_dcache_clean(dst, got);
        if (!wd_issue_cmd(c, KSHM_CMD_STAGE_CHUNK, 0, 0, off, got, 0, crc, 0) ||
            !wd_wait_ack(c, 10000u, true, &st) || st.state != KSHM_STATE_STAGING) {
            ok = false;
            break;
        }
        sent += got;
        slot_idx++;
    }
    if (wd_card_lock()) {
        if (same_card(NULL)) (void)FN(Z5_CLOSE, Close)(fd);
        wd_card_unlock();
    }
    if (!ok) {
        atomic_store(&wd.last_err, wd_should_abort() ? WD_ERR_EJECTED : WD_ERR_STAGE_FAIL);
        return false;
    }

    if (!wd_issue_cmd(c, KSHM_CMD_STAGE_FINISH, 0, 0, 0, 0, 0, 0, 0) ||
        !wd_wait_ack(c, 10000u, true, &st) || st.state != KSHM_STATE_IDLE) {
        atomic_store(&wd.last_err, WD_ERR_STAGE_FAIL);
        return false;
    }
    char rtos_hex[65];
    kshm_sha256_final_hex(&rtos_sha, rtos_hex);
    kshm_out_t out;
    wd_read_out(c, &out);
    for (unsigned i = 0; i < 64; i++) {
        if (rtos_hex[i] != out.staged_sha256[i]) {
            atomic_store(&wd.last_err, WD_ERR_STAGE_FAIL);
            return false;
        }
    }
    c->sendd_staged = true;
    return true;
}

static bool wd_stream_file_session(WdConn *c, const char *photo_path, const char *photo_name,
                                   uint32_t mode, uint32_t mflags,
                                   const char *peer_ip, uint32_t target_port,
                                   const char *cert_sha256, const char *url_token) {
    uint64_t fsize = 0;
    int32_t fd = -1;
    if (wd_card_lock()) {
        fd = wd_open_size_locked(photo_path, &fsize);
        wd_card_unlock();
    }
    if (fd < 0 || fsize == 0) {
        atomic_store(&wd.last_err, WD_ERR_NO_PHOTO);
        return false;
    }
    atomic_store(&wd.photo_total_bytes, (uint32_t)fsize);

    kshm_meta_t *meta = (kshm_meta_t *)(c->shm + KSHM_META_OFF);
    memset(meta, 0, sizeof(*meta));
    wd_copy_str(meta->filename, sizeof meta->filename, photo_name);
    if (peer_ip && peer_ip[0]) wd_copy_str(meta->peer_ip, sizeof meta->peer_ip, peer_ip);
    if (cert_sha256 && cert_sha256[0]) wd_copy_str(meta->cert_sha256, sizeof meta->cert_sha256, cert_sha256);
    if (url_token && url_token[0]) wd_copy_str(meta->url_token, sizeof meta->url_token, url_token);
    meta->port = target_port ? target_port : KSHM_DEFAULT_PORT;
    meta->ttl = 600u;
    meta->idle = 60u;
    meta->flags = mflags;
    /* Route 1 Phase 2 (R256 + R257 L-2): populate live P2F feed counters in kshm_meta_t
     * and full 32-bit monotonic p2f_seq in ctrl.p2f_seq (zero 256/257 wrap collision!) */
    uint32_t p2f_m = atomic_load(&wd.p2f_mode);
    meta->p2f_mode = (uint8_t)(p2f_m > 255u ? 255u : p2f_m);
    meta->p2f_queued = (uint8_t)(wd_p2f.q_count > 255u ? 255u : wd_p2f.q_count);
    meta->p2f_sent = (uint8_t)(wd_p2f.sent_total > 255u ? 255u : wd_p2f.sent_total);
    if (mflags & KSHM_META_FLAG_P2F_FEED) {
        uint32_t nseq = wd_p2f_next_seq(atomic_load(&wd.p2f_seq));
        atomic_store(&wd.p2f_seq, nseq);
        c->pending_p2f_seq = nseq;
        meta->p2f_seq = (uint8_t)(((nseq - 1u) % 255u) + 1u);
    } else {
        c->pending_p2f_seq = 0u;
        meta->p2f_seq = 0u;
    }
    wd_dcache_clean(meta, sizeof(*meta));

    /* R266 [M-2]: Invalidate previous session QR snapshot & reset single auto-flip latch */
    wd_invalidate_qr_snapshot();
    c->auto_flipped_s2 = false;

    kshm_linux_stat_t st;
    kshm_out_t out;
    c->sess_id++;
    atomic_store_explicit(&wd_active_sess_id, c->sess_id, memory_order_release);
    if (!wd_issue_cmd(c, KSHM_CMD_SESS_START, c->sess_id, mode, 0, 0, fsize, 0, 0) ||
        !wd_wait_ack(c, 15000u, true, &st)) {
        if (!wd_is_terminal_shutdown() && wd_card_lock()) {
            if (same_card(NULL)) (void)FN(Z5_CLOSE, Close)(fd);
            wd_card_unlock();
        }
        atomic_store(&wd.last_err, wd_should_abort() ? WD_ERR_EJECTED : WD_ERR_SESS_START);
        return false;
    }
    wd_read_out(c, &out);
    if (st.state == KSHM_STATE_NO_WIFI) {
        if (wd_card_lock()) {
            if (same_card(NULL)) (void)FN(Z5_CLOSE, Close)(fd);
            wd_card_unlock();
        }
        atomic_store(&wd.wifi_state, KSHM_WIFI_NO_WLAN0);
        atomic_store(&wd.wlan_ip, 0);
        atomic_store(&wd.state, WD_STATE_NO_WIFI);
        wd_publish_fx11();
        return true;
    }
    if (st.state != KSHM_STATE_RUNNING) {
        if (wd_card_lock()) {
            if (same_card(NULL)) (void)FN(Z5_CLOSE, Close)(fd);
            wd_card_unlock();
        }
        atomic_store(&wd.last_err, mode == KSHM_MODE_LOCALSEND_TLS ? WD_ERR_PUSH_FAIL : WD_ERR_SESS_START);
        return false;
    }

    wd_copy_str(wd.pin_str, sizeof wd.pin_str, out.pin);
    atomic_store(&wd.pin_num, wd_parse_pin_u32(out.pin));
    atomic_store(&wd.wifi_state, out.wifi_state);
    atomic_store(&wd.wlan_ip, out.wlan_ip_be32);
    atomic_store(&wd.serve_port, out.serve_port ? out.serve_port : KSHM_DEFAULT_PORT);
    atomic_store(&wd.bytes_sent, 0);
    if (out.url_token[0]) wd_copy_str(wd.url_token, sizeof wd.url_token, out.url_token);
    wd_publish_qr_snapshot(c->sess_id, wd.ap_ssid, wd.ap_psk,
                           atomic_load(&wd.wlan_ip), atomic_load(&wd.serve_port), wd.url_token);
    if (atomic_load(&wd.qr_stage) == 0u) {
        atomic_store(&wd.qr_stage, atomic_load(&wd_qr_s1_ready) ? 1u : (atomic_load(&wd_qr_s2_ready) ? 2u : 0u));
    }
    atomic_store(&wd.state, WD_STATE_SERVING);
    wd_publish_fx11();

    /* R246 M-1: Loop supports up to 3 stream rewinds within the same Safari session
     * (e.g., GET /photo/full inline <img> followed by GET /photo/download button!). */
    atomic_store(&wd.downloads_ok, 0u);
    unsigned rewinds = 0u;
    for (;;) {
        uint64_t sent = 0;
        unsigned slot_idx = 0;
        uint32_t stream_err = WD_ERR_NONE;
        uint32_t stream_detail = 0;
        while (sent < fsize) {
            if (wd_should_abort()) { stream_err = WD_ERR_EJECTED; break; }
            uint32_t want = (fsize - sent > KSHM_MAX_CHUNK) ? KSHM_MAX_CHUNK : (uint32_t)(fsize - sent);
            uint32_t off = (slot_idx % 3u) * KSHM_MAX_CHUNK;
            uint8_t *dst = c->shm + KSHM_RING_OFF + off;
            uint32_t got = 0;
            if (!wd_card_lock()) { stream_err = WD_ERR_DMA_LOCK; break; }
            bool card_ready = wd_card_ok();
            uint32_t rrc = card_ready ? z5_dma_read(fd, dst, want, &got) : 0u;
            wd_card_unlock();
            if (!card_ready) { stream_err = WD_ERR_DMA_CARD; break; }
            if (rrc) {
                stream_err = WD_ERR_DMA_READ;
                stream_detail = WD_FX11_ERR_DETAIL_FLAG | (rrc & 0xFFFFu) | ((rrc >> 31) << 16);
                break;
            }
            if (got != want) {
                stream_err = WD_ERR_DMA_SHORT;
                stream_detail = WD_FX11_ERR_DETAIL_FLAG | (got & 0xFFFFFFu);
                break;
            }
            uint32_t crc = kshm_crc32(dst, got);
            wd_dcache_clean(dst, got);
            if (!wd_issue_cmd(c, KSHM_CMD_DATA_CHUNK, c->sess_id, mode, off, got, fsize, crc, 0)) {
                stream_err = WD_ERR_EJECTED;
                break;
            }

            /* Wait for chunk ACK while checking shutdown/preempt (<5ms!) & single DHCP auto-flip! */
            volatile kshm_linux_stat_t *stat_shm = (volatile kshm_linux_stat_t *)(c->shm + KSHM_STAT_OFF);
            uint64_t t0 = now_ms(), last_hb = t0, last_poll = t0;
            bool acked = false;
            while (now_ms() - t0 < 600000u) {
                if (wd_is_terminal_shutdown()) {
                    atomic_store(&wd.stop_req, 1u);
                    break;
                }
                if (wd_should_abort()) break;
                wd_dcache_inval((const void *)stat_shm, sizeof(*stat_shm));
                uint32_t aseq = stat_shm->ack_seq;
                __asm__ volatile("dmb sy" ::: "memory");
                if (stat_shm->magic == KSHM_STAT_MAGIC &&
                    (aseq == c->seq || stat_shm->state == KSHM_STATE_EXITED)) {
                    wd_dcache_inval((const void *)stat_shm, sizeof(*stat_shm));
                    __asm__ volatile("dmb sy" ::: "memory");
                    memcpy(&st, (const void *)stat_shm, sizeof(st));
                    acked = true;
                    break;
                }
                uint64_t now = now_ms();
                if (now - last_hb >= 200u) {
                    if (wd_check_external_preempt(c)) break;
                    wd_bump_hb(c);
                    last_hb = now;
                }
                if (now - last_poll >= 250u) {
                    last_poll = now;
                    if (!c->auto_flipped_s2 && atomic_load(&wd.qr_stage) == 1u) {
                        wd_read_out(c, &out);
                        if (out.ap_client_count > 0u) {
                            atomic_store(&wd.ap_client_count, out.ap_client_count);
                            wd_copy_str(wd.ap_client_ip, sizeof wd.ap_client_ip, out.ap_client_ip);
                            wd_update_qr_snapshot_client(c->sess_id, wd.ap_client_ip);
                            if (wd_should_auto_flip_s2(&c->auto_flipped_s2, atomic_load(&wd.qr_stage),
                                                       out.ap_client_count,
                                                       atomic_load(&wd_qr_s2_ready) != 0u)) {
                                atomic_store(&wd.qr_stage, 2u); /* AUTO-FLIP Stage-1 -> Stage-2 ONCE! */
                                atomic_store(&wd.qr_repaint_req, 2u);
                                if (atomic_load(&wd.qr_overlay_on)) wd_post_gui_repaint();
                            }
                        }
                    }
                    /* Route 1 Phase 2: 4 Hz non-blocking P2F poller while waiting/streaming! */
                    if (atomic_load(&wd.p2f_mode) != WD_P2F_OFF) {
                        wd_p2f_poll_once(c->allow_lo);
                    }
                }
                if (fx_port_task_delay_ticks(2) != FX_OK) break;
            }
            if (!acked) {
                stream_err = wd_should_abort() ? WD_ERR_EJECTED : WD_ERR_ACK_TMO;
                stream_detail = WD_FX11_ERR_DETAIL_FLAG | (slot_idx & 0xFFFFFFu);
                break;
            }
            if (st.state != KSHM_STATE_RUNNING) {
                wd_read_out(c, &out);
                uint32_t kerr = (uint32_t)((st.err_code < 0 ? -st.err_code : st.err_code) & 0xFF);
                stream_detail = WD_FX11_ERR_DETAIL_FLAG |
                                (kerr << 16) |
                                ((out.last_pipe_errno & 0xFFu) << 8) |
                                (out.last_sendd_status & 0xFFu);
                if (st.state == KSHM_STATE_EXITED || st.err_code == KSHM_ERR_WATCHDOG)
                    stream_err = WD_ERR_KBOOT_WD;
                else if (st.err_code == KSHM_ERR_BAD_CRC)
                    stream_err = WD_ERR_KBOOT_CRC;
                else if (st.err_code == KSHM_ERR_IO)
                    stream_err = WD_ERR_KBOOT_IO;
                else
                    stream_err = WD_ERR_KBOOT_STATE;
                break;
            }
            sent += got;
            atomic_store(&wd.bytes_sent, (uint32_t)sent);
            if ((slot_idx & 15u) == 15u) wd_publish_fx11();
            slot_idx++;
        }
        if (stream_err != WD_ERR_NONE) {
            if (!wd_is_terminal_shutdown() && wd_card_lock()) {
                if (same_card(NULL)) (void)FN(Z5_CLOSE, Close)(fd);
                wd_card_unlock();
            }
            atomic_store(&wd.last_detail, stream_detail);
            atomic_store(&wd.last_err, wd_should_abort() ? WD_ERR_EJECTED : stream_err);
            return false;
        }

        bool eof_acked = false;
        if (wd_issue_cmd(c, KSHM_CMD_DATA_EOF, c->sess_id, mode, 0, 0, fsize, 0, 0)) {
            volatile kshm_linux_stat_t *stat_shm = (volatile kshm_linux_stat_t *)(c->shm + KSHM_STAT_OFF);
            uint64_t t0 = now_ms(), last_hb = t0, last_p2f = t0;
            while (now_ms() - t0 < 600000u) {
                if (wd_is_terminal_shutdown()) {
                    atomic_store(&wd.stop_req, 1u);
                    break;
                }
                if (wd_should_abort()) break;
                wd_dcache_inval((const void *)stat_shm, sizeof(*stat_shm));
                uint32_t aseq = stat_shm->ack_seq;
                __asm__ volatile("dmb sy" ::: "memory");
                if (stat_shm->magic == KSHM_STAT_MAGIC &&
                    (aseq == c->seq || stat_shm->state == KSHM_STATE_EXITED)) {
                    wd_dcache_inval((const void *)stat_shm, sizeof(*stat_shm));
                    __asm__ volatile("dmb sy" ::: "memory");
                    memcpy(&st, (const void *)stat_shm, sizeof(st));
                    eof_acked = true;
                    break;
                }
                uint64_t now = now_ms();
                if (now - last_hb >= 200u) {
                    if (wd_check_external_preempt(c)) break;
                    wd_bump_hb(c);
                    last_hb = now;
                }
                uint32_t cadence = wd_p2f_has_pending_debounce(&wd_p2f) ? WD_P2F_SETTLE_MS : WD_P2F_POLL_MS;
                if (now - last_p2f >= cadence && atomic_load(&wd.p2f_mode) != WD_P2F_OFF) {
                    last_p2f = now;
                    wd_p2f_poll_once(c->allow_lo);
                }
                if (fx_port_task_delay_ticks(2) != FX_OK) break;
            }
        }
        if (eof_acked && st.state == KSHM_STATE_REWIND && rewinds < 3u) {
            rewinds++;
            wd_read_out(c, &out);
            atomic_store(&wd.downloads_ok, out.downloads_ok);
            bool seek_ok = false;
            if (!wd_is_terminal_shutdown() && wd_card_lock()) {
                if (wd_card_ok()) {
                    M3Media card = m3_media();
                    uint64_t pos0 = 1u;
                    seek_ok = (!private_seek(&card, fd, 0, FX_SEEK_SET, &pos0) && pos0 == 0u);
                }
                wd_card_unlock();
            }
            if (!seek_ok) {
                if (!wd_is_terminal_shutdown() && wd_card_lock()) {
                    if (same_card(NULL)) (void)FN(Z5_CLOSE, Close)(fd);
                    wd_card_unlock();
                }
                atomic_store(&wd.last_err, wd_should_abort() ? WD_ERR_EJECTED : WD_ERR_STREAM_IO);
                return false;
            }
            continue;
        }
        if (!wd_is_terminal_shutdown() && wd_card_lock()) {
            if (same_card(NULL)) (void)FN(Z5_CLOSE, Close)(fd);
            wd_card_unlock();
        }
        if (!eof_acked || st.state != KSHM_STATE_IDLE) {
            if (!eof_acked) {
                atomic_store(&wd.last_detail, WD_FX11_ERR_DETAIL_FLAG | 0x00FF0000u);
            } else {
                wd_read_out(c, &out);
                uint32_t kerr = (uint32_t)((st.err_code < 0 ? -st.err_code : st.err_code) & 0xFF);
                atomic_store(&wd.last_detail, WD_FX11_ERR_DETAIL_FLAG |
                                              (kerr << 16) |
                                              ((out.last_pipe_errno & 0xFFu) << 8) |
                                              (out.last_sendd_status & 0xFFu));
            }
            atomic_store(&wd.last_err, wd_should_abort() ? WD_ERR_EJECTED : WD_ERR_EOF_FAIL);
            return false;
        }
        wd_read_out(c, &out);
        atomic_store(&wd.downloads_ok, out.downloads_ok ? out.downloads_ok : 1u);
        break;
    }
    atomic_store(&wd.sessions_ok, atomic_load(&wd.sessions_ok) + 1u);
    atomic_store(&wd.state, WD_STATE_DONE);
    atomic_store(&wd.last_err, WD_ERR_NONE);
    atomic_store(&wd.last_detail, 0);
    wd_publish_fx11();
    return true;
}

static bool wd_run_smart_session_for(WdConn *c, const char *override_path,
                                     const char *override_name, uint32_t override_src,
                                     uint32_t override_key, bool is_p2f) {
    bool allow_lo = false;
#ifdef Z5_WD_QEMU_LOOPBACK
    if (wd_card_lock()) {
        char lpath[] = "A:\\FENESTRA\\WDLOOP.FLG";
        lpath[0] = z5_drive;
        allow_lo = wd_file_exists_locked(lpath);
        wd_card_unlock();
    }
#endif
    c->allow_lo = allow_lo;

    WdWifiCfg cfg;
    wd_load_wifi_cfg(&cfg);

    /* 1. Resolve target photo (P2F queued item OR Priority 0: +0U Playback -> DCIM -> SENDTEST) */
    char photo_path[96], photo_name[64];
    uint32_t photo_src = WD_SRC_NONE;
    if (override_path && override_path[0] && override_name && override_name[0]) {
        wd_copy_str(photo_path, sizeof(photo_path), override_path);
        wd_copy_str(photo_name, sizeof(photo_name), override_name);
        photo_src = override_src ? override_src : WD_SRC_PLAYBACK;
        atomic_store(&wd.pb_key_used, override_key);
    } else if (!wd_select_photo(photo_path, photo_name, &photo_src)) {
        atomic_store(&wd.last_err, WD_ERR_NO_PHOTO);
        return false;
    }
    wd_copy_str(wd.photo_name, sizeof wd.photo_name, photo_name);
    atomic_store(&wd.photo_src, photo_src);

    uint32_t p2f_flag = (is_p2f || atomic_load(&wd.p2f_mode) != WD_P2F_OFF) ? KSHM_META_FLAG_P2F_FEED : 0u;

    /* 2. R267 [C-1/C-2/H-2]: 100% read-only passive BORROW check (preserve existing QEMU owner if any) */
    if (c->radio_owner != WD_RADIO_OWNER_ON) {
#ifdef Z5_V060
        /* A previous daemon may still be leaving. Each attempt takes a
         * new passive snapshot. Never resurrect an earlier IP or owner. */
        bool ready=wd_ctrlwm_check_borrow(c,allow_lo);
        for (unsigned retry=0;retry<3 && !ready;retry++) {
            if (wd_should_abort() || fx_port_task_delay_ticks(50)!=FX_OK) return false;
            ready=wd_ctrlwm_check_borrow(c,allow_lo);
        }
        if (!ready) {
#else
        if (!wd_ctrlwm_check_borrow(c, allow_lo)) {
#endif
            atomic_store(&wd.state, WD_STATE_NO_WIFI);
            wd_publish_fx11();
            return true;
        }
    }

    kshm_linux_stat_t st;
    kshm_out_t out;

    /* 3. Query wlan0 (Real-HW: STRICTLY BORROW_ONLY; never calls STA_JOIN/AP_START/NET_DOWN!) */
    uint32_t q_flags = (c->radio_owner == WD_RADIO_BORROW && !allow_lo) ? KSHM_META_FLAG_BORROW_ONLY : 0u;
#ifdef Z5_V060
    for (unsigned attempt=0;;attempt++) {
#endif
    if (!wd_issue_cmd(c, KSHM_CMD_WIFI_QUERY, 0, 0, 0, 0, 0, 0, q_flags) ||
        !wd_wait_ack(c, 5000u, true, &st)) {
        atomic_store(&wd.last_err, wd_should_abort() ? WD_ERR_EJECTED : WD_ERR_SESS_START);
        return false;
    }
    wd_read_out(c, &out);
#ifdef Z5_V060
    if (!q_flags || attempt==2 || st.ack_seq!=c->seq ||
        wd_borrow_query_usable(c->seq,st.ack_seq,out.wifi_state,out.wlan_ip_be32)) break;
    if (wd_should_abort() || fx_port_task_delay_ticks(100)!=FX_OK ||
        !wd_ctrlwm_check_borrow(c,false)) break;
    }
#endif
    atomic_store(&wd.wifi_state, out.wifi_state);
    atomic_store(&wd.wlan_ip, out.wlan_ip_be32);

#ifndef Z5_WD_QEMU_LOOPBACK
    /* REAL-HW PRODUCTION PATH: Passive BORROW-ONLY!
     * Serve ONLY if WIFI_QUERY confirmed matching ack_seq + KSHM_WIFI_UP + non-zero non-loopback IP;
     * otherwise immediately return WD_STATE_NO_WIFI without EVER touching wlan0 or ctrlWM! */
    if (c->radio_owner != WD_RADIO_BORROW ||
        !wd_borrow_query_usable(c->seq, st.ack_seq, out.wifi_state, out.wlan_ip_be32)) {
        atomic_store(&wd.wifi_state, KSHM_WIFI_NO_WLAN0);
        atomic_store(&wd.wlan_ip, 0u);
        atomic_store(&wd.state, WD_STATE_NO_WIFI);
        wd_publish_fx11();
        return true;
    }
#ifdef Z5_V060
    /* Only explicit WIFI.CFG credentials for the currently reported ESSID
     * can enable the optional first QR. No secrets cross the Linux mailbox. */
    out.ap_ssid[sizeof out.ap_ssid-1]=0;
    wd_copy_str(wd.ap_ssid,sizeof wd.ap_ssid,out.ap_ssid);
    memset(wd.ap_psk,0,sizeof wd.ap_psk);
    for (unsigned i=0;wd.ap_ssid[0] && i<cfg.net_count && i<KSHM_MAX_STA_NETS;i++) {
        unsigned j=0;
        while (j<sizeof wd.ap_ssid && wd.ap_ssid[j] && wd.ap_ssid[j]==cfg.nets[i].ssid[j]) j++;
        if (j<sizeof wd.ap_ssid && !wd.ap_ssid[j] && !cfg.nets[i].ssid[j]) {
            wd_copy_str(wd.ap_psk,sizeof wd.ap_psk,cfg.nets[i].psk);
            break;
        }
    }
#endif
    atomic_store(&wd.net_mode, KSHM_NET_BORROW);
    c->transport_ready = true;
    c->active_sess_mode = KSHM_MODE_WEBDROP;
    c->active_sess_flags = p2f_flag | KSHM_META_FLAG_BORROW_ONLY;
    c->locked_peer_ip[0] = '\0';
    c->locked_peer_port = KSHM_DEFAULT_PORT;
    return wd_stream_file_session(c, photo_path, photo_name, KSHM_MODE_WEBDROP,
                                  p2f_flag | KSHM_META_FLAG_BORROW_ONLY,
                                  NULL, KSHM_DEFAULT_PORT, NULL, NULL);
#else
    /* QEMU-ONLY TEST BUILD (P_D6280B_QEMU.BIN): exercises BORROW + Mode A STA + Mode B AP + Portal */
    if (c->radio_owner == WD_RADIO_BORROW && !allow_lo) {
        if (!wd_borrow_query_usable(c->seq, st.ack_seq, out.wifi_state, out.wlan_ip_be32)) {
            atomic_store(&wd.wifi_state, KSHM_WIFI_NO_WLAN0);
            atomic_store(&wd.wlan_ip, 0u);
            atomic_store(&wd.state, WD_STATE_NO_WIFI);
            wd_publish_fx11();
            return true;
        }
        atomic_store(&wd.net_mode, KSHM_NET_BORROW);
        c->transport_ready = true;
        c->active_sess_mode = KSHM_MODE_WEBDROP;
        c->active_sess_flags = p2f_flag | KSHM_META_FLAG_BORROW_ONLY;
        c->locked_peer_ip[0] = '\0';
        c->locked_peer_port = KSHM_DEFAULT_PORT;
        return wd_stream_file_session(c, photo_path, photo_name, KSHM_MODE_WEBDROP,
                                      p2f_flag | KSHM_META_FLAG_BORROW_ONLY,
                                      NULL, KSHM_DEFAULT_PORT, NULL, NULL);
    }
    if (c->radio_owner == WD_RADIO_BORROW && allow_lo &&
        wd_borrow_query_usable(c->seq, st.ack_seq, out.wifi_state, out.wlan_ip_be32)) {
        atomic_store(&wd.net_mode, KSHM_NET_BORROW);
        c->transport_ready = true;
        c->active_sess_mode = KSHM_MODE_WEBDROP;
        c->active_sess_flags = p2f_flag | KSHM_META_FLAG_BORROW_ONLY;
        c->locked_peer_ip[0] = '\0';
        c->locked_peer_port = KSHM_DEFAULT_PORT;
        return wd_stream_file_session(c, photo_path, photo_name, KSHM_MODE_WEBDROP,
                                      p2f_flag | KSHM_META_FLAG_BORROW_ONLY,
                                      NULL, KSHM_DEFAULT_PORT, NULL, NULL);
    }

    if (c->radio_owner == WD_RADIO_NONE && allow_lo &&
        cfg.net_count == 0u && cfg.mode == WD_CFG_AUTO) {
        atomic_store(&wd.net_mode, KSHM_NET_BORROW);
        c->transport_ready = true;
        c->active_sess_mode = KSHM_MODE_WEBDROP;
        c->active_sess_flags = KSHM_META_FLAG_ALLOW_LOOPBACK | p2f_flag;
        c->locked_peer_ip[0] = '\0';
        c->locked_peer_port = KSHM_DEFAULT_PORT;
        return wd_stream_file_session(c, photo_path, photo_name, KSHM_MODE_WEBDROP,
                                      KSHM_META_FLAG_ALLOW_LOOPBACK | p2f_flag,
                                      NULL, KSHM_DEFAULT_PORT, NULL, NULL);
    }

    /* 4. Mode A: Known-SSID Auto-STA + LocalSend v2 Discovery */
    bool sta_joined = false;
    if ((cfg.mode == WD_CFG_AUTO || cfg.mode == WD_CFG_STA) && cfg.net_count > 0u) {
        if (wd_should_abort() || wd_check_external_preempt(c)) {
            atomic_store(&wd.last_err, WD_ERR_EJECTED);
            return false;
        }
        atomic_store(&wd.state, WD_STATE_STA_JOIN);
        wd_publish_fx11();

        kshm_meta_t *meta = (kshm_meta_t *)(c->shm + KSHM_META_OFF);
        memset(meta, 0, sizeof(*meta));
        meta->sta_net_count = cfg.net_count;
        meta->sta_timeout_ms = cfg.sta_timeout_ms;
        for (uint8_t i = 0; i < cfg.net_count && i < KSHM_MAX_STA_NETS; i++) {
            wd_copy_str(meta->sta_nets[i].ssid, sizeof(meta->sta_nets[i].ssid), cfg.nets[i].ssid);
            wd_copy_str(meta->sta_nets[i].psk, sizeof(meta->sta_nets[i].psk), cfg.nets[i].psk);
            meta->sta_nets[i].priority = cfg.nets[i].priority;
        }
        wd_dcache_clean(meta, sizeof(*meta));

        if (wd_issue_cmd(c, KSHM_CMD_WIFI_STA_JOIN, 0, 0, 0, 0, 0, 0, 0) &&
            wd_wait_ack(c, cfg.sta_timeout_ms + 8000u, true, &st) &&
            st.ack_seq == c->seq &&
            st.state == KSHM_STATE_STA_JOINED) {
            c->net_started = true;
            sta_joined = true;
            wd_read_out(c, &out);
            atomic_store(&wd.wifi_state, out.wifi_state);
            atomic_store(&wd.wlan_ip, out.wlan_ip_be32);
            atomic_store(&wd.net_mode, KSHM_NET_STA);
            wd_copy_str(wd.gw_ip, sizeof(wd.gw_ip), out.gw_ip_str);
        }
        /* R267 [C-3]: If STA was stopped/aborted/preempted, NEVER fall through to AP! */
        if (wd_should_abort() || wd_check_external_preempt(c)) {
            atomic_store(&wd.last_err, WD_ERR_EJECTED);
            return false;
        }
    }

    if (sta_joined) {
        if (wd_should_abort() || wd_check_external_preempt(c)) {
            atomic_store(&wd.last_err, WD_ERR_EJECTED);
            return false;
        }
        atomic_store(&wd.state, WD_STATE_DISCOVER);
        atomic_store(&wd.peer_count, 0);
        atomic_store(&wd.push_peer_req, 0);
        atomic_store(&wd.switch_ap_req, 0);
        wd_publish_fx11();

        kshm_meta_t *meta = (kshm_meta_t *)(c->shm + KSHM_META_OFF);
        memset(meta, 0, sizeof(*meta));
        wd_copy_str(meta->gw_ip, sizeof(meta->gw_ip), wd.gw_ip);
        meta->port = KSHM_DEFAULT_PORT;
        meta->ttl = 2u;
        wd_dcache_clean(meta, sizeof(*meta));

        if (wd_issue_cmd(c, KSHM_CMD_DISCOVER, 0, 0, 0, KSHM_DEFAULT_PORT, 0, 0, 0) &&
            wd_wait_ack(c, 8000u, true, &st) && st.ack_seq == c->seq) {
            wd_read_out(c, &out);
            uint32_t pc = out.peer_count > KSHM_MAX_PEERS ? KSHM_MAX_PEERS : out.peer_count;
            memcpy(wd.peers, out.peers, pc * sizeof(kshm_peer_t));
            atomic_store(&wd.peer_count, pc);
            wd_publish_fx11();
        }
        if (wd_should_abort() || wd_check_external_preempt(c)) {
            atomic_store(&wd.last_err, WD_ERR_EJECTED);
            return false;
        }

        if (is_p2f && atomic_load(&wd.peer_count) == 1u) {
            atomic_store(&wd.push_peer_req, 1u);
        }

        uint64_t t0 = now_ms();
        while (now_ms() - t0 < 60000u && !wd_should_abort()) {
            if (wd_check_external_preempt(c)) break;
            uint32_t pick = atomic_load(&wd.push_peer_req);
            if (pick >= 1u && pick <= atomic_load(&wd.peer_count)) {
                atomic_store(&wd.push_peer_req, 0);
                kshm_peer_t pr = wd.peers[pick - 1u];
                char pip[24];
                unsigned pos = 0;
                for (unsigned i = 0; i < 4; i++) {
                    if (i) pip[pos++] = '.';
                    pos = wd_fmt_u32(pip, pos, sizeof(pip), (pr.ip_be32 >> (24u - 8u * i)) & 0xFFu);
                }
                pip[pos] = '\0';
                uint32_t pflags = (allow_lo ? KSHM_META_FLAG_ALLOW_LOOPBACK : 0u) |
                                  (pr.is_https ? KSHM_META_FLAG_HTTPS_PEER : 0u) | p2f_flag;
                c->transport_ready = true;
                c->active_sess_mode = KSHM_MODE_LOCALSEND_TLS;
                c->active_sess_flags = pflags;
                wd_copy_str(c->locked_peer_ip, sizeof(c->locked_peer_ip), pip);
                c->locked_peer_port = pr.port;
                c->locked_peer_https = (pr.is_https != 0u);
                return wd_stream_file_session(c, photo_path, photo_name, KSHM_MODE_LOCALSEND_TLS,
                                              pflags, pip, pr.port, NULL, NULL);
            }
            if (atomic_load(&wd.switch_ap_req)) {
                atomic_store(&wd.switch_ap_req, 0);
                break;
            }
            wd_bump_hb(c);
            if (fx_port_task_delay_ticks(10) != FX_OK) return false;
        }
        if (wd_should_abort() || wd_check_external_preempt(c)) {
            atomic_store(&wd.last_err, WD_ERR_EJECTED);
            return false;
        }
        if (cfg.mode == WD_CFG_STA) {
            c->transport_ready = true;
            c->active_sess_mode = KSHM_MODE_WEBDROP;
            c->active_sess_flags = p2f_flag;
            c->locked_peer_ip[0] = '\0';
            c->locked_peer_port = KSHM_DEFAULT_PORT;
            return wd_stream_file_session(c, photo_path, photo_name, KSHM_MODE_WEBDROP,
                                          p2f_flag, NULL, KSHM_DEFAULT_PORT, NULL, NULL);
        }
    }

    /* 5. Mode B: Auto-5GHz SoftAP (QEMU-only mock harness) */
    if (wd_should_abort() || wd_check_external_preempt(c)) {
        atomic_store(&wd.last_err, WD_ERR_EJECTED);
        return false;
    }
    atomic_store(&wd.state, WD_STATE_AP_WAIT);
    wd_publish_fx11();

    bool want_portal = (cfg.mode == WD_CFG_PORTAL);
    uint32_t ap_flags = (want_portal ? KSHM_META_FLAG_AP_PORTAL : 0u) |
                        (cfg.ap_band == 2u ? KSHM_META_FLAG_AP_FORCE_2G : 0u) |
                        (allow_lo ? KSHM_META_FLAG_ALLOW_LOOPBACK : 0u);

    kshm_meta_t *meta = (kshm_meta_t *)(c->shm + KSHM_META_OFF);
    memset(meta, 0, sizeof(*meta));
    meta->flags = ap_flags;
    meta->net_flags = ap_flags;
    meta->ap_band_pref = cfg.ap_band;
    wd_copy_str(meta->ap_prefix, sizeof(meta->ap_prefix), cfg.ap_prefix);
    wd_dcache_clean(meta, sizeof(*meta));

    if (!wd_issue_cmd(c, KSHM_CMD_WIFI_AP_START, 0, 0, 0, 0, 0, 0, 0) ||
        !wd_wait_ack(c, 10000u, true, &st) || st.ack_seq != c->seq || st.state != KSHM_STATE_AP_READY) {
        atomic_store(&wd.last_err, wd_should_abort() ? WD_ERR_EJECTED : WD_ERR_AP_START_FAIL);
        return false;
    }
    c->net_started = true;
    wd_read_out(c, &out);
    wd_copy_str(wd.ap_ssid, sizeof(wd.ap_ssid), out.ap_ssid);
    wd_copy_str(wd.ap_psk, sizeof(wd.ap_psk), out.ap_psk);
    wd_copy_str(wd.url_token, sizeof(wd.url_token), out.url_token);
    atomic_store(&wd.ap_band, out.ap_band_actual);
    atomic_store(&wd.ap_channel, out.ap_channel);
    atomic_store(&wd.wifi_state, out.wifi_state);
    atomic_store(&wd.wlan_ip, out.wlan_ip_be32);
    atomic_store(&wd.net_mode, want_portal ? KSHM_NET_AP_PORTAL : KSHM_NET_AP);
    atomic_store(&wd.ap_client_count, 0);
    atomic_store(&wd.qr_stage, 1u);

    uint32_t sess_mode = want_portal ? KSHM_MODE_WEBDROP_PORTAL : KSHM_MODE_WEBDROP;
    uint32_t sess_flags = KSHM_META_FLAG_TOKEN_AUTH |
                          (want_portal ? KSHM_META_FLAG_AP_PORTAL : 0u) |
                          (allow_lo ? KSHM_META_FLAG_ALLOW_LOOPBACK : 0u) | p2f_flag;
    c->transport_ready = true;
    c->active_sess_mode = sess_mode;
    c->active_sess_flags = sess_flags;
    c->locked_peer_ip[0] = '\0';
    c->locked_peer_port = KSHM_DEFAULT_PORT;
    return wd_stream_file_session(c, photo_path, photo_name, sess_mode, sess_flags,
                                  NULL, KSHM_DEFAULT_PORT, NULL, wd.url_token);
#endif
}

static bool wd_run_smart_session(WdConn *c) {
    return wd_run_smart_session_for(c, NULL, NULL, WD_SRC_NONE, 0u, false);
}

static void wd_worker_task(void *unused) {
    (void)unused;
    WdConn conn;
    memset(&conn, 0, sizeof conn);
    uint64_t last_p2f_ms = 0u;
    uint64_t p2f_backoff_until_ms = 0u;
    bool lo_checked = false;

    while (wd_runtime_alive()) {
        /* R257 M-3: Gate worker strictly on W(0x6a8) == 0 so standby / Network Menu
         * NEVER races wd_boot_kboot() before flush_task's wd_pause_standby() fires! */
        uint32_t standby_w6a8 = atomic_load(W(0x6a8));
        if (!wd_card_ok() || atomic_load(&wd.stop_req) || standby_w6a8 != 0u) {
            bool transient = wd_runtime_alive() && (!wd_card_ok() || standby_w6a8 != 0u);
            if (conn.shm_raw) wd_teardown(&conn, wd_is_terminal_shutdown());
            else {
                wd_p2f_clear_queue(&wd_p2f);
                wd_p2f_sync_telemetry();
            }
            atomic_store(&wd.stop_req, 0);
            atomic_store(&wd.start_req, 0);
            atomic_store(&wd.active, 0);
            if (atomic_load(&wd.state) != WD_STATE_OFF) {
                atomic_store(&wd.state, WD_STATE_OFF);
                wd_publish_fx11();
            }
            if (transient) z5_add(&wd.transient_pauses, 1);
            if (wd_should_exit_worker(wd_runtime_alive(), wd_card_ok())) break;
            if (fx_port_task_delay_ticks(10) != FX_OK) break;
            continue;
        }

#ifdef Z5_WD_QEMU_LOOPBACK
        if (!lo_checked && wd_card_lock()) {
            char lpath[] = "A:\\FENESTRA\\WDLOOP.FLG";
            lpath[0] = z5_drive;
            conn.allow_lo = wd_file_exists_locked(lpath);
            lo_checked = true;
            wd_card_unlock();
        }
#else
        (void)lo_checked;
        conn.allow_lo = false;
#endif
        wd_try_reclaim_pinned_shm();

        /* Route 1 Phase 2: 4 Hz (250 ms) non-blocking read-only P2F poller when enabled */
        uint32_t cur_p2f_mode = atomic_load(&wd.p2f_mode);
        if (wd_p2f_can_dispatch(wd_runtime_alive(), wd_card_ok(),
                                atomic_load(&wd.stop_req), atomic_load(W(0x6a8)), cur_p2f_mode)) {
            uint64_t now = now_ms();
            uint32_t cadence = wd_p2f_has_pending_debounce(&wd_p2f) ? WD_P2F_SETTLE_MS : WD_P2F_POLL_MS;
            if (now >= p2f_backoff_until_ms && now - last_p2f_ms >= cadence) {
                last_p2f_ms = now;
                wd_p2f_poll_once(conn.allow_lo);
            }
        } else if (cur_p2f_mode == WD_P2F_OFF) {
            /* R257 M-1 + R266 H-1: Toggling P2F to OFF clears stale queue & debounce AND
             * tears down any resident kboot/OWNER connection left idle in DONE! */
            bool changed = wd_p2f_handle_mode_off(&wd_p2f);
            if (wd_should_teardown_p2f_off(cur_p2f_mode, conn.kboot_up || conn.shm_raw != NULL,
                                           atomic_load(&wd.state), atomic_load(&wd.start_req))) {
                wd_teardown(&conn, wd_is_terminal_shutdown());
                atomic_store(&wd.active, 0);
                atomic_store(&wd.state, WD_STATE_OFF);
                changed = true;
            }
            if (changed) {
                wd_p2f_sync_telemetry();
                wd_publish_fx11();
            }
        }

        /* R266 [H-1]: Single-writer state owner with strict stop-priority! */
        if (atomic_load(&wd.stop_req) == 0u && atomic_load(&wd.start_req) && atomic_load(W(0x6a8)) == 0u) {
            atomic_store(&wd.start_req, 0);
            wd_invalidate_qr_snapshot();
            wd_clear_session_telemetry(false);
            atomic_store(&wd.active, 1);
            atomic_store(&wd.last_err, WD_ERR_NONE);
            atomic_store(&wd.last_detail, 0);
            atomic_store(&wd.state, WD_STATE_BOOTING);
            wd_publish_fx11();
            conn.transport_ready = false;
            bool ok = true;
            if (!conn.kboot_up) ok = wd_boot_kboot(&conn);
            if (ok && !conn.coh_ok) ok = wd_run_coherence_gate(&conn);
            if (ok && !conn.sendd_staged) ok = wd_stage_sendd(&conn);
            if (ok) ok = wd_run_smart_session(&conn);
            uint32_t post_st = atomic_load(&wd.state);
            uint32_t keep_bytes = (ok && post_st == WD_STATE_DONE) ? atomic_load(&wd.bytes_sent) : 0u;
            /* R265 [P0-2] Defect 1 fix: Single-shot session (P2F OFF) MUST tear down kboot &
             * release 256 KiB share_mem immediately on DONE / NO_WIFI / ERROR (never linger!).
             * P2F continuous mode only keeps transport alive on DONE; NO_WIFI/ERROR always tears down.
             */
            bool keep_p2f_transport = (ok && post_st == WD_STATE_DONE &&
                                       atomic_load(&wd.p2f_mode) != WD_P2F_OFF &&
                                       !wd_should_abort());
            if (!keep_p2f_transport) {
                uint32_t err = atomic_load(&wd.last_err);
                wd_teardown(&conn, wd_is_terminal_shutdown());
                atomic_store(&wd.active, 0);
                if (!ok) {
                    if (atomic_load(&wd.stop_req) || err == WD_ERR_EJECTED) {
                        atomic_store(&wd.stop_req, 0);
                        atomic_store(&wd.state, WD_STATE_OFF);
                    } else {
                        atomic_store(&wd.state, WD_STATE_ERROR);
                    }
                } else {
                    atomic_store(&wd.state, post_st);
                    if (post_st == WD_STATE_DONE) {
                        atomic_store(&wd.bytes_sent, keep_bytes);
                    }
                }
                wd_publish_fx11();
            }
        } else if (wd_p2f_can_dispatch(wd_runtime_alive(), wd_card_ok(),
                                       atomic_load(&wd.stop_req), atomic_load(W(0x6a8)),
                                       atomic_load(&wd.p2f_mode)) &&
                   wd_p2f.q_count > 0u) {
            /* Drain 16-entry P2F FIFO sequentially across continuous session! */
            WdP2fItem item;
            if (wd_p2f_pop(&wd_p2f, &item)) {
                wd_p2f_sync_telemetry();
                atomic_store(&wd.ever_started, 1);
                atomic_store(&wd.active, 1);
                atomic_store(&wd.last_err, WD_ERR_NONE);
                atomic_store(&wd.last_detail, 0);
                bool ok = true;
                if (!conn.kboot_up) ok = wd_boot_kboot(&conn);
                if (ok && !conn.coh_ok) ok = wd_run_coherence_gate(&conn);
                if (ok && !conn.sendd_staged) ok = wd_stage_sendd(&conn);
                if (ok) {
                    if (conn.transport_ready) {
                        wd_copy_str(wd.photo_name, sizeof(wd.photo_name), item.name);
                        atomic_store(&wd.photo_src, WD_SRC_PLAYBACK);
                        atomic_store(&wd.pb_key_used, item.resolved_key);
                        ok = wd_stream_file_session(
                            &conn, item.path, item.name,
                            conn.active_sess_mode,
                            conn.active_sess_flags | KSHM_META_FLAG_P2F_FEED,
                            conn.locked_peer_ip[0] ? conn.locked_peer_ip : NULL,
                            conn.locked_peer_port ? conn.locked_peer_port : KSHM_DEFAULT_PORT,
                            NULL,
                            wd.url_token[0] ? wd.url_token : NULL);
                    } else {
                        ok = wd_run_smart_session_for(&conn, item.path, item.name,
                                                      WD_SRC_PLAYBACK, item.resolved_key, true);
                    }
                }
                /* R257 M-2: Commit to volatile dedup ring & increment sent_total ONLY when
                 * transfer genuinely reached WD_STATE_DONE (NEVER on WD_STATE_NO_WIFI or error)! */
                uint32_t post_st = atomic_load(&wd.state);
                if (ok && post_st == WD_STATE_DONE) {
                    wd_p2f_commit_sent(&wd_p2f, &item);
                    wd_p2f_sync_telemetry();
                    wd_publish_fx11();
                } else if (ok && post_st == WD_STATE_NO_WIFI) {
                    wd_p2f_abort_inflight(&wd_p2f);
                    wd_teardown(&conn, wd_is_terminal_shutdown());
                    atomic_store(&wd.active, 0);
                    atomic_store(&wd.state, WD_STATE_NO_WIFI);
                    wd_p2f_sync_telemetry();
                    wd_publish_fx11();
                    p2f_backoff_until_ms = now_ms() + 5000u;
                } else {
                    uint32_t err = atomic_load(&wd.last_err);
                    wd_p2f_abort_inflight(&wd_p2f);
                    wd_teardown(&conn, wd_is_terminal_shutdown());
                    atomic_store(&wd.active, 0);
                    if (atomic_load(&wd.stop_req) || err == WD_ERR_EJECTED) {
                        atomic_store(&wd.stop_req, 0);
                        atomic_store(&wd.state, WD_STATE_OFF);
                    } else {
                        atomic_store(&wd.state, WD_STATE_ERROR);
                        p2f_backoff_until_ms = now_ms() + 3000u;
                    }
                    wd_p2f_sync_telemetry();
                    wd_publish_fx11();
                }
            }
        } else if (conn.kboot_up) {
            if (wd_check_external_preempt(&conn)) continue;
            wd_bump_hb(&conn);
            if (fx_port_task_delay_ticks(10) != FX_OK) break;
        } else {
            if (fx_port_task_delay_ticks(10) != FX_OK) break;
        }
    }

    atomic_store(&wd_worker_state, 2u); /* DRAINING */
    if (conn.shm_raw) wd_teardown(&conn, wd_is_terminal_shutdown());
    else wd_invalidate_qr_snapshot();
    atomic_store(&wd.active, 0);
    atomic_store(&wd.state, WD_STATE_OFF);
    wd_publish_fx11();
    memset(&wd_task_scope, 0, sizeof wd_task_scope);
    atomic_store(&wd.task_started, 0);
#ifdef Z5_V060
    wd_release_session();
#endif
    atomic_store(&wd_worker_state, 0u); /* IDLE: prior worker fully drained! */
    FN(0x40185d98, int32_t (*)(void))();
    for (;;) (void)fx_port_task_delay_ticks(1000);
}

static bool wd_ensure_worker(void) {
    /* R266 [C-4]: NEVER spawn a new worker while shutdown is latched or prior worker is draining! */
    if (atomic_load(&wd_shutdown_latched) != 0u || wd_is_terminal_shutdown()) return false;
    uint32_t ws = atomic_load(&wd_worker_state);
    if (ws == 1u && atomic_load(&wd.task_started)) return true;
    if (ws != 0u || atomic_load(&wd.task_started) != 0u || wd_task_scope.id > 0) return false;
    if (!wd_task_stack) {
        wd_task_stack = z5_general(WD_TASK_STACK, 0);
        if (!wd_task_stack) {
            atomic_store(&wd.last_err, WD_ERR_TASK_START);
            return false;
        }
    }
#ifdef Z5_V060
    if (z5_pool_remaining()<P0_FLOOR+P0_RESERVE+sizeof *wd_session) return false;
    wd_session=z5_general(sizeof *wd_session,0);
    if (!wd_session) return false;
    memset(wd_session,0,sizeof *wd_session);
#endif
    atomic_store(&wd_worker_state, 1u);
    FxResult r = fx_port_task_start_ex(&wd_task_scope, wd_worker_task, NULL,
                                       wd_task_stack, WD_TASK_STACK,
                                       WD_TASK_PRIO, 1u, UINT32_MAX);
    if (r != FX_OK) {
        if (wd_task_scope.id < 1) memset(&wd_task_scope, 0, sizeof wd_task_scope);
#ifdef Z5_V060
        wd_release_session();
#endif
        atomic_store(&wd_worker_state, 0u);
        atomic_store(&wd.last_err, WD_ERR_TASK_START);
        return false;
    }
    atomic_store(&wd.task_started, 1);
    return true;
}

static bool wd_cfg_boot_loaded;
static uint32_t wd_last_gui_sig;

static void wd_tick(void) {
    /* R257 M-4: One-shot read-only WIFI.CFG boot loader so p2f=protect|star takes effect
     * automatically at boot without needing to open Fenestra menu first (0 B flush_task stack!). */
    if (!wd_cfg_boot_loaded && wd_runtime_alive() && atomic_load(W(0x6a8)) == 0u && wd_card_ok()) {
        static WdWifiCfg boot_cfg;
        wd_cfg_boot_loaded = true;
        wd_load_wifi_cfg(&boot_cfg);
        if (atomic_load(&wd.p2f_mode) != WD_P2F_OFF) {
            atomic_store(&wd.ever_started, 1u);
            wd_publish_fx11();
        }
    }
    if ((atomic_load(&wd.start_req) || atomic_load(&wd.p2f_mode) != WD_P2F_OFF) &&
        !atomic_load(&wd.task_started) && atomic_load(W(0x6a8)) == 0u) {
        if (!wd_ensure_worker()) {
            atomic_store(&wd.start_req, 0);
            atomic_store(&wd.state, WD_STATE_ERROR);
            wd_publish_fx11();
        }
    }
    /* Refresh native W_WIRELESS widgets whenever Wireless status or progress changes. */
    uint32_t sig = atomic_load(&wd.state) |
                   (atomic_load(&wd.p2f_mode) << 5) |
                   (atomic_load(&wd.p2f_queued) << 8) |
                   ((atomic_load(&wd.bytes_sent) >> 10) << 14) |
                   (atomic_load(&wd.sessions_ok) << 24);
    if (sig != wd_last_gui_sig) {
        wd_last_gui_sig = sig;
        if (!atomic_load(&wd.qr_overlay_on)) wave_notify();
    }
    /* R246 H-1 + R267 M-1: Generation-based backup auto-repaint check in flush_task (~250ms) */
    if (atomic_load(&wd.qr_overlay_on)) {
        uint32_t st = atomic_load(&wd.state);
        uint32_t stage = atomic_load(&wd.qr_stage);
        uint32_t cur_sess = atomic_load_explicit(&wd_qr_active_sess, memory_order_acquire);
        uint32_t cur_gen = atomic_load_explicit(&wd_qr_gen, memory_order_acquire);
        if ((st == WD_STATE_SERVING || st == WD_STATE_AP_WAIT) &&
            stage != 0u && cur_sess != 0u &&
            (stage != atomic_load(&wd.qr_stage_painted) ||
             cur_sess != atomic_load(&wd_qr_painted_sess) ||
             cur_gen != atomic_load(&wd_qr_painted_gen))) {
            atomic_store(&wd.qr_repaint_req, stage);
            wd_post_gui_repaint();
        }
    }
}

void wd_request_toggle(void) {
    if (!wd_card_ok() || atomic_load(&wd_shutdown_latched)) return;
    atomic_store(&wd.ever_started, 1);
    /* R266 [H-1]: wd_worker_task is the SINGLE owner of wd.state transitions!
     * GUI thread NEVER clears stop_req and NEVER writes wd.state directly. */
    uint32_t act = wd_toggle_action(atomic_load(&wd.state),
                                    atomic_load(&wd.start_req),
                                    atomic_load(&wd.stop_req),
                                    atomic_load(&wd.active));
    if (act == 1u) {
        atomic_store(&wd.start_req, 1u);
    } else if (act == 2u) {
        atomic_store(&wd.start_req, 0u);
        atomic_store(&wd.stop_req, 1u);
    }
}

void wd_request_stop(void) {
    atomic_store(&wd.qr_overlay_on, 0);
    /* R257 M-3: Never return early if worker task is already running! */
    if (!atomic_load(&wd.ever_started) && !atomic_load(&wd.task_started)) return;
    atomic_store(&wd.start_req, 0);
    if (!atomic_load(&wd.task_started) && atomic_load(&wd_worker_state) == 0u) {
        atomic_store(&wd.stop_req, 0);
        atomic_store(&wd.active, 0);
        atomic_store(&wd.state, WD_STATE_OFF);
        wd_publish_fx11();
        return;
    }
    atomic_store(&wd.stop_req, 1);
}

void wd_cycle_cfg_mode(void) {
    uint32_t m = atomic_load(&wd.cfg_mode);
    /* Cycle: AUTO -> AP (2-stage QR) -> PORTAL -> AUTO */
    uint32_t next = (m == WD_CFG_AUTO) ? WD_CFG_AP
                  : (m == WD_CFG_AP) ? WD_CFG_PORTAL : WD_CFG_AUTO;
    atomic_store(&wd.cfg_mode, next);
}

void wd_cycle_p2f_mode(void) {
    uint32_t m = atomic_load(&wd.p2f_mode);
    uint32_t next = (m == WD_P2F_OFF) ? WD_P2F_PROTECT
                  : (m == WD_P2F_PROTECT) ? WD_P2F_PROTECT_OR_STAR : WD_P2F_OFF;
    atomic_store(&wd.p2f_user_override, 1u);
    atomic_store(&wd.p2f_mode, next);
    if (next != WD_P2F_OFF) {
        atomic_store(&wd.ever_started, 1u);
    }
    wd_publish_fx11();
}

void wd_toggle_p2f_pill(void) {
    uint32_t next = (atomic_load(&wd.p2f_mode) != WD_P2F_OFF) ? WD_P2F_OFF : WD_P2F_PROTECT_OR_STAR;
    atomic_store(&wd.p2f_user_override, 1u);
    atomic_store(&wd.p2f_mode, next);
    if (next != WD_P2F_OFF) {
        atomic_store(&wd.ever_started, 1u);
    }
    wd_publish_fx11();
}

bool wd_qr_is_active(void) {
    return atomic_load(&wd.qr_overlay_on) != 0u;
}

void wd_toggle_prefer_raw(void) {
    atomic_store(&wd.prefer_raw, atomic_load(&wd.prefer_raw) ? 0u : 1u);
}

void wd_toggle_qr_stage(void) {
    uint32_t s = atomic_load(&wd.qr_stage);
    if (s == 1u && atomic_load(&wd_qr_s2_ready)) atomic_store(&wd.qr_stage, 2u);
    else if (s == 2u && atomic_load(&wd_qr_s1_ready)) atomic_store(&wd.qr_stage, 1u);
}

void wd_request_switch_ap(void) {
    atomic_store(&wd.switch_ap_req, 1u);
}

void wd_request_push_peer(uint32_t one_based_idx) {
    if (one_based_idx >= 1u && one_based_idx <= KSHM_MAX_PEERS) {
        atomic_store(&wd.push_peer_req, one_based_idx);
    }
}

/* R246 H-1 + R267 M-1: Copy immutable WdQrSnapshot into local copy under acquire seqlock
 * (zero torn reads, zero cross-session stale QR, returns monotonic (session_id, gen)!). */
static bool wd_snapshot_active_qr(QrMinMatrix *out_m, WdQrCardInfo *out_card,
                                  uint32_t *out_stage, uint32_t *out_sess, uint32_t *out_gen) {
    uint32_t active_sess = atomic_load_explicit(&wd_qr_active_sess, memory_order_acquire);
    if (active_sess == 0u) return false;
    for (unsigned attempt = 0; attempt < 4u; attempt++) {
        uint32_t s1 = atomic_load_explicit(&wd_qr_seq, memory_order_acquire);
        if (s1 & 1u) return false; /* writer active */
        WdQrSnapshot snap;
        memcpy(&snap, &wd_qr_snap, sizeof(snap));
        atomic_thread_fence(memory_order_acquire);
        uint32_t s2 = atomic_load_explicit(&wd_qr_seq, memory_order_acquire);
        uint32_t post_sess = atomic_load_explicit(&wd_qr_active_sess, memory_order_acquire);
        if (s1 != s2 || (s2 & 1u) != 0u || post_sess != active_sess ||
            snap.session_id == 0u || snap.session_id != active_sess) {
            continue;
        }
        uint32_t stage = atomic_load(&wd.qr_stage);
        const QrMinMatrix *src = NULL;
        uint32_t picked = 0u;
        if (stage == 1u && snap.s1_ready) {
            src = &snap.m1; picked = 1u;
        } else if (stage == 2u && snap.s2_ready) {
            src = &snap.m2; picked = 2u;
        } else if (snap.s2_ready) {
            src = &snap.m2; picked = 2u;
        } else if (snap.s1_ready) {
            src = &snap.m1; picked = 1u;
        }
        if (!src || src->size < 21u || src->size > QR_MIN_MAX_SIZE) return false;
        memcpy(out_m, src, sizeof(*out_m));
        if (out_card) memcpy(out_card, &snap.card, sizeof(*out_card));
        if (out_stage) *out_stage = picked;
        if (out_sess)  *out_sess = snap.session_id;
        if (out_gen)   *out_gen = snap.gen;
        return true;
    }
    return false;
}

/* Called on GUI thread (released() or z5_scene_gui_draw()) to paint FPW Atelier Darkroom QR Modal */
void wd_gui_paint_qr_if_active(void) {
    if (z5_aborted() || !atomic_load(&wd.qr_overlay_on)) return;
    uint32_t st = atomic_load(&wd.state);
    if (st != WD_STATE_SERVING && st != WD_STATE_AP_WAIT) {
        atomic_store(&wd.qr_overlay_on, 0);
        return;
    }
    QrMinMatrix local_m;
    WdQrCardInfo card;
    uint32_t picked = 0u, snap_sess = 0u, snap_gen = 0u;
    if (wd_snapshot_active_qr(&local_m, &card, &picked, &snap_sess, &snap_gen)) {
        card.stage      = picked;
        card.state      = st;
        card.bytes_sent = atomic_load(&wd.bytes_sent);
        card.zh         = (*(const volatile uint32_t *)0xa03058e28ull == 8u) ? 1u : 0u;
        /* R267 [M-1/M-2]: Update painted (sess, stage, gen) ONLY when z5_present_qr returns 0
         * (if deferred on degenerate viewport, next draw retries automatically!). */
        if (z5_present_qr(&local_m, &card) == 0u) {
            atomic_store(&wd.qr_stage_painted, picked);
            atomic_store(&wd_qr_painted_sess, snap_sess);
            atomic_store(&wd_qr_painted_gen, snap_gen);
        }
    }
}

/* R246 H-1 + R267 M-1: Compare (session_id, stage, gen) so no repaint is ever missed! */
void wd_gui_check_qr_repaint(void) {
    if (z5_aborted() || !atomic_load(&wd.qr_overlay_on)) return;
    uint32_t req = atomic_load(&wd.qr_repaint_req);
    if (req) atomic_store(&wd.qr_repaint_req, 0u);
    uint32_t stage = atomic_load(&wd.qr_stage);
    uint32_t cur_sess = atomic_load_explicit(&wd_qr_active_sess, memory_order_acquire);
    uint32_t cur_gen = atomic_load_explicit(&wd_qr_gen, memory_order_acquire);
    if (req == 0u &&
        stage == atomic_load(&wd.qr_stage_painted) &&
        cur_sess == atomic_load(&wd_qr_painted_sess) &&
        cur_gen == atomic_load(&wd_qr_painted_gen)) {
        return;
    }
    wd_gui_paint_qr_if_active();
    z5_add(&wd.qr_auto_repaints, 1u);
}

__attribute__((noinline, used))
void wd_toggle_qr_overlay(void) {
    uint32_t on = atomic_load(&wd.qr_overlay_on) ? 0u : 1u;
    atomic_store(&wd.qr_overlay_on, on);
    if (!on) {
        atomic_store(&wd.qr_stage_painted, 0u);
        atomic_store(&wd_qr_painted_sess, 0u);
        atomic_store(&wd_qr_painted_gen, 0u);
    }
}

__attribute__((noinline, used))
void wd_qr_ok_action(void) {
    if (!atomic_load(&wd.qr_overlay_on)) {
        wd_toggle_qr_overlay();
        return;
    }
    uint32_t nm = atomic_load(&wd.net_mode);
    uint8_t s1 = (uint8_t)atomic_load_explicit(&wd_qr_s1_ready, memory_order_acquire);
    uint8_t s2 = (uint8_t)atomic_load_explicit(&wd_qr_s2_ready, memory_order_acquire);
    if ((nm == KSHM_NET_AP || nm == KSHM_NET_AP_PORTAL
#ifdef Z5_V060
        || nm == KSHM_NET_BORROW
#endif
        ) && s1 && s2) {
        wd_toggle_qr_stage();
    } else {
        wd_toggle_qr_overlay();
    }
}

void wd_clear_qr_overlay(void) {
    atomic_store(&wd.qr_overlay_on, 0u);
    atomic_store(&wd.qr_stage_painted, 0u);
    atomic_store(&wd_qr_painted_sess, 0u);
    atomic_store(&wd_qr_painted_gen, 0u);
    atomic_store(&wd.qr_repaint_req, 0u);
}

static void wd_pause_standby(void) {
    wd_request_stop();
    if (!atomic_load(&wd.task_started)) return;
    /* R246 C-1 + R267 C-3: Exit immediately on terminal shutdown; zero m3_lock on shutdown! */
    if (wd_is_terminal_shutdown()) {
        wd_send_fast_exit_once();
        return;
    }
    uint64_t t0 = now_ms();
    while (now_ms() - t0 < 3000u && !wd_is_terminal_shutdown()) {
        if (!atomic_load(&wd.in_card_io) && !atomic_load(&wd.active) &&
            atomic_load(&wd.shm_off) == 0u) break;
        if (fx_port_task_delay_ticks(2) != FX_OK) break;
    }
    if (!wd_is_terminal_shutdown() && owner_live() && m3_lock(true)) {
        m3_unlock(true);
    }
}

static void wd_shutdown_drain(void) {
    /* R267 [C-3/C-4]: Permanently latch shutdown so wd_ensure_worker() can NEVER respawn!
     * On terminal shutdown: ZERO sleeps, ZERO locks, lock-free DAEMON_EXIT hint (< 1 ms)! */
    atomic_store(&wd_shutdown_latched, 1u);
    wd_request_stop();
    if (wd_is_terminal_shutdown()) {
        wd_send_fast_exit_once();
        return;
    }
    if (!atomic_load(&wd.task_started) && atomic_load(&wd_worker_state) == 0u) return;
    uint64_t t0 = now_ms();
    while (now_ms() - t0 < 3000u && !wd_is_terminal_shutdown()) {
        if (wd_drain_complete(atomic_load(&wd.in_card_io), atomic_load(&wd.active),
                              atomic_load(&wd.task_started)) &&
            atomic_load(&wd_worker_state) == 0u) {
            break;
        }
        if (fx_port_task_delay_ticks(1) != FX_OK) break;
    }
    if (wd_is_terminal_shutdown()) {
        wd_send_fast_exit_once();
        return;
    }
    if (owner_live() && m3_lock(true)) {
        m3_unlock(true);
    }
}

#include "wd_view.h"

void wd_view(WdView *out) {
    out->state         = atomic_load(&wd.state);
    out->coh_rounds    = atomic_load(&wd.coh_rounds);
    out->coh_mode      = atomic_load(&wd.coh_mode);
    out->wlan_ip       = atomic_load(&wd.wlan_ip);
    out->port          = atomic_load(&wd.serve_port);
    out->sessions_ok   = atomic_load(&wd.sessions_ok);
    out->last_err      = atomic_load(&wd.last_err);
    out->cfg_mode      = atomic_load(&wd.cfg_mode);
    out->net_mode      = atomic_load(&wd.net_mode);
    out->ap_band       = atomic_load(&wd.ap_band);
    out->qr_stage      = atomic_load(&wd.qr_stage);
    out->qr_overlay_on = atomic_load(&wd.qr_overlay_on);
    uint8_t s1 = (uint8_t)atomic_load_explicit(&wd_qr_s1_ready, memory_order_acquire);
    uint8_t s2 = (uint8_t)atomic_load_explicit(&wd_qr_s2_ready, memory_order_acquire);
    out->qr_two_stage  = ((out->net_mode == KSHM_NET_AP || out->net_mode == KSHM_NET_AP_PORTAL
#ifdef Z5_V060
        || out->net_mode == KSHM_NET_BORROW
#endif
        ) && s1 && s2) ? 1u : 0u;
    out->prefer_raw    = atomic_load(&wd.prefer_raw);
    out->photo_src     = atomic_load(&wd.photo_src);
    out->peer_count    = atomic_load(&wd.peer_count);
    out->bytes_sent    = atomic_load(&wd.bytes_sent);
    out->photo_total   = atomic_load(&wd.photo_total_bytes);
    out->p2f_mode      = atomic_load(&wd.p2f_mode);
    out->p2f_queued    = atomic_load(&wd.p2f_queued);
    out->p2f_sent      = atomic_load(&wd.p2f_sent);
    if ((out->state == WD_STATE_OFF || out->state == WD_STATE_DONE ||
         out->state == WD_STATE_ERROR || out->state == WD_STATE_NO_WIFI) &&
        atomic_load(&wd.start_req) && !atomic_load(&wd.stop_req)) {
        out->state = WD_STATE_BOOTING;
    }
    wd_copy_str(out->pin, sizeof out->pin, wd.pin_str);
    wd_copy_str(out->ap_ssid, sizeof out->ap_ssid, wd.ap_ssid);
    wd_copy_str(out->ap_psk, sizeof out->ap_psk, wd.ap_psk);
    wd_copy_str(out->photo_name, sizeof out->photo_name, wd.photo_name);
    for (unsigned i = 0; i < 4; i++) {
        if (i < out->peer_count) wd_copy_str(out->peer_alias[i], sizeof out->peer_alias[i], wd.peers[i].alias);
        else out->peer_alias[i][0] = '\0';
    }
}
#endif
