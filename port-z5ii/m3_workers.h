// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* The boot gate admits a single loader. Size the table after both scans
 * and publish it before starting any module task. Even a finished module
 * keeps its own row, session, stack and page tables until teardown. */
#ifndef Z5_M3_WORKERS_H
#define Z5_M3_WORKERS_H
static Worker *workers;
static unsigned worker_count;
FxResult z5_workers_start(unsigned count) {
    _Static_assert(sizeof(Worker)==6896,"SD Worker layout");
    _Static_assert(sizeof(Worker)<=UINT32_MAX/Z5_MODULES,"worker allocation");
    _Static_assert(_Alignof(Worker)<=16,"General alignment");
    if (workers) return FX_BUSY;
    if (count>Z5_MODULES) return FX_BOUNDS;
    if (!count) return FX_OK;
    unsigned bytes=count*sizeof(Worker);
    Worker *table=z5_general(bytes,0);
    if (!table) return FX_BUDGET;
    memset(table,0,bytes);
    workers=table;
    worker_count=count;
    return FX_OK;
}

/* Called by the single loader after the final launch attempt. A positive
 * id pins the table even on resume failure, cancellation or dormancy. */
void z5_workers_release_unused(void) {
    for (unsigned i=0;i<worker_count;++i)
        if (workers[i].task.id>0 || atomic_load(&workers[i].entered)) return;
    Worker *unused=workers;
    workers=NULL;
    worker_count=0;
    if (unused) ((void (*)(void *))Z5_FREE)(unused);
}
#endif
