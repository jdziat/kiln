/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_NPU_PLACED_H
#define AMDOSS_NPU_PLACED_H
#include <stddef.h>
#include <stdint.h>

enum { NPU_PLACED_TILES = 48, NPU_PLACED_FIFOS = 96, NPU_PLACED_LINKS = 48,
       NPU_PLACED_NAME = 96 };
struct npu_placed_tile {
    char name[NPU_PLACED_NAME];
    unsigned col, row;
    int core; /* 0: no core; else 1 + position among the aie.core ops */
};
struct npu_placed_fifo {
    char name[NPU_PLACED_NAME];
    unsigned producer, consumer, depth, elements, bits;
    char type[8];
};
struct npu_placed_link { unsigned input, output; };
struct npu_placed {
    char device[16];
    unsigned columns;
    struct npu_placed_tile tiles[NPU_PLACED_TILES];
    struct npu_placed_fifo fifos[NPU_PLACED_FIFOS];
    struct npu_placed_link links[NPU_PLACED_LINKS];
    size_t tile_count, fifo_count, link_count;
    /* Byte span in caller-owned input, including the runtime_sequence op.
     * Runtime lowering is a separate phase; this parser balances its region
     * but does not claim to validate the operations inside it. */
    size_t runtime_offset, runtime_size;
};

/* Parse the assembly-core subset of placed MLIR. Unsupported constructs fail
 * explicitly: single-consumer static FIFOs, one-to-one zero-offset memtile
 * links, and empty core regions are supported. Output is NULL on failure.
 * Diagnostic contains a byte offset; caller frees a successful result. */
int npu_placed_parse(const char *text, size_t size, struct npu_placed **out,
                      char *diagnostic, size_t diagnostic_size);
#endif
