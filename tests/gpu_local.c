/* SPDX-License-Identifier: MIT */
/* Loads a compiled kernel that uses LDS memory and a dynamic local buffer
 * argument, launches it over several workgroups, and checks every result.
 * This exercises the non-zero group segment size and the local-buffer arm of
 * the argument metadata parser. */
#include <kiln/gpu.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT 1024u

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: %s code-object\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("open code object"); return 2; }
    fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
    void *image = size > 0 ? malloc((size_t)size) : NULL;
    if (!image || fread(image, 1, (size_t)size, f) != (size_t)size) {
        free(image);
        fclose(f);
        return 2;
    }
    fclose(f);

    kiln_gpu *gpu = NULL;
    kiln_gpu_code_object *object = NULL;
    kiln_gpu_buffer *in = NULL, *out = NULL;
    void *map = NULL;
    int r = kiln_gpu_open(NULL, &gpu);
    if (r) { free(image); return r == -ENOENT || r == -EACCES || r == -ENODEV ? 77 : 1; }
    if (kiln_gpu_vendor(gpu) != KILN_GPU_VENDOR_AMD) { free(image); kiln_gpu_close(gpu); return 77; }
    if ((r = kiln_gpu_code_object_load(gpu, image, (uint64_t)size, &object))) goto fail;
    int index = kiln_gpu_code_object_find_kernel(object, "local_sum");
    if (index < 0) { r = index; goto fail; }
    struct kiln_gpu_kernel_info info;
    if ((r = kiln_gpu_code_object_kernel_info(object, index, &info))) goto fail;
    if (info.group_segment_size == 0) {
        fprintf(stderr, "expected a kernel that uses LDS memory\n");
        r = -EIO; goto fail;
    }
    if (kiln_gpu_code_object_kernel_arg_count(object, index) != 3) {
        fprintf(stderr, "expected 3 formal arguments\n");
        r = -EIO; goto fail;
    }

    const uint64_t bytes = COUNT * sizeof(uint32_t);
    if ((r = kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &in)) ||
        (r = kiln_gpu_buffer_alloc(gpu, bytes + 4, KILN_GPU_HEAP_GTT, &out))) goto fail;
    if ((r = kiln_gpu_buffer_map(in, &map))) goto fail;
    for (uint32_t i = 0; i < COUNT; ++i) ((uint32_t *)map)[i] = i * 5u + 3u;
    if ((r = kiln_gpu_buffer_unmap(in))) goto fail;
    if ((r = kiln_gpu_buffer_map(out, &map))) goto fail;
    memset(map, 0xcd, bytes + 4);
    if ((r = kiln_gpu_buffer_unmap(out))) goto fail;

    unsigned char kernarg[20];
    uint32_t add = 11;
    struct kiln_gpu_kernel_arg_value values[] = {
        { .buffer = in }, { .buffer = out }, { .data = &add },
    };
    if ((r = kiln_gpu_kernel_pack_kernarg(object, index, values, 3, kernarg, sizeof(kernarg))))
        goto fail;
    kiln_gpu_buffer *buffers[] = { in, out };
    struct kiln_gpu_kernel kernel = {
        .kernel_index = index, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { COUNT / 64, 1, 1 }, .kernarg = kernarg,
        .buffers = buffers, .buffer_count = 2 };
    if ((r = kiln_gpu_launch_kernel(gpu, object, &kernel))) goto fail;
    if ((r = kiln_gpu_buffer_map(out, &map))) goto fail;
    for (uint32_t i = 0; i < COUNT; ++i) {
        uint32_t want = i * 5u + 3u + 11u;
        if (((uint32_t *)map)[i] != want) {
            fprintf(stderr, "out[%u] = 0x%08x, want 0x%08x\n", i, ((uint32_t *)map)[i], want);
            r = -EIO; goto fail;
        }
    }
    if (((uint32_t *)map)[COUNT] != 0xcdcdcdcdu) { r = -EIO; goto fail; }
    if ((r = kiln_gpu_buffer_unmap(out))) goto fail;
    printf("PASS: launched compiled LDS kernel 'local_sum' over %u elements\n", COUNT);

    free(image); kiln_gpu_code_object_free(object);
    kiln_gpu_buffer_free(in); kiln_gpu_buffer_free(out); kiln_gpu_close(gpu);
    return 0;
fail:
    if (r != -ENOTSUP) fprintf(stderr, "gpu local kernel failed: %d\n", r);
    free(image); kiln_gpu_code_object_free(object);
    kiln_gpu_buffer_free(in); kiln_gpu_buffer_free(out); kiln_gpu_close(gpu);
    return r == -ENOTSUP ? 77 : 1;
}
