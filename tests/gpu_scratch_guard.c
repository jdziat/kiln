/* SPDX-License-Identifier: MIT */
/* A kernel that needs a private (scratch) segment must run through
 * kiln_gpu_launch_kernel, not be refused. The launcher routes it through the
 * KFD AQL queue, which programs the scratch descriptor the render-node CS path
 * cannot; this test dispatches tests/kernels/scratch.cl compiled to scratch.co
 * and checks every output against the same CPU model gpu_kfd_scratch.c uses. */
#include <kiln/gpu.h>

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { COUNT = 256, GROUP = 64, SEED = 3 };

static int read_file(const char *path, void **out, size_t *out_size) {
    FILE *file = fopen(path, "rb");
    if (!file) return -errno;
    if (fseek(file, 0, SEEK_END)) { fclose(file); return -EIO; }
    long size = ftell(file);
    if (size <= 0 || fseek(file, 0, SEEK_SET)) { fclose(file); return -EIO; }
    void *data = malloc((size_t)size);
    if (!data) { fclose(file); return -ENOMEM; }
    if (fread(data, 1, (size_t)size, file) != (size_t)size) { free(data); fclose(file); return -EIO; }
    fclose(file);
    *out = data;
    *out_size = (size_t)size;
    return 0;
}

/* tests/kernels/scratch.cl with the same seed, evaluated on the CPU. */
static uint32_t expected(uint32_t i) {
    uint32_t tmp[64] = {0};
    for (uint32_t k = 0; k < 64; ++k) tmp[(k * SEED + i) & 63u] = k + i;
    uint32_t sum = 0;
    for (uint32_t k = 0; k < 64; ++k) sum += tmp[(k * 7u + SEED) & 63u];
    return sum;
}

/* KFD is genuinely absent only when /dev/kfd cannot be opened. When it opens,
 * -ENOTSUP from the launcher means the scratch route regressed, which must be
 * a failure, not a skip. */
static int kfd_node_available(void) {
    int fd = open("/dev/kfd", O_RDWR | O_CLOEXEC);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: %s scratch.co\n", argv[0]); return 2; }
    kiln_gpu *gpu = NULL;
    kiln_gpu_code_object *object = NULL;
    kiln_gpu_buffer *c = NULL;
    void *image = NULL, *kernarg = NULL;
    size_t image_size = 0;
    int result = 1, r;

    r = read_file(argv[1], &image, &image_size);
    if (r) goto out;
    r = kiln_gpu_open(NULL, &gpu);
    if (r == -ENOENT || r == -EACCES || r == -ENODEV) { result = 77; goto out; }
    if (r) goto out;
    if (kiln_gpu_vendor(gpu) != KILN_GPU_VENDOR_AMD) { result = 77; goto out; }
    if ((r = kiln_gpu_code_object_load(gpu, image, image_size, &object))) {
        if (r == -ENOTSUP) result = 77;
        goto out;
    }
    int index = kiln_gpu_code_object_find_kernel(object, "scratch");
    if (index < 0) { r = index; goto out; }
    struct kiln_gpu_kernel_info info;
    if ((r = kiln_gpu_code_object_kernel_info(object, index, &info))) goto out;
    if (info.private_segment_size == 0) {
        fprintf(stderr, "expected a kernel needing scratch memory\n");
        r = -EIO; goto out;
    }

    if ((r = kiln_gpu_buffer_alloc(gpu, (COUNT + 1) * sizeof(uint32_t),
                                     KILN_GPU_HEAP_GTT, &c))) goto out;
    void *map = NULL;
    if ((r = kiln_gpu_buffer_map(c, &map))) goto out;
    memset(map, 0xcd, (COUNT + 1) * sizeof(uint32_t));
    if ((r = kiln_gpu_buffer_unmap(c))) goto out;

    uint32_t n = COUNT, seed = SEED;
    struct kiln_gpu_kernel_arg_value values[] = {{.buffer = c}, {.data = &n}, {.data = &seed}};
    uint64_t kernarg_size = info.kernarg_size ? info.kernarg_size : 8;
    kernarg = calloc(1, (size_t)kernarg_size);
    if (!kernarg) { r = -ENOMEM; goto out; }
    if ((r = kiln_gpu_kernel_pack_kernarg(object, index, values, 3, kernarg, kernarg_size)))
        goto out;

    kiln_gpu_buffer *buffers[] = { c };
    struct kiln_gpu_kernel kernel = {
        .kernel_index = index, .workgroup_size = { GROUP, 1, 1 },
        .grid_workgroups = { COUNT / GROUP, 1, 1 }, .kernarg = kernarg,
        .buffers = buffers, .buffer_count = 1 };
    r = kiln_gpu_launch_kernel(gpu, object, &kernel);
    if (r == -ENOTSUP && !kfd_node_available()) { result = 77; goto out; }
    if (r) goto out;

    if ((r = kiln_gpu_buffer_map(c, &map))) goto out;
    const uint32_t *words = map;
    for (uint32_t i = 0; i < COUNT; ++i) {
        if (words[i] != expected(i)) {
            fprintf(stderr, "c[%u] = %#x, want %#x\n", i, words[i], expected(i));
            r = -EIO;
            break;
        }
    }
    if (!r && words[COUNT] != 0xcdcdcdcdu) {
        fprintf(stderr, "kernel wrote past c[%u]\n", (unsigned)(COUNT - 1));
        r = -EIO;
    }
    int unmap = kiln_gpu_buffer_unmap(c);
    if (!r) r = unmap;
    if (r) goto out;
    printf("PASS: kiln_gpu_launch_kernel ran the scratch kernel through KFD "
           "(%u private bytes per work-item)\n", info.private_segment_size);
    result = 0;

out:
    if (result == 1 && r) fprintf(stderr, "gpu scratch guard failed: %s\n", strerror(-r));
    free(kernarg);
    kiln_gpu_buffer_free(c);
    kiln_gpu_code_object_free(object);
    free(image);
    kiln_gpu_close(gpu);
    return result;
}
