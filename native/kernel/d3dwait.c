/*
 * hakuX native core — Direct3D's push-buffer waits in a title's code (d3dwait.h).
 */
#include "native/kernel/d3dwait.h"

#include <string.h>

#define MAX_IDLE 64u

/* CDevice::Init's idle check after KickOff:
 *   test reg, 0x0FFFFFFF       ; F7 C0..C7 FF FF FF 0F (not esp)
 *   pop reg                    ; 58..5F, any number
 *   je  +offset                ; 74 ?? -> EB ?? (jmp short)
 *                              ; 0F 84 rel32 -> 90 E9 rel32 (nop, jmp near)
 *   jne -offset                ; 75 ?? backwards: a spin -> 90 90 */
static bool idle_check(uint8_t *p, uint32_t left, uint32_t *jump)
{
    static const uint8_t k_mask[4] = {0xFF, 0xFF, 0xFF, 0x0F};
    if (left < 8 || p[0] != 0xF7 || (p[1] & 0xF8) != 0xC0 || p[1] == 0xC4 ||
        memcmp(p + 2, k_mask, sizeof(k_mask))) {
        return false;
    }
    uint32_t n = 6;
    while (n < left && p[n] >= 0x58 && p[n] <= 0x5F) {
        n++;
    }
    if (left - n < 2) {
        return false;
    }
    if (p[n] == 0x74) {
        p[n] = 0xEB;
    } else if (left - n >= 6 && p[n] == 0x0F && p[n + 1] == 0x84) {
        p[n] = 0x90;
        p[n + 1] = 0xE9;
    } else if (p[n] == 0x75 && (p[n + 1] & 0x80)) {
        memset(p + n, 0x90, 2);
    } else {
        return false;
    }
    *jump = n;
    return true;
}

/* D3D::BlockOnTime's fence wait; its jump's offset and length, 0 for other code:
 *   cmp eax, 0x2000            ; 3D 00 20 00 00
 *   cmp reg, 0x2000            ; 81 F9..FF 00 20 00 00 (not esp)
 *   jae offset                 ; 73 ?? or 0F 83 rel32 -> nops */
static uint32_t fence_wait(const uint8_t *p, uint32_t left, uint32_t *jump)
{
    static const uint8_t k_2000[4] = {0x00, 0x20, 0x00, 0x00};
    uint32_t n;
    if (left >= 7 && p[0] == 0x3D && !memcmp(p + 1, k_2000, sizeof(k_2000))) {
        n = 5;
    } else if (left >= 8 && p[0] == 0x81 && p[1] >= 0xF9 && p[1] != 0xFC &&
               !memcmp(p + 2, k_2000, sizeof(k_2000))) {
        n = 6;
    } else {
        return 0;
    }
    *jump = n;
    if (p[n] == 0x73) {
        return 2;
    }
    return left - n >= 6 && p[n] == 0x0F && p[n + 1] == 0x83 ? 6 : 0;
}

unsigned nc_d3d_wait_patch(uint8_t *code, uint32_t len, bool shared,
                           void (*found)(void *opaque, uint32_t off, NcD3dWait kind),
                           void *opaque)
{
    uint32_t idle[MAX_IDLE], nidle = 0, jump;
    unsigned patched = 0;
    for (uint32_t i = 0; i < len; i++) {
        if (idle_check(code + i, len - i, &jump)) {
            if (nidle < MAX_IDLE) {
                idle[nidle++] = i;
            }
            patched++;
            if (found) {
                found(opaque, i + jump, NC_D3D_WAIT_IDLE);
            }
        }
    }
    for (uint32_t i = 0; i < len; i++) {
        const uint32_t n = fence_wait(code + i, len - i, &jump);
        if (!n) {
            continue;
        }
        bool d3d = !shared;
        for (uint32_t k = 0; k < nidle && !d3d; k++) {
            d3d = (i > idle[k] ? i - idle[k] : idle[k] - i) <= NC_D3D_NEAR;
        }
        if (d3d) {
            memset(code + i + jump, 0x90, n);
            patched++;
        }
        if (found) {
            found(opaque, i + jump, d3d ? NC_D3D_WAIT_FENCE : NC_D3D_WAIT_SKIPPED);
        }
    }
    return patched;
}
