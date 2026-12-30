// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Bare-metal Z5II C 1.20 +0U LiveView Battery % HUD driver (1 Hz flush_task).
 * Default OFF (UX_BATT_HUD bit 5 = 0). Never touches DISP0/DISP1 MMIO unless
 * explicitly enabled by the user AND in verified LiveView on the powered DU. */
#ifdef Z5_V052
#include "batt_hud.h"

static BattHudState batt_hud;

static void batt_hud_dcache_inval(const void *addr, size_t len) {
    uintptr_t p = (uintptr_t)addr & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)addr + len;
    while (p < end) {
        __asm__ volatile("dc ivac, %0" :: "r"(p) : "memory");
        p += 64u;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static void batt_hud_dcache_clean(const void *addr, size_t len) {
    uintptr_t p = (uintptr_t)addr & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)addr + len;
    while (p < end) {
        __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
        p += 64u;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static bool batt_hud_in_liveview(void) {
    if (!v050_running() || atomic_load(&slim.live) != 1u ||
        atomic_load(W(0x6a8)) != 0u || atomic_load(W(0x6d8)) != 0u ||
        atomic_load(&format_requested) != 0u) return false;
    if (*(const volatile uintptr_t *)0xa0338a9b8ull != 0xa028342c8ull) return false;
    uintptr_t cur = FN(0x403e6fcc, uintptr_t (*)(void))();
    return cur == 0xa028f9fc0ull + 96u * 1590u;
}

static bool batt_hud_probe_surface(BattHudSurface *out) {
    unsigned dev = FN(0x403fe7f8, unsigned (*)(void))();
    uintptr_t du = 0;
    if (dev == 1u && *(const volatile uintptr_t *)0xa02808440ull == BATT_HUD_DU0_MMIO)
        du = BATT_HUD_DU0_MMIO;
    else if (dev == 4u && *(const volatile uintptr_t *)0xa02808478ull == BATT_HUD_DU1_MMIO)
        du = BATT_HUD_DU1_MMIO;
    else return false;

    if (!*(const volatile uint32_t *)(du + BATT_HUD_OFF_OSD_ON)) return false;
    if (!(*(const volatile uint32_t *)(du + BATT_HUD_OFF_EN) & 1u)) return false;
    if ((*(const volatile uint32_t *)(du + BATT_HUD_OFF_FMT) & 0x1Fu) != BATT_HUD_FMT_YUYV_A8)
        return false;

    uint32_t sz = *(const volatile uint32_t *)(du + BATT_HUD_OFF_SIZE);
    unsigned w = sz & 0x3FFFu, h = (sz >> 16) & 0x3FFFu;
    unsigned ystr = *(const volatile uint32_t *)(du + BATT_HUD_OFF_YSTR);
    unsigned astr = *(const volatile uint32_t *)(du + BATT_HUD_OFF_ASTR);
    if (w < BATT_HUD_X + BATT_HUD_W || h < BATT_HUD_Y + BATT_HUD_H || w > 4096u || h > 4096u ||
        (ystr & 1u) || ystr < w * 2u || ystr > 8192u || astr < w || astr > 4096u)
        return false;

    uint64_t yuv_pa = (uint64_t)*(const volatile uint32_t *)(du + BATT_HUD_OFF_YUV_L) |
                      ((uint64_t)(*(const volatile uint32_t *)(du + BATT_HUD_OFF_YUV_H) & 0xFu) << 32);
    uint64_t alp_pa = (uint64_t)*(const volatile uint32_t *)(du + BATT_HUD_OFF_ALP_L) |
                      ((uint64_t)(*(const volatile uint32_t *)(du + BATT_HUD_OFF_ALP_H) & 0xFu) << 32);
    uintptr_t yuv_va = batt_hud_bus_to_va(yuv_pa, (size_t)ystr * h);
    uintptr_t alp_va = batt_hud_bus_to_va(alp_pa, (size_t)astr * h);
    if (!yuv_va || !alp_va) return false;

    *out = (BattHudSurface){
        .yuv = (uint8_t *)yuv_va,
        .alpha = (uint8_t *)alp_va,
        .width = w,
        .height = h,
        .yuv_stride = ystr,
        .alpha_stride = astr,
    };
    return true;
}

static void batt_hud_wipe(void) {
    if (batt_hud.mru_count) {
        batt_hud_wipe_mru(&batt_hud, batt_hud_dcache_inval, batt_hud_dcache_clean);
    }
}

static void batt_hud_tick_1hz(void) {
    if (!(ux_mode() & UX_BATT_HUD) || !batt_hud_in_liveview()) {
        batt_hud_wipe();
        return;
    }
    BattHudSurface surf;
    if (!batt_hud_probe_surface(&surf)) return;

    Z5PowerSnapshotV1 snap;
    Z5External ext;
    bool valid = false, external = false;
    unsigned pct = 0;
    if (z5_power_read_local(&z5_power_cache, &snap, &ext)) {
        if (ext.known && ext.active) {
            external = true;
            valid = true;
        } else if (snap.abi == Z5_POWER_ABI && snap.bytes == sizeof snap &&
                   snap.valid == 1 && snap.battery_status == Z5_BATT_OK &&
                   snap.active_slot < (snap.grip_attached == 1 ? 3u : 1u)) {
            const Z5PowerSlotV1 *sl = &snap.slot[snap.active_slot];
            if (sl->valid == 1 && sl->charge_pct <= 100u) {
                pct = sl->charge_pct;
                valid = true;
            }
        }
    }
    (void)batt_hud_paint_surface(&batt_hud, &surf, pct, external, valid,
                                 batt_hud_dcache_inval, batt_hud_dcache_clean);
}
#endif
