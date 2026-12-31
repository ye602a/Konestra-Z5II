/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Konestra-Z5II v0.6.0 — Unified Runtime Interface shared between sd_full.c and m2_menu.c. */
#ifndef KONESTRA_V060_RUNTIME_H
#define KONESTRA_V060_RUNTIME_H

#include <stdbool.h>
#include <stdint.h>
#include "v060_layout.h"
#include "v060_menu_ui.h"
#include "unlocks_cfg.h"

#define V060_EXTRA_MAGIC   0x3036564Bu /* "KV60" */
#define V060_EXTRA_VERSION 3u

/* Persisted A:\FENESTRA\V060.CFG (20 B, IEEE CRC-32, >10% battery guarded). */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint8_t  pc_entry;   /* 0=All, 1=Neutral, 2=C1-C9 */
    uint8_t  halation;   /* 0=Off, 1=Subtle, 2=Medium, 3=Strong */
    uint8_t  grain;      /* 0=Off, 1=Fine, 2=Medium, 3=Coarse */
    uint8_t  date_style; /* 0=Off, 1='YY MM DD, 2=YYYY.MM.DD */
    uint8_t  reserved_audio; /* v3 Off / Observe / Validate WAV, legacy cleared */
    uint8_t  shortcut;       /* v3 Shortcut PC -> Emulora (was Guides in v1/v2, cleared on migration) */
    uint8_t  grid9;      /* 0=Off, 1=On */
    uint8_t  longexp;    /* 0=Off, 1=2B Dark, 2=2B Astro, 3=2C Dark, 4=2C Astro */
    uint32_t crc32;
} V060ExtraCfg;

_Static_assert(sizeof(V060ExtraCfg) == 20u, "V060ExtraCfg wire size == 20 B");

/* Verify the exact bytes on the card before discarding RC2/R3 fields. */
static inline bool v060_extra_decode(V060ExtraCfg *c) {
    if (!c || c->magic!=V060_EXTRA_MAGIC || !c->version || c->version>V060_EXTRA_VERSION ||
        c->pc_entry>2 || c->halation>3 || c->grain>3 || c->date_style>2 ||
        c->reserved_audio>(c->version<3 ? 8 : 2) || c->shortcut>(c->version<3 ? 4 : 1) ||
        c->grid9>1 || c->longexp>4 ||
        c->crc32!=unlocks_crc32(c,sizeof *c-4u)) return false;
    if (c->version==1 && c->pc_entry) c->pc_entry=3-c->pc_entry;
    if (c->version<3) {
        c->reserved_audio=0;
        c->shortcut=0;
    }
    c->version=V060_EXTRA_VERSION;
    return true;
}

/* Read-only runtime accessors for m2_menu.c / wave_pages.inc (lock-free, no SD I/O) */
const UxUnlocksCfg *v060_unlocks_cfg(void);
const V060ExtraCfg *v060_extra_cfg(void);
bool v060_font_online(void);
uint32_t v060_font_mounts(void);
#define V060_E1_LABEL V060_LABEL_TOTAL_END
void v060_wind_diagnostics(uint64_t out[13]);
bool v060_gui_on_unpublish(void);
uint32_t v060_enter_color(uintptr_t ctx);
uint8_t v060_hl_sixths_to_idx(int8_t sixths);
int8_t v060_hl_idx_to_sixths(uint8_t idx);

#endif /* KONESTRA_V060_RUNTIME_H */
