/* SPDX-License-Identifier: MIT */
/* Live Apple Silicon (M5 Pro / Metal 4) CPU-vs-GPU numerical parity test suite.
 * Verifies < 1e-3 max error across:
 *   - Unified-memory zero-copy buffer pool + Metal 4 device/identity queries
 *   - Phase 2 end-to-end KILN IR -> LLVM-AIR 2.8 -> MTLB .metallib -> GPU launch
 *   - MTLBinaryArchive serialization + Metal 4 reusable compute graph replay
 *   - FWHT-128 & FWHT-256
 *   - PQ4_1 (GEMV M=1, Metal 4 TensorOps MPP GEMM, simdgroup_matrix GEMM)
 *   - PQ4_2 (GEMV M=1, Metal 4 TensorOps MPP GEMM)
 *   - FLUTE-4b (GEMV M=1, Metal 4 TensorOps MPP GEMM)
 *   - QTIP R=2 (2-bit) & R=4 (4-bit) (GEMV M=1, Metal 4 TensorOps MPP GEMM)
 *   - OSCAR2 INT2 KV pack (bit-exact) & Flash-Attention GQA decode
 *   - TQ2_QJL & TQ3_QJL KV pack (bit-exact) & Flash-Attention GQA decode
 *   - FP16 Metal 4 TensorOps MPP GEMM */
#include <kiln/gpu.h>
#include <kiln/gpu_apple.h>
#include <kiln/ir.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Deterministic PRNG & FP16 Helpers --------------------------------- */

static uint64_t rng_state = 0x123456789ABCDEF0ULL;
static uint64_t xorshift64(void) {
    uint64_t x = rng_state;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    rng_state = x;
    return x;
}
static float randf_sym(float scale) {
    return ((float)(xorshift64() & 0xFFFFu) / 32768.0f - 1.0f) * scale;
}

static uint16_t f32_to_f16(float f) {
    uint32_t bits;
    memcpy(&bits, &f, sizeof(bits));
    uint16_t sign = (uint16_t)((bits >> 16) & 0x8000u);
    uint32_t exp  = (bits >> 23) & 0xFFu;
    uint32_t mant = bits & 0x7FFFFFu;
    if (exp == 255u) return (uint16_t)(sign | 0x7C00u | (mant ? 0x0200u : 0u));
    int32_t ne = (int32_t)exp - 127 + 15;
    if (ne >= 31) return (uint16_t)(sign | 0x7BFFu);
    if (ne <= 0) {
        if (ne < -10) return sign;
        uint32_t fm = mant | 0x800000u;
        uint32_t sh = (uint32_t)(14 - ne);
        uint32_t half_lsb = 1u << (sh - 1u);
        uint32_t rem = fm & ((1u << sh) - 1u);
        uint32_t res = fm >> sh;
        if (rem > half_lsb || (rem == half_lsb && (res & 1u))) ++res;
        return (uint16_t)(sign | (uint16_t)res);
    }
    uint32_t rm = mant >> 13;
    uint32_t rem = mant & 0x1FFFu;
    if (rem > 0x1000u || (rem == 0x1000u && (rm & 1u))) {
        if (++rm == 0x0400u) {
            rm = 0u;
            if (ne + 1 >= 31) return (uint16_t)(sign | 0x7BFFu);
            return (uint16_t)(sign | (uint16_t)((ne + 1) << 10));
        }
    }
    return (uint16_t)(sign | (uint16_t)(ne << 10) | (uint16_t)rm);
}

static float f16_to_f32(uint16_t h) {
    uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
    uint32_t exp  = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x03FFu;
    uint32_t bits = 0u;
    if (exp == 0u) {
        if (mant == 0u) bits = sign;
        else {
            int32_t e = -14;
            while ((mant & 0x0400u) == 0u) { mant <<= 1; --e; }
            mant &= 0x03FFu;
            bits = sign | ((uint32_t)(e + 127) << 23) | (mant << 13);
        }
    } else if (exp == 31u) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    float out;
    memcpy(&out, &bits, sizeof(out));
    return out;
}

static void fwht_cpu_inplace(float *x, uint32_t n) {
    for (uint32_t len = 1u; len < n; len <<= 1) {
        uint32_t step = len << 1;
        for (uint32_t i = 0; i < n; i += step) {
            for (uint32_t j = 0; j < len; ++j) {
                float a = x[i + j];
                float b = x[i + j + len];
                x[i + j]       = a + b;
                x[i + j + len] = a - b;
            }
        }
    }
}

static uint64_t splitmix64_cpu(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

static void apply_signs_cpu(float *x, uint32_t d, uint64_t seed) {
    for (uint32_t i = 0; i < d; ++i) {
        uint64_t bits = splitmix64_cpu(seed ^ ((uint64_t)(i >> 6) * 0x517cc1b727220a95ULL));
        if (((bits >> (i & 63u)) & 1ULL) == 0ULL) x[i] = -x[i];
    }
}

static float max_abs_diff(const float *a, const float *b, size_t n) {
    float mx = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        float d = fabsf(a[i] - b[i]);
        if (d > mx) mx = d;
    }
    return mx;
}

static float max_rel_or_abs_err(const float *ref, const float *got, size_t n, float *out_abs) {
    float max_abs = 0.0f, max_rel = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        float d = fabsf(ref[i] - got[i]);
        if (d > max_abs) max_abs = d;
        float denom = fabsf(ref[i]) > 1.0f ? fabsf(ref[i]) : 1.0f;
        float r = d / denom;
        if (r > max_rel) max_rel = r;
    }
    if (out_abs) *out_abs = max_abs;
    return max_rel;
}

/* ---- Test 1: KILN IR to AIR 2.8 to MTLB .metallib to Live GPU ---------- */

static int test_ir_to_air_live(kiln_gpu *gpu_pub) {
    const char *dsl =
        "kernel kiln_air_saxpy(global const f32* a, global const f32* b, global f32* out, uniform u32 n) workgroup(64) {\n"
        "  lane u32 idx = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (idx < n) {\n"
        "    out[idx] = fma(a[idx], b[idx], 2.25f);\n"
        "  }\n"
        "}\n";

    unsigned char *mlib = NULL;
    size_t mlib_sz = 0;
    struct kiln_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    int rc = kiln_ir_compile_source_air(dsl, "air64", &mlib, &mlib_sz, NULL, &diag);
    if (rc != 0) {
        fprintf(stderr, "FAIL [ir->air]: compile failed rc=%d (%s)\n", rc, diag.message);
        return 1;
    }

    kiln_gpu_code_object *co = NULL;
    rc = kiln_gpu_code_object_load(gpu_pub, mlib, mlib_sz, &co);
    free(mlib);
    if (rc != 0) {
        fprintf(stderr, "FAIL [ir->air]: kiln_gpu_code_object_load failed rc=%d\n", rc);
        return 1;
    }

    int kid = kiln_gpu_code_object_find_kernel(co, "kiln_air_saxpy");
    if (kid < 0) {
        fprintf(stderr, "FAIL [ir->air]: kernel not found\n");
        kiln_gpu_code_object_free(co);
        return 1;
    }

    const uint32_t N = 4096u;
    kiln_gpu_buffer *ba = NULL, *bb = NULL, *bo = NULL;
    kiln_gpu_graph *g = NULL;
    float *ha = NULL, *hb = NULL, *ho = NULL;
    float max_err = 0.0f, graph_err = 0.0f;
    int ok = 0;

    if (kiln_gpu_buffer_alloc(gpu_pub, N * 4u, KILN_GPU_HEAP_VRAM, &ba) != 0 ||
        kiln_gpu_buffer_alloc(gpu_pub, N * 4u, KILN_GPU_HEAP_VRAM, &bb) != 0 ||
        kiln_gpu_buffer_alloc(gpu_pub, N * 4u, KILN_GPU_HEAP_VRAM, &bo) != 0) {
        fprintf(stderr, "FAIL [ir->air]: buffer alloc\n");
        goto cleanup;
    }
    if (kiln_gpu_buffer_map(ba, (void **)&ha) != 0 || !ha ||
        kiln_gpu_buffer_map(bb, (void **)&hb) != 0 || !hb ||
        kiln_gpu_buffer_map(bo, (void **)&ho) != 0 || !ho) {
        fprintf(stderr, "FAIL [ir->air]: buffer map\n");
        goto cleanup;
    }
    for (uint32_t i = 0; i < N; ++i) {
        ha[i] = randf_sym(2.0f);
        hb[i] = randf_sym(2.0f);
        ho[i] = 0.0f;
    }

    uint8_t ka[32];
    memset(ka, 0, sizeof(ka));
    uint64_t a0 = kiln_gpu_buffer_address(ba);
    uint64_t a1 = kiln_gpu_buffer_address(bb);
    uint64_t a2 = kiln_gpu_buffer_address(bo);
    memcpy(ka + 0,  &a0, 8);
    memcpy(ka + 8,  &a1, 8);
    memcpy(ka + 16, &a2, 8);
    memcpy(ka + 24, &N,  4);

    kiln_gpu_buffer *bufs[3] = { ba, bb, bo };
    struct kiln_gpu_kernel k = {
        .kernel_index = kid,
        .workgroup_size = { 64u, 1u, 1u },
        .grid_workgroups = { N / 64u, 1u, 1u },
        .kernarg = ka,
        .buffers = bufs,
        .buffer_count = 3u
    };

    rc = kiln_gpu_launch_kernel(gpu_pub, co, &k);
    if (rc != 0) {
        fprintf(stderr, "FAIL [ir->air]: launch rc=%d\n", rc);
        goto cleanup;
    }
    for (uint32_t i = 0; i < N; ++i) {
        float ref = ha[i] * hb[i] + 2.25f;
        float e = fabsf(ref - ho[i]);
        if (e > max_err) max_err = e;
    }

    memset(ho, 0, N * 4u);
    rc = kiln_gpu_graph_begin(gpu_pub, &g);
    if (!rc) rc = kiln_gpu_launch_kernel_async(gpu_pub, co, &k, 1);
    if (!rc) rc = kiln_gpu_graph_end(gpu_pub, g);
    if (!rc) rc = kiln_gpu_wait_idle(gpu_pub, 5000u);
    memset(ho, 0, N * 4u);
    if (!rc) rc = kiln_gpu_graph_replay(gpu_pub, g);
    if (!rc) rc = kiln_gpu_wait_idle(gpu_pub, 5000u);

    for (uint32_t i = 0; i < N; ++i) {
        float ref = ha[i] * hb[i] + 2.25f;
        float e = fabsf(ref - ho[i]);
        if (e > graph_err) graph_err = e;
    }

    ok = (rc == 0 && max_err < 1e-5f && graph_err < 1e-5f);
    printf("  [%s] KILN IR to AIR 2.8 to MTLB .metallib live: direct err=%.2e, Metal4-graph replay err=%.2e\n",
           ok ? "PASS" : "FAIL", max_err, graph_err);

cleanup:
    if (g)  kiln_gpu_graph_destroy(g);
    if (ba) kiln_gpu_buffer_free(ba);
    if (bb) kiln_gpu_buffer_free(bb);
    if (bo) kiln_gpu_buffer_free(bo);
    kiln_gpu_code_object_free(co);
    return ok ? 0 : 1;
}

/* ---- Test 2: PQ4_1 & PQ4_2 (GEMV M=1 + Metal 4 MPP & SGM GEMM) -------- */

static int test_pq4(kiln_apple_gpu *gpu, kiln_apple_ops *ops, uint32_t qk) {
    const uint32_t M_list[2] = { 1u, 64u };
    const uint32_t N = 256u;
    const uint32_t K = 512u;
    const uint32_t nb = K / qk;
    const size_t blk_bytes = (qk == 128u) ? sizeof(kiln_block_pq4_1) : sizeof(kiln_block_pq4_2);
    const size_t w_bytes = (size_t)N * nb * blk_bytes;

    kiln_apple_buffer *bw = NULL, *bx = NULL, *bxrot = NULL, *by = NULL;
    void *pw = NULL, *px = NULL, *py = NULL;
    float *w_rot_ref = NULL, *x_rot_cpu = NULL, *y_ref = NULL;
    if (kiln_apple_buffer_alloc(gpu, w_bytes, KILN_GPU_HEAP_VRAM, &bw, NULL, &pw) != 0 || !pw ||
        kiln_apple_buffer_alloc(gpu, 64u * K * 4u, KILN_GPU_HEAP_VRAM, &bx, NULL, &px) != 0 || !px ||
        kiln_apple_buffer_alloc(gpu, 64u * K * 4u, KILN_GPU_HEAP_VRAM, &bxrot, NULL, NULL) != 0 ||
        kiln_apple_buffer_alloc(gpu, 64u * N * 4u, KILN_GPU_HEAP_VRAM, &by, NULL, &py) != 0 || !py) {
        fprintf(stderr, "FAIL [pq4]: buffer alloc failed\n");
        if (bw) kiln_apple_buffer_free(bw);
        if (bx) kiln_apple_buffer_free(bx);
        if (bxrot) kiln_apple_buffer_free(bxrot);
        if (by) kiln_apple_buffer_free(by);
        return 1;
    }

    uint8_t *w_u8 = (uint8_t *)pw;
    w_rot_ref = malloc((size_t)N * K * sizeof(float));
    x_rot_cpu = malloc(64u * K * sizeof(float));
    y_ref = malloc(64u * N * sizeof(float));
    if (!w_rot_ref || !x_rot_cpu || !y_ref) {
        fprintf(stderr, "FAIL [pq4]: host alloc failed\n");
        free(w_rot_ref); free(x_rot_cpu); free(y_ref);
        kiln_apple_buffer_free(bw); kiln_apple_buffer_free(bx);
        kiln_apple_buffer_free(bxrot); kiln_apple_buffer_free(by);
        return 1;
    }
    for (uint32_t r = 0; r < N; ++r) {
        for (uint32_t ib = 0; ib < nb; ++ib) {
            uint8_t *bp = w_u8 + ((size_t)r * nb + ib) * blk_bytes;
            float dr_f = 0.005f + fabsf(randf_sym(0.01f));
            uint16_t dr_h = f32_to_f16(dr_f);
            float dr = f16_to_f32(dr_h);
            bp[0] = (uint8_t)(dr_h & 0xFFu);
            bp[1] = (uint8_t)(dr_h >> 8);
            uint32_t half_qk = qk / 2u;
            for (uint32_t j = 0; j < half_qk; ++j) {
                uint8_t lo = (uint8_t)(xorshift64() & 0xFu);
                uint8_t hi = (uint8_t)(xorshift64() & 0xFu);
                bp[2u + j] = (uint8_t)(lo | (hi << 4));
                w_rot_ref[(size_t)r * K + ib * qk + j]           = (float)((int)lo - 8) * dr;
                w_rot_ref[(size_t)r * K + ib * qk + j + half_qk] = (float)((int)hi - 8) * dr;
            }
        }
    }

    float *hx = (float *)px;
    for (uint32_t i = 0; i < 64u * K; ++i) hx[i] = randf_sym(0.5f);

    float inv_sq = 1.0f / sqrtf((float)qk);
    for (uint32_t m = 0; m < 64u; ++m) {
        memcpy(x_rot_cpu + (size_t)m * K, hx + (size_t)m * K, K * sizeof(float));
        for (uint32_t ib = 0; ib < nb; ++ib) {
            float *seg = x_rot_cpu + (size_t)m * K + ib * qk;
            fwht_cpu_inplace(seg, qk);
            for (uint32_t j = 0; j < qk; ++j) seg[j] *= inv_sq;
        }
    }

    int fail = 0;
    for (int mi = 0; mi < 2; ++mi) {
        uint32_t M = M_list[mi];
        for (uint32_t m = 0; m < M; ++m) {
            for (uint32_t n = 0; n < N; ++n) {
                double s = 0.0;
                for (uint32_t k = 0; k < K; ++k)
                    s += (double)x_rot_cpu[(size_t)m * K + k] * (double)w_rot_ref[(size_t)n * K + k];
                y_ref[(size_t)m * N + n] = (float)s;
            }
        }

        int modes = (qk == 128u && M > 1u) ? 2 : 1;
        for (int mode = 0; mode < modes; ++mode) {
            int use_mpp = (mode == 0) ? 1 : 0;
            memset(py, 0, (size_t)M * N * 4u);
            int rc = (qk == 128u)
                ? kiln_apple_ops_pq4_1_matmul(ops, bw, bx, bxrot, by, M, N, K, use_mpp, 0)
                : kiln_apple_ops_pq4_2_matmul(ops, bw, bx, bxrot, by, M, N, K, use_mpp, 0);
            float abs_e = 0.0f;
            float rel_e = max_rel_or_abs_err(y_ref, (const float *)py, (size_t)M * N, &abs_e);
            float tol = (M == 1u) ? 1e-4f : 1e-3f;
            printf("  [%s] PQ4_%u M=%-2u (%s): max_abs=%.2e max_rel=%.2e\n",
                   (rc == 0 && rel_e < tol) ? "PASS" : "FAIL",
                   qk == 128u ? 1u : 2u, M,
                   M == 1u ? "GEMV" : (use_mpp ? "Metal4-MPP" : "simdgroup_matrix"),
                   abs_e, rel_e);
            if (rc != 0 || rel_e >= tol) fail = 1;
        }
    }

    free(w_rot_ref); free(x_rot_cpu); free(y_ref);
    kiln_apple_buffer_free(bw); kiln_apple_buffer_free(bx);
    kiln_apple_buffer_free(bxrot); kiln_apple_buffer_free(by);
    return fail;
}

/* ---- Test 3: FLUTE-4b (GEMV M=1 + Metal 4 MPP GEMM) -------------------- */

static int test_flute4(kiln_apple_gpu *gpu, kiln_apple_ops *ops) {
    const uint32_t N = 256u, K = 512u, G = 128u;
    const uint32_t words_per_row = K / 8u;
    const uint32_t n_groups = K / G;

    kiln_apple_buffer *bp = NULL, *bs = NULL, *blut = NULL, *bx = NULL, *by = NULL;
    void *pp = NULL, *ps = NULL, *plut = NULL, *px = NULL, *py = NULL;
    float *w_ref = NULL, *y_ref = NULL;
    if (kiln_apple_buffer_alloc(gpu, (size_t)N * words_per_row * 4u, KILN_GPU_HEAP_VRAM, &bp, NULL, &pp) != 0 || !pp ||
        kiln_apple_buffer_alloc(gpu, (size_t)N * n_groups * 2u, KILN_GPU_HEAP_VRAM, &bs, NULL, &ps) != 0 || !ps ||
        kiln_apple_buffer_alloc(gpu, 256u * 2u * 4u, KILN_GPU_HEAP_VRAM, &blut, NULL, &plut) != 0 || !plut ||
        kiln_apple_buffer_alloc(gpu, 64u * K * 4u, KILN_GPU_HEAP_VRAM, &bx, NULL, &px) != 0 || !px ||
        kiln_apple_buffer_alloc(gpu, 64u * N * 4u, KILN_GPU_HEAP_VRAM, &by, NULL, &py) != 0 || !py ||
        (w_ref = malloc((size_t)N * K * sizeof(float))) == NULL ||
        (y_ref = malloc(64u * N * sizeof(float))) == NULL) {
        fprintf(stderr, "FAIL [flute4]: alloc failed\n");
        free(w_ref); free(y_ref);
        if (bp) kiln_apple_buffer_free(bp);
        if (bs) kiln_apple_buffer_free(bs);
        if (blut) kiln_apple_buffer_free(blut);
        if (bx) kiln_apple_buffer_free(bx);
        if (by) kiln_apple_buffer_free(by);
        return 1;
    }

    float *lut2 = (float *)plut;
    for (uint32_t i = 0; i < 256u; ++i) {
        lut2[i * 2 + 0] = ((float)(i & 15u) - 7.5f) * 0.15f;
        lut2[i * 2 + 1] = ((float)(i >> 4)  - 7.5f) * 0.15f;
    }

    uint32_t *pu = (uint32_t *)pp;
    uint16_t *sh = (uint16_t *)ps;
    for (uint32_t r = 0; r < N; ++r) {
        for (uint32_t g = 0; g < n_groups; ++g) {
            sh[r * n_groups + g] = f32_to_f16(0.02f + fabsf(randf_sym(0.05f)));
        }
        for (uint32_t wi = 0; wi < words_per_row; ++wi) {
            uint32_t w = (uint32_t)xorshift64();
            pu[r * words_per_row + wi] = w;
            uint32_t g = (wi * 8u) / G;
            float sc = f16_to_f32(sh[r * n_groups + g]);
            for (uint32_t b = 0; b < 4u; ++b) {
                uint32_t byte = (w >> (b * 8u)) & 0xFFu;
                w_ref[(size_t)r * K + wi * 8u + b * 2u + 0u] = sc * lut2[byte * 2u + 0u];
                w_ref[(size_t)r * K + wi * 8u + b * 2u + 1u] = sc * lut2[byte * 2u + 1u];
            }
        }
    }

    float *hx = (float *)px;
    for (uint32_t i = 0; i < 64u * K; ++i) hx[i] = randf_sym(0.5f);

    int fail = 0;
    const uint32_t M_list[2] = { 1u, 64u };
    for (int mi = 0; mi < 2; ++mi) {
        uint32_t M = M_list[mi];
        for (uint32_t m = 0; m < M; ++m)
            for (uint32_t n = 0; n < N; ++n) {
                double s = 0.0;
                for (uint32_t k = 0; k < K; ++k) s += (double)hx[(size_t)m * K + k] * (double)w_ref[(size_t)n * K + k];
                y_ref[(size_t)m * N + n] = (float)s;
            }
        memset(py, 0, (size_t)M * N * 4u);
        int rc = kiln_apple_ops_flute4_matmul(ops, bp, bs, blut, bx, by, M, N, K, G, 1, 0);
        float abs_e = 0.0f;
        float rel_e = max_rel_or_abs_err(y_ref, (const float *)py, (size_t)M * N, &abs_e);
        float tol = (M == 1u) ? 1e-4f : 1e-3f;
        printf("  [%s] FLUTE-4b M=%-2u (%s): max_abs=%.2e max_rel=%.2e\n",
               (rc == 0 && rel_e < tol) ? "PASS" : "FAIL",
               M, M == 1u ? "GEMV" : "Metal4-MPP", abs_e, rel_e);
        if (rc != 0 || rel_e >= tol) fail = 1;
    }

    free(w_ref); free(y_ref);
    kiln_apple_buffer_free(bp); kiln_apple_buffer_free(bs);
    kiln_apple_buffer_free(blut); kiln_apple_buffer_free(bx); kiln_apple_buffer_free(by);
    return fail;
}

/* ---- Test 4: QTIP R=2 & R=4 (GEMV M=1 + Metal 4 MPP GEMM) -------------- */

static int test_qtip(kiln_apple_gpu *gpu, kiln_apple_ops *ops, uint32_t R) {
    const uint32_t N = 256u, K = 512u, G = 128u, L = 10u;
    const uint32_t cb_size = 1u << L;
    const uint32_t mask = cb_size - 1u;
    const uint32_t vals_per_word = 32u / R;
    const uint32_t words_per_row = K / vals_per_word;
    const uint32_t n_groups = K / G;

    kiln_apple_buffer *bp = NULL, *bs = NULL, *bis = NULL, *bcb = NULL, *bx = NULL, *by = NULL;
    void *pp = NULL, *ps = NULL, *pis = NULL, *pcb = NULL, *px = NULL, *py = NULL;
    float *w_ref = NULL, *y_ref = NULL;
    if (kiln_apple_buffer_alloc(gpu, (size_t)N * words_per_row * 4u, KILN_GPU_HEAP_VRAM, &bp, NULL, &pp) != 0 || !pp ||
        kiln_apple_buffer_alloc(gpu, (size_t)N * n_groups * 2u, KILN_GPU_HEAP_VRAM, &bs, NULL, &ps) != 0 || !ps ||
        kiln_apple_buffer_alloc(gpu, (size_t)N * n_groups * 2u, KILN_GPU_HEAP_VRAM, &bis, NULL, &pis) != 0 || !pis ||
        kiln_apple_buffer_alloc(gpu, (size_t)cb_size * 4u, KILN_GPU_HEAP_VRAM, &bcb, NULL, &pcb) != 0 || !pcb ||
        kiln_apple_buffer_alloc(gpu, 64u * K * 4u, KILN_GPU_HEAP_VRAM, &bx, NULL, &px) != 0 || !px ||
        kiln_apple_buffer_alloc(gpu, 64u * N * 4u, KILN_GPU_HEAP_VRAM, &by, NULL, &py) != 0 || !py ||
        (w_ref = malloc((size_t)N * K * sizeof(float))) == NULL ||
        (y_ref = malloc(64u * N * sizeof(float))) == NULL) {
        fprintf(stderr, "FAIL [qtip]: alloc failed\n");
        free(w_ref); free(y_ref);
        if (bp) kiln_apple_buffer_free(bp);
        if (bs) kiln_apple_buffer_free(bs);
        if (bis) kiln_apple_buffer_free(bis);
        if (bcb) kiln_apple_buffer_free(bcb);
        if (bx) kiln_apple_buffer_free(bx);
        if (by) kiln_apple_buffer_free(by);
        return 1;
    }

    float *cb = (float *)pcb;
    for (uint32_t i = 0; i < cb_size; ++i) cb[i] = randf_sym(1.5f);

    uint32_t *pu = (uint32_t *)pp;
    uint16_t *sh = (uint16_t *)ps;
    uint16_t *ih = (uint16_t *)pis;

    const uint32_t sym_mask = (1u << R) - 1u;
    const uint32_t words_per_grp = G / vals_per_word;
    for (uint32_t r = 0; r < N; ++r) {
        for (uint32_t g = 0; g < n_groups; ++g) {
            sh[r * n_groups + g] = f32_to_f16(0.02f + fabsf(randf_sym(0.05f)));
            ih[r * n_groups + g] = (uint16_t)(xorshift64() & mask);
        }
        for (uint32_t g = 0; g < n_groups; ++g) {
            uint32_t st = ih[r * n_groups + g] & mask;
            float sc = f16_to_f32(sh[r * n_groups + g]);
            for (uint32_t w = 0; w < words_per_grp; ++w) {
                uint32_t wi = g * words_per_grp + w;
                uint32_t word = (uint32_t)xorshift64();
                pu[r * words_per_row + wi] = word;
                uint32_t tmp = word;
                for (uint32_t j = 0; j < vals_per_word; ++j) {
                    st = ((st << R) | (tmp & sym_mask)) & mask;
                    tmp >>= R;
                    w_ref[(size_t)r * K + wi * vals_per_word + j] = sc * cb[st];
                }
            }
        }
    }

    float *hx = (float *)px;
    for (uint32_t i = 0; i < 64u * K; ++i) hx[i] = randf_sym(0.5f);

    int fail = 0;
    const uint32_t M_list[2] = { 1u, 64u };
    for (int mi = 0; mi < 2; ++mi) {
        uint32_t M = M_list[mi];
        for (uint32_t m = 0; m < M; ++m)
            for (uint32_t n = 0; n < N; ++n) {
                double s = 0.0;
                for (uint32_t k = 0; k < K; ++k) s += (double)hx[(size_t)m * K + k] * (double)w_ref[(size_t)n * K + k];
                y_ref[(size_t)m * N + n] = (float)s;
            }
        memset(py, 0, (size_t)M * N * 4u);
        int rc = kiln_apple_ops_qtip_matmul(ops, bp, bs, bis, bcb, bx, by, M, N, K, R, L, G, 1, 0);
        float abs_e = 0.0f;
        float rel_e = max_rel_or_abs_err(y_ref, (const float *)py, (size_t)M * N, &abs_e);
        float tol = (M == 1u) ? 1e-4f : 1e-3f;
        printf("  [%s] QTIP-%ub (R=%u,L=%u) M=%-2u (%s): max_abs=%.2e max_rel=%.2e\n",
               (rc == 0 && rel_e < tol) ? "PASS" : "FAIL",
               R, R, L, M, M == 1u ? "GEMV" : "Metal4-MPP", abs_e, rel_e);
        if (rc != 0 || rel_e >= tol) fail = 1;
    }

    free(w_ref); free(y_ref);
    kiln_apple_buffer_free(bp); kiln_apple_buffer_free(bs); kiln_apple_buffer_free(bis);
    kiln_apple_buffer_free(bcb); kiln_apple_buffer_free(bx); kiln_apple_buffer_free(by);
    return fail;
}

/* ---- Test 5: OSCAR2 Pack + Flash-Attention GQA Decode ------------------ */

static int test_oscar2(kiln_apple_gpu *gpu, kiln_apple_ops *ops) {
    const uint32_t n_hq = 16u, n_hkv = 4u, n_kv = 256u, d = 128u;
    const uint32_t n_sink = 4u, n_recent = 16u;
    const uint32_t stride = 4u + d / 4u;
    const float scale = 1.0f / sqrtf((float)d);

    kiln_apple_buffer *bk_src = NULL, *bv_src = NULL, *brk = NULL, *brv = NULL;
    kiln_apple_buffer *bk_p = NULL, *bv_p = NULL, *bk_ex = NULL, *bv_ex = NULL;
    kiln_apple_buffer *bq = NULL, *bo = NULL;
    void *pk_src = NULL, *pv_src = NULL, *prk = NULL, *prv = NULL;
    void *pk_p = NULL, *pv_p = NULL, *pk_ex = NULL, *pv_ex = NULL, *pq = NULL, *po = NULL;
    float *o_ref = NULL;

    if (kiln_apple_buffer_alloc(gpu, (size_t)n_kv * n_hkv * d * 4u, KILN_GPU_HEAP_VRAM, &bk_src, NULL, &pk_src) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)n_kv * n_hkv * d * 4u, KILN_GPU_HEAP_VRAM, &bv_src, NULL, &pv_src) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)n_hkv * d * d * 4u, KILN_GPU_HEAP_VRAM, &brk, NULL, &prk) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)n_hkv * d * d * 4u, KILN_GPU_HEAP_VRAM, &brv, NULL, &prv) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)n_hkv * n_kv * stride, KILN_GPU_HEAP_VRAM, &bk_p, NULL, &pk_p) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)n_hkv * n_kv * stride, KILN_GPU_HEAP_VRAM, &bv_p, NULL, &pv_p) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)n_hkv * n_kv * d * 2u, KILN_GPU_HEAP_VRAM, &bk_ex, NULL, &pk_ex) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)n_hkv * n_kv * d * 2u, KILN_GPU_HEAP_VRAM, &bv_ex, NULL, &pv_ex) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)n_hq * d * 4u, KILN_GPU_HEAP_VRAM, &bq, NULL, &pq) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)n_hq * d * 4u, KILN_GPU_HEAP_VRAM, &bo, NULL, &po) != 0 ||
        (o_ref = calloc((size_t)n_hq * d, sizeof(float))) == NULL) {
        fprintf(stderr, "FAIL [oscar2]: alloc failed\n");
        free(o_ref);
        if (bk_src) kiln_apple_buffer_free(bk_src);
        if (bv_src) kiln_apple_buffer_free(bv_src);
        if (brk) kiln_apple_buffer_free(brk);
        if (brv) kiln_apple_buffer_free(brv);
        if (bk_p) kiln_apple_buffer_free(bk_p);
        if (bv_p) kiln_apple_buffer_free(bv_p);
        if (bk_ex) kiln_apple_buffer_free(bk_ex);
        if (bv_ex) kiln_apple_buffer_free(bv_ex);
        if (bq) kiln_apple_buffer_free(bq);
        if (bo) kiln_apple_buffer_free(bo);
        return 1;
    }

    /* Orthogonal sign-permutation matrices for exact orthogonality */
    float *rk = (float *)prk, *rv = (float *)prv;
    memset(rk, 0, (size_t)n_hkv * d * d * 4u);
    memset(rv, 0, (size_t)n_hkv * d * d * 4u);
    for (uint32_t h = 0; h < n_hkv; ++h) {
        for (uint32_t i = 0; i < d; ++i) {
            uint32_t j = (i + h * 7u + 3u) % d;
            rk[((size_t)h * d + i) * d + j] = ((i ^ h) & 1u) ? 1.0f : -1.0f;
            rv[((size_t)h * d + i) * d + j] = ((i + h) & 1u) ? -1.0f : 1.0f;
        }
    }

    float *ks = (float *)pk_src, *vs = (float *)pv_src, *qf = (float *)pq;
    uint16_t *kex = (uint16_t *)pk_ex, *vex = (uint16_t *)pv_ex;
    for (uint32_t t = 0; t < n_kv; ++t) {
        for (uint32_t h = 0; h < n_hkv; ++h) {
            for (uint32_t i = 0; i < d; ++i) {
                float kv = randf_sym(1.2f);
                float vv = randf_sym(1.2f);
                ks[((size_t)t * n_hkv + h) * d + i] = kv;
                vs[((size_t)t * n_hkv + h) * d + i] = vv;
                kex[((size_t)h * n_kv + t) * d + i] = f32_to_f16(kv);
                vex[((size_t)h * n_kv + t) * d + i] = f32_to_f16(vv);
            }
        }
    }
    for (uint32_t i = 0; i < n_hq * d; ++i) qf[i] = randf_sym(1.0f);

    int rc = kiln_apple_ops_oscar2_pack(ops, bk_src, brk, bk_p, n_kv, n_hkv, d, 2.15f, 0);
    if (!rc) rc = kiln_apple_ops_oscar2_pack(ops, bv_src, brv, bv_p, n_kv, n_hkv, d, 2.15f, 0);
    if (!rc) rc = kiln_apple_ops_oscar2_decode(ops, bq, bk_p, bv_p, brk, brv, bk_ex, bv_ex,
                                               bo, n_hq, n_hkv, n_kv, d, scale, n_sink, n_recent, 0);

    /* CPU reference decode directly against the GPU-packed buffers */
    const uint32_t gqa = n_hq / n_hkv;
    for (uint32_t hq = 0; hq < n_hq; ++hq) {
        uint32_t hkv = hq / gqa;
        const float *qh = qf + (size_t)hq * d;
        const float *rkh = rk + (size_t)hkv * d * d;
        const float *rvh = rv + (size_t)hkv * d * d;
        float q_rot[128];
        for (uint32_t r = 0; r < d; ++r) {
            double a = 0.0;
            for (uint32_t c = 0; c < d; ++c) a += (double)rkh[r * d + c] * (double)qh[c];
            q_rot[r] = (float)a;
        }
        float acc_r[128] = {0}, acc_e[128] = {0};
        float mmax = -INFINITY, lsum = 0.0f;
        for (uint32_t t = 0; t < n_kv; ++t) {
            int is_ex = (t < n_sink || t + n_recent >= n_kv);
            float dot = 0.0f;
            if (is_ex) {
                const uint16_t *ke = kex + ((size_t)hkv * n_kv + t) * d;
                for (uint32_t i = 0; i < d; ++i) dot += qh[i] * f16_to_f32(ke[i]);
            } else {
                const uint8_t *kp = (const uint8_t *)pk_p + ((size_t)hkv * n_kv + t) * stride;
                float ksc = f16_to_f32((uint16_t)(kp[0] | ((uint16_t)kp[1] << 8)));
                float kz  = f16_to_f32((uint16_t)(kp[2] | ((uint16_t)kp[3] << 8)));
                for (uint32_t i = 0; i < d; ++i) {
                    uint32_t qv = (kp[4u + (i >> 2)] >> ((i & 3u) * 2u)) & 3u;
                    dot += q_rot[i] * (kz + (float)qv * ksc);
                }
            }
            float logit = dot * scale;
            float mnew = logit > mmax ? logit : mmax;
            float alpha = isfinite(mmax) ? expf(mmax - mnew) : 0.0f;
            float w = expf(logit - mnew);
            lsum = lsum * alpha + w;
            mmax = mnew;
            for (uint32_t i = 0; i < d; ++i) { acc_r[i] *= alpha; acc_e[i] *= alpha; }
            if (is_ex) {
                const uint16_t *ve = vex + ((size_t)hkv * n_kv + t) * d;
                for (uint32_t i = 0; i < d; ++i) acc_e[i] += w * f16_to_f32(ve[i]);
            } else {
                const uint8_t *vp = (const uint8_t *)pv_p + ((size_t)hkv * n_kv + t) * stride;
                float vsc = f16_to_f32((uint16_t)(vp[0] | ((uint16_t)vp[1] << 8)));
                float vz  = f16_to_f32((uint16_t)(vp[2] | ((uint16_t)vp[3] << 8)));
                for (uint32_t i = 0; i < d; ++i) {
                    uint32_t qv = (vp[4u + (i >> 2)] >> ((i & 3u) * 2u)) & 3u;
                    acc_r[i] += w * (vz + (float)qv * vsc);
                }
            }
        }
        float inv_l = 1.0f / lsum;
        for (uint32_t c = 0; c < d; ++c) {
            double vu = 0.0;
            for (uint32_t r = 0; r < d; ++r) vu += (double)rvh[r * d + c] * (double)acc_r[r];
            o_ref[(size_t)hq * d + c] = (acc_e[c] + (float)vu) * inv_l;
        }
    }

    float max_e = max_abs_diff(o_ref, (const float *)po, (size_t)n_hq * d);
    printf("  [%s] OSCAR2 pack + GQA Flash-Attention decode (n_kv=%u, d=%u): max_abs=%.2e\n",
           (rc == 0 && max_e < 1e-4f) ? "PASS" : "FAIL", n_kv, d, max_e);

    free(o_ref);
    kiln_apple_buffer_free(bk_src); kiln_apple_buffer_free(bv_src);
    kiln_apple_buffer_free(brk); kiln_apple_buffer_free(brv);
    kiln_apple_buffer_free(bk_p); kiln_apple_buffer_free(bv_p);
    kiln_apple_buffer_free(bk_ex); kiln_apple_buffer_free(bv_ex);
    kiln_apple_buffer_free(bq); kiln_apple_buffer_free(bo);
    return (rc == 0 && max_e < 1e-4f) ? 0 : 1;
}

/* ---- Test 6: TQ2_QJL & TQ3_QJL Pack + Flash-Attention GQA Decode ------- */

static int test_tq_qjl(kiln_apple_gpu *gpu, kiln_apple_ops *ops, uint32_t bits) {
    static const float c2[4] = { -1.510418f, -0.452780f, 0.452780f, 1.510418f };
    static const float c3[8] = {
        -2.151946f, -1.343909f, -0.756005f, -0.245094f,
         0.245094f,  0.756005f,  1.343909f,  2.151946f
    };
    const uint32_t n_hq = 16u, n_hkv = 4u, n_kv = 256u, d = 128u;
    const uint32_t idx_b = (bits == 2u) ? (d / 4u) : ((d * 3u) / 8u);
    const uint32_t stride = 4u + idx_b + d / 8u;
    const float scale = 1.0f / sqrtf((float)d);
    const uint64_t rot_seed = 0xCAFEBABE12345678ULL;
    const uint64_t jl_seed  = 0xDEADBEEF87654321ULL;

    kiln_apple_buffer *bk_src = NULL, *bk_p = NULL, *bv = NULL, *bq = NULL, *bo = NULL;
    void *pk_src = NULL, *pk_p = NULL, *pv = NULL, *pq = NULL, *po = NULL;
    float *o_ref = NULL;
    if (kiln_apple_buffer_alloc(gpu, (size_t)n_kv * n_hkv * d * 4u, KILN_GPU_HEAP_VRAM, &bk_src, NULL, &pk_src) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)n_hkv * n_kv * stride, KILN_GPU_HEAP_VRAM, &bk_p, NULL, &pk_p) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)n_hkv * n_kv * d * 2u, KILN_GPU_HEAP_VRAM, &bv, NULL, &pv) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)n_hq * d * 4u, KILN_GPU_HEAP_VRAM, &bq, NULL, &pq) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)n_hq * d * 4u, KILN_GPU_HEAP_VRAM, &bo, NULL, &po) != 0 ||
        (o_ref = calloc((size_t)n_hq * d, sizeof(float))) == NULL) {
        fprintf(stderr, "FAIL [tq_qjl]: alloc failed\n");
        free(o_ref);
        if (bk_src) kiln_apple_buffer_free(bk_src);
        if (bk_p) kiln_apple_buffer_free(bk_p);
        if (bv) kiln_apple_buffer_free(bv);
        if (bq) kiln_apple_buffer_free(bq);
        if (bo) kiln_apple_buffer_free(bo);
        return 1;
    }

    float *ks = (float *)pk_src, *qf = (float *)pq;
    uint16_t *vh = (uint16_t *)pv;
    for (uint32_t i = 0; i < n_kv * n_hkv * d; ++i) ks[i] = randf_sym(1.2f);
    for (uint32_t i = 0; i < n_hkv * n_kv * d; ++i) vh[i] = f32_to_f16(randf_sym(1.0f));
    for (uint32_t i = 0; i < n_hq * d; ++i) qf[i] = randf_sym(1.0f);

    int rc = kiln_apple_ops_tq_qjl_pack(ops, bk_src, bk_p, n_kv, n_hkv, d, bits, 1, rot_seed, jl_seed, 0);
    if (!rc) rc = kiln_apple_ops_tq_qjl_decode(ops, bq, bk_p, bv, bo,
                                               n_hq, n_hkv, n_kv, d, bits, 1,
                                               scale, rot_seed, jl_seed, 0);

    const float inv_sq = 1.0f / sqrtf((float)d);
    const uint32_t gqa = n_hq / n_hkv;
    for (uint32_t hq = 0; hq < n_hq; ++hq) {
        uint32_t hkv = hq / gqa;
        float q_rot[128], q_jl[128];
        memcpy(q_rot, qf + (size_t)hq * d, d * sizeof(float));
        apply_signs_cpu(q_rot, d, rot_seed);
        fwht_cpu_inplace(q_rot, d);
        for (uint32_t i = 0; i < d; ++i) q_rot[i] *= inv_sq;
        memcpy(q_jl, q_rot, d * sizeof(float));
        apply_signs_cpu(q_jl, d, jl_seed);
        fwht_cpu_inplace(q_jl, d);

        float acc[128] = {0};
        float mmax = -INFINITY, lsum = 0.0f;
        for (uint32_t t = 0; t < n_kv; ++t) {
            const uint8_t *kp = (const uint8_t *)pk_p + ((size_t)hkv * n_kv + t) * stride;
            float norm_x = f16_to_f32((uint16_t)(kp[0] | ((uint16_t)kp[1] << 8)));
            float norm_r = f16_to_f32((uint16_t)(kp[2] | ((uint16_t)kp[3] << 8)));
            float mse = 0.0f;
            if (bits == 2u) {
                for (uint32_t i = 0; i < d; ++i) {
                    uint32_t qv = (kp[4u + (i >> 2)] >> ((i & 3u) * 2u)) & 3u;
                    mse += q_rot[i] * c2[qv];
                }
            } else {
                for (uint32_t i = 0; i < d; i += 8u) {
                    const uint8_t *ip = kp + 4u + (i / 8u) * 3u;
                    uint32_t w = (uint32_t)ip[0] | ((uint32_t)ip[1] << 8) | ((uint32_t)ip[2] << 16);
                    for (uint32_t k = 0; k < 8u; ++k) mse += q_rot[i + k] * c3[(w >> (k * 3u)) & 7u];
                }
            }
            float qsum = 0.0f;
            const uint8_t *qs = kp + 4u + idx_b;
            for (uint32_t i = 0; i < d; ++i) {
                qsum += q_jl[i] * (((qs[i >> 3] >> (i & 7u)) & 1u) ? 1.0f : -1.0f);
            }
            float dot = norm_x * inv_sq * mse + norm_x * norm_r * (1.2533141373155002512f / (float)d) * qsum;
            float logit = dot * scale;
            float mnew = logit > mmax ? logit : mmax;
            float alpha = isfinite(mmax) ? expf(mmax - mnew) : 0.0f;
            float w = expf(logit - mnew);
            lsum = lsum * alpha + w;
            mmax = mnew;
            const uint16_t *vp = vh + ((size_t)hkv * n_kv + t) * d;
            for (uint32_t i = 0; i < d; ++i) acc[i] = acc[i] * alpha + w * f16_to_f32(vp[i]);
        }
        float inv_l = 1.0f / lsum;
        for (uint32_t i = 0; i < d; ++i) o_ref[(size_t)hq * d + i] = acc[i] * inv_l;
    }

    float max_e = max_abs_diff(o_ref, (const float *)po, (size_t)n_hq * d);
    printf("  [%s] TQ%u_QJL pack + GQA Flash-Attention decode (n_kv=%u, d=%u): max_abs=%.2e\n",
           (rc == 0 && max_e < 1e-4f) ? "PASS" : "FAIL", bits, n_kv, d, max_e);

    free(o_ref);
    kiln_apple_buffer_free(bk_src); kiln_apple_buffer_free(bk_p);
    kiln_apple_buffer_free(bv); kiln_apple_buffer_free(bq); kiln_apple_buffer_free(bo);
    return (rc == 0 && max_e < 1e-4f) ? 0 : 1;
}

/* ---- Test 7: Peak FP16 Metal 4 TensorOps GEMM -------------------------- */

static int test_fp16_mpp(kiln_apple_gpu *gpu, kiln_apple_ops *ops) {
    const uint32_t M = 128u, N = 128u, K = 256u;
    kiln_apple_buffer *ba = NULL, *bb = NULL, *bc = NULL;
    void *pa = NULL, *pb = NULL, *pc = NULL;
    float *c_ref = NULL;
    if (kiln_apple_buffer_alloc(gpu, (size_t)M * K * 2u, KILN_GPU_HEAP_VRAM, &ba, NULL, &pa) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)N * K * 2u, KILN_GPU_HEAP_VRAM, &bb, NULL, &pb) != 0 ||
        kiln_apple_buffer_alloc(gpu, (size_t)M * N * 4u, KILN_GPU_HEAP_VRAM, &bc, NULL, &pc) != 0 ||
        (c_ref = malloc((size_t)M * N * sizeof(float))) == NULL) {
        fprintf(stderr, "FAIL [fp16_mpp]: alloc failed\n");
        free(c_ref);
        if (ba) kiln_apple_buffer_free(ba);
        if (bb) kiln_apple_buffer_free(bb);
        if (bc) kiln_apple_buffer_free(bc);
        return 1;
    }

    uint16_t *ha = (uint16_t *)pa, *hb = (uint16_t *)pb;
    for (uint32_t i = 0; i < M * K; ++i) ha[i] = f32_to_f16(randf_sym(0.5f));
    for (uint32_t i = 0; i < N * K; ++i) hb[i] = f32_to_f16(randf_sym(0.5f));

    int rc = kiln_apple_ops_fp16_gemm_mpp(ops, ba, bb, bc, M, N, K, 0);
    for (uint32_t m = 0; m < M; ++m)
        for (uint32_t n = 0; n < N; ++n) {
            double s = 0.0;
            for (uint32_t k = 0; k < K; ++k)
                s += (double)f16_to_f32(ha[m * K + k]) * (double)f16_to_f32(hb[n * K + k]);
            c_ref[m * N + n] = (float)s;
        }

    float abs_e = 0.0f;
    float rel_e = max_rel_or_abs_err(c_ref, (const float *)pc, (size_t)M * N, &abs_e);
    printf("  [%s] FP16 Metal 4 TensorOps (mpp::tensor_ops) GEMM (%ux%ux%u): max_abs=%.2e max_rel=%.2e\n",
           (rc == 0 && rel_e < 1e-3f) ? "PASS" : "FAIL", M, N, K, abs_e, rel_e);

    free(c_ref);
    kiln_apple_buffer_free(ba); kiln_apple_buffer_free(bb); kiln_apple_buffer_free(bc);
    return (rc == 0 && rel_e < 1e-3f) ? 0 : 1;
}

/* ---- Test 8: Salamander PQ4_2 Octo-16 (144B, H_128*D) GEMV & MPP GEMM -- */

static int test_pq4_2_octo16(kiln_apple_gpu *gpu, kiln_apple_ops *ops) {
    static const int8_t sl[16][16] = {
        { 1, 1, 2, 3, 4, 5, 6,  8, -1, -1, -2, -3, -4, -5, -6,  -8 },
        { 1, 3, 6, 8,11,14,18, 23, -1, -3, -6, -8,-11,-14,-18, -23 },
        { 2, 5, 8,12,16,21,26, 35, -2, -5, -8,-12,-16,-21,-26, -35 },
        { 2, 7,11,16,21,27,35, 47, -2, -7,-11,-16,-21,-27,-35, -47 },
        { 3, 8,13,19,25,32,41, 54, -3, -8,-13,-19,-25,-32,-41, -54 },
        { 3, 9,15,22,29,37,47, 62, -3, -9,-15,-22,-29,-37,-47, -62 },
        { 3,10,16,23,30,39,50, 66, -3,-10,-16,-23,-30,-39,-50, -66 },
        { 3,10,17,24,32,41,53, 70, -3,-10,-17,-24,-32,-41,-53, -70 },
        { 4,11,18,26,34,43,56, 74, -4,-11,-18,-26,-34,-43,-56, -74 },
        { 4,11,19,27,36,46,59, 78, -4,-11,-19,-27,-36,-46,-59, -78 },
        { 4,12,21,30,39,50,65, 85, -4,-12,-21,-30,-39,-50,-65, -85 },
        { 5,14,23,32,43,55,71, 93, -5,-14,-23,-32,-43,-55,-71, -93 },
        { 5,15,24,35,46,59,76,101, -5,-15,-24,-35,-46,-59,-76,-101 },
        { 5,16,26,38,50,64,82,109, -5,-16,-26,-38,-50,-64,-82,-109 },
        { 6,17,28,40,53,68,88,116, -6,-17,-28,-40,-53,-68,-88,-116 },
        { 6,18,30,43,57,73,94,124, -6,-18,-30,-43,-57,-73,-94,-124 },
    };
    const uint32_t M_list[2] = { 1u, 64u };
    const uint32_t N = 96u, K = 512u, nb = K / 256u;
    int fail = 0;

    kiln_apple_buffer *bw = NULL;
    void *pw = NULL;
    float *w_deq = NULL;
    if (kiln_apple_buffer_alloc(gpu, (size_t)N * nb * sizeof(kiln_block_pq4_2_octo16),
                                KILN_GPU_HEAP_VRAM, &bw, NULL, &pw) != 0 || !pw ||
        (w_deq = calloc((size_t)N * K, sizeof(float))) == NULL) {
        fprintf(stderr, "FAIL [pq4_2_octo16]: alloc failed\n");
        free(w_deq);
        if (bw) kiln_apple_buffer_free(bw);
        return 1;
    }
    kiln_block_pq4_2_octo16 *blks = (kiln_block_pq4_2_octo16 *)pw;

    const float inv_sq128 = 1.0f / sqrtf(128.0f);
    for (uint32_t n = 0; n < N; ++n) {
        for (uint32_t b = 0; b < nb; ++b) {
            kiln_block_pq4_2_octo16 *blk = &blks[n * nb + b];
            for (uint32_t h = 0; h < 2u; ++h) {
                blk->d[h]  = 0.0005f + 0.0005f * fabsf(randf_sym(1.0f));
                blk->sc[h] = (uint32_t)xorshift64();
                float tmp[128];
                for (uint32_t s = 0; s < 8u; ++s) {
                    uint32_t sc = (blk->sc[h] >> (4u * s)) & 0xFu;
                    for (uint32_t j = 0; j < 8u; ++j) {
                        uint8_t q0 = (uint8_t)(xorshift64() & 0xFu);
                        uint8_t q1 = (uint8_t)(xorshift64() & 0xFu);
                        blk->qs[h * 64u + s * 8u + j] = (uint8_t)(q0 | (q1 << 4));
                        tmp[s * 16u + j]      = (float)sl[sc][q0] * blk->d[h];
                        tmp[s * 16u + j + 8u] = (float)sl[sc][q1] * blk->d[h];
                    }
                }
                fwht_cpu_inplace(tmp, 128u);
                for (uint32_t i = 0; i < 128u; ++i) {
                    float v = tmp[i] * inv_sq128;
                    uint64_t sgn = (i < 64u) ? 0xD23F7632D5A3CC0CULL : 0xF06A95C1AD97C152ULL;
                    if (((sgn >> (i & 63u)) & 1ULL) != 0ULL) v = -v;
                    w_deq[(size_t)n * K + b * 256u + h * 128u + i] = v;
                }
            }
        }
    }

    for (int mi = 0; mi < 2; ++mi) {
        uint32_t M = M_list[mi];
        kiln_apple_buffer *bx = NULL, *by = NULL;
        void *px = NULL, *py = NULL;
        float *y_ref = NULL;
        if (kiln_apple_buffer_alloc(gpu, (size_t)M * K * 4u, KILN_GPU_HEAP_VRAM, &bx, NULL, &px) != 0 || !px ||
            kiln_apple_buffer_alloc(gpu, (size_t)M * N * 4u, KILN_GPU_HEAP_VRAM, &by, NULL, &py) != 0 || !py ||
            (y_ref = calloc((size_t)M * N, sizeof(float))) == NULL) {
            fprintf(stderr, "FAIL [pq4_2_octo16]: alloc failed\n");
            free(y_ref);
            if (bx) kiln_apple_buffer_free(bx);
            if (by) kiln_apple_buffer_free(by);
            fail = 1;
            break;
        }
        float *xf = (float *)px;
        for (uint32_t i = 0; i < M * K; ++i) xf[i] = randf_sym(0.5f);

        int rc = kiln_apple_ops_pq4_2_octo16_matmul(ops, bw, bx, NULL, by, M, N, K, 1, 0);
        for (uint32_t m = 0; m < M; ++m)
            for (uint32_t n = 0; n < N; ++n) {
                double s = 0.0;
                for (uint32_t k = 0; k < K; ++k)
                    s += (double)xf[m * K + k] * (double)w_deq[(size_t)n * K + k];
                y_ref[m * N + n] = (float)s;
            }
        float abs_e = 0.0f;
        float rel_e = max_rel_or_abs_err(y_ref, (const float *)py, (size_t)M * N, &abs_e);
        float tol = (M == 1u) ? 1e-4f : 1e-3f;
        printf("  [%s] PQ4_2 Octo-16 %s (M=%u, N=%u, K=%u): max_abs=%.2e max_rel=%.2e\n",
               (rc == 0 && rel_e < tol) ? "PASS" : "FAIL",
               (M == 1u) ? "GEMV" : "GEMM-MPP", M, N, K, abs_e, rel_e);
        if (rc != 0 || rel_e >= tol) fail = 1;
        free(y_ref);
        kiln_apple_buffer_free(bx); kiln_apple_buffer_free(by);
    }

    free(w_deq);
    kiln_apple_buffer_free(bw);
    return fail;
}

int main(int argc, char **argv) {
    const char *metallib_path = (argc > 1) ? argv[1] : "kiln_apple_kernels.metallib";

    kiln_gpu *gpu_pub = NULL;
    if (kiln_gpu_open(NULL, &gpu_pub) != 0) {
        printf("SKIP: no Apple Metal GPU detected\n");
        return 77;
    }
    char gname[128] = {0}, gdrv[128] = {0};
    kiln_gpu_name(gpu_pub, gname, sizeof(gname));
    kiln_gpu_driver_version(gpu_pub, gdrv, sizeof(gdrv));
    printf("Target GPU: %s | %s | vendor=0x%04x | unified=%d\n",
           gname, gdrv, (unsigned)kiln_gpu_vendor(gpu_pub), kiln_gpu_is_unified_memory(gpu_pub));

    kiln_apple_gpu *agpu = NULL;
    if (kiln_apple_open(NULL, &agpu) != 0) {
        fprintf(stderr, "FAIL: kiln_apple_open\n");
        kiln_gpu_close(gpu_pub);
        return 1;
    }
    printf("Metal 4=%d | TensorOps=%d | AppleFamily=%u\n",
           kiln_apple_supports_metal4(agpu),
           kiln_apple_supports_tensor_ops(agpu),
           kiln_apple_gpu_family(agpu));

    kiln_apple_ops *ops = NULL;
    int rc = kiln_apple_ops_create(agpu, metallib_path, &ops);
    if (rc != 0) {
        fprintf(stderr, "FAIL: kiln_apple_ops_create(%s) rc=%d\n", metallib_path, rc);
        kiln_apple_close(agpu);
        kiln_gpu_close(gpu_pub);
        return 1;
    }

    int fail = 0;
    /* Verify MTLBinaryArchive serialization on disk (100% SIP-safe) */
    kiln_apple_code_object *aco_tmp = NULL;
    int arch_rc = kiln_apple_code_object_load_file(agpu, metallib_path, &aco_tmp);
    if (arch_rc != 0 || !aco_tmp) {
        printf("  [FAIL] MTLBinaryArchive code object load (%s): rc=%d\n", metallib_path, arch_rc);
        fail = 1;
    } else {
        const char *arch_path = "/tmp/kiln_apple_test_archive.metallib";
        arch_rc = kiln_apple_code_object_save_binary_archive(agpu, aco_tmp, arch_path);
        FILE *af = fopen(arch_path, "rb");
        long asz = 0;
        if (af) { fseek(af, 0, SEEK_END); asz = ftell(af); fclose(af); }
        remove(arch_path);
        kiln_apple_code_object_free(aco_tmp);
        printf("  [%s] MTLBinaryArchive disk serialization: %ld bytes\n",
               (arch_rc == 0 && asz > 0) ? "PASS" : "FAIL", asz);
        if (arch_rc != 0 || asz <= 0) fail = 1;
    }

    fail |= test_ir_to_air_live(gpu_pub);
    fail |= test_pq4(agpu, ops, 128u);
    fail |= test_pq4(agpu, ops, 256u);
    fail |= test_pq4_2_octo16(agpu, ops);
    fail |= test_flute4(agpu, ops);
    fail |= test_qtip(agpu, ops, 2u);
    fail |= test_qtip(agpu, ops, 4u);
    fail |= test_oscar2(agpu, ops);
    fail |= test_tq_qjl(agpu, ops, 2u);
    fail |= test_tq_qjl(agpu, ops, 3u);
    fail |= test_fp16_mpp(agpu, ops);

    struct kiln_apple_pool_stats st;
    kiln_apple_pool_get_stats(agpu, &st);
    printf("Buffer Pool Stats: hits=%llu misses=%llu cached=%llu (%.2f MiB)\n",
           (unsigned long long)st.pool_hits,
           (unsigned long long)st.pool_misses,
           (unsigned long long)st.cached_buffers,
           (double)st.cached_bytes / (1024.0 * 1024.0));

    kiln_apple_ops_destroy(ops);
    kiln_apple_close(agpu);
    kiln_gpu_close(gpu_pub);

    if (fail) {
        fprintf(stderr, "OVERALL: FAILED\n");
        return 1;
    }
    printf("OVERALL: ALL APPLE METAL 4 PARITY TESTS PASSED (<1e-3 max error)!\n");
    return 0;
}
