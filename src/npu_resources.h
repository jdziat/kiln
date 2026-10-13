/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_NPU_RESOURCES_H
#define AMDOSS_NPU_RESOURCES_H

#include <stddef.h>
#include <stdint.h>

/* Private AIE2P physical-design allocator. One instance per tile. */
struct npu_resources {
    unsigned row;
    uint64_t locks, bds;
    unsigned channels[2]; /* S2MM, MM2S */
};

struct npu_buffer_allocation {
    uint32_t size;
    uint32_t address;
    unsigned bank;
};

int npu_resources_init(struct npu_resources *r, unsigned row);
int npu_resource_lock(struct npu_resources *r, unsigned *id);
int npu_resource_channel(struct npu_resources *r, unsigned direction, unsigned *id);
int npu_resource_bd(struct npu_resources *r, unsigned channel, unsigned *id);

/* Size-descending, stable for ties, round-robin bank allocation. Input order
 * is physical buffer declaration order. Failure leaves all outputs unchanged.
 * Stack space is reserved at the start of bank zero on compute tiles. */
int npu_allocate_buffers(unsigned row, uint32_t stack_size,
                         struct npu_buffer_allocation *buffers, size_t count);

#endif
