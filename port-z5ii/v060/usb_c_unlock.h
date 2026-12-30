#ifndef KONESTRA_V060_USB_C_UNLOCK_H
#define KONESTRA_V060_USB_C_UNLOCK_H

#include "unlocks_cfg.h"

/*
 * Feature 1: USB-C Playback / Control / Movie-Rec Unlock (Nikon Z5II C 1.20)
 *
 * Community references audited:
 *   - YCX81/z8-usb-debug (z8_hil_ctrl.c)
 *   - QHXWL/zf-mods / YCX81/z8-extended / M6GA-Fenestra
 *   - Prior Z5II audit d158689a
 *
 * Verified Z5II C 1.20 C 1.20 ROM addresses:
 *   Stock helpers:
 *     0x4073A654 (U115): is_usb_prop3300()     DSID 0x3300 == 1
 *     0x4073A684 (U115): usb_mode()            0=none, 1=MTP/PTP, 2=UVC (DSID 0x3100)
 *     0x4073A6E4 (U115): is_ptp_host_mode()    *(uint32_t *)0x0A04A1C05C == 1
 *     0x404052D0 (U64) : is_usb_connected()    wrapper around 0x4073A654
 *     0x40D555AC (U213): movie_usb_mode()      USB mode query for movie rec
 *   Active MTP & PTP Host safety flags (DDR):
 *     0x0A04A1C868 (u8) : MTP active transfer/delete lock 1 (set at 0x4080B794 U128)
 *     0x0A04A27D08 (u8) : MTP active transfer lock 2 (checked -> 0x201E at 0x4082286C U130)
 *     0x0A04A1C05C (u32): PTP Host Mode flag (checked at 0x408028B0)
 *   Hook sites (7 total: 6 core in {U128, U98(reused)} + 1 movie-rec in U212):
 *     0x40801C0C (U128) : F1_usb_pb_ok      (LR == 0x404059EC only)
 *     0x4062C8D4 (U98*) : F1_usb_subview_0  (BL 0x404052D0)
 *     0x4062C988 (U98*) : F1_usb_subview_1  (BL 0x404052D0)
 *     0x4062CA74 (U98*) : F1_usb_subview_2  (BL 0x404052D0)
 *     0x4062CB28 (U98*) : F1_usb_subview_3  (BL 0x404052D0)
 *     0x4062CBE0 (U98*) : F1_usb_subview_4  (BL 0x404052D0)
 *     0x40D462B8 (U212) : F1_usb_movie_rec  (BL 0x40D555AC)
 *
 *   Safety policy:
 *     - PTP command handler (0x40803F68 / FX11 / ZFlashCore / FPW Studio) UNTOUCHED.
 *     - Firmware Update USB check NEVER hooked (permanent SPI NOR safety).
 *     - UVC / Webcam mode (usb_mode == 2) NEVER unblocked.
 *     - Active MTP transfer (mtp_busy_a || mtp_busy_b) immediately restores stock lock.
 */

#define Z5II_USB_MTP_BUSY_A_VA    0x0A04A1C868ULL
#define Z5II_USB_MTP_BUSY_B_VA    0x0A04A27D08ULL
#define Z5II_USB_PTP_HOST_FLAG_VA 0x0A04A1C05CULL

#define Z5II_USB_MODE_DISCONNECTED 0u
#define Z5II_USB_MODE_MTP_PTP      1u
#define Z5II_USB_MODE_UVC_WEBCAM   2u

typedef uint32_t (*UsbStockU32Fn)(void);

typedef struct {
    const UnlocksRuntimeGate *gate;
    UsbStockU32Fn             stock_usb_mode;      /* 0x4073A684 */
    UsbStockU32Fn             stock_is_ptp_host;   /* 0x4073A6E4 */
    UsbStockU32Fn             stock_is_usb_conn;   /* 0x404052D0 */
    UsbStockU32Fn             stock_movie_usbmode; /* 0x40D555AC */
    const volatile uint8_t   *mtp_busy_a;          /* 0x0A04A1C868 */
    const volatile uint8_t   *mtp_busy_b;          /* 0x0A04A27D08 */
    const volatile uint32_t  *ptp_host_flag;       /* 0x0A04A1C05C */
    /* Diagnostics / counters */
    uint32_t                  unblock_pb_hits;
    uint32_t                  unblock_subview_hits;
    uint32_t                  unblock_movie_hits;
    uint32_t                  mtp_busy_defer_hits;
    uint32_t                  uvc_preserve_hits;
} UsbCUnlockCtx;

void usb_c_unlock_init(UsbCUnlockCtx *ctx,
                       const UnlocksRuntimeGate *gate,
                       UsbStockU32Fn stock_usb_mode,
                       UsbStockU32Fn stock_is_ptp_host,
                       UsbStockU32Fn stock_is_usb_conn,
                       UsbStockU32Fn stock_movie_usbmode,
                       const volatile uint8_t *mtp_busy_a,
                       const volatile uint8_t *mtp_busy_b,
                       const volatile uint32_t *ptp_host_flag);

bool usb_c_unlock_is_mtp_busy(const UsbCUnlockCtx *ctx);
bool usb_c_unlock_can_unblock_ui(UsbCUnlockCtx *ctx);

/* Exact drop-in replacements for the 3 hooked BL targets */
uint32_t usb_c_hook_pb_ok(UsbCUnlockCtx *ctx);
uint32_t usb_c_hook_subview_connected(UsbCUnlockCtx *ctx);
uint32_t usb_c_hook_movie_rec_usb_mode(UsbCUnlockCtx *ctx);

#endif /* KONESTRA_V060_USB_C_UNLOCK_H */
