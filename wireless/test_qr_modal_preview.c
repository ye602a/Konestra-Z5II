/* Host preview + ASan/UBSan verification harness for FPW Atelier Darkroom QR Modal.
 * Renders exact 632x422 RGBA frames (identical code path to Z5II m3_display.c!) into PPMs.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define Z5_QR_MODAL_IMPL 1
#include "../port-z5ii/v050/qr_min.c"
#include "../port-z5ii/v050/qr_modal_ui.h"

static uint8_t fb[QRM_VIS_W * QRM_VIS_H * 4];
static uint8_t strip[QRM_STRIP_W * QRM_STRIP_H * 4];

static void fb_fill_rect(void *ctx, int x, int y, int w, int h, uint32_t rgba_be) {
    (void)ctx;
    uint8_t r = (uint8_t)(rgba_be >> 24), g = (uint8_t)(rgba_be >> 16), b = (uint8_t)(rgba_be >> 8);
    for (int py = y; py < y + h; py++) {
        if ((unsigned)py >= QRM_VIS_H) continue;
        for (int px = x; px < x + w; px++) {
            if ((unsigned)px >= QRM_VIS_W) continue;
            uint8_t *p = fb + ((size_t)py * QRM_VIS_W + (size_t)px) * 4u;
            p[0] = r; p[1] = g; p[2] = b; p[3] = 255u;
        }
    }
}

static void fb_blit_strip(void *ctx, int x, int y, unsigned w, unsigned h, const uint8_t *src) {
    (void)ctx;
    for (unsigned py = 0; py < h; py++) {
        int dy = y + (int)py;
        if ((unsigned)dy >= QRM_VIS_H) continue;
        for (unsigned px = 0; px < w; px++) {
            int dx = x + (int)px;
            if ((unsigned)dx >= QRM_VIS_W) continue;
            memcpy(fb + ((size_t)dy * QRM_VIS_W + (size_t)dx) * 4u,
                   src + ((size_t)py * w + (size_t)px) * 4u, 4u);
        }
    }
}

static void fb_draw_qr(void *ctx, int x, int y, int sz, const QrMinMatrix *qr) {
    QrMinRect rects[QR_MIN_MAX_RECTS];
    int16_t scale = 0;
    QrMinRect qz = {0, 0, 0, 0};
    unsigned n = qr_min_rle_rects_tight(qr, (int16_t)x, (int16_t)y, (int16_t)sz,
                                        QRM_QR_QUIET_MOD,
                                        rects, QR_MIN_MAX_RECTS, &scale, &qz);
    if (!n) { fprintf(stderr, "QR RLE failed!\n"); exit(1); }
    fb_fill_rect(ctx, qz.x, qz.y, qz.w, qz.h, QRM_QR_MAT_RGBA);
    for (unsigned i = 0; i < n; i++) {
        fb_fill_rect(ctx, rects[i].x, rects[i].y, rects[i].w, rects[i].h, 0x000000FFu);
    }
}

static void save_ppm(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P6\n%d %d\n255\n", QRM_VIS_W, QRM_VIS_H);
    for (int i = 0; i < QRM_VIS_W * QRM_VIS_H; i++) {
        fwrite(fb + i * 4, 1, 3, f);
    }
    fclose(f);
}

int main(int argc, char **argv) {
    const char *outdir = (argc > 1) ? argv[1] : "/tmp";
    const QrmBackend bk = { fb_fill_rect, fb_blit_strip, fb_draw_qr };
    char path[256];

    /* Frame 1: 5G AP Step 1 (Scan to Join Wi-Fi) */
    QrMinMatrix q1;
    if (!qr_min_encode_text("WIFI:S:Z5II-A4F9;T:WPA;P:7K4M9P2R;;", QR_ECC_L, &q1)) return 1;
    WdQrCardInfo c1 = {0};
    c1.stage = 1; c1.net_mode = 3; c1.ap_band = 5; c1.state = 12;
    c1.ip_be32 = 0xC0A82A01u; c1.port = 53317; c1.photo_total = 8498925;
    c1.zh = 1; c1.has_s1 = 1; c1.has_s2 = 1;
    strcpy(c1.ssid, "Z5II-A4F9"); strcpy(c1.psk, "7K4M9P2R");
    strcpy(c1.pin, "83318592"); strcpy(c1.photo_name, "DSC_4024.JPG");
    qrm_render_card(&bk, NULL, &q1, &c1, strip);
    snprintf(path, sizeof(path), "%s/01_5g_ap_step1.ppm", outdir);
    save_ppm(path);

    /* Frame 2: Step 2 (Client Connected + P2F Active) */
    QrMinMatrix q2;
    if (!qr_min_encode_text("http://192.168.42.1:53317/?t=a1b2c3d4", QR_ECC_L, &q2)) return 1;
    WdQrCardInfo c2 = c1;
    c2.stage = 2; c2.state = 5; c2.p2f_mode = 2; c2.p2f_queued = 2; c2.p2f_sent = 5;
    strcpy(c2.client_ip, "192.168.42.10");
    qrm_render_card(&bk, NULL, &q2, &c2, strip);
    snprintf(path, sizeof(path), "%s/02_client_step2_p2f.ppm", outdir);
    save_ppm(path);

    /* Frame 3: BORROW Mode (Stock AP) */
    QrMinMatrix q3;
    if (!qr_min_encode_text("http://192.168.1.1:53317", QR_ECC_L, &q3)) return 1;
    WdQrCardInfo c3 = {0};
    c3.stage = 2; c3.net_mode = 1; c3.state = 5;
    c3.ip_be32 = 0xC0A80101u; c3.port = 53317; c3.photo_total = 8498925;
    c3.zh = 1; c3.has_s1 = 0; c3.has_s2 = 1;
    strcpy(c3.pin, "83318592"); strcpy(c3.photo_name, "DSC_4024.JPG");
    qrm_render_card(&bk, NULL, &q3, &c3, strip);
    snprintf(path, sizeof(path), "%s/03_borrow_mode.ppm", outdir);
    save_ppm(path);

    puts("QR_MODAL_PREVIEW_OK");
    return 0;
}
