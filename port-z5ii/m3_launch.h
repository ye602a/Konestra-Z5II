// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* The loader is the only writer. Pool 0 is shared, so a tail delta is
 * evidence, never a license to rewind a global allocator or free a task. */
typedef struct {
    uint32_t heap_before,heap_after,bytes,tables,returned,retained;
} M3Launch;
M3Launch m3_launch[Z5_MODULES];

static void m3_rollback(Worker *w,M3Launch *log) {
    if (!w->allocation) return;
    if (w->task.id>0 || atomic_load(&w->entered)) {
        log->retained=log->bytes;
        return;
    }
    void *block=w->allocation;
    if (w->session) {
        (void)fx_port_session_close(w->session);
        /* Retire the private session magic before this block can be reused. */
        memset(block,0,log->bytes);
    }
    w->session=NULL;
    w->allocation=NULL;
    w->buf=(FxPortSessionBuffers){0};
    w->task.stack=0;
    w->task.stack_bytes=0;
    ((void (*)(void *))(uintptr_t)Z5_FREE)(block);
    log->returned=log->bytes;
    log->heap_after=z5_pool_remaining();
}
