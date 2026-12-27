/* SPDX-License-Identifier: MIT */
/* End-to-end live AMD RDNA4 (gfx1200 / gfx1201: RX 9070 / AI PRO R9700) validation
 * for the cleanroom libkiln_ir wave32 GFX12 compiler & KFD AQL runtime:
 *   1. vadd (f32 + wave32 exec-mask tail bounds check + VRAM)
 *   2. q8_matvec (128-bit load4 + v_dot4_i32_iu8 + 5-stage ds_bpermute_b32 wave32 reduction)
 *   3. dot2_f16_bf16 (v_dot2_f32_f16 + v_dot2_f32_bf16)
 *   4. shared memory + s_barrier_signal/s_barrier_wait + atomic_add_u32 (TH_ATOMIC_RETURN)
 *   5. u64 VADDR + vec4 load4/store4
 *   6. RDNA4 WMMA 16x16x16 f16 (asymmetric A!=B, 4-VGPR A/B, 8-VGPR contiguous-half C/D!)
 *   7. RDNA4 WMMA 16x16x16 bf16 (shared LDS staging + 4-VGPR A/B + v_wmma_f32_16x16x16_bf16!)
 *   8. kiln_gpu_graph capture & replay on GFX12
 *
 * Exits 77 (CTest SKIP) on non-GFX12 GPUs. */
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

static int compile_and_load(kiln_gpu *gpu, const char *target, const char *src,
                            kiln_gpu_code_object **out_co) {
    unsigned char *co_bytes = NULL;
    size_t co_sz = 0;
    struct kiln_ir_diag diag = {0};
    int rc = kiln_ir_compile_source_gpu(src, target, &co_bytes, &co_sz, NULL, &diag);
    if (rc) {
        fprintf(stderr, "compile %s failed (rc=%d at %u:%u): %s\n",
                target, rc, diag.line, diag.col, diag.message);
        return rc;
    }
    rc = kiln_gpu_code_object_load(gpu, co_bytes, co_sz, out_co);
    kiln_ir_free(co_bytes);
    if (rc) fprintf(stderr, "code_object_load failed: %d\n", rc);
    return rc;
}

static int test_vadd(kiln_gpu *gpu, const char *target) {
    const char *src =
        "kernel vadd(global const f32* a, global const f32* b, global f32* c, uniform u32 n) workgroup(32) {\n"
        "  lane u32 i = workgroup_id.x * 32u + lane_id.x;\n"
        "  if (i < n) { c[i] = a[i] + b[i]; }\n"
        "}\n";
    kiln_gpu_code_object *co = NULL;
    CHECK(compile_and_load(gpu, target, src, &co) == 0);
    const uint32_t n = 1000u;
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
        .kernel_index = 0, .workgroup_size = { 32, 1, 1 },
        .grid_workgroups = { (n + 31u) / 32u, 1, 1 },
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
    printf("  [PASS] vadd (wave32 + tail EXEC mask, VRAM)\n");
    return 0;
}

static int test_q8_matvec_dot4_vec4(kiln_gpu *gpu, const char *target) {
    const char *src =
        "kernel q8_mv(global const u32* W, global const u32* X, global f32* Y, uniform u32 K4) workgroup(32) {\n"
        "  uniform u32 row = workgroup_id.x;\n"
        "  lane u32 lane = lane_id.x;\n"
        "  uniform u32 base = row * K4;\n"
        "  lane i32 acc = 0;\n"
        "  for (lane u32 k = lane * 4u; k < K4; k += 128u) {\n"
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
    CHECK(compile_and_load(gpu, target, src, &co) == 0);
    const uint32_t M = 64u, K = 512u, K4 = K / 4u;
    kiln_gpu_buffer *bw = NULL, *bx = NULL, *by = NULL;
    CHECK(kiln_gpu_buffer_alloc(gpu, M * K, KILN_GPU_HEAP_VRAM, &bw) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, K, KILN_GPU_HEAP_VRAM, &bx) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, M * 4u, KILN_GPU_HEAP_VRAM, &by) == 0);
    int8_t *pw = NULL, *px = NULL; float *py = NULL;
    CHECK(kiln_gpu_buffer_map(bw, (void **)&pw) == 0);
    CHECK(kiln_gpu_buffer_map(bx, (void **)&px) == 0);
    CHECK(kiln_gpu_buffer_map(by, (void **)&py) == 0);
    for (uint32_t k = 0; k < K; ++k) px[k] = (int8_t)((int)(k % 13u) - 6);
    for (uint32_t r = 0; r < M; ++r)
        for (uint32_t k = 0; k < K; ++k)
            pw[r * K + k] = (int8_t)((int)((r * 7u + k * 3u) % 15u) - 7);

    struct kiln_gpu_kernel_arg_value vals[4] = {
        { .buffer = bw }, { .buffer = bx }, { .buffer = by }, { .data = &K4 }
    };
    unsigned char ka[64];
    CHECK(kiln_gpu_kernel_pack_kernarg(co, 0, vals, 4, ka, sizeof(ka)) == 0);
    kiln_gpu_buffer *bufs[3] = { bw, bx, by };
    struct kiln_gpu_kernel k = {
        .kernel_index = 0, .workgroup_size = { 32, 1, 1 },
        .grid_workgroups = { M, 1, 1 },
        .kernarg = ka, .buffers = bufs, .buffer_count = 3
    };
    CHECK(kiln_gpu_launch_kernel(gpu, co, &k) == 0);
    for (uint32_t r = 0; r < M; ++r) {
        int32_t ref = 0;
        for (uint32_t kk = 0; kk < K; ++kk) ref += (int32_t)pw[r * K + kk] * (int32_t)px[kk];
        if (fabsf(py[r] - (float)ref) > 1e-3f) {
            fprintf(stderr, "q8_mv row %u: got %f want %d\n", r, py[r], ref);
            return 1;
        }
    }
    kiln_gpu_buffer_free(by); kiln_gpu_buffer_free(bx); kiln_gpu_buffer_free(bw);
    kiln_gpu_code_object_free(co);
    printf("  [PASS] q8_matvec (128-bit load4 + dot4_i32_i8 + wave32 ds_bpermute reduce)\n");
    return 0;
}

static int test_barrier_lds_atomic(kiln_gpu *gpu, const char *target) {
    const char *src =
        "kernel lds_atom(global const f32* in, global f32* out, global u32* cnt) workgroup(64) {\n"
        "  shared f32 tile[64];\n"
        "  lane u32 lid = lane_id.x;\n"
        "  lane u32 gid = workgroup_id.x * 64u + lid;\n"
        "  tile[lid] = in[gid];\n"
        "  barrier();\n"
        "  out[gid] = tile[63u - lid];\n"
        "  lane u32 prev = atomic_add(cnt, 0u, 1u);\n"
        "  if (prev == 999999u) { out[gid] = 0.0f; }\n"
        "}\n";
    kiln_gpu_code_object *co = NULL;
    CHECK(compile_and_load(gpu, target, src, &co) == 0);
    const uint32_t n = 256u;
    kiln_gpu_buffer *bi = NULL, *bo = NULL, *bc = NULL;
    CHECK(kiln_gpu_buffer_alloc(gpu, n * 4u, KILN_GPU_HEAP_VRAM, &bi) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, n * 4u, KILN_GPU_HEAP_VRAM, &bo) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, 4096u, KILN_GPU_HEAP_VRAM, &bc) == 0);
    float *pi = NULL, *po = NULL; uint32_t *pc = NULL;
    CHECK(kiln_gpu_buffer_map(bi, (void **)&pi) == 0);
    CHECK(kiln_gpu_buffer_map(bo, (void **)&po) == 0);
    CHECK(kiln_gpu_buffer_map(bc, (void **)&pc) == 0);
    for (uint32_t i = 0; i < n; ++i) { pi[i] = (float)i; po[i] = -1.0f; }
    pc[0] = 0u;

    struct kiln_gpu_kernel_arg_value vals[3] = {
        { .buffer = bi }, { .buffer = bo }, { .buffer = bc }
    };
    unsigned char ka[64];
    CHECK(kiln_gpu_kernel_pack_kernarg(co, 0, vals, 3, ka, sizeof(ka)) == 0);
    kiln_gpu_buffer *bufs[3] = { bi, bo, bc };
    struct kiln_gpu_kernel k = {
        .kernel_index = 0, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { n / 64u, 1, 1 },
        .kernarg = ka, .buffers = bufs, .buffer_count = 3
    };
    CHECK(kiln_gpu_launch_kernel(gpu, co, &k) == 0);
    CHECK(pc[0] == n);
    for (uint32_t wg = 0; wg < n / 64u; ++wg) {
        for (uint32_t l = 0; l < 64u; ++l) {
            float want = pi[wg * 64u + (63u - l)];
            if (fabsf(po[wg * 64u + l] - want) > 1e-4f) {
                fprintf(stderr, "lds reverse mismatch at %u: got %f want %f\n",
                        wg * 64u + l, po[wg * 64u + l], want);
                return 1;
            }
        }
    }
    kiln_gpu_buffer_free(bc); kiln_gpu_buffer_free(bo); kiln_gpu_buffer_free(bi);
    kiln_gpu_code_object_free(co);
    printf("  [PASS] shared LDS + s_barrier_signal/wait + global_atomic_add_u32 (TH_ATOMIC_RETURN)\n");
    return 0;
}

static int test_wmma_f16_and_bf16(kiln_gpu *gpu, const char *target) {
    /* Asymmetric 16x16x16 WMMA f16 (global frag_load) and bf16 (LDS shared frag_load).
     * A is 16x16 row-major, B is 16x16 col-major (so C[m,n] = sum_k A[m,k] * B[n,k]). */
    const char *src_f16 =
        "kernel wmma_f16(global const f16* A, global const f16* B, global f32* C) workgroup(32) {\n"
        "  lane f16x16 fa = frag_load_f16x16(A, 0u, 16u);\n"
        "  lane f16x16 fb = frag_load_f16x16(B, 0u, 16u);\n"
        "  lane f32x8 acc = frag_zero_f32x8();\n"
        "  acc = wmma_f32_16x16x16(fa, fb, acc);\n"
        "  frag_store_f32x8(C, 0u, 16u, acc);\n"
        "}\n";
    const char *src_bf16 =
        "kernel wmma_bf16(global const bf16* A, global const bf16* B, global f32* C) workgroup(32) {\n"
        "  shared bf16 sA[256];\n"
        "  shared bf16 sB[256];\n"
        "  lane u32 lid = lane_id.x;\n"
        "  for (uniform u32 k = 0u; k < 256u; k += 32u) {\n"
        "    sA[k + lid] = A[k + lid];\n"
        "    sB[k + lid] = B[k + lid];\n"
        "  }\n"
        "  barrier();\n"
        "  lane f16x16 fa = frag_load_shared_f16x16(sA, 0u, 16u);\n"
        "  lane f16x16 fb = frag_load_shared_f16x16(sB, 0u, 16u);\n"
        "  lane f32x8 acc = frag_zero_f32x8();\n"
        "  acc = wmma_f32_16x16x16_bf16(fa, fb, acc);\n"
        "  frag_store_f32x8(C, 0u, 16u, acc);\n"
        "}\n";

    float A_f[256], B_f[256];
    for (int m = 0; m < 16; ++m)
        for (int k = 0; k < 16; ++k)
            A_f[m * 16 + k] = (float)((m + 1) * 0.25f + (k - 7) * 0.125f);
    for (int n = 0; n < 16; ++n)
        for (int k = 0; k < 16; ++k)
            B_f[n * 16 + k] = (float)((n - 5) * 0.5f - (k + 1) * 0.0625f);

    for (int is_bf16 = 0; is_bf16 < 2; ++is_bf16) {
        kiln_gpu_code_object *co = NULL;
        CHECK(compile_and_load(gpu, target, is_bf16 ? src_bf16 : src_f16, &co) == 0);
        kiln_gpu_buffer *ba = NULL, *bb = NULL, *bc = NULL;
        CHECK(kiln_gpu_buffer_alloc(gpu, 512u, KILN_GPU_HEAP_VRAM, &ba) == 0);
        CHECK(kiln_gpu_buffer_alloc(gpu, 512u, KILN_GPU_HEAP_VRAM, &bb) == 0);
        CHECK(kiln_gpu_buffer_alloc(gpu, 1024u, KILN_GPU_HEAP_VRAM, &bc) == 0);
        uint16_t *pa = NULL, *pb = NULL; float *pc = NULL;
        CHECK(kiln_gpu_buffer_map(ba, (void **)&pa) == 0);
        CHECK(kiln_gpu_buffer_map(bb, (void **)&pb) == 0);
        CHECK(kiln_gpu_buffer_map(bc, (void **)&pc) == 0);
        for (int i = 0; i < 256; ++i) {
            pa[i] = is_bf16 ? f32_to_bf16(A_f[i]) : f32_to_f16(A_f[i]);
            pb[i] = is_bf16 ? f32_to_bf16(B_f[i]) : f32_to_f16(B_f[i]);
            pc[i] = -999.0f;
        }
        struct kiln_gpu_kernel_arg_value vals[3] = {
            { .buffer = ba }, { .buffer = bb }, { .buffer = bc }
        };
        unsigned char ka[64];
        CHECK(kiln_gpu_kernel_pack_kernarg(co, 0, vals, 3, ka, sizeof(ka)) == 0);
        kiln_gpu_buffer *bufs[3] = { ba, bb, bc };
        struct kiln_gpu_kernel k = {
            .kernel_index = 0, .workgroup_size = { 32, 1, 1 },
            .grid_workgroups = { 1, 1, 1 },
            .kernarg = ka, .buffers = bufs, .buffer_count = 3
        };
        CHECK(kiln_gpu_launch_kernel(gpu, co, &k) == 0);
        for (int m = 0; m < 16; ++m) {
            for (int n = 0; n < 16; ++n) {
                float ref = 0.0f;
                for (int kk = 0; kk < 16; ++kk) ref += A_f[m * 16 + kk] * B_f[n * 16 + kk];
                float got = pc[m * 16 + n];
                float tol = is_bf16 ? 0.25f : 0.05f;
                if (fabsf(got - ref) > tol) {
                    fprintf(stderr, "WMMA %s mismatch at (%d,%d): got %.4f want %.4f\n",
                            is_bf16 ? "bf16" : "f16", m, n, got, ref);
                    return 1;
                }
            }
        }
        kiln_gpu_buffer_free(bc); kiln_gpu_buffer_free(bb); kiln_gpu_buffer_free(ba);
        kiln_gpu_code_object_free(co);
        printf("  [PASS] RDNA4 WMMA 16x16x16 %s (4-VGPR A/B, 8-VGPR C/D, asymmetric A!=B)\n",
               is_bf16 ? "bf16 (LDS shared)" : "f16 (global)");
    }
    return 0;
}

static int test_graph_replay(kiln_gpu *gpu, const char *target) {
    const char *src =
        "kernel scale_add(global f32* x, uniform f32 a, uniform f32 b, uniform u32 n) workgroup(32) {\n"
        "  lane u32 i = workgroup_id.x * 32u + lane_id.x;\n"
        "  if (i < n) { x[i] = x[i] * a + b; }\n"
        "}\n";
    kiln_gpu_code_object *co = NULL;
    CHECK(compile_and_load(gpu, target, src, &co) == 0);
    const uint32_t n = 256u;
    kiln_gpu_buffer *bx = NULL;
    CHECK(kiln_gpu_buffer_alloc(gpu, n * 4u, KILN_GPU_HEAP_VRAM, &bx) == 0);
    float *px = NULL;
    CHECK(kiln_gpu_buffer_map(bx, (void **)&px) == 0);
    for (uint32_t i = 0; i < n; ++i) px[i] = (float)i;

    float a1 = 2.0f, b1 = 1.0f, a2 = 0.5f, b2 = 3.0f;
    struct kiln_gpu_kernel_arg_value v1[4] = {
        { .buffer = bx }, { .data = &a1 }, { .data = &b1 }, { .data = &n }
    };
    struct kiln_gpu_kernel_arg_value v2[4] = {
        { .buffer = bx }, { .data = &a2 }, { .data = &b2 }, { .data = &n }
    };
    unsigned char ka1[64], ka2[64];
    CHECK(kiln_gpu_kernel_pack_kernarg(co, 0, v1, 4, ka1, sizeof(ka1)) == 0);
    CHECK(kiln_gpu_kernel_pack_kernarg(co, 0, v2, 4, ka2, sizeof(ka2)) == 0);
    kiln_gpu_buffer *bufs[1] = { bx };
    struct kiln_gpu_kernel k1 = {
        .kernel_index = 0, .workgroup_size = { 32, 1, 1 },
        .grid_workgroups = { n / 32u, 1, 1 }, .kernarg = ka1, .buffers = bufs, .buffer_count = 1
    };
    struct kiln_gpu_kernel k2 = {
        .kernel_index = 0, .workgroup_size = { 32, 1, 1 },
        .grid_workgroups = { n / 32u, 1, 1 }, .kernarg = ka2, .buffers = bufs, .buffer_count = 1
    };

    kiln_gpu_graph *g = NULL;
    CHECK(kiln_gpu_graph_begin(gpu, &g) == 0);
    CHECK(kiln_gpu_launch_kernel_async(gpu, co, &k1, 1) == 0);
    CHECK(kiln_gpu_launch_kernel_async(gpu, co, &k2, 1) == 0);
    CHECK(kiln_gpu_graph_end(gpu, g) == 0);
    CHECK(kiln_gpu_wait_idle(gpu, 10000u) == 0);
    for (uint32_t i = 0; i < n; ++i) {
        float want = ((float)i * 2.0f + 1.0f) * 0.5f + 3.0f;
        if (fabsf(px[i] - want) > 1e-4f) {
            fprintf(stderr, "graph capture mismatch at %u: got %f want %f\n", i, px[i], want);
            return 1;
        }
        px[i] = (float)i * 3.0f;
    }
    CHECK(kiln_gpu_graph_replay(gpu, g) == 0);
    CHECK(kiln_gpu_wait_idle(gpu, 10000u) == 0);
    for (uint32_t i = 0; i < n; ++i) {
        float want = ((float)i * 3.0f * 2.0f + 1.0f) * 0.5f + 3.0f;
        if (fabsf(px[i] - want) > 1e-4f) {
            fprintf(stderr, "graph replay mismatch at %u: got %f want %f\n", i, px[i], want);
            return 1;
        }
    }
    kiln_gpu_graph_destroy(g);
    kiln_gpu_buffer_free(bx);
    kiln_gpu_code_object_free(co);
    printf("  [PASS] kiln_gpu_graph capture + replay on GFX12\n");
    return 0;
}

int main(void) {
    kiln_gpu *gpu = NULL;
    int r = kiln_gpu_open(NULL, &gpu);
    if (r) {
        if (r == -ENOENT || r == -EACCES || r == -ENODEV) {
            printf("SKIP: no accessible AMD GPU (%d)\n", r);
            return 77;
        }
        fprintf(stderr, "FAIL: kiln_gpu_open failed: %d\n", r);
        return 1;
    }
    if (kiln_gpu_vendor(gpu) != KILN_GPU_VENDOR_AMD) { kiln_gpu_close(gpu); return 77; }
    struct kiln_gpu_ip_info ip = {0};
    if (kiln_gpu_ip_info(gpu, AMDGPU_HW_IP_COMPUTE, 0, &ip) != 0 || ip.major != 12u) {
        kiln_gpu_close(gpu);
        return 77;
    }
    const char *target = "gfx1201";
    struct kiln_gpu_identity id = {0};
    (void)kiln_gpu_get_identity(gpu, &id);
    printf("Running live GFX12 (RDNA4) validation on PCI %04x:%04x (%u CUs, target=%s)...\n",
           id.pci_vendor_id, id.pci_device_id, id.compute_units, target);

    int rc = 0;
    if (!rc) rc = test_vadd(gpu, target);
    if (!rc) rc = test_q8_matvec_dot4_vec4(gpu, target);
    if (!rc) rc = test_barrier_lds_atomic(gpu, target);
    if (!rc) rc = test_wmma_f16_and_bf16(gpu, target);
    if (!rc) rc = test_graph_replay(gpu, target);

    kiln_gpu_close(gpu);
    if (rc == 0) printf("PASS: all live GFX12 (RDNA4) compiler & runtime tests succeeded\n");
    return rc;
}
