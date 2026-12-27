/* SPDX-License-Identifier: MIT */
/* Head-to-head NVIDIA Blackwell performance shootout for Kiln across the 4
 * preferred frontier model architectures:
 *   - Qwen4-35B-A3B          (H=2048, 256E k=8, 16Q:2KV D=128)
 *   - NemoChonk-Nano-95B-A7B (H=3072, latent=768, 512E k=10, 16Q:1KV D=128, MXFP4)
 *   - Muse-Glimmer-1.5-30B   (H=6656, I=19968, 32Q:2KV D=128, V=202048)
 *   - Inkling-2-Mini         (H=2304, 128E k=8, 18Q:2KV D=128, 48 looped layers)
 *
 * Pure ISO C11, zero libcuda.so / CUDA Toolkit dependencies. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <kiln/gpu.h>
#include <kiln/nv.h>
#include <kiln/ops.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec * 1e-3;
}

static uint16_t f32_to_bf16(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    u += 0x7FFFu + ((u >> 16) & 1u);
    return (uint16_t)(u >> 16);
}

static float bf16_to_f32(uint16_t b) {
    uint32_t u = (uint32_t)b << 16;
    float f;
    memcpy(&f, &u, 4);
    return f;
}

static void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1u);
    if (!p) {
        fprintf(stderr, "ERROR: out of host memory (%zu bytes)\n", n);
        exit(1);
    }
    return p;
}

static kiln_gpu_buffer *alloc_vram(kiln_gpu *gpu, uint64_t bytes) {
    kiln_gpu_buffer *b = NULL;
    if (bytes < 4096u) bytes = 4096u;
    if (kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_VRAM, &b) != 0) {
        if (kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &b) != 0) return NULL;
    }
    return b;
}

static void fill_bf16_buf(kiln_gpu *gpu, kiln_gpu_buffer *b, size_t n, float scale) {
    void *p = NULL;
    if (kiln_gpu_buffer_map(b, &p) == 0 && p) {
        uint16_t *h = (uint16_t *)p;
        for (size_t i = 0; i < n; ++i) {
            float v = scale * ((float)((int)(i % 17u) - 8) * 0.125f);
            h[i] = f32_to_bf16(v);
        }
        return;
    }
    kiln_gpu_buffer *stg = NULL;
    if (kiln_gpu_buffer_alloc(gpu, (uint64_t)n * 2u, KILN_GPU_HEAP_GTT, &stg) == 0) {
        if (kiln_gpu_buffer_map(stg, &p) == 0 && p) {
            uint16_t *h = (uint16_t *)p;
            for (size_t i = 0; i < n; ++i) {
                float v = scale * ((float)((int)(i % 17u) - 8) * 0.125f);
                h[i] = f32_to_bf16(v);
            }
            (void)kiln_gpu_copy(gpu, b, 0, stg, 0, (uint64_t)n * 2u);
        }
        kiln_gpu_buffer_free(stg);
    }
}

static void fill_f32_buf(kiln_gpu *gpu, kiln_gpu_buffer *b, size_t n, float val) {
    void *p = NULL;
    if (kiln_gpu_buffer_map(b, &p) == 0 && p) {
        float *f = (float *)p;
        for (size_t i = 0; i < n; ++i) f[i] = val;
        return;
    }
    kiln_gpu_buffer *stg = NULL;
    if (kiln_gpu_buffer_alloc(gpu, (uint64_t)n * 4u, KILN_GPU_HEAP_GTT, &stg) == 0) {
        if (kiln_gpu_buffer_map(stg, &p) == 0 && p) {
            float *f = (float *)p;
            for (size_t i = 0; i < n; ++i) f[i] = val;
            (void)kiln_gpu_copy(gpu, b, 0, stg, 0, (uint64_t)n * 4u);
        }
        kiln_gpu_buffer_free(stg);
    }
}

static void bench_graph_512(kiln_gpu *gpu) {
    const char *ptx =
        ".version 8.8\n.target sm_121a\n.address_size 64\n"
        ".visible .entry add1(.param .align 8 .b8 ka[16])\n"
        ".maxntid 256, 1, 1\n{\n"
        "    .reg .u64 %rd<3>; .reg .u32 %r<3>; .reg .f32 %f0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"
        "    mov.u32 %r0, %ctaid.x; shl.b32 %r0, %r0, 8; mov.u32 %r1, %tid.x; add.u32 %r0, %r0, %r1;\n"
        "    mad.wide.u32 %rd1, %r0, 4, %rd0;\n"
        "    ld.global.f32 %f0, [%rd1]; add.f32 %f0, %f0, 0F3f800000; st.global.f32 [%rd1], %f0;\n"
        "    ret;\n}\n";
    kiln_gpu_code_object *co = NULL;
    if (kiln_gpu_code_object_load(gpu, ptx, strlen(ptx), &co) != 0) {
        printf("QMDv5 Graph 512x: load failed\n");
        return;
    }
    kiln_gpu_buffer *buf = alloc_vram(gpu, 4096u);
    (void)kiln_gpu_fill(gpu, buf, 0, 4096u, 0u);
    struct { uint64_t ptr; uint64_t pad; } ka = { kiln_gpu_buffer_address(buf), 0 };
    struct kiln_gpu_kernel k = {
        .kernel_index = 0,
        .workgroup_size = { 256, 1, 1 },
        .grid_workgroups = { 4, 1, 1 },
        .kernarg = &ka,
    };
    kiln_gpu_graph *g = NULL;
    if (kiln_gpu_graph_begin(gpu, &g) == 0) {
        for (int i = 0; i < 512; ++i) (void)kiln_gpu_launch_kernel_async(gpu, co, &k, 1);
        (void)kiln_gpu_graph_end(gpu, g);
        (void)kiln_gpu_wait_idle(gpu, 10000u);
        for (int i = 0; i < 5; ++i) {
            (void)kiln_gpu_graph_replay(gpu, g);
            (void)kiln_gpu_wait_idle(gpu, 10000u);
        }
        int iters = 50;
        double t0 = now_us();
        for (int i = 0; i < iters; ++i) {
            (void)kiln_gpu_graph_replay(gpu, g);
            (void)kiln_gpu_wait_idle(gpu, 10000u);
        }
        double us = (now_us() - t0) / (double)iters;
        printf("Kiln QMDv5 Graph 512x tiny kernel: %7.1f us total (%.3f us/k)  [CUDA Graph ref: 363.4 us / 0.710 us/k]\n",
               us, us / 512.0);
        kiln_gpu_graph_destroy(g);
    }
    kiln_gpu_buffer_free(buf);
    kiln_gpu_code_object_free(co);
}

static void bench_cubin_cache(kiln_gpu *gpu) {
    const char *ptx =
        ".version 8.8\n.target sm_121a\n.address_size 64\n"
        ".visible .entry cache_bench_fma(.param .align 8 .b8 ka[24])\n"
        ".maxntid 256, 1, 1\n{\n"
        "    .reg .pred %p0;\n"
        "    .reg .u64 %rd<4>; .reg .u32 %r<4>; .reg .f32 %f<4>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"
        "    ld.param.u64 %rd1, [ka+8];\n"
        "    ld.param.u32 %r2,  [ka+16];\n"
        "    mov.u32 %r0, %ctaid.x; shl.b32 %r0, %r0, 8; mov.u32 %r1, %tid.x; add.u32 %r0, %r0, %r1;\n"
        "    setp.ge.u32 %p0, %r0, %r2; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd2, %r0, 4, %rd0;\n"
        "    mad.wide.u32 %rd3, %r0, 4, %rd1;\n"
        "    ld.global.f32 %f0, [%rd2];\n"
        "    ld.global.f32 %f1, [%rd3];\n"
        "    mov.f32 %f2, %f0;\n"
        "    mov.u32 %r3, 0;\n"
        "$Lloop:\n"
        "    setp.ge.u32 %p0, %r3, 32; @%p0 bra $Lstore;\n"
        "    fma.rn.f32 %f2, %f2, %f1, %f0;\n"
        "    add.u32 %r3, %r3, 1;\n"
        "    bra $Lloop;\n"
        "$Lstore:\n"
        "    st.global.f32 [%rd2], %f2;\n"
        "$Ldone:\n"
        "    ret;\n}\n";
    const size_t ptx_len = strlen(ptx);

    char saved_env[64] = {0};
    int had_env = 0;
    const char *cur = getenv("KILN_NO_CUBIN_CACHE");
    if (cur) {
        had_env = 1;
        snprintf(saved_env, sizeof(saved_env), "%s", cur);
    }

    printf("\n--- Kiln CUBIN Disk Cache Startup Benchmark ---\n");

    /* 1. Cold JIT compile (KILN_NO_CUBIN_CACHE=1): untimed warmup removes
     * one-time dlopen/JIT init so cold_us is consistent across invocations. */
    (void)setenv("KILN_NO_CUBIN_CACHE", "1", 1);
    {
        kiln_gpu_code_object *wco = NULL;
        if (kiln_gpu_code_object_load(gpu, ptx, ptx_len, &wco) != 0) {
            printf("  CUBIN Cache bench: cold JIT warmup failed\n");
            goto restore_env;
        }
        kiln_gpu_code_object_free(wco);
    }
    const int cold_iters = 3;
    double t0 = now_us();
    for (int i = 0; i < cold_iters; ++i) {
        kiln_gpu_code_object *co = NULL;
        if (kiln_gpu_code_object_load(gpu, ptx, ptx_len, &co) != 0) {
            printf("  CUBIN Cache bench: cold JIT load failed\n");
            goto restore_env;
        }
        kiln_gpu_code_object_free(co);
    }
    double cold_us = (now_us() - t0) / (double)cold_iters;

    /* 2. Warm disk cache (populate once, then time cache hits) */
    (void)unsetenv("KILN_NO_CUBIN_CACHE");
    {
        kiln_gpu_code_object *co = NULL;
        if (kiln_gpu_code_object_load(gpu, ptx, ptx_len, &co) != 0) {
            printf("  CUBIN Cache bench: cache populate load failed\n");
            goto restore_env;
        }
        kiln_gpu_code_object_free(co);
    }
    const int warm_iters = 10;
    t0 = now_us();
    for (int i = 0; i < warm_iters; ++i) {
        kiln_gpu_code_object *co = NULL;
        if (kiln_gpu_code_object_load(gpu, ptx, ptx_len, &co) != 0) {
            printf("  CUBIN Cache bench: warm cache load failed\n");
            goto restore_env;
        }
        kiln_gpu_code_object_free(co);
    }
    double warm_us = (now_us() - t0) / (double)warm_iters;

    printf("  PTX Cold JIT (no cache)       : %8.2f ms (%8.1f us)\n", cold_us / 1000.0, cold_us);
    printf("  CUBIN Disk Cache Hit (warm)   : %8.2f ms (%8.1f us) | startup speedup: %.2fx\n",
           warm_us / 1000.0, warm_us, warm_us > 0.0 ? (cold_us / warm_us) : 0.0);

restore_env:
    if (had_env) {
        (void)setenv("KILN_NO_CUBIN_CACHE", saved_env, 1);
    } else {
        (void)unsetenv("KILN_NO_CUBIN_CACHE");
    }
}

static void bench_bf16_gemms(kiln_gpu *gpu, kiln_ops_ctx *ops, int only_idx) {
    struct { const char *name; uint32_t m, n, k; double cuda_us; } shapes[] = {
        { "Muse-1.5 FFN Up (pp1024)",    1024, 19968,  6656,  726.11 },
        { "Muse-1.5 FFN Down (pp1024)",  1024,  6656, 19968,  703.06 },
        { "Muse-1.5 LM Head (pp512)",     512, 202048, 6656, 3910.09 },
        { "NemoChonk Dense Up (pp1024)", 1024, 12288,  3072,  291.68 },
        { "Qwen4 QKV (pp1024)",          1024,  6144,  2048,  106.92 },
        { "Inkling2 FFN (pp1024)",       1024,  6912,  2304,  129.22 },
        { "Muse-1.5 FFN Up (tg1)",          1, 19968,  6656,  164.91 },
        { "Muse-1.5 FFN Up (tg8)",          8, 19968,  6656,  171.42 },
        { "NemoChonk Dense Up (tg1)",       1, 12288,  3072,   21.44 },
        { "Inkling2 Dense (tg1)",           1,  6912,  2304,   12.27 },
    };
    printf("\n--- Kiln BF16 GEMM vs PyTorch CUDA (cuBLASLt) ---\n");
    for (size_t i = 0; i < sizeof(shapes) / sizeof(*shapes); ++i) {
        if (only_idx >= 0 && (int)i != only_idx) continue;
        uint32_t M = shapes[i].m, N = shapes[i].n, K = shapes[i].k;
        kiln_gpu_buffer *A = alloc_vram(gpu, (uint64_t)M * K * 2u);
        kiln_gpu_buffer *B = alloc_vram(gpu, (uint64_t)N * K * 2u);
        kiln_gpu_buffer *C = alloc_vram(gpu, (uint64_t)M * N * 2u);
        if (!A || !B || !C) { printf("  %-30s: OOM\n", shapes[i].name); continue; }
        fill_bf16_buf(gpu, A, (size_t)M * K < 65536u ? (size_t)M * K : 65536u, 0.5f);
        fill_bf16_buf(gpu, B, (size_t)N * K < 65536u ? (size_t)N * K : 65536u, 0.5f);
        struct kiln_ops_gemm_desc d;
        memset(&d, 0, sizeof(d));
        d.a = A; d.b = B; d.c = C;
        d.m = M; d.n = N; d.k = K;
        d.trans_b = 1;
        d.alpha = 1.0f;
        d.out_dtype = KILN_DTYPE_BF16;

        /* Warmup + JIT */
        int rc = kiln_ops_gemm_bf16(ops, &d);
        rc |= kiln_ops_sync(ops, 30000u);
        if (rc != 0) {
            printf("  %-30s: ERROR rc=%d\n", shapes[i].name, rc);
            kiln_gpu_buffer_free(A); kiln_gpu_buffer_free(B); kiln_gpu_buffer_free(C);
            continue;
        }
        /* Verify first 4x4 elements on small/medium shapes against CPU reference */
        if (M <= 1024 && N <= 20000 && K <= 20000) {
            kiln_gpu_buffer *c_chk = NULL;
            if (kiln_gpu_buffer_alloc(gpu, (uint64_t)N * 2u, KILN_GPU_HEAP_GTT, &c_chk) == 0) {
                (void)kiln_gpu_copy(gpu, c_chk, 0, C, 0, (uint64_t)N * 2u);
                void *cp = NULL;
                if (kiln_gpu_buffer_map(c_chk, &cp) == 0 && cp) {
                    const uint16_t *ch = (const uint16_t *)cp;
                    float got0 = bf16_to_f32(ch[0]);
                    /* Expected: A[0,k] and B[0,k] filled with deterministic pattern up to 65536 */
                    double ref0 = 0.0;
                    uint32_t lim = K < 65536u ? K : 65536u;
                    for (uint32_t kk = 0; kk < lim; ++kk) {
                        float av = 0.5f * ((float)((int)(kk % 17u) - 8) * 0.125f);
                        float bv = 0.5f * ((float)((int)(kk % 17u) - 8) * 0.125f);
                        ref0 += (double)bf16_to_f32(f32_to_bf16(av)) * (double)bf16_to_f32(f32_to_bf16(bv));
                    }
                    double rel = fabs((double)got0 - ref0) / (fabs(ref0) + 1e-3);
                    if (rel > 0.02) {
                        printf("  [VERIFY WARN] %s C[0,0]: got=%.4f ref=%.4f (rel=%.4f)\n",
                               shapes[i].name, got0, ref0, rel);
                    }
                }
                kiln_gpu_buffer_free(c_chk);
            }
        }
        int warmup = (M >= 512 && N >= 100000) ? 2 : 5;
        int iters  = (M >= 512 && N >= 100000) ? 5 : 25;
        for (int w = 0; w < warmup; ++w) (void)kiln_ops_gemm_bf16(ops, &d);
        (void)kiln_ops_sync(ops, 30000u);

        double t0 = now_us();
        for (int it = 0; it < iters; ++it) (void)kiln_ops_gemm_bf16(ops, &d);
        (void)kiln_ops_sync(ops, 30000u);
        double us = (now_us() - t0) / (double)iters;
        double tflops = (2.0 * (double)M * (double)N * (double)K) / (us * 1e-6) / 1e12;
        double gbs = (2.0 * ((double)M * K + (double)N * K + (double)M * N)) / (us * 1e-6) / 1e9;
        double ratio = shapes[i].cuda_us / us;
        printf("  %-30s: %9.2f us | %6.2f TFLOPS | %7.1f GB/s | vs CUDA: %.2fx (CUDA %.2f us)\n",
               shapes[i].name, us, tflops, gbs, ratio, shapes[i].cuda_us);
        kiln_gpu_buffer_free(A); kiln_gpu_buffer_free(B); kiln_gpu_buffer_free(C);
    }
}

static void bench_fp8_gemms(kiln_gpu *gpu, kiln_ops_ctx *ops) {
    struct { const char *name; uint32_t m, n, k; double cuda_us; } shapes[] = {
        { "Muse-1.5 FFN Up (pp1024)",    1024, 19968,  6656,  419.44 },
        { "Muse-1.5 FFN Down (pp1024)",  1024,  6656, 19968,  461.83 },
        { "NemoChonk Dense Up (pp1024)", 1024, 12288,  3072,  146.85 },
        { "Qwen4 QKV (pp1024)",          1024,  6144,  2048,   49.13 },
        { "Inkling2 FFN (pp1024)",       1024,  6912,  2304,   67.08 },
        { "Muse-1.5 FFN Up (tg1)",          1, 19968,  6656,    0.0  },
        { "Muse-1.5 FFN Up (tg4)",          4, 19968,  6656,    0.0  },
        { "Muse-1.5 FFN Up (tg5)",          5, 19968,  6656,    0.0  },
        { "NemoChonk Dense Up (tg1)",       1, 12288,  3072,    0.0  },
    };
    printf("\n--- Kiln FP8 E4M3 GEMM vs PyTorch CUDA (_scaled_mm) ---\n");
    for (size_t i = 0; i < sizeof(shapes) / sizeof(*shapes); ++i) {
        uint32_t M = shapes[i].m, N = shapes[i].n, K = shapes[i].k;
        kiln_gpu_buffer *A = alloc_vram(gpu, (uint64_t)M * K);
        kiln_gpu_buffer *B = alloc_vram(gpu, (uint64_t)N * K);
        kiln_gpu_buffer *C = alloc_vram(gpu, (uint64_t)M * N * 2u);
        if (!A || !B || !C) {
            kiln_gpu_buffer_free(A); kiln_gpu_buffer_free(B); kiln_gpu_buffer_free(C);
            continue;
        }
        (void)kiln_gpu_fill(gpu, A, 0, (uint64_t)M * K, 0x38383838u);
        (void)kiln_gpu_fill(gpu, B, 0, (uint64_t)N * K, 0x38383838u);

        int rc = kiln_ops_gemm_fp8(ops, A, B, C, NULL, M, N, K, 1.0f,
                                   KILN_DTYPE_BF16, KILN_EPILOGUE_NONE);
        rc |= kiln_ops_sync(ops, 30000u);
        if (rc != 0) {
            printf("  %-30s: ERROR rc=%d\n", shapes[i].name, rc);
            kiln_gpu_buffer_free(A); kiln_gpu_buffer_free(B); kiln_gpu_buffer_free(C);
            continue;
        }
        int iters = (M <= 16u) ? 50 : 20;
        for (int w = 0; w < 5; ++w)
            (void)kiln_ops_gemm_fp8(ops, A, B, C, NULL, M, N, K, 1.0f,
                                    KILN_DTYPE_BF16, KILN_EPILOGUE_NONE);
        (void)kiln_ops_sync(ops, 30000u);
        double t0 = now_us();
        for (int it = 0; it < iters; ++it)
            (void)kiln_ops_gemm_fp8(ops, A, B, C, NULL, M, N, K, 1.0f,
                                    KILN_DTYPE_BF16, KILN_EPILOGUE_NONE);
        (void)kiln_ops_sync(ops, 30000u);
        double us = (now_us() - t0) / (double)iters;
        double tflops = (2.0 * (double)M * (double)N * (double)K) / (us * 1e-6) / 1e12;
        double gbs = ((double)M * K + (double)N * K + 2.0 * (double)M * N) / (us * 1e-6) / 1e9;
        if (shapes[i].cuda_us > 0.0) {
            printf("  %-30s: %9.2f us | %6.2f TFLOPS | %7.1f GB/s | vs CUDA: %.2fx (CUDA %.2f us)\n",
                   shapes[i].name, us, tflops, gbs, shapes[i].cuda_us / us, shapes[i].cuda_us);
        } else {
            printf("  %-30s: %9.2f us | %6.2f TFLOPS | %7.1f GB/s | Small-M FP8\n",
                   shapes[i].name, us, tflops, gbs);
        }
        kiln_gpu_buffer_free(A); kiln_gpu_buffer_free(B); kiln_gpu_buffer_free(C);
    }
}

static void bench_flash_attn(kiln_gpu *gpu, kiln_ops_ctx *ops) {
    struct { const char *name; uint32_t B, Hq, Hkv, S, D; double cuda_us; } fa[] = {
        { "Muse-1.5 pp2048 32Q:2KV D128",  1, 32, 2, 2048, 128, 154.24 },
        { "NemoChonk pp2048 16Q:1KV D128", 1, 16, 1, 2048, 128,  99.40 },
        { "Qwen4 pp2048 16Q:2KV D128",     1, 16, 2, 2048, 128,  91.96 },
        { "Inkling2 pp2048 18Q:2KV D128",  1, 18, 2, 2048, 128, 101.97 },
    };
    printf("\n--- Kiln FlashAttention Prefill vs PyTorch CUDA SDPA ---\n");
    for (size_t i = 0; i < sizeof(fa) / sizeof(*fa); ++i) {
        uint64_t qsz  = (uint64_t)fa[i].B * fa[i].Hq  * fa[i].S * fa[i].D * 2u;
        uint64_t kvsz = (uint64_t)fa[i].B * fa[i].Hkv * fa[i].S * fa[i].D * 2u;
        uint64_t lsz  = (uint64_t)fa[i].B * fa[i].Hq  * fa[i].S * 4u;
        kiln_gpu_buffer *Q = alloc_vram(gpu, qsz), *K = alloc_vram(gpu, kvsz),
                        *V = alloc_vram(gpu, kvsz), *O = alloc_vram(gpu, qsz),
                        *L = alloc_vram(gpu, lsz);
        if (!Q || !K || !V || !O || !L) continue;
        struct kiln_ops_flash_attn_desc d;
        memset(&d, 0, sizeof(d));
        d.q = Q; d.k = K; d.v = V; d.o = O; d.lse = L;
        d.batch = fa[i].B; d.heads_q = fa[i].Hq; d.heads_kv = fa[i].Hkv;
        d.seq_len = fa[i].S; d.head_dim = fa[i].D;
        d.causal = 1; d.sm_scale = 1.0f / sqrtf((float)fa[i].D);
        d.dtype = KILN_DTYPE_BF16;

        int rc = kiln_ops_flash_attn_fwd(ops, &d) | kiln_ops_sync(ops, 30000u);
        if (rc != 0) { printf("  %-30s: ERROR rc=%d\n", fa[i].name, rc); goto next_fa; }
        for (int w = 0; w < 5; ++w) (void)kiln_ops_flash_attn_fwd(ops, &d);
        (void)kiln_ops_sync(ops, 30000u);
        int iters = 20;
        double t0 = now_us();
        for (int it = 0; it < iters; ++it) (void)kiln_ops_flash_attn_fwd(ops, &d);
        (void)kiln_ops_sync(ops, 30000u);
        double us = (now_us() - t0) / (double)iters;
        double tflops = (2.0 * (double)fa[i].B * fa[i].Hq * fa[i].S * fa[i].S * fa[i].D) / (us * 1e-6) / 1e12;
        printf("  %-30s: %9.2f us | %6.2f TFLOPS | vs CUDA: %.2fx (CUDA %.2f us)\n",
               fa[i].name, us, tflops, fa[i].cuda_us / us, fa[i].cuda_us);
    next_fa:
        kiln_gpu_buffer_free(Q); kiln_gpu_buffer_free(K); kiln_gpu_buffer_free(V);
        kiln_gpu_buffer_free(O); kiln_gpu_buffer_free(L);
    }

    struct { const char *name; uint32_t Hq, Hkv, S, D, SK; double cuda_us; } dec[] = {
        { "Muse-1.5 tg1 S=8192 32Q:2KV",  32, 2, 8192, 128, 32, 16.07 },
        { "NemoChonk tg1 S=8192 16Q:1KV", 16, 1, 8192, 128, 32, 15.22 },
        { "Qwen4 tg1 S=8192 16Q:2KV",     16, 2, 8192, 128, 32, 15.34 },
    };
    printf("\n--- Kiln Split-K GQA FlashDecoding vs PyTorch CUDA SDPA ---\n");
    for (size_t i = 0; i < sizeof(dec) / sizeof(*dec); ++i) {
        kiln_gpu_buffer *Q = alloc_vram(gpu, (uint64_t)dec[i].Hq * dec[i].D * 4u);
        kiln_gpu_buffer *K = alloc_vram(gpu, (uint64_t)dec[i].Hkv * dec[i].S * dec[i].D * 4u);
        kiln_gpu_buffer *V = alloc_vram(gpu, (uint64_t)dec[i].Hkv * dec[i].S * dec[i].D * 4u);
        kiln_gpu_buffer *PO = alloc_vram(gpu, (uint64_t)dec[i].Hq * dec[i].SK * dec[i].D * 4u);
        kiln_gpu_buffer *PL = alloc_vram(gpu, (uint64_t)dec[i].Hq * dec[i].SK * 4u);
        kiln_gpu_buffer *O  = alloc_vram(gpu, (uint64_t)dec[i].Hq * dec[i].D * 4u);
        if (!Q || !K || !V || !PO || !PL || !O) continue;
        int rc = kiln_ops_decode_gqa_flash(ops, Q, K, V, PO, PL, O,
                                           dec[i].Hq, dec[i].Hkv, dec[i].S, dec[i].D, dec[i].SK);
        rc |= kiln_ops_sync(ops, 30000u);
        if (rc != 0) { printf("  %-30s: ERROR rc=%d\n", dec[i].name, rc); goto next_dec; }
        for (int w = 0; w < 10; ++w)
            (void)kiln_ops_decode_gqa_flash(ops, Q, K, V, PO, PL, O,
                                            dec[i].Hq, dec[i].Hkv, dec[i].S, dec[i].D, dec[i].SK);
        (void)kiln_ops_sync(ops, 30000u);
        int iters = 50;
        double t0 = now_us();
        for (int it = 0; it < iters; ++it)
            (void)kiln_ops_decode_gqa_flash(ops, Q, K, V, PO, PL, O,
                                            dec[i].Hq, dec[i].Hkv, dec[i].S, dec[i].D, dec[i].SK);
        (void)kiln_ops_sync(ops, 30000u);
        double us = (now_us() - t0) / (double)iters;
        printf("  %-30s: %9.2f us | vs CUDA: %.2fx (CUDA %.2f us)\n",
               dec[i].name, us, dec[i].cuda_us / us, dec[i].cuda_us);
    next_dec:
        kiln_gpu_buffer_free(Q); kiln_gpu_buffer_free(K); kiln_gpu_buffer_free(V);
        kiln_gpu_buffer_free(PO); kiln_gpu_buffer_free(PL); kiln_gpu_buffer_free(O);
    }
}

static void bench_mem_ops(kiln_gpu *gpu, kiln_ops_ctx *ops) {
    printf("\n--- Kiln Memory-Bound Ops vs PyTorch CUDA ---\n");
    struct { const char *name; uint32_t R, C; double cuda_us; } rms[] = {
        { "Muse RMSNorm 1024x6656",      1024, 6656, 6.88 },
        { "Inkling2 RMSNorm 1024x2304",  1024, 2304, 4.00 },
        { "NemoChonk RMSNorm 1024x3072", 1024, 3072, 4.01 },
    };
    for (size_t i = 0; i < sizeof(rms) / sizeof(*rms); ++i) {
        kiln_gpu_buffer *X = alloc_vram(gpu, (uint64_t)rms[i].R * rms[i].C * 2u);
        kiln_gpu_buffer *W = alloc_vram(gpu, (uint64_t)rms[i].C * 4u);
        kiln_gpu_buffer *Y = alloc_vram(gpu, (uint64_t)rms[i].R * rms[i].C * 2u);
        fill_f32_buf(gpu, W, rms[i].C, 1.0f);
        for (int w = 0; w < 10; ++w)
            (void)kiln_ops_rmsnorm_fwd(ops, X, W, Y, NULL, rms[i].R, rms[i].C, 1e-5f, KILN_DTYPE_BF16);
        (void)kiln_ops_sync(ops, 30000u);
        int iters = 100;
        double t0 = now_us();
        for (int it = 0; it < iters; ++it)
            (void)kiln_ops_rmsnorm_fwd(ops, X, W, Y, NULL, rms[i].R, rms[i].C, 1e-5f, KILN_DTYPE_BF16);
        (void)kiln_ops_sync(ops, 30000u);
        double us = (now_us() - t0) / (double)iters;
        double gbs = (2.0 * (double)rms[i].R * rms[i].C * 2.0) / (us * 1e-6) / 1e9;
        printf("  %-30s: %9.2f us | %7.1f GB/s | vs CUDA: %.2fx (CUDA %.2f us)\n",
               rms[i].name, us, gbs, rms[i].cuda_us / us, rms[i].cuda_us);
        kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(W); kiln_gpu_buffer_free(Y);
    }

    struct { const char *name; uint32_t N; double cuda_us; } sw[] = {
        { "Muse SwiGLU 1024x19968",      1024u * 19968u, 71.53 },
        { "NemoChonk SwiGLU 1024x12288", 1024u * 12288u, 15.26 },
    };
    for (size_t i = 0; i < sizeof(sw) / sizeof(*sw); ++i) {
        kiln_gpu_buffer *G = alloc_vram(gpu, (uint64_t)sw[i].N * 2u);
        kiln_gpu_buffer *U = alloc_vram(gpu, (uint64_t)sw[i].N * 2u);
        kiln_gpu_buffer *Y = alloc_vram(gpu, (uint64_t)sw[i].N * 2u);
        for (int w = 0; w < 10; ++w)
            (void)kiln_ops_swiglu_fwd(ops, G, U, Y, sw[i].N, KILN_DTYPE_BF16);
        (void)kiln_ops_sync(ops, 30000u);
        int iters = 100;
        double t0 = now_us();
        for (int it = 0; it < iters; ++it)
            (void)kiln_ops_swiglu_fwd(ops, G, U, Y, sw[i].N, KILN_DTYPE_BF16);
        (void)kiln_ops_sync(ops, 30000u);
        double us = (now_us() - t0) / (double)iters;
        double gbs = (3.0 * (double)sw[i].N * 2.0) / (us * 1e-6) / 1e9;
        printf("  %-30s: %9.2f us | %7.1f GB/s | vs CUDA: %.2fx (CUDA %.2f us)\n",
               sw[i].name, us, gbs, sw[i].cuda_us / us, sw[i].cuda_us);
        kiln_gpu_buffer_free(G); kiln_gpu_buffer_free(U); kiln_gpu_buffer_free(Y);
    }
}

static void bench_moe(kiln_gpu *gpu, kiln_ops_ctx *ops) {
    struct { const char *name; uint32_t T, E, Ktop, N, K; double cuda_us; } moe[] = {
        { "Qwen4 MoE pp256 (256E,k8)",     256, 256,  8,  512, 2048,  335.98 },
        { "NemoChonk MoE pp256 (512E,k10)",256, 512, 10, 4096,  768, 1979.12 },
        { "Inkling2 MoE pp256 (128E,k8)",  256, 128,  8,  768, 2304,  290.60 },
    };
    printf("\n--- Kiln Grouped MoE GEMM vs PyTorch CUDA bmm ---\n");
    for (size_t i = 0; i < sizeof(moe) / sizeof(*moe); ++i) {
        uint32_t slots = moe[i].T * moe[i].Ktop;
        kiln_gpu_buffer *X   = alloc_vram(gpu, (uint64_t)moe[i].T * moe[i].K * 2u);
        kiln_gpu_buffer *W   = alloc_vram(gpu, (uint64_t)moe[i].E * moe[i].N * moe[i].K * 2u);
        kiln_gpu_buffer *Y   = alloc_vram(gpu, (uint64_t)slots * moe[i].N * 2u);
        kiln_gpu_buffer *off = alloc_vram(gpu, (uint64_t)(moe[i].E + 1u) * 4u);
        kiln_gpu_buffer *stok = alloc_vram(gpu, (uint64_t)slots * 4u);
        kiln_gpu_buffer *off_s = NULL, *stok_s = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)(moe[i].E + 1u) * 4u, KILN_GPU_HEAP_GTT, &off_s);
        (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)slots * 4u, KILN_GPU_HEAP_GTT, &stok_s);
        void *po = NULL, *ps = NULL;
        if (off_s && stok_s &&
            kiln_gpu_buffer_map(off_s, &po) == 0 && kiln_gpu_buffer_map(stok_s, &ps) == 0) {
            uint32_t *uo = (uint32_t *)po, *us = (uint32_t *)ps;
            uint32_t per = slots / moe[i].E;
            for (uint32_t e = 0; e <= moe[i].E; ++e) uo[e] = (e < moe[i].E) ? (e * per) : slots;
            for (uint32_t s = 0; s < slots; ++s) us[s] = s % moe[i].T;
            (void)kiln_gpu_copy(gpu, off, 0, off_s, 0, (uint64_t)(moe[i].E + 1u) * 4u);
            (void)kiln_gpu_copy(gpu, stok, 0, stok_s, 0, (uint64_t)slots * 4u);
        }
        kiln_gpu_buffer_free(off_s); kiln_gpu_buffer_free(stok_s);
        struct kiln_ops_moe_gemm_desc d;
        memset(&d, 0, sizeof(d));
        d.x = X; d.w = W; d.expert_offsets = off; d.sorted_tokens = stok; d.y = Y;
        d.total_slots = slots; d.num_experts = moe[i].E; d.n = moe[i].N; d.k = moe[i].K;
        d.x_dtype = KILN_DTYPE_BF16; d.y_dtype = KILN_DTYPE_BF16;

        int rc = kiln_ops_grouped_moe_gemm(ops, &d) | kiln_ops_sync(ops, 30000u);
        if (rc != 0) { printf("  %-30s: ERROR rc=%d\n", moe[i].name, rc); goto next_m; }
        for (int w = 0; w < 3; ++w) (void)kiln_ops_grouped_moe_gemm(ops, &d);
        (void)kiln_ops_sync(ops, 30000u);
        int iters = 10;
        double t0 = now_us();
        for (int it = 0; it < iters; ++it) (void)kiln_ops_grouped_moe_gemm(ops, &d);
        (void)kiln_ops_sync(ops, 30000u);
        double us = (now_us() - t0) / (double)iters;
        double tflops = (2.0 * (double)slots * moe[i].N * moe[i].K) / (us * 1e-6) / 1e12;
        printf("  %-30s: %9.2f us | %6.2f TFLOPS | vs CUDA: %.2fx (CUDA %.2f us)\n",
               moe[i].name, us, tflops, moe[i].cuda_us / us, moe[i].cuda_us);
    next_m:
        kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(W); kiln_gpu_buffer_free(Y);
        kiln_gpu_buffer_free(off); kiln_gpu_buffer_free(stok);
    }

    /* Native Blackwell MXFP4 Flagship MoE (NemoChonk 512E k=10, 4x smaller weights!) */
    printf("\n--- Kiln Native Blackwell MXFP4 MoE vs PyTorch CUDA BF16 MoE ---\n");
    {
        uint32_t T = 256, E = 512, Ktop = 10, N = 4096, K = 768;
        uint32_t slots = T * Ktop;
        double cuda_bf16_us = 1979.12;
        kiln_gpu_buffer *X  = alloc_vram(gpu, (uint64_t)slots * K * 4u);
        kiln_gpu_buffer *WQ = alloc_vram(gpu, (uint64_t)E * N * (K / 2u));
        kiln_gpu_buffer *WS = alloc_vram(gpu, (uint64_t)E * N * (K / 32u));
        kiln_gpu_buffer *Y  = alloc_vram(gpu, (uint64_t)slots * N * 4u);
        kiln_gpu_buffer *off = alloc_vram(gpu, (uint64_t)(E + 1u) * 4u);
        kiln_gpu_buffer *off_s = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)(E + 1u) * 4u, KILN_GPU_HEAP_GTT, &off_s);
        void *po = NULL;
        if (off_s && kiln_gpu_buffer_map(off_s, &po) == 0 && po) {
            uint32_t *uo = (uint32_t *)po;
            uint32_t per = slots / E;
            for (uint32_t e = 0; e <= E; ++e) uo[e] = (e < E) ? (e * per) : slots;
            (void)kiln_gpu_copy(gpu, off, 0, off_s, 0, (uint64_t)(E + 1u) * 4u);
        }
        kiln_gpu_buffer_free(off_s);
        (void)kiln_gpu_fill(gpu, WQ, 0, (uint64_t)E * N * (K / 2u), 0x22222222u);
        (void)kiln_gpu_fill(gpu, WS, 0, (uint64_t)E * N * (K / 32u), 0x7f7f7f7fu);
        if (X && WQ && WS && Y && off) {
            int rc = kiln_ops_mxfp4_moe_gemm(ops, X, WQ, WS, off, Y, E, N, K) | kiln_ops_sync(ops, 30000u);
            if (rc == 0) {
                for (int w = 0; w < 3; ++w)
                    (void)kiln_ops_mxfp4_moe_gemm(ops, X, WQ, WS, off, Y, E, N, K);
                (void)kiln_ops_sync(ops, 30000u);
                int iters = 10;
                double t0 = now_us();
                for (int it = 0; it < iters; ++it)
                    (void)kiln_ops_mxfp4_moe_gemm(ops, X, WQ, WS, off, Y, E, N, K);
                (void)kiln_ops_sync(ops, 30000u);
                double us = (now_us() - t0) / (double)iters;
                double tflops = (2.0 * (double)slots * N * K) / (us * 1e-6) / 1e12;
                printf("  %-30s: %9.2f us | %6.2f TFLOPS | vs CUDA BF16: %.2fx (CUDA %.2f us)\n",
                       "NemoChonk MXFP4 pp256 (512E)", us, tflops, cuda_bf16_us / us, cuda_bf16_us);
            } else {
                printf("  NemoChonk MXFP4 pp256: ERROR rc=%d\n", rc);
            }
        }
        kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(WQ); kiln_gpu_buffer_free(WS);
        kiln_gpu_buffer_free(Y); kiln_gpu_buffer_free(off);
    }
}

/* ---- Numerical correctness verification of all NVIDIA Blackwell fast kernels ---- */
static void verify_fast_kernels(kiln_gpu *gpu, kiln_ops_ctx *ops) {
    printf("\n--- Numerical Verification (Blackwell Fast Kernels vs CPU Reference) ---\n");
    int fails = 0;
    /* 1. FlashAttention Prefill (B=1, Hq=4, Hkv=1, S=128, D=128, causal, BF16) */
    {
        uint32_t Hq = 4, Hkv = 1, S = 128, D = 128;
        size_t qn = (size_t)Hq * S * D, kvn = (size_t)Hkv * S * D;
        kiln_gpu_buffer *Q = alloc_vram(gpu, qn * 2u), *K = alloc_vram(gpu, kvn * 2u),
                        *V = alloc_vram(gpu, kvn * 2u), *O = alloc_vram(gpu, qn * 2u),
                        *L = alloc_vram(gpu, (size_t)Hq * S * 4u);
        kiln_gpu_buffer *stg = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, qn * 2u, KILN_GPU_HEAP_GTT, &stg);
        uint16_t *hq = xmalloc(qn * 2u), *hk = xmalloc(kvn * 2u), *hv = xmalloc(kvn * 2u);
        for (size_t i = 0; i < qn; ++i)  hq[i] = f32_to_bf16(((float)((int)((i * 7u) % 13u) - 6)) * 0.125f);
        for (size_t i = 0; i < kvn; ++i) hk[i] = f32_to_bf16(((float)((int)((i * 5u) % 11u) - 5)) * 0.125f);
        for (size_t i = 0; i < kvn; ++i) hv[i] = f32_to_bf16(((float)((int)((i * 3u) % 9u)  - 4)) * 0.25f);
        void *sp = NULL;
        if (stg && kiln_gpu_buffer_map(stg, &sp) == 0 && sp) {
            memcpy(sp, hq, qn * 2u);  (void)kiln_gpu_copy(gpu, Q, 0, stg, 0, qn * 2u);
            memcpy(sp, hk, kvn * 2u); (void)kiln_gpu_copy(gpu, K, 0, stg, 0, kvn * 2u);
            memcpy(sp, hv, kvn * 2u); (void)kiln_gpu_copy(gpu, V, 0, stg, 0, kvn * 2u);
        }
        struct kiln_ops_flash_attn_desc d;
        memset(&d, 0, sizeof(d));
        d.q = Q; d.k = K; d.v = V; d.o = O; d.lse = L;
        d.batch = 1; d.heads_q = Hq; d.heads_kv = Hkv; d.seq_len = S; d.head_dim = D;
        d.causal = 1; d.sm_scale = 1.0f / sqrtf((float)D); d.dtype = KILN_DTYPE_BF16;
        (void)kiln_ops_flash_attn_fwd(ops, &d);
        (void)kiln_ops_sync(ops, 10000u);
        (void)kiln_gpu_copy(gpu, stg, 0, O, 0, qn * 2u);
        const uint16_t *ho = (const uint16_t *)sp;
        double max_err = 0.0;
        for (uint32_t qi = 0; qi < S; qi += 17) {
            double scores[128], mx = -1e30, sum = 0.0;
            for (uint32_t ki = 0; ki <= qi; ++ki) {
                double dot = 0.0;
                for (uint32_t dd = 0; dd < D; ++dd)
                    dot += (double)bf16_to_f32(hq[(0 * S + qi) * D + dd]) *
                           (double)bf16_to_f32(hk[ki * D + dd]);
                scores[ki] = dot * (double)d.sm_scale;
                if (scores[ki] > mx) mx = scores[ki];
            }
            for (uint32_t ki = 0; ki <= qi; ++ki) { scores[ki] = exp(scores[ki] - mx); sum += scores[ki]; }
            for (uint32_t dd = 0; dd < D; ++dd) {
                double ref = 0.0;
                for (uint32_t ki = 0; ki <= qi; ++ki)
                    ref += (scores[ki] / sum) * (double)bf16_to_f32(hv[ki * D + dd]);
                double err = fabs((double)bf16_to_f32(ho[(0 * S + qi) * D + dd]) - ref);
                if (err > max_err) max_err = err;
            }
        }
        printf("  FlashAttention BF16 D128 causal : max_err = %.5f [%s]\n",
               max_err, max_err < 0.02 ? "PASS" : "FAIL");
        if (max_err >= 0.02) fails++;
        free(hq); free(hk); free(hv);
        kiln_gpu_buffer_free(Q); kiln_gpu_buffer_free(K); kiln_gpu_buffer_free(V);
        kiln_gpu_buffer_free(O); kiln_gpu_buffer_free(L); kiln_gpu_buffer_free(stg);
    }

    /* 2. Split-K GQA FlashDecoding (Inkling2 18Q:2KV, S=256, D=128, SK=8) */
    {
        uint32_t Hq = 18, Hkv = 2, S = 256, D = 128, SK = 8;
        size_t qn = (size_t)Hq * D, kvn = (size_t)Hkv * S * D;
        kiln_gpu_buffer *Q = alloc_vram(gpu, qn * 4u), *K = alloc_vram(gpu, kvn * 4u),
                        *V = alloc_vram(gpu, kvn * 4u), *PO = alloc_vram(gpu, (size_t)Hq * SK * D * 4u),
                        *PL = alloc_vram(gpu, (size_t)Hq * SK * 4u), *O = alloc_vram(gpu, qn * 4u);
        kiln_gpu_buffer *stg = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, kvn * 4u, KILN_GPU_HEAP_GTT, &stg);
        float *fq = xmalloc(qn * 4u), *fk = xmalloc(kvn * 4u), *fv = xmalloc(kvn * 4u);
        for (size_t i = 0; i < qn; ++i)  fq[i] = ((float)((int)((i * 7u) % 13u) - 6)) * 0.1f;
        for (size_t i = 0; i < kvn; ++i) fk[i] = ((float)((int)((i * 5u) % 11u) - 5)) * 0.1f;
        for (size_t i = 0; i < kvn; ++i) fv[i] = ((float)((int)((i * 3u) % 9u)  - 4)) * 0.2f;
        void *sp = NULL;
        if (stg && kiln_gpu_buffer_map(stg, &sp) == 0 && sp) {
            memcpy(sp, fq, qn * 4u);  (void)kiln_gpu_copy(gpu, Q, 0, stg, 0, qn * 4u);
            memcpy(sp, fk, kvn * 4u); (void)kiln_gpu_copy(gpu, K, 0, stg, 0, kvn * 4u);
            memcpy(sp, fv, kvn * 4u); (void)kiln_gpu_copy(gpu, V, 0, stg, 0, kvn * 4u);
        }
        (void)kiln_ops_decode_gqa_flash(ops, Q, K, V, PO, PL, O, Hq, Hkv, S, D, SK);
        (void)kiln_ops_sync(ops, 10000u);
        (void)kiln_gpu_copy(gpu, stg, 0, O, 0, qn * 4u);
        const float *fo = (const float *)sp;
        double max_err = 0.0, scale = 1.0 / sqrt((double)D);
        for (uint32_t h = 0; h < Hq; ++h) {
            uint32_t hkv = h / (Hq / Hkv);
            double sc[256], mx = -1e30, sum = 0.0;
            for (uint32_t ki = 0; ki < S; ++ki) {
                double dot = 0.0;
                for (uint32_t dd = 0; dd < D; ++dd)
                    dot += (double)fq[h * D + dd] * (double)fk[(hkv * S + ki) * D + dd];
                sc[ki] = dot * scale;
                if (sc[ki] > mx) mx = sc[ki];
            }
            for (uint32_t ki = 0; ki < S; ++ki) { sc[ki] = exp(sc[ki] - mx); sum += sc[ki]; }
            for (uint32_t dd = 0; dd < D; ++dd) {
                double ref = 0.0;
                for (uint32_t ki = 0; ki < S; ++ki)
                    ref += (sc[ki] / sum) * (double)fv[(hkv * S + ki) * D + dd];
                double err = fabs((double)fo[h * D + dd] - ref);
                if (err > max_err) max_err = err;
            }
        }
        printf("  Split-K GQA Decode 18Q:2KV D128 : max_err = %.6f [%s]\n",
               max_err, max_err < 1e-3 ? "PASS" : "FAIL");
        if (max_err >= 1e-3) fails++;
        free(fq); free(fk); free(fv);
        kiln_gpu_buffer_free(Q); kiln_gpu_buffer_free(K); kiln_gpu_buffer_free(V);
        kiln_gpu_buffer_free(PO); kiln_gpu_buffer_free(PL); kiln_gpu_buffer_free(O);
        kiln_gpu_buffer_free(stg);
    }

    /* 3. RMSNorm BF16 (16x3072 with F32 weights) & SwiGLU BF16 (4096) */
    {
        uint32_t R = 16, C = 3072;
        kiln_gpu_buffer *X = alloc_vram(gpu, (uint64_t)R * C * 2u),
                        *W = alloc_vram(gpu, (uint64_t)C * 4u),
                        *Y = alloc_vram(gpu, (uint64_t)R * C * 2u);
        kiln_gpu_buffer *stg = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)R * C * 4u, KILN_GPU_HEAP_GTT, &stg);
        uint16_t *hx = xmalloc((size_t)R * C * 2u);
        float *hw = xmalloc((size_t)C * 4u);
        for (size_t i = 0; i < (size_t)R * C; ++i) hx[i] = f32_to_bf16(((float)((int)(i % 19u) - 9)) * 0.25f);
        for (uint32_t j = 0; j < C; ++j) hw[j] = 0.5f + 0.01f * (float)(j % 100u);
        void *sp = NULL;
        if (stg && kiln_gpu_buffer_map(stg, &sp) == 0 && sp) {
            memcpy(sp, hx, (size_t)R * C * 2u); (void)kiln_gpu_copy(gpu, X, 0, stg, 0, (uint64_t)R * C * 2u);
            memcpy(sp, hw, (size_t)C * 4u);     (void)kiln_gpu_copy(gpu, W, 0, stg, 0, (uint64_t)C * 4u);
        }
        (void)kiln_ops_rmsnorm_fwd(ops, X, W, Y, NULL, R, C, 1e-5f, KILN_DTYPE_BF16);
        (void)kiln_ops_sync(ops, 10000u);
        (void)kiln_gpu_copy(gpu, stg, 0, Y, 0, (uint64_t)R * C * 2u);
        const uint16_t *hy = (const uint16_t *)sp;
        double max_err = 0.0;
        for (uint32_t r = 0; r < R; ++r) {
            double ss = 0.0;
            for (uint32_t c = 0; c < C; ++c) { double v = bf16_to_f32(hx[r * C + c]); ss += v * v; }
            double rstd = 1.0 / sqrt(ss / (double)C + 1e-5);
            for (uint32_t c = 0; c < C; ++c) {
                double ref = (double)bf16_to_f32(hx[r * C + c]) * rstd * (double)hw[c];
                double err = fabs((double)bf16_to_f32(hy[r * C + c]) - ref);
                if (err > max_err) max_err = err;
            }
        }
        printf("  RMSNorm BF16 16x3072 (w=F32)    : max_err = %.5f [%s]\n",
               max_err, max_err < 0.03 ? "PASS" : "FAIL");
        if (max_err >= 0.03) fails++;

        /* SwiGLU */
        (void)kiln_ops_swiglu_fwd(ops, X, X, Y, (uint64_t)R * C, KILN_DTYPE_BF16);
        (void)kiln_ops_sync(ops, 10000u);
        (void)kiln_gpu_copy(gpu, stg, 0, Y, 0, (uint64_t)R * C * 2u);
        max_err = 0.0;
        for (size_t i = 0; i < (size_t)R * C; ++i) {
            double g = bf16_to_f32(hx[i]);
            double ref = (g / (1.0 + exp(-g))) * g;
            double err = fabs((double)bf16_to_f32(hy[i]) - ref);
            if (err > max_err) max_err = err;
        }
        printf("  SwiGLU BF16 128-bit vec         : max_err = %.5f [%s]\n",
               max_err, max_err < 0.05 ? "PASS" : "FAIL");
        if (max_err >= 0.05) fails++;
        free(hx); free(hw);
        kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(W); kiln_gpu_buffer_free(Y); kiln_gpu_buffer_free(stg);
    }

    /* 4. Grouped MoE BF16 (E=8, T=32, k=2 -> 64 slots, N=128, K=128) */
    {
        uint32_t T = 32, E = 8, slots = 64, N = 128, K = 128;
        kiln_gpu_buffer *X = alloc_vram(gpu, (uint64_t)T * K * 2u),
                        *W = alloc_vram(gpu, (uint64_t)E * N * K * 2u),
                        *Y = alloc_vram(gpu, (uint64_t)slots * N * 2u),
                        *off = alloc_vram(gpu, (uint64_t)(E + 1u) * 4u),
                        *stok = alloc_vram(gpu, (uint64_t)slots * 4u);
        kiln_gpu_buffer *stg = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)E * N * K * 2u, KILN_GPU_HEAP_GTT, &stg);
        uint16_t *hx = xmalloc((size_t)T * K * 2u), *hw = xmalloc((size_t)E * N * K * 2u);
        uint32_t uo[9], us[64];
        for (size_t i = 0; i < (size_t)T * K; ++i) hx[i] = f32_to_bf16(((float)((int)((i * 3u) % 11u) - 5)) * 0.125f);
        for (size_t i = 0; i < (size_t)E * N * K; ++i) hw[i] = f32_to_bf16(((float)((int)((i * 7u) % 13u) - 6)) * 0.125f);
        for (uint32_t e = 0; e <= E; ++e) uo[e] = e * 8u;
        for (uint32_t s = 0; s < slots; ++s) us[s] = (s * 5u) % T;
        void *sp = NULL;
        if (stg && kiln_gpu_buffer_map(stg, &sp) == 0 && sp) {
            memcpy(sp, hx, (size_t)T * K * 2u);     (void)kiln_gpu_copy(gpu, X, 0, stg, 0, (uint64_t)T * K * 2u);
            memcpy(sp, hw, (size_t)E * N * K * 2u); (void)kiln_gpu_copy(gpu, W, 0, stg, 0, (uint64_t)E * N * K * 2u);
            memcpy(sp, uo, sizeof(uo));             (void)kiln_gpu_copy(gpu, off, 0, stg, 0, sizeof(uo));
            memcpy(sp, us, sizeof(us));             (void)kiln_gpu_copy(gpu, stok, 0, stg, 0, sizeof(us));
        }
        struct kiln_ops_moe_gemm_desc d;
        memset(&d, 0, sizeof(d));
        d.x = X; d.w = W; d.expert_offsets = off; d.sorted_tokens = stok; d.y = Y;
        d.total_slots = slots; d.num_experts = E; d.n = N; d.k = K;
        d.x_dtype = KILN_DTYPE_BF16; d.y_dtype = KILN_DTYPE_BF16;
        (void)kiln_ops_grouped_moe_gemm(ops, &d);
        (void)kiln_ops_sync(ops, 10000u);
        (void)kiln_gpu_copy(gpu, stg, 0, Y, 0, (uint64_t)slots * N * 2u);
        const uint16_t *hy = (const uint16_t *)sp;
        double max_err = 0.0;
        for (uint32_t e = 0; e < E; ++e) {
            for (uint32_t s = uo[e]; s < uo[e + 1]; ++s) {
                uint32_t tok = us[s];
                for (uint32_t n = 0; n < N; ++n) {
                    double ref = 0.0;
                    for (uint32_t kk = 0; kk < K; ++kk)
                        ref += (double)bf16_to_f32(hx[tok * K + kk]) *
                               (double)bf16_to_f32(hw[(e * N + n) * K + kk]);
                    double err = fabs((double)bf16_to_f32(hy[s * N + n]) - ref);
                    if (err > max_err) max_err = err;
                }
            }
        }
        printf("  Grouped MoE BF16 16x64x64 MMA   : max_err = %.5f [%s]\n",
               max_err, max_err < 0.05 ? "PASS" : "FAIL");
        if (max_err >= 0.05) fails++;
        free(hx); free(hw);
        kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(W); kiln_gpu_buffer_free(Y);
        kiln_gpu_buffer_free(off); kiln_gpu_buffer_free(stok); kiln_gpu_buffer_free(stg);
    }

    /* 5. Native Blackwell MXFP4 MoE GEMM (E=4, slots=96 -> 24 tok/exp, N=64, K=128) */
    {
        uint32_t E = 4, slots = 96, N = 64, K = 128;
        kiln_gpu_buffer *X  = alloc_vram(gpu, (uint64_t)slots * K * 4u),
                        *WQ = alloc_vram(gpu, (uint64_t)E * N * (K / 2u)),
                        *WS = alloc_vram(gpu, (uint64_t)E * N * (K / 32u)),
                        *Y  = alloc_vram(gpu, (uint64_t)slots * N * 4u),
                        *off = alloc_vram(gpu, (uint64_t)(E + 1u) * 4u);
        kiln_gpu_buffer *stg = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)slots * K * 4u, KILN_GPU_HEAP_GTT, &stg);
        static const float e2m1_lut[16] = {
            0.0f, 0.5f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f, 6.0f,
            -0.0f, -0.5f, -1.0f, -1.5f, -2.0f, -3.0f, -4.0f, -6.0f
        };
        float *fx = xmalloc((size_t)slots * K * 4u);
        uint8_t *wq = xmalloc((size_t)E * N * (K / 2u));
        uint8_t *ws = xmalloc((size_t)E * N * (K / 32u));
        uint32_t uo[5] = { 0, 24, 48, 72, 96 };
        for (size_t i = 0; i < (size_t)slots * K; ++i) fx[i] = ((float)((int)((i * 3u) % 9u) - 4)) * 0.25f;
        for (size_t i = 0; i < (size_t)E * N * (K / 2u); ++i) wq[i] = (uint8_t)(((i * 5u) & 0xFu) | (((i * 3u + 1u) & 0xFu) << 4));
        for (size_t i = 0; i < (size_t)E * N * (K / 32u); ++i) ws[i] = (uint8_t)(125u + (i % 5u));
        void *sp = NULL;
        if (stg && kiln_gpu_buffer_map(stg, &sp) == 0 && sp) {
            memcpy(sp, fx, (size_t)slots * K * 4u);        (void)kiln_gpu_copy(gpu, X, 0, stg, 0, (uint64_t)slots * K * 4u);
            memcpy(sp, wq, (size_t)E * N * (K / 2u));      (void)kiln_gpu_copy(gpu, WQ, 0, stg, 0, (uint64_t)E * N * (K / 2u));
            memcpy(sp, ws, (size_t)E * N * (K / 32u));     (void)kiln_gpu_copy(gpu, WS, 0, stg, 0, (uint64_t)E * N * (K / 32u));
            memcpy(sp, uo, sizeof(uo));                    (void)kiln_gpu_copy(gpu, off, 0, stg, 0, sizeof(uo));
        }
        (void)kiln_ops_mxfp4_moe_gemm(ops, X, WQ, WS, off, Y, E, N, K);
        (void)kiln_ops_sync(ops, 10000u);
        (void)kiln_gpu_copy(gpu, stg, 0, Y, 0, (uint64_t)slots * N * 4u);
        const float *fy = (const float *)sp;
        double max_err = 0.0;
        for (uint32_t e = 0; e < E; ++e) {
            for (uint32_t s = uo[e]; s < uo[e + 1]; ++s) {
                for (uint32_t n = 0; n < N; ++n) {
                    double ref = 0.0;
                    for (uint32_t kb = 0; kb < K / 32u; ++kb) {
                        uint32_t sb = (uint32_t)ws[(e * N + n) * (K / 32u) + kb] << 23;
                        float sc; memcpy(&sc, &sb, 4);
                        double bdot = 0.0;
                        for (uint32_t p = 0; p < 16u; ++p) {
                            uint8_t b = wq[((e * N + n) * (K / 32u) + kb) * 16u + p];
                            bdot += (double)fx[s * K + kb * 32u + p * 2u]      * (double)e2m1_lut[b & 0xFu];
                            bdot += (double)fx[s * K + kb * 32u + p * 2u + 1u] * (double)e2m1_lut[(b >> 4) & 0xFu];
                        }
                        ref += bdot * (double)sc;
                    }
                    double err = fabs((double)fy[s * N + n] - ref);
                    if (err > max_err) max_err = err;
                }
            }
        }
        printf("  Native MXFP4 MoE 64x64x64 MMA   : max_err = %.5f [%s]\n",
               max_err, max_err < 0.05 ? "PASS" : "FAIL");
        if (max_err >= 0.05) fails++;
        free(fx); free(wq); free(ws);
        kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(WQ); kiln_gpu_buffer_free(WS);
        kiln_gpu_buffer_free(Y); kiln_gpu_buffer_free(off); kiln_gpu_buffer_free(stg);
    }

    /* 6. Grouped MoE BF16 64x64x64 MMA (E=4, T=48, slots=96 -> 24 tok/exp > 16!) */
    {
        uint32_t T = 48, E = 4, slots = 96, N = 128, K = 128;
        kiln_gpu_buffer *X = alloc_vram(gpu, (uint64_t)T * K * 2u),
                        *W = alloc_vram(gpu, (uint64_t)E * N * K * 2u),
                        *Y = alloc_vram(gpu, (uint64_t)slots * N * 2u),
                        *off = alloc_vram(gpu, (uint64_t)(E + 1u) * 4u),
                        *stok = alloc_vram(gpu, (uint64_t)slots * 4u);
        kiln_gpu_buffer *stg = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)E * N * K * 2u, KILN_GPU_HEAP_GTT, &stg);
        uint16_t *hx = xmalloc((size_t)T * K * 2u), *hw = xmalloc((size_t)E * N * K * 2u);
        uint32_t uo[5] = { 0, 24, 48, 72, 96 }, us[96];
        for (size_t i = 0; i < (size_t)T * K; ++i) hx[i] = f32_to_bf16(((float)((int)((i * 3u) % 11u) - 5)) * 0.125f);
        for (size_t i = 0; i < (size_t)E * N * K; ++i) hw[i] = f32_to_bf16(((float)((int)((i * 7u) % 13u) - 6)) * 0.125f);
        for (uint32_t s = 0; s < slots; ++s) us[s] = (s * 7u) % T;
        void *sp = NULL;
        if (stg && kiln_gpu_buffer_map(stg, &sp) == 0 && sp) {
            memcpy(sp, hx, (size_t)T * K * 2u);     (void)kiln_gpu_copy(gpu, X, 0, stg, 0, (uint64_t)T * K * 2u);
            memcpy(sp, hw, (size_t)E * N * K * 2u); (void)kiln_gpu_copy(gpu, W, 0, stg, 0, (uint64_t)E * N * K * 2u);
            memcpy(sp, uo, sizeof(uo));             (void)kiln_gpu_copy(gpu, off, 0, stg, 0, sizeof(uo));
            memcpy(sp, us, sizeof(us));             (void)kiln_gpu_copy(gpu, stok, 0, stg, 0, sizeof(us));
        }
        struct kiln_ops_moe_gemm_desc d;
        memset(&d, 0, sizeof(d));
        d.x = X; d.w = W; d.expert_offsets = off; d.sorted_tokens = stok; d.y = Y;
        d.total_slots = slots; d.num_experts = E; d.n = N; d.k = K;
        d.x_dtype = KILN_DTYPE_BF16; d.y_dtype = KILN_DTYPE_BF16;
        (void)kiln_ops_grouped_moe_gemm(ops, &d);
        (void)kiln_ops_sync(ops, 10000u);
        (void)kiln_gpu_copy(gpu, stg, 0, Y, 0, (uint64_t)slots * N * 2u);
        const uint16_t *hy = (const uint16_t *)sp;
        double max_err = 0.0;
        for (uint32_t e = 0; e < E; ++e) {
            for (uint32_t s = uo[e]; s < uo[e + 1]; ++s) {
                uint32_t tok = us[s];
                for (uint32_t n = 0; n < N; ++n) {
                    double ref = 0.0;
                    for (uint32_t kk = 0; kk < K; ++kk)
                        ref += (double)bf16_to_f32(hx[tok * K + kk]) *
                               (double)bf16_to_f32(hw[(e * N + n) * K + kk]);
                    double err = fabs((double)bf16_to_f32(hy[s * N + n]) - ref);
                    if (err > max_err) max_err = err;
                }
            }
        }
        printf("  Grouped MoE BF16 64x64x64 MMA   : max_err = %.5f [%s]\n",
               max_err, max_err < 0.05 ? "PASS" : "FAIL");
        if (max_err >= 0.05) fails++;
        free(hx); free(hw);
        kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(W); kiln_gpu_buffer_free(Y);
        kiln_gpu_buffer_free(off); kiln_gpu_buffer_free(stok); kiln_gpu_buffer_free(stg);
    }

    /* 7. Small-M BF16 GEMM (M=4 and M=5 MTP verify paths, N=128, K=512) */
    for (uint32_t M = 4; M <= 5; ++M) {
        uint32_t N = 128, K = 512;
        kiln_gpu_buffer *A = alloc_vram(gpu, (uint64_t)M * K * 2u),
                        *B = alloc_vram(gpu, (uint64_t)N * K * 2u),
                        *C = alloc_vram(gpu, (uint64_t)M * N * 2u);
        kiln_gpu_buffer *stg = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)N * K * 2u, KILN_GPU_HEAP_GTT, &stg);
        uint16_t *ha = xmalloc((size_t)M * K * 2u), *hb = xmalloc((size_t)N * K * 2u);
        for (size_t i = 0; i < (size_t)M * K; ++i) ha[i] = f32_to_bf16(((float)((int)((i * 5u) % 13u) - 6)) * 0.125f);
        for (size_t i = 0; i < (size_t)N * K; ++i) hb[i] = f32_to_bf16(((float)((int)((i * 7u) % 11u) - 5)) * 0.125f);
        void *sp = NULL;
        if (stg && kiln_gpu_buffer_map(stg, &sp) == 0 && sp) {
            memcpy(sp, ha, (size_t)M * K * 2u); (void)kiln_gpu_copy(gpu, A, 0, stg, 0, (uint64_t)M * K * 2u);
            memcpy(sp, hb, (size_t)N * K * 2u); (void)kiln_gpu_copy(gpu, B, 0, stg, 0, (uint64_t)N * K * 2u);
        }
        struct kiln_ops_gemm_desc d = { .a=A, .b=B, .c=C, .m=M, .n=N, .k=K, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
        (void)kiln_ops_gemm_bf16(ops, &d);
        (void)kiln_ops_sync(ops, 10000u);
        (void)kiln_gpu_copy(gpu, stg, 0, C, 0, (uint64_t)M * N * 2u);
        const uint16_t *hc = (const uint16_t *)sp;
        double max_err = 0.0;
        for (uint32_t m = 0; m < M; ++m) {
            for (uint32_t n = 0; n < N; ++n) {
                double ref = 0.0;
                for (uint32_t kk = 0; kk < K; ++kk)
                    ref += (double)bf16_to_f32(ha[m * K + kk]) * (double)bf16_to_f32(hb[n * K + kk]);
                double err = fabs((double)bf16_to_f32(hc[m * N + n]) - ref);
                if (err > max_err) max_err = err;
            }
        }
        printf("  Small-M BF16 GEMM (M=%u)         : max_err = %.5f [%s]\n",
               M, max_err, max_err < 0.05 ? "PASS" : "FAIL");
        if (max_err >= 0.05) fails++;
        free(ha); free(hb);
        kiln_gpu_buffer_free(A); kiln_gpu_buffer_free(B); kiln_gpu_buffer_free(C); kiln_gpu_buffer_free(stg);
    }

    /* 8. Batched Multi-Token Speculative Decode GQA (M=4 and M=5, causal, 18Q:2KV, S=256, D=128, SK=8) */
    for (uint32_t M = 4u; M <= 5u; ++M) {
        uint32_t Hq = 18u, Hkv = 2u, S = 256u, D = 128u, SK = 8u;
        size_t qn = (size_t)M * Hq * D, kvn = (size_t)Hkv * S * D;
        size_t stg_bytes = (qn > kvn ? qn : kvn) * 4u;
        kiln_gpu_buffer *Q  = alloc_vram(gpu, (uint64_t)qn * 4u),
                        *K  = alloc_vram(gpu, (uint64_t)kvn * 4u),
                        *V  = alloc_vram(gpu, (uint64_t)kvn * 4u),
                        *PO = alloc_vram(gpu, (uint64_t)M * Hq * SK * D * 4u),
                        *PL = alloc_vram(gpu, (uint64_t)M * Hq * SK * 4u),
                        *O  = alloc_vram(gpu, (uint64_t)qn * 4u);
        kiln_gpu_buffer *stg = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)stg_bytes, KILN_GPU_HEAP_GTT, &stg);
        float *fq = xmalloc(qn * 4u), *fk = xmalloc(kvn * 4u), *fv = xmalloc(kvn * 4u);
        for (size_t i = 0; i < qn; ++i)  fq[i] = ((float)((int)((i * 7u) % 13u) - 6)) * 0.1f;
        for (size_t i = 0; i < kvn; ++i) fk[i] = ((float)((int)((i * 5u) % 11u) - 5)) * 0.1f;
        for (size_t i = 0; i < kvn; ++i) fv[i] = ((float)((int)((i * 3u) % 9u)  - 4)) * 0.2f;
        void *sp = NULL;
        if (!Q || !K || !V || !PO || !PL || !O || !stg || kiln_gpu_buffer_map(stg, &sp) != 0 || !sp) {
            printf("  Batched GQA Decode M=%u causal   : ALLOC/MAP ERROR [FAIL]\n", M);
            fails++;
        } else {
            memcpy(sp, fq, qn * 4u);  (void)kiln_gpu_copy(gpu, Q, 0, stg, 0, (uint64_t)qn * 4u);
            memcpy(sp, fk, kvn * 4u); (void)kiln_gpu_copy(gpu, K, 0, stg, 0, (uint64_t)kvn * 4u);
            memcpy(sp, fv, kvn * 4u); (void)kiln_gpu_copy(gpu, V, 0, stg, 0, (uint64_t)kvn * 4u);
            int rc = kiln_ops_decode_gqa_flash_batch(ops, Q, K, V, PO, PL, O, M, Hq, Hkv, S, D, SK, 1);
            rc |= kiln_ops_sync(ops, 10000u);
            (void)kiln_gpu_copy(gpu, stg, 0, O, 0, (uint64_t)qn * 4u);
            const float *fo = (const float *)sp;
            double max_err = 0.0, scale = 1.0 / sqrt((double)D);
            for (uint32_t m = 0; m < M; ++m) {
                uint32_t max_pos = S - M + m;
                for (uint32_t h = 0; h < Hq; ++h) {
                    uint32_t hkv = h / (Hq / Hkv);
                    double sc[256], mx = -1e30, sum = 0.0;
                    for (uint32_t ki = 0; ki <= max_pos; ++ki) {
                        double dot = 0.0;
                        for (uint32_t dd = 0; dd < D; ++dd)
                            dot += (double)fq[((size_t)m * Hq + h) * D + dd] *
                                   (double)fk[((size_t)hkv * S + ki) * D + dd];
                        sc[ki] = dot * scale;
                        if (sc[ki] > mx) mx = sc[ki];
                    }
                    for (uint32_t ki = 0; ki <= max_pos; ++ki) { sc[ki] = exp(sc[ki] - mx); sum += sc[ki]; }
                    for (uint32_t dd = 0; dd < D; ++dd) {
                        double ref = 0.0;
                        for (uint32_t ki = 0; ki <= max_pos; ++ki)
                            ref += (sc[ki] / sum) * (double)fv[((size_t)hkv * S + ki) * D + dd];
                        double err = fabs((double)fo[((size_t)m * Hq + h) * D + dd] - ref);
                        if (err > max_err) max_err = err;
                    }
                }
            }
            int ok = (rc == 0 && max_err < 1e-3);
            printf("  Batched GQA Decode M=%u causal   : max_err = %.6f [%s]\n",
                   M, max_err, ok ? "PASS" : "FAIL");
            if (!ok) fails++;
        }
        free(fq); free(fk); free(fv);
        kiln_gpu_buffer_free(Q); kiln_gpu_buffer_free(K); kiln_gpu_buffer_free(V);
        kiln_gpu_buffer_free(PO); kiln_gpu_buffer_free(PL); kiln_gpu_buffer_free(O);
        kiln_gpu_buffer_free(stg);
    }

    /* 9. Fused BF16 Gate+Up+SwiGLU FFN (Small-M M=1,4,5 and Tensor Core MMA M=64) */
    {
        struct { uint32_t M, N, K; const char *tag; } ffn_cases[] = {
            {  1u, 128u, 256u, "Small-M M=1" },
            {  4u, 128u, 256u, "Small-M M=4" },
            {  5u, 128u, 256u, "Small-M M=5" },
            { 64u, 128u, 128u, "MMA M=64"    },
        };
        for (size_t ci = 0; ci < sizeof(ffn_cases) / sizeof(*ffn_cases); ++ci) {
            uint32_t M = ffn_cases[ci].M, N = ffn_cases[ci].N, K = ffn_cases[ci].K;
            size_t xn = (size_t)M * K, wn = (size_t)N * K, yn = (size_t)M * N;
            size_t stg_elems = xn > wn ? xn : wn;
            if (yn > stg_elems) stg_elems = yn;
            kiln_gpu_buffer *X  = alloc_vram(gpu, (uint64_t)xn * 2u),
                            *Wg = alloc_vram(gpu, (uint64_t)wn * 2u),
                            *Wu = alloc_vram(gpu, (uint64_t)wn * 2u),
                            *Y  = alloc_vram(gpu, (uint64_t)yn * 2u);
            kiln_gpu_buffer *stg = NULL;
            (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)stg_elems * 2u, KILN_GPU_HEAP_GTT, &stg);
            uint16_t *hx  = xmalloc(xn * 2u),
                     *hwg = xmalloc(wn * 2u),
                     *hwu = xmalloc(wn * 2u);
            for (size_t i = 0; i < xn; ++i) hx[i]  = f32_to_bf16(((float)((int)((i * 5u) % 13u) - 6)) * 0.0625f);
            for (size_t i = 0; i < wn; ++i) hwg[i] = f32_to_bf16(((float)((int)((i * 7u) % 11u) - 5)) * 0.0625f);
            for (size_t i = 0; i < wn; ++i) hwu[i] = f32_to_bf16(((float)((int)((i * 3u) % 9u)  - 4)) * 0.0625f);
            void *sp = NULL;
            if (!X || !Wg || !Wu || !Y || !stg || kiln_gpu_buffer_map(stg, &sp) != 0 || !sp) {
                printf("  Fused BF16 FFN %-11s      : ALLOC/MAP ERROR [FAIL]\n", ffn_cases[ci].tag);
                fails++;
            } else {
                memcpy(sp, hx,  xn * 2u); (void)kiln_gpu_copy(gpu, X,  0, stg, 0, (uint64_t)xn * 2u);
                memcpy(sp, hwg, wn * 2u); (void)kiln_gpu_copy(gpu, Wg, 0, stg, 0, (uint64_t)wn * 2u);
                memcpy(sp, hwu, wn * 2u); (void)kiln_gpu_copy(gpu, Wu, 0, stg, 0, (uint64_t)wn * 2u);
                int rc = kiln_ops_fused_ffn_bf16(ops, X, Wg, Wu, Y, M, N, K);
                rc |= kiln_ops_sync(ops, 10000u);
                (void)kiln_gpu_copy(gpu, stg, 0, Y, 0, (uint64_t)yn * 2u);
                const uint16_t *hy = (const uint16_t *)sp;
                double max_err = 0.0;
                for (uint32_t m = 0; m < M; ++m) {
                    for (uint32_t n = 0; n < N; ++n) {
                        double g = 0.0, u = 0.0;
                        for (uint32_t kk = 0; kk < K; ++kk) {
                            double xv = (double)bf16_to_f32(hx[(size_t)m * K + kk]);
                            g += xv * (double)bf16_to_f32(hwg[(size_t)n * K + kk]);
                            u += xv * (double)bf16_to_f32(hwu[(size_t)n * K + kk]);
                        }
                        double ref = (g / (1.0 + exp(-g))) * u;
                        double err = fabs((double)bf16_to_f32(hy[(size_t)m * N + n]) - ref);
                        if (err > max_err) max_err = err;
                    }
                }
                int ok = (rc == 0 && max_err < 0.05);
                printf("  Fused BF16 FFN %-11s      : max_err = %.5f [%s]\n",
                       ffn_cases[ci].tag, max_err, ok ? "PASS" : "FAIL");
                if (!ok) fails++;
            }
            free(hx); free(hwg); free(hwu);
            kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(Wg);
            kiln_gpu_buffer_free(Wu); kiln_gpu_buffer_free(Y);
            kiln_gpu_buffer_free(stg);
        }
    }

    /* 10. FP8 E4M3 Small-M Decode GEMM (M=1, 4, 5, N=128, K=256, BF16 output) */
    {
        static const uint8_t fp8_lut_b[9] = {
            0x00u, 0x30u, 0x38u, 0x3cu, 0x40u, 0xb0u, 0xb8u, 0xbcu, 0xc0u
        };
        static const double fp8_lut_v[9] = {
            0.0, 0.5, 1.0, 1.5, 2.0, -0.5, -1.0, -1.5, -2.0
        };
        const uint32_t ms[3] = { 1u, 4u, 5u };
        const uint32_t N = 128u, K = 256u;
        const float scale_ab = 0.0625f;
        for (size_t mi = 0; mi < 3u; ++mi) {
            uint32_t M = ms[mi];
            size_t an = (size_t)M * K, bn = (size_t)N * K, cn = (size_t)M * N;
            size_t stg_bytes = bn;
            if (an > stg_bytes) stg_bytes = an;
            if (cn * 2u > stg_bytes) stg_bytes = cn * 2u;
            kiln_gpu_buffer *A = alloc_vram(gpu, (uint64_t)an),
                            *B = alloc_vram(gpu, (uint64_t)bn),
                            *C = alloc_vram(gpu, (uint64_t)cn * 2u);
            kiln_gpu_buffer *stg = NULL;
            (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)stg_bytes, KILN_GPU_HEAP_GTT, &stg);
            uint8_t *ha = xmalloc(an), *hb = xmalloc(bn);
            uint8_t *ia = xmalloc(an), *ib = xmalloc(bn);
            for (size_t i = 0; i < an; ++i) {
                uint8_t idx = (uint8_t)((i * 5u + (i / 9u)) % 9u);
                ia[i] = idx;
                ha[i] = fp8_lut_b[idx];
            }
            for (size_t i = 0; i < bn; ++i) {
                uint8_t idx = (uint8_t)((i * 7u + (i / 11u)) % 9u);
                ib[i] = idx;
                hb[i] = fp8_lut_b[idx];
            }
            void *sp = NULL;
            if (!A || !B || !C || !stg || kiln_gpu_buffer_map(stg, &sp) != 0 || !sp) {
                printf("  FP8 E4M3 Small-M GEMM (M=%u)     : ALLOC/MAP ERROR [FAIL]\n", M);
                fails++;
            } else {
                memcpy(sp, ha, an); (void)kiln_gpu_copy(gpu, A, 0, stg, 0, (uint64_t)an);
                memcpy(sp, hb, bn); (void)kiln_gpu_copy(gpu, B, 0, stg, 0, (uint64_t)bn);
                int rc = kiln_ops_gemm_fp8(ops, A, B, C, NULL, M, N, K, scale_ab,
                                           KILN_DTYPE_BF16, KILN_EPILOGUE_NONE);
                rc |= kiln_ops_sync(ops, 10000u);
                (void)kiln_gpu_copy(gpu, stg, 0, C, 0, (uint64_t)cn * 2u);
                const uint16_t *hc = (const uint16_t *)sp;
                double max_err = 0.0;
                for (uint32_t m = 0; m < M; ++m) {
                    for (uint32_t n = 0; n < N; ++n) {
                        double dot = 0.0;
                        for (uint32_t kk = 0; kk < K; ++kk)
                            dot += fp8_lut_v[ia[(size_t)m * K + kk]] *
                                   fp8_lut_v[ib[(size_t)n * K + kk]];
                        double ref = dot * (double)scale_ab;
                        double err = fabs((double)bf16_to_f32(hc[(size_t)m * N + n]) - ref);
                        if (err > max_err) max_err = err;
                    }
                }
                int ok = (rc == 0 && max_err < 0.05);
                printf("  FP8 E4M3 Small-M GEMM (M=%u)     : max_err = %.5f [%s]\n",
                       M, max_err, ok ? "PASS" : "FAIL");
                if (!ok) fails++;
            }
            free(ha); free(hb); free(ia); free(ib);
            kiln_gpu_buffer_free(A); kiln_gpu_buffer_free(B); kiln_gpu_buffer_free(C);
            kiln_gpu_buffer_free(stg);
        }
    }

    /* 11. Native Blackwell BF16-I/O MXFP4 MoE (E=4, slots=96 -> 24 tok/exp, N=64, K=128) */
    {
        uint32_t E = 4u, slots = 96u, N = 64u, K = 128u;
        size_t x_bytes  = (size_t)slots * K * 2u;
        size_t wq_bytes = (size_t)E * N * (K / 2u);
        size_t ws_bytes = (size_t)E * N * (K / 32u);
        size_t y_bytes  = (size_t)slots * N * 2u;
        size_t stg_bytes = x_bytes > wq_bytes ? x_bytes : wq_bytes;
        if (y_bytes > stg_bytes) stg_bytes = y_bytes;
        kiln_gpu_buffer *X   = alloc_vram(gpu, (uint64_t)x_bytes),
                        *WQ  = alloc_vram(gpu, (uint64_t)wq_bytes),
                        *WS  = alloc_vram(gpu, (uint64_t)ws_bytes),
                        *Y   = alloc_vram(gpu, (uint64_t)y_bytes),
                        *off = alloc_vram(gpu, (uint64_t)(E + 1u) * 4u);
        kiln_gpu_buffer *stg = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)stg_bytes, KILN_GPU_HEAP_GTT, &stg);
        static const float e2m1_lut[16] = {
            0.0f, 0.5f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f, 6.0f,
            -0.0f, -0.5f, -1.0f, -1.5f, -2.0f, -3.0f, -4.0f, -6.0f
        };
        uint16_t *hx = xmalloc(x_bytes);
        uint8_t  *wq = xmalloc(wq_bytes);
        uint8_t  *ws = xmalloc(ws_bytes);
        uint32_t uo[5] = { 0u, 24u, 48u, 72u, 96u };
        for (size_t i = 0; i < (size_t)slots * K; ++i)
            hx[i] = f32_to_bf16(((float)((int)((i * 3u) % 9u) - 4)) * 0.0625f);
        for (size_t i = 0; i < wq_bytes; ++i)
            wq[i] = (uint8_t)(((i * 5u) & 0xFu) | (((i * 3u + 1u) & 0xFu) << 4));
        for (size_t i = 0; i < ws_bytes; ++i)
            ws[i] = (uint8_t)(124u + (i % 4u));
        void *sp = NULL;
        if (!X || !WQ || !WS || !Y || !off || !stg || kiln_gpu_buffer_map(stg, &sp) != 0 || !sp) {
            printf("  Native MXFP4 MoE BF16-IO MMA    : ALLOC/MAP ERROR [FAIL]\n");
            fails++;
        } else {
            memcpy(sp, hx, x_bytes);    (void)kiln_gpu_copy(gpu, X,   0, stg, 0, (uint64_t)x_bytes);
            memcpy(sp, wq, wq_bytes);   (void)kiln_gpu_copy(gpu, WQ,  0, stg, 0, (uint64_t)wq_bytes);
            memcpy(sp, ws, ws_bytes);   (void)kiln_gpu_copy(gpu, WS,  0, stg, 0, (uint64_t)ws_bytes);
            memcpy(sp, uo, sizeof(uo)); (void)kiln_gpu_copy(gpu, off, 0, stg, 0, sizeof(uo));
            int rc = kiln_ops_mxfp4_moe_gemm_bf16(ops, X, WQ, WS, off, Y, E, N, K);
            rc |= kiln_ops_sync(ops, 10000u);
            (void)kiln_gpu_copy(gpu, stg, 0, Y, 0, (uint64_t)y_bytes);
            const uint16_t *hy = (const uint16_t *)sp;
            double max_err = 0.0;
            for (uint32_t e = 0; e < E; ++e) {
                for (uint32_t s = uo[e]; s < uo[e + 1]; ++s) {
                    for (uint32_t n = 0; n < N; ++n) {
                        double ref = 0.0;
                        for (uint32_t kb = 0; kb < K / 32u; ++kb) {
                            uint32_t sb = (uint32_t)ws[(e * N + n) * (K / 32u) + kb] << 23;
                            float sc;
                            memcpy(&sc, &sb, 4);
                            double bdot = 0.0;
                            for (uint32_t p = 0; p < 16u; ++p) {
                                uint8_t b = wq[((e * N + n) * (K / 32u) + kb) * 16u + p];
                                bdot += (double)bf16_to_f32(hx[(size_t)s * K + kb * 32u + p * 2u])      * (double)e2m1_lut[b & 0xFu];
                                bdot += (double)bf16_to_f32(hx[(size_t)s * K + kb * 32u + p * 2u + 1u]) * (double)e2m1_lut[(b >> 4) & 0xFu];
                            }
                            ref += bdot * (double)sc;
                        }
                        double err = fabs((double)bf16_to_f32(hy[(size_t)s * N + n]) - ref);
                        if (err > max_err) max_err = err;
                    }
                }
            }
            int ok = (rc == 0 && max_err < 0.05);
            printf("  Native MXFP4 MoE BF16-IO MMA    : max_err = %.5f [%s]\n",
                   max_err, ok ? "PASS" : "FAIL");
            if (!ok) fails++;
        }
        free(hx); free(wq); free(ws);
        kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(WQ); kiln_gpu_buffer_free(WS);
        kiln_gpu_buffer_free(Y); kiln_gpu_buffer_free(off); kiln_gpu_buffer_free(stg);
    }
    if (fails > 0) {
        fprintf(stderr, "ERROR: %d verification check(s) FAILED!\n", fails);
        exit(1);
    }
}

/* ---- Full End-to-End 4-Model QMDv5 Graph Layer Shootout (Prefill + Decode) ---- */
static void bench_e2e_layers(kiln_gpu *gpu, kiln_ops_ctx *ops) {
    printf("\n=== Kiln End-to-End 4-Model QMDv5 Graph Layer Shootout (Zero libcuda.so) ===\n");
    /* 1. Muse-Glimmer-1.5-30B Dense Layer (H=6656, I=19968, 32Q:2KV D=128) */
    {
        uint32_t H = 6656, I = 19968, Hq = 32, Hkv = 2, D = 128, QKV = (Hq + 2 * Hkv) * D;
        kiln_gpu_buffer *W_qkv = alloc_vram(gpu, (uint64_t)QKV * H * 2u),
                        *W_o   = alloc_vram(gpu, (uint64_t)H * (Hq * D) * 2u),
                        *W_g   = alloc_vram(gpu, (uint64_t)I * H * 2u),
                        *W_u   = alloc_vram(gpu, (uint64_t)I * H * 2u),
                        *W_d   = alloc_vram(gpu, (uint64_t)H * I * 2u),
                        *W_rn  = alloc_vram(gpu, (uint64_t)H * 4u);
        /* Prefill pp1024 */
        uint32_t T = 1024;
        kiln_gpu_buffer *X = alloc_vram(gpu, (uint64_t)T * H * 2u),
                        *XN = alloc_vram(gpu, (uint64_t)T * H * 2u),
                        *QKV_o = alloc_vram(gpu, (uint64_t)T * QKV * 2u),
                        *Q = alloc_vram(gpu, (uint64_t)Hq * T * D * 2u),
                        *K = alloc_vram(gpu, (uint64_t)Hkv * T * D * 2u),
                        *V = alloc_vram(gpu, (uint64_t)Hkv * T * D * 2u),
                        *AO = alloc_vram(gpu, (uint64_t)Hq * T * D * 2u),
                        *LSE = alloc_vram(gpu, (uint64_t)Hq * T * 4u),
                        *G = alloc_vram(gpu, (uint64_t)T * I * 2u),
                        *U = alloc_vram(gpu, (uint64_t)T * I * 2u),
                        *S = alloc_vram(gpu, (uint64_t)T * I * 2u);
        struct kiln_ops_gemm_desc d_qkv = { .a=XN, .b=W_qkv, .c=QKV_o, .m=T, .n=QKV, .k=H, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
        struct kiln_ops_gemm_desc d_o   = { .a=AO, .b=W_o,   .c=X,     .m=T, .n=H,   .k=Hq*D, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
        struct kiln_ops_gemm_desc d_g   = { .a=XN, .b=W_g,   .c=G,     .m=T, .n=I,   .k=H, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
        struct kiln_ops_gemm_desc d_u   = { .a=XN, .b=W_u,   .c=U,     .m=T, .n=I,   .k=H, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
        struct kiln_ops_gemm_desc d_d   = { .a=S,  .b=W_d,   .c=X,     .m=T, .n=H,   .k=I, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
        struct kiln_ops_flash_attn_desc fa = { .q=Q, .k=K, .v=V, .o=AO, .lse=LSE, .batch=1, .heads_q=Hq, .heads_kv=Hkv, .seq_len=T, .head_dim=D, .causal=1, .sm_scale=1.0f/sqrtf((float)D), .dtype=KILN_DTYPE_BF16 };
        /* Warmup JIT before graph capture */
        (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
        (void)kiln_ops_gemm_bf16(ops, &d_qkv);
        (void)kiln_ops_flash_attn_fwd(ops, &fa);
        (void)kiln_ops_gemm_bf16(ops, &d_o);
        (void)kiln_ops_gemm_bf16(ops, &d_g);
        (void)kiln_ops_gemm_bf16(ops, &d_u);
        (void)kiln_ops_swiglu_fwd(ops, G, U, S, (uint64_t)T * I, KILN_DTYPE_BF16);
        (void)kiln_ops_gemm_bf16(ops, &d_d);
        (void)kiln_ops_sync(ops, 30000u);

        kiln_gpu_graph *g = NULL;
        if (kiln_gpu_graph_begin(gpu, &g) == 0) {
            (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
            (void)kiln_ops_gemm_bf16(ops, &d_qkv);
            (void)kiln_ops_flash_attn_fwd(ops, &fa);
            (void)kiln_ops_gemm_bf16(ops, &d_o);
            (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
            (void)kiln_ops_gemm_bf16(ops, &d_g);
            (void)kiln_ops_gemm_bf16(ops, &d_u);
            (void)kiln_ops_swiglu_fwd(ops, G, U, S, (uint64_t)T * I, KILN_DTYPE_BF16);
            (void)kiln_ops_gemm_bf16(ops, &d_d);
            (void)kiln_gpu_graph_end(gpu, g);
            for (int w = 0; w < 5; ++w) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
            int iters = 20;
            double t0 = now_us();
            for (int it = 0; it < iters; ++it) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
            double us = (now_us() - t0) / (double)iters;
            printf("  Muse-1.5 Layer Prefill (pp1024)  : %9.2f us/layer (%6.2f ms / 52L)\n", us, us * 52.0 / 1000.0);
            kiln_gpu_graph_destroy(g);
        }
        /* Decode tg1 S_kv=8192 */
        uint32_t S_kv = 8192, SK = 32;
        kiln_gpu_buffer *Qd = alloc_vram(gpu, (uint64_t)Hq * D * 4u),
                        *Kd = alloc_vram(gpu, (uint64_t)Hkv * S_kv * D * 4u),
                        *Vd = alloc_vram(gpu, (uint64_t)Hkv * S_kv * D * 4u),
                        *PO = alloc_vram(gpu, (uint64_t)Hq * SK * D * 4u),
                        *PL = alloc_vram(gpu, (uint64_t)Hq * SK * 4u),
                        *Od = alloc_vram(gpu, (uint64_t)Hq * D * 4u);
        d_qkv.m = 1; d_o.m = 1; d_g.m = 1; d_u.m = 1; d_d.m = 1;
        (void)kiln_ops_gemm_bf16(ops, &d_qkv);
        (void)kiln_ops_decode_gqa_flash(ops, Qd, Kd, Vd, PO, PL, Od, Hq, Hkv, S_kv, D, SK);
        (void)kiln_ops_sync(ops, 30000u);
        if (kiln_gpu_graph_begin(gpu, &g) == 0) {
            (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, 1, H, 1e-5f, KILN_DTYPE_BF16);
            (void)kiln_ops_gemm_bf16(ops, &d_qkv);
            (void)kiln_ops_decode_gqa_flash(ops, Qd, Kd, Vd, PO, PL, Od, Hq, Hkv, S_kv, D, SK);
            (void)kiln_ops_gemm_bf16(ops, &d_o);
            (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, 1, H, 1e-5f, KILN_DTYPE_BF16);
            (void)kiln_ops_gemm_bf16(ops, &d_g);
            (void)kiln_ops_gemm_bf16(ops, &d_u);
            (void)kiln_ops_swiglu_fwd(ops, G, U, S, I, KILN_DTYPE_BF16);
            (void)kiln_ops_gemm_bf16(ops, &d_d);
            (void)kiln_gpu_graph_end(gpu, g);
            for (int w = 0; w < 10; ++w) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
            int iters = 50;
            double t0 = now_us();
            for (int it = 0; it < iters; ++it) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
            double us = (now_us() - t0) / (double)iters;
            printf("  Muse-1.5 Layer Decode (tg1,S8192): %9.2f us/layer (%6.1f tok/s / 52L)\n", us, 1e6 / (us * 52.0));
            kiln_gpu_graph_destroy(g);
        }
        kiln_gpu_buffer_free(W_qkv); kiln_gpu_buffer_free(W_o); kiln_gpu_buffer_free(W_g);
        kiln_gpu_buffer_free(W_u); kiln_gpu_buffer_free(W_d); kiln_gpu_buffer_free(W_rn);
        kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(XN); kiln_gpu_buffer_free(QKV_o);
        kiln_gpu_buffer_free(Q); kiln_gpu_buffer_free(K); kiln_gpu_buffer_free(V);
        kiln_gpu_buffer_free(AO); kiln_gpu_buffer_free(LSE); kiln_gpu_buffer_free(G);
        kiln_gpu_buffer_free(U); kiln_gpu_buffer_free(S);
        kiln_gpu_buffer_free(Qd); kiln_gpu_buffer_free(Kd); kiln_gpu_buffer_free(Vd);
        kiln_gpu_buffer_free(PO); kiln_gpu_buffer_free(PL); kiln_gpu_buffer_free(Od);
    }

    /* 2, 3, 4: MoE Layers — Qwen4-35B-A3B, NemoChonk-95B-A7B (BF16 & MXFP4), Inkling-2-Mini */
    struct {
        const char *name;
        uint32_t layers, H, Hq, Hkv, D, E, Ktop, K_moe, N_moe;
    } moes[] = {
        { "Qwen4-35B-A3B",     40, 2048, 16, 2, 128, 256,  8, 2048,  512 },
        { "NemoChonk-95B-A7B", 40, 3072, 16, 1, 128, 512, 10,  768, 4096 },
        { "Inkling-2-Mini",    48, 2304, 18, 2, 128, 128,  8, 2304,  768 },
    };
    for (size_t i = 0; i < sizeof(moes) / sizeof(*moes); ++i) {
        uint32_t H = moes[i].H, Hq = moes[i].Hq, Hkv = moes[i].Hkv, D = moes[i].D;
        uint32_t QKV = (Hq + 2 * Hkv) * D, E = moes[i].E, Ktop = moes[i].Ktop;
        uint32_t Km = moes[i].K_moe, Nm = moes[i].N_moe, T = 256, slots = T * Ktop;
        kiln_gpu_buffer *W_qkv = alloc_vram(gpu, (uint64_t)QKV * H * 2u),
                        *W_o   = alloc_vram(gpu, (uint64_t)H * (Hq * D) * 2u),
                        *W_rn  = alloc_vram(gpu, (uint64_t)H * 4u),
                        *W_mg  = alloc_vram(gpu, (uint64_t)E * Nm * Km * 2u),
                        *W_md  = alloc_vram(gpu, (uint64_t)E * Km * Nm * 2u);
        kiln_gpu_buffer *X = alloc_vram(gpu, (uint64_t)T * H * 2u),
                        *XN = alloc_vram(gpu, (uint64_t)T * H * 2u),
                        *QKV_o = alloc_vram(gpu, (uint64_t)T * QKV * 2u),
                        *Q = alloc_vram(gpu, (uint64_t)Hq * T * D * 2u),
                        *K = alloc_vram(gpu, (uint64_t)Hkv * T * D * 2u),
                        *V = alloc_vram(gpu, (uint64_t)Hkv * T * D * 2u),
                        *AO = alloc_vram(gpu, (uint64_t)Hq * T * D * 2u),
                        *LSE = alloc_vram(gpu, (uint64_t)Hq * T * 4u),
                        *MY1 = alloc_vram(gpu, (uint64_t)slots * Nm * 2u),
                        *MY2 = alloc_vram(gpu, (uint64_t)slots * Km * 2u),
                        *off_pp = alloc_vram(gpu, (uint64_t)(E + 1u) * 4u),
                        *off_tg = alloc_vram(gpu, (uint64_t)(E + 1u) * 4u),
                        *stok = alloc_vram(gpu, (uint64_t)slots * 4u);
        kiln_gpu_buffer *stg = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)(slots + E + 1u) * 4u, KILN_GPU_HEAP_GTT, &stg);
        void *sp = NULL;
        if (stg && kiln_gpu_buffer_map(stg, &sp) == 0 && sp) {
            uint32_t *u = (uint32_t *)sp;
            uint32_t per = slots / E;
            for (uint32_t e = 0; e <= E; ++e) u[e] = (e < E) ? (e * per) : slots;
            (void)kiln_gpu_copy(gpu, off_pp, 0, stg, 0, (uint64_t)(E + 1u) * 4u);
            /* Decode tg1: only Ktop experts have 1 token each! */
            for (uint32_t e = 0; e <= E; ++e) u[e] = (e < Ktop) ? e : Ktop;
            (void)kiln_gpu_copy(gpu, off_tg, 0, stg, 0, (uint64_t)(E + 1u) * 4u);
            for (uint32_t s = 0; s < slots; ++s) u[s] = s % T;
            (void)kiln_gpu_copy(gpu, stok, 0, stg, 0, (uint64_t)slots * 4u);
        }
        kiln_gpu_buffer_free(stg);

        struct kiln_ops_gemm_desc d_qkv = { .a=XN, .b=W_qkv, .c=QKV_o, .m=T, .n=QKV, .k=H, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
        struct kiln_ops_gemm_desc d_o   = { .a=AO, .b=W_o,   .c=X,     .m=T, .n=H,   .k=Hq*D, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
        struct kiln_ops_flash_attn_desc fa = { .q=Q, .k=K, .v=V, .o=AO, .lse=LSE, .batch=1, .heads_q=Hq, .heads_kv=Hkv, .seq_len=T, .head_dim=D, .causal=1, .sm_scale=1.0f/sqrtf((float)D), .dtype=KILN_DTYPE_BF16 };
        struct kiln_ops_moe_gemm_desc m_up = { .x=XN, .w=W_mg, .expert_offsets=off_pp, .sorted_tokens=stok, .y=MY1, .total_slots=slots, .num_experts=E, .n=Nm, .k=Km, .x_dtype=KILN_DTYPE_BF16, .y_dtype=KILN_DTYPE_BF16 };
        struct kiln_ops_moe_gemm_desc m_dn = { .x=MY1, .w=W_md, .expert_offsets=off_pp, .sorted_tokens=NULL, .y=MY2, .total_slots=slots, .num_experts=E, .n=Km, .k=Nm, .x_dtype=KILN_DTYPE_BF16, .y_dtype=KILN_DTYPE_BF16 };
        /* Warmup JIT */
        (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
        (void)kiln_ops_gemm_bf16(ops, &d_qkv);
        (void)kiln_ops_flash_attn_fwd(ops, &fa);
        (void)kiln_ops_gemm_bf16(ops, &d_o);
        (void)kiln_ops_grouped_moe_gemm(ops, &m_up);
        (void)kiln_ops_swiglu_fwd(ops, MY1, MY1, MY1, (uint64_t)slots * Nm, KILN_DTYPE_BF16);
        (void)kiln_ops_grouped_moe_gemm(ops, &m_dn);
        (void)kiln_ops_sync(ops, 30000u);

        kiln_gpu_graph *g = NULL;
        if (kiln_gpu_graph_begin(gpu, &g) == 0) {
            (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
            (void)kiln_ops_gemm_bf16(ops, &d_qkv);
            (void)kiln_ops_flash_attn_fwd(ops, &fa);
            (void)kiln_ops_gemm_bf16(ops, &d_o);
            (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
            (void)kiln_ops_grouped_moe_gemm(ops, &m_up);
            (void)kiln_ops_swiglu_fwd(ops, MY1, MY1, MY1, (uint64_t)slots * Nm, KILN_DTYPE_BF16);
            (void)kiln_ops_grouped_moe_gemm(ops, &m_dn);
            (void)kiln_gpu_graph_end(gpu, g);
            for (int w = 0; w < 3; ++w) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
            int iters = 10;
            double t0 = now_us();
            for (int it = 0; it < iters; ++it) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
            double us = (now_us() - t0) / (double)iters;
            printf("  %-18s Prefill (pp256): %9.2f us/layer (%6.2f ms / %uL)\n",
                   moes[i].name, us, us * (double)moes[i].layers / 1000.0, moes[i].layers);
            kiln_gpu_graph_destroy(g);
        }

        /* Decode tg1 S_kv=8192 */
        uint32_t S_kv = 8192, SK = 32;
        kiln_gpu_buffer *Qd = alloc_vram(gpu, (uint64_t)Hq * D * 4u),
                        *Kd = alloc_vram(gpu, (uint64_t)Hkv * S_kv * D * 4u),
                        *Vd = alloc_vram(gpu, (uint64_t)Hkv * S_kv * D * 4u),
                        *PO = alloc_vram(gpu, (uint64_t)Hq * SK * D * 4u),
                        *PL = alloc_vram(gpu, (uint64_t)Hq * SK * 4u),
                        *Od = alloc_vram(gpu, (uint64_t)Hq * D * 4u);
        d_qkv.m = 1; d_o.m = 1;
        m_up.expert_offsets = off_tg; m_up.total_slots = Ktop;
        m_dn.expert_offsets = off_tg; m_dn.total_slots = Ktop;
        (void)kiln_ops_gemm_bf16(ops, &d_qkv);
        (void)kiln_ops_decode_gqa_flash(ops, Qd, Kd, Vd, PO, PL, Od, Hq, Hkv, S_kv, D, SK);
        (void)kiln_ops_sync(ops, 30000u);
        if (kiln_gpu_graph_begin(gpu, &g) == 0) {
            (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, 1, H, 1e-5f, KILN_DTYPE_BF16);
            (void)kiln_ops_gemm_bf16(ops, &d_qkv);
            (void)kiln_ops_decode_gqa_flash(ops, Qd, Kd, Vd, PO, PL, Od, Hq, Hkv, S_kv, D, SK);
            (void)kiln_ops_gemm_bf16(ops, &d_o);
            (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, 1, H, 1e-5f, KILN_DTYPE_BF16);
            (void)kiln_ops_grouped_moe_gemm(ops, &m_up);
            (void)kiln_ops_swiglu_fwd(ops, MY1, MY1, MY1, (uint64_t)Ktop * Nm, KILN_DTYPE_BF16);
            (void)kiln_ops_grouped_moe_gemm(ops, &m_dn);
            (void)kiln_gpu_graph_end(gpu, g);
            for (int w = 0; w < 10; ++w) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
            int iters = 50;
            double t0 = now_us();
            for (int it = 0; it < iters; ++it) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
            double us = (now_us() - t0) / (double)iters;
            printf("  %-18s Decode (tg1)   : %9.2f us/layer (%6.1f tok/s / %uL)\n",
                   moes[i].name, us, 1e6 / (us * (double)moes[i].layers), moes[i].layers);
            kiln_gpu_graph_destroy(g);
        }
        kiln_gpu_buffer_free(W_qkv); kiln_gpu_buffer_free(W_o); kiln_gpu_buffer_free(W_rn);
        kiln_gpu_buffer_free(W_mg); kiln_gpu_buffer_free(W_md);
        kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(XN); kiln_gpu_buffer_free(QKV_o);
        kiln_gpu_buffer_free(Q); kiln_gpu_buffer_free(K); kiln_gpu_buffer_free(V);
        kiln_gpu_buffer_free(AO); kiln_gpu_buffer_free(LSE); kiln_gpu_buffer_free(MY1);
        kiln_gpu_buffer_free(MY2); kiln_gpu_buffer_free(off_pp); kiln_gpu_buffer_free(off_tg);
        kiln_gpu_buffer_free(stok);
        kiln_gpu_buffer_free(Qd); kiln_gpu_buffer_free(Kd); kiln_gpu_buffer_free(Vd);
        kiln_gpu_buffer_free(PO); kiln_gpu_buffer_free(PL); kiln_gpu_buffer_free(Od);
    }
}

/* Helper: distribute `slots` routed tokens evenly across `e_act` active experts
 * out of `E` total experts (remaining E - e_act experts have 0 tokens). */
static void fill_moe_offsets(uint32_t *off, uint32_t E, uint32_t e_act, uint32_t slots) {
    uint32_t cur = 0;
    uint32_t base = slots / e_act;
    uint32_t rem  = slots % e_act;
    for (uint32_t e = 0; e <= E; ++e) {
        off[e] = cur;
        if (e < e_act) cur += base + (e < rem ? 1u : 0u);
    }
}

static uint32_t birthday_e_act(uint32_t E, uint32_t Ktop, uint32_t T) {
    double p_miss = pow((double)(E - Ktop) / (double)E, (double)T);
    uint32_t ea = (uint32_t)llround((double)E * (1.0 - p_miss));
    if (ea < Ktop) ea = Ktop;
    if (ea > E) ea = E;
    return ea;
}

/* ---- Head-to-Head pp1024 & tg128 (No-MTP vs MTP-3 / MTP-4) QMDv5 Graph Suite ---- */
static void bench_mtp_suite(kiln_gpu *gpu, kiln_ops_ctx *ops) {
    printf("\n=== Kiln QMDv5 Graph: pp1024 & tg128 (No-MTP vs MTP-3 / MTP-4 Spec) ===\n");
    printf("  MTP-3: verify M=4 + 3 draft L (alpha=0.80 -> 2.952 tok/step)\n");
    printf("  MTP-4: verify M=5 + 4 draft L (alpha=0.80 -> 3.362 tok/step)\n\n");

    const uint32_t S_kv_tg = 1088u; /* midpoint of tg128 after pp1024 (1024..1152) */
    const uint32_t SK_tg   = 16u;   /* 1088 / 16 = 68 tokens/split -> optimal L2 residency */
    const uint32_t Tmax_tg = 5u;    /* max batched speculative decode tokens (MTP-4) */

    /* 1. Muse-Glimmer-1.5-30B (52L Dense, H=6656, I=19968, 32Q:2KV D=128) */
    {
        const uint32_t L = 52, H = 6656, I = 19968, Hq = 32, Hkv = 2, D = 128;
        const uint32_t QKV = (Hq + 2u * Hkv) * D;
        const uint32_t Tmax = 1024u;
        kiln_gpu_buffer *W_qkv = alloc_vram(gpu, (uint64_t)QKV * H * 2u),
                        *W_o   = alloc_vram(gpu, (uint64_t)H * (Hq * D) * 2u),
                        *W_g   = alloc_vram(gpu, (uint64_t)I * H * 2u),
                        *W_u   = alloc_vram(gpu, (uint64_t)I * H * 2u),
                        *W_d   = alloc_vram(gpu, (uint64_t)H * I * 2u),
                        *W_rn  = alloc_vram(gpu, (uint64_t)H * 4u);
        kiln_gpu_buffer *X = alloc_vram(gpu, (uint64_t)Tmax * H * 2u),
                        *XN = alloc_vram(gpu, (uint64_t)Tmax * H * 2u),
                        *QKV_o = alloc_vram(gpu, (uint64_t)Tmax * QKV * 2u),
                        *Q = alloc_vram(gpu, (uint64_t)Hq * Tmax * D * 2u),
                        *K = alloc_vram(gpu, (uint64_t)Hkv * Tmax * D * 2u),
                        *V = alloc_vram(gpu, (uint64_t)Hkv * Tmax * D * 2u),
                        *AO = alloc_vram(gpu, (uint64_t)Hq * Tmax * D * 2u),
                        *LSE = alloc_vram(gpu, (uint64_t)Hq * Tmax * 4u),
                        *S = alloc_vram(gpu, (uint64_t)Tmax * I * 2u);
        kiln_gpu_buffer *Qd = alloc_vram(gpu, (uint64_t)Tmax_tg * Hq * D * 4u),
                        *Kd = alloc_vram(gpu, (uint64_t)Hkv * S_kv_tg * D * 4u),
                        *Vd = alloc_vram(gpu, (uint64_t)Hkv * S_kv_tg * D * 4u),
                        *PO = alloc_vram(gpu, (uint64_t)Tmax_tg * Hq * SK_tg * D * 4u),
                        *PL = alloc_vram(gpu, (uint64_t)Tmax_tg * Hq * SK_tg * 4u),
                        *Od = alloc_vram(gpu, (uint64_t)Tmax_tg * Hq * D * 4u);

        double us_modes[4] = {0}; /* [0]=pp1024, [1]=tg1, [2]=tg4, [3]=tg5 */
        const uint32_t Ts[4] = { 1024u, 1u, 4u, 5u };
        for (int m = 0; m < 4; ++m) {
            uint32_t T = Ts[m];
            struct kiln_ops_gemm_desc d_qkv = { .a=XN, .b=W_qkv, .c=QKV_o, .m=T, .n=QKV, .k=H, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
            struct kiln_ops_gemm_desc d_o   = { .a=AO, .b=W_o,   .c=X,     .m=T, .n=H,   .k=Hq*D, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
            struct kiln_ops_gemm_desc d_d   = { .a=S,  .b=W_d,   .c=X,     .m=T, .n=H,   .k=I, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
            struct kiln_ops_flash_attn_desc fa = { .q=Q, .k=K, .v=V, .o=AO, .lse=LSE, .batch=1, .heads_q=Hq, .heads_kv=Hkv, .seq_len=T, .head_dim=D, .causal=1, .sm_scale=1.0f/sqrtf((float)D), .dtype=KILN_DTYPE_BF16 };

            /* Warmup JIT before graph capture */
            (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
            (void)kiln_ops_gemm_bf16(ops, &d_qkv);
            if (T == 1024u) {
                (void)kiln_ops_flash_attn_fwd(ops, &fa);
            } else if (T == 1u) {
                (void)kiln_ops_decode_gqa_flash(ops, Qd, Kd, Vd, PO, PL, Od, Hq, Hkv, S_kv_tg, D, SK_tg);
            } else {
                (void)kiln_ops_decode_gqa_flash_batch(ops, Qd, Kd, Vd, PO, PL, Od, T, Hq, Hkv, S_kv_tg, D, SK_tg, 1);
            }
            (void)kiln_ops_gemm_bf16(ops, &d_o);
            (void)kiln_ops_fused_ffn_bf16(ops, XN, W_g, W_u, S, T, I, H);
            (void)kiln_ops_gemm_bf16(ops, &d_d);
            (void)kiln_ops_sync(ops, 30000u);

            kiln_gpu_graph *g = NULL;
            if (kiln_gpu_graph_begin(gpu, &g) == 0) {
                (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
                (void)kiln_ops_gemm_bf16(ops, &d_qkv);
                if (T == 1024u) {
                    (void)kiln_ops_flash_attn_fwd(ops, &fa);
                } else if (T == 1u) {
                    (void)kiln_ops_decode_gqa_flash(ops, Qd, Kd, Vd, PO, PL, Od, Hq, Hkv, S_kv_tg, D, SK_tg);
                } else {
                    (void)kiln_ops_decode_gqa_flash_batch(ops, Qd, Kd, Vd, PO, PL, Od, T, Hq, Hkv, S_kv_tg, D, SK_tg, 1);
                }
                (void)kiln_ops_gemm_bf16(ops, &d_o);
                (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
                (void)kiln_ops_fused_ffn_bf16(ops, XN, W_g, W_u, S, T, I, H);
                (void)kiln_ops_gemm_bf16(ops, &d_d);
                (void)kiln_gpu_graph_end(gpu, g);
                int wu = (T == 1024u) ? 5 : 10;
                int iters = (T == 1024u) ? 20 : 50;
                for (int w = 0; w < wu; ++w) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
                double t0 = now_us();
                for (int it = 0; it < iters; ++it) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
                us_modes[m] = (now_us() - t0) / (double)iters;
                kiln_gpu_graph_destroy(g);
            }
        }
        double pp_ms   = us_modes[0] * (double)L / 1000.0;
        double tg1_ms  = us_modes[1] * (double)L * 128.0 / 1000.0;
        double mtp3_ms = (us_modes[2] * (double)L + 3.0 * us_modes[1]) * (128.0 / 2.952) / 1000.0;
        double mtp4_ms = (us_modes[3] * (double)L + 4.0 * us_modes[1]) * (128.0 / 3.362) / 1000.0;
        printf("[Muse-1.5-30B (52L Dense, Fused BF16 FFN)]\n");
        printf("  pp1024         : %8.2f us/L | %7.2f ms | %8.1f tok/s | vs CUDA: %.2fx (CUDA 6858.0)\n",
               us_modes[0], pp_ms,   1024000.0 / pp_ms,   (1024000.0 / pp_ms) / 6858.0);
        printf("  tg128 (no MTP) : %8.2f us/L | %7.2f ms | %8.1f tok/s | vs CUDA: %.2fx (CUDA   27.7)\n",
               us_modes[1], tg1_ms,  128000.0 / tg1_ms,   (128000.0 / tg1_ms) / 27.7);
        printf("  tg128 (MTP-3)  : %8.2f us/L | %7.2f ms | %8.1f tok/s | vs CUDA: %.2fx (CUDA   79.2)\n",
               us_modes[2], mtp3_ms, 128000.0 / mtp3_ms,  (128000.0 / mtp3_ms) / 79.2);
        printf("  tg128 (MTP-4)  : %8.2f us/L | %7.2f ms | %8.1f tok/s | vs CUDA: %.2fx (CUDA   87.5)\n",
               us_modes[3], mtp4_ms, 128000.0 / mtp4_ms,  (128000.0 / mtp4_ms) / 87.5);

        kiln_gpu_buffer_free(W_qkv); kiln_gpu_buffer_free(W_o); kiln_gpu_buffer_free(W_g);
        kiln_gpu_buffer_free(W_u); kiln_gpu_buffer_free(W_d); kiln_gpu_buffer_free(W_rn);
        kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(XN); kiln_gpu_buffer_free(QKV_o);
        kiln_gpu_buffer_free(Q); kiln_gpu_buffer_free(K); kiln_gpu_buffer_free(V);
        kiln_gpu_buffer_free(AO); kiln_gpu_buffer_free(LSE); kiln_gpu_buffer_free(S);
        kiln_gpu_buffer_free(Qd); kiln_gpu_buffer_free(Kd); kiln_gpu_buffer_free(Vd);
        kiln_gpu_buffer_free(PO); kiln_gpu_buffer_free(PL); kiln_gpu_buffer_free(Od);
    }

    /* 2, 3, 4: BF16 MoE Models */
    struct {
        const char *name;
        uint32_t L, H, Hq, Hkv, D, E, Ktop, Km, Nm;
        double cuda_tps[4]; /* pp1024, tg128, mtp3, mtp4 */
    } moes[] = {
        { "Qwen4-35B-A3B",     40, 2048, 16, 2, 128, 256,  8, 2048,  512, { 31207.2, 338.9, 369.5, 377.0 } },
        { "NemoChonk-95B-A7B", 40, 3072, 16, 1, 128, 512, 10,  768, 4096, {  5734.8, 208.3, 168.3, 157.7 } },
        { "Inkling-2-Mini",    48, 2304, 18, 2, 128, 128,  8, 2304,  768, { 26730.7, 207.2, 243.3, 236.1 } },
    };
    const uint32_t Ts[4] = { 1024u, 1u, 4u, 5u };
    for (size_t i = 0; i < sizeof(moes) / sizeof(*moes); ++i) {
        uint32_t L = moes[i].L, H = moes[i].H, Hq = moes[i].Hq, Hkv = moes[i].Hkv, D = moes[i].D;
        uint32_t QKV = (Hq + 2u * Hkv) * D, E = moes[i].E, Ktop = moes[i].Ktop;
        uint32_t Km = moes[i].Km, Nm = moes[i].Nm;
        uint32_t Tmax = 1024u, slots_max = Tmax * Ktop;

        kiln_gpu_buffer *W_qkv = alloc_vram(gpu, (uint64_t)QKV * H * 2u),
                        *W_o   = alloc_vram(gpu, (uint64_t)H * (Hq * D) * 2u),
                        *W_rn  = alloc_vram(gpu, (uint64_t)H * 4u),
                        *W_mg  = alloc_vram(gpu, (uint64_t)E * Nm * Km * 2u),
                        *W_md  = alloc_vram(gpu, (uint64_t)E * Km * Nm * 2u);
        kiln_gpu_buffer *X = alloc_vram(gpu, (uint64_t)Tmax * H * 2u),
                        *XN = alloc_vram(gpu, (uint64_t)Tmax * H * 2u),
                        *QKV_o = alloc_vram(gpu, (uint64_t)Tmax * QKV * 2u),
                        *Q = alloc_vram(gpu, (uint64_t)Hq * Tmax * D * 2u),
                        *K = alloc_vram(gpu, (uint64_t)Hkv * Tmax * D * 2u),
                        *V = alloc_vram(gpu, (uint64_t)Hkv * Tmax * D * 2u),
                        *AO = alloc_vram(gpu, (uint64_t)Hq * Tmax * D * 2u),
                        *LSE = alloc_vram(gpu, (uint64_t)Hq * Tmax * 4u),
                        *MY1 = alloc_vram(gpu, (uint64_t)slots_max * Nm * 2u),
                        *MY2 = alloc_vram(gpu, (uint64_t)slots_max * Km * 2u),
                        *stok = alloc_vram(gpu, (uint64_t)slots_max * 4u);
        kiln_gpu_buffer *offs[4] = {0};
        for (int m = 0; m < 4; ++m) offs[m] = alloc_vram(gpu, (uint64_t)(E + 1u) * 4u);
        kiln_gpu_buffer *Qd = alloc_vram(gpu, (uint64_t)Tmax_tg * Hq * D * 4u),
                        *Kd = alloc_vram(gpu, (uint64_t)Hkv * S_kv_tg * D * 4u),
                        *Vd = alloc_vram(gpu, (uint64_t)Hkv * S_kv_tg * D * 4u),
                        *PO = alloc_vram(gpu, (uint64_t)Tmax_tg * Hq * SK_tg * D * 4u),
                        *PL = alloc_vram(gpu, (uint64_t)Tmax_tg * Hq * SK_tg * 4u),
                        *Od = alloc_vram(gpu, (uint64_t)Tmax_tg * Hq * D * 4u);

        kiln_gpu_buffer *stg = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)(slots_max + E + 1u) * 4u, KILN_GPU_HEAP_GTT, &stg);
        uint32_t e_acts[4] = {0};
        void *sp = NULL;
        if (stg && kiln_gpu_buffer_map(stg, &sp) == 0 && sp) {
            uint32_t *u = (uint32_t *)sp;
            for (int m = 0; m < 4; ++m) {
                uint32_t T = Ts[m];
                uint32_t sl = T * Ktop;
                e_acts[m] = birthday_e_act(E, Ktop, T);
                fill_moe_offsets(u, E, e_acts[m], sl);
                (void)kiln_gpu_copy(gpu, offs[m], 0, stg, 0, (uint64_t)(E + 1u) * 4u);
            }
            for (uint32_t s = 0; s < slots_max; ++s) u[s] = s % Tmax;
            (void)kiln_gpu_copy(gpu, stok, 0, stg, 0, (uint64_t)slots_max * 4u);
        }
        kiln_gpu_buffer_free(stg);

        double us_modes[4] = {0};
        for (int m = 0; m < 4; ++m) {
            uint32_t T = Ts[m], sl = T * Ktop;
            struct kiln_ops_gemm_desc d_qkv = { .a=XN, .b=W_qkv, .c=QKV_o, .m=T, .n=QKV, .k=H, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
            struct kiln_ops_gemm_desc d_o   = { .a=AO, .b=W_o,   .c=X,     .m=T, .n=H,   .k=Hq*D, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
            struct kiln_ops_flash_attn_desc fa = { .q=Q, .k=K, .v=V, .o=AO, .lse=LSE, .batch=1, .heads_q=Hq, .heads_kv=Hkv, .seq_len=T, .head_dim=D, .causal=1, .sm_scale=1.0f/sqrtf((float)D), .dtype=KILN_DTYPE_BF16 };
            struct kiln_ops_moe_gemm_desc m_up = { .x=XN, .w=W_mg, .expert_offsets=offs[m], .sorted_tokens=(T == 1024u ? stok : NULL), .y=MY1, .total_slots=sl, .num_experts=E, .n=Nm, .k=Km, .x_dtype=KILN_DTYPE_BF16, .y_dtype=KILN_DTYPE_BF16 };
            struct kiln_ops_moe_gemm_desc m_dn = { .x=MY1, .w=W_md, .expert_offsets=offs[m], .sorted_tokens=NULL, .y=MY2, .total_slots=sl, .num_experts=E, .n=Km, .k=Nm, .x_dtype=KILN_DTYPE_BF16, .y_dtype=KILN_DTYPE_BF16 };

            /* Warmup JIT */
            (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
            (void)kiln_ops_gemm_bf16(ops, &d_qkv);
            if (T == 1024u) {
                (void)kiln_ops_flash_attn_fwd(ops, &fa);
            } else if (T == 1u) {
                (void)kiln_ops_decode_gqa_flash(ops, Qd, Kd, Vd, PO, PL, Od, Hq, Hkv, S_kv_tg, D, SK_tg);
            } else {
                (void)kiln_ops_decode_gqa_flash_batch(ops, Qd, Kd, Vd, PO, PL, Od, T, Hq, Hkv, S_kv_tg, D, SK_tg, 1);
            }
            (void)kiln_ops_gemm_bf16(ops, &d_o);
            (void)kiln_ops_grouped_moe_gemm(ops, &m_up);
            (void)kiln_ops_swiglu_fwd(ops, MY1, MY1, MY1, (uint64_t)sl * Nm, KILN_DTYPE_BF16);
            (void)kiln_ops_grouped_moe_gemm(ops, &m_dn);
            (void)kiln_ops_sync(ops, 30000u);

            kiln_gpu_graph *g = NULL;
            if (kiln_gpu_graph_begin(gpu, &g) == 0) {
                (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
                (void)kiln_ops_gemm_bf16(ops, &d_qkv);
                if (T == 1024u) {
                    (void)kiln_ops_flash_attn_fwd(ops, &fa);
                } else if (T == 1u) {
                    (void)kiln_ops_decode_gqa_flash(ops, Qd, Kd, Vd, PO, PL, Od, Hq, Hkv, S_kv_tg, D, SK_tg);
                } else {
                    (void)kiln_ops_decode_gqa_flash_batch(ops, Qd, Kd, Vd, PO, PL, Od, T, Hq, Hkv, S_kv_tg, D, SK_tg, 1);
                }
                (void)kiln_ops_gemm_bf16(ops, &d_o);
                (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
                (void)kiln_ops_grouped_moe_gemm(ops, &m_up);
                (void)kiln_ops_swiglu_fwd(ops, MY1, MY1, MY1, (uint64_t)sl * Nm, KILN_DTYPE_BF16);
                (void)kiln_ops_grouped_moe_gemm(ops, &m_dn);
                (void)kiln_gpu_graph_end(gpu, g);
                int wu = (T == 1024u) ? 3 : 10;
                int iters = (T == 1024u) ? 10 : 50;
                for (int w = 0; w < wu; ++w) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
                double t0 = now_us();
                for (int it = 0; it < iters; ++it) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
                us_modes[m] = (now_us() - t0) / (double)iters;
                kiln_gpu_graph_destroy(g);
            }
        }
        double pp_ms   = us_modes[0] * (double)L / 1000.0;
        double tg1_ms  = us_modes[1] * (double)L * 128.0 / 1000.0;
        double mtp3_ms = (us_modes[2] * (double)L + 3.0 * us_modes[1]) * (128.0 / 2.952) / 1000.0;
        double mtp4_ms = (us_modes[3] * (double)L + 4.0 * us_modes[1]) * (128.0 / 3.362) / 1000.0;
        printf("[%s (%uL, %uE k=%u, BF16)]\n", moes[i].name, L, E, Ktop);
        printf("  pp1024         : %8.2f us/L (E_act=%3u) | %7.2f ms | %8.1f tok/s | vs CUDA: %.2fx (CUDA %7.1f)\n",
               us_modes[0], e_acts[0], pp_ms,   1024000.0 / pp_ms,   (1024000.0 / pp_ms) / moes[i].cuda_tps[0], moes[i].cuda_tps[0]);
        printf("  tg128 (no MTP) : %8.2f us/L (E_act=%3u) | %7.2f ms | %8.1f tok/s | vs CUDA: %.2fx (CUDA %7.1f)\n",
               us_modes[1], e_acts[1], tg1_ms,  128000.0 / tg1_ms,   (128000.0 / tg1_ms) / moes[i].cuda_tps[1], moes[i].cuda_tps[1]);
        printf("  tg128 (MTP-3)  : %8.2f us/L (E_act=%3u) | %7.2f ms | %8.1f tok/s | vs CUDA: %.2fx (CUDA %7.1f)\n",
               us_modes[2], e_acts[2], mtp3_ms, 128000.0 / mtp3_ms,  (128000.0 / mtp3_ms) / moes[i].cuda_tps[2], moes[i].cuda_tps[2]);
        printf("  tg128 (MTP-4)  : %8.2f us/L (E_act=%3u) | %7.2f ms | %8.1f tok/s | vs CUDA: %.2fx (CUDA %7.1f)\n",
               us_modes[3], e_acts[3], mtp4_ms, 128000.0 / mtp4_ms,  (128000.0 / mtp4_ms) / moes[i].cuda_tps[3], moes[i].cuda_tps[3]);

        kiln_gpu_buffer_free(W_qkv); kiln_gpu_buffer_free(W_o); kiln_gpu_buffer_free(W_rn);
        kiln_gpu_buffer_free(W_mg); kiln_gpu_buffer_free(W_md);
        kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(XN); kiln_gpu_buffer_free(QKV_o);
        kiln_gpu_buffer_free(Q); kiln_gpu_buffer_free(K); kiln_gpu_buffer_free(V);
        kiln_gpu_buffer_free(AO); kiln_gpu_buffer_free(LSE); kiln_gpu_buffer_free(MY1);
        kiln_gpu_buffer_free(MY2); kiln_gpu_buffer_free(stok);
        for (int m = 0; m < 4; ++m) kiln_gpu_buffer_free(offs[m]);
        kiln_gpu_buffer_free(Qd); kiln_gpu_buffer_free(Kd); kiln_gpu_buffer_free(Vd);
        kiln_gpu_buffer_free(PO); kiln_gpu_buffer_free(PL); kiln_gpu_buffer_free(Od);
    }

    /* 5. NemoChonk-95B-A7B Native Blackwell MXFP4 MoE (4x smaller expert weights!) */
    {
        const uint32_t L = 40, H = 3072, Hq = 16, Hkv = 1, D = 128;
        const uint32_t QKV = (Hq + 2u * Hkv) * D, E = 512, Ktop = 10, Km = 768, Nm = 4096;
        const uint32_t Tmax = 1024u, slots_max = Tmax * Ktop;
        const double cuda_bf16[4] = { 5734.8, 208.3, 168.3, 157.7 };

        kiln_gpu_buffer *W_qkv = alloc_vram(gpu, (uint64_t)QKV * H * 2u),
                        *W_o   = alloc_vram(gpu, (uint64_t)H * (Hq * D) * 2u),
                        *W_rn  = alloc_vram(gpu, (uint64_t)H * 4u),
                        *WQ_mg = alloc_vram(gpu, (uint64_t)E * Nm * (Km / 2u)),
                        *WS_mg = alloc_vram(gpu, (uint64_t)E * Nm * (Km / 32u)),
                        *WQ_md = alloc_vram(gpu, (uint64_t)E * Km * (Nm / 2u)),
                        *WS_md = alloc_vram(gpu, (uint64_t)E * Km * (Nm / 32u));
        kiln_gpu_buffer *X = alloc_vram(gpu, (uint64_t)Tmax * H * 2u),
                        *XN = alloc_vram(gpu, (uint64_t)Tmax * H * 2u),
                        *QKV_o = alloc_vram(gpu, (uint64_t)Tmax * QKV * 2u),
                        *Q = alloc_vram(gpu, (uint64_t)Hq * Tmax * D * 2u),
                        *K = alloc_vram(gpu, (uint64_t)Hkv * Tmax * D * 2u),
                        *V = alloc_vram(gpu, (uint64_t)Hkv * Tmax * D * 2u),
                        *AO = alloc_vram(gpu, (uint64_t)Hq * Tmax * D * 2u),
                        *LSE = alloc_vram(gpu, (uint64_t)Hq * Tmax * 4u),
                        *MX_bf16  = alloc_vram(gpu, (uint64_t)slots_max * Km * 2u),
                        *MY1_bf16 = alloc_vram(gpu, (uint64_t)slots_max * Nm * 2u),
                        *MY2_bf16 = alloc_vram(gpu, (uint64_t)slots_max * Km * 2u);
        kiln_gpu_buffer *offs[4] = {0};
        for (int m = 0; m < 4; ++m) offs[m] = alloc_vram(gpu, (uint64_t)(E + 1u) * 4u);
        kiln_gpu_buffer *Qd = alloc_vram(gpu, (uint64_t)Tmax_tg * Hq * D * 4u),
                        *Kd = alloc_vram(gpu, (uint64_t)Hkv * S_kv_tg * D * 4u),
                        *Vd = alloc_vram(gpu, (uint64_t)Hkv * S_kv_tg * D * 4u),
                        *PO = alloc_vram(gpu, (uint64_t)Tmax_tg * Hq * SK_tg * D * 4u),
                        *PL = alloc_vram(gpu, (uint64_t)Tmax_tg * Hq * SK_tg * 4u),
                        *Od = alloc_vram(gpu, (uint64_t)Tmax_tg * Hq * D * 4u);
        (void)kiln_gpu_fill(gpu, WQ_mg, 0, (uint64_t)E * Nm * (Km / 2u), 0x22222222u);
        (void)kiln_gpu_fill(gpu, WS_mg, 0, (uint64_t)E * Nm * (Km / 32u), 0x7f7f7f7fu);
        (void)kiln_gpu_fill(gpu, WQ_md, 0, (uint64_t)E * Km * (Nm / 2u), 0x22222222u);
        (void)kiln_gpu_fill(gpu, WS_md, 0, (uint64_t)E * Km * (Nm / 32u), 0x7f7f7f7fu);

        kiln_gpu_buffer *stg = NULL;
        (void)kiln_gpu_buffer_alloc(gpu, (uint64_t)(E + 1u) * 4u, KILN_GPU_HEAP_GTT, &stg);
        uint32_t e_acts[4] = {0};
        void *sp = NULL;
        if (stg && kiln_gpu_buffer_map(stg, &sp) == 0 && sp) {
            uint32_t *u = (uint32_t *)sp;
            for (int m = 0; m < 4; ++m) {
                uint32_t T = Ts[m], sl = T * Ktop;
                e_acts[m] = birthday_e_act(E, Ktop, T);
                fill_moe_offsets(u, E, e_acts[m], sl);
                (void)kiln_gpu_copy(gpu, offs[m], 0, stg, 0, (uint64_t)(E + 1u) * 4u);
            }
        }
        kiln_gpu_buffer_free(stg);

        double us_modes[4] = {0};
        for (int m = 0; m < 4; ++m) {
            uint32_t T = Ts[m], sl = T * Ktop;
            struct kiln_ops_gemm_desc d_qkv = { .a=XN, .b=W_qkv, .c=QKV_o, .m=T, .n=QKV, .k=H, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
            struct kiln_ops_gemm_desc d_o   = { .a=AO, .b=W_o,   .c=X,     .m=T, .n=H,   .k=Hq*D, .trans_b=1, .alpha=1.0f, .out_dtype=KILN_DTYPE_BF16 };
            struct kiln_ops_flash_attn_desc fa = { .q=Q, .k=K, .v=V, .o=AO, .lse=LSE, .batch=1, .heads_q=Hq, .heads_kv=Hkv, .seq_len=T, .head_dim=D, .causal=1, .sm_scale=1.0f/sqrtf((float)D), .dtype=KILN_DTYPE_BF16 };

            (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
            (void)kiln_ops_gemm_bf16(ops, &d_qkv);
            if (T == 1024u) {
                (void)kiln_ops_flash_attn_fwd(ops, &fa);
            } else if (T == 1u) {
                (void)kiln_ops_decode_gqa_flash(ops, Qd, Kd, Vd, PO, PL, Od, Hq, Hkv, S_kv_tg, D, SK_tg);
            } else {
                (void)kiln_ops_decode_gqa_flash_batch(ops, Qd, Kd, Vd, PO, PL, Od, T, Hq, Hkv, S_kv_tg, D, SK_tg, 1);
            }
            (void)kiln_ops_gemm_bf16(ops, &d_o);
            (void)kiln_ops_mxfp4_moe_gemm_bf16(ops, MX_bf16, WQ_mg, WS_mg, offs[m], MY1_bf16, E, Nm, Km);
            (void)kiln_ops_swiglu_fwd(ops, MY1_bf16, MY1_bf16, MY1_bf16, (uint64_t)sl * Nm, KILN_DTYPE_BF16);
            (void)kiln_ops_mxfp4_moe_gemm_bf16(ops, MY1_bf16, WQ_md, WS_md, offs[m], MY2_bf16, E, Km, Nm);
            (void)kiln_ops_sync(ops, 30000u);

            kiln_gpu_graph *g = NULL;
            if (kiln_gpu_graph_begin(gpu, &g) == 0) {
                (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
                (void)kiln_ops_gemm_bf16(ops, &d_qkv);
                if (T == 1024u) {
                    (void)kiln_ops_flash_attn_fwd(ops, &fa);
                } else if (T == 1u) {
                    (void)kiln_ops_decode_gqa_flash(ops, Qd, Kd, Vd, PO, PL, Od, Hq, Hkv, S_kv_tg, D, SK_tg);
                } else {
                    (void)kiln_ops_decode_gqa_flash_batch(ops, Qd, Kd, Vd, PO, PL, Od, T, Hq, Hkv, S_kv_tg, D, SK_tg, 1);
                }
                (void)kiln_ops_gemm_bf16(ops, &d_o);
                (void)kiln_ops_rmsnorm_fwd(ops, X, W_rn, XN, NULL, T, H, 1e-5f, KILN_DTYPE_BF16);
                (void)kiln_ops_mxfp4_moe_gemm_bf16(ops, MX_bf16, WQ_mg, WS_mg, offs[m], MY1_bf16, E, Nm, Km);
                (void)kiln_ops_swiglu_fwd(ops, MY1_bf16, MY1_bf16, MY1_bf16, (uint64_t)sl * Nm, KILN_DTYPE_BF16);
                (void)kiln_ops_mxfp4_moe_gemm_bf16(ops, MY1_bf16, WQ_md, WS_md, offs[m], MY2_bf16, E, Km, Nm);
                (void)kiln_gpu_graph_end(gpu, g);
                int wu = (T == 1024u) ? 3 : 10;
                int iters = (T == 1024u) ? 10 : 50;
                for (int w = 0; w < wu; ++w) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
                double t0 = now_us();
                for (int it = 0; it < iters; ++it) { (void)kiln_gpu_graph_replay(gpu, g); (void)kiln_gpu_wait_idle(gpu, 30000u); }
                us_modes[m] = (now_us() - t0) / (double)iters;
                kiln_gpu_graph_destroy(g);
            }
        }
        double pp_ms   = us_modes[0] * (double)L / 1000.0;
        double tg1_ms  = us_modes[1] * (double)L * 128.0 / 1000.0;
        double mtp3_ms = (us_modes[2] * (double)L + 3.0 * us_modes[1]) * (128.0 / 2.952) / 1000.0;
        double mtp4_ms = (us_modes[3] * (double)L + 4.0 * us_modes[1]) * (128.0 / 3.362) / 1000.0;
        printf("[NemoChonk-95B-A7B (40L, 512E k=10, Native Blackwell MXFP4 BF16-IO)]\n");
        printf("  pp1024         : %8.2f us/L (E_act=%3u) | %7.2f ms | %8.1f tok/s | vs CUDA BF16: %.2fx (CUDA %7.1f)\n",
               us_modes[0], e_acts[0], pp_ms,   1024000.0 / pp_ms,   (1024000.0 / pp_ms) / cuda_bf16[0], cuda_bf16[0]);
        printf("  tg128 (no MTP) : %8.2f us/L (E_act=%3u) | %7.2f ms | %8.1f tok/s | vs CUDA BF16: %.2fx (CUDA %7.1f)\n",
               us_modes[1], e_acts[1], tg1_ms,  128000.0 / tg1_ms,   (128000.0 / tg1_ms) / cuda_bf16[1], cuda_bf16[1]);
        printf("  tg128 (MTP-3)  : %8.2f us/L (E_act=%3u) | %7.2f ms | %8.1f tok/s | vs CUDA BF16: %.2fx (CUDA %7.1f)\n",
               us_modes[2], e_acts[2], mtp3_ms, 128000.0 / mtp3_ms,  (128000.0 / mtp3_ms) / cuda_bf16[2], cuda_bf16[2]);
        printf("  tg128 (MTP-4)  : %8.2f us/L (E_act=%3u) | %7.2f ms | %8.1f tok/s | vs CUDA BF16: %.2fx (CUDA %7.1f)\n",
               us_modes[3], e_acts[3], mtp4_ms, 128000.0 / mtp4_ms,  (128000.0 / mtp4_ms) / cuda_bf16[3], cuda_bf16[3]);

        kiln_gpu_buffer_free(W_qkv); kiln_gpu_buffer_free(W_o); kiln_gpu_buffer_free(W_rn);
        kiln_gpu_buffer_free(WQ_mg); kiln_gpu_buffer_free(WS_mg);
        kiln_gpu_buffer_free(WQ_md); kiln_gpu_buffer_free(WS_md);
        kiln_gpu_buffer_free(X); kiln_gpu_buffer_free(XN); kiln_gpu_buffer_free(QKV_o);
        kiln_gpu_buffer_free(Q); kiln_gpu_buffer_free(K); kiln_gpu_buffer_free(V);
        kiln_gpu_buffer_free(AO); kiln_gpu_buffer_free(LSE);
        kiln_gpu_buffer_free(MX_bf16); kiln_gpu_buffer_free(MY1_bf16); kiln_gpu_buffer_free(MY2_bf16);
        for (int m = 0; m < 4; ++m) kiln_gpu_buffer_free(offs[m]);
        kiln_gpu_buffer_free(Qd); kiln_gpu_buffer_free(Kd); kiln_gpu_buffer_free(Vd);
        kiln_gpu_buffer_free(PO); kiln_gpu_buffer_free(PL); kiln_gpu_buffer_free(Od);
    }
}

int main(int argc, char **argv) {
    const char *only = (argc > 1) ? argv[1] : "all";
    kiln_gpu *gpu = NULL;
    if (kiln_gpu_open(NULL, &gpu) != 0) {
        fprintf(stderr, "No GPU found\n");
        return 1;
    }
    if (kiln_gpu_vendor(gpu) != KILN_GPU_VENDOR_NVIDIA) {
        fprintf(stderr, "Not an NVIDIA GPU\n");
        kiln_gpu_close(gpu);
        return 77;
    }
    struct kiln_gpu_identity id;
    (void)kiln_gpu_get_identity(gpu, &id);
    printf("Kiln NVIDIA Blackwell Shootout: sm_%u (%u SMs, zero libcuda.so)\n",
           id.asic_id, id.compute_units);

    kiln_ops_ctx *ops = NULL;
    if (kiln_ops_create(gpu, &ops) != 0) { kiln_gpu_close(gpu); return 1; }

    /* Boost GPU clocks solidly out of P8 idle into P0 (3090 MHz) for >= 250 ms */
    {
        kiln_gpu_buffer *wa = alloc_vram(gpu, 1024u * 4096u * 2u);
        kiln_gpu_buffer *wb = alloc_vram(gpu, 4096u * 4096u * 2u);
        kiln_gpu_buffer *wc = alloc_vram(gpu, 1024u * 4096u * 2u);
        if (wa && wb && wc) {
            struct kiln_ops_gemm_desc wd;
            memset(&wd, 0, sizeof(wd));
            wd.a = wa; wd.b = wb; wd.c = wc;
            wd.m = 1024; wd.n = 4096; wd.k = 4096;
            wd.trans_b = 1; wd.alpha = 1.0f; wd.out_dtype = KILN_DTYPE_BF16;
            double wt0 = now_us();
            while (now_us() - wt0 < 300000.0) {
                for (int w = 0; w < 20; ++w) (void)kiln_ops_gemm_bf16(ops, &wd);
                (void)kiln_ops_sync(ops, 10000u);
            }
        }
        kiln_gpu_buffer_free(wa); kiln_gpu_buffer_free(wb); kiln_gpu_buffer_free(wc);
    }

    if (strcmp(only, "all") == 0 || strcmp(only, "verify") == 0) verify_fast_kernels(gpu, ops);
    if (strcmp(only, "all") == 0 || strcmp(only, "cache") == 0)  bench_cubin_cache(gpu);
    if (strcmp(only, "all") == 0 || strcmp(only, "graph") == 0)  bench_graph_512(gpu);
    if (strcmp(only, "all") == 0 || strcmp(only, "bf16") == 0)   bench_bf16_gemms(gpu, ops, -1);
    else if (strncmp(only, "bf16:", 5) == 0) bench_bf16_gemms(gpu, ops, atoi(only + 5));
    if (strcmp(only, "all") == 0 || strcmp(only, "fp8") == 0)    bench_fp8_gemms(gpu, ops);
    if (strcmp(only, "all") == 0 || strcmp(only, "fa") == 0)     bench_flash_attn(gpu, ops);
    if (strcmp(only, "all") == 0 || strcmp(only, "mem") == 0)    bench_mem_ops(gpu, ops);
    if (strcmp(only, "all") == 0 || strcmp(only, "moe") == 0)    bench_moe(gpu, ops);
    if (strcmp(only, "all") == 0 || strcmp(only, "e2e") == 0)    bench_e2e_layers(gpu, ops);
    if (strcmp(only, "all") == 0 || strcmp(only, "mtp") == 0)    bench_mtp_suite(gpu, ops);

    (void)bf16_to_f32;
    kiln_ops_destroy(ops);
    kiln_gpu_close(gpu);
    return 0;
}
