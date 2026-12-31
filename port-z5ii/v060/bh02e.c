// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Z5II C120. The guarded match loop has already locked the bank and validated
 * each non-null slot at B+0xd00 (unique eye index, head, positive extents). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { int16_t x, y, w, h; } Box;
typedef struct { uint64_t head; Box box; uint64_t stamp; } Match;
typedef struct { uint32_t eye, head, reserved, part, role; } Row;
typedef struct { Row rows[100]; uint32_t n; } List;
typedef struct { uint8_t pad[0xd8]; int16_t rank; uint8_t tail[0x2e0-0xda]; } Track;

_Static_assert(sizeof(Match) == 24 && sizeof(Track) == 736 && offsetof(List, n) == 2000, "C120");

static int low(int a, int b) { return a < b ? a : b; }
static int high(int a, int b) { return a > b ? a : b; }

/* Center equality or overlap covering at least half of the smaller eye.
 * Extents are positive i16, so even twice the intersection fits in int. */
static bool duplicate(Box a, Box b) {
    if (a.x == b.x && a.y == b.y) return true;
    int x = a.x - a.w/2, y = a.y - a.h/2, u = b.x - b.w/2, v = b.y - b.h/2;
    int w = low(x+a.w, u+b.w) - high(x, u);
    int h = low(y+a.h, v+b.h) - high(y, v);
    return w > 0 && h > 0 && 2*w*h >= low(a.w*a.h, b.w*b.h);
}

void bh02e_dedup(Match *m, const Track *t, List *l) {
    if (l->n < 2 || l->n > 100) return;
    unsigned left = 0, drop = 0;
    for (unsigned i = 0; i < 26; i++)
        if (m[i].head) left |= 1u << i;
    if (!(left & (left-1u))) return;
    for (unsigned i = 0; i < l->n; i++)
        if (l->rows[i].eye >= 26) return;

    /* Keep the highest rank first. Equal ranks favor the lower track index.
     * Defer all writes until the entire selection has succeeded. */
    while (left & (left-1u)) {
        int best = -1;
        unsigned a = 0;
        for (unsigned i = 0; i < 26; i++) {
            if ((left >> i & 1u) && t[i].rank > best) {
                a = i;
                best = t[i].rank;
            }
        }
        if (best < 0) return;
        left &= ~(1u << a);
        for (unsigned j = 0; j < 26; j++) {
            if ((left >> j & 1u) && m[j].head == m[a].head && duplicate(m[a].box, m[j].box)) {
                drop |= 1u << j;
                left &= ~(1u << j);
            }
        }
    }
    if (!drop) return;
    unsigned count = 0;
    for (unsigned i = 0; i < l->n; i++) {
        unsigned eye = l->rows[i].eye;
        if (drop >> eye & 1u) m[eye].head = 0;
        else {
            if (count != i) l->rows[count] = l->rows[i];
            count++;
        }
    }
    l->n = count;
}
