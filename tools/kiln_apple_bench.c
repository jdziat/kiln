/* SPDX-License-Identifier: MIT */
/* Standalone Apple Silicon Metal 4 benchmark harness (kiln-apple-bench).
 * Measures real M5 Pro GB/s, TFLOP/s, and latency across:
 *   - M=1 Decode GEMV (4096x4096 & 11008x4096): PQ4_1, PQ4_2, FLUTE-4b, QTIP-2b, QTIP-4b
 *   - M=512 Prefill GEMM (Metal 4 mpp::tensor_ops vs simdgroup_matrix):
 *     PQ4_1, PQ4_2, FLUTE-4b, QTIP-2b, QTIP-4b, FP16 TensorOps peak
 *   - Flash-Attention Compressed KV Decode (n_head_q=32, n_head_kv=8, d=128, n_kv=4096 & 16384):
 *     OSCAR2, TQ2_QJL, TQ3_QJL
 *   - Batched Metal 4 Graph Replay overhead */
#include <kiln/gpu_apple.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static int cmp_double(const void *a, const void *b) {
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) - (da < db);
}

static void fill_pattern(void *ptr, size_t bytes, uint8_t seed) {
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0; i < bytes; ++i) p[i] = (uint8_t)((i * 131u + seed) & 0xFFu);
}

#define CHECK_ALLOC(GPU, SZ, BUF, PTR) do { \
    int _arc = kiln_apple_buffer_alloc((GPU), (SZ), KILN_GPU_HEAP_VRAM, &(BUF), NULL, (PTR)); \
    if (_arc != 0 || !(BUF)) { \
        fprintf(stderr, "ERROR: kiln_apple_buffer_alloc(%zu) failed rc=%d\n", (size_t)(SZ), _arc); \
        ret = 1; \
        goto cleanup; \
    } \
} while (0)

/* Measure median per-call time (in seconds) using batched async submissions to
 * eliminate per-dispatch wait overhead (realistic inference layer streaming). */
#define BENCH_RUN(LABEL, BATCH, ITERS, BODY, BYTES, FLOPS) do { \
    for (int _w = 0; _w < 5; ++_w) { \
        for (int _b = 0; _b < (BATCH); ++_b) { \
            int _rc = (BODY); \
            if (_rc != 0) { \
                fprintf(stderr, "ERROR: %s failed rc=%d\n", (LABEL), _rc); \
                ret = 1; \
                goto cleanup; \
            } \
        } \
        int _wrc = kiln_apple_wait_idle(gpu, UINT32_MAX); \
        if (_wrc != 0) { \
            fprintf(stderr, "ERROR: %s wait_idle failed rc=%d\n", (LABEL), _wrc); \
            ret = 1; \
            goto cleanup; \
        } \
    } \
    double _samples[32]; \
    int _n = (ITERS) > 32 ? 32 : (ITERS); \
    for (int _i = 0; _i < _n; ++_i) { \
        double _t0 = now_sec(); \
        for (int _b = 0; _b < (BATCH); ++_b) { \
            int _rc = (BODY); \
            if (_rc != 0) { \
                fprintf(stderr, "ERROR: %s failed rc=%d\n", (LABEL), _rc); \
                ret = 1; \
                goto cleanup; \
            } \
        } \
        int _wrc = kiln_apple_wait_idle(gpu, UINT32_MAX); \
        if (_wrc != 0) { \
            fprintf(stderr, "ERROR: %s wait_idle failed rc=%d\n", (LABEL), _wrc); \
            ret = 1; \
            goto cleanup; \
        } \
        _samples[_i] = (now_sec() - _t0) / (double)(BATCH); \
    } \
    qsort(_samples, (size_t)_n, sizeof(double), cmp_double); \
    double _med = _samples[_n / 2]; \
    double _gbs = ((double)(BYTES) / _med) * 1e-9; \
    double _tflops = ((double)(FLOPS) / _med) * 1e-12; \
    printf("| %-34s | %8.2f us | %8.2f GB/s | %7.2f TFLOP/s |\n", \
           (LABEL), _med * 1e6, _gbs, _tflops); \
} while (0)

int main(int argc, char **argv) {
    const char *metallib_path = (argc > 1) ? argv[1] : "kiln_apple_kernels.metallib";

    kiln_apple_gpu *gpu = NULL;
    if (kiln_apple_open(NULL, &gpu) != 0) {
        fprintf(stderr, "ERROR: failed to open Apple Metal GPU\n");
        return 1;
    }

    char name[128] = {0}, drv[128] = {0};
    struct kiln_gpu_memory mem;
    kiln_apple_get_name(gpu, name, sizeof(name));
    kiln_apple_get_driver_version(gpu, drv, sizeof(drv));
    kiln_apple_get_memory(gpu, &mem);

    printf("===========================================================================\n");
    printf("KILN Apple Silicon Metal 4 Benchmark\n");
    printf("Device: %s | %s | Unified RAM: %.1f GiB (Working Set: %.1f GiB)\n",
           name, drv,
           (double)mem.gtt_total / (1024.0 * 1024.0 * 1024.0),
           (double)mem.vram_total / (1024.0 * 1024.0 * 1024.0));
    printf("Metal 4: %s | Neural Accelerator TensorOps: %s\n",
           kiln_apple_supports_metal4(gpu) ? "ENABLED" : "fallback-M3",
           kiln_apple_supports_tensor_ops(gpu) ? "ENABLED" : "disabled");
    printf("===========================================================================\n\n");

    kiln_apple_ops *ops = NULL;
    if (kiln_apple_ops_create(gpu, metallib_path, &ops) != 0) {
        fprintf(stderr, "ERROR: failed to load %s\n", metallib_path);
        kiln_apple_close(gpu);
        return 1;
    }

    int ret = 0;
    kiln_apple_buffer *bx = NULL, *bxr = NULL, *by = NULL;
    kiln_apple_buffer *bw1 = NULL, *bw2 = NULL;
    kiln_apple_buffer *bfl_p = NULL, *bfl_s = NULL, *bfl_lut = NULL;
    kiln_apple_buffer *bqt2_p = NULL, *bqt_is = NULL, *bqt_cb = NULL;
    kiln_apple_buffer *ba16 = NULL, *bb16 = NULL, *bc32 = NULL;
    kiln_apple_buffer *bq = NULL, *bo = NULL, *brk = NULL, *brv = NULL;
    kiln_apple_buffer *bk_osc = NULL, *bv_osc = NULL, *bk_tq2 = NULL, *bk_tq3 = NULL, *bv_f16 = NULL;

    /* ---- 1. M=1 Decode GEMV Benchmarks (N=11008, K=4096 — Qwen/Llama FFN) ---- */
    const uint32_t N_dec = 11008u, K_dec = 4096u, G = 128u;
    const double flops_dec = 2.0 * (double)N_dec * (double)K_dec;

    printf("### 1. Decode GEMV (M=1, N=%u, K=%u — 7B/35B FFN Projection)\n", N_dec, K_dec);
    printf("| %-34s | %11s | %13s | %15s |\n", "Kernel", "Median Lat", "Eff Bandwidth", "Throughput");
    printf("|------------------------------------|------------:|--------------:|----------------:|\n");

    void *px = NULL, *pxr = NULL, *py = NULL;
    CHECK_ALLOC(gpu, (size_t)512u * K_dec * 4u, bx, &px);
    CHECK_ALLOC(gpu, (size_t)512u * K_dec * 4u, bxr, &pxr);
    CHECK_ALLOC(gpu, (size_t)512u * N_dec * 4u, by, &py);
    fill_pattern(px, (size_t)512u * K_dec * 4u, 7);

    /* PQ4_1 (QK=128, 66 B/blk = 4.125 bpw) */
    size_t w_pq4_1_bytes = (size_t)N_dec * (K_dec / 128u) * sizeof(kiln_block_pq4_1);
    void *pw1 = NULL;
    CHECK_ALLOC(gpu, w_pq4_1_bytes, bw1, &pw1);
    fill_pattern(pw1, w_pq4_1_bytes, 11);
    BENCH_RUN("PQ4_1 GEMV (QK=128, +FWHT)", 8, 15,
              kiln_apple_ops_pq4_1_matmul(ops, bw1, bx, bxr, by, 1u, N_dec, K_dec, 1, 1),
              w_pq4_1_bytes + (size_t)(K_dec + N_dec) * 4u, flops_dec);
    BENCH_RUN("PQ4_1 GEMV (pre-rotated x)", 8, 15,
              kiln_apple_ops_pq4_1_matmul(ops, bw1, bxr, NULL, by, 1u, N_dec, K_dec, 1, 1),
              w_pq4_1_bytes + (size_t)(K_dec + N_dec) * 4u, flops_dec);

    /* PQ4_2 (QK=256, 130 B/blk = 4.0625 bpw) */
    size_t w_pq4_2_bytes = (size_t)N_dec * (K_dec / 256u) * sizeof(kiln_block_pq4_2);
    void *pw2 = NULL;
    CHECK_ALLOC(gpu, w_pq4_2_bytes, bw2, &pw2);
    fill_pattern(pw2, w_pq4_2_bytes, 22);
    BENCH_RUN("PQ4_2 GEMV (QK=256, +FWHT)", 8, 15,
              kiln_apple_ops_pq4_2_matmul(ops, bw2, bx, bxr, by, 1u, N_dec, K_dec, 1, 1),
              w_pq4_2_bytes + (size_t)(K_dec + N_dec) * 4u, flops_dec);

    /* FLUTE-4b */
    size_t fl_p_bytes = (size_t)N_dec * (K_dec / 8u) * 4u;
    size_t fl_s_bytes = (size_t)N_dec * (K_dec / G) * 2u;
    void *pfl_p = NULL, *pfl_s = NULL, *pfl_lut = NULL;
    CHECK_ALLOC(gpu, fl_p_bytes, bfl_p, &pfl_p);
    CHECK_ALLOC(gpu, fl_s_bytes, bfl_s, &pfl_s);
    CHECK_ALLOC(gpu, 256u * 8u, bfl_lut, &pfl_lut);
    fill_pattern(pfl_p, fl_p_bytes, 33);
    fill_pattern(pfl_s, fl_s_bytes, 44);
    fill_pattern(pfl_lut, 256u * 8u, 55);
    BENCH_RUN("FLUTE-4b GEMV (LUT256, g=128)", 8, 15,
              kiln_apple_ops_flute4_matmul(ops, bfl_p, bfl_s, bfl_lut, bx, by, 1u, N_dec, K_dec, G, 1, 1),
              fl_p_bytes + fl_s_bytes + (size_t)(K_dec + N_dec) * 4u, flops_dec);

    /* QTIP-2b (R=2, L=10) & QTIP-4b (R=4, L=10) */
    size_t qt2_p_bytes = (size_t)N_dec * (K_dec / 16u) * 4u;
    size_t qt_is_bytes = (size_t)N_dec * (K_dec / G) * 2u;
    void *pqt2_p = NULL, *pqt_is = NULL, *pqt_cb = NULL;
    CHECK_ALLOC(gpu, qt2_p_bytes, bqt2_p, &pqt2_p);
    CHECK_ALLOC(gpu, qt_is_bytes, bqt_is, &pqt_is);
    CHECK_ALLOC(gpu, 1024u * 4u, bqt_cb, &pqt_cb);
    fill_pattern(pqt2_p, qt2_p_bytes, 66);
    fill_pattern(pqt_is, qt_is_bytes, 77);
    fill_pattern(pqt_cb, 1024u * 4u, 88);
    BENCH_RUN("QTIP-2b GEMV (R=2, L=10, g=128)", 8, 15,
              kiln_apple_ops_qtip_matmul(ops, bqt2_p, bfl_s, bqt_is, bqt_cb, bx, by, 1u, N_dec, K_dec, 2u, 10u, G, 1, 1),
              qt2_p_bytes + fl_s_bytes + qt_is_bytes + (size_t)(K_dec + N_dec) * 4u, flops_dec);
    BENCH_RUN("QTIP-4b GEMV (R=4, L=10, g=128)", 8, 15,
              kiln_apple_ops_qtip_matmul(ops, bfl_p, bfl_s, bqt_is, bqt_cb, bx, by, 1u, N_dec, K_dec, 4u, 10u, G, 1, 1),
              fl_p_bytes + fl_s_bytes + qt_is_bytes + (size_t)(K_dec + N_dec) * 4u, flops_dec);

    /* ---- 2. M=512 Prefill GEMM Benchmarks (N=4096, K=4096) ---- */
    const uint32_t M_pf = 512u, N_pf = 4096u, K_pf = 4096u;
    const double flops_pf = 2.0 * (double)M_pf * (double)N_pf * (double)K_pf;
    printf("\n### 2. Prefill GEMM (M=%u, N=%u, K=%u — Metal 4 Neural Accelerators vs simdgroup_matrix)\n",
           M_pf, N_pf, K_pf);
    printf("| %-34s | %11s | %13s | %15s |\n", "Kernel", "Median Lat", "Eff Bandwidth", "Throughput");
    printf("|------------------------------------|------------:|--------------:|----------------:|\n");

    size_t pf_pq4_1_b = (size_t)N_pf * (K_pf / 128u) * sizeof(kiln_block_pq4_1);
    size_t pf_pq4_2_b = (size_t)N_pf * (K_pf / 256u) * sizeof(kiln_block_pq4_2);
    size_t pf_fl_b    = (size_t)N_pf * (K_pf / 8u) * 4u + (size_t)N_pf * (K_pf / G) * 2u;
    size_t pf_qt2_b   = (size_t)N_pf * (K_pf / 16u) * 4u + (size_t)N_pf * (K_pf / G) * 4u;
    size_t pf_act_b   = ((size_t)M_pf * K_pf + (size_t)M_pf * N_pf) * 4u;

    BENCH_RUN("PQ4_1 GEMM (Metal 4 MPP TensorOp)", 4, 11,
              kiln_apple_ops_pq4_1_matmul(ops, bw1, bx, bxr, by, M_pf, N_pf, K_pf, 1, 1),
              pf_pq4_1_b + pf_act_b, flops_pf);
    BENCH_RUN("PQ4_1 GEMM (simdgroup_matrix)", 4, 11,
              kiln_apple_ops_pq4_1_matmul(ops, bw1, bx, bxr, by, M_pf, N_pf, K_pf, 0, 1),
              pf_pq4_1_b + pf_act_b, flops_pf);
    BENCH_RUN("PQ4_2 GEMM (Metal 4 MPP TensorOp)", 4, 11,
              kiln_apple_ops_pq4_2_matmul(ops, bw2, bx, bxr, by, M_pf, N_pf, K_pf, 1, 1),
              pf_pq4_2_b + pf_act_b, flops_pf);
    BENCH_RUN("FLUTE-4b GEMM (Metal 4 MPP)", 4, 11,
              kiln_apple_ops_flute4_matmul(ops, bfl_p, bfl_s, bfl_lut, bx, by, M_pf, N_pf, K_pf, G, 1, 1),
              pf_fl_b + pf_act_b, flops_pf);
    BENCH_RUN("QTIP-2b GEMM (Metal 4 MPP)", 4, 11,
              kiln_apple_ops_qtip_matmul(ops, bqt2_p, bfl_s, bqt_is, bqt_cb, bx, by, M_pf, N_pf, K_pf, 2u, 10u, G, 1, 1),
              pf_qt2_b + pf_act_b, flops_pf);
    BENCH_RUN("QTIP-4b GEMM (Metal 4 MPP)", 4, 11,
              kiln_apple_ops_qtip_matmul(ops, bfl_p, bfl_s, bqt_is, bqt_cb, bx, by, M_pf, N_pf, K_pf, 4u, 10u, G, 1, 1),
              pf_fl_b + pf_act_b, flops_pf);

    /* Peak FP16 Metal 4 TensorOps GEMM (M=2048, N=4096, K=4096) */
    void *pa16 = NULL, *pb16 = NULL;
    CHECK_ALLOC(gpu, (size_t)2048u * 4096u * 2u, ba16, &pa16);
    CHECK_ALLOC(gpu, (size_t)4096u * 4096u * 2u, bb16, &pb16);
    CHECK_ALLOC(gpu, (size_t)2048u * 4096u * 4u, bc32, NULL);
    fill_pattern(pa16, (size_t)2048u * 4096u * 2u, 1);
    fill_pattern(pb16, (size_t)4096u * 4096u * 2u, 2);
    BENCH_RUN("FP16 GEMM 2048x4096x4096 (MPP)", 2, 9,
              kiln_apple_ops_fp16_gemm_mpp(ops, ba16, bb16, bc32, 2048u, 4096u, 4096u, 1),
              (size_t)(2048u * 4096u + 4096u * 4096u) * 2u + (size_t)2048u * 4096u * 4u,
              2.0 * 2048.0 * 4096.0 * 4096.0);

    kiln_apple_buffer_free(ba16); ba16 = NULL;
    kiln_apple_buffer_free(bb16); bb16 = NULL;
    kiln_apple_buffer_free(bc32); bc32 = NULL;
    kiln_apple_buffer_free(bw1); bw1 = NULL;
    kiln_apple_buffer_free(bw2); bw2 = NULL;
    kiln_apple_buffer_free(bfl_p); bfl_p = NULL;
    kiln_apple_buffer_free(bfl_s); bfl_s = NULL;
    kiln_apple_buffer_free(bfl_lut); bfl_lut = NULL;
    kiln_apple_buffer_free(bqt2_p); bqt2_p = NULL;
    kiln_apple_buffer_free(bqt_is); bqt_is = NULL;
    kiln_apple_buffer_free(bqt_cb); bqt_cb = NULL;
    kiln_apple_buffer_free(bx); bx = NULL;
    kiln_apple_buffer_free(bxr); bxr = NULL;
    kiln_apple_buffer_free(by); by = NULL;

    /* ---- 3. Compressed KV Flash-Attention Decode (hq=32, hkv=8, d=128) ---- */
    const uint32_t n_hq = 32u, n_hkv = 8u, d = 128u;
    const uint32_t n_kv_list[2] = { 4096u, 16384u };
    printf("\n### 3. Compressed KV Flash-Attention Decode (n_head_q=%u, n_head_kv=%u, d=%u)\n",
           n_hq, n_hkv, d);
    printf("| %-34s | %11s | %13s | %15s |\n", "Kernel", "Median Lat", "Eff Bandwidth", "Throughput");
    printf("|------------------------------------|------------:|--------------:|----------------:|\n");

    void *pq = NULL, *prk = NULL, *prv = NULL, *pk_osc = NULL, *pv_osc = NULL;
    void *pk_tq2 = NULL, *pk_tq3 = NULL, *pv_f16 = NULL;
    const uint32_t n_kv_max = 16384u;
    const uint32_t osc_stride = 4u + d / 4u;             /* 36 B/vec */
    const uint32_t tq2_stride = 4u + d / 4u + d / 8u;    /* 52 B/vec */
    const uint32_t tq3_stride = 4u + (d * 3u) / 8u + d / 8u; /* 68 B/vec */

    CHECK_ALLOC(gpu, (size_t)n_hq * d * 4u, bq, &pq);
    CHECK_ALLOC(gpu, (size_t)n_hq * d * 4u, bo, NULL);
    CHECK_ALLOC(gpu, (size_t)n_hkv * d * d * 4u, brk, &prk);
    CHECK_ALLOC(gpu, (size_t)n_hkv * d * d * 4u, brv, &prv);
    CHECK_ALLOC(gpu, (size_t)n_hkv * n_kv_max * osc_stride, bk_osc, &pk_osc);
    CHECK_ALLOC(gpu, (size_t)n_hkv * n_kv_max * osc_stride, bv_osc, &pv_osc);
    CHECK_ALLOC(gpu, (size_t)n_hkv * n_kv_max * tq2_stride, bk_tq2, &pk_tq2);
    CHECK_ALLOC(gpu, (size_t)n_hkv * n_kv_max * tq3_stride, bk_tq3, &pk_tq3);
    CHECK_ALLOC(gpu, (size_t)n_hkv * n_kv_max * d * 2u, bv_f16, &pv_f16);

    fill_pattern(pq, (size_t)n_hq * d * 4u, 3);
    fill_pattern(prk, (size_t)n_hkv * d * d * 4u, 4);
    fill_pattern(prv, (size_t)n_hkv * d * d * 4u, 5);
    fill_pattern(pk_osc, (size_t)n_hkv * n_kv_max * osc_stride, 6);
    fill_pattern(pv_osc, (size_t)n_hkv * n_kv_max * osc_stride, 7);
    fill_pattern(pk_tq2, (size_t)n_hkv * n_kv_max * tq2_stride, 8);
    fill_pattern(pk_tq3, (size_t)n_hkv * n_kv_max * tq3_stride, 9);
    fill_pattern(pv_f16, (size_t)n_hkv * n_kv_max * d * 2u, 10);

    for (int ki = 0; ki < 2; ++ki) {
        uint32_t n_kv = n_kv_list[ki];
        double fa_flops = 4.0 * (double)n_hq * (double)n_kv * (double)d;
        char lbl[64];

        snprintf(lbl, sizeof(lbl), "OSCAR2 FA-Decode (n_kv=%u)", n_kv);
        BENCH_RUN(lbl, 4, 11,
                  kiln_apple_ops_oscar2_decode(ops, bq, bk_osc, bv_osc, brk, brv, NULL, NULL,
                                               bo, n_hq, n_hkv, n_kv, d, 0.0883883f, 4u, 16u, 1),
                  (size_t)n_hkv * n_kv * osc_stride * 2u, fa_flops);

        snprintf(lbl, sizeof(lbl), "TQ2_QJL FA-Decode (n_kv=%u)", n_kv);
        BENCH_RUN(lbl, 4, 11,
                  kiln_apple_ops_tq_qjl_decode(ops, bq, bk_tq2, bv_f16, bo,
                                               n_hq, n_hkv, n_kv, d, 2u, 1, 0.0883883f,
                                               0x1111ULL, 0x2222ULL, 1),
                  (size_t)n_hkv * n_kv * (tq2_stride + d * 2u), fa_flops);

        snprintf(lbl, sizeof(lbl), "TQ3_QJL FA-Decode (n_kv=%u)", n_kv);
        BENCH_RUN(lbl, 4, 11,
                  kiln_apple_ops_tq_qjl_decode(ops, bq, bk_tq3, bv_f16, bo,
                                               n_hq, n_hkv, n_kv, d, 3u, 1, 0.0883883f,
                                               0x1111ULL, 0x2222ULL, 1),
                  (size_t)n_hkv * n_kv * (tq3_stride + d * 2u), fa_flops);
    }

cleanup:
    kiln_apple_buffer_free(ba16); kiln_apple_buffer_free(bb16); kiln_apple_buffer_free(bc32);
    kiln_apple_buffer_free(bw1); kiln_apple_buffer_free(bw2);
    kiln_apple_buffer_free(bfl_p); kiln_apple_buffer_free(bfl_s); kiln_apple_buffer_free(bfl_lut);
    kiln_apple_buffer_free(bqt2_p); kiln_apple_buffer_free(bqt_is); kiln_apple_buffer_free(bqt_cb);
    kiln_apple_buffer_free(bx); kiln_apple_buffer_free(bxr); kiln_apple_buffer_free(by);
    kiln_apple_buffer_free(bq); kiln_apple_buffer_free(bo);
    kiln_apple_buffer_free(brk); kiln_apple_buffer_free(brv);
    kiln_apple_buffer_free(bk_osc); kiln_apple_buffer_free(bv_osc);
    kiln_apple_buffer_free(bk_tq2); kiln_apple_buffer_free(bk_tq3);
    kiln_apple_buffer_free(bv_f16);

    kiln_apple_ops_destroy(ops);
    kiln_apple_close(gpu);
    return ret;
}
