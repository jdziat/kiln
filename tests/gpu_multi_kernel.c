/* SPDX-License-Identifier: MIT */
/* Loads a code object with two kernels, launches each and checks the results. */
#include <kiln/gpu.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT 256u

static int launch_fill(kiln_gpu *gpu, kiln_gpu_code_object *object, const char *name,
                       kiln_gpu_buffer *c, uint32_t *first_out, uint32_t *last_out) {
    int index = kiln_gpu_code_object_find_kernel(object, name);
    if (index < 0) return index;
    struct kiln_gpu_kernel_info info;
    int r = kiln_gpu_code_object_kernel_info(object, index, &info);
    if (r) return r;
    if (info.kernarg_size != 8) return -EIO;
    if (kiln_gpu_code_object_kernel_arg_count(object, index) != 1) return -EIO;
    struct kiln_gpu_kernel_arg arg;
    if ((r = kiln_gpu_code_object_kernel_arg_info(object, index, 0, &arg))) return r;
    if (arg.kind != KILN_GPU_ARG_GLOBAL_BUFFER || arg.offset != 0 || arg.size != 8)
        return -EIO;
    unsigned char kernarg[8];
    struct kiln_gpu_kernel_arg_value value = { .buffer = c };
    if ((r = kiln_gpu_kernel_pack_kernarg(object, index, &value, 1, kernarg, sizeof(kernarg))))
        return r;
    kiln_gpu_buffer *buffers[] = { c };
    struct kiln_gpu_kernel kernel = {
        .kernel_index = index, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { COUNT / 64, 1, 1 }, .kernarg = kernarg,
        .buffers = buffers, .buffer_count = 1 };
    if ((r = kiln_gpu_launch_kernel(gpu, object, &kernel))) return r;
    void *map = NULL;
    if ((r = kiln_gpu_buffer_map(c, &map))) return r;
    *first_out = ((uint32_t *)map)[0];
    *last_out = ((uint32_t *)map)[COUNT - 1];
    return kiln_gpu_buffer_unmap(c);
}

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
    kiln_gpu_buffer *c = NULL;
    int r = kiln_gpu_open(NULL, &gpu);
    if (r) {
        free(image);
        return r == -ENOENT || r == -EACCES || r == -ENODEV ? 77 : 1;
    }
    if (kiln_gpu_vendor(gpu) != KILN_GPU_VENDOR_AMD) { free(image); kiln_gpu_close(gpu); return 77; }
    if ((r = kiln_gpu_code_object_load(gpu, image, (uint64_t)size, &object))) goto fail;
    free(image); image = NULL;
    if (kiln_gpu_code_object_kernel_count(object) != 2) { r = -EIO; goto fail; }
    if (kiln_gpu_code_object_find_kernel(object, "fill_b") != 1) { r = -EIO; goto fail; }
    if ((r = kiln_gpu_buffer_alloc(gpu, COUNT * 4, KILN_GPU_HEAP_GTT, &c))) goto fail;
    void *map = NULL;
    if ((r = kiln_gpu_buffer_map(c, &map))) goto fail;
    memset(map, 0xcd, COUNT * 4);
    if ((r = kiln_gpu_buffer_unmap(c))) goto fail;

    uint32_t first = 0, last = 0;
    if ((r = launch_fill(gpu, object, "fill_a", c, &first, &last))) goto fail;
    if (first != 1u || last != COUNT) { r = -EIO; goto fail; }
    if ((r = launch_fill(gpu, object, "fill_b", c, &first, &last))) goto fail;
    if (first != 0x100u || last != 0x100u + COUNT - 1u) { r = -EIO; goto fail; }
    printf("PASS: launched both kernels in a multi-kernel code object\n");

    kiln_gpu_code_object_free(object); kiln_gpu_buffer_free(c); kiln_gpu_close(gpu);
    return 0;
fail:
    if (r != -ENOTSUP) fprintf(stderr, "gpu multi-kernel failed: %d\n", r);
    free(image); kiln_gpu_code_object_free(object); kiln_gpu_buffer_free(c);
    kiln_gpu_close(gpu);
    return r == -ENOTSUP ? 77 : 1;
}
