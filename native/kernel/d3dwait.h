/*
 * hakuX native core — Direct3D's push-buffer waits in a title's code.
 * Pure: bytes in, bytes patched (tests/hle/test_d3dwait.c).
 */
#ifndef NATIVE_KERNEL_D3DWAIT_H
#define NATIVE_KERNEL_D3DWAIT_H

#include <stdbool.h>
#include <stdint.h>

typedef enum NcD3dWait {
    NC_D3D_WAIT_IDLE,       /* CDevice::Init's push-buffer idle check, bypassed */
    NC_D3D_WAIT_FENCE,      /* BlockOnTime's fence wait, bypassed */
    NC_D3D_WAIT_SKIPPED,    /* a fence wait's bytes far from any D3D code: left alone */
} NcD3dWait;

/* How far from an idle check a fence wait may be in a section D3D shares with
 * the title's own code: the library's code is linked together and is smaller. */
#define NC_D3D_NEAR 0x20000u

/* Patches the waits in code[0, len); found (if any) hears of each, by its
 * offset. shared: the section holds the title's own code too (D3D linked into
 * .text), where "cmp reg, 0x2000; jae" alone is as likely a bounds check of the
 * title's: a fence wait is then taken only within NC_D3D_NEAR of an idle check,
 * whose bytes are D3D's alone. Returns how many were patched. */
unsigned nc_d3d_wait_patch(uint8_t *code, uint32_t len, bool shared,
                           void (*found)(void *opaque, uint32_t off, NcD3dWait kind),
                           void *opaque);

#endif
