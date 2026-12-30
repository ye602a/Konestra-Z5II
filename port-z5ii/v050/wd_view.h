// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdint.h>
typedef struct {
    uint32_t state, coh_rounds, coh_mode, wlan_ip, port, sessions_ok, last_err;
    uint32_t cfg_mode, net_mode, ap_band, qr_stage, qr_overlay_on, qr_two_stage, prefer_raw;
    uint32_t photo_src, peer_count, bytes_sent, photo_total;
    uint32_t p2f_mode, p2f_queued, p2f_sent;
    char pin[16];
    char ap_ssid[36];
    char ap_psk[16];
    char photo_name[64];
    char peer_alias[4][24];
} WdView;
