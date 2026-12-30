// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Route 1 Phase 2 (R256): Clean-room freestanding Z5II +0U "Protect / Star-to-Fly"
 * Zero-UI Background Trigger, Debounce, Volatile RAM Dedup Ring & 16-entry FIFO Queue.
 *
 * ABSOLUTE DATA-SAFETY RED LINE:
 *   - 100% READ-ONLY on SD card photos and Nikon metadata cache.
 *   - NEVER modifies or clears Protect bit or Rating XMP/FAT metadata on SD.
 *   - Dedup state lives ONLY in a 256-entry volatile RAM ring (~4 KiB static BSS, 0 B Pool 0).
 *   - Enforces vol_ready (wd_pb_vol_guard) BEFORE any metadata cache or pair-split call.
 */
#ifndef WD_P2F_H
#define WD_P2F_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "wd_scan.h"

#define WD_P2F_DEDUP_CAP   256u
#define WD_P2F_QUEUE_CAP   16u
#define WD_P2F_DEBOUNCE_MS 300u /* >= 2 consecutive stable non-busy polls spanning >= 300 ms */
#define WD_P2F_POLL_MS     250u /* 4 Hz nominal read-only poll cadence */
#define WD_P2F_SETTLE_MS   150u /* Faster second check while debounce candidate is pending */

enum wd_p2f_mode {
    WD_P2F_OFF             = 0,
    WD_P2F_PROTECT         = 1, /* Protect bit 0 (+0x11 bit 0 via 0x40877018) */
    WD_P2F_PROTECT_OR_STAR = 2  /* Protect bit 0 OR Rating 1..5 (+0x16 bit 7 & signed +0x17) */
};

enum wd_p2f_poll_res {
    WD_P2F_RES_IDLE        = 0,
    WD_P2F_RES_NO_KEY      = 1,
    WD_P2F_RES_VOL_REJECT  = 2,
    WD_P2F_RES_RESOLVE_ERR = 3,
    WD_P2F_RES_BUSY_DEFER  = 4,
    WD_P2F_RES_NO_MATCH    = 5,
    WD_P2F_RES_DEDUP       = 6,
    WD_P2F_RES_DEBOUNCING  = 7,
    WD_P2F_RES_ENQUEUED    = 8,
    WD_P2F_RES_OVERFLOW    = 9
};

/* Verified P0 C1.20 metadata snapshot (populated 100% read-only under wd_card_lock):
 *   - busy:          0x40875EB4(key) != 0 || *(uint32_t *)(obj + 0x70) in {4, 9}
 *   - protected_bit: 0x40877018(obj) != 0   (rec + 0x11 bit 0; NEVER call setter 0x40877044!)
 *   - has_rating:    (ext[0x16] >> 7) & 1   (ext = 0x40877530(obj) = obj + 0x50)
 *   - rating:        (int8_t)ext[0x17]      (-1=reject/delete candidate, 0=unrated, 1..5=stars)
 */
typedef struct {
    bool   busy;
    bool   protected_bit;
    bool   has_rating;
    int8_t rating;
} WdP2fMeta;

typedef struct {
    uint32_t (*read_live_key)(void *ctx);
    bool     (*vol_ready)(void *ctx, uint32_t key);
    bool     (*resolve_photo)(void *ctx, uint32_t raw_key, bool prefer_raw, WdPbResolved *out);
    bool     (*query_meta)(void *ctx, uint32_t raw_key, uint32_t resolved_key, WdP2fMeta *out);
} WdP2fOps;

/* Exact 16-byte volatile RAM dedup entry: 256 * 16 B = 4,096 B (4 KiB static BSS, 0 B Pool 0). */
typedef struct {
    uint64_t fp;
    uint32_t resolved_key;
    uint32_t file_size_lo;
} WdP2fDedupEntry;
_Static_assert(sizeof(WdP2fDedupEntry) == 16, "WdP2fDedupEntry must be 16 B (256 -> 4 KiB)");

typedef struct {
    uint32_t resolved_key;
    uint32_t file_size;
    uint64_t fp;
    char     path[96];
    char     name[64];
} WdP2fItem;

typedef struct {
    uint32_t        mount_gen;
    uint8_t         mount_init;
    uint8_t         cand_stable_polls;
    uint8_t         last_seen_matched;
    uint8_t         pad0;
    uint32_t        cand_key;
    uint32_t        cand_size;
    uint32_t        last_seen_key;
    uint32_t        pad1;
    uint64_t        cand_first_ms;
    /* Volatile 256-entry circular dedup ring (4,096 B) */
    WdP2fDedupEntry dedup[WD_P2F_DEDUP_CAP];
    uint32_t        dedup_head;
    uint32_t        dedup_count;
    /* 16-entry FIFO burst pending queue (2,816 B) */
    WdP2fItem       queue[WD_P2F_QUEUE_CAP];
    uint32_t        q_head;
    uint32_t        q_tail;
    uint32_t        q_count;
    /* R257 M-2: In-flight popped item (prevents re-enqueue while streaming WITHOUT
     * prematurely committing to dedup ring before WD_STATE_DONE!) */
    uint64_t        inflight_fp;
    uint32_t        inflight_key;
    uint8_t         has_inflight;
    uint8_t         pad2[3];
    /* Telemetry counters */
    uint32_t        enqueued_total;
    uint32_t        sent_total;
    uint32_t        dedup_hits;
    uint32_t        overflow_drops;
    uint32_t        busy_defers;
} WdP2fEngine;

static inline uint64_t wd_p2f_fingerprint(uint32_t mount_gen, uint32_t resolved_key,
                                          uint64_t file_size) {
    uint64_t h = ((uint64_t)(mount_gen & 0xFFFFu) << 48) ^
                 ((uint64_t)resolved_key << 16) ^
                 (file_size & 0xFFFFFFFFull) ^
                 ((file_size >> 32) * 0x9E3779B97F4A7C15ull);
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ull;
    h ^= h >> 27;
    h *= 0x94d049bb133111ebull;
    h ^= h >> 31;
    return h ? h : 1ull;
}

static inline void wd_p2f_clear_debounce(WdP2fEngine *e) {
    if (!e) return;
    e->cand_key = 0u;
    e->cand_size = 0u;
    e->cand_first_ms = 0u;
    e->cand_stable_polls = 0u;
}

static inline void wd_p2f_clear_queue(WdP2fEngine *e) {
    if (!e) return;
    e->q_head = 0u;
    e->q_tail = 0u;
    e->q_count = 0u;
    e->inflight_fp = 0u;
    e->inflight_key = 0u;
    e->has_inflight = 0u;
    wd_p2f_clear_debounce(e);
    e->last_seen_key = 0u;
    e->last_seen_matched = 0u;
}

/* R257 M-1: Clear stale queue & debounce when user toggles P2F OFF. Returns true if cleared. */
static inline bool wd_p2f_handle_mode_off(WdP2fEngine *e) {
    if (!e) return false;
    if (e->q_count == 0u && e->cand_key == 0u && e->cand_stable_polls == 0u && !e->has_inflight) {
        return false;
    }
    wd_p2f_clear_queue(e);
    return true;
}

/* R257 M-3: Single-source standby/card/stop gate for P2F polling and dispatch. */
static inline bool wd_p2f_can_dispatch(bool runtime_alive, bool card_ok,
                                       uint32_t stop_req, uint32_t standby_w6a8,
                                       uint32_t p2f_mode) {
    return runtime_alive && card_ok && (stop_req == 0u) &&
           (standby_w6a8 == 0u) && (p2f_mode != WD_P2F_OFF);
}

/* R257 L-2: Monotonic 32-bit P2F live-feed sequence (never 0, never collides at 256/257). */
static inline uint32_t wd_p2f_next_seq(uint32_t cur) {
    uint32_t next = cur + 1u;
    return next ? next : 1u;
}

static inline void wd_p2f_reset_all(WdP2fEngine *e, uint32_t mount_gen) {
    if (!e) return;
    for (size_t i = 0; i < sizeof(*e); i++) ((uint8_t *)e)[i] = 0u;
    e->mount_gen = mount_gen;
    e->mount_init = 1u;
}

static inline void wd_p2f_sync_mount(WdP2fEngine *e, uint32_t mount_gen) {
    if (!e) return;
    if (!e->mount_init || e->mount_gen != mount_gen) {
        /* Card mounted/swapped/unmounted: wipe volatile dedup ring + pending queue cleanly. */
        uint32_t saved_sent = e->sent_total;
        uint32_t saved_dedup = e->dedup_hits;
        uint32_t saved_drops = e->overflow_drops;
        uint32_t saved_defers = e->busy_defers;
        wd_p2f_reset_all(e, mount_gen);
        e->sent_total = saved_sent;
        e->dedup_hits = saved_dedup;
        e->overflow_drops = saved_drops;
        e->busy_defers = saved_defers;
    }
}

static inline bool wd_p2f_matches_predicate(uint32_t mode, const WdP2fMeta *m) {
    if (!m) return false;
    if (mode == WD_P2F_PROTECT) {
        return m->protected_bit;
    }
    if (mode == WD_P2F_PROTECT_OR_STAR) {
        /* Reject candidate (rating == -1 / 0xFF) and unrated (0) MUST NOT trigger! */
        bool star_ok = m->has_rating && (m->rating >= 1) && (m->rating <= 5);
        return m->protected_bit || star_ok;
    }
    return false;
}

static inline bool wd_p2f_is_deduped(const WdP2fEngine *e, uint64_t fp,
                                     uint32_t resolved_key, uint32_t file_size_lo) {
    if (!e || fp == 0u) return false;
    uint32_t n = e->dedup_count > WD_P2F_DEDUP_CAP ? WD_P2F_DEDUP_CAP : e->dedup_count;
    for (uint32_t i = 0; i < n; i++) {
        const WdP2fDedupEntry *d = &e->dedup[i];
        if (d->fp == fp && d->resolved_key == resolved_key && d->file_size_lo == file_size_lo) {
            return true;
        }
    }
    return false;
}

static inline bool wd_p2f_in_queue(const WdP2fEngine *e, uint64_t fp, uint32_t resolved_key) {
    if (!e || fp == 0u) return false;
    uint32_t cnt = e->q_count > WD_P2F_QUEUE_CAP ? WD_P2F_QUEUE_CAP : e->q_count;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t idx = (e->q_head + i) % WD_P2F_QUEUE_CAP;
        if (e->queue[idx].fp == fp && e->queue[idx].resolved_key == resolved_key) {
            return true;
        }
    }
    return false;
}

static inline bool wd_p2f_is_inflight(const WdP2fEngine *e, uint64_t fp, uint32_t resolved_key) {
    return e && e->has_inflight && fp != 0u &&
           e->inflight_fp == fp && e->inflight_key == resolved_key;
}

static inline void wd_p2f_record_dedup(WdP2fEngine *e, uint64_t fp,
                                       uint32_t resolved_key, uint32_t file_size_lo) {
    if (!e || fp == 0u) return;
    e->dedup[e->dedup_head].fp = fp;
    e->dedup[e->dedup_head].resolved_key = resolved_key;
    e->dedup[e->dedup_head].file_size_lo = file_size_lo;
    e->dedup_head = (e->dedup_head + 1u) % WD_P2F_DEDUP_CAP;
    if (e->dedup_count < WD_P2F_DEDUP_CAP) e->dedup_count++;
}

static inline bool wd_p2f_pop(WdP2fEngine *e, WdP2fItem *out) {
    if (!e || !out || e->q_count == 0u) return false;
    *out = e->queue[e->q_head];
    e->q_head = (e->q_head + 1u) % WD_P2F_QUEUE_CAP;
    e->q_count--;
    e->inflight_fp = out->fp;
    e->inflight_key = out->resolved_key;
    e->has_inflight = 1u;
    return true;
}

/* R257 M-2: Commit item to volatile dedup ring and increment sent_total ONLY AFTER
 * transfer genuinely succeeded (WD_STATE_DONE)! */
static inline void wd_p2f_commit_sent(WdP2fEngine *e, const WdP2fItem *item) {
    if (!e || !item) return;
    e->inflight_fp = 0u;
    e->inflight_key = 0u;
    e->has_inflight = 0u;
    wd_p2f_record_dedup(e, item->fp, item->resolved_key, item->file_size);
    e->sent_total++;
}

/* R257 M-2: Release in-flight marker WITHOUT recording dedup or incrementing sent_total
 * (used on WD_STATE_NO_WIFI or transfer error so the photo remains re-sendable!). */
static inline void wd_p2f_abort_inflight(WdP2fEngine *e) {
    if (!e) return;
    e->inflight_fp = 0u;
    e->inflight_key = 0u;
    e->has_inflight = 0u;
}

static inline bool wd_p2f_has_pending_debounce(const WdP2fEngine *e) {
    return e && e->cand_key != 0u && e->cand_stable_polls > 0u;
}

/* Single non-blocking read-only poll step.
 * Enforces:
 *   1. mode != OFF
 *   2. mount_gen synchronization (resets dedup ring + queue on card change)
 *   3. vol_ready (wd_pb_vol_guard) BEFORE any resolve_photo or query_meta call
 *   4. busy deferral (resets stability counter until !busy)
 *   5. 2 consecutive stable non-busy polls spanning >= 300 ms debounce
 *   6. 256-entry volatile RAM dedup ring (count dedup_hits once per trigger transition)
 *   7. 16-entry FIFO queue with drop-newest overflow protection (never corrupts dedup ring)
 */
static inline enum wd_p2f_poll_res wd_p2f_poll_step(WdP2fEngine *e,
                                                    const WdP2fOps *ops,
                                                    void *ctx,
                                                    uint32_t mode,
                                                    bool prefer_raw,
                                                    uint32_t mount_gen,
                                                    uint64_t now_ms) {
    if (!e || !ops || mode == WD_P2F_OFF) return WD_P2F_RES_IDLE;
    wd_p2f_sync_mount(e, mount_gen);

    uint32_t raw_key = ops->read_live_key ? ops->read_live_key(ctx) : 0u;
    if (raw_key == 0u) {
        wd_p2f_clear_debounce(e);
        e->last_seen_key = 0u;
        e->last_seen_matched = 0u;
        return WD_P2F_RES_NO_KEY;
    }

    /* CRITICAL R246 C-2 + R256 safety gate: check volume pointer & boot-slot BEFORE any
     * firmware lookup (0x40875EB4 / 0x40875C34 / 0x4088060C / 0x40880BA0 / 0x4087758C)! */
    if (ops->vol_ready && !ops->vol_ready(ctx, raw_key)) {
        wd_p2f_clear_debounce(e);
        return WD_P2F_RES_VOL_REJECT;
    }

    WdPbResolved pb;
    if (!ops->resolve_photo || !ops->resolve_photo(ctx, raw_key, prefer_raw, &pb) ||
        pb.key == 0u || pb.file_size == 0u || pb.file_size > 0x7FFFFFFFull) {
        wd_p2f_clear_debounce(e);
        return WD_P2F_RES_RESOLVE_ERR;
    }

    WdP2fMeta meta;
    meta.busy = true;
    meta.protected_bit = false;
    meta.has_rating = false;
    meta.rating = 0;
    if (!ops->query_meta || !ops->query_meta(ctx, raw_key, pb.key, &meta)) {
        wd_p2f_clear_debounce(e);
        return WD_P2F_RES_RESOLVE_ERR;
    }

    if (meta.busy) {
        /* Nikon is actively writing FAT Protect attribute or XMP Rating: defer cleanly! */
        wd_p2f_clear_debounce(e);
        e->busy_defers++;
        return WD_P2F_RES_BUSY_DEFER;
    }

    if (!wd_p2f_matches_predicate(mode, &meta)) {
        wd_p2f_clear_debounce(e);
        e->last_seen_key = pb.key;
        e->last_seen_matched = 0u;
        return WD_P2F_RES_NO_MATCH;
    }

    uint32_t fsz32 = (uint32_t)pb.file_size;
    uint64_t fp = wd_p2f_fingerprint(mount_gen, pb.key, pb.file_size);

    /* Duplicate check against 256-entry volatile dedup ring, pending FIFO queue, and active in-flight item */
    if (wd_p2f_is_deduped(e, fp, pb.key, fsz32) ||
        wd_p2f_in_queue(e, fp, pb.key) ||
        wd_p2f_is_inflight(e, fp, pb.key)) {
        wd_p2f_clear_debounce(e);
        if (e->last_seen_key != pb.key || !e->last_seen_matched) {
            e->dedup_hits++;
        }
        e->last_seen_key = pb.key;
        e->last_seen_matched = 1u;
        return WD_P2F_RES_DEDUP;
    }

    /* 300 ms debounce: require >= 2 consecutive stable non-busy polls on identical (key, size) */
    if (e->cand_key != pb.key || e->cand_size != fsz32 || e->cand_stable_polls == 0u) {
        e->cand_key = pb.key;
        e->cand_size = fsz32;
        e->cand_first_ms = now_ms;
        e->cand_stable_polls = 1u;
        return WD_P2F_RES_DEBOUNCING;
    }

    if (e->cand_stable_polls < 255u) e->cand_stable_polls++;
    if (now_ms < e->cand_first_ms || (now_ms - e->cand_first_ms) < WD_P2F_DEBOUNCE_MS) {
        return WD_P2F_RES_DEBOUNCING;
    }

    /* Debounce satisfied! Enqueue into 16-entry FIFO (drop-newest cleanly on overflow). */
    wd_p2f_clear_debounce(e);
    if (e->q_count >= WD_P2F_QUEUE_CAP) {
        e->overflow_drops++;
        return WD_P2F_RES_OVERFLOW;
    }

    WdP2fItem *slot = &e->queue[e->q_tail];
    slot->resolved_key = pb.key;
    slot->file_size = fsz32;
    slot->fp = fp;
    for (size_t i = 0; i < sizeof(slot->path); i++) slot->path[i] = pb.path[i];
    for (size_t i = 0; i < sizeof(slot->name); i++) slot->name[i] = pb.name[i];
    slot->path[sizeof(slot->path) - 1u] = '\0';
    slot->name[sizeof(slot->name) - 1u] = '\0';

    e->q_tail = (e->q_tail + 1u) % WD_P2F_QUEUE_CAP;
    e->q_count++;
    e->enqueued_total++;
    /* R257 M-2: Do NOT call wd_p2f_record_dedup() here! Only commit to dedup ring in
     * wd_p2f_commit_sent() after transfer genuinely succeeds (WD_STATE_DONE). */
    e->last_seen_key = pb.key;
    e->last_seen_matched = 1u;
    return WD_P2F_RES_ENQUEUED;
}

#endif /* WD_P2F_H */
