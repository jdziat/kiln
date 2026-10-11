/* SPDX-License-Identifier: MIT */
/* A kernel that needs scratch memory must be refused, not mis-executed. */
#include <amdoss/gpu.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: %s code-object\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("open code object"); return 2; }
    fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
    void *image = malloc((size_t)size);
    if (!image || fread(image, 1, (size_t)size, f) != (size_t)size) return 2;
    fclose(f);

    amdoss_gpu *gpu = NULL;
    amdoss_gpu_code_object *object = NULL;
    amdoss_gpu_buffer *c = NULL;
    int r = amdoss_gpu_open(NULL, &gpu);
    if (r) return r == -ENOENT || r == -EACCES || r == -ENODEV ? 77 : 1;
    if ((r = amdoss_gpu_code_object_load(gpu, image, (uint64_t)size, &object))) goto fail;
    int index = amdoss_gpu_code_object_find_kernel(object, "scratch");
    if (index < 0) { r = index; goto fail; }
    struct amdoss_gpu_kernel_info info;
    if ((r = amdoss_gpu_code_object_kernel_info(object, index, &info))) goto fail;
    if (info.private_segment_size == 0) {
        fprintf(stderr, "expected a kernel needing scratch memory\n");
        r = -EIO; goto fail;
    }
    if ((r = amdoss_gpu_buffer_alloc(gpu, 256 * 4, AMDOSS_GPU_HEAP_GTT, &c))) goto fail;
    uint64_t pc = amdoss_gpu_buffer_address(c);
    struct { uint64_t c; uint32_t n, seed; } kernarg = { pc, 256, 3 };
    amdoss_gpu_buffer *buffers[] = { c };
    struct amdoss_gpu_kernel kernel = {
        .kernel_index = index, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { 4, 1, 1 }, .kernarg = &kernarg,
        .buffers = buffers, .buffer_count = 1 };
    r = amdoss_gpu_launch_kernel(gpu, object, &kernel);
    if (r != -ENOTSUP) {
        fprintf(stderr, "expected -ENOTSUP for a scratch kernel, got %d\n", r);
        r = -EIO; goto fail;
    }
    printf("PASS: refused a kernel that needs scratch memory\n");

    amdoss_gpu_code_object_free(object); amdoss_gpu_buffer_free(c); amdoss_gpu_close(gpu);
    return 0;
fail:
    fprintf(stderr, "gpu scratch guard failed: %d\n", r);
    free(image); amdoss_gpu_code_object_free(object); amdoss_gpu_buffer_free(c);
    amdoss_gpu_close(gpu);
    return 1;
}

