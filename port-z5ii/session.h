#ifndef Z5_SESSION_H
#define Z5_SESSION_H
#include "fenestra_module.h"
typedef struct {
    uint32_t stage, status, returns, interrupted, sequence, last_op, last_sub, last_reply;
    uint32_t ui_count, app_phase, file_opens, absent, closes, task_id, faults, checks;
    uint32_t context_errors, result, entries, exits, spsr, open_status;
    uint64_t base, esr, elr, far;
    struct {uint32_t operation, sub, sub2, result;} requests[24];
    uint32_t path_mask, log_class;
} SessionTrace;
_Static_assert(sizeof(SessionTrace) == 512, "QMP session trace offsets");
FxResult z5_run(unsigned index, uint32_t length, uint32_t caps, const uint8_t *pin,
                const FxModule *module, int short_name, volatile SessionTrace *trace);
#ifdef Z5_M1
int z5_aborted(void);
void z5_trace_epoch(uint32_t delta);
#endif
#endif
