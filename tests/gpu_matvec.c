/* SPDX-License-Identifier: MIT */
/* Runs a kernel written in the kiln assembler (tests/kernels/matvec.kiln.s),
 * not compiled from C: y = A x for a 997 x 96 matrix. Inputs are small
 * integers so the fused multiply-adds are exact and the result is compared
 * bit for bit. A row count that is not a multiple of the workgroup size
 * checks the exec-mask guard, and a canary word after y checks its bounds. */
#include <kiln/gpu.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ROWS = 997, COLS = 96 };

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: %s code-object\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("open code object"); return 2; }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (size <= 0) { fclose(f); return 2; }
    fseek(f, 0, SEEK_SET);
    void *image = malloc((size_t)size);
    if (!image || fread(image, 1, (size_t)size, f) != (size_t)size) {
        free(image);
        fclose(f);
        return 2;
    }
    fclose(f);

    kiln_gpu *gpu = NULL;
    kiln_gpu_code_object *object = NULL;
    kiln_gpu_buffer *a = NULL, *x = NULL, *y = NULL;
    void *map = NULL;
    int r = kiln_gpu_open(NULL, &gpu);
    if (r) {
        free(image);
        return r == -ENOENT || r == -EACCES || r == -ENODEV ? 77 : 1;
    }
    if (kiln_gpu_vendor(gpu) != KILN_GPU_VENDOR_AMD) { free(image); kiln_gpu_close(gpu); return 77; }
    if ((r = kiln_gpu_code_object_load(gpu, image, (uint64_t)size, &object))) goto fail;
    free(image); image = NULL;
    int index = kiln_gpu_code_object_find_kernel(object, "matvec");
    if (index < 0) { r = index; goto fail; }

    if ((r = kiln_gpu_buffer_alloc(gpu, ROWS * COLS * 4, KILN_GPU_HEAP_GTT, &a)) ||
        (r = kiln_gpu_buffer_alloc(gpu, COLS * 4, KILN_GPU_HEAP_GTT, &x)) ||
        (r = kiln_gpu_buffer_alloc(gpu, (ROWS + 1) * 4, KILN_GPU_HEAP_VRAM, &y))) goto fail;
    if ((r = kiln_gpu_buffer_map(a, &map))) goto fail;
    for (uint32_t i = 0; i < ROWS; ++i)
        for (uint32_t k = 0; k < COLS; ++k) ((float *)map)[i * COLS + k] = (float)((int)((i * 5u + k * 3u) % 11u) - 5);
    if ((r = kiln_gpu_buffer_unmap(a)) || (r = kiln_gpu_buffer_map(x, &map))) goto fail;
    for (uint32_t k = 0; k < COLS; ++k) ((float *)map)[k] = (float)((int)((k * 7u) % 13u) - 6);
    if ((r = kiln_gpu_buffer_unmap(x)) || (r = kiln_gpu_buffer_map(y, &map))) goto fail;
    memset(map, 0xcd, (ROWS + 1) * 4);
    if ((r = kiln_gpu_buffer_unmap(y))) goto fail;

    unsigned char kernarg[32];
    uint32_t k_value = COLS, n_value = ROWS;
    struct kiln_gpu_kernel_arg_value values[] = {
        { .buffer = a }, { .buffer = x }, { .buffer = y }, { .data = &k_value }, { .data = &n_value },
    };
    if ((r = kiln_gpu_kernel_pack_kernarg(object, index, values, 5, kernarg, sizeof(kernarg)))) goto fail;
    kiln_gpu_buffer *buffers[] = { a, x, y };
    struct kiln_gpu_kernel kernel = {
        .kernel_index = index, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { (ROWS + 63) / 64, 1, 1 }, .kernarg = &kernarg,
        .buffers = buffers, .buffer_count = 3 };
    if ((r = kiln_gpu_launch_kernel(gpu, object, &kernel))) goto fail;

    if ((r = kiln_gpu_buffer_map(y, &map))) goto fail;
    for (uint32_t i = 0; i < ROWS; ++i) {
        int want = 0;
        for (uint32_t k = 0; k < COLS; ++k)
            want += ((int)((i * 5u + k * 3u) % 11u) - 5) * ((int)((k * 7u) % 13u) - 6);
        if (((float *)map)[i] != (float)want) {
            fprintf(stderr, "y[%u] = %g, want %d\n", i, ((float *)map)[i], want);
            r = -EIO; goto fail;
        }
    }
    if (((uint32_t *)map)[ROWS] != 0xcdcdcdcdu) {
        fprintf(stderr, "kernel wrote past the last row\n");
        r = -EIO; goto fail;
    }
    if ((r = kiln_gpu_buffer_unmap(y))) goto fail;
    printf("PASS: hand-written matvec kernel computed %d x %d\n", ROWS, COLS);
    kiln_gpu_code_object_free(object); kiln_gpu_buffer_free(y);
    kiln_gpu_buffer_free(x); kiln_gpu_buffer_free(a); kiln_gpu_close(gpu);
    return 0;
fail:
    if (r != -ENOTSUP) fprintf(stderr, "gpu matvec failed: %d\n", r);
    free(image); kiln_gpu_code_object_free(object); kiln_gpu_buffer_free(y);
    kiln_gpu_buffer_free(x); kiln_gpu_buffer_free(a); kiln_gpu_close(gpu);
    return r == -ENOTSUP ? 77 : 1;
}
