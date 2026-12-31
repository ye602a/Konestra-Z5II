#ifndef KONESTRA_LONGEXP_720X280_H
#define KONESTRA_LONGEXP_720X280_H

#include <stddef.h>
#include <stdint.h>

/*
 * Konestra-Z5II Wave 2 — 720x280 Native-Scale VG_A_8 FPW Atelier Long-Exposure UI
 * Authentic FPW UIKIT (atelier/mod.rs + atelier/instruments.rs) implementation:
 *   - Canvas: 720 x 280 (centered on the logical 720 x 480 OSD for LCD and EVF)
 *   - Typography: Real Google Sans Flex (wght=600, opsz=72) contours rasterized with
 *     4x4 supersampled non-zero winding scanline AA + 22x22 SourceHanSansSC-Medium CJK.
 *   - Styles:
 *       LE720_STYLE_VERNIER_2B (0): Flagship FPW 2B Precision Vernier Drum (matte shell,
 *         full-height 2px razor needle + caret, traversed optical wash, 1-d^1.8 fade,
 *         inner bevel vignette, drum-anchored 45-deg crimson LENR danger hatch).
 *       LE720_STYLE_QUIET_2C   (1): Borderless pitch-black QuietHover 2C stealth HUD
 *         (92px floating hero numeral + single machined 11-notch tick rail).
 *   - Themes (exact atelier/mod.rs RGB):
 *       LE720_THEME_DARKROOM   (1): Obsidian #0D0D0E + Warm White #F4F2ED + Vermilion #E04426
 *       LE720_THEME_ASTRONIGHT (2): AstroNight #0E0809 + Amber-Gold #F5D6A6 + Amber #E8A838 / Crimson #E2442F
 *   - Motion: Sub-pixel Q4 vernier glide (supports 10/30/60 Hz via sub_ms), 64-step
 *     raised-cosine breathing dot, 3s final countdown accent, smooth entry/exit opacity_q8.
 *   - OpenVG entry: 0x402F3AF4 with cmd+0x00=1 (native 1:1 scale, zero bilinear blur),
 *     cmd+0x04=7 (VG_A_8 = 0x0B, 1 B/px, auto VG_BLEND_SRC_OVER 0x1F02),
 *     cmd+0x28=0xRRGGBBAA (verified via 0x402F1F14 in Unicorn ARM64).
 *   - Transient double-buffer: EXACTLY 2 * 720 * 280 = 403,200 B (393.75 KiB),
 *     freed strictly to 0 B residual on finish / cancel / abort.
 *   - Zero heap inside render loop; static .text + .rodata <= 16 KiB.
 */

#define LE720_W              720u
#define LE720_H              280u
#define LE720_STRIDE         720u  /* align16(720) * 1 = 720 B/row */
#define LE720_PLANE_BYTES    (LE720_W * LE720_H)          /* 201,600 B */
#define LE720_DOUBLE_BYTES   (2u * LE720_PLANE_BYTES)     /* 403,200 B = 393.75 KiB */
#define LE720_LCD_W          720
#define LE720_LCD_H          480
#define LE720_LCD_X0         ((LE720_LCD_W - (int)LE720_W) / 2)
#define LE720_LCD_Y0         ((LE720_LCD_H - (int)LE720_H) / 2)
_Static_assert(LE720_LCD_X0 >= 0 && LE720_LCD_Y0 >= 0, "OSD bounds");
#define LE720_HERO_DIGIT_H   82u   /* >= 72 px darkroom readability requirement */
#define LE720_MAX_CMDS       32u
#define LE720_VG_CMD_BYTES   0x68u /* 104 B exact Z5II 0x402F3AF4 command struct */

typedef enum {
    LE720_THEME_OFF = 0,
    LE720_THEME_DARKROOM = 1,   /* FPW Obsidian: matte #0D0D0E, warm white ink, vermilion #E04426 */
    LE720_THEME_ASTRONIGHT = 2  /* FPW AstroNight: #0E0809, amber-gold #F5D6A6, amber #E8A838 / crimson #E2442F */
} Le720ThemeId;

typedef enum {
    LE720_STYLE_VERNIER_2B = 0, /* Flagship 2B Precision Vernier Drum (default) */
    LE720_STYLE_QUIET_2C = 1    /* Borderless pitch-black QuietHover 2C stealth HUD */
} Le720StyleId;

typedef enum {
    LE720_MODE_NONE = 0,
    LE720_MODE_TIMER = 1,       /* Fixed-shutter countdown (drum counts DOWN toward 0s) */
    LE720_MODE_BULB = 2,        /* Bulb count-up (drum counts UP from 0s) */
    LE720_MODE_TIME = 3,        /* Time count-up (drum counts UP from 0s) */
    LE720_MODE_LENR = 4         /* Dark-frame NR (45-deg crimson danger hatch right of needle) */
} Le720Mode;

typedef enum {
    LE720_EVT_START = 0,
    LE720_EVT_SAMPLE = 1,
    LE720_EVT_FINISH = 2,
    LE720_EVT_CANCEL = 3
} Le720Event;

typedef enum {
    LE720_ACT_HIDDEN = 0,
    LE720_ACT_DRAW = 1,
    LE720_ACT_ERASE = 2
} Le720Action;

typedef struct {
    uint32_t serial;
    uint32_t now_ds;       /* 10 Hz monotonic clock (deciseconds) */
    uint32_t type2018;     /* prop 0x2018 (must be 1 for TIMER) */
    uint32_t initial20c2;  /* prop 0x20C2 initial exposure seconds (4..900; optional total for LENR) */
    uint32_t left24ce;     /* prop 0x24CE remaining seconds */
    uint32_t target_s;     /* Bulb/Time optional reminder seconds (0..5999) */
    uint8_t event;         /* Le720Event */
    uint8_t mode;          /* Le720Mode */
    uint8_t theme;         /* Le720ThemeId */
    uint8_t visible;       /* 1 = gate open */
    uint8_t style;         /* Le720StyleId (0 = 2B Vernier default, 1 = 2C QuietHover) */
    uint8_t sub_ms;        /* Optional 0..99 ms sub-decisecond phase for 30/60 Hz smooth glide */
    uint8_t opacity_q8;    /* 0 or 255 = full opacity; 1..254 = entry/exit fade envelope */
    uint8_t pad;
} Le720Exposure;

typedef struct {
    uint32_t serial;
    uint32_t start_ds;
    uint32_t last_ds;
    uint32_t anchor_ds;
    uint32_t total_s;
    uint32_t remaining_s;
    uint32_t target_s;
    uint32_t display_ds;
    uint32_t elapsed_ds;
    uint8_t mode;
    uint8_t theme;
    uint8_t active;
    uint8_t remind;
    uint8_t style;         /* Le720StyleId (0 = 2B Vernier, 1 = 2C QuietHover) */
    uint8_t sub_ms;        /* 0..99 ms sub-decisecond motion phase */
    uint8_t opacity_q8;    /* 0 or 255 = 100%, 1..254 = smooth fade envelope */
    uint8_t pad;
} Le720Timer;

_Static_assert(sizeof(Le720Timer) == 44u, "Le720Timer ABI size check");

/* Exact 0x68-byte (104 B) Z5II firmware command passed to 0x402F3AF4(cmd) */
typedef struct {
    uint32_t native_scale;   /* +0x00: 1 = native 1:1 scale (no bilinear), 0 = fill/scale */
    uint32_t fmt_idx;        /* +0x04: 7 -> 0x41F1D268[7] = 0x0B (VG_A_8, 1 B/px) */
    uint64_t pixels_va;      /* +0x08: VA of VG_A_8 alpha buffer */
    uint64_t reserved_10;    /* +0x10 */
    int16_t src_rect[4];     /* +0x18: {x0, y0, x1, y1} */
    int16_t dst_rect[4];     /* +0x20: {dx0, dy0, dx1, dy1} in LCD coordinates */
    uint32_t color_rrggbbaa; /* +0x28: exact 0xRRGGBBAA unpacked by 0x402F1F14 */
    uint32_t reserved_2c;    /* +0x2C */
    uint32_t reserved_30;    /* +0x30 */
    uint8_t flag_34;         /* +0x34: 0x00 */
    uint8_t flag_35;         /* +0x35: 0x00 */
    uint8_t flag_36;         /* +0x36: always zero, 1 bypasses paint */
    uint8_t src_over_flag;   /* +0x37: 1 -> VG_BLEND_SRC_OVER (0x1F02) */
    uint8_t pad_38[0x1C];    /* +0x38..+0x53 */
    uint32_t buf_w;          /* +0x54: buffer pixel width (align16) */
    uint32_t buf_h;          /* +0x58: buffer pixel height */
    uint32_t clip_w;         /* +0x5C: 0 = default surface */
    uint32_t clip_h;         /* +0x60: 0 = default surface */
    uint32_t tail_64;        /* +0x64 */
} Le720VgCmd;

_Static_assert(sizeof(Le720VgCmd) == LE720_VG_CMD_BYTES, "Le720VgCmd must match 0x68 B Z5II ABI");
_Static_assert(offsetof(Le720VgCmd, color_rrggbbaa) == 0x28u, "cmd+0x28 color");
_Static_assert(offsetof(Le720VgCmd, src_over_flag) == 0x37u, "cmd+0x37 src_over");
_Static_assert(offsetof(Le720VgCmd, buf_w) == 0x54u, "cmd+0x54 buf_w");

typedef struct {
    uint32_t count;
    uint32_t primary_cmd_idx; /* Index of primary native-scale cmd+0x00=1 VG_A_8 ink command */
    Le720VgCmd cmds[LE720_MAX_CMDS];
} Le720CmdList;

/* Transient double-buffer lifecycle callbacks (NEVER called inside render loop!) */
typedef void *(*Le720AllocFn)(size_t bytes, void *ctx);
typedef void (*Le720FreeFn)(void *ptr, size_t bytes, void *ctx);

typedef struct {
    Le720Timer timer;
    uint8_t *double_buf;      /* NULL when idle/finished -> 0 B residual! */
    uint32_t front_idx;       /* 0 or 1 */
    uint32_t live_bytes;      /* 403,200 when active, 0 when freed */
    uint32_t alloc_count;
    uint32_t free_count;
    uint32_t in_render_allocs;
    Le720AllocFn alloc_fn;
    Le720FreeFn free_fn;
    void *alloc_ctx;
} Le720Session;

/* Parse 20 B R201 shutter/countdown event message */
int le720_parse_r201(Le720Exposure *e, const uint8_t *msg, size_t bytes,
                     uint32_t type2018, uint32_t initial20c2, uint32_t left24ce);

/* Initialize session with transient allocator (allocates 0 B until START) */
int le720_session_init(Le720Session *s, Le720AllocFn alloc_fn, Le720FreeFn free_fn, void *ctx);

/* Advance timer, manage transient 403,200 B double-buffer lifecycle, render 720x280 VG_A_8
 * plane into back buffer, flip front, and emit exact 0x402F3AF4 command list.
 * Strictly frees double-buffer to 0 B residual on FINISH/CANCEL/ABORT. */
int le720_session_step(Le720Session *s, const Le720Exposure *e, Le720CmdList *out_cmds);

/* Pure zero-heap renderer (writes exact 720x280 VG_A_8 plane and command list) */
int le720_render_a8(const Le720Timer *t, uint8_t *plane_a8, size_t plane_bytes,
                    uint64_t plane_va, Le720CmdList *out_cmds);

/* Exact software OpenVG SRC_OVER compositor for offline verification & PNG export
 * Executes the exact Le720CmdList into a 720x280 straight RGBA buffer (R,G,B,A). */
int le720_composite_cmdlist_rgba(const Le720CmdList *list, uint8_t *rgba_out, size_t rgba_bytes);

/* Force-release transient double-buffer on abort/hot-eject (0 B residual guarantee) */
void le720_session_abort(Le720Session *s);

#endif /* KONESTRA_LONGEXP_720X280_H */
