/* Clean-room Route 1 Phase 2 (R256) Protect/Star-to-Fly ASan+UBSan Unit Suite.
 * Compiled with: gcc-13 -std=c11 -O1 -g -Wall -Wextra -Werror -Wstack-usage=1024
 *                -fsanitize=address,undefined -fno-omit-frame-pointer
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../port-z5ii/v050/kshm_proto.h"
#include "../port-z5ii/v050/wd_scan.h"
#include "../port-z5ii/v050/wd_p2f.h"

static int g_checks = 0;
#define CHECK(cond, msg) do { \
    g_checks++; \
    if (!(cond)) { \
        fprintf(stderr, "P2F_UNIT_FAIL line=%d: %s\n", __LINE__, (msg)); \
        exit(1); \
    } \
} while (0)

typedef struct {
    uint32_t  live_key;
    char      boot_drive;
    uintptr_t vol0_ptr;
    uintptr_t vol1_ptr;
    bool      busy;
    bool      protected_bit;
    bool      has_rating;
    int8_t    rating;
    uint32_t  file_size;
    char      path[96];
    char      name[64];
    int       resolve_calls;
    int       meta_calls;
} MockP2fCtx;

static WdP2fEngine g_eng;
static MockP2fCtx  g_m;
static WdP2fItem   g_it;
static WdWifiCfg   g_cfg;

static uint32_t mock_read_key(void *v) {
    return ((MockP2fCtx *)v)->live_key;
}

static bool mock_vol_ready(void *v, uint32_t key) {
    MockP2fCtx *m = (MockP2fCtx *)v;
    return wd_pb_vol_guard(key, m->boot_drive, m->vol0_ptr, m->vol1_ptr);
}

static bool mock_resolve(void *v, uint32_t raw_key, bool prefer_raw, WdPbResolved *out) {
    (void)prefer_raw;
    MockP2fCtx *m = (MockP2fCtx *)v;
    m->resolve_calls++;
    memset(out, 0, sizeof(*out));
    out->key = raw_key;
    out->type = raw_key & 0xFu;
    out->file_size = m->file_size;
    snprintf(out->path, sizeof(out->path), "%s", m->path);
    snprintf(out->name, sizeof(out->name), "%s", m->name);
    return true;
}

static bool mock_meta(void *v, uint32_t raw_key, uint32_t resolved_key, WdP2fMeta *out) {
    (void)raw_key;
    (void)resolved_key;
    MockP2fCtx *m = (MockP2fCtx *)v;
    m->meta_calls++;
    out->busy = m->busy;
    out->protected_bit = m->protected_bit;
    out->has_rating = m->has_rating;
    out->rating = m->rating;
    return true;
}

static const WdP2fOps g_ops = { mock_read_key, mock_vol_ready, mock_resolve, mock_meta };

static uint32_t make_key(uint32_t vol, uint32_t dir, uint32_t file, uint32_t type) {
    return ((vol & 3u) << 29) | ((dir & 0x3FFu) << 19) | ((file & 0x3FFFu) << 5) | (type & 0xFu);
}

static void set_photo(MockP2fCtx *m, uint32_t idx, uint32_t sz, bool prot, bool has_r, int8_t r) {
    m->live_key = make_key(0u, 105u, idx, 0u);
    m->file_size = sz;
    m->busy = false;
    m->protected_bit = prot;
    m->has_rating = has_r;
    m->rating = r;
    snprintf(m->name, sizeof(m->name), "DSC_%04u.JPG", idx);
    snprintf(m->path, sizeof(m->path), "A:\\DCIM\\105NZ5_2\\DSC_%04u.JPG", idx);
}

__attribute__((noinline))
static enum wd_p2f_poll_res poll_once(uint32_t mode, uint32_t mgen, uint64_t now_ms) {
    return wd_p2f_poll_step(&g_eng, &g_ops, &g_m, mode, false, mgen, now_ms);
}

__attribute__((noinline))
static void test_debounce_and_busy(void) {
    memset(&g_m, 0, sizeof(g_m));
    g_m.boot_drive = 'A';
    g_m.vol0_ptr = 0xA1000000ull;
    g_m.vol1_ptr = 0u;

    wd_p2f_reset_all(&g_eng, 1u);
    set_photo(&g_m, 4024u, 8498925u, true, false, 0);

    /* 1. Single transient spike rejected */
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 1000u) == WD_P2F_RES_DEBOUNCING, "poll 1 debouncing");
    CHECK(g_eng.q_count == 0u, "not enqueued on poll 1");
    g_m.protected_bit = false;
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 1300u) == WD_P2F_RES_NO_MATCH, "transient spike cleared");
    CHECK(g_eng.q_count == 0u && g_eng.cand_stable_polls == 0u, "transient spike rejected");

    /* 2. Too-close polls (< 300 ms) stay debouncing; >= 300 ms enqueues */
    g_m.protected_bit = true;
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 2000u) == WD_P2F_RES_DEBOUNCING, "poll 1 at 2000");
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 2150u) == WD_P2F_RES_DEBOUNCING, "poll 2 at 2150 (< 300ms)");
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 2299u) == WD_P2F_RES_DEBOUNCING, "poll 3 at 2299 (< 300ms)");
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 2300u) == WD_P2F_RES_ENQUEUED, "poll 4 at 2300 (>= 300ms) enqueues!");
    CHECK(g_eng.q_count == 1u && g_eng.enqueued_total == 1u, "enqueued count 1");

    /* 3. Busy deferral: deferred while busy, resets mid-debounce, enqueues once settled */
    set_photo(&g_m, 4025u, 2621440u, true, false, 0);
    g_m.busy = true;
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 3000u) == WD_P2F_RES_BUSY_DEFER, "busy defer 1");
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 3300u) == WD_P2F_RES_BUSY_DEFER, "busy defer 2");
    CHECK(g_eng.busy_defers == 2u && g_eng.q_count == 1u, "deferred while busy");

    g_m.busy = false;
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 3600u) == WD_P2F_RES_DEBOUNCING, "post-busy poll 1");
    g_m.busy = true;
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 3750u) == WD_P2F_RES_BUSY_DEFER, "mid-debounce busy resets stability");
    g_m.busy = false;
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 3900u) == WD_P2F_RES_DEBOUNCING, "fresh poll 1 at 3900");
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 4200u) == WD_P2F_RES_ENQUEUED, "fresh poll 2 at 4200 enqueues!");
    CHECK(g_eng.q_count == 2u && g_eng.busy_defers == 3u, "busy defer -> enqueue OK");
}

__attribute__((noinline))
static void test_rating_modes_and_reject_safety(void) {
    memset(&g_m, 0, sizeof(g_m));
    g_m.boot_drive = 'A';
    g_m.vol0_ptr = 0xA1000000ull;

    wd_p2f_reset_all(&g_eng, 1u);

    /* Mode PROTECT must ignore rating 5 when protected=false */
    set_photo(&g_m, 100u, 1000000u, false, true, 5);
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 100u) == WD_P2F_RES_NO_MATCH, "PROTECT ignores star-only");

    /* Mode PROTECT_OR_STAR must REJECT rating == -1 (0xFF delete candidate), 0, and has_rating=false */
    set_photo(&g_m, 101u, 1000000u, false, true, -1);
    CHECK(poll_once(WD_P2F_PROTECT_OR_STAR, 1u, 200u) == WD_P2F_RES_NO_MATCH,
          "reject candidate (-1) MUST NOT trigger Star-to-Fly!");
    set_photo(&g_m, 102u, 1000000u, false, true, 0);
    CHECK(poll_once(WD_P2F_PROTECT_OR_STAR, 1u, 300u) == WD_P2F_RES_NO_MATCH, "unrated (0) ignored");
    set_photo(&g_m, 103u, 1000000u, false, false, 3);
    CHECK(poll_once(WD_P2F_PROTECT_OR_STAR, 1u, 400u) == WD_P2F_RES_NO_MATCH,
          "stale rating without has_rating bit ignored");

    /* Valid 1..5 stars trigger in PROTECT_OR_STAR */
    set_photo(&g_m, 104u, 1000000u, false, true, 1);
    CHECK(poll_once(WD_P2F_PROTECT_OR_STAR, 1u, 500u) == WD_P2F_RES_DEBOUNCING, "1-star poll 1");
    CHECK(poll_once(WD_P2F_PROTECT_OR_STAR, 1u, 800u) == WD_P2F_RES_ENQUEUED, "1-star poll 2 enqueues");
    CHECK(g_eng.q_count == 1u, "1-star enqueued");
}

__attribute__((noinline))
static void test_vol_guard_zero_meta_calls(void) {
    memset(&g_m, 0, sizeof(g_m));
    g_m.boot_drive = 'A';
    g_m.vol0_ptr = 0u; /* NULL slot A volume pointer! */
    g_m.vol1_ptr = 0xA2000000ull;

    wd_p2f_reset_all(&g_eng, 1u);
    set_photo(&g_m, 500u, 2000000u, true, false, 0);
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 100u) == WD_P2F_RES_VOL_REJECT, "NULL vol0 rejected");
    CHECK(g_m.resolve_calls == 0 && g_m.meta_calls == 0, "NULL vol0 -> meta_calls == 0!");

    /* Cross-slot B:\ photo while boot_drive == 'A' */
    g_m.vol0_ptr = 0xA1000000ull;
    g_m.live_key = make_key(1u, 105u, 501u, 0u);
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 200u) == WD_P2F_RES_VOL_REJECT, "cross-slot B rejected on boot A");
    CHECK(g_m.resolve_calls == 0 && g_m.meta_calls == 0, "cross-slot -> meta_calls == 0!");

    /* Invalid vol=3 (e.g. 0xDEADBEEF) */
    g_m.live_key = 0xDEADBEEFu;
    CHECK(poll_once(WD_P2F_PROTECT, 1u, 300u) == WD_P2F_RES_VOL_REJECT, "invalid vol=3 rejected");
    CHECK(g_m.resolve_calls == 0 && g_m.meta_calls == 0, "invalid vol -> meta_calls == 0!");
}

__attribute__((noinline))
static void test_burst_fifo_overflow_and_drain(void) {
    memset(&g_m, 0, sizeof(g_m));
    g_m.boot_drive = 'A';
    g_m.vol0_ptr = 0xA1000000ull;

    wd_p2f_reset_all(&g_eng, 7u);
    uint64_t t = 1000u;

    /* Rapid 5-photo burst -> verify exact FIFO order */
    for (uint32_t i = 1; i <= 5u; i++) {
        set_photo(&g_m, i, 1000000u + i, true, false, 0);
        CHECK(poll_once(WD_P2F_PROTECT, 7u, t) == WD_P2F_RES_DEBOUNCING, "burst p1");
        t += 300u;
        CHECK(poll_once(WD_P2F_PROTECT, 7u, t) == WD_P2F_RES_ENQUEUED, "burst p2");
        t += 50u;
    }
    CHECK(g_eng.q_count == 5u, "5 rapid burst photos queued");
    for (uint32_t i = 1; i <= 5u; i++) {
        char expect[32];
        snprintf(expect, sizeof(expect), "DSC_%04u.JPG", i);
        CHECK(wd_p2f_pop(&g_eng, &g_it) && strcmp(g_it.name, expect) == 0 && g_it.file_size == 1000000u + i,
              "FIFO order exact");
    }
    CHECK(g_eng.q_count == 0u, "queue empty after 5 pops");

    /* Fill all 16 slots + test 17th drop-newest without corrupting dedup ring! */
    for (uint32_t i = 10; i < 26u; i++) {
        set_photo(&g_m, i, 2000000u + i, true, false, 0);
        CHECK(poll_once(WD_P2F_PROTECT, 7u, t) == WD_P2F_RES_DEBOUNCING, "fill p1");
        t += 300u;
        CHECK(poll_once(WD_P2F_PROTECT, 7u, t) == WD_P2F_RES_ENQUEUED, "fill p2");
        t += 50u;
    }
    CHECK(g_eng.q_count == WD_P2F_QUEUE_CAP && g_eng.overflow_drops == 0u, "16 slots full");

    set_photo(&g_m, 26u, 2000026u, true, false, 0);
    CHECK(poll_once(WD_P2F_PROTECT, 7u, t) == WD_P2F_RES_DEBOUNCING, "ovf1 p1");
    t += 300u;
    CHECK(poll_once(WD_P2F_PROTECT, 7u, t) == WD_P2F_RES_OVERFLOW, "17th photo drops cleanly with OVERFLOW");
    CHECK(g_eng.q_count == WD_P2F_QUEUE_CAP && g_eng.overflow_drops == 1u, "overflow counter 1");

    /* Pop 1 slot -> verify 17th photo was NOT corrupted into dedup ring and can now enqueue! */
    CHECK(wd_p2f_pop(&g_eng, &g_it) && strcmp(g_it.name, "DSC_0010.JPG") == 0, "oldest slot intact");
    CHECK(poll_once(WD_P2F_PROTECT, 7u, t + 50u) == WD_P2F_RES_DEBOUNCING, "dropped item NOT in dedup ring");
    CHECK(poll_once(WD_P2F_PROTECT, 7u, t + 350u) == WD_P2F_RES_ENQUEUED,
          "dropped item enqueues cleanly once slot frees");

    /* Standby / hot-eject mid-queue clean drain */
    set_photo(&g_m, 99u, 3000000u, true, false, 0);
    CHECK(poll_once(WD_P2F_PROTECT, 7u, t + 400u) == WD_P2F_RES_DEBOUNCING, "mid-debounce before standby");
    wd_p2f_clear_queue(&g_eng);
    CHECK(g_eng.q_count == 0u && g_eng.cand_key == 0u && g_eng.cand_stable_polls == 0u,
          "mid-queue drain clears queue + debounce cleanly");
    CHECK(!wd_p2f_pop(&g_eng, &g_it), "pop after drain returns false");
}

__attribute__((noinline))
static void test_dedup_ring_wraparound_and_mount_reset(void) {
    memset(&g_m, 0, sizeof(g_m));
    g_m.boot_drive = 'A';
    g_m.vol0_ptr = 0xA1000000ull;

    wd_p2f_reset_all(&g_eng, 10u);
    uint64_t t = 1000u;

    /* Fill 256 distinct entries (draining queue each time) */
    for (uint32_t i = 1u; i <= WD_P2F_DEDUP_CAP; i++) {
        set_photo(&g_m, i, 500000u + i, true, false, 0);
        CHECK(poll_once(WD_P2F_PROTECT, 10u, t) == WD_P2F_RES_DEBOUNCING, "ring p1");
        t += 300u;
        CHECK(poll_once(WD_P2F_PROTECT, 10u, t) == WD_P2F_RES_ENQUEUED, "ring p2");
        CHECK(wd_p2f_pop(&g_eng, &g_it), "pop ring item");
        wd_p2f_commit_sent(&g_eng, &g_it);
        t += 50u;
    }
    CHECK(g_eng.dedup_count == WD_P2F_DEDUP_CAP && g_eng.dedup_head == 0u, "256-entry ring full & wrapped head=0");

    /* Re-visiting entry #1 MUST hit dedup ONCE (not spam on repeated parked polls) */
    set_photo(&g_m, 1u, 500001u, true, false, 0);
    CHECK(poll_once(WD_P2F_PROTECT, 10u, t) == WD_P2F_RES_DEDUP, "dedup hit #1");
    CHECK(g_eng.dedup_hits == 1u, "dedup_hits incremented once");
    for (int k = 0; k < 5; k++) {
        t += 250u;
        CHECK(poll_once(WD_P2F_PROTECT, 10u, t) == WD_P2F_RES_DEDUP, "parked dedup");
    }
    CHECK(g_eng.dedup_hits == 1u, "parked polls do not spam dedup_hits");

    /* Enqueue entries #257 & #258 -> evicts #1 & #2, keeps #3..#256! */
    for (uint32_t i = 257u; i <= 258u; i++) {
        set_photo(&g_m, i, 500000u + i, true, false, 0);
        CHECK(poll_once(WD_P2F_PROTECT, 10u, t) == WD_P2F_RES_DEBOUNCING, "wrap p1");
        t += 300u;
        CHECK(poll_once(WD_P2F_PROTECT, 10u, t) == WD_P2F_RES_ENQUEUED, "wrap p2");
        CHECK(wd_p2f_pop(&g_eng, &g_it), "pop wrap item");
        wd_p2f_commit_sent(&g_eng, &g_it);
        t += 50u;
    }
    /* Entry #3 still deduped, entry #1 evicted so it can enqueue again */
    set_photo(&g_m, 3u, 500003u, true, false, 0);
    CHECK(poll_once(WD_P2F_PROTECT, 10u, t) == WD_P2F_RES_DEDUP, "#3 still deduped");
    set_photo(&g_m, 1u, 500001u, true, false, 0);
    CHECK(poll_once(WD_P2F_PROTECT, 10u, t + 50u) == WD_P2F_RES_DEBOUNCING,
          "#1 evicted cleanly after 256 wraparound");
    CHECK(poll_once(WD_P2F_PROTECT, 10u, t + 350u) == WD_P2F_RES_ENQUEUED,
          "#1 re-enqueued after wraparound");

    /* Card change (mount_gen 10 -> 11) wipes volatile dedup ring + pending queue! */
    set_photo(&g_m, 3u, 500003u, true, false, 0);
    CHECK(poll_once(WD_P2F_PROTECT, 11u, t + 500u) == WD_P2F_RES_DEBOUNCING,
          "mount_gen change resets dedup ring");
    CHECK(g_eng.q_count == 0u && g_eng.dedup_count == 0u, "queue & dedup cleared on mount_gen change");
    CHECK(poll_once(WD_P2F_PROTECT, 11u, t + 800u) == WD_P2F_RES_ENQUEUED,
          "#3 enqueued fresh on new mount_gen");
}

__attribute__((noinline))
static void test_wifi_cfg_p2f_and_fx11_pack(void) {
    const char *t1 = "mode=ap\np2f=protect\n";
    wd_parse_wifi_cfg(t1, strlen(t1), &g_cfg);
    CHECK(g_cfg.has_p2f == 1u && g_cfg.p2f_mode == WD_P2F_PROTECT, "WIFI.CFG p2f=protect");

    const char *t2 = "p2f=star\n";
    wd_parse_wifi_cfg(t2, strlen(t2), &g_cfg);
    CHECK(g_cfg.has_p2f == 1u && g_cfg.p2f_mode == WD_P2F_PROTECT_OR_STAR, "WIFI.CFG p2f=star");

    const char *t3 = "p2f=invalid_val\n";
    wd_parse_wifi_cfg(t3, strlen(t3), &g_cfg);
    CHECK(g_cfg.has_p2f == 0u && g_cfg.p2f_mode == WD_P2F_OFF, "invalid p2f ignored");

    uint32_t w = wd_pack_fx11_p2f(WD_P2F_PROTECT_OR_STAR, 5u, 12u, 3u);
    CHECK(((w >> 24) & 0xFFu) == WD_FX11_P2F_TAG &&
          ((w >> 21) & 0x7u) == 2u &&
          ((w >> 16) & 0x1Fu) == 5u &&
          ((w >> 8) & 0xFFu) == 12u &&
          (w & 0xFFu) == 3u, "FX11 p2f bit packing exact");
}

/* R257 Round 2 regression tests: M-1 (OFF clears queue/debounce), M-2 (NO_WIFI zero-swallow),
 * M-3 (W(0x6a8)==1 standby gate), M-4 (WIFI.CFG boot p2f=), L-2 (32-bit monotonic p2f_seq). */
__attribute__((noinline))
static void test_r257_round2_remediations(void) {
    memset(&g_m, 0, sizeof(g_m));
    g_m.boot_drive = 'A';
    g_m.vol0_ptr = 0xA1000000ull;

    /* R257 M-1: Starred photo enqueued under PROTECT_OR_STAR -> toggle OFF -> toggle PROTECT:
     * stale starred photo MUST be wiped and NEVER emitted under PROTECT mode! */
    wd_p2f_reset_all(&g_eng, 20u);
    set_photo(&g_m, 701u, 1500000u, false, true, 4); /* star-only (unprotected) */
    CHECK(poll_once(WD_P2F_PROTECT_OR_STAR, 20u, 1000u) == WD_P2F_RES_DEBOUNCING, "M-1 star p1");
    CHECK(poll_once(WD_P2F_PROTECT_OR_STAR, 20u, 1300u) == WD_P2F_RES_ENQUEUED, "M-1 star enqueued");
    set_photo(&g_m, 702u, 1500000u, false, true, 5);
    CHECK(poll_once(WD_P2F_PROTECT_OR_STAR, 20u, 1400u) == WD_P2F_RES_DEBOUNCING, "M-1 star2 debouncing");
    CHECK(g_eng.q_count == 1u && wd_p2f_has_pending_debounce(&g_eng), "M-1 pre-OFF has queue + debounce");
    CHECK(wd_p2f_handle_mode_off(&g_eng) == true, "M-1 handle_mode_off clears stale state");
    CHECK(g_eng.q_count == 0u && !wd_p2f_has_pending_debounce(&g_eng) && !wd_p2f_pop(&g_eng, &g_it),
          "M-1 queue & debounce 100% wiped after OFF");
    CHECK(wd_p2f_handle_mode_off(&g_eng) == false, "M-1 second handle_mode_off is clean no-op");

    /* R257 M-2: NO_WIFI / failed transfer MUST NOT increment sent_total or poison dedup ring! */
    wd_p2f_reset_all(&g_eng, 21u);
    set_photo(&g_m, 801u, 2200000u, true, false, 0);
    CHECK(poll_once(WD_P2F_PROTECT, 21u, 2000u) == WD_P2F_RES_DEBOUNCING, "M-2 p1");
    CHECK(poll_once(WD_P2F_PROTECT, 21u, 2300u) == WD_P2F_RES_ENQUEUED, "M-2 enqueued");
    CHECK(g_eng.dedup_count == 0u && g_eng.sent_total == 0u, "M-2 dedup NOT written at enqueue time");
    CHECK(wd_p2f_pop(&g_eng, &g_it) && g_eng.has_inflight == 1u, "M-2 popped into inflight");
    /* While in-flight, re-visiting the same photo is suppressed (no double-enqueue!) */
    set_photo(&g_m, 802u, 2200000u, false, false, 0);
    CHECK(poll_once(WD_P2F_PROTECT, 21u, 2400u) == WD_P2F_RES_NO_MATCH, "M-2 scroll away");
    set_photo(&g_m, 801u, 2200000u, true, false, 0);
    CHECK(poll_once(WD_P2F_PROTECT, 21u, 2500u) == WD_P2F_RES_DEDUP, "M-2 inflight duplicate suppressed");
    /* Now simulate WD_STATE_NO_WIFI -> abort_inflight + clear_queue! */
    wd_p2f_abort_inflight(&g_eng);
    wd_p2f_clear_queue(&g_eng);
    CHECK(g_eng.sent_total == 0u && g_eng.dedup_count == 0u && g_eng.has_inflight == 0u,
          "M-2 NO_WIFI leaves sent_total==0 and dedup==0!");
    /* Once Wi-Fi returns, the exact same photo MUST be re-sendable! */
    CHECK(poll_once(WD_P2F_PROTECT, 21u, 3000u) == WD_P2F_RES_DEBOUNCING, "M-2 re-eligible p1");
    CHECK(poll_once(WD_P2F_PROTECT, 21u, 3300u) == WD_P2F_RES_ENQUEUED, "M-2 re-eligible enqueued!");
    CHECK(wd_p2f_pop(&g_eng, &g_it), "M-2 popped for real send");
    wd_p2f_commit_sent(&g_eng, &g_it);
    CHECK(g_eng.sent_total == 1u && g_eng.dedup_count == 1u, "M-2 commit_sent records dedup & sent_total==1");
    set_photo(&g_m, 802u, 2200000u, false, false, 0);
    CHECK(poll_once(WD_P2F_PROTECT, 21u, 3400u) == WD_P2F_RES_NO_MATCH, "M-2 scroll away 2");
    set_photo(&g_m, 801u, 2200000u, true, false, 0);
    CHECK(poll_once(WD_P2F_PROTECT, 21u, 3500u) == WD_P2F_RES_DEDUP, "M-2 post-DONE duplicate suppressed");

    /* R257 M-3: Standby W(0x6a8) != 0 MUST block P2F poll & dispatch! */
    CHECK(wd_p2f_can_dispatch(true, true, 0u, 0u, WD_P2F_PROTECT) == true, "M-3 live dispatch allowed");
    CHECK(wd_p2f_can_dispatch(true, true, 0u, 1u, WD_P2F_PROTECT) == false, "M-3 W(0x6a8)==1 standby blocked!");
    CHECK(wd_p2f_can_dispatch(true, true, 0u, 2u, WD_P2F_PROTECT) == false, "M-3 W(0x6a8)==2 poweroff blocked!");
    CHECK(wd_p2f_can_dispatch(true, true, 1u, 0u, WD_P2F_PROTECT) == false, "M-3 stop_req blocked");
    CHECK(wd_p2f_can_dispatch(true, false, 0u, 0u, WD_P2F_PROTECT) == false, "M-3 !card_ok blocked");
    CHECK(wd_p2f_can_dispatch(true, true, 0u, 0u, WD_P2F_OFF) == false, "M-3 OFF blocked");

    /* R257 L-2: Full 32-bit monotonic p2f_seq (NO 256/257 wrap collision!) */
    uint32_t s255 = wd_p2f_next_seq(254u);
    uint32_t s256 = wd_p2f_next_seq(s255);
    uint32_t s257 = wd_p2f_next_seq(s256);
    CHECK(s255 == 255u && s256 == 256u && s257 == 257u && s256 != s257, "L-2 32-bit seq 255->256->257 no collision");
    CHECK(wd_p2f_next_seq(0xFFFFFFFFu) == 1u, "L-2 u32 wrap skips 0");
    /* Also verify 8-bit fallback formula never collides on 256 vs 257 */
    uint8_t fb255 = (uint8_t)(((s255 - 1u) % 255u) + 1u);
    uint8_t fb256 = (uint8_t)(((s256 - 1u) % 255u) + 1u);
    uint8_t fb257 = (uint8_t)(((s257 - 1u) % 255u) + 1u);
    CHECK(fb255 == 255u && fb256 == 1u && fb257 == 2u && fb256 != fb257, "L-2 fallback byte 255->1->2");

    /* R266 [H-1 / M-2]: P2F DONE -> OFF resident teardown, toggle stop-priority & single auto-flip */
    CHECK(wd_should_teardown_p2f_off(WD_P2F_OFF, true, WD_STATE_DONE, 0u),
          "R266 H-1: P2F DONE->OFF triggers immediate conn teardown!");
    CHECK(!wd_should_teardown_p2f_off(WD_P2F_PROTECT, true, WD_STATE_DONE, 0u),
          "R266 H-1: P2F PROTECT keeps resident conn alive");
    CHECK(!wd_should_teardown_p2f_off(WD_P2F_OFF, false, WD_STATE_DONE, 0u),
          "R266 H-1: non-resident conn needs no teardown");
    CHECK(wd_toggle_action(WD_STATE_DONE, 0u, 1u, 0u) == 0u,
          "R266 H-1: stop_req in DONE NEVER clobbered by toggle");
    CHECK(wd_toggle_action(WD_STATE_OFF, 0u, 0u, 1u) == 0u,
          "R266 H-1: OFF with teardown active==1 blocks restart");
    CHECK(wd_toggle_action(WD_STATE_DONE, 0u, 0u, 1u) == 1u,
          "R266 H-1: resident P2F DONE allows fresh session when stop_req==0");
    bool auto_flip = false;
    CHECK( wd_should_auto_flip_s2(&auto_flip, 1u, 1u, true) && auto_flip,
          "R266 M-2: first lease flips Stage 1->2");
    CHECK(!wd_should_auto_flip_s2(&auto_flip, 1u, 1u, true),
          "R266 M-2: manual flip back to Stage 1 NEVER re-snaps to Stage 2");
}

int main(void) {
    test_debounce_and_busy();
    test_rating_modes_and_reject_safety();
    test_vol_guard_zero_meta_calls();
    test_burst_fifo_overflow_and_drain();
    test_dedup_ring_wraparound_and_mount_reset();
    test_wifi_cfg_p2f_and_fx11_pack();
    test_r257_round2_remediations();
    printf("PHASE2_P2F_UNIT_PASS checks=%d dedup_ring_bytes=%zu queue_bytes=%zu\n",
           g_checks, sizeof(g_eng.dedup), sizeof(g_eng.queue));
    return 0;
}
