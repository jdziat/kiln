/* SPDX-License-Identifier: MIT */
#include "npu_resources.h"

#include <errno.h>
#include <stdlib.h>

int npu_resources_init(struct npu_resources *r, unsigned row) {
    if (!r || row > 5) return -EINVAL;
    *r = (struct npu_resources){.row = row};
    return 0;
}

static int take_bit(uint64_t *used, unsigned first, unsigned end, unsigned *id) {
    for (unsigned i = first; i < end; ++i) {
        uint64_t bit = UINT64_C(1) << i;
        if (!(*used & bit)) {
            *used |= bit;
            *id = i;
            return 0;
        }
    }
    return -ENOSPC;
}

int npu_resource_lock(struct npu_resources *r, unsigned *id) {
    if (!r || !id || r->row > 5) return -EINVAL;
    return take_bit(&r->locks, 0, r->row == 1 ? 64 : 16, id);
}

int npu_resource_channel(struct npu_resources *r, unsigned direction, unsigned *id) {
    if (!r || !id || r->row > 5 || direction > 1) return -EINVAL;
    unsigned limit = r->row == 1 ? 6 : 2;
    for (unsigned i = 0; i < limit; ++i) {
        if (!(r->channels[direction] & (1u << i))) {
            r->channels[direction] |= 1u << i;
            *id = i;
            return 0;
        }
    }
    return -ENOSPC;
}

int npu_resource_bd(struct npu_resources *r, unsigned channel, unsigned *id) {
    if (!r || !id || r->row > 5 || channel >= (r->row == 1 ? 6u : 2u))
        return -EINVAL;
    /* Memtile channels share two pools, selected by channel parity. */
    unsigned first = r->row == 1 && (channel & 1) ? 24 : 0;
    unsigned end = r->row == 1 ? first + 24 : 16;
    return take_bit(&r->bds, first, end, id);
}

struct buffer_order {
    size_t index;
    uint32_t size, address;
    unsigned bank;
};

static int larger_first(const void *a, const void *b) {
    const struct buffer_order *x = a, *y = b;
    if (x->size != y->size) return x->size > y->size ? -1 : 1;
    return (x->index > y->index) - (x->index < y->index);
}

int npu_allocate_buffers(unsigned row, uint32_t stack_size,
                         struct npu_buffer_allocation *buffers, size_t count) {
    if (row > 5 || (!buffers && count) || (row < 2 && stack_size)) return -EINVAL;
    if (!row) return count ? -EINVAL : 0;
    unsigned banks = row == 1 ? 8 : 4;
    uint32_t bank_size = row == 1 ? 0x10000 : 0x4000;
    if (stack_size > bank_size) return -ENOSPC;
    if (!count) return 0;
    if (count > SIZE_MAX / sizeof(struct buffer_order)) return -EOVERFLOW;
    struct buffer_order *order = malloc(count * sizeof(*order));
    if (!order) return -ENOMEM;
    int rc = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!buffers[i].size) { rc = -EINVAL; goto done; }
        order[i] = (struct buffer_order){.index = i, .size = buffers[i].size};
    }
    qsort(order, count, sizeof(*order), larger_first);
    uint32_t next[8];
    for (unsigned b = 0; b < banks; ++b) next[b] = b * bank_size;
    next[0] += stack_size;
    unsigned start = 0;
    for (size_t i = 0; i < count; ++i) {
        unsigned attempt;
        for (attempt = 0; attempt < banks; ++attempt) {
            unsigned b = (start + attempt) % banks;
            /* Subtract before comparing so hostile sizes cannot wrap. */
            if (order[i].size > (b + 1) * bank_size - next[b]) continue;
            order[i].address = next[b];
            order[i].bank = b;
            next[b] += order[i].size;
            start = (b + 1) % banks;
            break;
        }
        if (attempt == banks) { rc = -ENOSPC; goto done; }
    }
    for (size_t i = 0; i < count; ++i) {
        buffers[order[i].index].address = order[i].address;
        buffers[order[i].index].bank = order[i].bank;
    }
done:
    free(order);
    return rc;
}
