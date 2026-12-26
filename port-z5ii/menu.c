/* C 1.20 / QEMU only. Native list composition through the Core v3 API.
 * All resources live in this guest. No framebuffer, firmware text or private
 * menu data are supplied by the host. No change to executable pages. */
#include "fenestra_memory.h"
#include "fenestra_native_menu.h"
#include "fenestra_native_font.h"
#include "bindings.h"
#include "menu.h"
#ifdef Z5_M2_SD
#include "m2_sd.h"
static void refresh_power(void);
#endif
#ifdef Z5_SLIM_MENU
#include "session.h"
#include "z5_slim_menu_text.h"
static _Atomic uintptr_t *callback;
#endif

#define READ(a) (*(volatile uintptr_t *)(uintptr_t)(a))
#define CALL(a, ret, ...) ((ret (*)(__VA_ARGS__))(uintptr_t)(a))
#define SLOT(id) ((FxNativePage *)(uintptr_t)(ZUI_ROOT + sizeof(FxNativePage) * (id)))

enum {
    N = ZUI_STOCK_TEXT_COUNT, L = ZUI_STOCK_LANGUAGE_COUNT, S = ZUI_SETUP_STOCK_ROW_COUNT,
    LABEL_MAIN = N, LABEL_HELLO, LABEL_ACTION, LABEL_BACK, LABEL_END,
    ID_ENTRY = 0x7ffe, ID_MODULE = 0x7ff5, ID_MAIN_BACK = 0x7ff3,
    ID_ACTION = 0x7fa0, ID_HELLO_BACK = 0x7fa1, TITLE_MAX = 40
};
typedef struct {
    FxNativeDescriptor setup;
    FxNativeRow rows[S+1];
    uintptr_t events[S+1];
    FxNativeEvent nav[FX_NATIVE_EVENTS], entry[FX_NATIVE_EVENTS];
    FxNativeMenu main, hello;
    FxNativeTextBank *bank;
#ifdef Z5_SLIM_MENU
    z5_slim_text_table texts;
    z5_slim_text_slot slots[4];
#ifdef Z5_M2_SD
    z5_dynamic_text power;
    uint16_t power_halves[2*TITLE_MAX], power_rendered[TITLE_MAX];
#endif
    z5_dynamic_text action;
    uint16_t halves[2*TITLE_MAX], labels[3][TITLE_MAX], rendered[TITLE_MAX];
#else
    uintptr_t pools[L], offsets[L];
    uint16_t *action[L];
    uint32_t index[L][LABEL_END+1];
    uint8_t pool[ZUI_TEXT_BYTES + L * (LABEL_END-N) * 2 * TITLE_MAX];
#endif
} Resources;
_Static_assert(sizeof(FxNativePage)==96 && sizeof(FxNativeEvent)==32, "wrong native ABI");
_Static_assert(sizeof(Resources) < 8u * 1024u * 1024u, "menu memory budget");
static Resources *ui;
static FxPlatformOwner *owner;
static FxUiControl title, button;
static _Atomic uint32_t cancelled, pending_counter;
static uint32_t painted_counter;
static uint32_t released(void *);
volatile Z5MenuLog *z5_ui;

void z5_menu_init(uintptr_t address) {
#ifdef Z5_SLIM_MENU
    callback = (_Atomic uintptr_t *)(address + sizeof(Z5MenuLog));
#endif
    z5_ui = (volatile Z5MenuLog *)address;
    *z5_ui = (Z5MenuLog){.magic=0x35554946u, .version=1u, .stage_offset=ZUI_STAGE};
}

static void *reserve(void *ctx, uint32_t bytes) {
    (void)ctx;
    return CALL(Z5_ALLOC, void *, uint32_t, uint32_t)(bytes, 0u);
}

static void drop(void *ctx, void *block) {
    (void)ctx;
    if (block) CALL(Z5_FREE, void, void *)(block);
}

static void lock(void) {
    CALL(ZUI_GUI_LOCK_FN, void, void *)((void *)(uintptr_t)ZUI_GUI_MUTEX);
}

static void unlock(void) {
    CALL(ZUI_GUI_UNLOCK_FN, void, void *)((void *)(uintptr_t)ZUI_GUI_MUTEX);
}

static int label_ok(const char *s) {
    for (unsigned i=0; i<TITLE_MAX-8; ++i) {
        if (!s[i]) return i != 0;
        if ((unsigned char)s[i] < 32 || (unsigned char)s[i] > 126) return 0;
    }
    return 0;
}

FxResult z5_menu_snapshot(FxPlatformOwner *o, const FxUiControl *controls, uint32_t revision) {
    if (owner || !o || !revision || !controls) return FX_STATE;
    for (unsigned i=0; i<2; ++i)
        if (!label_ok(controls[i].label) ||
            (controls[i].flags & (FX_UI_VISIBLE|FX_UI_ENABLED)) != (FX_UI_VISIBLE|FX_UI_ENABLED))
            return FX_INTEGRITY;
    title = controls[0];
    button = controls[1];
    owner = o;
    z5_ui->revision = revision;
    return FX_OK;
}

void z5_menu_cancel(void) {
    atomic_store(&cancelled, 1u);
#ifdef Z5_SLIM_MENU
    atomic_store(callback, 0);
#endif
}

int z5_menu_pending(void) {
    if (atomic_load(&cancelled)) return -1;
    return atomic_load_explicit(&z5_ui->queued, memory_order_acquire) != z5_ui->consumed;
}

static uint32_t idle(void *p) { (void)p; return 1; }
static uint32_t opened(void *p) {
#ifdef Z5_SLIM_MENU
    z5_trace_epoch(1);
#endif
#ifdef Z5_M2_SD
    if (!z5_aborted() && !atomic_load(&cancelled)) refresh_power();
#endif
    if (p == SLOT(ZUI_MAIN)) ++z5_ui->main_open;
    if (p == SLOT(ZUI_HELLO)) ++z5_ui->hello_open;
    if (p == SLOT(ZUI_MAIN) || p == SLOT(ZUI_HELLO))
        z5_ui->last_page = ((FxNativePage *)p)->identity >> 16;
#ifdef Z5_SLIM_MENU
    z5_trace_epoch(255);
#endif
    return 1;
}
static inline uint32_t count_event(volatile uint32_t *counter) {
#ifdef Z5_SLIM_MENU
    z5_trace_epoch(1);
#endif
    ++*counter;
#ifdef Z5_SLIM_MENU
    z5_trace_epoch(255);
#endif
    return 1;
}
static uint32_t closed(void *p) { (void)p; return count_event(&z5_ui->close); }
static uint32_t enter_main(void *p) {
    (void)p;
#ifdef Z5_M2_SD
    if (!z5_aborted() && !atomic_load(&cancelled)) refresh_power();
#endif
    return count_event(&z5_ui->setup_enter);
}
static uint32_t enter_hello(void *p) { (void)p; return count_event(&z5_ui->hello_enter); }
static uint32_t go_back(void *p) { (void)p; return count_event(&z5_ui->back); }

static uint32_t activate(void *context) {
    (void)context;
#ifdef Z5_SLIM_MENU
    if (z5_aborted()) return 1;
    z5_trace_epoch(1);
#endif
    ++z5_ui->actions;
    FxNativePage *page = CALL(ZUI_GUI_CURRENT_PAGE, FxNativePage *, void)();
    FxResult r = FX_STATE;
    if (page == SLOT(ZUI_HELLO) && !fx_native_page_row_index(page) &&
        page->descriptor == (uintptr_t)&ui->hello.descriptor && !atomic_load(&cancelled)) {
        r = fx_ui_route_observed(owner, &button, z5_ui->revision, FX_INPUT_ACTIVATE, 0u);
    }
    z5_ui->last_route = r;
    if (r == FX_OK) atomic_fetch_add_explicit(&z5_ui->queued, 1u, memory_order_release);
    else ++z5_ui->rejected;
#ifdef Z5_SLIM_MENU
    z5_trace_epoch(255);
#endif
    return 1;
}

#ifdef Z5_SLIM_MENU
/* Native rows retain the pointer across redraws without a release callback.
 * Do not export a borrowed half. The GUI task owns one stable render copy. */
static void z5_slim_text_hook(int32_t lang, int32_t id, const uint16_t **ptr, uint32_t *bytes) {
    if (z5_slim_text_resolve(&ui->texts, lang, id, ptr, bytes, NULL, NULL)==Z5_TEXT_BORROWED) {
#ifdef Z5_M2_SD
        if (id == LABEL_HELLO) {
            z5_slim_text_release(&ui->power, *ptr);
            *ptr = ui->power_rendered;
            return;
        }
#endif
        z5_slim_text_release(&ui->action,*ptr);
        *ptr=ui->rendered;
    }
}

#ifdef Z5_M2_SD
/* Once published only opened/released may replace the stable UTF-16 copy. */
static int update_power(const Z5PowerSnapshotV1 *s) {
    char text[TITLE_MAX];
    power_title(text, sizeof text, s);
    const uint16_t *src;
    uint32_t bytes;
    if (!z5_slim_text_update(&ui->power, text) ||
        z5_slim_text_resolve(&ui->texts, 0, LABEL_HELLO, &src, &bytes, NULL, NULL) != Z5_TEXT_BORROWED)
        return 0;
    memcpy(ui->power_rendered, src, bytes + 2u);
    z5_slim_text_release(&ui->power, src);
    return 1;
}

static void refresh_power(void) {
    Z5PowerSnapshotV1 s;
    if (z5_power_hud_read_snapshot(&z5_power_cache, &s) && !update_power(&s))
        ++z5_ui->paint_error;
}
#endif

static int update_count(unsigned count) {
    char text[TITLE_MAX] = {0};
    unsigned n=0;
    while (button.label[n]) { text[n]=button.label[n]; ++n; }
    text[n++]=' ';
    for (unsigned i=5; i; --i) {
        text[n+i-1]=(char)((!count && i!=5) ? ' ' : '0'+count%10);
        count/=10;
    }
    const uint16_t *src;
    uint32_t bytes;
    if (!z5_slim_text_update(&ui->action,text) ||
        z5_slim_text_resolve(&ui->texts,0,LABEL_ACTION,&src,&bytes,NULL,NULL)!=Z5_TEXT_BORROWED)
        return 0;
    memcpy(ui->rendered,src,bytes+2u);
    z5_slim_text_release(&ui->action,src);
    return 1;
}
#else
static void format_count(uint16_t *dst, unsigned count) {
    for (unsigned i=5; i; --i) {
        dst[i-1] = (uint16_t)((!count && i != 5) ? ' ' : '0' + count % 10);
        count /= 10;
    }
}

#endif

/* Copy stock data inside volatile guest RAM, appending four UTF-16 strings
 * to each language. Offsets, sizes and the active language remain native. */
static FxResult text_resources(void) {
#ifndef Z5_SLIM_MENU
    const uintptr_t *pools = (const uintptr_t *)ZUI_OLD_POOLS;
    const uintptr_t *offsets = (const uintptr_t *)ZUI_OLD_OFFSETS;
#endif
    const uintptr_t *attrs = (const uintptr_t *)ZUI_OLD_ATTRS;
    const uint8_t *font = (const uint8_t *)ZUI_OLD_FONTS;
    const char *labels[] = {"Fenestra", title.label, button.label, "Back"};
#ifdef Z5_SLIM_MENU
    _Static_assert((unsigned)N == Z5_STOCK_TEXT_COUNT, "text threshold");
    ui->texts=(z5_slim_text_table){ui->slots,4,true};
    for (unsigned i=0,j=0; i<4; ++i) {
#ifdef Z5_M2_SD
        if (i == 1) {
            ui->slots[i].dynamic = &ui->power;
            if (!z5_slim_text_init(&ui->power, ui->power_halves, TITLE_MAX) || !update_power(NULL))
                return FX_STATE;
            continue;
        }
#endif
        if (i==2) {
            ui->slots[i].dynamic=&ui->action;
            if (!z5_slim_text_init(&ui->action,ui->halves,TITLE_MAX) || !update_count(0))
                return FX_STATE;
        } else {
            ui->slots[i].label=ui->labels[j];
            ui->slots[i].bytes=z5_ascii_utf16(ui->labels[j++],TITLE_MAX,labels[i]);
        }
    }
#else
    uint32_t used=0, original=0;
    for (unsigned l=0; l<L; ++l) {
        uint32_t *index = ui->index[l];
        memcpy(index, (const void *)offsets[l], (N+1)*sizeof(*index));
        uint32_t bytes = index[N];
        if (index[0] || (bytes & 1u) || bytes > 524288u ||
            used + bytes + 2u*TITLE_MAX*(LABEL_END-N) > sizeof ui->pool) return FX_BOUNDS;
        uint8_t *base = ui->pool + used;
        memcpy(base, (const void *)pools[l], bytes);
        original += bytes;
        ui->offsets[l] = (uintptr_t)index;
        ui->pools[l] = (uintptr_t)base;
        for (unsigned id=N; id<LABEL_END; ++id) {
            uint16_t *dest = (uint16_t *)(void *)(base+bytes);
            for (const char *s=labels[id-N]; *s; ++s) *dest++ = (uint8_t)*s;
            if (id == LABEL_ACTION) {
                *dest++ = ' ';
                ui->action[l] = dest;
                format_count(dest, 0);
                dest += 5;
            }
            bytes = (uint32_t)((uint8_t *)dest - base);
            index[id+1] = bytes;
        }
        used += bytes;
    }
    if (original != ZUI_TEXT_BYTES) return FX_INTEGRITY;
#endif
    z5_ui->languages = L;
    z5_ui->labels = LABEL_END-N;
    return fx_native_text_bank_create((FxIndexMemory){NULL, reserve, drop}, font, attrs,
            N, L, LABEL_END, font[ZUI_SETUP_TEMPLATE_TEXT_ID],
            ((const uint8_t *)attrs[1])[ZUI_SETUP_FIRST_TEXT_ID], &ui->bank);
}

static int roots_ok(void) {
    return READ(ZUI_PAGE_ROOTS + 16u) == ZUI_ROOT &&
        READ(ZUI_TEXT_POOL_ROOT) == ZUI_OLD_POOLS && READ(ZUI_TEXT_OFFSETS_ROOT) == ZUI_OLD_OFFSETS &&
        READ(ZUI_FONT_MAP_ROOT) == ZUI_OLD_FONTS && READ(ZUI_TEXT_ATTR_ROOT) == ZUI_OLD_ATTRS &&
        *(volatile uint32_t *)(uintptr_t)ZUI_TEXT_COUNT_ADDR == 65535u &&
        SLOT(ZUI_SETUP_PAGE_ID)->identity == ((ZUI_SETUP_PAGE_ID<<16)|2u) &&
        SLOT(ZUI_SETUP_PAGE_ID)->descriptor == ZUI_SETUP_DESCRIPTOR;
}

static int free_slot(FxNativePage *p) {
    const volatile unsigned char *s = (const volatile unsigned char *)p;
    for (unsigned i=0; i<sizeof(*p); ++i) if (s[i]) return 0;
    return 1;
}

static FxResult build_pages(void) {
    const FxNativeDescriptor *d = (const FxNativeDescriptor *)ZUI_SETUP_DESCRIPTOR;
    if (d->count != S || d->header != ZUI_SETUP_HEADER || d->rows != ZUI_SETUP_ROWS ||
        d->events != ZUI_SETUP_EVENTS) return FX_INTEGRITY;
    const FxNativeRow *rows = (const FxNativeRow *)d->rows;
    const FxNativeRow *tmpl = rows + ZUI_SETUP_TEMPLATE_ROW_INDEX;
    const uintptr_t *events = (const uintptr_t *)d->events;
    if (rows[0].word[0] != ZUI_SETUP_FIRST_TEXT_ID || tmpl->word[0] != ZUI_SETUP_TEMPLATE_TEXT_ID ||
        events[ZUI_SETUP_TEMPLATE_ROW_INDEX] != ZUI_MENU_NAV_TABLE) return FX_INTEGRITY;
    const FxNativeEvent *nav = (const FxNativeEvent *)ZUI_MENU_NAV_TABLE;
    static const unsigned prefix[] = ZUI_PREFIX;
    unsigned n = 0;
    for (; n<sizeof(prefix)/sizeof(*prefix); ++n) {
        if (nav[n].event != prefix[n]) return FX_INTEGRITY;
        ui->nav[n] = nav[n];
    }
    if (nav[ZUI_TERM].event != 1015u) return FX_INTEGRITY;
    ui->nav[n] = nav[ZUI_TERM];
    FxNativeMenuProfile profile = {
        .page=SLOT(ZUI_SETUP_PAGE_ID), .row=tmpl, .navigation=ui->nav, .terminal=1015u,
        .back_event=689, .select_events={690,695,715,730}, .stay=ZUI_MENU_STAY_SELECTOR,
        .back=ZUI_SETUP_PAGE_ID
    };
    const uintptr_t callbacks[5] = {
        (uintptr_t)opened, (uintptr_t)closed, (uintptr_t)idle, (uintptr_t)idle, (uintptr_t)idle
    };
    FxNativeEntry main_rows[] = {
        {LABEL_HELLO, ID_MODULE, 1, 0, (uintptr_t)enter_hello, ZUI_HELLO},
        {LABEL_BACK, ID_MAIN_BACK, 0, 0, (uintptr_t)go_back, ZUI_SETUP_PAGE_ID}
    };
    FxNativeEntry hello_rows[] = {
        {LABEL_ACTION, ID_ACTION, 0, 0, (uintptr_t)activate, ZUI_MENU_STAY_SELECTOR},
        {LABEL_BACK, ID_HELLO_BACK, 0, 0, (uintptr_t)go_back, ZUI_MAIN}
    };
    FxResult r = fx_native_menu_build(&ui->main, &profile, ZUI_MAIN, LABEL_MAIN,
                                       main_rows, 2, callbacks);
    if (r != FX_OK) return r;
    profile.back = ZUI_MAIN;
    r = fx_native_menu_build(&ui->hello, &profile, ZUI_HELLO, LABEL_HELLO, hello_rows, 2, callbacks);
    if (r != FX_OK) return r;
    for (unsigned k=0; k<2; ++k) {
        FxNativeMenu *m = k ? &ui->hello : &ui->main;
        for (unsigned row=0; row<2; ++row) {
            if (k) {
                /* APPMENU reports 0x2a5 after the physical key goes up.
                 * Redraw on the GUI task after the SDK consumer has run. */
                m->handlers[row][n+1] = m->handlers[row][n];
                m->handlers[row][n] = (FxNativeEvent){677u, (uintptr_t)released, 0, ZUI_MENU_STAY_SELECTOR};
            }
            for (unsigned i=0; i<n; ++i) {
                FxNativeEvent *e = &m->handlers[row][i];
                if (e->event == 682 || e->event == 689 || e->event == 716) {
                    e->condition = 0;
                    e->callback = (uintptr_t)go_back;
                    e->next = k ? ZUI_MAIN : ZUI_SETUP_PAGE_ID;
                }
            }
        }
    }
    r = fx_native_menu_link(ui->entry, ui->nav, profile.terminal, profile.select_events,
                             (uintptr_t)enter_main, ZUI_MAIN);
    if (r != FX_OK) return r;
    ui->setup = *d;
    memcpy(ui->rows+1, rows, S*sizeof(*rows));
    memcpy(ui->events+1, events, S*sizeof(*events));
    ui->rows[0] = *tmpl;
    ui->rows[0].word[0] = LABEL_MAIN;
    ui->rows[0].word[2] = 65535u;
    ui->rows[0].word[6] = ID_ENTRY;
    ui->events[0] = (uintptr_t)ui->entry;
    ui->setup.rows = (uintptr_t)ui->rows;
    ui->setup.events = (uintptr_t)ui->events;
    ui->setup.count = S+1;
    z5_ui->stock = S;
    return FX_OK;
}

/* Publish only while the setup page is dormant, on an otherwise empty GUI
 * stack. Previous stock indices resolve to identical bytes on either side of
 * the swap. Publish the expanded descriptor last. */
FxResult z5_menu_publish(void) {
    z5_ui->publication = 1;
    if (!owner || atomic_load(&cancelled)) return FX_STATE;
    for (unsigned i=0; !roots_ok(); ++i) {
#ifdef Z5_SLIM_MENU
        if (z5_aborted() || atomic_load(&cancelled)) return FX_INTERRUPTED;
#endif
        if (i == 500u) return FX_TIMEOUT;
#ifdef Z5_SLIM_MENU
        if (CALL(Z5_TASK_DELAY, int32_t, uint32_t)(1)) return FX_IO;
#else
        CALL(Z5_TASK_DELAY, int32_t, uint32_t)(1);
#endif
    }
    ui = reserve(0, sizeof(*ui));
    if (!ui) return FX_BUDGET;
    memset(ui, 0, sizeof(*ui));
    z5_ui->publication = 2;
    FxResult r = build_pages();
    if (r == FX_OK) {
        z5_ui->publication = 3;
        r = text_resources();
    }
#ifdef Z5_SLIM_MENU
    if (r == FX_OK && ui->bank->bytes >= 150000u-sizeof(*ui)) r=FX_BUDGET;
#endif
    if (r == FX_OK) {
        z5_ui->publication = 4;
        lock();
        FxNativePage *setup = SLOT(ZUI_SETUP_PAGE_ID);
#ifdef Z5_SLIM_MENU
        FxNativePage *cur = CALL(ZUI_GUI_CURRENT_PAGE, FxNativePage *, void)();
        uint32_t busy_mask = (!roots_ok() ? 1u : 0u) |
                             (!free_slot(SLOT(ZUI_MAIN)) ? 2u : 0u) |
                             (!free_slot(SLOT(ZUI_HELLO)) ? 4u : 0u) |
                             (setup->content ? 8u : 0u) |
                             (setup->surface ? 16u : 0u) |
                             ((cur == setup || cur == SLOT(ZUI_MAIN) || cur == SLOT(ZUI_HELLO)) ? 32u : 0u);
        if (z5_aborted() || atomic_load(&cancelled)) r=FX_INTERRUPTED;
        else if (busy_mask) {
            /* Physical Z5II boots straight into LiveView page 1590 (stack depth 1).
             * Only reject when Setup/Fenestra/Hello itself is active or roots/slots are dirty. */
            z5_ui->last_route = busy_mask;
            z5_ui->last_page = cur ? (cur->identity >> 16) : 0u;
            r = FX_BUSY;
        } else {
            z5_ui->last_page = cur ? (cur->identity >> 16) : 0u;
#else
        if (!roots_ok() || !free_slot(SLOT(ZUI_MAIN)) || !free_slot(SLOT(ZUI_HELLO)) ||
            setup->content || setup->surface || CALL(ZUI_GUI_CURRENT_PAGE, FxNativePage *, void)()) {
            r = FX_BUSY;
        } else {
#endif
            z5_ui->arena_bytes = sizeof(*ui) + ui->bank->bytes;
            READ(ZUI_FONT_MAP_ROOT) = (uintptr_t)ui->bank->fonts;
            READ(ZUI_TEXT_ATTR_ROOT) = (uintptr_t)ui->bank->attributes;
#ifdef Z5_SLIM_MENU
            atomic_store_explicit(callback,(uintptr_t)z5_slim_text_hook,memory_order_release);
#else
            READ(ZUI_TEXT_POOL_ROOT) = (uintptr_t)ui->pools;
            READ(ZUI_TEXT_OFFSETS_ROOT) = (uintptr_t)ui->offsets;
#endif
            *SLOT(ZUI_MAIN) = ui->main.page;
            *SLOT(ZUI_HELLO) = ui->hello.page;
            atomic_thread_fence(memory_order_release);
            *(volatile uintptr_t *)&setup->descriptor = (uintptr_t)&ui->setup;
            z5_ui->publication = 5;
        }
        unlock();
    }
    if (r != FX_OK) {
        if (ui->bank) fx_native_text_bank_destroy((FxIndexMemory){0,reserve,drop}, ui->bank);
        drop(0, ui);
        ui = 0;
        z5_ui->reason = r;
    }
    return r;
}

void z5_menu_refresh(uint32_t presses) {
    atomic_store_explicit(&pending_counter, presses, memory_order_release);
}

static uint32_t released(void *arg) {
    (void)arg;
    uint32_t presses = atomic_load_explicit(&pending_counter, memory_order_acquire);
    /* For a short press the up event can follow activation in the same
     * GUI dispatch burst. Yield for at most two worker polling periods.
     * Never render an optimistic value before EL0 has consumed the key. */
    const unsigned wanted = atomic_load_explicit(&z5_ui->queued, memory_order_acquire);
    for (unsigned ticks=0; presses != wanted && ticks < 10 && !atomic_load(&cancelled); ++ticks) {
        CALL(Z5_TASK_DELAY, int32_t, uint32_t)(1u);
        presses = atomic_load_explicit(&pending_counter, memory_order_acquire);
    }
#ifdef Z5_SLIM_MENU
    if (atomic_load(&cancelled) || z5_aborted()) return 1;
    z5_trace_epoch(1);
#endif
#ifdef Z5_M2_SD
    refresh_power();
#endif
    if (presses != wanted) ++z5_ui->paint_error;
    if (presses == painted_counter) goto done;
#ifdef Z5_SLIM_MENU
    if (!update_count(presses)) { ++z5_ui->paint_error; goto done; }
#else
    for (unsigned i=0; i<L; ++i) format_count(ui->action[i], presses);
#endif
    FxNativePage *page = CALL(ZUI_GUI_CURRENT_PAGE, FxNativePage *, void)();
    if (page == SLOT(ZUI_HELLO) && page->content) {
        void *row = CALL(ZUI_GUI_FIND_ROW, void *, uint32_t, void *)(ID_ACTION, (void *)page->content);
        if (row && READ((uintptr_t)row + 0x48u) == ZUI_ROW_DRAW) {
            CALL(ZUI_GUI_MARK_DIRTY, void, void *, uint32_t)(row, 1u);
            CALL(ZUI_REDRAW_PAGE, void, FxNativePage *)(page);
            CALL(ZUI_GUI_COMPOSITOR_SUBMIT, void, void *, uint32_t, uint32_t)(
                (void *)ZUI_GUI_COMPOSITOR_CTX, 3u, 7u);
            painted_counter = presses;
            ++z5_ui->repaint;
        } else ++z5_ui->paint_error;
    }
done:
#ifdef Z5_SLIM_MENU
    z5_trace_epoch(255);
#endif
    return 1;
}
