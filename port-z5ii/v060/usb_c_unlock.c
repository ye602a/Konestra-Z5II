#include "usb_c_unlock.h"

void usb_c_unlock_init(UsbCUnlockCtx *ctx,
                       const UnlocksRuntimeGate *gate,
                       UsbStockU32Fn stock_usb_mode,
                       UsbStockU32Fn stock_is_ptp_host,
                       UsbStockU32Fn stock_is_usb_conn,
                       UsbStockU32Fn stock_movie_usbmode,
                       const volatile uint8_t *mtp_busy_a,
                       const volatile uint8_t *mtp_busy_b,
                       const volatile uint32_t *ptp_host_flag) {
    if (!ctx) {
        return;
    }
    ctx->gate                = gate;
    ctx->stock_usb_mode      = stock_usb_mode;
    ctx->stock_is_ptp_host   = stock_is_ptp_host;
    ctx->stock_is_usb_conn   = stock_is_usb_conn;
    ctx->stock_movie_usbmode = stock_movie_usbmode;
    ctx->mtp_busy_a          = mtp_busy_a;
    ctx->mtp_busy_b          = mtp_busy_b;
    ctx->ptp_host_flag       = ptp_host_flag;
    ctx->unblock_pb_hits     = 0u;
    ctx->unblock_subview_hits = 0u;
    ctx->unblock_movie_hits  = 0u;
    ctx->mtp_busy_defer_hits = 0u;
    ctx->uvc_preserve_hits   = 0u;
}

bool usb_c_unlock_is_mtp_busy(const UsbCUnlockCtx *ctx) {
    if (!ctx) {
        return true; /* Fail-safe: treat missing context as busy */
    }
    uint8_t a = ctx->mtp_busy_a ? *ctx->mtp_busy_a : 1u;
    uint8_t b = ctx->mtp_busy_b ? *ctx->mtp_busy_b : 1u;
    return (a != 0u) || (b != 0u);
}

bool usb_c_unlock_can_unblock_ui(UsbCUnlockCtx *ctx) {
    if (!ctx || !unlocks_gate_is_live(ctx->gate)) {
        return false;
    }
    if (ctx->gate->usb_c_unlock == 0u) {
        return false;
    }
    if (!ctx->stock_usb_mode) {
        return false;
    }
    uint32_t mode = ctx->stock_usb_mode();
    if (mode == Z5II_USB_MODE_UVC_WEBCAM) {
        ctx->uvc_preserve_hits++;
        return false;
    }
    if (mode != Z5II_USB_MODE_MTP_PTP) {
        return false;
    }
    if (usb_c_unlock_is_mtp_busy(ctx)) {
        ctx->mtp_busy_defer_hits++;
        return false;
    }
    return true;
}

/*
 * U128 filters LR 0x404059EC before calling 0x408028B0.
 * Returning 1 allows playback/menu while USB is attached.
 */
uint32_t usb_c_hook_pb_ok(UsbCUnlockCtx *ctx) {
    if (!ctx || !ctx->stock_is_ptp_host) {
        return 0u;
    }
    uint32_t stock = ctx->stock_is_ptp_host();
    if (stock != 0u || !ctx->ptp_host_flag || *ctx->ptp_host_flag != 0u) {
        return stock;
    }
    if (usb_c_unlock_can_unblock_ui(ctx)) {
        ctx->unblock_pb_hits++;
        return 1u;
    }
    return stock;
}

/*
 * Sites 0x4062C8D4, 0x4062C988, 0x4062CA74, 0x4062CB28, 0x4062CBE0 (U98 reused):
 * replaces BL 0x404052D0 (is_usb_connected) inside playback/menu subview guards.
 * Returning 0 allows subview entry without affecting PTP/FX11 endpoints.
 */
uint32_t usb_c_hook_subview_connected(UsbCUnlockCtx *ctx) {
    if (!ctx || !ctx->stock_is_usb_conn) {
        return 0u;
    }
    uint32_t stock = ctx->stock_is_usb_conn();
    if ((stock & 1u) == 0u) {
        return stock;
    }
    if (usb_c_unlock_can_unblock_ui(ctx)) {
        ctx->unblock_subview_hits++;
        return 0u;
    }
    return stock;
}

/*
 * Site 0x40D462B8 (U212): replaces BL 0x40D555AC (movie_usb_mode).
 * Stock blocks recording when mode in {1 (MTP/PTP), 2 (UVC)}.
 * We ONLY unblock idle mode==1 when not in PTP Host Mode and no MTP transfer is active;
 * UVC (mode==2) and disconnected (mode==0) always return verbatim stock values.
 */
uint32_t usb_c_hook_movie_rec_usb_mode(UsbCUnlockCtx *ctx) {
    if (!ctx || !ctx->stock_movie_usbmode) {
        return Z5II_USB_MODE_DISCONNECTED;
    }
    uint32_t mode = ctx->stock_movie_usbmode();
    if (mode != Z5II_USB_MODE_MTP_PTP) {
        if (mode == Z5II_USB_MODE_UVC_WEBCAM && ctx->gate && ctx->gate->usb_c_unlock != 0u) {
            ctx->uvc_preserve_hits++;
        }
        return mode;
    }
    if (!unlocks_gate_is_live(ctx->gate) || ctx->gate->usb_c_unlock == 0u) {
        return mode;
    }
    if (usb_c_unlock_is_mtp_busy(ctx)) {
        ctx->mtp_busy_defer_hits++;
        return mode;
    }
    if (ctx->ptp_host_flag && (*ctx->ptp_host_flag != 0u)) {
        return mode;
    }
    ctx->unblock_movie_hits++;
    return Z5II_USB_MODE_DISCONNECTED;
}
