#ifndef ZSP_SWITCHER_H
#define ZSP_SWITCHER_H
#include "zsp_catalog.h"
#include <stdatomic.h>
#define ZSP_CLOSED (UINT64_C(1)<<63)
#define ZSP_ACTIVE (UINT64_C(1)<<62)
#define ZSP_EPOCH  (ZSP_ACTIVE-UINT64_C(65536))
#define ZSP_REFS   UINT64_C(65535)

enum zsp_phase {
    Z_CLOSE, Z_DRAIN, Z_STOP, Z_WRITE, Z_READBACK, Z_COLD, Z_ACK, Z_RESET, Z_PHASES
};
/* Required evidence bits, scoped to one attested device attempt. A new
   hardware attempt (including rollback) must never reuse its predecessor. */
enum zsp_proof {
    Z_ADMISSION=1u, Z_READY_ZERO=2u,
    Z_READERS=4u, Z_QUEUES=8u, Z_STABLE=16u, Z_NO_GAP=32u,
    Z_HALTED=64u, Z_RELOAD_BLOCKED=128u,
    Z_BOUNDS=256u, Z_VISIBLE=512u,
    Z_BODY_OK=1024u, Z_IMAGE_OK=2048u, Z_BINDINGS_OK=4096u,
    Z_ARGS_OK=8192u, Z_RESTARTED=16384u,
    Z_TX_RX=32768u, Z_FRESH_READY=65536u, Z_IDLE_AGAIN=131072u,
    Z_EYES_CLEAR=262144u, Z_RESULTS_CLEAR=524288u
};
struct zsp_proof_record { uint64_t attempt; uint32_t bits; };
uint32_t zsp_required(enum zsp_phase);
struct zsp_image {
    const struct zsp_info *info;
    const uint8_t *model, *rank, *flags201, *icons;
    unsigned slot, request;
};
struct zsp_engine {
    _Atomic uint64_t gate;
    _Atomic unsigned busy;
    uint8_t isolated; /* supervisor-owned diagnostics */
    struct zsp_info live;
    unsigned slot, bank;
    uint64_t owner, attempt;
};
/* A single coherent, acquire-loaded VFS/monitor snapshot. Each mask uses
   bit 0 for drive A and bit 1 for drive B. Pending/unknown is unsafe. */
struct zsp_media {
    uint64_t generation;
    uint8_t owner, present, mounted, safe, observe, format, fault, intent, low;
};
enum zsp_result zsp_media_guard(const struct zsp_media *, uint64_t ticket);
struct zsp_port {
    void *ctx;
    uint8_t m5;
    /* owner is a pinned, non-repeating token for both slots and the owner drive.
       Z_OK, Z_LOW, or any other value to revoke. Never perform VFS under CLOSED. */
    enum zsp_result (*guard)(void *, uint64_t owner);
    bool (*spare)(void *, unsigned bank); /* GUI released the old image */
    bool (*approve)(void *, const struct zsp_image *); /* trusted binding */
    /* NULL image requests ROM. The output cookie must come from the actual
       completion record, never a blind echo of the requested cookie. */
    bool (*step)(void *, enum zsp_phase, const struct zsp_image *, uint64_t attempt,
                 struct zsp_proof_record *);
    /* Conditional verified tmp/sync/replace. Check gate + owner again at replace. */
    bool (*save)(void *, const char *, const uint8_t *, uint64_t owner, uint64_t epoch);
};
struct zsp_job {
    struct zsp_work *work;
    struct zsp_fs *fs;
    const struct zsp_base *base;
    struct zsp_port *port;
    uint64_t owner;
    uint8_t replay; /* boot, no rewriting ACTIVE.CFG */
};
#define ZSP_CONTROL_BYTES (sizeof(struct zsp_work)+sizeof(struct zsp_catalog)+ \
    sizeof(struct zsp_engine)+sizeof(struct zsp_job)+sizeof(struct zsp_port)+ \
    sizeof(struct zsp_base)+sizeof(struct zsp_fs)+sizeof(struct zsp_choice)+ \
    sizeof(struct zsp_media))
_Static_assert(ZSP_CONTROL_BYTES+1792+63<=65536, "control, core stack and alignment");
void zsp_init(struct zsp_engine *);
void zsp_revoke(struct zsp_engine *); /* event side, no file/device IO */
bool zsp_enter(struct zsp_engine *, uint64_t *token); /* only successful entries hold refs */
void zsp_leave(struct zsp_engine *);
enum zsp_result zsp_service(struct zsp_engine *, struct zsp_port *);
enum zsp_result zsp_switch(struct zsp_engine *, struct zsp_job *, const struct zsp_choice *);
enum zsp_result zsp_boot_choice(struct zsp_fs *, const struct zsp_catalog *, bool peer_intent, struct zsp_choice *);
#endif
