/* SPDX-License-Identifier: MIT */
/* Live AIE2P NPU hardware verification for Layer 3 cleanroom compiler (libamdoss_ir).
 * Compiles .amdoss.k kernels directly to AIE2P PDI + insts.bin in memory and runs
 * them on /dev/accel/accel0. Exits 77 (CTest SKIP) when no XDNA NPU is present. */
#include "amdoss/ir.h"
#include "amdoss/npu.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NPU_TIMEOUT_MS 30000u

static float bf16_to_float(uint16_t h) {
    uint32_t bits = (uint32_t)h << 16;
    float f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

static uint16_t float_to_bf16(float f) {
    uint32_t bits;
    memcpy(&bits, &f, sizeof(bits));
    return (uint16_t)((bits + 0x7fffu + ((bits >> 16) & 1u)) >> 16);
}

static int run_npu_compiled(amdoss_npu *npu, const struct amdoss_ir_aie2p_output *img,
                            amdoss_npu_buffer **bos, const size_t *sizes, uint32_t nbo) {
    amdoss_npu_buffer *pdi = NULL, *inst = NULL, *cmd = NULL;
    uint32_t ctx = 0u, state = 0u;
    uint64_t seq = 0u;
    int rc = 1;

    if (amdoss_npu_buffer_create(npu, img->pdi_size, AMDOSS_NPU_BUFFER_DEVICE, &pdi) ||
        amdoss_npu_buffer_create(npu, img->insts_size, AMDOSS_NPU_BUFFER_DEVICE, &inst) ||
        amdoss_npu_buffer_create(npu, 4096u, AMDOSS_NPU_BUFFER_COMMAND, &cmd)) goto done;

    memcpy(amdoss_npu_buffer_map(pdi), img->pdi, img->pdi_size);
    uint32_t *stream = amdoss_npu_buffer_map(inst);
    memcpy(stream, img->insts, img->insts_size);
    size_t words = img->insts_size / sizeof(uint32_t);

    if (amdoss_npu_context_create(npu, 1u, 0u, &ctx)) goto done;
    struct amdoss_npu_cu cu = { .pdi = pdi, .function = 0u };
    if (amdoss_npu_context_configure(npu, ctx, &cu, 1u)) goto done;

    uint64_t addrs[4] = { 0, 0, 0, 0 };
    for (uint32_t i = 0; i < nbo; ++i) {
        uint64_t dev_addr = amdoss_npu_buffer_device_address(bos[i]);
        addrs[i] = dev_addr ? dev_addr : (uint64_t)(uintptr_t)amdoss_npu_buffer_map(bos[i]);
    }
    if (amdoss_npu_transaction_resolve_ddr_patches(stream, &words, addrs, nbo, UINT64_C(0x80000000)))
        goto done;

    for (uint32_t i = 0; i < nbo; ++i) {
        if (amdoss_npu_buffer_sync(bos[i], 0, 0, sizes[i])) goto done;
    }
    if (amdoss_npu_buffer_sync(inst, 0, 0, words * sizeof(uint32_t))) goto done;

    uint64_t inst_addr = amdoss_npu_buffer_device_address(inst);
    uint32_t regs[13];
    memset(regs, 0, sizeof(regs));
    regs[0] = 3u;
    regs[1] = 0u;
    regs[2] = (uint32_t)inst_addr;
    regs[3] = (uint32_t)(inst_addr >> 32);
    regs[4] = (uint32_t)words;
    for (uint32_t i = 0; i < nbo; ++i) {
        regs[5u + i * 2u] = (uint32_t)addrs[i];
        regs[6u + i * 2u] = (uint32_t)(addrs[i] >> 32);
    }
    if (amdoss_npu_command_build_npu(cmd, inst, 0u, regs, 5u + nbo * 2u)) goto done;

    uint32_t handles[5];
    handles[0] = amdoss_npu_buffer_handle(inst);
    for (uint32_t i = 0; i < nbo; ++i) handles[i + 1u] = amdoss_npu_buffer_handle(bos[i]);

    if (amdoss_npu_submit(npu, ctx, amdoss_npu_buffer_handle(cmd), handles, nbo + 1u, &seq) ||
        amdoss_npu_wait(npu, ctx, seq, NPU_TIMEOUT_MS) ||
        amdoss_npu_command_state(cmd, &state) || state != 4u) {
        fprintf(stderr, "NPU execution failed (state=%u)\n", state);
        goto done;
    }
    for (uint32_t i = 0; i < nbo; ++i) {
        if (amdoss_npu_buffer_sync(bos[i], 1, 0, sizes[i])) goto done;
    }
    rc = 0;

done:
    if (ctx) amdoss_npu_context_destroy(npu, ctx);
    amdoss_npu_buffer_destroy(cmd);
    amdoss_npu_buffer_destroy(inst);
    amdoss_npu_buffer_destroy(pdi);
    return rc;
}

static int test_npu_scalar_sq7(amdoss_npu *npu) {
    const uint32_t N = 1024u;
    const char *src =
        "kernel npu_sq7(global const i32* in_buf[1024 : tile 32 : depth 2],\n"
        "               global i32* out_buf[1024 : tile 32 : depth 2]) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  lane i32 x = in_buf[i];\n"
        "  out_buf[i] = x * x + 7;\n"
        "}\n";
    struct amdoss_ir_aie2p_output img;
    struct amdoss_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    if (amdoss_ir_compile_source_aie2p(src, &img, &diag)) {
        fprintf(stderr, "FAIL [npu_sq7] compile: %s\n", diag.message);
        return 1;
    }

    amdoss_npu_buffer *in_bo = NULL, *out_bo = NULL;
    int rc = 1;
    if (amdoss_npu_buffer_create(npu, N * 4u, AMDOSS_NPU_BUFFER_SHMEM, &in_bo) ||
        amdoss_npu_buffer_create(npu, N * 4u, AMDOSS_NPU_BUFFER_SHMEM, &out_bo)) goto done;

    int32_t *in = amdoss_npu_buffer_map(in_bo);
    int32_t *out = amdoss_npu_buffer_map(out_bo);
    for (uint32_t i = 0; i < N; ++i) in[i] = (int32_t)(i % 41u) - 20;
    memset(out, 0xcd, N * 4u);

    amdoss_npu_buffer *bos[2] = { in_bo, out_bo };
    size_t szs[2] = { N * 4u, N * 4u };
    if (run_npu_compiled(npu, &img, bos, szs, 2u)) goto done;

    for (uint32_t i = 0; i < N; ++i) {
        int32_t want = in[i] * in[i] + 7;
        if (out[i] != want) {
            fprintf(stderr, "FAIL [npu_sq7]: out[%u] = %d, want %d\n", i, out[i], want);
            goto done;
        }
    }
    printf("PASS [npu] scalar i32 x*x+7 (%u elems, %u bundles, %u VLIW-packed)\n",
           N, img.bundle_count, img.packed_bundles);
    rc = 0;
done:
    amdoss_npu_buffer_destroy(out_bo);
    amdoss_npu_buffer_destroy(in_bo);
    amdoss_ir_aie2p_output_free(&img);
    return rc;
}

static int test_npu_bf16_sq_add(amdoss_npu *npu) {
    const uint32_t N = 2048u;
    const char *src =
        "kernel npu_bf16(global const bf16* in_buf[2048 : tile 64 : depth 2],\n"
        "                global bf16* out_buf[2048 : tile 64 : depth 2]) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  lane f32 x = f32(in_buf[i]);\n"
        "  out_buf[i] = bf16(x * x + x);\n"
        "}\n";
    struct amdoss_ir_aie2p_output img;
    struct amdoss_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    if (amdoss_ir_compile_source_aie2p(src, &img, &diag)) {
        fprintf(stderr, "FAIL [npu_bf16] compile: %s\n", diag.message);
        return 1;
    }

    amdoss_npu_buffer *in_bo = NULL, *out_bo = NULL;
    int rc = 1;
    if (amdoss_npu_buffer_create(npu, N * 2u, AMDOSS_NPU_BUFFER_SHMEM, &in_bo) ||
        amdoss_npu_buffer_create(npu, N * 2u, AMDOSS_NPU_BUFFER_SHMEM, &out_bo)) goto done;

    uint16_t *in = amdoss_npu_buffer_map(in_bo);
    uint16_t *out = amdoss_npu_buffer_map(out_bo);
    for (uint32_t i = 0; i < N; ++i) in[i] = float_to_bf16(((float)((int)(i % 33u) - 16)) * 0.25f);
    memset(out, 0xcd, N * 2u);

    amdoss_npu_buffer *bos[2] = { in_bo, out_bo };
    size_t szs[2] = { N * 2u, N * 2u };
    if (run_npu_compiled(npu, &img, bos, szs, 2u)) goto done;

    for (uint32_t i = 0; i < N; ++i) {
        float x = bf16_to_float(in[i]);
        uint16_t want = float_to_bf16(x * x + x);
        if (out[i] != want) {
            fprintf(stderr, "FAIL [npu_bf16]: out[%u] = 0x%04x, want 0x%04x\n", i, out[i], want);
            goto done;
        }
    }
    printf("PASS [npu] 32-lane bf16 x*x+x (%u lanes bit-exact, %u bundles, %u VLIW-packed)\n",
           N, img.bundle_count, img.packed_bundles);
    rc = 0;
done:
    amdoss_npu_buffer_destroy(out_bo);
    amdoss_npu_buffer_destroy(in_bo);
    amdoss_ir_aie2p_output_free(&img);
    return rc;
}

static int test_npu_matvec_bf16(amdoss_npu *npu) {
    const uint32_t ROWS = 256u, COLS = 64u, CHUNK = 32u;
    const char *src =
        "kernel npu_mv(global const bf16* x[64 : tile 64 : depth 1],\n"
        "              global const bf16* w[16384 : tile 2048 : depth 2],\n"
        "              global bf16* y[256 : tile 32 : depth 2]) {\n"
        "  npu_matvec_bf16(w, x, y, 256, 64);\n"
        "}\n";
    struct amdoss_ir_aie2p_output img;
    struct amdoss_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    if (amdoss_ir_compile_source_aie2p(src, &img, &diag)) {
        fprintf(stderr, "FAIL [npu_matvec] compile: %s\n", diag.message);
        return 1;
    }

    static uint16_t w[256][64];
    uint16_t x[64], ref[256];
    for (uint32_t k = 0; k < COLS; ++k)
        x[k] = float_to_bf16((float)((int)((k * 29u + 3u) % 33u) - 16) / 8.0f);
    for (uint32_t r = 0; r < ROWS; ++r)
        for (uint32_t k = 0; k < COLS; ++k)
            w[r][k] = float_to_bf16((float)((int)((r * 13u + k * 7u + r * k) % 33u) - 16) / 8.0f);
    for (uint32_t r = 0; r < ROWS; ++r) {
        float sum = 0.0f;
        for (uint32_t k = 0; k < COLS; ++k) sum += bf16_to_float(w[r][k]) * bf16_to_float(x[k]);
        ref[r] = float_to_bf16(sum);
    }

    amdoss_npu_buffer *x_bo = NULL, *w_bo = NULL, *y_bo = NULL;
    int rc = 1;
    if (amdoss_npu_buffer_create(npu, sizeof(x), AMDOSS_NPU_BUFFER_SHMEM, &x_bo) ||
        amdoss_npu_buffer_create(npu, sizeof(w), AMDOSS_NPU_BUFFER_SHMEM, &w_bo) ||
        amdoss_npu_buffer_create(npu, sizeof(ref), AMDOSS_NPU_BUFFER_SHMEM, &y_bo)) goto done;

    memcpy(amdoss_npu_buffer_map(x_bo), x, sizeof(x));
    uint16_t *packed = amdoss_npu_buffer_map(w_bo);
    for (uint32_t c = 0; c < ROWS / CHUNK; ++c)
        for (uint32_t k = 0; k < COLS; ++k)
            for (uint32_t j = 0; j < CHUNK; ++j)
                packed[(c * COLS + k) * CHUNK + j] = w[c * CHUNK + j][k];
    uint16_t *y = amdoss_npu_buffer_map(y_bo);
    memset(y, 0xcd, sizeof(ref));

    amdoss_npu_buffer *bos[3] = { x_bo, w_bo, y_bo };
    size_t szs[3] = { sizeof(x), sizeof(w), sizeof(ref) };
    if (run_npu_compiled(npu, &img, bos, szs, 3u)) goto done;

    for (uint32_t r = 0; r < ROWS; ++r) {
        if (y[r] != ref[r]) {
            fprintf(stderr, "FAIL [npu_matvec]: y[%u] = 0x%04x, want 0x%04x\n", r, y[r], ref[r]);
            goto done;
        }
    }
    printf("PASS [npu] bf16 matvec (%ux%u bit-exact, %u bundles, %u VLIW-packed)\n",
           ROWS, COLS, img.bundle_count, img.packed_bundles);
    rc = 0;
done:
    amdoss_npu_buffer_destroy(y_bo);
    amdoss_npu_buffer_destroy(w_bo);
    amdoss_npu_buffer_destroy(x_bo);
    amdoss_ir_aie2p_output_free(&img);
    return rc;
}

int main(void) {
    amdoss_npu *npu = NULL;
    int rc = amdoss_npu_open(&npu, NULL);
    if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
        fprintf(stderr, "SKIP: no usable AMDXDNA NPU (%s)\n", strerror(-rc));
        return 77;
    }
    if (rc != 0) {
        fprintf(stderr, "amdoss_npu_open failed: %d\n", rc);
        return 1;
    }

    int err = 0;
    if (!err) err = test_npu_scalar_sq7(npu);
    if (!err) err = test_npu_bf16_sq_add(npu);
    if (!err) err = test_npu_matvec_bf16(npu);

    amdoss_npu_close(npu);
    return err;
}
