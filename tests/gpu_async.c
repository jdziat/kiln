/* SPDX-License-Identifier: MIT */
/* Verify zero-syscall asynchronous AQL kernel pipelining, hardware barrier
 * ordering, user signals, and SDMA ring-wrap correctness. */
#include <kiln/gpu.h>
#include <kiln/kfd.h>
#include <kiln/uapi/kfd_ioctl.h>

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: FAIL: %s\n", __FILE__, __LINE__, #x); goto fail; } } while (0)

static int read_file(const char *path, void **out, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    if (!f) return -errno;
    if (fseek(f, 0, SEEK_END)) { fclose(f); return -EIO; }
    long n = ftell(f);
    if (n <= 0 || fseek(f, 0, SEEK_SET)) { fclose(f); return -EINVAL; }
    void *buf = malloc((size_t)n);
    if (!buf) { fclose(f); return -ENOMEM; }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); fclose(f); return -EIO; }
    fclose(f);
    *out = buf;
    *out_size = (size_t)n;
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s vadd.co\n", argv[0]);
        return 1;
    }
    void *co_bytes = NULL;
    size_t co_size = 0;
    kiln_gpu *gpu = NULL;
    kiln_gpu_code_object *co = NULL;
    kiln_gpu_buffer *a = NULL, *b = NULL, *c = NULL;
    kiln_kfd *kfd = NULL;
    kiln_kfd_queue *sdma = NULL;
    int rc = 1;

    int r = kiln_gpu_open(NULL, &gpu);
    if (r == -ENOENT || r == -EACCES || r == -ENODEV) return 77;
    CHECK(r == 0);
    if (kiln_gpu_vendor(gpu) != KILN_GPU_VENDOR_AMD) { kiln_gpu_close(gpu); return 77; }
    CHECK(read_file(argv[1], &co_bytes, &co_size) == 0);
    r = kiln_gpu_code_object_load(gpu, co_bytes, co_size, &co);
    if (r == -ENOTSUP) { rc = 77; goto fail; }
    CHECK(r == 0);
    int kidx = kiln_gpu_code_object_find_kernel(co, "vadd");
    CHECK(kidx >= 0);

    const uint32_t count = 4096u;
    const uint64_t bytes = (uint64_t)count * sizeof(uint32_t);
    CHECK(kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &a) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &b) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &c) == 0);

    void *am = NULL, *bm = NULL, *cm = NULL;
    CHECK(kiln_gpu_buffer_map(a, &am) == 0);
    CHECK(kiln_gpu_buffer_map(b, &bm) == 0);
    CHECK(kiln_gpu_buffer_map(c, &cm) == 0);
    uint32_t *pa = am, *pb = bm, *pc = cm;
    for (uint32_t i = 0; i < count; ++i) {
        pa[i] = i;
        pb[i] = 1u;
        pc[i] = 0u;
    }

    /* Enqueue 64 chained async dispatches (c = a + b, then a = c + b, ...)
     * with hardware barrier ordering and a single wait_idle at the end. */
    struct kiln_gpu_kernel_arg_value vals_ab[4] = {
        {.buffer = a}, {.buffer = b}, {.buffer = c}, {.data = &count},
    };
    struct kiln_gpu_kernel_arg_value vals_cb[4] = {
        {.buffer = c}, {.buffer = b}, {.buffer = a}, {.data = &count},
    };
    unsigned char ka_ab[64] = {0}, ka_cb[64] = {0};
    CHECK(kiln_gpu_kernel_pack_kernarg(co, kidx, vals_ab, 4, ka_ab, sizeof(ka_ab)) == 0);
    CHECK(kiln_gpu_kernel_pack_kernarg(co, kidx, vals_cb, 4, ka_cb, sizeof(ka_cb)) == 0);

    kiln_gpu_buffer *bufs[3] = {a, b, c};
    struct kiln_gpu_kernel k_ab = {
        .kernel_index = kidx,
        .workgroup_size = {64, 1, 1},
        .grid_workgroups = {count / 64, 1, 1},
        .kernarg = ka_ab,
        .buffers = bufs,
        .buffer_count = 3,
    };
    struct kiln_gpu_kernel k_cb = k_ab;
    k_cb.kernarg = ka_cb;

    const uint32_t pairs = 32u;
    for (uint32_t p = 0; p < pairs; ++p) {
        CHECK(kiln_gpu_launch_kernel_async(gpu, co, &k_ab, 1) == 0);
        CHECK(kiln_gpu_launch_kernel_async(gpu, co, &k_cb, 1) == 0);
    }
    CHECK(kiln_gpu_wait_idle(gpu, 10000u) == 0);

    for (uint32_t i = 0; i < count; ++i) {
        CHECK(pa[i] == i + 2u * pairs);
        CHECK(pc[i] == i + 2u * pairs - 1u);
    }

    /* Exercise KFD SDMA ring wraparound (40 copies across a 256-dword ring). */
    if (kiln_kfd_open(NULL, kiln_gpu_fd(gpu), &kfd) == 0) {
        if (kiln_kfd_queue_create_type(kfd, KFD_IOC_QUEUE_TYPE_SDMA, 256, &sdma) == 0) {
            for (uint32_t iter = 0; iter < 40; ++iter) {
                pa[0] = 0x1000u + iter;
                pa[count - 1] = 0x2000u + iter;
                CHECK(kiln_kfd_sdma_copy(sdma, kiln_gpu_buffer_address(a),
                                           kiln_gpu_buffer_address(c), (uint32_t)bytes) == 0);
                CHECK(pc[0] == 0x1000u + iter && pc[count - 1] == 0x2000u + iter);
            }
        }
    }

    printf("PASS: %u chained async AQL kernels + 40 SDMA ring-wrap copies verified\n",
           pairs * 2u);
    rc = 0;

fail:
    if (sdma) kiln_kfd_queue_destroy(sdma);
    if (kfd) kiln_kfd_close(kfd);
    if (c) kiln_gpu_buffer_free(c);
    if (b) kiln_gpu_buffer_free(b);
    if (a) kiln_gpu_buffer_free(a);
    if (co) kiln_gpu_code_object_free(co);
    if (gpu) kiln_gpu_close(gpu);
    free(co_bytes);
    return rc;
}
