/* Save one frozen PR 2 scanout as a lossless RGB PNG. No drawing, scaling,
 * font rendering or annotation. Also count the long yellow selection band. */
#include <png.h>
#include <glib.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 1280, H = 960 };
static uint8_t rgb[H][W][3];

static int record(FILE *f) {
    uint32_t header[1024], line[W], verify[8];
    if (fread(header, sizeof(header), 1, f) != 1 || memcmp(header, "Z63LIVE1", 8) ||
        header[2] != sizeof(header) || header[6] != W || header[7] != H ||
        (header[4] & 1)) return 0;
    for (unsigned y = 0; y < H; ++y) {
        if (fread(line, sizeof(line), 1, f) != 1) return 0;
        for (unsigned x = 0; x < W; ++x) {
            rgb[y][x][0] = (uint8_t)(line[x] >> 16);
            rgb[y][x][1] = (uint8_t)(line[x] >> 8);
            rgb[y][x][2] = (uint8_t)line[x];
        }
    }
    return !fseek(f, 0, SEEK_SET) && fread(verify, sizeof(verify), 1, f) == 1 &&
           !memcmp(verify, header, sizeof(verify));
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    png_image im = {0};
    im.version = PNG_IMAGE_VERSION;
    if (strcmp(argv[1], "--check") == 0) {
        if (!png_image_begin_read_from_file(&im, argv[2]) || im.width != W || im.height != H)
            return 3;
        im.format = PNG_FORMAT_RGB;
        if (!png_image_finish_read(&im, NULL, rgb, 0, NULL)) return 4;
    } else {
        FILE *f = fopen(argv[1], "rb");
        if (!f) return 5;
        int good = record(f);
        fclose(f);
        if (!good) return 6;
        im.width = W;
        im.height = H;
        im.format = PNG_FORMAT_RGB;
        FILE *dst = fopen(argv[2], "wbx");
        if (!dst) return 7;
        int saved = png_image_write_to_stdio(&im, dst, 0, rgb, 0, NULL);
        if (fclose(dst) || !saved) return 8;
    }
    unsigned lit = 0, top = H, end = 0, rows = 0, gray = 0;
    for (unsigned y = 0; y < H; ++y) {
        unsigned yellow = 0;
        for (unsigned x = 0; x < W; ++x) {
            uint8_t *p = rgb[y][x];
            lit += (p[0] | p[1] | p[2]) != 0;
            yellow += p[0] > 210 && p[1] > 176 && p[2] < 110;
            gray += p[0] == p[1] && p[1] == p[2] && p[0] >= 55 && p[0] <= 90;
        }
        if (yellow > 400) {
            if (top == H) top = y;
            end = y;
            ++rows;
        }
    }
    gchar *digest = g_compute_checksum_for_data(G_CHECKSUM_SHA256, &rgb[0][0][0], sizeof rgb);
    printf("%u %u %u %u %u %s\n", lit, top, end, rows, gray, digest);
    g_free(digest);
    png_image_free(&im);
    return 0;
}
