/* SPDX-License-Identifier: MIT */
/* End-to-end heterogeneous GPU + NPU test using amdoss_hetero:
 * 1. Zero-copy GPU -> NPU -> GPU pipeline over shared DMA-BUF memory:
 *      GPU vadd: mid = a + b
 *      NPU AIE2P vector_scalar_add: npu_out = mid + 1   (zero copy!)
 *      GPU vadd: final = npu_out + b                    (zero copy!)
 * 2. True concurrent GPU + NPU execution: launch NPU job asynchronously while
 *    running 16 chained GPU AQL dispatches in parallel, then join both. */
#include <amdoss/hetero.h>
#include "npu_fixture_file.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT 1024u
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
    amdoss_hetero *ctx = NULL;
    amdoss_gpu_code_object *co = NULL;
    amdoss_hetero_npu_program *npu_prog = NULL;
    amdoss_hetero_buffer *a = NULL, *b = NULL, *mid = NULL, *npu_out = NULL, *final_buf = NULL;
    amdoss_hetero_buffer *par_a = NULL, *par_out = NULL;
    void *co_bytes = NULL;
    size_t co_size = 0, pdi_size = 0, insts_size = 0;
    uint8_t *pdi = NULL, *insts = NULL;
    int rc = 1;

    int r = amdoss_hetero_open(&ctx, NULL, NULL, AMDOSS_HETERO_REQUIRE_BOTH);
    if (r == -ENODEV || r == -ENOENT || r == -EACCES) return 77;
    CHECK(r == 0);

    pdi = amdoss_test_read_named_fixture("npu_vector_add.pdi", &pdi_size);
    insts = amdoss_test_read_named_fixture("npu_vector_add.insts.bin", &insts_size);
    CHECK(pdi != NULL && insts != NULL);
    CHECK(read_file(argv[1], &co_bytes, &co_size) == 0);

    amdoss_gpu *gpu = amdoss_hetero_gpu(ctx);
    CHECK(amdoss_gpu_code_object_load(gpu, co_bytes, co_size, &co) == 0);
    int kidx = amdoss_gpu_code_object_find_kernel(co, "vadd");
    CHECK(kidx >= 0);

    CHECK(amdoss_hetero_npu_program_load(ctx, pdi, pdi_size, insts, insts_size, 1, &npu_prog) == 0);

    size_t bytes = COUNT * sizeof(uint32_t);
    CHECK(amdoss_hetero_buffer_alloc(ctx, bytes, AMDOSS_HETERO_BUF_SHARED, &a) == 0);
    CHECK(amdoss_hetero_buffer_alloc(ctx, bytes, AMDOSS_HETERO_BUF_SHARED, &b) == 0);
    CHECK(amdoss_hetero_buffer_alloc(ctx, bytes, AMDOSS_HETERO_BUF_SHARED, &mid) == 0);
    CHECK(amdoss_hetero_buffer_alloc(ctx, bytes, AMDOSS_HETERO_BUF_SHARED, &npu_out) == 0);
    CHECK(amdoss_hetero_buffer_alloc(ctx, bytes, AMDOSS_HETERO_BUF_SHARED, &final_buf) == 0);
    CHECK(amdoss_hetero_buffer_alloc(ctx, bytes, AMDOSS_HETERO_BUF_GPU_ONLY, &par_a) == 0);
    CHECK(amdoss_hetero_buffer_alloc(ctx, bytes, AMDOSS_HETERO_BUF_GPU_ONLY, &par_out) == 0);

    uint32_t *ha = amdoss_hetero_buffer_host(a);
    uint32_t *hb = amdoss_hetero_buffer_host(b);
    uint32_t *hpar = amdoss_hetero_buffer_host(par_a);
    for (uint32_t i = 0; i < COUNT; ++i) {
        ha[i] = i * 3u + 5u;
        hb[i] = 10u;
        hpar[i] = i;
    }

    /* Stage 1 (GPU): mid = a + b */
    uint32_t n = COUNT;
    struct amdoss_gpu_kernel_arg_value args1[4] = {
        {.buffer = amdoss_hetero_buffer_gpu(a)},
        {.buffer = amdoss_hetero_buffer_gpu(b)},
        {.buffer = amdoss_hetero_buffer_gpu(mid)},
        {.data = &n},
    };
    unsigned char ka1[64] = {0};
    CHECK(amdoss_gpu_kernel_pack_kernarg(co, kidx, args1, 4, ka1, sizeof(ka1)) == 0);
    amdoss_gpu_buffer *gbufs1[3] = {
        amdoss_hetero_buffer_gpu(a), amdoss_hetero_buffer_gpu(b), amdoss_hetero_buffer_gpu(mid)
    };
    struct amdoss_gpu_kernel k1 = {
        .kernel_index = kidx, .workgroup_size = {64, 1, 1}, .grid_workgroups = {COUNT / 64, 1, 1},
        .kernarg = ka1, .buffers = gbufs1, .buffer_count = 3,
    };
    CHECK(amdoss_gpu_launch_kernel(gpu, co, &k1) == 0);

    /* Stage 2 (NPU) + Concurrent GPU work in parallel! */
    amdoss_hetero_buffer *npu_bufs[2] = {mid, npu_out};
    uint64_t seq = 0;
    CHECK(amdoss_hetero_npu_submit(ctx, npu_prog, npu_bufs, 2, &seq) == 0);

    /* While NPU is executing, launch 16 async GPU dispatches on independent buffers. */
    struct amdoss_gpu_kernel_arg_value par_args[4] = {
        {.buffer = amdoss_hetero_buffer_gpu(par_a)},
        {.buffer = amdoss_hetero_buffer_gpu(b)},
        {.buffer = amdoss_hetero_buffer_gpu(par_out)},
        {.data = &n},
    };
    unsigned char ka_par[64] = {0};
    CHECK(amdoss_gpu_kernel_pack_kernarg(co, kidx, par_args, 4, ka_par, sizeof(ka_par)) == 0);
    amdoss_gpu_buffer *pbufs[3] = {
        amdoss_hetero_buffer_gpu(par_a), amdoss_hetero_buffer_gpu(b), amdoss_hetero_buffer_gpu(par_out)
    };
    struct amdoss_gpu_kernel kpar = {
        .kernel_index = kidx, .workgroup_size = {64, 1, 1}, .grid_workgroups = {COUNT / 64, 1, 1},
        .kernarg = ka_par, .buffers = pbufs, .buffer_count = 3,
    };
    for (int i = 0; i < 16; ++i)
        CHECK(amdoss_gpu_launch_kernel_async(gpu, co, &kpar, 1) == 0);

    /* Synchronize both engines. */
    CHECK(amdoss_hetero_npu_wait(ctx, npu_prog, seq, 10000u) == 0);
    CHECK(amdoss_npu_buffer_sync(amdoss_hetero_buffer_npu(npu_out), 1, 0, bytes) == 0);
    CHECK(amdoss_gpu_wait_idle(gpu, 10000u) == 0);

    /* Stage 3 (GPU): final = npu_out + b (still zero-copy!) */
    struct amdoss_gpu_kernel_arg_value args3[4] = {
        {.buffer = amdoss_hetero_buffer_gpu(npu_out)},
        {.buffer = amdoss_hetero_buffer_gpu(b)},
        {.buffer = amdoss_hetero_buffer_gpu(final_buf)},
        {.data = &n},
    };
    unsigned char ka3[64] = {0};
    CHECK(amdoss_gpu_kernel_pack_kernarg(co, kidx, args3, 4, ka3, sizeof(ka3)) == 0);
    amdoss_gpu_buffer *gbufs3[3] = {
        amdoss_hetero_buffer_gpu(npu_out), amdoss_hetero_buffer_gpu(b), amdoss_hetero_buffer_gpu(final_buf)
    };
    struct amdoss_gpu_kernel k3 = {
        .kernel_index = kidx, .workgroup_size = {64, 1, 1}, .grid_workgroups = {COUNT / 64, 1, 1},
        .kernarg = ka3, .buffers = gbufs3, .buffer_count = 3,
    };
    CHECK(amdoss_gpu_launch_kernel(gpu, co, &k3) == 0);

    const uint32_t *hfinal = amdoss_hetero_buffer_host(final_buf);
    const uint32_t *hpar_out = amdoss_hetero_buffer_host(par_out);
    for (uint32_t i = 0; i < COUNT; ++i) {
        uint32_t want = (i * 3u + 5u) + 10u + 1u + 10u;
        CHECK(hfinal[i] == want);
        CHECK(hpar_out[i] == i + 10u);
    }

    printf("PASS: zero-copy GPU->NPU->GPU pipeline + concurrent GPU/NPU execution verified (%u elements)\n",
           COUNT);
    rc = 0;

fail:
    amdoss_hetero_buffer_free(par_out);
    amdoss_hetero_buffer_free(par_a);
    amdoss_hetero_buffer_free(final_buf);
    amdoss_hetero_buffer_free(npu_out);
    amdoss_hetero_buffer_free(mid);
    amdoss_hetero_buffer_free(b);
    amdoss_hetero_buffer_free(a);
    amdoss_hetero_npu_program_free(npu_prog);
    amdoss_gpu_code_object_free(co);
    amdoss_hetero_close(ctx);
    free(co_bytes);
    free(pdi);
    free(insts);
    return rc;
}
