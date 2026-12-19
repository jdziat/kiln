/* SPDX-License-Identifier: MIT */
/* Live GFX11 GPU hardware verification & benchmark suite for libamdoss_ir.
 * Exits 77 (CTest SKIP) when no usable AMD GPU is present. */
#include "amdoss/gpu.h"
#include "amdoss/ir.h"
#include "amdoss/uapi/amdgpu_drm.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_us(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec * 1e-3;
}

static uint16_t f32_to_bf16_rne(float f) {
    uint32_t bits;
    memcpy(&bits, &f, sizeof(bits));
    uint32_t lsb = (bits >> 16) & 1u;
    return (uint16_t)((bits + 0x7fffu + lsb) >> 16);
}

static float bf16_to_f32(uint16_t h) {
    uint32_t bits = (uint32_t)h << 16;
    float f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

static int compile_and_load(amdoss_gpu *gpu, const char *name, const char *src,
                            amdoss_gpu_code_object **out_obj, int *out_idx) {
    unsigned char *co = NULL;
    size_t co_sz = 0u;
    struct amdoss_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    int rc = amdoss_ir_compile_source_gfx11(src, "gfx1151", &co, &co_sz, NULL, &diag);
    if (rc != 0) {
        fprintf(stderr, "FAIL [%s]: compile rc=%d at %u:%u: %s\n",
                name, rc, diag.line, diag.col, diag.message);
        return -1;
    }
    rc = amdoss_gpu_code_object_load(gpu, co, (uint64_t)co_sz, out_obj);
    amdoss_ir_free(co);
    if (rc != 0) {
        fprintf(stderr, "FAIL [%s]: code_object_load rc=%d\n", name, rc);
        return -1;
    }
    *out_idx = amdoss_gpu_code_object_find_kernel(*out_obj, name);
    if (*out_idx < 0) {
        fprintf(stderr, "FAIL [%s]: find_kernel rc=%d\n", name, *out_idx);
        amdoss_gpu_code_object_free(*out_obj);
        *out_obj = NULL;
        return -1;
    }
    return 0;
}

static int test_vadd(amdoss_gpu *gpu) {
    const uint32_t N = 100003u;
    const char *src =
        "kernel vadd(global const f32* a, global const f32* b, global f32* c, uniform u32 n) workgroup(64) {\n"
        "  lane u32 i = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (i < n) { c[i] = a[i] + b[i]; }\n"
        "}\n";
    amdoss_gpu_code_object *obj = NULL;
    int idx = -1;
    if (compile_and_load(gpu, "vadd", src, &obj, &idx)) return 1;

    amdoss_gpu_buffer *a = NULL, *b = NULL, *c = NULL;
    void *map = NULL;
    int rc = 1;
    if (amdoss_gpu_buffer_alloc(gpu, (uint64_t)N * 4u, AMDOSS_GPU_HEAP_GTT, &a) ||
        amdoss_gpu_buffer_alloc(gpu, (uint64_t)N * 4u, AMDOSS_GPU_HEAP_GTT, &b) ||
        amdoss_gpu_buffer_alloc(gpu, (uint64_t)(N + 1u) * 4u, AMDOSS_GPU_HEAP_VRAM, &c)) goto done;

    if (amdoss_gpu_buffer_map(a, &map)) goto done;
    for (uint32_t i = 0; i < N; ++i) ((float *)map)[i] = (float)(i % 97u) * 0.25f;
    amdoss_gpu_buffer_unmap(a);

    if (amdoss_gpu_buffer_map(b, &map)) goto done;
    for (uint32_t i = 0; i < N; ++i) ((float *)map)[i] = (float)((i * 7u) % 53u) * -0.5f;
    amdoss_gpu_buffer_unmap(b);

    if (amdoss_gpu_buffer_map(c, &map)) goto done;
    memset(map, 0xcd, (size_t)(N + 1u) * 4u);
    amdoss_gpu_buffer_unmap(c);

    unsigned char karg[64];
    uint32_t nval = N;
    struct amdoss_gpu_kernel_arg_value vals[] = {
        { .buffer = a }, { .buffer = b }, { .buffer = c }, { .data = &nval }
    };
    if (amdoss_gpu_kernel_pack_kernarg(obj, idx, vals, 4u, karg, sizeof(karg))) goto done;
    amdoss_gpu_buffer *bufs[] = { a, b, c };
    struct amdoss_gpu_kernel k = {
        .kernel_index = idx, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { (N + 63u) / 64u, 1, 1 },
        .kernarg = karg, .buffers = bufs, .buffer_count = 3u
    };
    if (amdoss_gpu_launch_kernel(gpu, obj, &k)) goto done;

    amdoss_gpu_buffer_map(c, &map);
    for (uint32_t i = 0; i < N; ++i) {
        float want = (float)(i % 97u) * 0.25f + (float)((i * 7u) % 53u) * -0.5f;
        if (((float *)map)[i] != want) {
            fprintf(stderr, "FAIL [vadd]: c[%u] = %g, want %g\n", i, ((float *)map)[i], want);
            amdoss_gpu_buffer_unmap(c);
            goto done;
        }
    }
    if (((uint32_t *)map)[N] != 0xcdcdcdcdu) {
        fprintf(stderr, "FAIL [vadd]: canary overwritten\n");
        amdoss_gpu_buffer_unmap(c);
        goto done;
    }
    amdoss_gpu_buffer_unmap(c);
    printf("PASS [gpu] vadd (%u elements)\n", N);
    rc = 0;
done:
    amdoss_gpu_code_object_free(obj);
    amdoss_gpu_buffer_free(c);
    amdoss_gpu_buffer_free(b);
    amdoss_gpu_buffer_free(a);
    return rc;
}

static int test_matvec_and_bench(amdoss_gpu *gpu, const char *handwritten_co_path) {
    const uint32_t ROWS = 997u, COLS = 96u;
    const char *src =
        "kernel matvec(global const f32* a, global const f32* x, global f32* y,\n"
        "              uniform u32 cols, uniform u32 rows) workgroup(64) {\n"
        "  lane u32 row = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (row < rows) {\n"
        "    lane f32 acc = 0.0f;\n"
        "    lane u32 base = row * cols;\n"
        "    for (uniform u32 k = 0u; k < cols; k += 1u) {\n"
        "      acc += a[base + k] * x[k];\n"
        "    }\n"
        "    y[row] = acc;\n"
        "  }\n"
        "}\n";
    amdoss_gpu_code_object *obj = NULL, *ref_obj = NULL;
    int idx = -1, ref_idx = -1;
    if (compile_and_load(gpu, "matvec", src, &obj, &idx)) return 1;

    amdoss_gpu_buffer *a = NULL, *x = NULL, *y = NULL;
    void *map = NULL;
    int rc = 1;
    if (amdoss_gpu_buffer_alloc(gpu, (uint64_t)ROWS * COLS * 4u, AMDOSS_GPU_HEAP_GTT, &a) ||
        amdoss_gpu_buffer_alloc(gpu, (uint64_t)COLS * 4u, AMDOSS_GPU_HEAP_GTT, &x) ||
        amdoss_gpu_buffer_alloc(gpu, (uint64_t)(ROWS + 1u) * 4u, AMDOSS_GPU_HEAP_VRAM, &y)) goto done;

    amdoss_gpu_buffer_map(a, &map);
    for (uint32_t i = 0; i < ROWS; ++i)
        for (uint32_t k = 0; k < COLS; ++k)
            ((float *)map)[i * COLS + k] = (float)((int)((i * 5u + k * 3u) % 11u) - 5);
    amdoss_gpu_buffer_unmap(a);

    amdoss_gpu_buffer_map(x, &map);
    for (uint32_t k = 0; k < COLS; ++k) ((float *)map)[k] = (float)((int)((k * 7u) % 13u) - 6);
    amdoss_gpu_buffer_unmap(x);

    amdoss_gpu_buffer_map(y, &map);
    memset(map, 0xcd, (size_t)(ROWS + 1u) * 4u);
    amdoss_gpu_buffer_unmap(y);

    unsigned char karg[64];
    uint32_t kv = COLS, rv = ROWS;
    struct amdoss_gpu_kernel_arg_value vals[] = {
        { .buffer = a }, { .buffer = x }, { .buffer = y }, { .data = &kv }, { .data = &rv }
    };
    if (amdoss_gpu_kernel_pack_kernarg(obj, idx, vals, 5u, karg, sizeof(karg))) goto done;
    amdoss_gpu_buffer *bufs[] = { a, x, y };
    struct amdoss_gpu_kernel k = {
        .kernel_index = idx, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { (ROWS + 63u) / 64u, 1, 1 },
        .kernarg = karg, .buffers = bufs, .buffer_count = 3u
    };
    if (amdoss_gpu_launch_kernel(gpu, obj, &k)) goto done;

    amdoss_gpu_buffer_map(y, &map);
    for (uint32_t i = 0; i < ROWS; ++i) {
        int want = 0;
        for (uint32_t col = 0; col < COLS; ++col)
            want += ((int)((i * 5u + col * 3u) % 11u) - 5) * ((int)((col * 7u) % 13u) - 6);
        if (((float *)map)[i] != (float)want) {
            fprintf(stderr, "FAIL [matvec]: y[%u] = %g, want %d\n", i, ((float *)map)[i], want);
            amdoss_gpu_buffer_unmap(y);
            goto done;
        }
    }
    if (((uint32_t *)map)[ROWS] != 0xcdcdcdcdu) {
        fprintf(stderr, "FAIL [matvec]: canary overwritten\n");
        amdoss_gpu_buffer_unmap(y);
        goto done;
    }
    amdoss_gpu_buffer_unmap(y);

    /* Optional benchmark comparison vs hand-written matvec.co (200 iters after 20 warmup). */
    double comp_us = 0.0, ref_us = 0.0;
    for (int it = 0; it < 20; ++it) amdoss_gpu_launch_kernel(gpu, obj, &k);
    double t0 = now_us();
    for (int it = 0; it < 200; ++it) amdoss_gpu_launch_kernel(gpu, obj, &k);
    comp_us = (now_us() - t0) / 200.0;

    if (handwritten_co_path) {
        FILE *f = fopen(handwritten_co_path, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            long sz = ftell(f);
            fseek(f, 0, SEEK_SET);
            void *img = sz > 0 ? malloc((size_t)sz) : NULL;
            if (img && fread(img, 1u, (size_t)sz, f) == (size_t)sz &&
                amdoss_gpu_code_object_load(gpu, img, (uint64_t)sz, &ref_obj) == 0) {
                ref_idx = amdoss_gpu_code_object_find_kernel(ref_obj, "matvec");
                if (ref_idx >= 0) {
                    unsigned char rkarg[64];
                    if (amdoss_gpu_kernel_pack_kernarg(ref_obj, ref_idx, vals, 5u, rkarg, sizeof(rkarg)) == 0) {
                        struct amdoss_gpu_kernel rk = k;
                        rk.kernel_index = ref_idx;
                        rk.kernarg = rkarg;
                        int ref_ok = 1;
                        for (int it = 0; it < 20 && ref_ok; ++it) {
                            if (amdoss_gpu_launch_kernel(gpu, ref_obj, &rk) != 0) ref_ok = 0;
                        }
                        if (ref_ok) {
                            double r0 = now_us();
                            for (int it = 0; it < 200 && ref_ok; ++it) {
                                if (amdoss_gpu_launch_kernel(gpu, ref_obj, &rk) != 0) ref_ok = 0;
                            }
                            if (ref_ok) ref_us = (now_us() - r0) / 200.0;
                        }
                    }
                }
            }
            free(img);
            fclose(f);
        }
    }
    if (ref_us > 0.0) {
        printf("PASS [gpu] matvec (%ux%u): compiled %.2f us vs hand-written %.2f us (ratio %.2fx)\n",
               ROWS, COLS, comp_us, ref_us, comp_us / ref_us);
    } else {
        printf("PASS [gpu] matvec (%ux%u): compiled %.2f us\n", ROWS, COLS, comp_us);
    }
    rc = 0;
done:
    amdoss_gpu_code_object_free(ref_obj);
    amdoss_gpu_code_object_free(obj);
    amdoss_gpu_buffer_free(y);
    amdoss_gpu_buffer_free(x);
    amdoss_gpu_buffer_free(a);
    return rc;
}

static int test_rmsnorm(amdoss_gpu *gpu) {
    const uint32_t ROWS = 64u, COLS = 512u;
    const float EPS = 1e-5f;
    const char *src =
        "kernel rmsnorm(global const f32* x, global const f32* w, global f32* y,\n"
        "               uniform u32 cols, uniform f32 eps) workgroup(64) {\n"
        "  shared f32 scratch[2];\n"
        "  uniform u32 row = workgroup_id.x;\n"
        "  lane u32 tid = lane_id.x;\n"
        "  lane f32 sum = 0.0f;\n"
        "  for (uniform u32 base = 0u; base < cols; base += 64u) {\n"
        "    lane f32 v = x[row * cols + base + tid];\n"
        "    sum += v * v;\n"
        "  }\n"
        "  lane f32 wsum = wave_reduce_sum(sum);\n"
        "  if ((tid & 31u) == 0u) { scratch[tid >> 5u] = wsum; }\n"
        "  barrier();\n"
        "  lane f32 total = scratch[0u] + scratch[1u];\n"
        "  lane f32 inv = rsq(total / f32(cols) + eps);\n"
        "  for (uniform u32 base = 0u; base < cols; base += 64u) {\n"
        "    lane u32 c = base + tid;\n"
        "    y[row * cols + c] = x[row * cols + c] * inv * w[c];\n"
        "  }\n"
        "}\n";
    amdoss_gpu_code_object *obj = NULL;
    int idx = -1;
    if (compile_and_load(gpu, "rmsnorm", src, &obj, &idx)) return 1;

    amdoss_gpu_buffer *x = NULL, *w = NULL, *y = NULL;
    void *map = NULL;
    int rc = 1;
    if (amdoss_gpu_buffer_alloc(gpu, (uint64_t)ROWS * COLS * 4u, AMDOSS_GPU_HEAP_GTT, &x) ||
        amdoss_gpu_buffer_alloc(gpu, (uint64_t)COLS * 4u, AMDOSS_GPU_HEAP_GTT, &w) ||
        amdoss_gpu_buffer_alloc(gpu, (uint64_t)ROWS * COLS * 4u, AMDOSS_GPU_HEAP_VRAM, &y)) goto done;

    float *hx = malloc((size_t)ROWS * COLS * sizeof(float));
    float *hw = malloc((size_t)COLS * sizeof(float));
    if (!hx || !hw) { free(hx); free(hw); goto done; }
    for (uint32_t i = 0; i < ROWS * COLS; ++i) hx[i] = ((float)((int)(i % 31u) - 15)) * 0.1f;
    for (uint32_t c = 0; c < COLS; ++c) hw[c] = 0.5f + (float)(c % 17u) * 0.05f;

    amdoss_gpu_buffer_map(x, &map); memcpy(map, hx, (size_t)ROWS * COLS * 4u); amdoss_gpu_buffer_unmap(x);
    amdoss_gpu_buffer_map(w, &map); memcpy(map, hw, (size_t)COLS * 4u); amdoss_gpu_buffer_unmap(w);

    unsigned char karg[64];
    uint32_t cv = COLS;
    float ev = EPS;
    struct amdoss_gpu_kernel_arg_value vals[] = {
        { .buffer = x }, { .buffer = w }, { .buffer = y }, { .data = &cv }, { .data = &ev }
    };
    if (amdoss_gpu_kernel_pack_kernarg(obj, idx, vals, 5u, karg, sizeof(karg))) { free(hx); free(hw); goto done; }
    amdoss_gpu_buffer *bufs[] = { x, w, y };
    struct amdoss_gpu_kernel k = {
        .kernel_index = idx, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { ROWS, 1, 1 },
        .kernarg = karg, .buffers = bufs, .buffer_count = 3u
    };
    if (amdoss_gpu_launch_kernel(gpu, obj, &k)) { free(hx); free(hw); goto done; }

    amdoss_gpu_buffer_map(y, &map);
    float max_err = 0.0f;
    for (uint32_t r = 0; r < ROWS; ++r) {
        double ss = 0.0;
        for (uint32_t c = 0; c < COLS; ++c) ss += (double)hx[r * COLS + c] * (double)hx[r * COLS + c];
        float inv = 1.0f / sqrtf((float)(ss / (double)COLS) + EPS);
        for (uint32_t c = 0; c < COLS; ++c) {
            float want = hx[r * COLS + c] * inv * hw[c];
            float err = fabsf(((float *)map)[r * COLS + c] - want);
            if (err > max_err) max_err = err;
        }
    }
    amdoss_gpu_buffer_unmap(y);
    free(hx);
    free(hw);
    if (max_err > 1e-4f) {
        fprintf(stderr, "FAIL [rmsnorm]: max_err = %g\n", (double)max_err);
        goto done;
    }
    printf("PASS [gpu] rmsnorm (%ux%u, max_err=%.2e)\n", ROWS, COLS, (double)max_err);
    rc = 0;
done:
    amdoss_gpu_code_object_free(obj);
    amdoss_gpu_buffer_free(y);
    amdoss_gpu_buffer_free(w);
    amdoss_gpu_buffer_free(x);
    return rc;
}

static int test_softmax(amdoss_gpu *gpu) {
    const uint32_t ROWS = 32u, COLS = 256u;
    const char *src =
        "kernel softmax(global const f32* x, global f32* y, uniform u32 cols) workgroup(64) {\n"
        "  shared f32 scratch[2];\n"
        "  uniform u32 row = workgroup_id.x;\n"
        "  lane u32 tid = lane_id.x;\n"
        "  lane f32 lmax = -1e30f;\n"
        "  for (uniform u32 base = 0u; base < cols; base += 64u) {\n"
        "    lmax = max(lmax, x[row * cols + base + tid]);\n"
        "  }\n"
        "  lane f32 wmax = wave_reduce_max(lmax);\n"
        "  if ((tid & 31u) == 0u) { scratch[tid >> 5u] = wmax; }\n"
        "  barrier();\n"
        "  lane f32 rmax = max(scratch[0u], scratch[1u]);\n"
        "  barrier();\n"
        "  lane f32 lsum = 0.0f;\n"
        "  for (uniform u32 base = 0u; base < cols; base += 64u) {\n"
        "    lane f32 e = exp2((x[row * cols + base + tid] - rmax) * 1.44269504f);\n"
        "    lsum += e;\n"
        "  }\n"
        "  lane f32 wsum = wave_reduce_sum(lsum);\n"
        "  if ((tid & 31u) == 0u) { scratch[tid >> 5u] = wsum; }\n"
        "  barrier();\n"
        "  lane f32 inv = rcp(scratch[0u] + scratch[1u]);\n"
        "  for (uniform u32 base = 0u; base < cols; base += 64u) {\n"
        "    lane u32 idx = row * cols + base + tid;\n"
        "    y[idx] = exp2((x[idx] - rmax) * 1.44269504f) * inv;\n"
        "  }\n"
        "}\n";
    amdoss_gpu_code_object *obj = NULL;
    int idx = -1;
    if (compile_and_load(gpu, "softmax", src, &obj, &idx)) return 1;

    amdoss_gpu_buffer *x = NULL, *y = NULL;
    void *map = NULL;
    int rc = 1;
    if (amdoss_gpu_buffer_alloc(gpu, (uint64_t)ROWS * COLS * 4u, AMDOSS_GPU_HEAP_GTT, &x) ||
        amdoss_gpu_buffer_alloc(gpu, (uint64_t)ROWS * COLS * 4u, AMDOSS_GPU_HEAP_VRAM, &y)) goto done;

    float *hx = malloc((size_t)ROWS * COLS * sizeof(float));
    if (!hx) goto done;
    for (uint32_t i = 0; i < ROWS * COLS; ++i) hx[i] = ((float)((int)((i * 13u) % 41u) - 20)) * 0.2f;
    amdoss_gpu_buffer_map(x, &map); memcpy(map, hx, (size_t)ROWS * COLS * 4u); amdoss_gpu_buffer_unmap(x);

    unsigned char karg[64];
    uint32_t cv = COLS;
    struct amdoss_gpu_kernel_arg_value vals[] = {
        { .buffer = x }, { .buffer = y }, { .data = &cv }
    };
    if (amdoss_gpu_kernel_pack_kernarg(obj, idx, vals, 3u, karg, sizeof(karg))) { free(hx); goto done; }
    amdoss_gpu_buffer *bufs[] = { x, y };
    struct amdoss_gpu_kernel k = {
        .kernel_index = idx, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { ROWS, 1, 1 },
        .kernarg = karg, .buffers = bufs, .buffer_count = 2u
    };
    if (amdoss_gpu_launch_kernel(gpu, obj, &k)) { free(hx); goto done; }

    amdoss_gpu_buffer_map(y, &map);
    float max_err = 0.0f;
    for (uint32_t r = 0; r < ROWS; ++r) {
        float rm = -1e30f;
        for (uint32_t c = 0; c < COLS; ++c) if (hx[r * COLS + c] > rm) rm = hx[r * COLS + c];
        double ds = 0.0;
        for (uint32_t c = 0; c < COLS; ++c) ds += exp((double)(hx[r * COLS + c] - rm));
        for (uint32_t c = 0; c < COLS; ++c) {
            float want = (float)(exp((double)(hx[r * COLS + c] - rm)) / ds);
            float err = fabsf(((float *)map)[r * COLS + c] - want);
            if (err > max_err) max_err = err;
        }
    }
    amdoss_gpu_buffer_unmap(y);
    free(hx);
    if (max_err > 1e-4f) {
        fprintf(stderr, "FAIL [softmax]: max_err = %g\n", (double)max_err);
        goto done;
    }
    printf("PASS [gpu] softmax (%ux%u, max_err=%.2e)\n", ROWS, COLS, (double)max_err);
    rc = 0;
done:
    amdoss_gpu_code_object_free(obj);
    amdoss_gpu_buffer_free(y);
    amdoss_gpu_buffer_free(x);
    return rc;
}

static int test_wmma(amdoss_gpu *gpu) {
    const char *src =
        "kernel wmma_dot(global f32* out, uniform f32 av, uniform f32 bv) workgroup(32) {\n"
        "  lane f16x16 a = frag_splat_f16x16(av);\n"
        "  lane f16x16 b = frag_splat_f16x16(bv);\n"
        "  lane f32x8 c = frag_zero_f32x8();\n"
        "  c = wmma_f32_16x16x16(a, b, c);\n"
        "  out[lane_id.x] = frag_extract(c, 0);\n"
        "}\n";
    amdoss_gpu_code_object *obj = NULL;
    int idx = -1;
    if (compile_and_load(gpu, "wmma_dot", src, &obj, &idx)) return 1;

    amdoss_gpu_buffer *out = NULL;
    void *map = NULL;
    int rc = 1;
    if (amdoss_gpu_buffer_alloc(gpu, 32u * 4u, AMDOSS_GPU_HEAP_VRAM, &out)) goto done;

    unsigned char karg[64];
    float av = 2.0f, bv = 3.0f;
    struct amdoss_gpu_kernel_arg_value vals[] = {
        { .buffer = out }, { .data = &av }, { .data = &bv }
    };
    if (amdoss_gpu_kernel_pack_kernarg(obj, idx, vals, 3u, karg, sizeof(karg))) goto done;
    amdoss_gpu_buffer *bufs[] = { out };
    struct amdoss_gpu_kernel k = {
        .kernel_index = idx, .workgroup_size = { 32, 1, 1 },
        .grid_workgroups = { 1, 1, 1 },
        .kernarg = karg, .buffers = bufs, .buffer_count = 1u
    };
    if (amdoss_gpu_launch_kernel(gpu, obj, &k)) goto done;

    amdoss_gpu_buffer_map(out, &map);
    /* 16x16x16 dot of constant 2.0 * 3.0 = 16 * 6.0 = 96.0 for every output element! */
    for (uint32_t i = 0; i < 32u; ++i) {
        if (((float *)map)[i] != 96.0f) {
            fprintf(stderr, "FAIL [wmma]: lane %u = %g, want 96\n", i, ((float *)map)[i]);
            amdoss_gpu_buffer_unmap(out);
            goto done;
        }
    }
    amdoss_gpu_buffer_unmap(out);
    printf("PASS [gpu] wmma_f32_16x16x16 (32 lanes exact == 96.0)\n");
    rc = 0;
done:
    amdoss_gpu_code_object_free(obj);
    amdoss_gpu_buffer_free(out);
    return rc;
}

static int test_divergent_cf_and_bf16_and_grid2d(amdoss_gpu *gpu) {
    /* 1. Divergent if/else + for loop with break + continue + short-circuit && */
    const uint32_t N = 256u;
    const char *src_cf =
        "kernel div_cf(global const u32* in_buf, global u32* out_buf, uniform u32 n) workgroup(64) {\n"
        "  lane u32 i = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (i < n && in_buf[i] > 0u) {\n"
        "    lane u32 acc = 0u;\n"
        "    for (lane u32 k = 0u; k < in_buf[i]; k += 1u) {\n"
        "      if (k == 2u) { continue; }\n"
        "      if (k == 6u) { break; }\n"
        "      acc += k;\n"
        "    }\n"
        "    out_buf[i] = acc;\n"
        "  } else {\n"
        "    if (i < n) { out_buf[i] = 999u; }\n"
        "  }\n"
        "}\n";
    amdoss_gpu_code_object *obj = NULL;
    int idx = -1;
    if (compile_and_load(gpu, "div_cf", src_cf, &obj, &idx)) return 1;

    amdoss_gpu_buffer *ib = NULL, *ob = NULL;
    void *map = NULL;
    int rc = 1;
    if (amdoss_gpu_buffer_alloc(gpu, N * 4u, AMDOSS_GPU_HEAP_GTT, &ib) ||
        amdoss_gpu_buffer_alloc(gpu, N * 4u, AMDOSS_GPU_HEAP_VRAM, &ob)) goto done_cf;

    uint32_t hin[256];
    for (uint32_t i = 0; i < N; ++i) hin[i] = i % 10u;
    amdoss_gpu_buffer_map(ib, &map); memcpy(map, hin, sizeof(hin)); amdoss_gpu_buffer_unmap(ib);

    unsigned char karg[64];
    uint32_t nv = N;
    struct amdoss_gpu_kernel_arg_value vals[] = {
        { .buffer = ib }, { .buffer = ob }, { .data = &nv }
    };
    if (amdoss_gpu_kernel_pack_kernarg(obj, idx, vals, 3u, karg, sizeof(karg))) goto done_cf;
    amdoss_gpu_buffer *bufs[] = { ib, ob };
    struct amdoss_gpu_kernel k = {
        .kernel_index = idx, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { (N + 63u) / 64u, 1, 1 },
        .kernarg = karg, .buffers = bufs, .buffer_count = 2u
    };
    if (amdoss_gpu_launch_kernel(gpu, obj, &k)) goto done_cf;

    amdoss_gpu_buffer_map(ob, &map);
    for (uint32_t i = 0; i < N; ++i) {
        uint32_t want = 999u;
        if (hin[i] > 0u) {
            want = 0u;
            for (uint32_t j = 0; j < hin[i]; ++j) {
                if (j == 2u) continue;
                if (j == 6u) break;
                want += j;
            }
        }
        if (((uint32_t *)map)[i] != want) {
            fprintf(stderr, "FAIL [div_cf]: out[%u] (in=%u) = %u, want %u\n",
                    i, hin[i], ((uint32_t *)map)[i], want);
            amdoss_gpu_buffer_unmap(ob);
            goto done_cf;
        }
    }
    amdoss_gpu_buffer_unmap(ob);
    printf("PASS [gpu] divergent if/else + break + continue + short-circuit && (%u lanes)\n", N);
    rc = 0;
done_cf:
    amdoss_gpu_code_object_free(obj);
    amdoss_gpu_buffer_free(ob);
    amdoss_gpu_buffer_free(ib);
    if (rc) return rc;

    /* 2. bf16 RNE round-trip */
    const char *src_bf =
        "kernel bf16_rt(global const bf16* src, global bf16* dst, uniform u32 n) workgroup(64) {\n"
        "  lane u32 i = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (i < n) {\n"
        "    lane f32 v = f32(src[i]);\n"
        "    dst[i] = bf16(v * v + v);\n"
        "  }\n"
        "}\n";
    obj = NULL; idx = -1;
    if (compile_and_load(gpu, "bf16_rt", src_bf, &obj, &idx)) return 1;
    ib = NULL; ob = NULL; rc = 1;
    if (amdoss_gpu_buffer_alloc(gpu, N * 2u, AMDOSS_GPU_HEAP_GTT, &ib) ||
        amdoss_gpu_buffer_alloc(gpu, N * 2u, AMDOSS_GPU_HEAP_VRAM, &ob)) goto done_bf;

    uint16_t hbf[256];
    for (uint32_t i = 0; i < N; ++i) hbf[i] = f32_to_bf16_rne(((float)((int)(i % 33u) - 16)) * 0.25f);
    amdoss_gpu_buffer_map(ib, &map); memcpy(map, hbf, sizeof(hbf)); amdoss_gpu_buffer_unmap(ib);

    struct amdoss_gpu_kernel_arg_value bf_vals[] = {
        { .buffer = ib }, { .buffer = ob }, { .data = &nv }
    };
    if (amdoss_gpu_kernel_pack_kernarg(obj, idx, bf_vals, 3u, karg, sizeof(karg))) goto done_bf;
    amdoss_gpu_buffer *bf_bufs[] = { ib, ob };
    k.kernel_index = idx; k.buffers = bf_bufs; k.buffer_count = 2u;
    int lr = amdoss_gpu_launch_kernel(gpu, obj, &k);
    if (lr) { fprintf(stderr, "FAIL [bf16_rt]: launch rc=%d\n", lr); goto done_bf; }

    amdoss_gpu_buffer_map(ob, &map);
    for (uint32_t i = 0; i < N; ++i) {
        float v = bf16_to_f32(hbf[i]);
        uint16_t want = f32_to_bf16_rne(v * v + v);
        if (((uint16_t *)map)[i] != want) {
            fprintf(stderr, "FAIL [bf16_rt]: dst[%u] = 0x%04x, want 0x%04x\n",
                    i, ((uint16_t *)map)[i], want);
            amdoss_gpu_buffer_unmap(ob);
            goto done_bf;
        }
    }
    amdoss_gpu_buffer_unmap(ob);
    printf("PASS [gpu] bf16 RNE conversion (%u lanes bit-exact)\n", N);
    rc = 0;
done_bf:
    amdoss_gpu_code_object_free(obj);
    amdoss_gpu_buffer_free(ob);
    amdoss_gpu_buffer_free(ib);
    if (rc) return rc;

    /* 3. 2D workgroup (8, 8, 1) verifying v0 10-bit lane_id.x/y unpacking */
    const char *src_2d =
        "kernel grid2d_k(global u32* out, uniform u32 width) workgroup(8, 8, 1) {\n"
        "  lane u32 gx = workgroup_id.x * workgroup_size.x + lane_id.x;\n"
        "  lane u32 gy = workgroup_id.y * workgroup_size.y + lane_id.y;\n"
        "  out[gy * width + gx] = gy * 1000u + gx;\n"
        "}\n";
    obj = NULL; idx = -1;
    if (compile_and_load(gpu, "grid2d_k", src_2d, &obj, &idx)) return 1;
    ob = NULL; rc = 1;
    const uint32_t W = 16u, H = 16u;
    if (amdoss_gpu_buffer_alloc(gpu, W * H * 4u, AMDOSS_GPU_HEAP_VRAM, &ob)) goto done_2d;
    uint32_t wv = W;
    struct amdoss_gpu_kernel_arg_value g2_vals[] = { { .buffer = ob }, { .data = &wv } };
    if (amdoss_gpu_kernel_pack_kernarg(obj, idx, g2_vals, 2u, karg, sizeof(karg))) goto done_2d;
    amdoss_gpu_buffer *g2_bufs[] = { ob };
    struct amdoss_gpu_kernel k2 = {
        .kernel_index = idx, .workgroup_size = { 8, 8, 1 },
        .grid_workgroups = { 2, 2, 1 },
        .kernarg = karg, .buffers = g2_bufs, .buffer_count = 1u
    };
    int lr2 = amdoss_gpu_launch_kernel(gpu, obj, &k2);
    if (lr2) { fprintf(stderr, "FAIL [grid2d]: launch rc=%d\n", lr2); goto done_2d; }

    amdoss_gpu_buffer_map(ob, &map);
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            uint32_t got = ((uint32_t *)map)[y * W + x];
            uint32_t want = y * 1000u + x;
            if (got != want) {
                fprintf(stderr, "FAIL [grid2d]: (%u,%u) = %u, want %u\n", x, y, got, want);
                amdoss_gpu_buffer_unmap(ob);
                goto done_2d;
            }
        }
    }
    amdoss_gpu_buffer_unmap(ob);
    printf("PASS [gpu] 2D workgroup (8x8 x 2x2 grid, v0 unpacking exact)\n");
    rc = 0;
done_2d:
    amdoss_gpu_code_object_free(obj);
    amdoss_gpu_buffer_free(ob);
    return rc;
}

static int test_diff_rand(amdoss_gpu *gpu) {
    const uint32_t N = 2048u;
    const char *src =
        "kernel diff_rand(global const f32* a, global const f32* b, global const f32* c,\n"
        "                 global f32* out, uniform u32 n) workgroup(64) {\n"
        "  lane u32 i = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (i < n) {\n"
        "    lane f32 x = a[i];\n"
        "    lane f32 y = b[i];\n"
        "    lane f32 z = c[i];\n"
        "    lane f32 f = fma(x, y, z);\n"
        "    lane f32 m = max(min(f, 5.0f), -5.0f);\n"
        "    lane f32 s = sqrt(abs(m) + 0.25f);\n"
        "    out[i] = (x > y) ? s : (-s);\n"
        "  }\n"
        "}\n";
    amdoss_gpu_code_object *obj = NULL;
    int idx = -1;
    if (compile_and_load(gpu, "diff_rand", src, &obj, &idx)) return 1;

    amdoss_gpu_buffer *ba = NULL, *bb = NULL, *bc = NULL, *bo = NULL;
    void *map = NULL;
    int rc = 1;
    if (amdoss_gpu_buffer_alloc(gpu, N * 4u, AMDOSS_GPU_HEAP_GTT, &ba) ||
        amdoss_gpu_buffer_alloc(gpu, N * 4u, AMDOSS_GPU_HEAP_GTT, &bb) ||
        amdoss_gpu_buffer_alloc(gpu, N * 4u, AMDOSS_GPU_HEAP_GTT, &bc) ||
        amdoss_gpu_buffer_alloc(gpu, N * 4u, AMDOSS_GPU_HEAP_VRAM, &bo)) goto done;

    float *ha = malloc(N * sizeof(float));
    float *hb = malloc(N * sizeof(float));
    float *hc = malloc(N * sizeof(float));
    if (!ha || !hb || !hc) goto free_host;
    uint32_t rng = 0x12345678u;
    for (uint32_t i = 0; i < N; ++i) {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        ha[i] = ((float)(rng & 0xffffu) / 32768.0f - 1.0f) * 4.0f;
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        hb[i] = ((float)(rng & 0xffffu) / 32768.0f - 1.0f) * 4.0f;
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        hc[i] = ((float)(rng & 0xffffu) / 32768.0f - 1.0f) * 4.0f;
    }
    amdoss_gpu_buffer_map(ba, &map); memcpy(map, ha, N * 4u); amdoss_gpu_buffer_unmap(ba);
    amdoss_gpu_buffer_map(bb, &map); memcpy(map, hb, N * 4u); amdoss_gpu_buffer_unmap(bb);
    amdoss_gpu_buffer_map(bc, &map); memcpy(map, hc, N * 4u); amdoss_gpu_buffer_unmap(bc);

    unsigned char karg[64];
    uint32_t nv = N;
    struct amdoss_gpu_kernel_arg_value vals[] = {
        { .buffer = ba }, { .buffer = bb }, { .buffer = bc }, { .buffer = bo }, { .data = &nv }
    };
    if (amdoss_gpu_kernel_pack_kernarg(obj, idx, vals, 5u, karg, sizeof(karg))) goto free_host;
    amdoss_gpu_buffer *bufs[] = { ba, bb, bc, bo };
    struct amdoss_gpu_kernel k = {
        .kernel_index = idx, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { (N + 63u) / 64u, 1, 1 },
        .kernarg = karg, .buffers = bufs, .buffer_count = 4u
    };
    if (amdoss_gpu_launch_kernel(gpu, obj, &k)) goto free_host;

    amdoss_gpu_buffer_map(bo, &map);
    float max_err = 0.0f;
    for (uint32_t i = 0; i < N; ++i) {
        float f = fmaf(ha[i], hb[i], hc[i]);
        float m = fmaxf(fminf(f, 5.0f), -5.0f);
        float s = sqrtf(fabsf(m) + 0.25f);
        float want = (ha[i] > hb[i]) ? s : -s;
        float err = fabsf(((float *)map)[i] - want);
        if (err > max_err) max_err = err;
    }
    amdoss_gpu_buffer_unmap(bo);
    if (max_err > 1e-5f) {
        fprintf(stderr, "FAIL [diff_rand]: max_err = %g\n", (double)max_err);
        goto free_host;
    }
    printf("PASS [gpu] differential PRNG test (%u elements, max_err=%.2e)\n", N, (double)max_err);
    rc = 0;
free_host:
    free(ha); free(hb); free(hc);
done:
    amdoss_gpu_code_object_free(obj);
    amdoss_gpu_buffer_free(bo);
    amdoss_gpu_buffer_free(bc);
    amdoss_gpu_buffer_free(bb);
    amdoss_gpu_buffer_free(ba);
    return rc;
}

static uint16_t f32_to_bf16_host(float f) {
    uint32_t u = 0u;
    memcpy(&u, &f, 4u);
    uint32_t lsb = (u >> 16) & 1u;
    return (uint16_t)((u + 0x7fffu + lsb) >> 16);
}

static float bf16_to_f32_host(uint16_t b) {
    uint32_t u = (uint32_t)b << 16;
    float f = 0.0f;
    memcpy(&f, &u, 4u);
    return f;
}

static uint16_t f32_to_f16_host(float f) {
    /* IEEE-754 half-precision conversion for finite normal and zero test values. */
    uint32_t u = 0u;
    memcpy(&u, &f, 4u);
    uint32_t sign = (u >> 16) & 0x8000u;
    int exp = (int)((u >> 23) & 0xffu) - 127 + 15;
    uint32_t mant = u & 0x7fffffu;
    if (exp <= 0) return (uint16_t)sign;
    uint32_t rounded = (mant + 0x1000u) >> 13;
    if (rounded >= 0x400u) {
        rounded = 0u;
        exp++;
    }
    if (exp >= 31) return (uint16_t)(sign | 0x7c00u);
    return (uint16_t)(sign | ((uint32_t)exp << 10) | rounded);
}

static float f16_to_f32_host(uint16_t h) {
    uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
    uint32_t exp = (uint32_t)(h >> 10) & 0x1fu;
    uint32_t mant = (uint32_t)(h & 0x3ffu);
    uint32_t u = 0u;
    if (exp == 0u) u = sign;
    else u = sign | ((exp + 112u) << 23) | (mant << 13);
    float f = 0.0f;
    memcpy(&f, &u, 4u);
    return f;
}

static int test_q8_dot4_and_bench(amdoss_gpu *gpu) {
    /* Live Q8_0-style signed int8 dot4 + load4 + unroll(4) + FIFO vmcnt(N) matvec
     * with negative & positive int8 inputs (CTO Condition 1), plus scalar i8 baseline benchmark. */
    const uint32_t R = 1024u, C = 1024u;
    const char *src_dot4 =
        "kernel mv_q8_dot4(global const i8* w, global const i8* x, global i32* y,\n"
        "                  uniform u32 rows, uniform u32 cols) workgroup(64) {\n"
        "  lane u32 row = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (row < rows) {\n"
        "    lane i32 acc = 0;\n"
        "    lane u32 base = row * cols;\n"
        "    unroll(4) for (uniform u32 k = 0u; k < cols; k += 16u) {\n"
        "      lane u32x4 wv = load4(w, base + k);\n"
        "      lane u32x4 xv = load4(x, k);\n"
        "      acc = dot4_i32_i8(vec4_get(wv, 0), vec4_get(xv, 0), acc);\n"
        "      acc = dot4_i32_i8(vec4_get(wv, 1), vec4_get(xv, 1), acc);\n"
        "      acc = dot4_i32_i8(vec4_get(wv, 2), vec4_get(xv, 2), acc);\n"
        "      acc = dot4_i32_i8(vec4_get(wv, 3), vec4_get(xv, 3), acc);\n"
        "    }\n"
        "    y[row] = acc;\n"
        "  }\n"
        "}\n";
    const char *src_scalar =
        "kernel mv_q8_scalar(global const i8* w, global const i8* x, global i32* y,\n"
        "                    uniform u32 rows, uniform u32 cols) workgroup(64) {\n"
        "  lane u32 row = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (row < rows) {\n"
        "    lane i32 acc = 0;\n"
        "    lane u32 base = row * cols;\n"
        "    for (uniform u32 k = 0u; k < cols; k += 1u) {\n"
        "      acc += i32(w[base + k]) * i32(x[k]);\n"
        "    }\n"
        "    y[row] = acc;\n"
        "  }\n"
        "}\n";
    amdoss_gpu_code_object *obj_dot4 = NULL, *obj_sc = NULL;
    int idx_dot4 = -1, idx_sc = -1;
    if (compile_and_load(gpu, "mv_q8_dot4", src_dot4, &obj_dot4, &idx_dot4)) return 1;
    if (compile_and_load(gpu, "mv_q8_scalar", src_scalar, &obj_sc, &idx_sc)) {
        amdoss_gpu_code_object_free(obj_dot4);
        return 1;
    }

    amdoss_gpu_buffer *bw = NULL, *bx = NULL, *by = NULL;
    void *map = NULL;
    int rc = 1;
    if (amdoss_gpu_buffer_alloc(gpu, (size_t)R * C, AMDOSS_GPU_HEAP_GTT, &bw) ||
        amdoss_gpu_buffer_alloc(gpu, (size_t)C, AMDOSS_GPU_HEAP_GTT, &bx) ||
        amdoss_gpu_buffer_alloc(gpu, (size_t)R * 4u, AMDOSS_GPU_HEAP_VRAM, &by)) goto done;

    int8_t *hw = malloc((size_t)R * C);
    int8_t *hx = malloc((size_t)C);
    int32_t *ref = malloc((size_t)R * sizeof(int32_t));
    if (!hw || !hx || !ref) goto free_host;

    uint32_t rng = 0x51a7c0deu;
    for (uint32_t c = 0; c < C; ++c) {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        hx[c] = (int8_t)((int32_t)(rng % 201u) - 100);
    }
    for (uint32_t r = 0; r < R; ++r) {
        int32_t s = 0;
        for (uint32_t c = 0; c < C; ++c) {
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            int8_t wv = (int8_t)((int32_t)(rng % 201u) - 100);
            hw[(size_t)r * C + c] = wv;
            s += (int32_t)wv * (int32_t)hx[c];
        }
        ref[r] = s;
    }
    if (amdoss_gpu_buffer_map(bw, &map)) goto free_host;
    memcpy(map, hw, (size_t)R * C);
    amdoss_gpu_buffer_unmap(bw);
    if (amdoss_gpu_buffer_map(bx, &map)) goto free_host;
    memcpy(map, hx, (size_t)C);
    amdoss_gpu_buffer_unmap(bx);

    unsigned char karg[64];
    uint32_t rv = R, cv = C;
    struct amdoss_gpu_kernel_arg_value vals[] = {
        { .buffer = bw }, { .buffer = bx }, { .buffer = by }, { .data = &rv }, { .data = &cv }
    };
    amdoss_gpu_buffer *bufs[] = { bw, bx, by };

    if (amdoss_gpu_kernel_pack_kernarg(obj_dot4, idx_dot4, vals, 5u, karg, sizeof(karg))) goto free_host;
    struct amdoss_gpu_kernel k4 = {
        .kernel_index = idx_dot4, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { R / 64u, 1, 1 },
        .kernarg = karg, .buffers = bufs, .buffer_count = 3u
    };
    if (amdoss_gpu_launch_kernel(gpu, obj_dot4, &k4)) goto free_host;

    if (amdoss_gpu_buffer_map(by, &map)) goto free_host;
    const int32_t *got = (const int32_t *)map;
    for (uint32_t r = 0; r < R; ++r) {
        if (got[r] != ref[r]) {
            fprintf(stderr, "FAIL [q8_dot4]: row %u got %d want %d\n", r, got[r], ref[r]);
            amdoss_gpu_buffer_unmap(by);
            goto free_host;
        }
    }
    amdoss_gpu_buffer_unmap(by);

    /* Benchmark dot4+load4+unroll(4) vs scalar i8 matvec (10 iterations each). */
    double t0 = now_us();
    for (int it = 0; it < 10; ++it) {
        if (amdoss_gpu_launch_kernel(gpu, obj_dot4, &k4)) goto free_host;
    }
    double ms_dot4 = (now_us() - t0) / 10000.0;

    if (amdoss_gpu_kernel_pack_kernarg(obj_sc, idx_sc, vals, 5u, karg, sizeof(karg))) goto free_host;
    struct amdoss_gpu_kernel ksc = {
        .kernel_index = idx_sc, .workgroup_size = { 64, 1, 1 },
        .grid_workgroups = { R / 64u, 1, 1 },
        .kernarg = karg, .buffers = bufs, .buffer_count = 3u
    };
    if (amdoss_gpu_launch_kernel(gpu, obj_sc, &ksc)) goto free_host;
    if (amdoss_gpu_buffer_map(by, &map)) goto free_host;
    for (uint32_t r = 0; r < R; ++r) {
        if (((const int32_t *)map)[r] != ref[r]) {
            fprintf(stderr, "FAIL [q8_scalar]: row %u got %d want %d\n", r, ((const int32_t *)map)[r], ref[r]);
            amdoss_gpu_buffer_unmap(by);
            goto free_host;
        }
    }
    amdoss_gpu_buffer_unmap(by);

    t0 = now_us();
    for (int it = 0; it < 10; ++it) {
        if (amdoss_gpu_launch_kernel(gpu, obj_sc, &ksc)) goto free_host;
    }
    double ms_sc = (now_us() - t0) / 10000.0;
    printf("PASS [gpu] q8 dot4+load4+unroll(4) (%ux%u bit-exact i32, %.3f ms vs %.3f ms scalar = %.2fx)\n",
           R, C, ms_dot4, ms_sc, ms_dot4 > 0.0 ? ms_sc / ms_dot4 : 0.0);

    /* Also test dot4_u32_u8, dot2_f32_f16, dot2_f32_bf16, and u8/i8 store in one kernel. */
    const char *src_dots =
        "kernel dot_mix(global const u32* pa, global const u32* pb,\n"
        "               global u32* ou, global f32* of16, global f32* obf16,\n"
        "               global u8* ou8, global i8* oi8) workgroup(32) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  if (i == 0u) {\n"
        "    ou[0u] = dot4_u32_u8(pa[0u], pb[0u], 10u);\n"
        "    of16[0u] = dot2_f32_f16(pa[1u], pb[1u], 1.5f);\n"
        "    obf16[0u] = dot2_f32_bf16(pa[2u], pb[2u], 2.5f);\n"
        "    ou8[0u] = u8(200u);\n"
        "    oi8[0u] = i8(-42);\n"
        "  }\n"
        "}\n";
    amdoss_gpu_code_object *obj_dots = NULL;
    int idx_dots = -1;
    if (compile_and_load(gpu, "dot_mix", src_dots, &obj_dots, &idx_dots)) goto free_host;
    amdoss_gpu_buffer *bpa = NULL, *bpb = NULL, *bou = NULL, *bof16 = NULL, *bobf16 = NULL,
                      *bou8 = NULL, *boi8 = NULL;
    if (amdoss_gpu_buffer_alloc(gpu, 64u, AMDOSS_GPU_HEAP_GTT, &bpa) ||
        amdoss_gpu_buffer_alloc(gpu, 64u, AMDOSS_GPU_HEAP_GTT, &bpb) ||
        amdoss_gpu_buffer_alloc(gpu, 64u, AMDOSS_GPU_HEAP_VRAM, &bou) ||
        amdoss_gpu_buffer_alloc(gpu, 64u, AMDOSS_GPU_HEAP_VRAM, &bof16) ||
        amdoss_gpu_buffer_alloc(gpu, 64u, AMDOSS_GPU_HEAP_VRAM, &bobf16) ||
        amdoss_gpu_buffer_alloc(gpu, 64u, AMDOSS_GPU_HEAP_VRAM, &bou8) ||
        amdoss_gpu_buffer_alloc(gpu, 64u, AMDOSS_GPU_HEAP_VRAM, &boi8)) {
        amdoss_gpu_code_object_free(obj_dots);
        amdoss_gpu_buffer_free(bpa); amdoss_gpu_buffer_free(bpb);
        amdoss_gpu_buffer_free(bou); amdoss_gpu_buffer_free(bof16);
        amdoss_gpu_buffer_free(bobf16); amdoss_gpu_buffer_free(bou8); amdoss_gpu_buffer_free(boi8);
        goto free_host;
    }
    uint32_t ha[3], hb[3];
    /* u8 dot4: (1,2,3,4) . (10,20,30,40) + 10 = 10+40+90+160+10 = 310 */
    ha[0] = 0x04030201u; hb[0] = 0x281e140au;
    /* f16 dot2: (2.0, -3.0) . (4.0, 5.0) + 1.5 = 8 - 15 + 1.5 = -5.5 */
    ha[1] = (uint32_t)f32_to_f16_host(2.0f) | ((uint32_t)f32_to_f16_host(-3.0f) << 16);
    hb[1] = (uint32_t)f32_to_f16_host(4.0f) | ((uint32_t)f32_to_f16_host(5.0f) << 16);
    /* bf16 dot2: (1.5, 2.0) . (4.0, -3.5) + 2.5 = 6 - 7 + 2.5 = 1.5 */
    ha[2] = (uint32_t)f32_to_bf16_host(1.5f) | ((uint32_t)f32_to_bf16_host(2.0f) << 16);
    hb[2] = (uint32_t)f32_to_bf16_host(4.0f) | ((uint32_t)f32_to_bf16_host(-3.5f) << 16);
    int drc = 0;
    if (amdoss_gpu_buffer_map(bpa, &map)) drc = -1;
    else { memcpy(map, ha, sizeof(ha)); amdoss_gpu_buffer_unmap(bpa); }
    if (!drc) {
        if (amdoss_gpu_buffer_map(bpb, &map)) drc = -1;
        else { memcpy(map, hb, sizeof(hb)); amdoss_gpu_buffer_unmap(bpb); }
    }

    unsigned char dkarg[64];
    struct amdoss_gpu_kernel_arg_value dvals[] = {
        { .buffer = bpa }, { .buffer = bpb }, { .buffer = bou },
        { .buffer = bof16 }, { .buffer = bobf16 }, { .buffer = bou8 }, { .buffer = boi8 }
    };
    amdoss_gpu_buffer *dbufs[] = { bpa, bpb, bou, bof16, bobf16, bou8, boi8 };
    if (!drc) drc = amdoss_gpu_kernel_pack_kernarg(obj_dots, idx_dots, dvals, 7u, dkarg, sizeof(dkarg));
    struct amdoss_gpu_kernel dk = {
        .kernel_index = idx_dots, .workgroup_size = { 32, 1, 1 },
        .grid_workgroups = { 1, 1, 1 }, .kernarg = dkarg, .buffers = dbufs, .buffer_count = 7u
    };
    if (!drc) drc = amdoss_gpu_launch_kernel(gpu, obj_dots, &dk);
    uint32_t gu = 0u; float gf16 = 0.0f, gbf16 = 0.0f; uint8_t gu8 = 0u; int8_t gi8 = 0;
    if (!drc) {
        if (amdoss_gpu_buffer_map(bou, &map) == 0) { gu = *(const uint32_t *)map; amdoss_gpu_buffer_unmap(bou); } else drc = -1;
    }
    if (!drc) {
        if (amdoss_gpu_buffer_map(bof16, &map) == 0) { gf16 = *(const float *)map; amdoss_gpu_buffer_unmap(bof16); } else drc = -1;
    }
    if (!drc) {
        if (amdoss_gpu_buffer_map(bobf16, &map) == 0) { gbf16 = *(const float *)map; amdoss_gpu_buffer_unmap(bobf16); } else drc = -1;
    }
    if (!drc) {
        if (amdoss_gpu_buffer_map(bou8, &map) == 0) { gu8 = *(const uint8_t *)map; amdoss_gpu_buffer_unmap(bou8); } else drc = -1;
    }
    if (!drc) {
        if (amdoss_gpu_buffer_map(boi8, &map) == 0) { gi8 = *(const int8_t *)map; amdoss_gpu_buffer_unmap(boi8); } else drc = -1;
    }
    amdoss_gpu_code_object_free(obj_dots);
    amdoss_gpu_buffer_free(bpa); amdoss_gpu_buffer_free(bpb);
    amdoss_gpu_buffer_free(bou); amdoss_gpu_buffer_free(bof16);
    amdoss_gpu_buffer_free(bobf16); amdoss_gpu_buffer_free(bou8); amdoss_gpu_buffer_free(boi8);
    if (drc || gu != 310u || fabsf(gf16 - (-5.5f)) > 1e-4f || fabsf(gbf16 - 1.5f) > 1e-4f ||
        gu8 != 200u || gi8 != -42) {
        fprintf(stderr, "FAIL [dot_mix]: drc=%d u8dot4=%u f16dot2=%g bf16dot2=%g u8=%u i8=%d\n",
                drc, gu, (double)gf16, (double)gbf16, gu8, gi8);
        goto free_host;
    }
    printf("PASS [gpu] dot4_u32_u8 + dot2_f32_f16 + dot2_f32_bf16 + u8/i8 store exact\n");
    rc = 0;
free_host:
    free(hw); free(hx); free(ref);
done:
    amdoss_gpu_code_object_free(obj_sc);
    amdoss_gpu_code_object_free(obj_dot4);
    amdoss_gpu_buffer_free(by);
    amdoss_gpu_buffer_free(bx);
    amdoss_gpu_buffer_free(bw);
    return rc;
}

static int test_wmma_asymmetric_f16_bf16(amdoss_gpu *gpu) {
    /* Asymmetric non-constant 16x16x16 matmul (C = A * B^T) proving
     * frag_load_f16x16, frag_load_shared_f16x16, frag_store_f32x8, and wmma f16/bf16
     * match exact row/col layout without transposition. */
    const char *src_f16 =
        "kernel wmma_mm_f16(global const f16* a, global const f16* bt, global f32* c) workgroup(32) {\n"
        "  shared f16 sa[256];\n"
        "  lane u32 tid = lane_id.x;\n"
        "  for (uniform u32 k = 0u; k < 256u; k += 32u) {\n"
        "    sa[k + tid] = a[k + tid];\n"
        "  }\n"
        "  barrier();\n"
        "  lane f16x16 fa = frag_load_shared_f16x16(sa, 0u, 16u);\n"
        "  lane f16x16 fb = frag_load_f16x16(bt, 0u, 16u);\n"
        "  lane f32x8 acc = frag_zero_f32x8();\n"
        "  acc = wmma_f32_16x16x16(fa, fb, acc);\n"
        "  frag_store_f32x8(c, 0u, 16u, acc);\n"
        "}\n";
    const char *src_bf16 =
        "kernel wmma_mm_bf16(global const bf16* a, global const bf16* bt, global f32* c,\n"
        "                    uniform f32 splat_v) workgroup(32) {\n"
        "  lane f16x16 fa = frag_load_f16x16(a, 0u, 16u);\n"
        "  lane f16x16 fb = frag_load_f16x16(bt, 0u, 16u);\n"
        "  lane f16x16 fs = frag_splat_bf16x16(splat_v);\n"
        "  lane f32x8 acc = frag_zero_f32x8();\n"
        "  acc = wmma_f32_16x16x16_bf16(fa, fb, acc);\n"
        "  acc = wmma_f32_16x16x16_bf16(fs, fs, acc);\n"
        "  frag_store_f32x8(c, 0u, 16u, acc);\n"
        "}\n";
    amdoss_gpu_code_object *obj16 = NULL, *objbf = NULL;
    int idx16 = -1, idxbf = -1;
    if (compile_and_load(gpu, "wmma_mm_f16", src_f16, &obj16, &idx16)) return 1;
    if (compile_and_load(gpu, "wmma_mm_bf16", src_bf16, &objbf, &idxbf)) {
        amdoss_gpu_code_object_free(obj16);
        return 1;
    }

    amdoss_gpu_buffer *ba = NULL, *bb = NULL, *bc = NULL;
    void *map = NULL;
    int rc = 1;
    if (amdoss_gpu_buffer_alloc(gpu, 256u * 2u, AMDOSS_GPU_HEAP_GTT, &ba) ||
        amdoss_gpu_buffer_alloc(gpu, 256u * 2u, AMDOSS_GPU_HEAP_GTT, &bb) ||
        amdoss_gpu_buffer_alloc(gpu, 256u * 4u, AMDOSS_GPU_HEAP_VRAM, &bc)) goto done;

    /* Asymmetric A[m,k] and B^T[n,k] so C[m,n] != C[n,m]. */
    uint16_t ha16[256], hbt16[256], habf[256], hbtbf[256];
    float ref16[256], refbf[256];
    for (uint32_t m = 0; m < 16u; ++m) {
        for (uint32_t k = 0; k < 16u; ++k) {
            float av = (float)((int)(m * 3u + k) - 24) * 0.125f;
            float bv = (float)((int)(m + k * 2u) - 16) * 0.25f; /* m here is n for B^T[n,k] */
            ha16[m * 16u + k] = f32_to_f16_host(av);
            hbt16[m * 16u + k] = f32_to_f16_host(bv);
            habf[m * 16u + k] = f32_to_bf16_host(av);
            hbtbf[m * 16u + k] = f32_to_bf16_host(bv);
        }
    }
    for (uint32_t m = 0; m < 16u; ++m) {
        for (uint32_t n = 0; n < 16u; ++n) {
            float s16 = 0.0f, sbf = 0.0f;
            for (uint32_t k = 0; k < 16u; ++k) {
                s16 += f16_to_f32_host(ha16[m * 16u + k]) * f16_to_f32_host(hbt16[n * 16u + k]);
                sbf += bf16_to_f32_host(habf[m * 16u + k]) * bf16_to_f32_host(hbtbf[n * 16u + k]);
            }
            ref16[m * 16u + n] = s16;
            refbf[m * 16u + n] = sbf + 16.0f * (1.5f * 1.5f); /* + splat(1.5)*splat(1.5) */
        }
    }

    /* Run f16 WMMA (shared A, global B^T, frag_store_f32x8 C). */
    if (amdoss_gpu_buffer_map(ba, &map)) goto done;
    memcpy(map, ha16, sizeof(ha16));
    amdoss_gpu_buffer_unmap(ba);
    if (amdoss_gpu_buffer_map(bb, &map)) goto done;
    memcpy(map, hbt16, sizeof(hbt16));
    amdoss_gpu_buffer_unmap(bb);
    unsigned char karg[64];
    struct amdoss_gpu_kernel_arg_value vals16[] = {
        { .buffer = ba }, { .buffer = bb }, { .buffer = bc }
    };
    amdoss_gpu_buffer *bufs[] = { ba, bb, bc };
    if (amdoss_gpu_kernel_pack_kernarg(obj16, idx16, vals16, 3u, karg, sizeof(karg))) goto done;
    struct amdoss_gpu_kernel k16 = {
        .kernel_index = idx16, .workgroup_size = { 32, 1, 1 },
        .grid_workgroups = { 1, 1, 1 }, .kernarg = karg, .buffers = bufs, .buffer_count = 3u
    };
    if (amdoss_gpu_launch_kernel(gpu, obj16, &k16)) goto done;
    if (amdoss_gpu_buffer_map(bc, &map)) goto done;
    float max_e16 = 0.0f;
    for (uint32_t i = 0; i < 256u; ++i) {
        float err = fabsf(((const float *)map)[i] - ref16[i]);
        if (err > max_e16) max_e16 = err;
    }
    amdoss_gpu_buffer_unmap(bc);
    if (max_e16 > 1e-3f) {
        fprintf(stderr, "FAIL [wmma_mm_f16]: max_err=%g\n", (double)max_e16);
        goto done;
    }

    /* Run bf16 WMMA (global A, global B^T, frag_splat_bf16x16(1.5), frag_store_f32x8 C). */
    if (amdoss_gpu_buffer_map(ba, &map)) goto done;
    memcpy(map, habf, sizeof(habf));
    amdoss_gpu_buffer_unmap(ba);
    if (amdoss_gpu_buffer_map(bb, &map)) goto done;
    memcpy(map, hbtbf, sizeof(hbtbf));
    amdoss_gpu_buffer_unmap(bb);
    float splat_v = 1.5f;
    struct amdoss_gpu_kernel_arg_value valsbf[] = {
        { .buffer = ba }, { .buffer = bb }, { .buffer = bc }, { .data = &splat_v }
    };
    if (amdoss_gpu_kernel_pack_kernarg(objbf, idxbf, valsbf, 4u, karg, sizeof(karg))) goto done;
    struct amdoss_gpu_kernel kbf = {
        .kernel_index = idxbf, .workgroup_size = { 32, 1, 1 },
        .grid_workgroups = { 1, 1, 1 }, .kernarg = karg, .buffers = bufs, .buffer_count = 3u
    };
    if (amdoss_gpu_launch_kernel(gpu, objbf, &kbf)) goto done;
    if (amdoss_gpu_buffer_map(bc, &map)) goto done;
    float max_ebf = 0.0f;
    for (uint32_t i = 0; i < 256u; ++i) {
        float err = fabsf(((const float *)map)[i] - refbf[i]);
        if (err > max_ebf) max_ebf = err;
    }
    amdoss_gpu_buffer_unmap(bc);
    if (max_ebf > 1e-3f) {
        fprintf(stderr, "FAIL [wmma_mm_bf16]: max_err=%g\n", (double)max_ebf);
        goto done;
    }
    printf("PASS [gpu] asymmetric 16x16x16 WMMA f16 (shared LDS, max_err=%.2e) & bf16 (max_err=%.2e)\n",
           (double)max_e16, (double)max_ebf);
    rc = 0;
done:
    amdoss_gpu_code_object_free(objbf);
    amdoss_gpu_code_object_free(obj16);
    amdoss_gpu_buffer_free(bc);
    amdoss_gpu_buffer_free(bb);
    amdoss_gpu_buffer_free(ba);
    return rc;
}

static int test_u64_wave2d_unroll_vec4(amdoss_gpu *gpu) {
    /* 1) u64 64-bit VADDR + f32x4 load4/store4 (global & shared) + unroll(4) non-multiple remainder
     * 2) 2D workgroup(8, 8, 1) wave_reduce_sum/max using v_mbcnt_lo_u32_b32 */
    const char *src_u64 =
        "kernel u64_vec4_rem(global const f32* in_buf, global f32* out_buf,\n"
        "                    uniform u64 base_off, uniform u32 rem_n) workgroup(64) {\n"
        "  shared f32 tile[256];\n"
        "  lane u32 tid = lane_id.x;\n"
        "  lane u64 idx4 = base_off + u64(tid * 4u);\n"
        "  lane f32x4 v = load4(in_buf, idx4);\n"
        "  store4(tile, tid * 4u, v);\n"
        "  barrier();\n"
        "  lane f32x4 sv = load4(tile, tid * 4u);\n"
        "  lane f32x4 scaled = vec4(vec4_get(sv, 0) * 2.0f, vec4_get(sv, 1) * 2.0f,\n"
        "                           vec4_get(sv, 2) * 2.0f, vec4_get(sv, 3) * 2.0f);\n"
        "  store4(out_buf, idx4, scaled);\n"
        "  if (tid == 0u) {\n"
        "    lane f32 sum = 0.0f;\n"
        "    unroll(4) for (uniform u32 k = 0u; k < rem_n; k += 1u) {\n"
        "      sum += in_buf[base_off + u64(k)];\n"
        "    }\n"
        "    out_buf[u64(0u)] = sum;\n"
        "  }\n"
        "}\n";
    const char *src_w2d =
        "kernel wave_2d(global f32* out_sum, global f32* out_max) workgroup(8, 8, 1) {\n"
        "  lane u32 flat = lane_id.y * 8u + lane_id.x;\n"
        "  lane f32 v = f32(flat + 1u);\n"
        "  out_sum[flat] = wave_reduce_sum(v);\n"
        "  out_max[flat] = wave_reduce_max(v);\n"
        "}\n";
    amdoss_gpu_code_object *obj64 = NULL, *obj2d = NULL;
    int idx64 = -1, idx2d = -1;
    if (compile_and_load(gpu, "u64_vec4_rem", src_u64, &obj64, &idx64)) return 1;
    if (compile_and_load(gpu, "wave_2d", src_w2d, &obj2d, &idx2d)) {
        amdoss_gpu_code_object_free(obj64);
        return 1;
    }

    amdoss_gpu_buffer *bin = NULL, *bout = NULL, *bsum = NULL, *bmax = NULL;
    void *map = NULL;
    int rc = 1;
    const uint32_t TOTAL = 512u;
    const uint64_t BASE_OFF = 128ull;
    if (amdoss_gpu_buffer_alloc(gpu, TOTAL * 4u, AMDOSS_GPU_HEAP_GTT, &bin) ||
        amdoss_gpu_buffer_alloc(gpu, TOTAL * 4u, AMDOSS_GPU_HEAP_VRAM, &bout) ||
        amdoss_gpu_buffer_alloc(gpu, 64u * 4u, AMDOSS_GPU_HEAP_VRAM, &bsum) ||
        amdoss_gpu_buffer_alloc(gpu, 64u * 4u, AMDOSS_GPU_HEAP_VRAM, &bmax)) goto done;

    float hin[512];
    for (uint32_t i = 0; i < TOTAL; ++i) hin[i] = (float)(i + 1u) * 0.5f;
    if (amdoss_gpu_buffer_map(bin, &map)) goto done;
    memcpy(map, hin, sizeof(hin));
    amdoss_gpu_buffer_unmap(bin);

    /* Test both rem_n = 29 (main + remainder) and rem_n = 3 (bound < stride, remainder only). */
    const uint32_t rem_cases[2] = { 29u, 3u };
    for (int ci = 0; ci < 2; ++ci) {
        uint64_t bo = BASE_OFF;
        uint32_t rn = rem_cases[ci];
        unsigned char karg[64];
        struct amdoss_gpu_kernel_arg_value vals[] = {
            { .buffer = bin }, { .buffer = bout }, { .data = &bo }, { .data = &rn }
        };
        amdoss_gpu_buffer *bufs[] = { bin, bout };
        if (amdoss_gpu_kernel_pack_kernarg(obj64, idx64, vals, 4u, karg, sizeof(karg))) goto done;
        struct amdoss_gpu_kernel k = {
            .kernel_index = idx64, .workgroup_size = { 64, 1, 1 },
            .grid_workgroups = { 1, 1, 1 }, .kernarg = karg, .buffers = bufs, .buffer_count = 2u
        };
        if (amdoss_gpu_launch_kernel(gpu, obj64, &k)) goto done;

        float want_sum = 0.0f;
        for (uint32_t j = 0; j < rn; ++j) want_sum += hin[BASE_OFF + j];
        if (amdoss_gpu_buffer_map(bout, &map)) goto done;
        const float *got = (const float *)map;
        if (fabsf(got[0] - want_sum) > 1e-3f) {
            fprintf(stderr, "FAIL [u64/unroll rem=%u]: sum=%g want=%g\n",
                    rn, (double)got[0], (double)want_sum);
            amdoss_gpu_buffer_unmap(bout);
            goto done;
        }
        for (uint32_t j = 0; j < 256u; ++j) {
            float want = hin[BASE_OFF + j] * 2.0f;
            if (fabsf(got[BASE_OFF + j] - want) > 1e-4f) {
                fprintf(stderr, "FAIL [u64/vec4]: idx=%u got=%g want=%g\n",
                        j, (double)got[BASE_OFF + j], (double)want);
                amdoss_gpu_buffer_unmap(bout);
                goto done;
            }
        }
        amdoss_gpu_buffer_unmap(bout);
    }

    /* Run 2D (8,8,1) wave_reduce_sum & wave_reduce_max. */
    unsigned char karg2[64];
    struct amdoss_gpu_kernel_arg_value vals2[] = { { .buffer = bsum }, { .buffer = bmax } };
    amdoss_gpu_buffer *bufs2[] = { bsum, bmax };
    if (amdoss_gpu_kernel_pack_kernarg(obj2d, idx2d, vals2, 2u, karg2, sizeof(karg2))) goto done;
    struct amdoss_gpu_kernel k2 = {
        .kernel_index = idx2d, .workgroup_size = { 8, 8, 1 },
        .grid_workgroups = { 1, 1, 1 }, .kernarg = karg2, .buffers = bufs2, .buffer_count = 2u
    };
    if (amdoss_gpu_launch_kernel(gpu, obj2d, &k2)) goto done;

    float gsum[64], gmax[64];
    if (amdoss_gpu_buffer_map(bsum, &map)) goto done;
    memcpy(gsum, map, sizeof(gsum));
    amdoss_gpu_buffer_unmap(bsum);
    if (amdoss_gpu_buffer_map(bmax, &map)) goto done;
    memcpy(gmax, map, sizeof(gmax));
    amdoss_gpu_buffer_unmap(bmax);
    /* Wave 0 (lanes 0..31): sum(1..32)=528, max=32. Wave 1 (lanes 32..63): sum(33..64)=1552, max=64. */
    for (uint32_t i = 0; i < 64u; ++i) {
        float ws = (i < 32u) ? 528.0f : 1552.0f;
        float wm = (i < 32u) ? 32.0f : 64.0f;
        if (fabsf(gsum[i] - ws) > 1e-3f || fabsf(gmax[i] - wm) > 1e-3f) {
            fprintf(stderr, "FAIL [wave_2d]: lane %u sum=%g(want %g) max=%g(want %g)\n",
                    i, (double)gsum[i], (double)ws, (double)gmax[i], (double)wm);
            goto done;
        }
    }
    printf("PASS [gpu] u64 VADDR + vec4 load4/store4 + unroll(4) rem(29,3) + 2D(8x8) wave_reduce exact\n");
    rc = 0;
done:
    amdoss_gpu_code_object_free(obj2d);
    amdoss_gpu_code_object_free(obj64);
    amdoss_gpu_buffer_free(bmax);
    amdoss_gpu_buffer_free(bsum);
    amdoss_gpu_buffer_free(bout);
    amdoss_gpu_buffer_free(bin);
    return rc;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    amdoss_gpu *gpu = NULL;
    int r = amdoss_gpu_open(NULL, &gpu);
    if (r == -ENOENT || r == -EACCES || r == -ENODEV) {
        fprintf(stderr, "SKIP: no usable AMD GPU (%s)\n", strerror(-r));
        return 77;
    }
    if (r != 0) {
        fprintf(stderr, "amdoss_gpu_open failed: %d\n", r);
        return 1;
    }
    struct amdoss_gpu_ip_info comp = {0};
    if (amdoss_gpu_ip_info(gpu, AMDGPU_HW_IP_COMPUTE, 0, &comp) != 0 || comp.major != 11) {
        fprintf(stderr, "SKIP: GFX11 GPU required (found compute %u.%u)\n", comp.major, comp.minor);
        amdoss_gpu_close(gpu);
        return 77;
    }

    int rc = 0;
    if (!rc) rc = test_vadd(gpu);
    if (!rc) rc = test_matvec_and_bench(gpu, argc >= 2 ? argv[1] : NULL);
    if (!rc) rc = test_rmsnorm(gpu);
    if (!rc) rc = test_softmax(gpu);
    if (!rc) rc = test_wmma(gpu);
    if (!rc) rc = test_divergent_cf_and_bf16_and_grid2d(gpu);
    if (!rc) rc = test_diff_rand(gpu);
    if (!rc) rc = test_q8_dot4_and_bench(gpu);
    if (!rc) rc = test_wmma_asymmetric_f16_bf16(gpu);
    if (!rc) rc = test_u64_wave2d_unroll_vec4(gpu);

    amdoss_gpu_close(gpu);
    return rc;
}
