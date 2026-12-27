/* SPDX-License-Identifier: MIT */
/* Launches a compiled 2D-grid kernel and checks every result. Exercises the
 * second workgroup-id SGPR and a Y dimension larger than one. */
#include <kiln/gpu.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROWS 16u
#define COLS 256u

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
    kiln_gpu_buffer *out = NULL;
    void *map = NULL;
    int r = kiln_gpu_open(NULL, &gpu);
    if (r) { free(image); return r == -ENOENT || r == -EACCES || r == -ENODEV ? 77 : 1; }
    if (kiln_gpu_vendor(gpu) != KILN_GPU_VENDOR_AMD) { free(image); kiln_gpu_close(gpu); return 77; }
    if ((r = kiln_gpu_code_object_load(gpu, image, (uint64_t)size, &object))) goto fail;
    int index = kiln_gpu_code_object_find_kernel(object, "grid2d");
    if (index < 0) { r = index; goto fail; }

    const uint64_t bytes = ROWS * COLS * sizeof(uint32_t);
    if ((r = kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &out))) goto fail;
    if ((r = kiln_gpu_buffer_map(out, &map))) goto fail;
    memset(map, 0xcd, bytes);
    if ((r = kiln_gpu_buffer_unmap(out))) goto fail;

    unsigned char kernarg[16];
    uint32_t rows_arg = ROWS, cols_arg = COLS;
    struct kiln_gpu_kernel_arg_value values[] = {
        { .buffer = out }, { .data = &rows_arg }, { .data = &cols_arg },
    };
    if ((r = kiln_gpu_kernel_pack_kernarg(object, index, values, 3, kernarg, sizeof(kernarg))))
        goto fail;
    kiln_gpu_buffer *buffers[] = { out };
    struct kiln_gpu_kernel kernel = {
        .kernel_index = index, .workgroup_size = { 16, 1, 1 },
        .grid_workgroups = { COLS / 16, ROWS, 1 }, .kernarg = kernarg,
        .buffers = buffers, .buffer_count = 1 };
    if ((r = kiln_gpu_launch_kernel(gpu, object, &kernel))) goto fail;
    if ((r = kiln_gpu_buffer_map(out, &map))) goto fail;
    for (uint32_t y = 0; y < ROWS; ++y) {
        for (uint32_t x = 0; x < COLS; ++x) {
            uint32_t want = y * 1000u + x;
            if (((uint32_t *)map)[y * COLS + x] != want) {
                fprintf(stderr, "out[%u][%u] = 0x%08x, want 0x%08x\n", y, x,
                        ((uint32_t *)map)[y * COLS + x], want);
                r = -EIO; goto fail;
            }
        }
    }
    if ((r = kiln_gpu_buffer_unmap(out))) goto fail;
    printf("PASS: launched compiled 2D kernel 'grid2d' over %ux%u elements\n", ROWS, COLS);

    free(image); kiln_gpu_code_object_free(object);
    kiln_gpu_buffer_free(out); kiln_gpu_close(gpu);
    return 0;
fail:
    if (r != -ENOTSUP) fprintf(stderr, "gpu 2D kernel failed: %d\n", r);
    free(image); kiln_gpu_code_object_free(object);
    kiln_gpu_buffer_free(out); kiln_gpu_close(gpu);
    return r == -ENOTSUP ? 77 : 1;
}
