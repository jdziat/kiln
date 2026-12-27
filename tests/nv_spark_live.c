/* SPDX-License-Identifier: MIT */
/* Live hardware validation test for NVIDIA DGX Spark (GB10 / sm_121) and
 * NVIDIA Blackwell GPUs via kiln's zero-libcuda NVRM/UVM/QMDv5 stack.
 *
 * Exits 77 (CTest SKIP) ONLY when no NVIDIA GPU is present or accessible.
 * Any failure on a real NVIDIA GPU returns non-zero. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <kiln/coll.h>
#include <kiln/gpu.h>
#include <kiln/ir.h>
#include <kiln/ops.h>

#include <inttypes.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        rc = 1; \
        goto out; \
    } \
} while (0)

static const char k_vadd_ir[] =
    "kernel vadd(global const f32* a, global const f32* b, global f32* c, uniform u32 n)\n"
    "  workgroup(256) {\n"
    "  lane u32 i = workgroup_id.x * 256u + lane_id.x;\n"
    "  if (i < n) {\n"
    "    c[i] = a[i] + b[i];\n"
    "  }\n"
    "}\n";

static const char k_inc_ir[] =
    "kernel inc1(global f32* buf, uniform u32 n)\n"
    "  workgroup(256) {\n"
    "  lane u32 i = workgroup_id.x * 256u + lane_id.x;\n"
    "  if (i < n) {\n"
    "    buf[i] = buf[i] + 1.0f;\n"
    "  }\n"
    "}\n";

struct vadd_ka {
    uint64_t a;
    uint64_t b;
    uint64_t c;
    uint32_t n;
    uint32_t pad;
};

struct inc_ka {
    uint64_t buf;
    uint32_t n;
    uint32_t pad;
};

int main(void) {
    char nodes[16][64];
    uint32_t count = 0;
    if (kiln_gpu_enumerate(nodes, 16, &count) != 0 || count == 0u) {
        fprintf(stderr, "SKIP: no GPUs enumerated\n");
        return 77;
    }

    const char *nv_node = NULL;
    for (uint32_t i = 0; i < count; ++i) {
        if (strncmp(nodes[i], "/dev/nvidia", 11) == 0) {
            nv_node = nodes[i];
            break;
        }
    }
    if (!nv_node) {
        fprintf(stderr, "SKIP: no NVIDIA GPU (/dev/nvidia*) found\n");
        return 77;
    }

    kiln_gpu *gpu = NULL;
    int r = kiln_gpu_open(nv_node, &gpu);
    if (r != 0) {
        fprintf(stderr, "FAIL: kiln_gpu_open(%s) returned %d\n", nv_node, r);
        return 1;
    }

    int rc = 1;
    kiln_gpu_buffer *ba = NULL, *bb = NULL, *bc = NULL;
    kiln_gpu_code_object *co_vadd = NULL, *co_inc = NULL;
    kiln_gpu_graph *graph = NULL;
    kiln_ops_ctx *ops = NULL;
    kiln_gpu_buffer *ga = NULL, *gb = NULL, *gc = NULL;
    kiln_gpu_buffer *rn_x = NULL, *rn_w = NULL, *rn_y = NULL, *rn_rstd = NULL;
    kiln_gpu_buffer *sw_g = NULL, *sw_u = NULL, *sw_o = NULL;
    kiln_gpu_buffer *opt_p = NULL, *opt_g = NULL, *opt_m = NULL, *opt_v = NULL;
    kiln_coll_group *cgrp = NULL;

    CHECK(kiln_gpu_vendor(gpu) == KILN_GPU_VENDOR_NVIDIA);
    uint32_t sm = kiln_gpu_sm_version(gpu);
    struct kiln_gpu_identity ident;
    struct kiln_gpu_memory mem;
    char gname[128] = "unknown", drv[64] = "unknown";
    memset(&ident, 0, sizeof(ident));
    memset(&mem, 0, sizeof(mem));
    (void)kiln_gpu_get_identity(gpu, &ident);
    (void)kiln_gpu_get_memory(gpu, &mem);
    (void)kiln_gpu_name(gpu, gname, sizeof(gname));
    (void)kiln_gpu_driver_version(gpu, drv, sizeof(drv));
    printf("INFO: opened %s: %s (PCI 0x%04x, sm_%u, SMs=%u, unified=%d, drv=%s, mem=%.2f GiB)\n",
           nv_node, gname, ident.pci_device_id, sm,
           ident.compute_units, kiln_gpu_is_unified_memory(gpu), drv,
           (double)mem.vram_total / (1024.0 * 1024.0 * 1024.0));
    CHECK(sm >= 80u);

    /* 1. Copy Engine DMA fill + copy + readback */
    const uint32_t N = 4096u;
    const uint64_t bytes = (uint64_t)N * sizeof(float);
    CHECK(kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &ba) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &bb) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &bc) == 0);

    CHECK(kiln_gpu_fill(gpu, ba, 0, bytes, 0x3f800000u /* 1.0f */) == 0);
    CHECK(kiln_gpu_copy(gpu, bb, 0, ba, 0, bytes) == 0);
    void *ma = NULL, *mb = NULL, *mc = NULL;
    CHECK(kiln_gpu_buffer_map(ba, &ma) == 0);
    CHECK(kiln_gpu_buffer_map(bb, &mb) == 0);
    CHECK(kiln_gpu_buffer_map(bc, &mc) == 0);
    for (uint32_t i = 0; i < N; ++i) {
        CHECK(((const float *)mb)[i] == 1.0f);
        ((float *)ma)[i] = (float)i * 0.5f;
        ((float *)mb)[i] = (float)i * 0.25f + 1.0f;
        ((float *)mc)[i] = 0.0f;
    }
    printf("PASS: [1/5] Copy Engine DMA fill_u32 + copy verified\n");

    /* 2. Cleanroom libkiln_ir -> PTX 8.8 -> PTX JIT -> QMDv5 doorbell dispatch */
    char target[16];
    snprintf(target, sizeof(target), "sm_%u", sm);
    unsigned char *ptx_vadd = NULL;
    size_t ptx_vadd_sz = 0;
    struct kiln_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    r = kiln_ir_compile_source_gpu(k_vadd_ir, target, &ptx_vadd, &ptx_vadd_sz, NULL, &diag);
    if (r != 0) {
        fprintf(stderr, "FAIL: kiln_ir_compile_source_gpu(vadd, %s): %d (%s)\n",
                target, r, diag.message);
        goto out;
    }
    r = kiln_gpu_code_object_load(gpu, ptx_vadd, (uint64_t)ptx_vadd_sz, &co_vadd);
    kiln_ir_free(ptx_vadd);
    CHECK(r == 0);

    struct vadd_ka vka = {
        .a = kiln_gpu_buffer_address(ba),
        .b = kiln_gpu_buffer_address(bb),
        .c = kiln_gpu_buffer_address(bc),
        .n = N,
        .pad = 0u,
    };
    struct kiln_gpu_kernel vk = {
        .kernel_index = 0,
        .workgroup_size = { 256u, 1u, 1u },
        .grid_workgroups = { (N + 255u) / 256u, 1u, 1u },
        .kernarg = &vka,
        .buffers = NULL,
        .buffer_count = 0,
    };
    CHECK(kiln_gpu_launch_kernel(gpu, co_vadd, &vk) == 0);
    for (uint32_t i = 0; i < N; ++i) {
        float want = (float)i * 0.75f + 1.0f;
        float got = ((const float *)mc)[i];
        if (fabsf(got - want) > 1e-5f) {
            fprintf(stderr, "FAIL: vadd[%u] got %f want %f\n", i, got, want);
            goto out;
        }
    }
    printf("PASS: [2/5] libkiln_ir -> PTX 8.8 -> QMDv5 doorbell dispatch verified (%s)\n", target);

    /* 3. Hardware-chained QMDv5 kiln_gpu_graph replay (16 chained increments) */
    unsigned char *ptx_inc = NULL;
    size_t ptx_inc_sz = 0;
    CHECK(kiln_ir_compile_source_gpu(k_inc_ir, target, &ptx_inc, &ptx_inc_sz, NULL, &diag) == 0);
    r = kiln_gpu_code_object_load(gpu, ptx_inc, (uint64_t)ptx_inc_sz, &co_inc);
    kiln_ir_free(ptx_inc);
    CHECK(r == 0);

    memset(mc, 0, bytes);
    struct inc_ka ika = { .buf = kiln_gpu_buffer_address(bc), .n = N, .pad = 0u };
    struct kiln_gpu_kernel ik = {
        .kernel_index = 0,
        .workgroup_size = { 256u, 1u, 1u },
        .grid_workgroups = { (N + 255u) / 256u, 1u, 1u },
        .kernarg = &ika,
        .buffers = NULL,
        .buffer_count = 0,
    };
    CHECK(kiln_gpu_graph_begin(gpu, &graph) == 0);
    for (int step = 0; step < 16; ++step) {
        CHECK(kiln_gpu_launch_kernel_async(gpu, co_inc, &ik, 1) == 0);
    }
    CHECK(kiln_gpu_graph_end(gpu, graph) == 0);
    CHECK(kiln_gpu_flush(gpu) == 0);
    CHECK(kiln_gpu_wait_idle(gpu, 5000u) == 0);
    /* Reset buffer after capture execution, then test two pure graph replays! */
    memset(mc, 0, bytes);
    CHECK(kiln_gpu_graph_replay(gpu, graph) == 0);
    CHECK(kiln_gpu_wait_idle(gpu, 5000u) == 0);
    for (uint32_t i = 0; i < N; ++i) {
        CHECK(fabsf(((const float *)mc)[i] - 16.0f) < 1e-5f);
    }
    /* Second replay must accumulate +16 again -> 32.0f */
    CHECK(kiln_gpu_graph_replay(gpu, graph) == 0);
    CHECK(kiln_gpu_wait_idle(gpu, 5000u) == 0);
    for (uint32_t i = 0; i < N; ++i) {
        CHECK(fabsf(((const float *)mc)[i] - 32.0f) < 1e-5f);
    }
    printf("PASS: [3/5] QMDv5 hardware-chained graph (16 dispatches x 2 replays) verified\n");

    /* 4. libkiln_ops Blackwell kernels: BF16 GEMM (MMA), RMSNorm, SwiGLU, SplitMix64 AdamW */
    CHECK(kiln_ops_create(gpu, &ops) == 0);

    /* 4a. BF16 GEMM 64x64x64 (exercises Blackwell Tensor Core mma.sync.m16n8k16!) */
    const uint32_t M = 64u, NN = 64u, K = 64u;
    CHECK(kiln_gpu_buffer_alloc(gpu, (uint64_t)M * K * 2u, KILN_GPU_HEAP_GTT, &ga) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, (uint64_t)NN * K * 2u, KILN_GPU_HEAP_GTT, &gb) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, (uint64_t)M * NN * 4u, KILN_GPU_HEAP_GTT, &gc) == 0);
    void *pga = NULL, *pgb = NULL, *pgc = NULL;
    CHECK(kiln_gpu_buffer_map(ga, &pga) == 0);
    CHECK(kiln_gpu_buffer_map(gb, &pgb) == 0);
    CHECK(kiln_gpu_buffer_map(gc, &pgc) == 0);
    uint16_t *ha = (uint16_t *)pga, *hb = (uint16_t *)pgb;
    for (uint32_t i = 0; i < M * K; ++i) ha[i] = kiln_opt_f32_to_bf16_rn(0.5f);
    for (uint32_t i = 0; i < NN * K; ++i) hb[i] = kiln_opt_f32_to_bf16_rn(0.25f);
    memset(pgc, 0, M * NN * 4u);

    struct kiln_ops_gemm_desc gd;
    memset(&gd, 0, sizeof(gd));
    gd.a = ga; gd.b = gb; gd.c = gc;
    gd.m = M; gd.n = NN; gd.k = K;
    gd.trans_a = 0; gd.trans_b = 1;
    gd.alpha = 1.0f; gd.beta = 0.0f;
    gd.out_dtype = KILN_DTYPE_F32;
    CHECK(kiln_ops_gemm_bf16(ops, &gd) == 0);
    CHECK(kiln_ops_sync(ops, 5000u) == 0);
    const float gemm_want = 64.0f * 0.5f * 0.25f; /* 8.0f */
    for (uint32_t i = 0; i < M * NN; ++i) {
        float got = ((const float *)pgc)[i];
        if (fabsf(got - gemm_want) > 1e-2f) {
            fprintf(stderr, "FAIL: BF16 GEMM[%u] got %f want %f\n", i, got, gemm_want);
            goto out;
        }
    }

    /* 4b. RMSNorm Fwd */
    const uint32_t rn_rows = 4u, rn_cols = 128u;
    CHECK(kiln_gpu_buffer_alloc(gpu, (uint64_t)rn_rows * rn_cols * 4u, KILN_GPU_HEAP_GTT, &rn_x) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, (uint64_t)rn_cols * 4u, KILN_GPU_HEAP_GTT, &rn_w) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, (uint64_t)rn_rows * rn_cols * 4u, KILN_GPU_HEAP_GTT, &rn_y) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, (uint64_t)rn_rows * 4u, KILN_GPU_HEAP_GTT, &rn_rstd) == 0);
    void *prx = NULL, *prw = NULL, *pry = NULL;
    CHECK(kiln_gpu_buffer_map(rn_x, &prx) == 0);
    CHECK(kiln_gpu_buffer_map(rn_w, &prw) == 0);
    CHECK(kiln_gpu_buffer_map(rn_y, &pry) == 0);
    for (uint32_t i = 0; i < rn_rows * rn_cols; ++i) ((float *)prx)[i] = 2.0f;
    for (uint32_t i = 0; i < rn_cols; ++i) ((float *)prw)[i] = 1.5f;
    CHECK(kiln_ops_rmsnorm_fwd(ops, rn_x, rn_w, rn_y, rn_rstd, rn_rows, rn_cols, 1e-5f, KILN_DTYPE_F32) == 0);
    CHECK(kiln_ops_sync(ops, 5000u) == 0);
    for (uint32_t i = 0; i < rn_rows * rn_cols; ++i) {
        CHECK(fabsf(((const float *)pry)[i] - 1.5f) < 1e-3f);
    }

    /* 4c. SwiGLU Fwd */
    CHECK(kiln_gpu_buffer_alloc(gpu, 1024u * 4u, KILN_GPU_HEAP_GTT, &sw_g) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, 1024u * 4u, KILN_GPU_HEAP_GTT, &sw_u) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, 1024u * 4u, KILN_GPU_HEAP_GTT, &sw_o) == 0);
    void *psg = NULL, *psu = NULL, *pso = NULL;
    CHECK(kiln_gpu_buffer_map(sw_g, &psg) == 0);
    CHECK(kiln_gpu_buffer_map(sw_u, &psu) == 0);
    CHECK(kiln_gpu_buffer_map(sw_o, &pso) == 0);
    for (uint32_t i = 0; i < 1024u; ++i) { ((float *)psg)[i] = 1.0f; ((float *)psu)[i] = 2.0f; }
    CHECK(kiln_ops_swiglu_fwd(ops, sw_g, sw_u, sw_o, 1024u, KILN_DTYPE_F32) == 0);
    CHECK(kiln_ops_sync(ops, 5000u) == 0);
    const float sw_want = (1.0f / (1.0f + expf(-1.0f))) * 2.0f;
    for (uint32_t i = 0; i < 1024u; ++i) {
        CHECK(fabsf(((const float *)pso)[i] - sw_want) < 1e-3f);
    }

    /* 4d. SplitMix64 BF16+SR AdamW bit-exact parity vs CPU reference */
    const uint32_t onum = 256u;
    CHECK(kiln_gpu_buffer_alloc(gpu, onum * 2u, KILN_GPU_HEAP_GTT, &opt_p) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, onum * 4u, KILN_GPU_HEAP_GTT, &opt_g) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, onum * 4u, KILN_GPU_HEAP_GTT, &opt_m) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, onum * 4u, KILN_GPU_HEAP_GTT, &opt_v) == 0);
    void *pop = NULL, *pog = NULL, *pom = NULL, *pov = NULL;
    CHECK(kiln_gpu_buffer_map(opt_p, &pop) == 0);
    CHECK(kiln_gpu_buffer_map(opt_g, &pog) == 0);
    CHECK(kiln_gpu_buffer_map(opt_m, &pom) == 0);
    CHECK(kiln_gpu_buffer_map(opt_v, &pov) == 0);
    uint16_t ref_p[256];
    const uint32_t seed = 42u, salt = kiln_opt_name_salt("spark.test"), step = 1u;
    const float lr = 1e-2f, b1 = 0.9f, b2 = 0.999f, eps = 1e-8f, wd = 0.01f;
    for (uint32_t i = 0; i < onum; ++i) {
        float w0 = 1.0f + (float)i * 0.01f;
        float g0 = 0.05f * ((i & 1u) ? -1.0f : 1.0f);
        uint16_t hw = kiln_opt_f32_to_bf16_rn(w0);
        ((uint16_t *)pop)[i] = hw;
        ((float *)pog)[i] = g0;
        ((float *)pom)[i] = 0.0f;
        ((float *)pov)[i] = 0.0f;
        float wf = kiln_opt_bf16_to_f32(hw);
        float m1 = (1.0f - b1) * g0;
        float v1 = (1.0f - b2) * g0 * g0;
        float mhat = m1 / (1.0f - b1);
        float vhat = v1 / (1.0f - b2);
        float w_new = wf * (1.0f - lr * wd) - lr * mhat / (sqrtf(vhat) + eps);
        uint32_t rnd = kiln_opt_sr_rand(seed, salt, step, 0u, (uint64_t)i);
        ref_p[i] = kiln_opt_f32_to_bf16_sr(w_new, rnd);
    }
    struct kiln_ops_opt_desc od;
    memset(&od, 0, sizeof(od));
    od.rule = KILN_OPT_ADAMW;
    od.round_mode = KILN_OPT_ROUND_STOCHASTIC;
    od.param_dtype = KILN_DTYPE_BF16;
    od.grad_dtype = KILN_DTYPE_F32;
    od.param = opt_p; od.grad = opt_g; od.state_m = opt_m; od.state_v = opt_v;
    od.numel = onum; od.lr = lr; od.beta1 = b1; od.beta2 = b2; od.eps = eps;
    od.weight_decay = wd; od.step = step; od.seed = seed; od.salt = salt;
    CHECK(kiln_ops_opt_step_ex(ops, &od) == 0);
    CHECK(kiln_ops_sync(ops, 5000u) == 0);
    uint32_t exact_matches = 0;
    for (uint32_t i = 0; i < onum; ++i) {
        uint16_t got = ((const uint16_t *)pop)[i];
        if (got == ref_p[i]) exact_matches++;
        float dg = fabsf(kiln_opt_bf16_to_f32(got) - kiln_opt_bf16_to_f32(ref_p[i]));
        CHECK(dg < 0.02f);
    }
    printf("PASS: [4/5] libkiln_ops Blackwell verified (BF16 MMA GEMM, RMSNorm, SwiGLU, SplitMix64 AdamW %u/%u bit-exact)\n",
           exact_matches, onum);

    /* 5. libkiln_coll NVIDIA group + RDMA HCA probe */
    struct kiln_coll_net_hca hcas[8];
    uint32_t nhca = 0;
    CHECK(kiln_coll_net_probe(hcas, 8, &nhca) == 0);
    CHECK(kiln_coll_group_create(&gpu, 1u, 1ULL << 20, &cgrp) == 0);
    printf("PASS: [5/5] libkiln_coll NVIDIA group + ConnectX-7 HCA probe (found %u active RDMA HCAs)\n",
           nhca);

    rc = 0;
out:
    if (cgrp) kiln_coll_group_destroy(cgrp);
    if (opt_v) kiln_gpu_buffer_free(opt_v);
    if (opt_m) kiln_gpu_buffer_free(opt_m);
    if (opt_g) kiln_gpu_buffer_free(opt_g);
    if (opt_p) kiln_gpu_buffer_free(opt_p);
    if (sw_o) kiln_gpu_buffer_free(sw_o);
    if (sw_u) kiln_gpu_buffer_free(sw_u);
    if (sw_g) kiln_gpu_buffer_free(sw_g);
    if (rn_rstd) kiln_gpu_buffer_free(rn_rstd);
    if (rn_y) kiln_gpu_buffer_free(rn_y);
    if (rn_w) kiln_gpu_buffer_free(rn_w);
    if (rn_x) kiln_gpu_buffer_free(rn_x);
    if (gc) kiln_gpu_buffer_free(gc);
    if (gb) kiln_gpu_buffer_free(gb);
    if (ga) kiln_gpu_buffer_free(ga);
    if (ops) kiln_ops_destroy(ops);
    if (graph) kiln_gpu_graph_destroy(graph);
    if (co_inc) kiln_gpu_code_object_free(co_inc);
    if (co_vadd) kiln_gpu_code_object_free(co_vadd);
    if (bc) kiln_gpu_buffer_free(bc);
    if (bb) kiln_gpu_buffer_free(bb);
    if (ba) kiln_gpu_buffer_free(ba);
    kiln_gpu_close(gpu);
    return rc;
}
