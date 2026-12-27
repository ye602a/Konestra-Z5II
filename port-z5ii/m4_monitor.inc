// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* The same supervisor performs settings, VNVM and M4 work. All other
 * card clients take the outer exclusion before the VFS lock. Drop the
 * VFS lock before closing admission, retain exclusion through readback. */
#include "m4.h"
static bool (*native_take)(void *);
static void (*native_drop)(void *);
static int32_t exclusion;
static bool file_locked;
static _Atomic unsigned model_seq, model_words[7];
static bool take_card(void *p) {
    if (p!=io.card_lock) return native_take(p);
    if (!native_take(&exclusion)) return false;
    if (native_take(p)) return true;
    native_drop(&exclusion);
    return false;
}
static void drop_card(void *p) {
    native_drop(p);
    if (p==io.card_lock) native_drop(&exclusion);
}
static void no_io(void) {
    if (file_locked) {
        native_drop(io.card_lock);
        file_locked=false;
    }
}
static void *budget(unsigned n,unsigned pool) {
    void *p=z5_general(n,pool);
    if (p) atomic_store(W(0x7d4),z5_pool_remaining());
    if (p && z5_pool_remaining()<(z5_vnvm_active() ? Z5_VNVM_FLOOR : Z5_FLOOR)) {
        release(NULL,p);
        return NULL;
    }
    return p;
}
M4Status m4_status(void) {
    for (unsigned attempt=0;attempt<2;attempt++) {
        unsigned s=atomic_load(&model_seq);
        M4Status m={atomic_load(model_words),atomic_load(model_words+1),atomic_load(model_words+2),
                    atomic_load(model_words+3),atomic_load(model_words+4),atomic_load(model_words+5),
                    atomic_load(model_words+6)};
        if (!(s&1) && s==atomic_load(&model_seq)) return m;
    }
    return (M4Status){.state=3};
}
static unsigned monitor754(bool stop) {
    if (atomic_load(W(0x758))!=1) return 0;
    bool first=!stop && !atomic_load(W(0x7cc));
    if (!stop) {
        if (atomic_load(W(0x6d8)) || !io.lock(io.card_lock)) return 0;
        file_locked=true;
        if (first) {
            atomic_store(W(0x774),UINT32_MAX);
            atomic_store(W(0x760),z5_pool_remaining());
            atomic_store(W(0x7c4),allow754() ? 1 : 2);
        }
    }
    M4Inputs input={alias,budget,no_io,atomic_load(W(0x6c8)),(unsigned)(z5_drive-'A'),stop
#ifdef Z5_M5A
        ,M5_BUILD
#endif
    };
    M4Status m={0};
    unsigned pending=FN(0x401d0000,unsigned (*)(const M4Inputs *,M4Status *))(&input,&m);
    if (first) {
        if (m.state==1 && !m.error && file_locked)
            pending=FN(0x401d0000,unsigned (*)(const M4Inputs *,M4Status *))(&input,&m);
        atomic_store(W(0x768),z5_pool_remaining());
        atomic_store(W(0x76c),m.state);
        atomic_store(W(0x770),m.error);
    }
    if (!stop) {
        no_io();
        native_drop(&exclusion);
    }
#ifdef Z5_M5A
    m5_icons(!stop);
#endif
    atomic_fetch_add(&model_seq,1);
    unsigned words[]={m.state,m.crc,m.blocked,m.pending,m.rollback,m.error,m.flags};
    for (unsigned i=0;i<7;++i) atomic_store(model_words+i,words[i]);
    atomic_fetch_add(&model_seq,1);
    return pending;
}
