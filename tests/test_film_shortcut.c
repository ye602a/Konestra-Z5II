// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Exercise the actual controller, including CAS ownership, native pointer
 * fallback and queue-only edits. Mock only ROM calls, GUI storage and SD. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "v060/film_shortcut.h"

enum { M3_SAFE=2, P0_FLOOR=7864320, V060_LABEL_ROW=3027 };
static _Atomic uintptr_t table[36];
static uintptr_t original[10],primary[12],secondary[12],arena[3],widgets[2][FILM_WIDGETS][48];
static unsigned char used[64];
static unsigned slot,context,key=0xf3,state,pending;
static _Atomic unsigned film_enabled,film_draft,film_ready,film_commit,settings,em_writer,af_preview_refs;
static unsigned opened,closed,drawn,stock_keys,pools,labels,locked,free_space=9000000,ev_pokes;
static uintptr_t ev_handle=0x1234;
static bool running=true;
static struct { unsigned valid; } ux={1};
static struct { unsigned revoked; } zsp_log;
static struct { unsigned policy; } v60;
static struct { UxTable table; } em_stage;
static UxTable film_table;
static Emulora em={.count=10};
#define PC_ORIGINAL ((uintptr_t)original)
#define PC_TABLE table
#define PC_CURRENT slot
#define PC_CONTEXT context
#define PC_KEY key
#define PC_PRIMARY ((uintptr_t)primary)
#define PC_AUX ((uintptr_t)secondary)
#define PC_OBJECTS ((uintptr_t)arena)
#define UX_PC_STATE ((uintptr_t)&state)
#define UX_H(a) (*(uint16_t *)(a))
#define UX_U(a) (*(unsigned *)(a))
#define UX_Q(a) (*(uintptr_t *)(a))
#define UX_B(a) (*(uint8_t *)(a))
#define FN(a,type) ((type)stub(a))
#define z5_compare64(p,f,t) atomic_compare_exchange_strong(p,f,t)
static bool ticket(void) { return running && !zsp_log.revoked; }
static bool ux_live(void) { return running; }
static unsigned z5_pool_remaining(void) { return free_space; }
unsigned ux_mode(void) { return UX_LUT; }
unsigned ux_options(void) { return em.options; }
unsigned ux_pending(void) { return pending; }
bool ux_request(unsigned a) { assert(a==UX_ACT_FILM_SAVE && !pending); pending=a+1; return true; }
static bool m3_lock(bool write) { assert(!locked && write); return true; }
static void m3_unlock(bool write) { assert(write); }
static bool em_demand_load(unsigned i) { em_stage.table.control=i+4; return i<em.count; }
static void v60_gui_lock(void) { assert(!locked); locked=1; }
static void v60_gui_unlock(void) { assert(locked); locked=0; }
static uintptr_t stub(unsigned address);
#include "v060/film_shortcut.inc"

bool film_labels(unsigned d,unsigned row,const char *s) {
    if (d) { assert(s && row<FILM_ROWS); labels++; }
    return true;
}
static uintptr_t page(unsigned a,unsigned b) { assert(a==(slot==2 ? 5u:4u) && b==0x67a); return 9; }
static void change(uintptr_t *p) { assert(*p==9); }
static void create(void) { assert(!pools); pools=1; primary[3]=1; primary[9]=1; secondary[3]=2; secondary[9]=2; }
static void destroy(void) { assert(pools); pools=0; primary[3]=primary[9]=secondary[3]=secondary[9]=0; }
static uintptr_t widget(uintptr_t pool,unsigned group,unsigned i) {
    assert(!group && pool && pool<=2 && i<FILM_WIDGETS);
    return (uintptr_t)widgets[pool-1][i];
}
static void style(uintptr_t w,unsigned id,unsigned type) { assert(w && id && type); }
static void link(uintptr_t root,uintptr_t w) { (void)root; assert(w); }
static void construct(uintptr_t w) { assert(w); }
static void show(unsigned a,unsigned b) { assert(a==255 && b==1); }
static void leave(unsigned a,unsigned req) {
    assert(a==4 && req==(slot==33 ? 0x108000u:0x100000u));
    /* L-01: on FILM_APPLY, keep film_draft alive (minus FILM_OPEN) until ux_tick commits. */
    if (pending==UX_ACT_FILM_SAVE+1) assert(film_draft && !(film_draft&FILM_OPEN));
    else assert(!film_draft);
    pc_close();
}
static void stock_open(void) { opened++; }
static void stock_exit(void) { closed++; }
static void stock_key(unsigned e) { assert(e==2); stock_keys++; }
static void paint(void) { assert(pools); drawn++; }
static unsigned priority(unsigned e) { return e==0x12; }
static uintptr_t ev_get(void) { return (uintptr_t)&ev_handle; }
static void ev_set(uintptr_t h,unsigned bits) { assert(h==(uintptr_t)&ev_handle && bits==4); ev_pokes++; }
static void noop(void) {}
static uintptr_t stub(unsigned address) {
    switch (address) {
    case 0x404b6944: return (uintptr_t)stock_open;
    case 0x404b7610: return (uintptr_t)stock_exit;
    case 0x404b7854: return (uintptr_t)stock_key;
    case 0x40415210: return (uintptr_t)leave;
    case 0x403e6b9c: return (uintptr_t)ev_get;
    case 0x403e6c68: return (uintptr_t)ev_set;
    case 0x403e68ac: return (uintptr_t)page;
    case 0x403e6e0c: return (uintptr_t)change;
    case 0x403fd2e8: return (uintptr_t)show;
    case 0x404be724: return (uintptr_t)create;
    case 0x404bce4c: return (uintptr_t)destroy;
    case 0x403a280c: return (uintptr_t)widget;
    case 0x403fe724: return (uintptr_t)construct;
    case 0x403fd6f8: return (uintptr_t)link;
    case 0x403fe43c: case 0x403fe62c: return (uintptr_t)style;
    case 0x404bcd48: return (uintptr_t)paint;
    case 0x404adcb4: return (uintptr_t)priority;
    case 0x403ee718: case 0x40394888: case 0x403b88b8: case 0x40483b34:
    case 0x40487750: case 0x40434a70: case 0x40424404: case 0x4048750c:
    case 0x4041ff0c: return (uintptr_t)noop;
    default: assert(!"unexpected call (including Nikon PC writers)"); return 0;
    }
}
int main(void) {
    memcpy(original,pc_native,sizeof original);
    table[2]=table[33]=PC_ORIGINAL;
    arena[0]=sizeof used;
    arena[2]=(uintptr_t)used;
    for (slot=2;slot<=33;slot+=31) {
        film_enabled=0;
        pc_tick();
        assert(!film_ui.armed && table[slot]==PC_ORIGINAL);
        film_enabled=1;
        pc_tick();
        assert(film_ui.armed && table[slot]==(uintptr_t)pc_proxy);
        unsigned before=opened;
        settings=M3_SAFE;
        pc_open(); pc_event(2); pc_close();
        assert(opened==before+1 && stock_keys==opened && closed==opened);
        pc_tick();
        assert(!film_ui.armed && table[slot]==PC_ORIGINAL);
        settings=0;
        pc_tick();
        free_space=P0_FLOOR;
        pc_open(); pc_event(2); pc_close();
        free_space=9000000;
        assert(opened==before+2 && !pools);
        unsigned dismiss[]={0x14,0x15,0x1d,0x20,0x12};
        for (unsigned i=0;i<sizeof dismiss/sizeof *dismiss;i++) {
            pc_open(); pc_open();
            assert(film_ui.slot==slot && pools && !film_ui.row);
            pc_event(3); pc_tick();
            assert(em_unpack(film_draft).index==9 && film_ready==10 && film_table.control==13);
            pc_event(5); pc_event(2);
            assert(!(film_draft&FILM_ON));
            pc_event(5); pc_event(2);
            assert(em_unpack(film_draft).step==1);
            pc_event(5); pc_event(2);
            assert(em_unpack(film_draft).tone==1);
            pc_event(5); pc_event(3);
            assert(em_warmth(em_unpack(film_draft).warmth)==-1);
            pc_event(5); pc_event(3);
            assert(film_policy(film_draft)==2 && em_unpack(film_draft).bind);
            pc_event(dismiss[i]);
            assert(!film_ui.slot && !pools && !film_draft && !pending && !em.options);
        }
        pc_open(); pc_event(4); pc_event(0x1c);
        pc_event(2); pc_close();
        assert(opened==before+3 && closed==opened && stock_keys==opened && !pending);
        pc_open(); pc_event(2); pc_event(0x1c);
        assert((film_draft && !(film_draft&FILM_OPEN)) && !pools && pending==UX_ACT_FILM_SAVE+1 && (film_commit&31)==1);
        film_draft=0;
        pending=0;
        pc_open(); ev_pokes=0; running=false; pc_tick();
        assert(ev_pokes==1 && pools==1 && !film_ui.armed);
        pc_refresh();
        assert(!pools && !film_ui.armed && !film_ui.slot && table[2]==PC_ORIGINAL && table[33]==PC_ORIGINAL);
        running=true; pc_tick(); pc_open(); ev_pokes=0; zsp_log.revoked=1; pc_tick();
        assert(ev_pokes==1 && pools==1 && !film_ui.armed);
        pc_refresh();
        assert(!pools && !film_ui.armed && !film_ui.slot && !film_draft && table[slot]==PC_ORIGINAL);
        zsp_log.revoked=0;
    }
    table[33]=7;
    pc_tick();
    assert(table[33]==7 && table[2]==PC_ORIGINAL && !film_ui.armed);
    /* H-04: force-close terminal shutdown restores PC_TABLE and clears slot. */
    table[33]=PC_ORIGINAL;
    slot=2;
    pc_tick();
    pc_open();
    assert(film_ui.slot==2 && pools==1);
    pc_force_close_shutdown();
    assert(!film_ui.slot && !film_ui.armed && !film_draft && table[2]==PC_ORIGINAL && table[33]==PC_ORIGINAL);
    pools=0; primary[9]=secondary[9]=0;
    assert(!memcmp(original,pc_native,sizeof original) && drawn==labels);
    puts("PASS controller, two slots, safe/off/busy, rollback, escape, OK, stop, eject, force-close and foreign owner");
}
