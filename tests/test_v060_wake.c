// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Host and C120 Unicorn fixture. The park loop and route publisher are the
 * actual SD implementation. Only scheduling, hardware and services are fakes. */
#include <stdatomic.h>
#include <stdint.h>
#include <stdbool.h>
#define Z5_V060 1
#ifdef R4A_P0
#define V050_PUBLISH_OWNER
#endif
#include "../port-z5ii/v050/wd_scan.h"
#include "../port-z5ii/v050/publish.h"
#include "../port-z5ii/v060/wolf_lv.h"
#ifdef R4A_P0
#define W(n) ((_Atomic uint32_t *)(uintptr_t)(0x401ff000u+(n)))
#define PTR(n) ((_Atomic uintptr_t *)(uintptr_t)(0x401ff000u+(n)))
#else
static _Atomic uint32_t words[512];
static _Atomic uintptr_t slots[256];
#define W(n) (&words[(n)/4])
#define PTR(n) (&slots[(n)/8])
#endif
#define z5_compare32 atomic_compare_exchange_strong
#define z5_add atomic_fetch_add
enum {FX_OK, M3_SAFE=1, M3_PENDING=2, M5_RX5=5};
static _Atomic uint32_t settings,format_requested;
static struct { _Atomic unsigned stop,live,recovered,wakes; unsigned language,angle; } slim;
static struct { unsigned active,request,revoked,result; } zsp_log;
static struct { struct { unsigned epoch; struct {unsigned hs;} diag; } m; } owner;
static __typeof__(owner) *af_owner=&owner;
#define M5_LOAD(x) (x)
static unsigned M5_READY,M5_RESET,af_options=3;
static unsigned scenario,delays,pauses,icons,changes;
static bool draining_settings,lost;
static int guard;
#ifdef R4A_P0
#define test_producer (*(volatile uint8_t *)0xa03d34711ull)
#else
static uint8_t test_producer;
#endif
static bool owner_live(void) { return !lost && !(atomic_load(W(4))&4); }
#ifndef R4A_P0
static bool v050_closed(void) { return !owner_live() || atomic_load(W(0x6a8)); }
#endif
static bool v050_running(void) { return !v050_closed() && !slim.stop; }
static bool ticket(void) { return v050_running() && !test_producer && !(settings&M3_SAFE); }
static bool z5_cancelled(int g) { return g!=0; }
static bool usable(int g) { return !g && owner_live() && (scenario!=10 || delays>=8); }
static bool v050_producer_paused(void) { return test_producer!=0; }
static void v060_pause_standby(void) { pauses++; }
static void wd_pause_standby(void) {}
static void settings_tick(void) {}
static bool v050_window(_Atomic unsigned *p,uint64_t t,uint64_t *s,bool ok,bool force) {
    (void)p; (void)t; (void)s; (void)ok; (void)force;
    return false;
}
static uint64_t now_ms(void) { return delays*100u; }
static bool fk_boot_ready(void) { return true; }
static bool m5_open(unsigned epoch) { return epoch!=0; }
static unsigned af_change(unsigned slot,unsigned options) {
    if (ticket() && slot==2 && options==3) changes++;
    return 0;
}
static void af_refresh_icons(void) { icons++; }
static void v050_format(void) {}
static void v050_format_mbr(void) {}
static void v050_language(void) {}
static void v050_copy(void) {}
static void ux_route(void) {}
static void text(void) {}
#ifndef R4A_P0
bool v050_arm(_Atomic uintptr_t *p,uintptr_t fn) {
    uintptr_t zero=0;
    return !v050_closed() && atomic_compare_exchange_strong(p,&zero,fn);
}
#endif
static bool v060_arm_slot(_Atomic uintptr_t *slot,uintptr_t fn);
static bool v060_rearm_after_wake(void) {
    return v060_arm_slot(PTR(0x7b0),1234) && v060_arm_slot(PTR(0x7e8),5678);
}
static unsigned v050_rearm_menu(void) {
    if (scenario==8) atomic_store(W(4),4);
    return v050_arm(PTR(0x680),(uintptr_t)text);
}
static int fx_port_task_delay_ticks(unsigned delay) {
    if (delay!=10 || atomic_load(PTR(0x680)) || atomic_load(PTR(V051_ROUTE)) || ++delays>24)
        return -1;
    if (delays==2) {
        if (scenario==1) atomic_store(W(4),4);
        else if (scenario==2) lost=true;
        else if (scenario==3) atomic_store(W(0x6a8),2);
        else if (scenario==4) slim.stop=1;
        else if (scenario==11) atomic_store(W(V050_RMW_FAULT),1);
        /* Inject the native wake event. This is not an SD write. */
        else { test_producer=0; atomic_store(W(0x6cc),0); }
    }
    if (scenario==7 && delays==3) atomic_store(W(4),4);
    return 0;
}
#include "../port-z5ii/v050/standby.inc"

unsigned wake_trial(unsigned mode) {
    for (unsigned i=0;i<512;i++) *W(i*4)=0;
    for (unsigned i=0;i<256;i++) *PTR(i*8)=0;
    scenario=mode;
    delays=pauses=icons=changes=0;
    lost=v060_recheck_af=false;
    settings=mode==6 ? M3_SAFE:0;
    slim.stop=slim.wakes=0; slim.language=slim.live=1;
    owner.m.epoch=M5_READY=1; owner.m.diag.hs=M5_RX5; zsp_log.active=2;
#ifndef R4A_P0
    test_producer=mode!=12;
#endif
    *W(0x6a8)=mode==5?0:1;
    *W(0x6cc)=mode==5?0:1;
    *PTR(0x680)=(uintptr_t)text;
    *PTR(V051_ROUTE)=(uintptr_t)ux_route;
    *PTR(0x7b0)=1234;
    *PTR(0x7e8)=mode==9?9999:5678;
    uint64_t since=0;
    bool wake=v050_wait_wake(&since);
    if (pauses!=1 || delays<2 || delays>20) return 1;
    if (mode==0 || mode==5 || mode==6 || mode==10 || mode==12) {
        if (!wake || !slim.wakes || *W(0x6a8) || *PTR(0x680)!=(uintptr_t)text ||
            *PTR(V051_ROUTE)!=(uintptr_t)ux_route || !*PTR(0x6b0) || !*PTR(0x748) ||
            !*PTR(0x6b8) || !*PTR(V050_VIDEO) || (mode==5 && delays<15)) return 2;
        if (mode==10 && delays<9) return 5;
        M5_READY=0;
        v060_resume_af();
        if (changes) return 6;
        M5_READY=1;
        v060_resume_af();
        v060_resume_af();
        if (icons!=(mode!=6) || changes!=(mode!=6 && mode!=12)) return 3;
    } else if (wake || slim.wakes || *PTR(0x680) || icons || changes ||
               (mode==9 && *PTR(0x7e8)!=9999)) return 4;
    return 0;
}

#ifdef R4A_P0
#include "../port-z5ii/v060/longexp_z5ii_bridge.c"
static bool available(uintptr_t p) { return p>=0xa162d4000ull && p<0xa162d5000ull; }
unsigned wolf_trial(void) { return wolf_lv_request(available); }
static bool clear(const LeZ5iiLiveState *live,const LeZ5iiClear *cmd) {
    if (!le_z5ii_target_ready(live)) return false;
    le_z5ii_native_clear(cmd);
    return true;
}
unsigned clear_trial(void) {
    static LeZ5iiBridge bridge;
    LeZ5iiLiveState live={.display_on=1,.vg_active=1,.vg_ctx=0xa162d5000ull,.surface_id=7};
    bridge.dirty_ctx=live.vg_ctx;
    bridge.dirty_surface=live.surface_id;
    bridge.screen_dirty=1;
    bridge.clears_emitted=0;
    bridge.ops.vg_clear=clear;
    erase_osd(&bridge,&live);
    return bridge.clears_emitted;
}
#else
#include <assert.h>
#include <stdio.h>
static WolfWidget widget[3];
static bool available(uintptr_t p) {
    return p>=(uintptr_t)widget && p<(uintptr_t)(widget+3);
}
static unsigned marked;
static void mark(uintptr_t p,unsigned on) {
    assert(available(p) && on==1);
    marked|=1u<<((WolfWidget *)p-widget);
}
int main(void) {
    for (unsigned i=0;i<13;i++) assert(wake_trial(i)==0);
    WolfEntry group[6]={0};
    assert(!wolf_lv_dirty(group,available,mark));
    group[2].widget=(uintptr_t)&widget[0];
    group[3].widget=(uintptr_t)&widget[1];
    widget[0].type=widget[1].type=1;
    widget[0].icon=0x16a0;
    widget[1].icon=0x169f;
    widget[1].parent=(uintptr_t)&widget[2];
    assert(!wolf_lv_dirty(group,available,mark));
    group[2].visible=group[3].visible=1;
    assert(wolf_lv_dirty(group,available,mark) && marked==7);
    widget[0].type=2; widget[1].icon=0x1693;
    assert(!wolf_lv_dirty(group,available,mark));
    puts("PASS 13 standby scenarios, 4 LiveView widget cases");
}
#endif
