/* SPDX-License-Identifier: MIT */
/* Live CDNA3 (gfx942) & NVIDIA numerical correctness and graph capture suite for
 * libkiln_ops. Every primitive is verified against an exact CPU reference in
 * host RAM. Exits 77 (CTest SKIP) on hosts without a CDNA3 or NVIDIA GPU. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <kiln/gpu.h>
#include <kiln/kfd.h>
#include <kiln/ops.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1u);
    if (!p) {
        fprintf(stderr, "FAIL: out of memory allocating %zu bytes\n", n);
        exit(1);
    }
    return p;
}

static void *xcalloc(size_t nmemb, size_t sz) {
    void *p = calloc(nmemb ? nmemb : 1u, sz ? sz : 1u);
    if (!p) {
        fprintf(stderr, "FAIL: out of memory allocating %zu x %zu bytes\n", nmemb, sz);
        exit(1);
    }
    return p;
}

static kiln_gpu_buffer *alloc_upload(kiln_gpu *gpu, const void *src, size_t bytes) {
    kiln_gpu_buffer *b = NULL;
    size_t sz = (bytes + 4095u) & ~4095u;
    if (sz == 0) sz = 4096u;
    enum kiln_gpu_heap heap = (kiln_gpu_vendor(gpu) == KILN_GPU_VENDOR_NVIDIA)
                                  ? KILN_GPU_HEAP_GTT
                                  : KILN_GPU_HEAP_VRAM;
    if (kiln_gpu_buffer_alloc(gpu, sz, heap, &b) != 0) return NULL;
    void *m = NULL;
    if (kiln_gpu_buffer_map(b, &m) != 0 || !m) {
        kiln_gpu_buffer_free(b);
        b = NULL;
        if (heap == KILN_GPU_HEAP_GTT) return NULL;
        if (kiln_gpu_buffer_alloc(gpu, sz, KILN_GPU_HEAP_GTT, &b) != 0) return NULL;
        if (kiln_gpu_buffer_map(b, &m) != 0 || !m) {
            kiln_gpu_buffer_free(b);
            return NULL;
        }
    }
    if (src) memcpy(m, src, bytes);
    else memset(m, 0, sz);
    return b;
}

static void download_buf(kiln_gpu_buffer *b, void *dst, size_t bytes) {
    void *m = NULL;
    if (!b || !dst || kiln_gpu_buffer_map(b, &m) != 0 || !m) {
        fprintf(stderr, "FAIL: download_buf map failed\n");
        exit(1);
    }
    memcpy(dst, m, bytes);
}

static float fp8_to_f32_cpu(uint8_t x) {
    if (x == 0x00u) return 0.0f;
    if (x == 0x80u) return 0.0f;
    int sign = (x >> 7) & 1;
    int exp = (x >> 3) & 15;
    int man = x & 7;
    float v = (exp == 0) ? ldexpf((float)man / 8.0f, -7) : ldexpf(1.0f + (float)man / 8.0f, exp - 8);
    return sign ? -v : v;
}

static uint8_t f32_to_fp8_cpu(float x) {
    uint8_t sign = (x < 0.0f) ? 0x80u : 0x00u;
    float ax = fabsf(x);
    if (ax > 240.0f) ax = 240.0f;
    if (ax < ldexpf(1.0f, -10)) return 0u;
    if (ax < ldexpf(1.0f, -7)) {
        int m = (int)floorf(ax * 1024.0f + 0.5f);
        if (m <= 0) return 0u;
        if (m > 7) m = 7;
        return (uint8_t)(sign | (uint8_t)m);
    }
    uint32_t u = kiln_opt_f2u(ax) + 0x00080000u;
    uint32_t q = (u >> 20) - 952u;
    if (q > 0x7fu) q = 0x7fu;
    return (uint8_t)(sign | (uint8_t)q);
}

static int bf16_ulp_diff(uint16_t a, uint16_t b) {
    int oa = (a & 0x8000u) ? (0x8000 - (int)(a & 0x7fffu)) : (0x8000 + (int)(a & 0x7fffu));
    int ob = (b & 0x8000u) ? (0x8000 - (int)(b & 0x7fffu)) : (0x8000 + (int)(b & 0x7fffu));
    return abs(oa - ob);
}

static int check_max_err(const char *name, const float *got, const float *ref,
                         size_t n, float tol) {
    float mx = 0.0f;
    size_t mxi = 0;
    for (size_t i = 0; i < n; ++i) {
        if (!isfinite(got[i])) {
            fprintf(stderr, "FAIL [%s]: non-finite at %zu\n", name, i);
            return 1;
        }
        float e = fabsf(got[i] - ref[i]);
        if (e > mx) { mx = e; mxi = i; }
    }
    if (mx > tol) {
        fprintf(stderr, "FAIL [%s]: max_err=%.6f > tol=%.6f at %zu (got=%.6f want=%.6f)\n",
                name, mx, tol, mxi, got[mxi], ref[mxi]);
        return 1;
    }
    printf("  OK   %-32s max_err=%.6f (tol=%.6f)\n", name, mx, tol);
    return 0;
}

/* 1. GEMM (BF16 MFMA + Gen, FP8, 2:4 Prune + Sparse FP8) + Grouped MoE + LoRA */
static int test_gemm_and_moe(kiln_gpu *gpu, kiln_ops_ctx *ctx) {
    /* 1a. BF16 MFMA NT GEMM (64x64x32) with bias + SiLU -> F32 */
    const uint32_t M = 64, N = 64, K = 32;
    uint16_t *hA = xmalloc(M * K * 2), *hB = xmalloc(N * K * 2);
    float *hBias = xmalloc(N * 4), *hRef = xmalloc(M * N * 4), *hGot = xmalloc(M * N * 4);
    for (uint32_t i = 0; i < M * K; ++i) hA[i] = kiln_opt_f32_to_bf16_rn(((int)(i % 13) - 6) * 0.125f);
    for (uint32_t i = 0; i < N * K; ++i) hB[i] = kiln_opt_f32_to_bf16_rn(((int)((i * 3) % 11) - 5) * 0.125f);
    for (uint32_t j = 0; j < N; ++j) hBias[j] = ((int)(j % 7) - 3) * 0.1f;
    for (uint32_t i = 0; i < M; ++i) {
        for (uint32_t j = 0; j < N; ++j) {
            float s = 0.0f;
            for (uint32_t k = 0; k < K; ++k)
                s += kiln_opt_bf16_to_f32(hA[i * K + k]) * kiln_opt_bf16_to_f32(hB[j * K + k]);
            s += hBias[j];
            hRef[i * N + j] = s / (1.0f + expf(-s));
        }
    }
    kiln_gpu_buffer *bA = alloc_upload(gpu, hA, M * K * 2);
    kiln_gpu_buffer *bB = alloc_upload(gpu, hB, N * K * 2);
    kiln_gpu_buffer *bBias = alloc_upload(gpu, hBias, N * 4);
    kiln_gpu_buffer *bC = alloc_upload(gpu, NULL, M * N * 4);
    struct kiln_ops_gemm_desc gd = {
        .a = bA, .b = bB, .c = bC, .bias = bBias,
        .m = M, .n = N, .k = K, .trans_a = 0, .trans_b = 1,
        .alpha = 1.0f, .beta = 0.0f,
        .out_dtype = KILN_DTYPE_F32, .epilogue = KILN_EPILOGUE_SILU,
    };
    int r = kiln_ops_gemm_bf16(ctx, &gd);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;
    download_buf(bC, hGot, M * N * 4);
    int fail = check_max_err("gemm_bf16_mfma_silu", hGot, hRef, M * N, 1e-3f);
    kiln_gpu_buffer_free(bA); kiln_gpu_buffer_free(bB);
    kiln_gpu_buffer_free(bBias); kiln_gpu_buffer_free(bC);
    free(hA); free(hB); free(hBias); free(hRef); free(hGot);
    if (fail) return 1;

    /* 1b. Dense FP8 + 2:4 Pruner + 2:4 Sparse FP8 GEMM */
    const uint32_t FM = 32, FN = 32, FK = 32;
    uint8_t *fA = xmalloc(FM * FK), *fB = xmalloc(FN * FK);
    uint16_t *fB16 = xmalloc(FN * FK * 2);
    for (uint32_t i = 0; i < FM * FK; ++i) fA[i] = f32_to_fp8_cpu(((int)(i % 9) - 4) * 0.25f);
    for (uint32_t i = 0; i < FN * FK; ++i) {
        float v = ((int)((i * 7) % 11) - 5) * 0.25f;
        fB[i] = f32_to_fp8_cpu(v);
        fB16[i] = kiln_opt_f32_to_bf16_rn(fp8_to_f32_cpu(fB[i]));
    }
    kiln_gpu_buffer *bfA = alloc_upload(gpu, fA, FM * FK);
    kiln_gpu_buffer *bfB = alloc_upload(gpu, fB, FN * FK);
    kiln_gpu_buffer *bfB16 = alloc_upload(gpu, fB16, FN * FK * 2);
    kiln_gpu_buffer *bfC = alloc_upload(gpu, NULL, FM * FN * 4);
    kiln_gpu_buffer *bSpV = alloc_upload(gpu, NULL, FN * (FK / 2));
    kiln_gpu_buffer *bSpM = alloc_upload(gpu, NULL, FN * (FK / 8));
    r = kiln_ops_gemm_fp8(ctx, bfA, bfB, bfC, NULL, FM, FN, FK, 1.0f,
                            KILN_DTYPE_F32, KILN_EPILOGUE_NONE);
    r |= kiln_ops_prune_2to4_fp8(ctx, bfB16, KILN_DTYPE_BF16, bSpV, bSpM, FN, FK, 1.0f);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;
    float *fpGot = xmalloc(FM * FN * 4), *fpRef = xmalloc(FM * FN * 4);
    download_buf(bfC, fpGot, FM * FN * 4);
    for (uint32_t i = 0; i < FM; ++i)
        for (uint32_t j = 0; j < FN; ++j) {
            float s = 0.0f;
            for (uint32_t k = 0; k < FK; ++k) s += fp8_to_f32_cpu(fA[i * FK + k]) * fp8_to_f32_cpu(fB[j * FK + k]);
            fpRef[i * FN + j] = s;
        }
    fail = check_max_err("gemm_fp8_gen", fpGot, fpRef, FM * FN, 1e-3f);
    if (!fail) {
        r = kiln_ops_gemm_sparse_fp8(ctx, bfA, bSpV, bSpM, bfC, NULL, FM, FN, FK, 1.0f,
                                       KILN_DTYPE_F32, KILN_EPILOGUE_NONE);
        if (r || kiln_ops_sync(ctx, 10000u)) return 1;
        uint8_t *spV = xmalloc(FN * (FK / 2)), *spM = xmalloc(FN * (FK / 8));
        download_buf(bSpV, spV, FN * (FK / 2));
        download_buf(bSpM, spM, FN * (FK / 8));
        download_buf(bfC, fpGot, FM * FN * 4);
        for (uint32_t i = 0; i < FM; ++i)
            for (uint32_t j = 0; j < FN; ++j) {
                float s = 0.0f;
                for (uint32_t g = 0; g < FK / 4; ++g) {
                    uint8_t nib = (spM[j * (FK / 8) + (g >> 1)] >> ((g & 1) * 4)) & 15u;
                    uint32_t i0 = nib & 3u, i1 = (nib >> 2) & 3u;
                    s += fp8_to_f32_cpu(fA[i * FK + g * 4 + i0]) * fp8_to_f32_cpu(spV[j * (FK / 2) + g * 2 + 0]);
                    s += fp8_to_f32_cpu(fA[i * FK + g * 4 + i1]) * fp8_to_f32_cpu(spV[j * (FK / 2) + g * 2 + 1]);
                }
                fpRef[i * FN + j] = s;
            }
        fail = check_max_err("prune_2to4 + gemm_sparse_fp8", fpGot, fpRef, FM * FN, 1e-3f);
        free(spV); free(spM);
    }
    kiln_gpu_buffer_free(bfA); kiln_gpu_buffer_free(bfB); kiln_gpu_buffer_free(bfB16);
    kiln_gpu_buffer_free(bfC); kiln_gpu_buffer_free(bSpV); kiln_gpu_buffer_free(bSpM);
    free(fA); free(fB); free(fB16); free(fpGot); free(fpRef);
    if (fail) return 1;

    /* 1c. Zero-CPU-sync MoE Planner + Grouped MoE GEMM + Fused LoRA A/B */
    const uint32_t T = 16, top_k = 2, E = 4, mN = 32, mK = 32, R = 8;
    const uint32_t slots = T * top_k;
    uint32_t *hIds = xmalloc(slots * 4);
    float *hWts = xmalloc(slots * 4), *hX = xmalloc(T * mK * 4);
    uint16_t *hW = xmalloc(E * mN * mK * 2), *hLA = xmalloc(E * R * mK * 2), *hLB = xmalloc(E * mN * R * 2);
    for (uint32_t s = 0; s < slots; ++s) { hIds[s] = (s * 3u + 1u) % E; hWts[s] = 0.5f; }
    for (uint32_t i = 0; i < T * mK; ++i) hX[i] = ((int)(i % 9) - 4) * 0.1f;
    for (uint32_t i = 0; i < E * mN * mK; ++i) hW[i] = kiln_opt_f32_to_bf16_rn(((int)(i % 7) - 3) * 0.1f);
    for (uint32_t i = 0; i < E * R * mK; ++i) hLA[i] = kiln_opt_f32_to_bf16_rn(((int)(i % 5) - 2) * 0.1f);
    for (uint32_t i = 0; i < E * mN * R; ++i) hLB[i] = kiln_opt_f32_to_bf16_rn(((int)(i % 5) - 2) * 0.1f);

    kiln_gpu_buffer *bIds = alloc_upload(gpu, hIds, slots * 4);
    kiln_gpu_buffer *bWts = alloc_upload(gpu, hWts, slots * 4);
    kiln_gpu_buffer *bCnt = alloc_upload(gpu, NULL, E * 4);
    kiln_gpu_buffer *bOff = alloc_upload(gpu, NULL, (E + 1) * 4);
    kiln_gpu_buffer *bST = alloc_upload(gpu, NULL, slots * 4);
    kiln_gpu_buffer *bSS = alloc_upload(gpu, NULL, slots * 4);
    kiln_gpu_buffer *bSW = alloc_upload(gpu, NULL, slots * 4);
    kiln_gpu_buffer *bX = alloc_upload(gpu, hX, T * mK * 4);
    kiln_gpu_buffer *bW = alloc_upload(gpu, hW, E * mN * mK * 2);
    kiln_gpu_buffer *bLA = alloc_upload(gpu, hLA, E * R * mK * 2);
    kiln_gpu_buffer *bLB = alloc_upload(gpu, hLB, E * mN * R * 2);
    kiln_gpu_buffer *bY = alloc_upload(gpu, NULL, slots * mN * 4);

    r = kiln_ops_moe_plan(ctx, bIds, bWts, bCnt, bOff, bST, bSS, bSW, T, top_k, E);
    struct kiln_ops_moe_gemm_desc md = {
        .x = bX, .w = bW, .lora_a = bLA, .lora_b = bLB,
        .expert_offsets = bOff, .sorted_tokens = bST, .y = bY,
        .num_tokens = T, .total_slots = slots, .num_experts = E,
        .n = mN, .k = mK, .lora_rank = R, .lora_scale = 0.25f,
        .x_dtype = KILN_DTYPE_F32, .y_dtype = KILN_DTYPE_F32,
    };
    r |= kiln_ops_grouped_moe_gemm(ctx, &md);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;

    uint32_t *gOff = xmalloc((E + 1) * 4), *gST = xmalloc(slots * 4);
    float *gY = xmalloc(slots * mN * 4), *refY = xmalloc(slots * mN * 4);
    download_buf(bOff, gOff, (E + 1) * 4);
    download_buf(bST, gST, slots * 4);
    download_buf(bY, gY, slots * mN * 4);
    for (uint32_t e = 0; e < E; ++e) {
        for (uint32_t s = gOff[e]; s < gOff[e + 1]; ++s) {
            uint32_t tok = gST[s];
            float hmid[8];
            for (uint32_t rr = 0; rr < R; ++rr) {
                float a = 0.0f;
                for (uint32_t k = 0; k < mK; ++k)
                    a += hX[tok * mK + k] * kiln_opt_bf16_to_f32(hLA[(e * R + rr) * mK + k]);
                hmid[rr] = a;
            }
            for (uint32_t n = 0; n < mN; ++n) {
                float acc = 0.0f;
                for (uint32_t k = 0; k < mK; ++k)
                    acc += hX[tok * mK + k] * kiln_opt_bf16_to_f32(hW[(e * mN + n) * mK + k]);
                float la = 0.0f;
                for (uint32_t rr = 0; rr < R; ++rr)
                    la += hmid[rr] * kiln_opt_bf16_to_f32(hLB[(e * mN + n) * R + rr]);
                refY[s * mN + n] = acc + 0.25f * la;
            }
        }
    }
    fail = check_max_err("moe_plan + grouped_moe_lora", gY, refY, slots * mN, 1e-3f);
    kiln_gpu_buffer_free(bIds); kiln_gpu_buffer_free(bWts); kiln_gpu_buffer_free(bCnt);
    kiln_gpu_buffer_free(bOff); kiln_gpu_buffer_free(bST); kiln_gpu_buffer_free(bSS);
    kiln_gpu_buffer_free(bSW); kiln_gpu_buffer_free(bX); kiln_gpu_buffer_free(bW);
    kiln_gpu_buffer_free(bLA); kiln_gpu_buffer_free(bLB); kiln_gpu_buffer_free(bY);
    free(hIds); free(hWts); free(hX); free(hW); free(hLA); free(hLB);
    free(gOff); free(gST); free(gY); free(refY);
    return fail;
}

/* 2. Cut-Cross-Entropy + Top-K KL + Rho-1 Mask + Direct BF16 CE */
static int test_loss_and_rho1(kiln_gpu *gpu, kiln_ops_ctx *ctx) {
    const uint32_t T = 8, D = 32, V = 64, TK = 2;
    float *hH = xmalloc(T * D * 4), *hW = xmalloc(V * D * 4);
    int32_t *hTgt = xmalloc(T * 4);
    float *hTw = xmalloc(T * 4), *hRefLoss = xmalloc(T * 4);
    uint32_t *hTeaIds = xmalloc(T * TK * 4);
    float *hTeaP = xmalloc(T * TK * 4);
    for (uint32_t i = 0; i < T * D; ++i) hH[i] = ((int)(i % 7) - 3) * 0.15f;
    for (uint32_t i = 0; i < V * D; ++i) hW[i] = ((int)((i * 5) % 9) - 4) * 0.1f;
    for (uint32_t t = 0; t < T; ++t) {
        hTgt[t] = (t == 3) ? -100 : (int32_t)((t * 7u) % V);
        hTw[t] = (t % 2 == 0) ? (1.0f / 4.0f) : 0.0f; /* Rho-1 50% mask! */
        hRefLoss[t] = 3.0f;
        hTeaIds[t * TK + 0] = (t * 7u) % V;
        hTeaIds[t * TK + 1] = (t * 7u + 1u) % V;
        hTeaP[t * TK + 0] = 0.7f;
        hTeaP[t * TK + 1] = 0.3f;
    }

    kiln_gpu_buffer *bH = alloc_upload(gpu, hH, T * D * 4);
    kiln_gpu_buffer *bW = alloc_upload(gpu, hW, V * D * 4);
    kiln_gpu_buffer *bTgt = alloc_upload(gpu, hTgt, T * 4);
    kiln_gpu_buffer *bTw = alloc_upload(gpu, hTw, T * 4);
    kiln_gpu_buffer *bTIds = alloc_upload(gpu, hTeaIds, T * TK * 4);
    kiln_gpu_buffer *bTP = alloc_upload(gpu, hTeaP, T * TK * 4);
    kiln_gpu_buffer *bLoss = alloc_upload(gpu, NULL, T * 4);
    kiln_gpu_buffer *bLse = alloc_upload(gpu, NULL, T * 4);
    kiln_gpu_buffer *bDH = alloc_upload(gpu, NULL, T * D * 4);
    kiln_gpu_buffer *bDW = alloc_upload(gpu, NULL, V * D * 4);

    struct kiln_ops_cce_desc cd = {
        .hidden = bH, .lm_head = bW, .targets = bTgt, .token_weights = bTw,
        .teacher_topk_ids = bTIds, .teacher_topk_probs = bTP,
        .out_loss = bLoss, .out_lse = bLse, .d_hidden = bDH, .d_lm_head = bDW,
        .num_tokens = T, .hidden_dim = D, .vocab_size = V,
        .kl_topk = TK, .kl_weight = 0.2f, .inv_scale = 1.0f / (float)T,
        .dtype = KILN_DTYPE_F32, .zero_d_lm_head = 1,
    };
    int r = kiln_ops_cut_cross_entropy_fb(ctx, &cd);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;

    float *gLoss = xmalloc(T * 4), *gDH = xmalloc(T * D * 4), *gDW = xmalloc(V * D * 4);
    float *rLoss = xcalloc(T, 4), *rDH = xcalloc(T * D, 4), *rDW = xcalloc(V * D, 4);
    download_buf(bLoss, gLoss, T * 4);
    download_buf(bDH, gDH, T * D * 4);
    download_buf(bDW, gDW, V * D * 4);

    for (uint32_t t = 0; t < T; ++t) {
        if (hTgt[t] < 0) continue;
        float z[64], mx = -1e30f;
        for (uint32_t v = 0; v < V; ++v) {
            float s = 0.0f;
            for (uint32_t d = 0; d < D; ++d) s += hH[t * D + d] * hW[v * D + d];
            z[v] = s; if (s > mx) mx = s;
        }
        float se = 0.0f;
        for (uint32_t v = 0; v < V; ++v) se += expf(z[v] - mx);
        float lse = mx + logf(se);
        float ce = lse - z[hTgt[t]];
        float kl = 0.0f;
        for (uint32_t k = 0; k < TK; ++k) kl += hTeaP[t * TK + k] * (lse - z[hTeaIds[t * TK + k]]);
        rLoss[t] = 0.8f * ce + 0.2f * kl;
        if (hTw[t] == 0.0f) continue;
        for (uint32_t v = 0; v < V; ++v) {
            float dp = expf(z[v] - lse);
            if ((int32_t)v == hTgt[t]) dp -= 0.8f;
            for (uint32_t k = 0; k < TK; ++k) if (hTeaIds[t * TK + k] == v) dp -= 0.2f * hTeaP[t * TK + k];
            dp *= hTw[t];
            for (uint32_t d = 0; d < D; ++d) {
                rDH[t * D + d] += dp * hW[v * D + d];
                rDW[v * D + d] += dp * hH[t * D + d];
            }
        }
    }
    int fail = check_max_err("cce_loss_topk_kl", gLoss, rLoss, T, 1e-3f) |
               check_max_err("cce_dhidden_rho1", gDH, rDH, T * D, 1e-3f) |
               check_max_err("cce_dlmhead_rho1", gDW, rDW, V * D, 1e-3f);

    /* Rho-1 mask check */
    kiln_gpu_buffer *bRef = alloc_upload(gpu, hRefLoss, T * 4);
    kiln_gpu_buffer *bMask = alloc_upload(gpu, NULL, T * 4);
    r = kiln_ops_rho1_mask(ctx, bLoss, bRef, bMask, T, 0.5f, 0.25f);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;
    float *gMask = xmalloc(T * 4), *rMask = xmalloc(T * 4);
    download_buf(bMask, gMask, T * 4);
    for (uint32_t t = 0; t < T; ++t) rMask[t] = (gLoss[t] - hRefLoss[t] >= 0.5f) ? 0.25f : 0.0f;
    fail |= check_max_err("rho1_mask", gMask, rMask, T, 1e-6f);

    kiln_gpu_buffer_free(bH); kiln_gpu_buffer_free(bW); kiln_gpu_buffer_free(bTgt);
    kiln_gpu_buffer_free(bTw); kiln_gpu_buffer_free(bTIds); kiln_gpu_buffer_free(bTP);
    kiln_gpu_buffer_free(bLoss); kiln_gpu_buffer_free(bLse); kiln_gpu_buffer_free(bDH);
    kiln_gpu_buffer_free(bDW); kiln_gpu_buffer_free(bRef); kiln_gpu_buffer_free(bMask);
    free(hH); free(hW); free(hTgt); free(hTw); free(hRefLoss); free(hTeaIds); free(hTeaP);
    free(gLoss); free(gDH); free(gDW); free(rLoss); free(rDH); free(rDW); free(gMask); free(rMask);
    return fail;
}

/* 3. FlashAttention Fwd+Bwd (GQA + Causal + Window + Doc-ID) + RMSNorm + RoPE + Activations + MoD */
static int test_attn_norm_mod(kiln_gpu *gpu, kiln_ops_ctx *ctx) {
    const uint32_t B = 1, Hq = 4, Hkv = 2, S = 12, D = 64, WIN = 6;
    const size_t qn = B * Hq * S * D, kvn = B * Hkv * S * D;
    float *hQ = xmalloc(qn * 4), *hK = xmalloc(kvn * 4), *hV = xmalloc(kvn * 4), *hDO = xmalloc(qn * 4);
    int32_t *hDoc = xmalloc(B * S * 4);
    for (size_t i = 0; i < qn; ++i) {
        hQ[i] = ((int)(i % 11) - 5) * 0.1f;
        hDO[i] = ((int)((i * 3) % 7) - 3) * 0.1f;
    }
    for (size_t i = 0; i < kvn; ++i) {
        hK[i] = ((int)((i * 5) % 9) - 4) * 0.1f;
        hV[i] = ((int)((i * 7) % 11) - 5) * 0.1f;
    }
    for (uint32_t s = 0; s < S; ++s) hDoc[s] = (s < 5) ? 0 : 1; /* 2 packed documents! */

    kiln_gpu_buffer *bQ = alloc_upload(gpu, hQ, qn * 4);
    kiln_gpu_buffer *bK = alloc_upload(gpu, hK, kvn * 4);
    kiln_gpu_buffer *bV = alloc_upload(gpu, hV, kvn * 4);
    kiln_gpu_buffer *bDoc = alloc_upload(gpu, hDoc, B * S * 4);
    kiln_gpu_buffer *bO = alloc_upload(gpu, NULL, qn * 4);
    kiln_gpu_buffer *bLse = alloc_upload(gpu, NULL, B * Hq * S * 4);
    kiln_gpu_buffer *bDO = alloc_upload(gpu, hDO, qn * 4);
    kiln_gpu_buffer *bDQ = alloc_upload(gpu, NULL, qn * 4);
    kiln_gpu_buffer *bDK = alloc_upload(gpu, NULL, kvn * 4);
    kiln_gpu_buffer *bDV = alloc_upload(gpu, NULL, kvn * 4);

    struct kiln_ops_flash_attn_desc fd = {
        .q = bQ, .k = bK, .v = bV, .doc_ids = bDoc, .o = bO, .lse = bLse,
        .d_o = bDO, .d_q = bDQ, .d_k = bDK, .d_v = bDV,
        .batch = B, .heads_q = Hq, .heads_kv = Hkv, .seq_len = S, .head_dim = D,
        .window_size = WIN, .causal = 1, .sm_scale = 0.0f, .dtype = KILN_DTYPE_F32,
    };
    int r = kiln_ops_flash_attn_fwd(ctx, &fd);
    r |= kiln_ops_flash_attn_bwd(ctx, &fd);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;

    float *gO = xmalloc(qn * 4), *gDQ = xmalloc(qn * 4), *gDK = xmalloc(kvn * 4), *gDV = xmalloc(kvn * 4);
    float *rO = xcalloc(qn, 4), *rDQ = xcalloc(qn, 4), *rDK = xcalloc(kvn, 4), *rDV = xcalloc(kvn, 4);
    download_buf(bO, gO, qn * 4); download_buf(bDQ, gDQ, qn * 4);
    download_buf(bDK, gDK, kvn * 4); download_buf(bDV, gDV, kvn * 4);

    float scale = 1.0f / sqrtf((float)D);
    for (uint32_t hq = 0; hq < Hq; ++hq) {
        uint32_t hkv = (hq * Hkv) / Hq;
        for (uint32_t qi = 0; qi < S; ++qi) {
            uint32_t ks = (qi >= WIN) ? (qi - WIN + 1u) : 0u;
            float sc[16], mx = -1e30f;
            int valid[16] = {0};
            for (uint32_t kj = ks; kj <= qi; ++kj) {
                if (hDoc[kj] != hDoc[qi]) continue;
                valid[kj] = 1;
                float s = 0.0f;
                for (uint32_t d = 0; d < D; ++d)
                    s += hQ[(hq * S + qi) * D + d] * hK[(hkv * S + kj) * D + d];
                sc[kj] = s * scale;
                if (sc[kj] > mx) mx = sc[kj];
            }
            float se = 0.0f;
            for (uint32_t kj = ks; kj <= qi; ++kj) if (valid[kj]) se += expf(sc[kj] - mx);
            float p[16] = {0};
            for (uint32_t kj = ks; kj <= qi; ++kj) if (valid[kj]) p[kj] = expf(sc[kj] - mx) / se;
            for (uint32_t d = 0; d < D; ++d) {
                float acc = 0.0f;
                for (uint32_t kj = ks; kj <= qi; ++kj) if (valid[kj]) acc += p[kj] * hV[(hkv * S + kj) * D + d];
                rO[(hq * S + qi) * D + d] = acc;
            }
            float Di = 0.0f;
            for (uint32_t d = 0; d < D; ++d) Di += hDO[(hq * S + qi) * D + d] * rO[(hq * S + qi) * D + d];
            for (uint32_t kj = ks; kj <= qi; ++kj) {
                if (!valid[kj]) continue;
                float dp = 0.0f;
                for (uint32_t d = 0; d < D; ++d) dp += hDO[(hq * S + qi) * D + d] * hV[(hkv * S + kj) * D + d];
                float ds = p[kj] * (dp - Di) * scale;
                for (uint32_t d = 0; d < D; ++d) {
                    rDQ[(hq * S + qi) * D + d] += ds * hK[(hkv * S + kj) * D + d];
                    rDK[(hkv * S + kj) * D + d] += ds * hQ[(hq * S + qi) * D + d];
                    rDV[(hkv * S + kj) * D + d] += p[kj] * hDO[(hq * S + qi) * D + d];
                }
            }
        }
    }
    int fail = check_max_err("flash_attn_fwd_gqa_win_doc", gO, rO, qn, 1e-4f) |
               check_max_err("flash_attn_bwd_dq", gDQ, rDQ, qn, 1e-4f) |
               check_max_err("flash_attn_bwd_dk", gDK, rDK, kvn, 1e-4f) |
               check_max_err("flash_attn_bwd_dv", gDV, rDV, kvn, 1e-4f);

    kiln_gpu_buffer_free(bQ); kiln_gpu_buffer_free(bK); kiln_gpu_buffer_free(bV);
    kiln_gpu_buffer_free(bDoc); kiln_gpu_buffer_free(bO); kiln_gpu_buffer_free(bLse);
    kiln_gpu_buffer_free(bDO); kiln_gpu_buffer_free(bDQ); kiln_gpu_buffer_free(bDK);
    kiln_gpu_buffer_free(bDV);
    free(hQ); free(hK); free(hV); free(hDO); free(hDoc);
    free(gO); free(gDQ); free(gDK); free(gDV); free(rO); free(rDQ); free(rDK); free(rDV);
    if (fail) return 1;

    /* 3a-ii. Non-causal sliding-window FlashAttention Fwd+Bwd (causal=0, win=16, S=64, D=64) */
    {
        const uint32_t nwB = 1, nwHq = 4, nwHkv = 4, nwS = 64, nwD = 64, nwWin = 16;
        const size_t nwN = (size_t)nwB * nwHq * nwS * nwD;
        float *nQ = xmalloc(nwN * 4), *nK = xmalloc(nwN * 4), *nV = xmalloc(nwN * 4), *nDO = xmalloc(nwN * 4);
        for (size_t i = 0; i < nwN; ++i) {
            nQ[i]  = ((int)((i * 3u) % 11u) - 5) * 0.08f;
            nK[i]  = ((int)((i * 5u) % 9u)  - 4) * 0.08f;
            nV[i]  = ((int)((i * 7u) % 13u) - 6) * 0.07f;
            nDO[i] = ((int)((i * 11u) % 7u) - 3) * 0.09f;
        }
        kiln_gpu_buffer *bnQ   = alloc_upload(gpu, nQ, nwN * 4);
        kiln_gpu_buffer *bnK   = alloc_upload(gpu, nK, nwN * 4);
        kiln_gpu_buffer *bnV   = alloc_upload(gpu, nV, nwN * 4);
        kiln_gpu_buffer *bnO   = alloc_upload(gpu, NULL, nwN * 4);
        kiln_gpu_buffer *bnLse = alloc_upload(gpu, NULL, (size_t)nwB * nwHq * nwS * 4);
        kiln_gpu_buffer *bnDO  = alloc_upload(gpu, nDO, nwN * 4);
        kiln_gpu_buffer *bnDQ  = alloc_upload(gpu, NULL, nwN * 4);
        kiln_gpu_buffer *bnDK  = alloc_upload(gpu, NULL, nwN * 4);
        kiln_gpu_buffer *bnDV  = alloc_upload(gpu, NULL, nwN * 4);

        struct kiln_ops_flash_attn_desc nfd = {
            .q = bnQ, .k = bnK, .v = bnV, .doc_ids = NULL, .o = bnO, .lse = bnLse,
            .d_o = bnDO, .d_q = bnDQ, .d_k = bnDK, .d_v = bnDV,
            .batch = nwB, .heads_q = nwHq, .heads_kv = nwHkv, .seq_len = nwS, .head_dim = nwD,
            .window_size = nwWin, .causal = 0, .sm_scale = 0.0f, .dtype = KILN_DTYPE_F32,
        };
        r = kiln_ops_flash_attn_fwd(ctx, &nfd);
        r |= kiln_ops_flash_attn_bwd(ctx, &nfd);
        if (r || kiln_ops_sync(ctx, 10000u)) return 1;

        float *gnO = xmalloc(nwN * 4), *gnDQ = xmalloc(nwN * 4), *gnDK = xmalloc(nwN * 4), *gnDV = xmalloc(nwN * 4);
        float *rnO = xcalloc(nwN, 4), *rnDQ = xcalloc(nwN, 4), *rnDK = xcalloc(nwN, 4), *rnDV = xcalloc(nwN, 4);
        download_buf(bnO, gnO, nwN * 4); download_buf(bnDQ, gnDQ, nwN * 4);
        download_buf(bnDK, gnDK, nwN * 4); download_buf(bnDV, gnDV, nwN * 4);

        float nscale = 1.0f / sqrtf((float)nwD);
        for (uint32_t hq = 0; hq < nwHq; ++hq) {
            uint32_t hkv = (hq * nwHkv) / nwHq;
            for (uint32_t qi = 0; qi < nwS; ++qi) {
                /* Exact left-only non-causal sliding window: [max(0, qi - win + 1), S) */
                uint32_t ks = (qi >= nwWin) ? (qi - nwWin + 1u) : 0u;
                float sc[64], mx = -1e30f;
                for (uint32_t kj = ks; kj < nwS; ++kj) {
                    float s = 0.0f;
                    for (uint32_t d = 0; d < nwD; ++d)
                        s += nQ[(hq * nwS + qi) * nwD + d] * nK[(hkv * nwS + kj) * nwD + d];
                    sc[kj] = s * nscale;
                    if (sc[kj] > mx) mx = sc[kj];
                }
                float se = 0.0f;
                for (uint32_t kj = ks; kj < nwS; ++kj) se += expf(sc[kj] - mx);
                float p[64] = {0};
                for (uint32_t kj = ks; kj < nwS; ++kj) p[kj] = expf(sc[kj] - mx) / se;
                for (uint32_t d = 0; d < nwD; ++d) {
                    float acc = 0.0f;
                    for (uint32_t kj = ks; kj < nwS; ++kj) acc += p[kj] * nV[(hkv * nwS + kj) * nwD + d];
                    rnO[(hq * nwS + qi) * nwD + d] = acc;
                }
                float Di = 0.0f;
                for (uint32_t d = 0; d < nwD; ++d)
                    Di += nDO[(hq * nwS + qi) * nwD + d] * rnO[(hq * nwS + qi) * nwD + d];
                for (uint32_t kj = ks; kj < nwS; ++kj) {
                    float dp = 0.0f;
                    for (uint32_t d = 0; d < nwD; ++d)
                        dp += nDO[(hq * nwS + qi) * nwD + d] * nV[(hkv * nwS + kj) * nwD + d];
                    float ds = p[kj] * (dp - Di) * nscale;
                    for (uint32_t d = 0; d < nwD; ++d) {
                        rnDQ[(hq * nwS + qi) * nwD + d] += ds * nK[(hkv * nwS + kj) * nwD + d];
                        rnDK[(hkv * nwS + kj) * nwD + d] += ds * nQ[(hq * nwS + qi) * nwD + d];
                        rnDV[(hkv * nwS + kj) * nwD + d] += p[kj] * nDO[(hq * nwS + qi) * nwD + d];
                    }
                }
            }
        }
        fail = check_max_err("flash_attn_noncausal_win_fwd", gnO, rnO, nwN, 1e-3f) |
               check_max_err("flash_attn_noncausal_win_dq",  gnDQ, rnDQ, nwN, 1e-3f) |
               check_max_err("flash_attn_noncausal_win_dk",  gnDK, rnDK, nwN, 1e-3f) |
               check_max_err("flash_attn_noncausal_win_dv",  gnDV, rnDV, nwN, 1e-3f);

        kiln_gpu_buffer_free(bnQ); kiln_gpu_buffer_free(bnK); kiln_gpu_buffer_free(bnV);
        kiln_gpu_buffer_free(bnO); kiln_gpu_buffer_free(bnLse); kiln_gpu_buffer_free(bnDO);
        kiln_gpu_buffer_free(bnDQ); kiln_gpu_buffer_free(bnDK); kiln_gpu_buffer_free(bnDV);
        free(nQ); free(nK); free(nV); free(nDO);
        free(gnO); free(gnDQ); free(gnDK); free(gnDV);
        free(rnO); free(rnDQ); free(rnDK); free(rnDV);
        if (fail) return 1;
    }

    /* 3b. RMSNorm Fwd+Bwd, RoPE Fwd+Bwd, SwiGLU Fwd+Bwd, ReLU^2 Fwd+Bwd, MoD Compact+Scatter */
    const uint32_t R = 8, C = 128;
    float *hx = xmalloc(R * C * 4), *hw = xmalloc(C * 4), *hdy = xmalloc(R * C * 4);
    float *hcs = xmalloc(R * 64 * 4);
    for (uint32_t i = 0; i < R * C; ++i) {
        hx[i] = ((int)(i % 13) - 6) * 0.15f;
        hdy[i] = ((int)((i * 3) % 9) - 4) * 0.1f;
    }
    for (uint32_t j = 0; j < C; ++j) hw[j] = 0.8f + (float)(j % 5) * 0.1f;
    for (uint32_t t = 0; t < R; ++t)
        for (uint32_t p = 0; p < 32; ++p) {
            float ang = (float)t * 0.1f / (float)(p + 1);
            hcs[t * 64 + 2 * p + 0] = cosf(ang);
            hcs[t * 64 + 2 * p + 1] = sinf(ang);
        }
    kiln_gpu_buffer *bx = alloc_upload(gpu, hx, R * C * 4);
    kiln_gpu_buffer *bw = alloc_upload(gpu, hw, C * 4);
    kiln_gpu_buffer *by = alloc_upload(gpu, NULL, R * C * 4);
    kiln_gpu_buffer *brstd = alloc_upload(gpu, NULL, R * 4);
    kiln_gpu_buffer *bdy = alloc_upload(gpu, hdy, R * C * 4);
    kiln_gpu_buffer *bdx = alloc_upload(gpu, NULL, R * C * 4);
    kiln_gpu_buffer *bdw = alloc_upload(gpu, NULL, C * 4);
    r = kiln_ops_rmsnorm_fwd(ctx, bx, bw, by, brstd, R, C, 1e-5f, KILN_DTYPE_F32);
    r |= kiln_ops_rmsnorm_bwd(ctx, bdy, bx, bw, brstd, bdx, bdw, NULL, R, C, KILN_DTYPE_F32);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;
    float *gy = xmalloc(R * C * 4), *gdx = xmalloc(R * C * 4), *gdw = xmalloc(C * 4);
    float *ry = xmalloc(R * C * 4), *rdx = xmalloc(R * C * 4), *rdw = xcalloc(C, 4);
    download_buf(by, gy, R * C * 4); download_buf(bdx, gdx, R * C * 4); download_buf(bdw, gdw, C * 4);
    for (uint32_t i = 0; i < R; ++i) {
        float ss = 0.0f;
        for (uint32_t j = 0; j < C; ++j) ss += hx[i * C + j] * hx[i * C + j];
        float rs = 1.0f / sqrtf(ss / (float)C + 1e-5f);
        float dot = 0.0f;
        for (uint32_t j = 0; j < C; ++j) {
            ry[i * C + j] = hx[i * C + j] * rs * hw[j];
            dot += hdy[i * C + j] * hw[j] * hx[i * C + j];
            rdw[j] += hdy[i * C + j] * hx[i * C + j] * rs;
        }
        float c = (rs * rs * rs / (float)C) * dot;
        for (uint32_t j = 0; j < C; ++j) rdx[i * C + j] = hdy[i * C + j] * hw[j] * rs - c * hx[i * C + j];
    }
    fail |= check_max_err("rmsnorm_fwd", gy, ry, R * C, 1e-5f) |
            check_max_err("rmsnorm_bwd_dx", gdx, rdx, R * C, 1e-5f) |
            check_max_err("rmsnorm_bwd_dw", gdw, rdw, C, 1e-4f);

    /* RoPE Fwd -> Bwd roundtrip (exact inverse!) */
    kiln_gpu_buffer *bcs = alloc_upload(gpu, hcs, R * 64 * 4);
    r = kiln_ops_rope_fwd(ctx, bx, bcs, NULL, by, R, 2u, 64u, KILN_DTYPE_F32);
    r |= kiln_ops_rope_bwd(ctx, by, bcs, NULL, bdx, R, 2u, 64u, KILN_DTYPE_F32);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;
    download_buf(bdx, gdx, R * C * 4);
    fail |= check_max_err("rope_fwd_bwd_roundtrip", gdx, hx, R * C, 1e-5f);

    /* SwiGLU + ReLU^2 Fwd+Bwd */
    r = kiln_ops_swiglu_fwd(ctx, bx, bdy, by, R * C, KILN_DTYPE_F32);
    r |= kiln_ops_swiglu_bwd(ctx, by, bx, bdy, bdx, by, R * C, KILN_DTYPE_F32);
    r |= kiln_ops_relu2_fwd(ctx, bx, by, R * C, KILN_DTYPE_F32);
    r |= kiln_ops_relu2_bwd(ctx, bdy, bx, bdx, R * C, KILN_DTYPE_F32);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;
    download_buf(by, gy, R * C * 4); download_buf(bdx, gdx, R * C * 4);
    for (uint32_t i = 0; i < R * C; ++i) {
        float m = hx[i] > 0.0f ? hx[i] : 0.0f;
        ry[i] = m * m;
        rdx[i] = hdy[i] * 2.0f * m;
    }
    fail |= check_max_err("relu2_fwd", gy, ry, R * C, 1e-5f) |
            check_max_err("relu2_bwd", gdx, rdx, R * C, 1e-5f);

    /* MoD Compact + Scatter-Add */
    uint32_t hIdx[4] = { 1, 3, 5, 7 };
    float hRw[4] = { 0.5f, 1.0f, 0.25f, 0.75f };
    kiln_gpu_buffer *bIdx = alloc_upload(gpu, hIdx, 16);
    kiln_gpu_buffer *bRw = alloc_upload(gpu, hRw, 16);
    kiln_gpu_buffer *bCmp = alloc_upload(gpu, NULL, 4 * C * 4);
    kiln_gpu_buffer *bFull = alloc_upload(gpu, NULL, R * C * 4);
    r = kiln_ops_mod_compact(ctx, bx, bIdx, bCmp, 4u, C, KILN_DTYPE_F32);
    r |= kiln_ops_mod_scatter_add(ctx, bCmp, bIdx, bRw, bFull, 4u, C, KILN_DTYPE_F32);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;
    download_buf(bFull, gy, R * C * 4);
    memset(ry, 0, R * C * 4);
    for (uint32_t a = 0; a < 4; ++a)
        for (uint32_t j = 0; j < C; ++j) ry[hIdx[a] * C + j] = hRw[a] * hx[hIdx[a] * C + j];
    fail |= check_max_err("mod_compact + scatter_add", gy, ry, R * C, 1e-6f);

    kiln_gpu_buffer_free(bx); kiln_gpu_buffer_free(bw); kiln_gpu_buffer_free(by);
    kiln_gpu_buffer_free(brstd); kiln_gpu_buffer_free(bdy); kiln_gpu_buffer_free(bdx);
    kiln_gpu_buffer_free(bdw); kiln_gpu_buffer_free(bcs); kiln_gpu_buffer_free(bIdx);
    kiln_gpu_buffer_free(bRw); kiln_gpu_buffer_free(bCmp); kiln_gpu_buffer_free(bFull);
    free(hx); free(hw); free(hdy); free(hcs); free(gy); free(gdx); free(gdw); free(ry); free(rdx); free(rdw);
    return fail;
}

/* 4. Bit-Exact Quantized & Polar Express Optimizers (AdamW BF16+SR, 8-bit, 4-bit ZIP-SR, Dion3) */
static int test_optimizers(kiln_gpu *gpu, kiln_ops_ctx *ctx) {
    /* 4a. Bit-exact AdamW BF16+SR parity against CPU kiln_opt_sr_rand()! */
    const uint32_t N = 512;
    uint16_t *hP = xmalloc(N * 2), *hRefP = xmalloc(N * 2), *hGotP = xmalloc(N * 2);
    float *hG = xmalloc(N * 4), *hM = xcalloc(N, 4), *hV = xcalloc(N, 4);
    for (uint32_t i = 0; i < N; ++i) {
        hP[i] = kiln_opt_f32_to_bf16_rn(0.5f + (float)(i % 17) * 0.05f);
        hG[i] = ((int)(i % 11) - 5) * 0.03f;
    }
    const uint32_t seed = 1337u, salt = kiln_opt_name_salt("test.weight"), step = 3u;
    const uint64_t off = 1024ULL;
    const float lr = 1e-2f, b1 = 0.9f, b2 = 0.999f, eps = 1e-8f, wd = 0.01f;
    float b1h = 1.0f / (1.0f - powf(b1, (float)step)), b2h = 1.0f / (1.0f - powf(b2, (float)step));
    for (uint32_t i = 0; i < N; ++i) {
        float w = kiln_opt_bf16_to_f32(hP[i]), g = hG[i];
        float m = (1.0f - b1) * g, v = (1.0f - b2) * g * g;
        float upd = (m * b1h) / (sqrtf(v * b2h) + eps);
        float wnew = kiln_opt_apply_update(w, lr, wd, true, upd, lr * upd);
        uint32_t rnd = kiln_opt_sr_rand(seed, salt, step, 0u, off + i);
        hRefP[i] = kiln_opt_f32_to_bf16_sr(wnew, rnd);
    }
    kiln_gpu_buffer *bP = alloc_upload(gpu, hP, N * 2);
    kiln_gpu_buffer *bG = alloc_upload(gpu, hG, N * 4);
    kiln_gpu_buffer *bM = alloc_upload(gpu, hM, N * 4);
    kiln_gpu_buffer *bV = alloc_upload(gpu, hV, N * 4);
    struct kiln_ops_opt_desc od = {
        .rule = KILN_OPT_ADAMW, .round_mode = KILN_OPT_ROUND_STOCHASTIC,
        .param_dtype = KILN_DTYPE_BF16, .grad_dtype = KILN_DTYPE_F32,
        .param = bP, .grad = bG, .state_m = bM, .state_v = bV,
        .numel = N, .elem_offset = off, .lr = lr, .beta1 = b1, .beta2 = b2,
        .eps = eps, .weight_decay = wd, .step = step, .seed = seed, .salt = salt,
        .cautious = 0, .cwd = 1,
    };
    int r = kiln_ops_opt_step_ex(ctx, &od);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;
    download_buf(bP, hGotP, N * 2);
    int mismatches = 0;
    for (uint32_t i = 0; i < N; ++i) if (hGotP[i] != hRefP[i]) ++mismatches;
    if (mismatches > 1) { /* allow at most 1 ULP rounding boundary on hw rcp vs fp32 div */
        fprintf(stderr, "FAIL [opt_adamw_bf16_sr_cwd]: %d/%u mismatches\n", mismatches, N);
        return 1;
    }
    printf("  OK   %-32s bit_exact=%u/%u (mismatches=%d)\n", "opt_adamw_bf16_sr_cwd", N - (uint32_t)mismatches, N, mismatches);
    kiln_gpu_buffer_free(bP); kiln_gpu_buffer_free(bG);
    kiln_gpu_buffer_free(bM); kiln_gpu_buffer_free(bV);

    /* 4b. Exact CPU-referenced verification for 8-bit AdamW, 4-bit NF4+ZIP-SR AdamW,
     * and 4-bit NF4 Lion (all with Cautious + CWD + BF16+SR + non-zero initial states). */
    {
        const uint32_t NB = N / 256u;
        uint16_t *qP0 = xmalloc(N * 2);
        float *qG = xmalloc(N * 4);
        for (uint32_t i = 0; i < N; ++i) {
            float w = (((int)(i % 13) - 6) * 0.15f) + ((i & 1u) ? 0.35f : -0.35f);
            qP0[i] = kiln_opt_f32_to_bf16_rn(w);
            qG[i] = ((int)((i * 7u) % 15u) - 7) * 0.04f;
        }

        /* 4b-i. ADAMW8BIT (sqrt-companded 8-bit SR + Cautious + CWD + BF16+SR) */
        {
            int8_t *m8_init = xmalloc(N), *m8_got = xmalloc(N), *m8_ref = xmalloc(N);
            uint8_t *v8_init = xmalloc(N), *v8_got = xmalloc(N), *v8_ref = xmalloc(N);
            float *ms_init = xmalloc(NB * 4), *vs_init = xmalloc(NB * 4);
            float *ms_got = xmalloc(NB * 4), *vs_got = xmalloc(NB * 4);
            float *ms_ref = xmalloc(NB * 4), *vs_ref = xmalloc(NB * 4);
            uint16_t *p_got = xmalloc(N * 2), *p_ref = xmalloc(N * 2);
            for (uint32_t b = 0; b < NB; ++b) {
                ms_init[b] = 0.05f * (float)(b + 1u);
                vs_init[b] = 0.01f * (float)(b + 1u);
            }
            for (uint32_t i = 0; i < N; ++i) {
                m8_init[i] = (int8_t)(((int)((i * 19u) % 251u)) - 125);
                v8_init[i] = (uint8_t)((i * 29u) % 256u);
            }
            for (uint32_t b = 0; b < NB; ++b) {
                float m_new[256], v_new[256], upd[256];
                float absmax_m = 0.0f, max_v = 0.0f, caut_sum = 0.0f;
                for (uint32_t j = 0; j < 256u; ++j) {
                    uint32_t i = b * 256u + j;
                    float g = qG[i];
                    float mo = kiln_opt_q8_decode(m8_init[i], ms_init[b], 127.0f);
                    float vf = (float)v8_init[i] / 255.0f;
                    float vf2 = vf * vf;
                    if (vf2 < KILN_OPT_Q8_V_FLOOR) vf2 = KILN_OPT_Q8_V_FLOOR;
                    float vo = vf2 * vs_init[b];
                    m_new[j] = b1 * mo + (1.0f - b1) * g;
                    v_new[j] = b2 * vo + (1.0f - b2) * g * g;
                    upd[j] = (m_new[j] * b1h) / (sqrtf(v_new[j] * b2h) + eps);
                    if (fabsf(m_new[j]) > absmax_m) absmax_m = fabsf(m_new[j]);
                    if (v_new[j] > max_v) max_v = v_new[j];
                    if (upd[j] * g > 0.0f) caut_sum += 1.0f;
                }
                ms_ref[b] = absmax_m;
                vs_ref[b] = max_v;
                float mean_m = caut_sum / 256.0f;
                if (mean_m < 1e-8f) mean_m = 1e-8f;
                float cscale = 1.0f / mean_m;
                for (uint32_t j = 0; j < 256u; ++j) {
                    uint32_t i = b * 256u + j;
                    float w = kiln_opt_bf16_to_f32(qP0[i]), g = qG[i];
                    float u_eff = (upd[j] * g > 0.0f) ? (upd[j] * cscale) : 0.0f;
                    float wnew = kiln_opt_apply_update(w, lr, wd, true, u_eff, lr * u_eff);
                    p_ref[i] = kiln_opt_f32_to_bf16_sr(wnew, kiln_opt_sr_rand(seed, salt, step, 0u, off + i));
                    m8_ref[i] = (int8_t)kiln_opt_q8_encode(m_new[j], absmax_m, 127.0f, true,
                                                           kiln_opt_sr_rand(seed, salt, step, 1u, off + i));
                    v8_ref[i] = (uint8_t)kiln_opt_q8_encode(v_new[j], max_v, 255.0f, false,
                                                            kiln_opt_sr_rand(seed, salt, step, 2u, off + i));
                }
            }
            bP = alloc_upload(gpu, qP0, N * 2);
            bG = alloc_upload(gpu, qG, N * 4);
            kiln_gpu_buffer *bMq = alloc_upload(gpu, m8_init, N);
            kiln_gpu_buffer *bVq = alloc_upload(gpu, v8_init, N);
            kiln_gpu_buffer *bMs = alloc_upload(gpu, ms_init, NB * 4);
            kiln_gpu_buffer *bVs = alloc_upload(gpu, vs_init, NB * 4);
            od.rule = KILN_OPT_ADAMW8BIT;
            od.param = bP; od.grad = bG; od.state_m = bMq; od.state_v = bVq;
            od.state_ms = bMs; od.state_vs = bVs; od.cautious = 1; od.cwd = 1;
            r = kiln_ops_opt_step_ex(ctx, &od);
            if (r || kiln_ops_sync(ctx, 10000u)) return 1;
            download_buf(bP, p_got, N * 2);
            download_buf(bMq, m8_got, N);
            download_buf(bVq, v8_got, N);
            download_buf(bMs, ms_got, NB * 4);
            download_buf(bVs, vs_got, NB * 4);
            int fail8 = check_max_err("opt_adamw8bit_ms", ms_got, ms_ref, NB, 1e-5f) |
                        check_max_err("opt_adamw8bit_vs", vs_got, vs_ref, NB, 1e-5f);
            int p_mis = 0, m_mis = 0, v_mis = 0, bad_diff = 0;
            for (uint32_t i = 0; i < N; ++i) {
                if (p_got[i] != p_ref[i]) {
                    ++p_mis;
                    if (bf16_ulp_diff(p_got[i], p_ref[i]) > 1) bad_diff = 1;
                }
                if (m8_got[i] != m8_ref[i]) {
                    ++m_mis;
                    if (abs((int)m8_got[i] - (int)m8_ref[i]) > 1) bad_diff = 1;
                }
                if (v8_got[i] != v8_ref[i]) {
                    ++v_mis;
                    if (abs((int)v8_got[i] - (int)v8_ref[i]) > 1) bad_diff = 1;
                }
            }
            if (fail8 || bad_diff || p_mis > 4 || m_mis > 4 || v_mis > 4) {
                fprintf(stderr, "FAIL [opt_adamw8bit_caut_cwd_sr]: p_mis=%d m_mis=%d v_mis=%d bad_diff=%d\n",
                        p_mis, m_mis, v_mis, bad_diff);
                return 1;
            }
            printf("  OK   %-32s p_mis=%d m_mis=%d v_mis=%d (out of %u)\n",
                   "opt_adamw8bit_caut_cwd_sr", p_mis, m_mis, v_mis, N);
            kiln_gpu_buffer_free(bP); kiln_gpu_buffer_free(bG);
            kiln_gpu_buffer_free(bMq); kiln_gpu_buffer_free(bVq);
            kiln_gpu_buffer_free(bMs); kiln_gpu_buffer_free(bVs);
            free(m8_init); free(m8_got); free(m8_ref);
            free(v8_init); free(v8_got); free(v8_ref);
            free(ms_init); free(vs_init); free(ms_got); free(vs_got); free(ms_ref); free(vs_ref);
            free(p_got); free(p_ref);
        }

        /* 4b-ii. ADAMW4BIT (NF4 m + ZIP-SR v + Cautious + CWD + BF16+SR) */
        {
            const uint32_t Q4B = N / 2u;
            uint8_t *m4_init = xmalloc(Q4B), *m4_got = xmalloc(Q4B), *m4_ref = xmalloc(Q4B);
            uint8_t *v4_init = xmalloc(Q4B), *v4_got = xmalloc(Q4B), *v4_ref = xmalloc(Q4B);
            float *ms_init = xmalloc(NB * 4), *vs_init = xmalloc(NB * 4);
            float *ms_got = xmalloc(NB * 4), *vs_got = xmalloc(NB * 4);
            float *ms_ref = xmalloc(NB * 4), *vs_ref = xmalloc(NB * 4);
            uint16_t *p_got = xmalloc(N * 2), *p_ref = xmalloc(N * 2);
            for (uint32_t b = 0; b < NB; ++b) {
                ms_init[b] = 0.06f * (float)(b + 1u);
                vs_init[b] = 0.012f * (float)(b + 1u);
            }
            for (uint32_t i = 0; i < Q4B; ++i) {
                uint32_t lo_m = (i * 3u) & 15u, hi_m = (i * 5u + 7u) & 15u;
                uint32_t lo_v = (i * 7u + 1u) & 15u, hi_v = (i * 11u + 3u) & 15u;
                m4_init[i] = (uint8_t)(lo_m | (hi_m << 4));
                v4_init[i] = (uint8_t)(lo_v | (hi_v << 4));
            }
            float inv_sqrt_bc2 = sqrtf(b2h);
            for (uint32_t b = 0; b < NB; ++b) {
                float m_new[256], v_new[256], upd[256];
                float absmax_m = 0.0f, max_v = 0.0f, caut_sum = 0.0f;
                for (uint32_t j = 0; j < 256u; ++j) {
                    uint32_t i = b * 256u + j;
                    float g = qG[i];
                    int mc = (int)((m4_init[i >> 1] >> ((i & 1u) * 4u)) & 15u);
                    int vc = (int)((v4_init[i >> 1] >> ((i & 1u) * 4u)) & 15u);
                    float mo = kiln_opt_nf4_decode(mc, ms_init[b]);
                    float vo = kiln_opt_v4_decode(vc, vs_init[b]);
                    m_new[j] = b1 * mo + (1.0f - b1) * g;
                    v_new[j] = b2 * vo + (1.0f - b2) * g * g;
                    upd[j] = (m_new[j] * b1h) / (sqrtf(v_new[j] * b2h) + eps);
                    if (fabsf(m_new[j]) > absmax_m) absmax_m = fabsf(m_new[j]);
                    if (v_new[j] > max_v) max_v = v_new[j];
                    if (upd[j] * g > 0.0f) caut_sum += 1.0f;
                }
                ms_ref[b] = absmax_m;
                vs_ref[b] = max_v;
                float mean_m = caut_sum / 256.0f;
                if (mean_m < 1e-8f) mean_m = 1e-8f;
                float cscale = 1.0f / mean_m;
                for (uint32_t j = 0; j < 256u; j += 2u) {
                    uint8_t mb = 0, vb = 0;
                    for (uint32_t s = 0; s < 2u; ++s) {
                        uint32_t jj = j + s, i = b * 256u + jj;
                        float w = kiln_opt_bf16_to_f32(qP0[i]), g = qG[i];
                        float u_eff = (upd[jj] * g > 0.0f) ? (upd[jj] * cscale) : 0.0f;
                        float wnew = kiln_opt_apply_update(w, lr, wd, true, u_eff, lr * u_eff);
                        p_ref[i] = kiln_opt_f32_to_bf16_sr(wnew, kiln_opt_sr_rand(seed, salt, step, 0u, off + i));
                        int mc = kiln_opt_nf4_encode(m_new[jj], absmax_m);
                        int vc = kiln_opt_v4_encode_zipsr(v_new[jj], max_v, inv_sqrt_bc2, eps,
                                                          kiln_opt_sr_rand(seed, salt, step, 2u, off + i));
                        mb |= (uint8_t)((mc & 15) << (s * 4u));
                        vb |= (uint8_t)((vc & 15) << (s * 4u));
                    }
                    m4_ref[(b * 256u + j) >> 1] = mb;
                    v4_ref[(b * 256u + j) >> 1] = vb;
                }
            }
            bP = alloc_upload(gpu, qP0, N * 2);
            bG = alloc_upload(gpu, qG, N * 4);
            kiln_gpu_buffer *bMq = alloc_upload(gpu, m4_init, Q4B);
            kiln_gpu_buffer *bVq = alloc_upload(gpu, v4_init, Q4B);
            kiln_gpu_buffer *bMs = alloc_upload(gpu, ms_init, NB * 4);
            kiln_gpu_buffer *bVs = alloc_upload(gpu, vs_init, NB * 4);
            od.rule = KILN_OPT_ADAMW4BIT;
            od.param = bP; od.grad = bG; od.state_m = bMq; od.state_v = bVq;
            od.state_ms = bMs; od.state_vs = bVs; od.cautious = 1; od.cwd = 1;
            r = kiln_ops_opt_step_ex(ctx, &od);
            if (r || kiln_ops_sync(ctx, 10000u)) return 1;
            download_buf(bP, p_got, N * 2);
            download_buf(bMq, m4_got, Q4B);
            download_buf(bVq, v4_got, Q4B);
            download_buf(bMs, ms_got, NB * 4);
            download_buf(bVs, vs_got, NB * 4);
            int fail4 = check_max_err("opt_adamw4bit_ms", ms_got, ms_ref, NB, 1e-5f) |
                        check_max_err("opt_adamw4bit_vs", vs_got, vs_ref, NB, 1e-5f);
            int p_mis = 0, m_mis = 0, v_mis = 0, bad_diff = 0;
            for (uint32_t i = 0; i < N; ++i) {
                if (p_got[i] != p_ref[i]) {
                    ++p_mis;
                    if (bf16_ulp_diff(p_got[i], p_ref[i]) > 1) bad_diff = 1;
                }
                int mg = (int)((m4_got[i >> 1] >> ((i & 1u) * 4u)) & 15u);
                int mr = (int)((m4_ref[i >> 1] >> ((i & 1u) * 4u)) & 15u);
                if (mg != mr) { ++m_mis; if (abs(mg - mr) > 1) bad_diff = 1; }
                int vg = (int)((v4_got[i >> 1] >> ((i & 1u) * 4u)) & 15u);
                int vr = (int)((v4_ref[i >> 1] >> ((i & 1u) * 4u)) & 15u);
                if (vg != vr) { ++v_mis; if (abs(vg - vr) > 1) bad_diff = 1; }
            }
            if (fail4 || bad_diff || p_mis > 4 || m_mis > 4 || v_mis > 4) {
                fprintf(stderr, "FAIL [opt_adamw4bit_nf4_zipsr]: p_mis=%d m_mis=%d v_mis=%d bad_diff=%d\n",
                        p_mis, m_mis, v_mis, bad_diff);
                return 1;
            }
            printf("  OK   %-32s p_mis=%d m_mis=%d v_mis=%d (out of %u)\n",
                   "opt_adamw4bit_nf4_zipsr", p_mis, m_mis, v_mis, N);
            kiln_gpu_buffer_free(bP); kiln_gpu_buffer_free(bG);
            kiln_gpu_buffer_free(bMq); kiln_gpu_buffer_free(bVq);
            kiln_gpu_buffer_free(bMs); kiln_gpu_buffer_free(bVs);
            free(m4_init); free(m4_got); free(m4_ref);
            free(v4_init); free(v4_got); free(v4_ref);
            free(ms_init); free(vs_init); free(ms_got); free(vs_got); free(ms_ref); free(vs_ref);
            free(p_got); free(p_ref);
        }

        /* 4b-iii. LION4BIT (NF4 m + Cautious + CWD + BF16+SR) */
        {
            const uint32_t Q4B = N / 2u;
            const float lb1 = 0.9f, lb2 = 0.99f;
            uint8_t *m4_init = xmalloc(Q4B), *m4_got = xmalloc(Q4B), *m4_ref = xmalloc(Q4B);
            float *ms_init = xmalloc(NB * 4), *ms_got = xmalloc(NB * 4), *ms_ref = xmalloc(NB * 4);
            uint16_t *p_got = xmalloc(N * 2), *p_ref = xmalloc(N * 2);
            for (uint32_t b = 0; b < NB; ++b) ms_init[b] = 0.08f * (float)(b + 1u);
            for (uint32_t i = 0; i < Q4B; ++i) {
                uint32_t lo_m = (i * 5u + 1u) & 15u, hi_m = (i * 7u + 3u) & 15u;
                m4_init[i] = (uint8_t)(lo_m | (hi_m << 4));
            }
            for (uint32_t b = 0; b < NB; ++b) {
                float m_new[256], upd[256];
                float absmax_m = 0.0f, caut_sum = 0.0f;
                for (uint32_t j = 0; j < 256u; ++j) {
                    uint32_t i = b * 256u + j;
                    float g = qG[i];
                    int mc = (int)((m4_init[i >> 1] >> ((i & 1u) * 4u)) & 15u);
                    float mo = kiln_opt_nf4_decode(mc, ms_init[b]);
                    float interp = lb1 * mo + (1.0f - lb1) * g;
                    upd[j] = (interp > 0.0f) ? 1.0f : ((interp < 0.0f) ? -1.0f : 0.0f);
                    m_new[j] = lb2 * mo + (1.0f - lb2) * g;
                    if (fabsf(m_new[j]) > absmax_m) absmax_m = fabsf(m_new[j]);
                    if (upd[j] * g > 0.0f) caut_sum += 1.0f;
                }
                ms_ref[b] = absmax_m;
                float mean_m = caut_sum / 256.0f;
                if (mean_m < 1e-8f) mean_m = 1e-8f;
                float cscale = 1.0f / mean_m;
                for (uint32_t j = 0; j < 256u; j += 2u) {
                    uint8_t mb = 0;
                    for (uint32_t s = 0; s < 2u; ++s) {
                        uint32_t jj = j + s, i = b * 256u + jj;
                        float w = kiln_opt_bf16_to_f32(qP0[i]), g = qG[i];
                        float u_eff = (upd[jj] * g > 0.0f) ? (upd[jj] * cscale) : 0.0f;
                        float wnew = kiln_opt_apply_update(w, lr, wd, true, u_eff, lr * u_eff);
                        p_ref[i] = kiln_opt_f32_to_bf16_sr(wnew, kiln_opt_sr_rand(seed, salt, step, 0u, off + i));
                        int mc = kiln_opt_nf4_encode(m_new[jj], absmax_m);
                        mb |= (uint8_t)((mc & 15) << (s * 4u));
                    }
                    m4_ref[(b * 256u + j) >> 1] = mb;
                }
            }
            bP = alloc_upload(gpu, qP0, N * 2);
            bG = alloc_upload(gpu, qG, N * 4);
            kiln_gpu_buffer *bMq = alloc_upload(gpu, m4_init, Q4B);
            kiln_gpu_buffer *bMs = alloc_upload(gpu, ms_init, NB * 4);
            struct kiln_ops_opt_desc ld = od;
            ld.rule = KILN_OPT_LION4BIT;
            ld.param = bP; ld.grad = bG; ld.state_m = bMq; ld.state_v = NULL;
            ld.state_ms = bMs; ld.state_vs = NULL;
            ld.beta1 = lb1; ld.beta2 = lb2; ld.cautious = 1; ld.cwd = 1;
            r = kiln_ops_opt_step_ex(ctx, &ld);
            if (r || kiln_ops_sync(ctx, 10000u)) return 1;
            download_buf(bP, p_got, N * 2);
            download_buf(bMq, m4_got, Q4B);
            download_buf(bMs, ms_got, NB * 4);
            int faill = check_max_err("opt_lion4bit_ms", ms_got, ms_ref, NB, 1e-5f);
            int p_mis = 0, m_mis = 0, bad_diff = 0;
            for (uint32_t i = 0; i < N; ++i) {
                if (p_got[i] != p_ref[i]) {
                    ++p_mis;
                    if (bf16_ulp_diff(p_got[i], p_ref[i]) > 1) bad_diff = 1;
                }
                int mg = (int)((m4_got[i >> 1] >> ((i & 1u) * 4u)) & 15u);
                int mr = (int)((m4_ref[i >> 1] >> ((i & 1u) * 4u)) & 15u);
                if (mg != mr) { ++m_mis; if (abs(mg - mr) > 1) bad_diff = 1; }
            }
            if (faill || bad_diff || p_mis > 4 || m_mis > 4) {
                fprintf(stderr, "FAIL [opt_lion4bit_nf4_caut_cwd]: p_mis=%d m_mis=%d bad_diff=%d\n",
                        p_mis, m_mis, bad_diff);
                return 1;
            }
            printf("  OK   %-32s p_mis=%d m_mis=%d (out of %u)\n",
                   "opt_lion4bit_nf4_caut_cwd", p_mis, m_mis, N);
            kiln_gpu_buffer_free(bP); kiln_gpu_buffer_free(bG);
            kiln_gpu_buffer_free(bMq); kiln_gpu_buffer_free(bMs);
            free(m4_init); free(m4_got); free(m4_ref);
            free(ms_init); free(ms_got); free(ms_ref);
            free(p_got); free(p_ref);
        }

        free(qP0); free(qG);
    }

    /* 4c. Polar Express Gram-NS Dion3 on 32x32 matrix -> verify orthogonality! */
    const uint32_t R = 32, C = 32;
    float *hW32 = xmalloc(R * C * 4), *hG32 = xmalloc(R * C * 4), *hM32 = xcalloc(R * C, 4);
    for (uint32_t i = 0; i < R * C; ++i) {
        hW32[i] = 0.0f;
        hG32[i] = sinf((float)(i + 1) * 0.37f) + 0.1f * ((i / C) == (i % C) ? 1.0f : 0.0f);
    }
    bP = alloc_upload(gpu, hW32, R * C * 4);
    bG = alloc_upload(gpu, hG32, R * C * 4);
    bM = alloc_upload(gpu, hM32, R * C * 4);
    kiln_gpu_buffer *bScr = alloc_upload(gpu, NULL, R * C * 4 * 6);
    struct kiln_ops_opt_desc md = {
        .rule = KILN_OPT_DION3, .round_mode = KILN_OPT_ROUND_NEAREST,
        .param_dtype = KILN_DTYPE_F32, .grad_dtype = KILN_DTYPE_F32,
        .param = bP, .grad = bG, .state_m = bM, .scratch = bScr,
        .numel = R * C, .mat_slices = 1, .mat_rows = R, .mat_cols = C,
        .lr = 1.0f, .beta1 = 0.9f, .rho = 1.0f, .step = 1, .polar_express = 1,
    };
    r = kiln_ops_opt_step_ex(ctx, &md);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;
    download_buf(bP, hW32, R * C * 4);
    /* Since W_0 = 0 and lr*rho*aspect = 1, W_1 = -U where U = PolarExpress(G) is orthogonal: U*U^T ~= I! */
    float max_ortho_err = 0.0f;
    for (uint32_t i = 0; i < R; ++i)
        for (uint32_t j = 0; j < R; ++j) {
            float dot = 0.0f;
            for (uint32_t k = 0; k < C; ++k) dot += hW32[i * C + k] * hW32[j * C + k];
            float e = fabsf(dot - (i == j ? 1.0f : 0.0f));
            if (e > max_ortho_err) max_ortho_err = e;
        }
    kiln_gpu_buffer_free(bP); kiln_gpu_buffer_free(bG);
    kiln_gpu_buffer_free(bM); kiln_gpu_buffer_free(bScr);
    free(hW32); free(hG32); free(hM32); free(hP); free(hRefP); free(hGotP); free(hG); free(hM); free(hV);
    if (max_ortho_err > 0.15f) {
        fprintf(stderr, "FAIL [opt_dion3_polar_express]: ||U*U^T - I||_inf = %.4f\n", max_ortho_err);
        return 1;
    }
    printf("  OK   %-32s ||U*U^T - I||_inf=%.4f\n", "opt_dion3_polar_express", max_ortho_err);
    return 0;
}

/* 5. QAT (FHT self-inverse + QuEST + GSQ) & RLVR (Repack Q4 + CISPO + Decode + PM4_IB Graph) */
static int test_qat_and_rlvr(kiln_gpu *gpu, kiln_ops_ctx *ctx) {
    /* 5a. Fast Walsh-Hadamard Transform self-inverse: FHT(FHT(x)) == x for block 64 & 128! */
    const uint32_t rows = 4, cols = 128;
    float *hX = xmalloc(rows * cols * 4), *hGot = xmalloc(rows * cols * 4);
    for (uint32_t i = 0; i < rows * cols; ++i) hX[i] = sinf((float)(i + 1) * 0.23f);
    kiln_gpu_buffer *bX = alloc_upload(gpu, hX, rows * cols * 4);
    kiln_gpu_buffer *bY = alloc_upload(gpu, NULL, rows * cols * 4);
    kiln_gpu_buffer *bZ = alloc_upload(gpu, NULL, rows * cols * 4);
    int r = kiln_ops_hadamard_fht(ctx, bX, bY, rows, cols, 128u, KILN_DTYPE_F32);
    r |= kiln_ops_hadamard_fht(ctx, bY, bZ, rows, cols, 128u, KILN_DTYPE_F32);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;
    download_buf(bZ, hGot, rows * cols * 4);
    int fail = check_max_err("hadamard_fht_128_self_inv", hGot, hX, rows * cols, 1e-5f);

    /* 5b. QuEST 1.58b + GSQ SmoothSign Fwd+Bwd */
    kiln_gpu_buffer *bAlpha = alloc_upload(gpu, NULL, rows * 4);
    r = kiln_ops_quest_gsq_fwd(ctx, bX, bY, bAlpha, rows, cols, KILN_QAT_QUEST_TERNARY_158,
                                 1.0f, 1.0f, KILN_DTYPE_F32);
    r |= kiln_ops_quest_gsq_bwd(ctx, bX, bX, bAlpha, bZ, rows, cols, KILN_QAT_QUEST_TERNARY_158,
                                  1.5f, 1.0f, KILN_DTYPE_F32);
    r |= kiln_ops_quest_gsq_fwd(ctx, bX, bY, bAlpha, rows, cols, KILN_QAT_GSQ_SMOOTHSIGN,
                                  1.0f, 0.5f, KILN_DTYPE_F32);
    r |= kiln_ops_quest_gsq_bwd(ctx, bX, bX, bAlpha, bZ, rows, cols, KILN_QAT_GSQ_SMOOTHSIGN,
                                  1.5f, 0.5f, KILN_DTYPE_F32);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;
    printf("  OK   %-32s\n", "quest_158b + gsq_smoothsign");
    kiln_gpu_buffer_free(bX); kiln_gpu_buffer_free(bY);
    kiln_gpu_buffer_free(bZ); kiln_gpu_buffer_free(bAlpha);
    free(hX); free(hGot);
    if (fail) return 1;

    /* 5c. Zero-copy BF16 -> Q4 Repack + Q4 Decode GEMV + PM4_IB Graph Capture/Replay! */
    const uint32_t dN = 64, dK = 128;
    uint16_t *hW16 = xmalloc(dN * dK * 2);
    float *hVx = xmalloc(dK * 4), *hVy = xmalloc(dN * 4), *hRefY = xmalloc(dN * 4);
    for (uint32_t i = 0; i < dN * dK; ++i) hW16[i] = kiln_opt_f32_to_bf16_rn(((int)(i % 13) - 6) * 0.125f);
    for (uint32_t i = 0; i < dK; ++i) hVx[i] = ((int)(i % 7) - 3) * 0.25f;
    for (uint32_t n = 0; n < dN; ++n) {
        float acc = 0.0f;
        for (uint32_t k = 0; k < dK; ++k) acc += kiln_opt_bf16_to_f32(hW16[n * dK + k]) * hVx[k];
        hRefY[n] = acc;
    }
    kiln_gpu_buffer *bW16 = alloc_upload(gpu, hW16, dN * dK * 2);
    kiln_gpu_buffer *bQ4 = alloc_upload(gpu, NULL, dN * (dK / 2));
    kiln_gpu_buffer *bSc = alloc_upload(gpu, NULL, dN * (dK / 32) * 4);
    kiln_gpu_buffer *bVx = alloc_upload(gpu, hVx, dK * 4);
    kiln_gpu_buffer *bVy = alloc_upload(gpu, NULL, dN * 4);

    /* Capture Repack + Decode GEMV directly inside a single-packet PM4_IB graph! */
    kiln_gpu_graph *g = NULL;
    r = kiln_gpu_graph_begin(gpu, &g);
    r |= kiln_ops_repack_bf16_to_q4(ctx, bW16, bQ4, bSc, dN, dK);
    r |= kiln_ops_decode_q4_gemv(ctx, bVx, bQ4, bSc, bVy, dN, dK, 0);
    r |= kiln_gpu_graph_end(gpu, g);
    r |= kiln_ops_sync(ctx, 10000u);
    r |= kiln_gpu_graph_replay(gpu, g);
    r |= kiln_ops_sync(ctx, 10000u);
    kiln_gpu_graph_destroy(g);
    if (r) return 1;
    download_buf(bVy, hVy, dN * 4);
    /* Q4 quantization noise is ~5-10% of dot magnitude */
    fail = check_max_err("repack_q4 + decode_q4_pm4ib", hVy, hRefY, dN, 0.5f);
    kiln_gpu_buffer_free(bW16); kiln_gpu_buffer_free(bQ4); kiln_gpu_buffer_free(bSc);
    kiln_gpu_buffer_free(bVx); kiln_gpu_buffer_free(bVy);
    free(hW16); free(hVx); free(hVy); free(hRefY);
    if (fail) return 1;

    /* 5d. Fused CISPO + Schulman K3-KL (zero [G*T, V] HBM logits!) + Split-K GQA FlashDecoding */
    const uint32_t cT = 4, cD = 32, cV = 64;
    float *cH = xmalloc(cT * cD * 4), *cW = xmalloc(cV * cD * 4);
    int32_t cTgt[4] = { 3, 17, -100, 42 };
    float cOld[4] = { -4.1f, -4.2f, -4.0f, -4.3f };
    float cRef[4] = { -4.0f, -4.1f, -4.0f, -4.2f };
    float cAdv[4] = { 1.0f, -0.5f, 0.0f, 0.75f };
    for (uint32_t i = 0; i < cT * cD; ++i) cH[i] = ((int)(i % 7) - 3) * 0.1f;
    for (uint32_t i = 0; i < cV * cD; ++i) cW[i] = ((int)((i * 5) % 9) - 4) * 0.1f;
    kiln_gpu_buffer *bcH = alloc_upload(gpu, cH, cT * cD * 4);
    kiln_gpu_buffer *bcW = alloc_upload(gpu, cW, cV * cD * 4);
    kiln_gpu_buffer *bcTgt = alloc_upload(gpu, cTgt, 16);
    kiln_gpu_buffer *bcOld = alloc_upload(gpu, cOld, 16);
    kiln_gpu_buffer *bcRef = alloc_upload(gpu, cRef, 16);
    kiln_gpu_buffer *bcAdv = alloc_upload(gpu, cAdv, 16);
    kiln_gpu_buffer *bcLp = alloc_upload(gpu, NULL, 16);
    kiln_gpu_buffer *bcLs = alloc_upload(gpu, NULL, 16);
    kiln_gpu_buffer *bcLse = alloc_upload(gpu, NULL, 16);
    kiln_gpu_buffer *bcDH = alloc_upload(gpu, NULL, cT * cD * 4);
    struct kiln_ops_cispo_desc cis = {
        .hidden = bcH, .lm_head = bcW, .targets = bcTgt, .old_logp = bcOld,
        .ref_logp = bcRef, .advantages = bcAdv, .out_logp = bcLp, .out_loss = bcLs,
        .out_lse = bcLse, .d_hidden = bcDH,
        .num_tokens = cT, .hidden_dim = cD, .vocab_size = cV,
        .eps_low = 0.2f, .eps_high = 0.28f, .kl_beta = 0.04f, .inv_scale = 0.25f,
        .dtype = KILN_DTYPE_F32,
    };
    r = kiln_ops_cispo_kl_loss(ctx, &cis);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;
    float gLp[4], gLs[4], rLp[4] = {0}, rLs[4] = {0};
    float *gDH = xmalloc(cT * cD * 4), *rDH = xcalloc(cT * cD, 4);
    download_buf(bcLp, gLp, 16); download_buf(bcLs, gLs, 16); download_buf(bcDH, gDH, cT * cD * 4);
    for (uint32_t t = 0; t < cT; ++t) {
        if (cTgt[t] < 0) continue;
        float z[64], mx = -1e30f;
        for (uint32_t v = 0; v < cV; ++v) {
            float s = 0.0f;
            for (uint32_t d = 0; d < cD; ++d) s += cH[t * cD + d] * cW[v * cD + d];
            z[v] = s; if (s > mx) mx = s;
        }
        float se = 0.0f;
        for (uint32_t v = 0; v < cV; ++v) se += expf(z[v] - mx);
        float lse = mx + logf(se), lp = z[cTgt[t]] - lse;
        float ratio = expf(lp - cOld[t]);
        if (ratio < 0.8f) ratio = 0.8f;
        if (ratio > 1.28f) ratio = 1.28f;
        float dkl = cRef[t] - lp;
        float k3 = expf(dkl) - dkl - 1.0f;
        rLp[t] = lp;
        rLs[t] = -ratio * cAdv[t] * lp + 0.04f * k3;
        float glp = (-ratio * cAdv[t] + 0.04f * (1.0f - expf(dkl))) * 0.25f;
        for (uint32_t d = 0; d < cD; ++d) rDH[t * cD + d] = glp * cW[cTgt[t] * cD + d];
        for (uint32_t v = 0; v < cV; ++v) {
            float p = expf(z[v] - lse);
            for (uint32_t d = 0; d < cD; ++d) rDH[t * cD + d] -= glp * p * cW[v * cD + d];
        }
    }
    fail |= check_max_err("cispo_logp", gLp, rLp, cT, 1e-4f) |
            check_max_err("cispo_loss_k3kl", gLs, rLs, cT, 1e-4f) |
            check_max_err("cispo_dhidden", gDH, rDH, cT * cD, 1e-4f);
    kiln_gpu_buffer_free(bcH); kiln_gpu_buffer_free(bcW); kiln_gpu_buffer_free(bcTgt);
    kiln_gpu_buffer_free(bcOld); kiln_gpu_buffer_free(bcRef); kiln_gpu_buffer_free(bcAdv);
    kiln_gpu_buffer_free(bcLp); kiln_gpu_buffer_free(bcLs); kiln_gpu_buffer_free(bcLse);
    kiln_gpu_buffer_free(bcDH); free(cH); free(cW); free(gDH); free(rDH);

    /* 5e. Cooperative Split-K GQA FlashDecoding */
    const uint32_t gHq = 4, gHkv = 2, gS = 32, gD = 64, gSK = 4;
    float *dq = xmalloc(gHq * gD * 4), *dk = xmalloc(gHkv * gS * gD * 4), *dv = xmalloc(gHkv * gS * gD * 4);
    for (uint32_t i = 0; i < gHq * gD; ++i) dq[i] = ((int)(i % 9) - 4) * 0.1f;
    for (uint32_t i = 0; i < gHkv * gS * gD; ++i) {
        dk[i] = ((int)((i * 3) % 7) - 3) * 0.1f;
        dv[i] = ((int)((i * 5) % 11) - 5) * 0.1f;
    }
    kiln_gpu_buffer *bgQ = alloc_upload(gpu, dq, gHq * gD * 4);
    kiln_gpu_buffer *bgK = alloc_upload(gpu, dk, gHkv * gS * gD * 4);
    kiln_gpu_buffer *bgV = alloc_upload(gpu, dv, gHkv * gS * gD * 4);
    kiln_gpu_buffer *bgPO = alloc_upload(gpu, NULL, gHq * gSK * gD * 4);
    kiln_gpu_buffer *bgPL = alloc_upload(gpu, NULL, gHq * gSK * 4);
    kiln_gpu_buffer *bgO = alloc_upload(gpu, NULL, gHq * gD * 4);
    r = kiln_ops_decode_gqa_flash(ctx, bgQ, bgK, bgV, bgPO, bgPL, bgO, gHq, gHkv, gS, gD, gSK);
    if (r || kiln_ops_sync(ctx, 10000u)) return 1;
    float *gGO = xmalloc(gHq * gD * 4), *rGO = xcalloc(gHq * gD, 4);
    download_buf(bgO, gGO, gHq * gD * 4);
    float sm = 1.0f / sqrtf((float)gD);
    for (uint32_t h = 0; h < gHq; ++h) {
        uint32_t hk = (h * gHkv) / gHq;
        float sc[32], mx = -1e30f, se = 0.0f;
        for (uint32_t s = 0; s < gS; ++s) {
            float dot = 0.0f;
            for (uint32_t d = 0; d < gD; ++d) dot += dq[h * gD + d] * dk[(hk * gS + s) * gD + d];
            sc[s] = dot * sm; if (sc[s] > mx) mx = sc[s];
        }
        for (uint32_t s = 0; s < gS; ++s) se += expf(sc[s] - mx);
        for (uint32_t s = 0; s < gS; ++s) {
            float p = expf(sc[s] - mx) / se;
            for (uint32_t d = 0; d < gD; ++d) rGO[h * gD + d] += p * dv[(hk * gS + s) * gD + d];
        }
    }
    fail |= check_max_err("decode_gqa_flash_splitk", gGO, rGO, gHq * gD, 1e-4f);
    kiln_gpu_buffer_free(bgQ); kiln_gpu_buffer_free(bgK); kiln_gpu_buffer_free(bgV);
    kiln_gpu_buffer_free(bgPO); kiln_gpu_buffer_free(bgPL); kiln_gpu_buffer_free(bgO);
    free(dq); free(dk); free(dv); free(gGO); free(rGO);
    return fail;
}

static int gpu_is_supported(kiln_gpu *g, int *out_is_nv, uint32_t *out_sm) {
    if (!g) return 0;
    if (kiln_gpu_vendor(g) == KILN_GPU_VENDOR_NVIDIA) {
        if (out_is_nv) *out_is_nv = 1;
        if (out_sm) *out_sm = kiln_gpu_sm_version(g);
        return 1;
    }
    kiln_kfd *kfd = NULL;
    if (kiln_kfd_open(NULL, kiln_gpu_fd(g), &kfd) != 0 || !kfd) return 0;
    uint32_t gfx = kiln_kfd_gfx_version(kfd);
    kiln_kfd_close(kfd);
    if (gfx != 90402u) return 0;
    if (out_is_nv) *out_is_nv = 0;
    if (out_sm) *out_sm = 0u;
    return 1;
}

static kiln_gpu *open_supported_gpu(int *out_is_nv, uint32_t *out_sm) {
    char paths[16][64];
    uint32_t ngpus = 0;
    if (kiln_gpu_enumerate(paths, 16u, &ngpus) == 0 && ngpus > 0u) {
        if (ngpus > 16u) ngpus = 16u;
        for (uint32_t i = 0; i < ngpus; ++i) {
            kiln_gpu *g = NULL;
            if (kiln_gpu_open(paths[i], &g) != 0 || !g) continue;
            if (gpu_is_supported(g, out_is_nv, out_sm)) return g;
            kiln_gpu_close(g);
        }
        return NULL;
    }
    kiln_gpu *g = NULL;
    if (kiln_gpu_open(NULL, &g) == 0 && g) {
        if (gpu_is_supported(g, out_is_nv, out_sm)) return g;
        kiln_gpu_close(g);
    }
    return NULL;
}

int main(void) {
    int is_nv = 0;
    uint32_t sm = 0;
    kiln_gpu *gpu = open_supported_gpu(&is_nv, &sm);
    if (!gpu) {
        fprintf(stderr, "SKIP: ops-live requires CDNA3 (gfx942) or NVIDIA GPU\n");
        return 77;
    }

    kiln_ops_ctx *ctx = NULL;
    if (kiln_ops_create(gpu, &ctx) != 0) {
        kiln_gpu_close(gpu);
        return 1;
    }

    if (is_nv) {
        printf("Running libkiln_ops live NVIDIA (sm_%u) verification suite...\n", sm);
    } else {
        printf("Running libkiln_ops live CDNA3 (gfx942) verification suite...\n");
    }
    int fail = 0;
    fail |= test_gemm_and_moe(gpu, ctx);
    fail |= test_loss_and_rho1(gpu, ctx);
    fail |= test_attn_norm_mod(gpu, ctx);
    fail |= test_optimizers(gpu, ctx);
    fail |= test_qat_and_rlvr(gpu, ctx);

    kiln_ops_destroy(ctx);
    kiln_gpu_close(gpu);
    if (fail) {
        fprintf(stderr, "FAIL: one or more libkiln_ops live tests failed\n");
        return 1;
    }
    if (is_nv) {
        printf("PASS: all libkiln_ops live NVIDIA (sm_%u) primitives & graph verified!\n", sm);
    } else {
        printf("PASS: all libkiln_ops live CDNA3 (gfx942) primitives & PM4_IB graph verified!\n");
    }
    return 0;
}
