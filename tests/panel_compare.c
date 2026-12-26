/* Offline check of a saved window against a full-resolution camera PNG.
 * No display, X11, image creation or firmware required. */
#include <glib.h>
#include <png.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t *read_png(const char *path, png_image *img, unsigned w, unsigned h) {
    img->version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(img, path) ||
        img->width != w || img->height != h || img->format != PNG_FORMAT_RGB)
        return NULL;
    uint8_t *pixels = g_malloc(PNG_IMAGE_SIZE(*img));
    if (png_image_finish_read(img, NULL, pixels, 0, NULL)) return pixels;
    g_free(pixels);
    return NULL;
}

int main(int argc, char **argv) {
    if (argc != 8) return 2;
    guint64 v[5];
    for (int i=0; i<5; ++i)
        if (!g_ascii_string_to_unsigned(argv[3+i], 10, 0, 4096, &v[i], NULL)) return 2;
    unsigned w=v[0], h=v[1], x=v[2], y=v[3], s=v[4];
    if ((s != 1 && s != 2) || x+1280/s > w || y+960/s > h) return 3;
    png_image screen = {0}, frame = {0};
    uint8_t *desk = read_png(argv[1], &screen, w, h);
    uint8_t *guest = read_png(argv[2], &frame, 1280, 960);
    int status = 4;
    GChecksum *digest = g_checksum_new(G_CHECKSUM_SHA256);
    if (!desk || !guest) goto done;
    status = 5;
    for (unsigned j=0; j<960/s; ++j) {
        uint8_t *row = desk + 3*((y+j)*w + x);
        g_checksum_update(digest, row, 3*(1280/s));
        for (unsigned i=0; i<1280/s; ++i)
            if (memcmp(row + 3*i, guest + 3*s*(j*1280+i), 3)) goto done;
    }
    puts(g_checksum_get_string(digest));
    status = 0;
done:
    g_checksum_free(digest);
    g_free(desk);
    g_free(guest);
    png_image_free(&screen);
    png_image_free(&frame);
    return status;
}
