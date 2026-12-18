/*
 * hakuX native core — the entries of an XDVDFS directory (xdvdir.h).
 */
#include "native/core/xdvdir.h"

#include <stdlib.h>

static uint32_t rd16(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8;
}

void nc_xdvdir_walk(const uint8_t *dir, uint32_t size,
                    bool (*entry)(void *opaque, const uint8_t *e), void *opaque)
{
    /* links are 16-bit, in dwords: each place is on the stack once at most */
    const uint32_t places = size / 4 < 0x10000u ? size / 4 : 0x10000u;
    uint16_t *stack = malloc(places * sizeof(*stack) + 1);
    uint8_t *seen = calloc(places / 8 + 1, 1);
    uint32_t n = 0, at = 0;
    bool down = true;                       /* at is a subtree to go down into */
    while (stack && seen) {
        while (down) {
            const uint32_t off = at * 4;
            if (at >= places || size - off < 14 || (seen[at / 8] >> (at % 8) & 1)) {
                break;
            }
            const uint8_t *e = dir + off;
            const uint32_t left = rd16(e);
            if (left == 0xFFFF && rd16(e + 2) == 0xFFFF && e[12] == 0xFF) {
                break;                      /* a sector's padding */
            }
            seen[at / 8] |= (uint8_t)(1u << (at % 8));
            stack[n++] = (uint16_t)at;
            down = left && left != 0xFFFF;
            at = left;
        }
        if (!n) {
            break;
        }
        const uint32_t off = stack[--n] * 4u;
        const uint8_t *e = dir + off;
        if (size - off - 14 >= e[13] && !entry(opaque, e)) {
            break;
        }
        at = rd16(e + 2);
        down = at && at != 0xFFFF;
    }
    free(seen);
    free(stack);
}
