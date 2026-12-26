/* Optional Xvfb check, only the specified Tk window. The raw X server
 * pixels are saved without a cursor, overlay, scaling or color changes. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <glib.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc != 7) return 2;
    Display *display = XOpenDisplay(NULL);
    if (!display) return 3;
    Window id = strtoul(argv[1], NULL, 0);
    XWindowAttributes attr;
    int left = atoi(argv[2]), top = atoi(argv[3]), divisor = atoi(argv[4]);
    if (divisor != 1 && divisor != 2) return 4;
    if (!XGetWindowAttributes(display, id, &attr) || attr.map_state != IsViewable ||
        left < 0 || top < 0 || attr.width < left+1280/divisor || attr.height < top+960/divisor ||
        attr.width > 4096 || attr.height > 4096 || attr.depth != 24) return 5;
    XImage *shot = XGetImage(display, id, 0, 0, attr.width, attr.height, AllPlanes, ZPixmap);
    if (!shot || shot->red_mask != 0xff0000 || shot->green_mask != 0xff00 || shot->blue_mask != 0xff) return 6;
    size_t stride = 3u*attr.width;
    unsigned char *rgb = g_malloc_n(attr.height, stride);
    GChecksum *view = g_checksum_new(G_CHECKSUM_SHA256);
    for (int y=0; y<attr.height; ++y) {
        unsigned char *line = rgb + y*stride;
        for (int x=0; x<attr.width; ++x) {
            unsigned long p = XGetPixel(shot, x, y);
            line[3*x] = p >> 16;
            line[3*x+1] = p >> 8;
            line[3*x+2] = p;
        }
        if (y >= top && y < top+960/divisor)
            g_checksum_update(view, line+3*left, 3*1280/divisor);
    }
    XDestroyImage(shot);
    XCloseDisplay(display);
    png_image original = {.version=PNG_IMAGE_VERSION};
    if (!png_image_begin_read_from_file(&original, argv[6]) ||
        original.width != 1280 || original.height != 960) return 8;
    original.format = PNG_FORMAT_RGB;
    unsigned char *ref = g_malloc(PNG_IMAGE_SIZE(original));
    if (!png_image_finish_read(&original, NULL, ref, 0, NULL)) return 9;
    for (int y=0; y<960; y+=divisor)
        for (int x=0; x<1280; x+=divisor)
            if (memcmp(rgb+(top+y/divisor)*stride+(left+x/divisor)*3, ref+3*(y*1280+x), 3)) return 10;
    png_image_free(&original);
    g_free(ref);
    png_image out = {.version=PNG_IMAGE_VERSION, .width=attr.width, .height=attr.height,
                     .format=PNG_FORMAT_RGB};
    FILE *fp = fopen(argv[5], "wbx");
    if (!fp || !png_image_write_to_stdio(&out, fp, 0, rgb, 0, NULL) || fclose(fp)) return 7;
    printf("%d %d %s\n", attr.width, attr.height, g_checksum_get_string(view));
    png_image_free(&out);
    g_checksum_free(view);
    g_free(rgb);
    return 0;
}
