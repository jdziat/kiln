/* SPDX-License-Identifier: MIT */
/* Loads a compiled AMDHSA code object, launches "vadd" over 100003 elements
 * and checks every result and the out-of-bounds guard. */
#include <kiln/gpu.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT 100003u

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
    kiln_gpu_buffer *a = NULL, *b = NULL, *c = NULL;
    void *map = NULL;
    int r = kiln_gpu_open(NULL, &gpu);
    if (r) {
        free(image);
        return r == -ENOENT || r == -EACCES || r == -ENODEV ? 77 : 1;
    }
    if (kiln_gpu_vendor(gpu) != KILN_GPU_VENDOR_AMD) { free(image); kiln_gpu_close(gpu); return 77; }
    if ((r = kiln_gpu_code_object_load(gpu, image, (uint64_t)size, &object))) goto fail;
    free(image); image = NULL;

    int index = kiln_gpu_code_object_find_kernel(object, "vadd");
    if (index < 0) { r = index; goto fail; }
    struct kiln_gpu_kernel_info info;
    if ((r = kiln_gpu_code_object_kernel_info(object, index, &info))) goto fail;
    if (info.kernarg_size != 28 || info.wavefront_size != 32 || info.vgpr_count == 0) {
        fprintf(stderr, "unexpected kernel info: kernarg %llu wave %u vgpr %u\n",
                (unsigned long long)info.kernarg_size, info.wavefront_size, info.vgpr_count);
        r = -EIO; goto fail;
    }
    if (!info.max_flat_workgroup_size) {
        fprintf(stderr, "metadata did not report a max workgroup size\n");
        r = -EIO; goto fail;
    }

    /* The compiler's metadata note should describe three global-buffer
     * pointers followed by the by-value count, in declaration order. */
    int arg_count = kiln_gpu_code_object_kernel_arg_count(object, index);
    if (arg_count != 4) {
        fprintf(stderr, "expected 4 formal arguments, got %d\n", arg_count);
        r = -EIO; goto fail;
    }
    static const struct { uint32_t kind, offset, size; } want_args[] = {
        { KILN_GPU_ARG_GLOBAL_BUFFER, 0, 8 },
        { KILN_GPU_ARG_GLOBAL_BUFFER, 8, 8 },
        { KILN_GPU_ARG_GLOBAL_BUFFER, 16, 8 },
        { KILN_GPU_ARG_BY_VALUE, 24, 4 },
    };
    for (int i = 0; i < arg_count; ++i) {
        struct kiln_gpu_kernel_arg arg;
        if ((r = kiln_gpu_code_object_kernel_arg_info(object, index, i, &arg))) goto fail;
        if (arg.kind != want_args[i].kind || arg.offset != want_args[i].offset ||
            arg.size != want_args[i].size) {
            fprintf(stderr, "arg %d = kind %u offset %u size %u\n", i, arg.kind, arg.offset, arg.size);
            r = -EIO; goto fail;
        }
    }

    const uint64_t bytes = COUNT * sizeof(uint32_t);
    if ((r = kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &a)) ||
        (r = kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &b)) ||
        (r = kiln_gpu_buffer_alloc(gpu, bytes + 4, KILN_GPU_HEAP_VRAM, &c))) goto fail;
    if ((r = kiln_gpu_buffer_map(a, &map))) goto fail;
    for (uint32_t i = 0; i < COUNT; ++i) ((uint32_t *)map)[i] = i * 7u + 1u;
    if ((r = kiln_gpu_buffer_unmap(a)) || (r = kiln_gpu_buffer_map(b, &map))) goto fail;
    for (uint32_t i = 0; i < COUNT; ++i) ((uint32_t *)map)[i] = 0x20000000u - i;
    if ((r = kiln_gpu_buffer_unmap(b)) || (r = kiln_gpu_buffer_map(c, &map))) goto fail;
    memset(map, 0xcd, bytes + 4);
    if ((r = kiln_gpu_buffer_unmap(c))) goto fail;

    unsigned char kernarg[28];
    uint32_t n = COUNT;
    struct kiln_gpu_kernel_arg_value values[] = {
        { .buffer = a }, { .buffer = b }, { .buffer = c }, { .data = &n },
    };
    if ((r = kiln_gpu_kernel_pack_kernarg(object, index, values, 4, kernarg, sizeof(kernarg))))
        goto fail;
    kiln_gpu_buffer *buffers[] = { a, b, c };
    struct kiln_gpu_kernel kernel = {
        .kernel_index = index, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { (COUNT + 63) / 64, 1, 1 }, .kernarg = &kernarg,
        .buffers = buffers, .buffer_count = 3 };
    /* A workgroup larger than the kernel's declared maximum must be refused. */
    struct kiln_gpu_kernel too_big = kernel;
    too_big.workgroup_size[0] = info.max_flat_workgroup_size + 1;
    if (kiln_gpu_launch_kernel(gpu, object, &too_big) != -EINVAL) {
        fprintf(stderr, "oversized workgroup was not rejected\n");
        r = -EIO; goto fail;
    }
    if ((r = kiln_gpu_launch_kernel(gpu, object, &kernel))) goto fail;
    if ((r = kiln_gpu_buffer_map(c, &map))) goto fail;
    for (uint32_t i = 0; i < COUNT; ++i) {
        uint32_t want = i * 7u + 1u + 0x20000000u - i;
        if (((uint32_t *)map)[i] != want) {
            fprintf(stderr, "c[%u] = 0x%08x, want 0x%08x\n", i, ((uint32_t *)map)[i], want);
            r = -EIO; goto fail;
        }
    }
    if (((uint32_t *)map)[COUNT] != 0xcdcdcdcdu) { r = -EIO; goto fail; }
    if ((r = kiln_gpu_buffer_unmap(c))) goto fail;
    printf("PASS: launched compiled kernel '%s' over %u elements\n", info.name, COUNT);

    kiln_gpu_code_object_free(object); kiln_gpu_buffer_free(c);
    kiln_gpu_buffer_free(b); kiln_gpu_buffer_free(a); kiln_gpu_close(gpu);
    return 0;
fail:
    if (r != -ENOTSUP) fprintf(stderr, "gpu kernel failed: %d\n", r);
    free(image); kiln_gpu_code_object_free(object); kiln_gpu_buffer_free(c);
    kiln_gpu_buffer_free(b); kiln_gpu_buffer_free(a); kiln_gpu_close(gpu);
    return r == -ENOTSUP ? 77 : 1;
}
