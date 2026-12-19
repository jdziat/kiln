/* SPDX-License-Identifier: MIT */
/* Loads a code object with two kernels, launches each and checks the results. */
#include <amdoss/gpu.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT 256u

static int launch_fill(amdoss_gpu *gpu, amdoss_gpu_code_object *object, const char *name,
                       amdoss_gpu_buffer *c, uint32_t *first_out, uint32_t *last_out) {
    int index = amdoss_gpu_code_object_find_kernel(object, name);
    if (index < 0) return index;
    struct amdoss_gpu_kernel_info info;
    int r = amdoss_gpu_code_object_kernel_info(object, index, &info);
    if (r) return r;
    if (info.kernarg_size != 8) return -EIO;
    if (amdoss_gpu_code_object_kernel_arg_count(object, index) != 1) return -EIO;
    struct amdoss_gpu_kernel_arg arg;
    if ((r = amdoss_gpu_code_object_kernel_arg_info(object, index, 0, &arg))) return r;
    if (arg.kind != AMDOSS_GPU_ARG_GLOBAL_BUFFER || arg.offset != 0 || arg.size != 8)
        return -EIO;
    unsigned char kernarg[8];
    struct amdoss_gpu_kernel_arg_value value = { .buffer = c };
    if ((r = amdoss_gpu_kernel_pack_kernarg(object, index, &value, 1, kernarg, sizeof(kernarg))))
        return r;
    amdoss_gpu_buffer *buffers[] = { c };
    struct amdoss_gpu_kernel kernel = {
        .kernel_index = index, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { COUNT / 64, 1, 1 }, .kernarg = kernarg,
        .buffers = buffers, .buffer_count = 1 };
    if ((r = amdoss_gpu_launch_kernel(gpu, object, &kernel))) return r;
    void *map = NULL;
    if ((r = amdoss_gpu_buffer_map(c, &map))) return r;
    *first_out = ((uint32_t *)map)[0];
    *last_out = ((uint32_t *)map)[COUNT - 1];
    return amdoss_gpu_buffer_unmap(c);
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

    amdoss_gpu *gpu = NULL;
    amdoss_gpu_code_object *object = NULL;
    amdoss_gpu_buffer *c = NULL;
    int r = amdoss_gpu_open(NULL, &gpu);
    if (r) {
        free(image);
        return r == -ENOENT || r == -EACCES || r == -ENODEV ? 77 : 1;
    }
    if ((r = amdoss_gpu_code_object_load(gpu, image, (uint64_t)size, &object))) goto fail;
    free(image); image = NULL;
    if (amdoss_gpu_code_object_kernel_count(object) != 2) { r = -EIO; goto fail; }
    if (amdoss_gpu_code_object_find_kernel(object, "fill_b") != 1) { r = -EIO; goto fail; }
    if ((r = amdoss_gpu_buffer_alloc(gpu, COUNT * 4, AMDOSS_GPU_HEAP_GTT, &c))) goto fail;
    void *map = NULL;
    if ((r = amdoss_gpu_buffer_map(c, &map))) goto fail;
    memset(map, 0xcd, COUNT * 4);
    if ((r = amdoss_gpu_buffer_unmap(c))) goto fail;

    uint32_t first = 0, last = 0;
    if ((r = launch_fill(gpu, object, "fill_a", c, &first, &last))) goto fail;
    if (first != 1u || last != COUNT) { r = -EIO; goto fail; }
    if ((r = launch_fill(gpu, object, "fill_b", c, &first, &last))) goto fail;
    if (first != 0x100u || last != 0x100u + COUNT - 1u) { r = -EIO; goto fail; }
    printf("PASS: launched both kernels in a multi-kernel code object\n");

    amdoss_gpu_code_object_free(object); amdoss_gpu_buffer_free(c); amdoss_gpu_close(gpu);
    return 0;
fail:
    if (r != -ENOTSUP) fprintf(stderr, "gpu multi-kernel failed: %d\n", r);
    free(image); amdoss_gpu_code_object_free(object); amdoss_gpu_buffer_free(c);
    amdoss_gpu_close(gpu);
    return r == -ENOTSUP ? 77 : 1;
}
