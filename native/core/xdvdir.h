/*
 * hakuX native core — the entries of an XDVDFS directory (xdvdfs.c).
 * Pure: bytes in, entries out (tests/hle/test_xdvdir.c).
 */
#ifndef NATIVE_CORE_XDVDIR_H
#define NATIVE_CORE_XDVDIR_H

#include <stdbool.h>
#include <stdint.h>

/* Walks the directory's tree in order (its names' order): entry gets each one,
 * the bytes at its start (its name's all there), and false from it ends the
 * walk. The tree can be any shape and depth: some tools write it as one chain
 * to the right (Burnout 3's Tracks, 76 entries deep). An entry is visited once
 * at most, whatever the links of a damaged image say. */
void nc_xdvdir_walk(const uint8_t *dir, uint32_t size,
                    bool (*entry)(void *opaque, const uint8_t *e), void *opaque);

#endif
