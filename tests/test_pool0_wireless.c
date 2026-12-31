// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "v050/pool0_arbiter.h"

typedef struct {
    unsigned remaining;
    unsigned allocs, frees;
    bool alive;
} MockPool;

static bool m_park(void *ctx) { (void)ctx; return false; }
static bool m_live(void *ctx, unsigned epoch) { return ((MockPool *)ctx)->alive && epoch == 7u; }
static unsigned m_rem(void *ctx) { return ((MockPool *)ctx)->remaining; }
static void *m_alloc(void *ctx, unsigned n) {
    MockPool *m = ctx;
    if (m->remaining < n) return NULL;
    m->remaining -= n;
    m->allocs++;
    return malloc(n);
}
static void m_free(void *ctx, void *p) {
    MockPool *m = ctx;
    m->remaining += P0_MODEL;
    m->frees++;
    free(p);
}

#ifndef Z5_V060
#define Z5_V060 1
#endif
#include "v050/kshm_proto.h"
#include "v050/wd_scan.h"

static struct {
    WdWmStatus status;
    char log[32];
    unsigned count;
    bool stop_after_rail, cancel, fail_on, stock_race;
} mock;
static void event(char tag) {
    assert(mock.count+1<sizeof mock.log);
    mock.log[mock.count++]=tag;
}
static WdWmStatus status(void) { return mock.status; }
static bool cancelled(void) { return mock.cancel; }
static void sleep_gate(bool hold) { event(hold ? '+' : '-'); }
static WdWmResult command(unsigned cmd, const void *req) {
    assert(!mock.status.busy && !mock.status.stopping);
    if (cmd==WD_WM_RAIL) {
        uint32_t off=*(const uint32_t *)req;
        assert(off==mock.status.rail && !mock.status.flags);
        event(off ? 'p' : 'P');
        mock.status.rail=!off;
        if (mock.stop_after_rail) mock.status.stopping=true;
    } else if (cmd==WD_WM_ON) {
        const uint8_t expected[40]={[1]=1,[4]=1,[16]=255,[17]=255,[18]=255,[19]=255,[20]=6};
        assert(mock.status.rail && !(mock.status.flags&2));
        assert(!memcmp(req,expected,sizeof expected));
        mock.status.flags|=2;
        if (mock.stock_race) return WD_WM_SKIPPED;
        event('W');
        if (mock.fail_on) return WD_WM_FAILED;
    } else {
        const uint8_t expected[]={0,1,0};
        assert(cmd==WD_WM_OFF && mock.status.rail && (mock.status.flags&2));
        assert(!memcmp(req,expected,sizeof expected));
        mock.status.flags&=~2u;
        event('w');
    }
    return WD_WM_OK;
}
static const WdWmOps wm={status,command,sleep_gate,cancelled};
static void wireless(void) {
    WdWifiCfg cfg;
    wd_wifi_cfg_init(&cfg);
    wd_ap_session_prefix(&cfg,0x146a);
    assert(!strcmp(cfg.ap_prefix,"Z5II-146A-"));
    strcpy(cfg.ap_prefix,"Custom-");
    wd_ap_session_prefix(&cfg,1);
    assert(!strcmp(cfg.ap_prefix,"Custom-"));
    WdWmLease lease={0};
    for (unsigned pass=0;pass<3;pass++) {
        assert(!mock.status.flags && !mock.status.rail && !lease.sleep);
        assert(wd_wm_begin(&lease,&wm,false,6)==2);
        assert(lease.sleep && lease.rail_owner && lease.radio_owner);
        assert(!wd_ap_ready(0,0,"","",""));
        assert(!wd_ap_ready(KSHM_WIFI_UP,0xc0a82a01,"Z5II-11","7K4M9P2R","107e989d"));
        assert(wd_ap_ready(KSHM_WIFI_UP,0xc0a82a01,"Z5II-11","9AB4F92L","107e989d"));
        mock.cancel=pass==1; /* DONE, user cancel, DONE */
        assert(wd_wm_end(&lease,&wm,true,wd_is_confirmed_exit_ack(8,KSHM_STAT_MAGIC,8,KSHM_STATE_EXITED),false));
        assert(wd_wm_end(&lease,&wm,false,false,false));
        assert(!strcmp(mock.log,"+PWwp-"));
        mock.cancel=false;
        mock.count=0;
    }
    memset(&mock,0,sizeof mock);
    assert(!wd_wm_begin(&lease,&wm,true,6)); /* NO_AUTOWIFI.FLG with radio down */
    assert(!mock.count);
    mock.status=(WdWmStatus){.rail=1,.flags=3};
    assert(wd_wm_begin(&lease,&wm,true,6)==1);
    assert(wd_wm_end(&lease,&wm,false,true,false));
    assert(!strcmp(mock.log,"+-") && mock.status.flags==3);
    for (unsigned existing=0;existing<=1;existing++) {
        memset(&mock,0,sizeof mock);
        mock.status.rail=mock.status.flags=existing;
        assert(wd_wm_begin(&lease,&wm,false,6)==2);
        mock.status.flags|=1; /* BT before or during transfer */
        assert(wd_wm_end(&lease,&wm,true,true,false));
        assert(!strcmp(mock.log,existing ? "+Ww-" : "+PWw-"));
        assert(mock.status.rail && mock.status.flags==1);
    }
    for (unsigned down=0;down<=1;down++) {
        memset(&mock,0,sizeof mock);
        assert(wd_wm_begin(&lease,&wm,false,6)==2);
        bool exit_ack=wd_is_confirmed_exit_ack(8,KSHM_STAT_MAGIC,down ? 7 : 8,KSHM_STATE_EXITED);
        assert(!wd_wm_end(&lease,&wm,down,exit_ack,false));
        assert(!strcmp(mock.log,"+PW-") && !lease.sleep);
    }
    memset(&mock,0,sizeof mock);
    mock.fail_on=true;
    assert(!wd_wm_begin(&lease,&wm,false,6) && lease.radio_owner);
    assert(wd_wm_end(&lease,&wm,true,true,false) && !strcmp(mock.log,"+PWwp-"));
    memset(&mock,0,sizeof mock);
    mock.stock_race=true;
    assert(!wd_wm_begin(&lease,&wm,false,6) && !lease.radio_owner);
    assert(wd_wm_end(&lease,&wm,true,true,false) && !strcmp(mock.log,"+P-"));
    assert(mock.status.flags==2 && mock.status.rail);
    memset(&mock,0,sizeof mock);
    mock.status.busy=true;
    assert(!wd_wm_begin(&lease,&wm,false,6) && !mock.count);
    for (unsigned after_rail=0;after_rail<=1;after_rail++) {
        memset(&mock,0,sizeof mock);
        mock.status.stopping=!after_rail;
        mock.stop_after_rail=after_rail;
        struct timespec t0,t1;
        timespec_get(&t0,TIME_UTC);
        assert(!wd_wm_begin(&lease,&wm,false,6));
        assert(wd_wm_end(&lease,&wm,false,false,true));
        timespec_get(&t1,TIME_UTC);
        long ns=(t1.tv_sec-t0.tv_sec)*1000000000L+t1.tv_nsec-t0.tv_nsec;
        assert(ns>=0 && ns<50000000L && !lease.sleep);
        assert(!strcmp(mock.log,after_rail ? "+P-" : ""));
        printf("Fast stop after rail=%u, host mock %ld ns\n",after_rail,ns);
    }
}

int main(void) {
    wireless();
    Pool0 p0 = {0};
    MockPool mp = {.remaining = P0_FLOOR + P0_MODEL + 1024u, .alive = true};
    Pool0Ops ops = {&mp, m_park, m_park, m_live, m_rem, m_alloc, m_free};

    /* 1. Wireless refused if Pool 0 would breach P0_FLOOR + P0_WIRELESS_BYTES + P0_RESERVE */
    assert(!pool0_wireless_begin(&p0, P0_FLOOR + P0_WIRELESS_BYTES));
    assert(atomic_load(&p0.owner) == P0_IDLE);

    /* 2. Wireless claim succeeds cleanly above floor, and blocks P0_SWAP & P0_SCAN! */
    assert(pool0_wireless_begin(&p0, mp.remaining));
    assert(atomic_load(&p0.owner) == P0_WIRELESS);
    assert(!pool0_wireless_begin(&p0, mp.remaining));          /* double claim rejected */
    assert(!pool0_idle_use(&p0, P0_SCAN));                     /* scan blocked */
    assert(pool0_begin(&p0, &ops, 7u) == NULL);                /* AF 1.59 MiB swap blocked! */
    assert(mp.allocs == 0u);
    assert(atomic_load(&p0.owner) == P0_WIRELESS);

    /* 3. Release Wireless -> P0_IDLE -> AF swap succeeds cleanly */
    assert(pool0_wireless_end(&p0));
    assert(atomic_load(&p0.owner) == P0_IDLE);
    void *blk = pool0_begin(&p0, &ops, 7u);
    assert(blk != NULL && atomic_load(&p0.owner) == P0_SWAP);
    assert(mp.remaining >= P0_FLOOR);

    /* 4. While AF swap holds P0_SWAP, Wireless claim MUST fail! */
    assert(!pool0_wireless_begin(&p0, mp.remaining + P0_MODEL));
    assert(!pool0_idle_use(&p0, P0_WIRELESS));
    assert(atomic_load(&p0.owner) == P0_SWAP);

    /* 5. Finish AF swap -> Wireless succeeds again */
    assert(pool0_end(&p0, &ops, blk));
    assert(atomic_load(&p0.owner) == P0_IDLE && mp.allocs == 1u && mp.frees == 1u);
    assert(pool0_wireless_begin(&p0, mp.remaining));
    assert(pool0_wireless_end(&p0));
    assert(atomic_load(&p0.owner) == P0_IDLE);

    printf("PASS test_pool0_wireless (P0_SWAP <-> P0_WIRELESS <-> P0_SCAN mutual exclusion + 7.50 MiB floor)\n");
    return 0;
}
