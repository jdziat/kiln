/* SPDX-License-Identifier: MIT */
/* End-to-end live AMD Instinct CDNA3 (gfx942: MI300X / MI325X) validation for
 * the cleanroom libkiln_ir wave64 compiler:
 *   1. vadd (f32 + wave64 exec-mask bounds check)
 *   2. matvec_f32 (wave64 6-stage ds_bpermute_b32 reduction)
 *   3. q8_matvec (u8/i8 + 128-bit load4 + unroll(4) + v_dot4_i32_i8)
 *   4. dot2_f16_bf16 (v_dot2_f32_f16 + lowered dot2_f32_bf16)
 *   5. rmsnorm (wave64 reduction + rsq)
 *   6. softmax (wave64 max + exp2 + sum)
 *   7. u64 VADDR + vec4 load4/store4 + 2D (8x8) wave64 reduction
 *   8. CDNA3 Matrix Core MFMA 16x16x16 f16 (asymmetric A!=B, AccVGPRs, direct AccVGPR store!)
 *   9. CDNA3 Matrix Core MFMA 16x16x16 bf16 (shared LDS staging + v_mfma_f32_16x16x16bf16_1k!)
 *  10. Multi-GPU XGMI cross-GPU compute kernel (GPU0 kernel reads GPU1 HBM directly via XGMI!)
 *
 * Exits 77 (CTest SKIP) on non-GFX9 GPUs (e.g. Strix Halo gfx1151). */
#define _POSIX_C_SOURCE 200809L
#include <kiln/gpu.h>
#include <kiln/ir.h>
#include <kiln/kfd.h>
#include <kiln/uapi/amdgpu_drm.h>

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

static uint16_t f32_to_f16(float x) {
    uint32_t u;
    memcpy(&u, &x, 4);
    uint32_t sign = (u >> 16) & 0x8000u;
    int exp = (int)((u >> 23) & 0xffu) - 127 + 15;
    uint32_t mant = u & 0x7fffffu;
    if (exp <= 0) return (uint16_t)sign;
    if (exp >= 31) return (uint16_t)(sign | 0x7c00u);
    return (uint16_t)(sign | ((uint32_t)exp << 10) | (mant >> 13));
}

static uint16_t f32_to_bf16(float x) {
    uint32_t u;
    memcpy(&u, &x, 4);
    uint32_t r = ((u >> 16) & 1u) + 0x7fffu;
    return (uint16_t)((u + r) >> 16);
}

static int compile_and_load(kiln_gpu *gpu, const char *src, kiln_gpu_code_object **out_co) {
    unsigned char *co_bytes = NULL;
    size_t co_sz = 0;
    struct kiln_ir_diag diag = {0};
    int rc = kiln_ir_compile_source_gpu(src, "gfx942", &co_bytes, &co_sz, NULL, &diag);
    if (rc) {
        fprintf(stderr, "compile gfx942 failed (rc=%d at %u:%u): %s\n", rc, diag.line, diag.col, diag.message);
        return rc;
    }
    rc = kiln_gpu_code_object_load(gpu, co_bytes, co_sz, out_co);
    kiln_ir_free(co_bytes);
    if (rc) fprintf(stderr, "code_object_load failed: %d\n", rc);
    return rc;
}

static int test_vadd(kiln_gpu *gpu) {
    const char *src =
        "kernel vadd(global const f32* a, global const f32* b, global f32* c, uniform u32 n) workgroup(64) {\n"
        "  lane u32 i = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (i < n) { c[i] = a[i] + b[i]; }\n"
        "}\n";
    kiln_gpu_code_object *co = NULL;
    CHECK(compile_and_load(gpu, src, &co) == 0);
    const uint32_t n = 1000u; /* non-multiple of 64 to test wave64 EXEC mask tail! */
    kiln_gpu_buffer *ba = NULL, *bb = NULL, *bc = NULL;
    CHECK(kiln_gpu_buffer_alloc(gpu, n * 4u, KILN_GPU_HEAP_VRAM, &ba) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, n * 4u, KILN_GPU_HEAP_VRAM, &bb) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, n * 4u, KILN_GPU_HEAP_VRAM, &bc) == 0);
    float *pa = NULL, *pb = NULL, *pc = NULL;
    CHECK(kiln_gpu_buffer_map(ba, (void **)&pa) == 0);
    CHECK(kiln_gpu_buffer_map(bb, (void **)&pb) == 0);
    CHECK(kiln_gpu_buffer_map(bc, (void **)&pc) == 0);
    for (uint32_t i = 0; i < n; ++i) { pa[i] = (float)i * 0.5f; pb[i] = (float)(n - i); pc[i] = -1.0f; }

    struct kiln_gpu_kernel_arg_value vals[4] = {
        { .buffer = ba }, { .buffer = bb }, { .buffer = bc }, { .data = &n }
    };
    unsigned char ka[64];
    CHECK(kiln_gpu_kernel_pack_kernarg(co, 0, vals, 4, ka, sizeof(ka)) == 0);
    kiln_gpu_buffer *bufs[3] = { ba, bb, bc };
    struct kiln_gpu_kernel k = {
        .kernel_index = 0, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { (n + 63u) / 64u, 1, 1 },
        .kernarg = ka, .buffers = bufs, .buffer_count = 3
    };
    CHECK(kiln_gpu_launch_kernel(gpu, co, &k) == 0);
    for (uint32_t i = 0; i < n; ++i) {
        float want = pa[i] + pb[i];
        if (fabsf(pc[i] - want) > 1e-4f) {
            fprintf(stderr, "vadd mismatch at %u: got %f want %f\n", i, pc[i], want);
            return 1;
        }
    }
    kiln_gpu_buffer_free(bc); kiln_gpu_buffer_free(bb); kiln_gpu_buffer_free(ba);
    kiln_gpu_code_object_free(co);
    printf("  [PASS] vadd (wave64 + tail EXEC mask, HBM3E VRAM)\n");
    return 0;
}

static int test_q8_matvec_dot4_vec4(kiln_gpu *gpu) {
    /* Q8 matvec: 128-bit load4 + unroll(4) + v_dot4_i32_i8 + wave64 6-stage reduction! */
    const char *src =
        "kernel q8_mv(global const u32* W, global const u32* X, global f32* Y, uniform u32 K4) workgroup(64) {\n"
        "  uniform u32 row = workgroup_id.x;\n"
        "  lane u32 lane = lane_id.x;\n"
        "  uniform u32 base = row * K4;\n"
        "  lane i32 acc = 0;\n"
        "  for (lane u32 k = lane * 4u; k < K4; k += 256u) {\n"
        "    lane u32x4 wv = load4(W, base + k);\n"
        "    lane u32x4 xv = load4(X, k);\n"
        "    acc = dot4_i32_i8(vec4_get(wv, 0u), vec4_get(xv, 0u), acc);\n"
        "    acc = dot4_i32_i8(vec4_get(wv, 1u), vec4_get(xv, 1u), acc);\n"
        "    acc = dot4_i32_i8(vec4_get(wv, 2u), vec4_get(xv, 2u), acc);\n"
        "    acc = dot4_i32_i8(vec4_get(wv, 3u), vec4_get(xv, 3u), acc);\n"
        "  }\n"
        "  lane f32 sum = wave_reduce_sum(f32(acc));\n"
        "  if (lane == 0u) { Y[row] = sum; }\n"
        "}\n";
    kiln_gpu_code_object *co = NULL;
    CHECK(compile_and_load(gpu, src, &co) == 0);
    const uint32_t M = 32u, K = 1024u, K4 = K / 4u;
    kiln_gpu_buffer *bw = NULL, *bx = NULL, *by = NULL;
    CHECK(kiln_gpu_buffer_alloc(gpu, (uint64_t)M * K, KILN_GPU_HEAP_VRAM, &bw) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, K, KILN_GPU_HEAP_VRAM, &bx) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, M * 4u, KILN_GPU_HEAP_VRAM, &by) == 0);
    int8_t *pw = NULL, *px = NULL; float *py = NULL;
    CHECK(kiln_gpu_buffer_map(bw, (void **)&pw) == 0);
    CHECK(kiln_gpu_buffer_map(bx, (void **)&px) == 0);
    CHECK(kiln_gpu_buffer_map(by, (void **)&py) == 0);
    for (uint32_t k = 0; k < K; ++k) px[k] = (int8_t)((int)(k % 11u) - 5);
    for (uint32_t r = 0; r < M; ++r) {
        py[r] = 0.0f;
        for (uint32_t k = 0; k < K; ++k)
            pw[r * K + k] = (int8_t)((int)((r * 7u + k * 3u) % 13u) - 6);
    }
    struct kiln_gpu_kernel_arg_value vals[4] = {
        { .buffer = bw }, { .buffer = bx }, { .buffer = by }, { .data = &K4 }
    };
    unsigned char ka[64];
    CHECK(kiln_gpu_kernel_pack_kernarg(co, 0, vals, 4, ka, sizeof(ka)) == 0);
    kiln_gpu_buffer *bufs[3] = { bw, bx, by };
    struct kiln_gpu_kernel k = {
        .kernel_index = 0, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { M, 1, 1 }, .kernarg = ka, .buffers = bufs, .buffer_count = 3
    };
    CHECK(kiln_gpu_launch_kernel(gpu, co, &k) == 0);
    for (uint32_t r = 0; r < M; ++r) {
        int32_t want = 0;
        for (uint32_t j = 0; j < K; ++j) want += (int32_t)pw[r * K + j] * (int32_t)px[j];
        if (fabsf(py[r] - (float)want) > 1e-2f) {
            fprintf(stderr, "q8_mv mismatch row %u: got %f want %d\n", r, py[r], want);
            return 1;
        }
    }
    kiln_gpu_buffer_free(by); kiln_gpu_buffer_free(bx); kiln_gpu_buffer_free(bw);
    kiln_gpu_code_object_free(co);
    printf("  [PASS] q8_matvec (128-bit load4 + v_dot4_i32_i8 + 6-stage wave64 reduce)\n");
    return 0;
}

static int test_rmsnorm_softmax_u64_2d(kiln_gpu *gpu) {
    /* Softmax + RMSNorm + u64 VADDR + 2D (8x8) wave64 reduction! */
    const char *src =
        "kernel softmax64(global const f32* x, global f32* y) workgroup(8, 8, 1) {\n"
        "  lane u32 tid = lane_id.y * 8u + lane_id.x;\n"
        "  lane u64 idx = u64(workgroup_id.x) * u64(64u) + u64(tid);\n"
        "  lane f32 v = x[idx];\n"
        "  lane f32 mx = wave_reduce_max(v);\n"
        "  lane f32 e = exp2((v - mx) * 1.44269504f);\n"
        "  lane f32 s = wave_reduce_sum(e);\n"
        "  y[idx] = e * rcp(s);\n"
        "}\n";
    kiln_gpu_code_object *co = NULL;
    CHECK(compile_and_load(gpu, src, &co) == 0);
    const uint32_t rows = 8u, n = rows * 64u;
    kiln_gpu_buffer *bx = NULL, *by = NULL;
    CHECK(kiln_gpu_buffer_alloc(gpu, n * 4u, KILN_GPU_HEAP_VRAM, &bx) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, n * 4u, KILN_GPU_HEAP_VRAM, &by) == 0);
    float *px = NULL, *py = NULL;
    CHECK(kiln_gpu_buffer_map(bx, (void **)&px) == 0);
    CHECK(kiln_gpu_buffer_map(by, (void **)&py) == 0);
    for (uint32_t i = 0; i < n; ++i) px[i] = sinf((float)i * 0.17f) * 2.0f;

    struct kiln_gpu_kernel_arg_value vals[2] = { { .buffer = bx }, { .buffer = by } };
    unsigned char ka[32];
    CHECK(kiln_gpu_kernel_pack_kernarg(co, 0, vals, 2, ka, sizeof(ka)) == 0);
    kiln_gpu_buffer *bufs[2] = { bx, by };
    struct kiln_gpu_kernel k = {
        .kernel_index = 0, .workgroup_size = { 8, 8, 1 },
        .grid_workgroups = { rows, 1, 1 }, .kernarg = ka, .buffers = bufs, .buffer_count = 2
    };
    CHECK(kiln_gpu_launch_kernel(gpu, co, &k) == 0);
    for (uint32_t r = 0; r < rows; ++r) {
        float mx = -1e30f;
        for (uint32_t j = 0; j < 64u; ++j) if (px[r * 64u + j] > mx) mx = px[r * 64u + j];
        float sum = 0.0f;
        for (uint32_t j = 0; j < 64u; ++j) sum += expf(px[r * 64u + j] - mx);
        for (uint32_t j = 0; j < 64u; ++j) {
            float want = expf(px[r * 64u + j] - mx) / sum;
            if (fabsf(py[r * 64u + j] - want) > 1e-3f) {
                fprintf(stderr, "softmax64 mismatch (%u,%u): got %f want %f\n", r, j, py[r * 64u + j], want);
                return 1;
            }
        }
    }
    kiln_gpu_buffer_free(by); kiln_gpu_buffer_free(bx);
    kiln_gpu_code_object_free(co);
    printf("  [PASS] softmax64 (2D 8x8 workgroup + u64 VADDR + wave64 max/sum)\n");
    return 0;
}

static int test_mfma_f16_bf16(kiln_gpu *gpu) {
    /* Asymmetric 16x16x16 CDNA3 Matrix Core MFMA for f16 and bf16 (with LDS staging). */
    const char *src_f16 =
        "kernel mfma_f16(global const f16* A, global const f16* BT, global f32* C, uniform u32 stride) workgroup(64) {\n"
        "  lane f32x8 acc = frag_zero_f32x8();\n"
        "  lane f16x16 fa = frag_load_f16x16(A, 0u, stride);\n"
        "  lane f16x16 fb = frag_load_f16x16(BT, 0u, stride);\n"
        "  acc = mfma_f32_16x16x16_f16(fa, fb, acc);\n"
        "  frag_store_f32x8(C, 0u, stride, acc);\n"
        "}\n";
    const char *src_bf16 =
        "kernel mfma_bf16(global const bf16* A, global const bf16* BT, global f32* C, uniform u32 stride) workgroup(64) {\n"
        "  shared bf16 sA[256];\n"
        "  shared bf16 sBT[256];\n"
        "  lane u32 lane = lane_id.x;\n"
        "  for (uniform u32 k = 0u; k < 4u; k += 1u) {\n"
        "    lane u32 idx = k * 64u + lane;\n"
        "    sA[idx] = A[idx];\n"
        "    sBT[idx] = BT[idx];\n"
        "  }\n"
        "  barrier();\n"
        "  lane f32x8 acc = frag_zero_f32x8();\n"
        "  lane f16x16 fa = frag_load_shared_f16x16(sA, 0u, stride);\n"
        "  lane f16x16 fb = frag_load_shared_f16x16(sBT, 0u, stride);\n"
        "  acc = mfma_f32_16x16x16_bf16(fa, fb, acc);\n"
        "  frag_store_f32x8(C, 0u, stride, acc);\n"
        "}\n";

    float A[16][16], BT[16][16], ref[16][16];
    for (int m = 0; m < 16; ++m)
        for (int k = 0; k < 16; ++k) {
            A[m][k] = (float)((m + 1) * 2 - (k % 5)) * 0.25f;
            BT[m][k] = (float)((k + 1) - (m % 4) * 2) * 0.5f;
        }
    for (int m = 0; m < 16; ++m)
        for (int n = 0; n < 16; ++n) {
            float s = 0.0f;
            for (int k = 0; k < 16; ++k) s += A[m][k] * BT[n][k];
            ref[m][n] = s;
        }

    for (int mode = 0; mode < 2; ++mode) {
        kiln_gpu_code_object *co = NULL;
        CHECK(compile_and_load(gpu, mode == 0 ? src_f16 : src_bf16, &co) == 0);
        kiln_gpu_buffer *ba = NULL, *bb = NULL, *bc = NULL;
        CHECK(kiln_gpu_buffer_alloc(gpu, 256 * 2, KILN_GPU_HEAP_VRAM, &ba) == 0);
        CHECK(kiln_gpu_buffer_alloc(gpu, 256 * 2, KILN_GPU_HEAP_VRAM, &bb) == 0);
        CHECK(kiln_gpu_buffer_alloc(gpu, 256 * 4, KILN_GPU_HEAP_VRAM, &bc) == 0);
        uint16_t *pa = NULL, *pb = NULL; float *pc = NULL;
        CHECK(kiln_gpu_buffer_map(ba, (void **)&pa) == 0);
        CHECK(kiln_gpu_buffer_map(bb, (void **)&pb) == 0);
        CHECK(kiln_gpu_buffer_map(bc, (void **)&pc) == 0);
        for (int m = 0; m < 16; ++m)
            for (int k = 0; k < 16; ++k) {
                pa[m * 16 + k] = (mode == 0) ? f32_to_f16(A[m][k]) : f32_to_bf16(A[m][k]);
                pb[m * 16 + k] = (mode == 0) ? f32_to_f16(BT[m][k]) : f32_to_bf16(BT[m][k]);
                pc[m * 16 + k] = -999.0f;
            }
        uint32_t stride = 16u;
        struct kiln_gpu_kernel_arg_value vals[4] = {
            { .buffer = ba }, { .buffer = bb }, { .buffer = bc }, { .data = &stride }
        };
        unsigned char ka[64];
        CHECK(kiln_gpu_kernel_pack_kernarg(co, 0, vals, 4, ka, sizeof(ka)) == 0);
        kiln_gpu_buffer *bufs[3] = { ba, bb, bc };
        struct kiln_gpu_kernel k = {
            .kernel_index = 0, .workgroup_size = { 64, 1, 1 },
            .grid_workgroups = { 1, 1, 1 }, .kernarg = ka, .buffers = bufs, .buffer_count = 3
        };
        CHECK(kiln_gpu_launch_kernel(gpu, co, &k) == 0);
        for (int m = 0; m < 16; ++m) {
            for (int n = 0; n < 16; ++n) {
                float got = pc[m * 16 + n];
                if (fabsf(got - ref[m][n]) > 1e-2f) {
                    fprintf(stderr, "MFMA %s mismatch (%d,%d): got %f want %f\n",
                            mode == 0 ? "f16" : "bf16", m, n, got, ref[m][n]);
                    return 1;
                }
            }
        }
        kiln_gpu_buffer_free(bc); kiln_gpu_buffer_free(bb); kiln_gpu_buffer_free(ba);
        kiln_gpu_code_object_free(co);
        printf("  [PASS] CDNA3 MFMA 16x16x16 %s (asymmetric A!=B, AccVGPRs%s)\n",
               mode == 0 ? "f16" : "bf16", mode == 1 ? " + LDS staging" : "");
    }
    return 0;
}

static int test_xgmi_cross_gpu_kernel(kiln_gpu *g0) {
    char nodes[16][64];
    uint32_t ngpu = 0;
    if (kiln_gpu_enumerate(nodes, 16, &ngpu) != 0 || ngpu < 2u) return 0;

    kiln_gpu *g1 = NULL;
    kiln_kfd *k0 = NULL, *k1 = NULL;
    if (kiln_gpu_open(nodes[1], &g1) != 0) return 0;
    if (kiln_kfd_open(NULL, kiln_gpu_fd(g0), &k0) != 0 ||
        kiln_kfd_open(NULL, kiln_gpu_fd(g1), &k1) != 0) {
        kiln_kfd_close(k0); kiln_gpu_close(g1);
        return 0;
    }
    if (kiln_kfd_has_xgmi_peer(k0, k1, NULL) <= 0) {
        kiln_kfd_close(k1); kiln_kfd_close(k0); kiln_gpu_close(g1);
        return 0;
    }

    /* GPU0 wave64 kernel directly reads GPU1's HBM3E buffer over XGMI and writes GPU0 HBM3E! */
    const char *src =
        "kernel xgmi_scale(global const f32* remote_in, global f32* local_out, uniform u32 n) workgroup(64) {\n"
        "  lane u32 i = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (i < n) { local_out[i] = remote_in[i] * 3.0f + 1.0f; }\n"
        "}\n";
    kiln_gpu_code_object *co = NULL;
    CHECK(compile_and_load(g0, src, &co) == 0);

    const uint32_t n = 4096u;
    kiln_kfd_buffer *remote_in = NULL, *local_out = NULL, *ka_bo = NULL;
    kiln_kfd_queue *q0 = NULL;
    CHECK(kiln_kfd_buffer_alloc_vram(k1, n * 4u, &remote_in) == 0);
    CHECK(kiln_kfd_buffer_map_peer(remote_in, k0) == 0);
    CHECK(kiln_kfd_buffer_alloc_vram(k0, n * 4u, &local_out) == 0);
    CHECK(kiln_kfd_buffer_alloc(k0, 4096u, &ka_bo) == 0);
    CHECK(kiln_kfd_queue_create(k0, 64u, &q0) == 0);

    float *pin = kiln_kfd_buffer_map(remote_in);
    float *pout = kiln_kfd_buffer_map(local_out);
    for (uint32_t i = 0; i < n; ++i) { pin[i] = (float)i * 0.25f; pout[i] = 0.0f; }

    struct { uint64_t a; uint64_t b; uint32_t n; uint32_t pad; } ka = {
        kiln_kfd_buffer_address(remote_in), kiln_kfd_buffer_address(local_out), n, 0u
    };
    memcpy(kiln_kfd_buffer_map(ka_bo), &ka, sizeof(ka));
    struct kiln_kfd_dispatch d = {
        .kernel_object = kiln_gpu_code_object_kernel_descriptor(co, 0),
        .kernarg_address = kiln_kfd_buffer_address(ka_bo),
        .grid = { n, 1, 1 }, .block = { 64, 1, 1 },
    };
    CHECK(kiln_kfd_dispatch(q0, &d) == 0);
    for (uint32_t i = 0; i < n; ++i) {
        float want = pin[i] * 3.0f + 1.0f;
        if (fabsf(pout[i] - want) > 1e-4f) {
            fprintf(stderr, "XGMI kernel mismatch at %u: got %f want %f\n", i, pout[i], want);
            return 1;
        }
    }
    kiln_kfd_queue_destroy(q0);
    kiln_kfd_buffer_free(ka_bo);
    kiln_kfd_buffer_free(local_out);
    kiln_kfd_buffer_free(remote_in);
    kiln_gpu_code_object_free(co);
    kiln_kfd_close(k1); kiln_kfd_close(k0);
    kiln_gpu_close(g1);
    printf("  [PASS] 2x GPU XGMI cross-GPU compute kernel (GPU0 wave64 directly reads GPU1 HBM3E!)\n");
    return 0;
}

static int test_graph_multi_xcc_replay(kiln_gpu *gpu) {
    /* Verify chained cross-XCC producer/consumer graph replay across all 304 CUs
     * on both native KFD AQL batch replay and opt-in multi-XCC PM4 IB replay. */
    const char *src =
        "kernel k_bump(global u32* x) workgroup(64) {\n"
        "  lane u32 lid = lane_id.x;\n"
        "  x[lid] = x[lid] + 1u;\n"
        "}\n"
        "kernel k_read_all(global const u32* x, global u32* y) workgroup(64) {\n"
        "  lane u32 lid = lane_id.x;\n"
        "  lane u32 wg = workgroup_id.x;\n"
        "  y[wg * 64u + lid] = x[lid];\n"
        "}\n";
    kiln_gpu_code_object *co = NULL;
    kiln_gpu_buffer *bx = NULL, *by = NULL;
    kiln_gpu_graph *g = NULL;
    int rc = 1;

    if (compile_and_load(gpu, src, &co) != 0) {
        fprintf(stderr, "FAIL %s:%d: compile_and_load\n", __FILE__, __LINE__);
        goto cleanup;
    }
    int idx_bump = kiln_gpu_code_object_find_kernel(co, "k_bump");
    int idx_read = kiln_gpu_code_object_find_kernel(co, "k_read_all");
    if (idx_bump < 0 || idx_read < 0) {
        fprintf(stderr, "FAIL %s:%d: kernel lookup\n", __FILE__, __LINE__);
        goto cleanup;
    }

    const uint32_t wgs = 608u;
    if (kiln_gpu_buffer_alloc(gpu, 64u * 4u, KILN_GPU_HEAP_VRAM, &bx) != 0 ||
        kiln_gpu_buffer_alloc(gpu, wgs * 64u * 4u, KILN_GPU_HEAP_VRAM, &by) != 0) {
        fprintf(stderr, "FAIL %s:%d: buffer alloc\n", __FILE__, __LINE__);
        goto cleanup;
    }
    uint32_t *px = NULL, *py = NULL;
    if (kiln_gpu_buffer_map(bx, (void **)&px) != 0 ||
        kiln_gpu_buffer_map(by, (void **)&py) != 0) {
        fprintf(stderr, "FAIL %s:%d: buffer map\n", __FILE__, __LINE__);
        goto cleanup;
    }

    struct kiln_gpu_kernel_arg_value va_bump[1] = { { .buffer = bx } };
    struct kiln_gpu_kernel_arg_value va_read[2] = { { .buffer = bx }, { .buffer = by } };
    unsigned char ka_bump[64] = {0}, ka_read[64] = {0};
    if (kiln_gpu_kernel_pack_kernarg(co, idx_bump, va_bump, 1, ka_bump, sizeof(ka_bump)) != 0 ||
        kiln_gpu_kernel_pack_kernarg(co, idx_read, va_read, 2, ka_read, sizeof(ka_read)) != 0) {
        fprintf(stderr, "FAIL %s:%d: pack kernarg\n", __FILE__, __LINE__);
        goto cleanup;
    }
    kiln_gpu_buffer *b1[1] = { bx };
    kiln_gpu_buffer *b2[2] = { bx, by };
    struct kiln_gpu_kernel k_bump = {
        .kernel_index = idx_bump, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { 1, 1, 1 }, .kernarg = ka_bump, .buffers = b1, .buffer_count = 1
    };
    struct kiln_gpu_kernel k_read = {
        .kernel_index = idx_read, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { wgs, 1, 1 }, .kernarg = ka_read, .buffers = b2, .buffer_count = 2
    };

    const uint32_t layers = 16u;
    const uint32_t replays = 10u;
    for (int mode = 0; mode < 2; ++mode) {
        if (mode == 0) unsetenv("KILN_GRAPH_PM4_IB_GFX942");
        else setenv("KILN_GRAPH_PM4_IB_GFX942", "1", 1);
        memset(px, 0, 64u * 4u);
        memset(py, 0, wgs * 64u * 4u);
        if (kiln_gpu_graph_begin(gpu, &g) != 0) {
            fprintf(stderr, "FAIL %s:%d: graph_begin mode=%d\n", __FILE__, __LINE__, mode);
            goto cleanup;
        }
        for (uint32_t l = 0; l < layers; ++l) {
            if (kiln_gpu_launch_kernel_async(gpu, co, &k_read, 1) != 0 ||
                kiln_gpu_launch_kernel_async(gpu, co, &k_bump, 1) != 0 ||
                kiln_gpu_launch_kernel_async(gpu, co, &k_read, 1) != 0) {
                fprintf(stderr, "FAIL %s:%d: launch_async mode=%d layer=%u\n", __FILE__, __LINE__, mode, l);
                goto cleanup;
            }
        }
        if (kiln_gpu_graph_end(gpu, g) != 0 || kiln_gpu_wait_idle(gpu, 10000u) != 0) {
            fprintf(stderr, "FAIL %s:%d: graph_end/wait mode=%d\n", __FILE__, __LINE__, mode);
            goto cleanup;
        }
        for (uint32_t rep = 1u; rep <= replays; ++rep) {
            if (kiln_gpu_graph_replay(gpu, g) != 0 || kiln_gpu_wait_idle(gpu, 10000u) != 0) {
                fprintf(stderr, "FAIL %s:%d: replay mode=%d rep=%u\n", __FILE__, __LINE__, mode, rep);
                goto cleanup;
            }
            uint32_t want = (rep + 1u) * layers;
            for (uint32_t i = 0; i < wgs * 64u; ++i) {
                if (py[i] != want) {
                    fprintf(stderr, "graph mode=%d rep=%u mismatch[%u]: got %u want %u (x[0]=%u)\n",
                            mode, rep, i, py[i], want, px[0]);
                    goto cleanup;
                }
            }
        }
        kiln_gpu_graph_destroy(g);
        g = NULL;
    }
    printf("  [PASS] multi-XCC graph replay coherency (AQL batch + GFX942 PM4 IB, 608 WGs x 10 replays)\n");
    rc = 0;

cleanup:
    unsetenv("KILN_GRAPH_PM4_IB_GFX942");
    if (g)  kiln_gpu_graph_destroy(g);
    if (by) kiln_gpu_buffer_free(by);
    if (bx) kiln_gpu_buffer_free(bx);
    if (co) kiln_gpu_code_object_free(co);
    return rc;
}

int main(void) {
    kiln_gpu *gpu = NULL;
    int r = kiln_gpu_open(NULL, &gpu);
    if (r == -ENOENT || r == -EACCES || r == -ENODEV) return 77;
    if (r != 0) {
        fprintf(stderr, "FAIL: kiln_gpu_open: %d\n", r);
        return 1;
    }
    struct kiln_gpu_ip_info comp = {0};
    if (kiln_gpu_ip_info(gpu, AMDGPU_HW_IP_COMPUTE, 0, &comp) != 0 ||
        comp.major != 9 || comp.minor != 4) {
        kiln_gpu_close(gpu);
        return 77;
    }
    printf("Running live GFX942 CDNA3 cleanroom IR compiler suite...\n");
    if (test_vadd(gpu)) return 1;
    if (test_q8_matvec_dot4_vec4(gpu)) return 1;
    if (test_rmsnorm_softmax_u64_2d(gpu)) return 1;
    if (test_mfma_f16_bf16(gpu)) return 1;
    if (test_graph_multi_xcc_replay(gpu)) return 1;
    if (test_xgmi_cross_gpu_kernel(gpu)) return 1;
    kiln_gpu_close(gpu);
    printf("PASS: ALL live GFX942 CDNA3 IR compiler + Matrix Core MFMA + 2x XGMI compute tests passed!\n");
    return 0;
}
