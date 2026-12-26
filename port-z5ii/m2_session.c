// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "fenestra_exec.h"

/* C 1.20 General pool, 39-bit VA. Core, Port and the complete session
 * each occupy <2 MiB in one shared 1 GiB region: one root, one directory,
 * at most two leaves per range. The SDK checks capacity on every map and
 * rejects other placements that exceed this budget. Keep both independent
 * views, every stack guard and all SDK permission checks. */
static FxResult compact_layout(uint32_t metadata,uint32_t package,uint32_t image,
                               uint32_t exchange,uint32_t extra,FxModuleStacks stacks,
                               FxExecLayout *p) {
    FxResult r=fx_exec_layout_stacks(metadata,package,image,exchange,extra,stacks,p);
    if (r!=FX_OK) return r;
    enum { TABLES=8 };
    if (p->tables<TABLES || p->bytes>=2097152 || p->file || p->package) return FX_BUDGET;
    uint32_t cut=(p->tables-TABLES)*FX_EXEC_PAGE;
    p->tables=TABLES;
    p->user_tables-=cut;
    cut*=2;
    p->native_stack-=cut;
    p->api-=cut;
    p->exchange-=cut;
    p->extra-=cut;
    p->user_stack-=cut;
    p->expected-=cut;
    p->staging-=cut;
    p->image-=cut;
    p->bytes-=cut;
    return FX_OK;
}

/* Both the allocation plan and the initialization pass use the same layout. */
#define fx_exec_layout_stacks compact_layout
#include "platform/common/port_module_session.c"
