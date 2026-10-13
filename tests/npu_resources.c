/* SPDX-License-Identifier: MIT */
#include "../src/npu_resources.h"

#include <errno.h>
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

int main(void) {
    struct npu_buffer_allocation core[] = {{1024, 0, 0}, {1024, 0, 0}, {1024, 0, 0}, {1024, 0, 0}};
    CHECK(npu_allocate_buffers(2, 0x400, core, 4) == 0);
    CHECK(core[0].address == 0x400 && core[0].bank == 0);
    CHECK(core[1].address == 0x4000 && core[1].bank == 1);
    CHECK(core[2].address == 0x8000 && core[2].bank == 2);
    CHECK(core[3].address == 0xc000 && core[3].bank == 3);

    struct npu_buffer_allocation mixed[] = {{16, 0, 0}, {4096, 0, 0}, {16, 0, 0}};
    CHECK(npu_allocate_buffers(1, 0, mixed, 3) == 0);
    CHECK(mixed[1].address == 0 && mixed[0].address == 0x10000 && mixed[2].address == 0x20000);

    struct npu_buffer_allocation too_big[] = {{0x4001, 7, 7}};
    CHECK(npu_allocate_buffers(2, 0x400, too_big, 1) == -ENOSPC);
    CHECK(too_big[0].address == 7 && too_big[0].bank == 7);

    struct npu_resources r;
    unsigned id;
    CHECK(npu_resources_init(&r, 1) == 0);
    CHECK(npu_resource_bd(&r, 0, &id) == 0 && id == 0);
    CHECK(npu_resource_bd(&r, 1, &id) == 0 && id == 24);
    CHECK(npu_resource_channel(&r, 1, &id) == 0 && id == 0);
    for (unsigned i = 0; i < 64; ++i) CHECK(npu_resource_lock(&r, &id) == 0 && id == i);
    CHECK(npu_resource_lock(&r, &id) == -ENOSPC);
    return 0;
}
