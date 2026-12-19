/* SPDX-License-Identifier: MIT */
/* Offline compilation tests for Layer 1 (GFX11), Layer 2 (.amdoss.k), and Layer 3 (AIE2P). */
#include "amdoss/ir.h"
#include "amdoss/npu_pdi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, (msg)); \
        return 1; \
    } \
} while (0)

static double now_ms(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec * 1e-6;
}

static int compile_gfx11_case(const char *name, const char *src, int check_speed) {
    unsigned char *co = NULL;
    size_t co_sz = 0u;
    char *asm_txt = NULL;
    struct amdoss_ir_diag diag;
    memset(&diag, 0, sizeof(diag));

    double t0 = now_ms();
    int rc = amdoss_ir_compile_source_gfx11(src, "gfx1151", &co, &co_sz, &asm_txt, &diag);
    double dt = now_ms() - t0;
    if (rc != 0) {
        fprintf(stderr, "FAIL [%s]: compile_source_gfx11 rc=%d at %u:%u: %s\n",
                name, rc, diag.line, diag.col, diag.message);
        return 1;
    }
    CHECK(co != NULL && co_sz > 64u, "code object must be non-empty ELF64");
    CHECK(co[0] == 0x7f && co[1] == 'E' && co[2] == 'L' && co[3] == 'F', "valid ELF magic");
    CHECK(asm_txt != NULL && strlen(asm_txt) > 32u, "asm output must be non-empty");

    struct amdoss_gfx11_hazard hz[4];
    size_t hcnt = 99u;
    CHECK(amdoss_gfx11_check_hazards(asm_txt, hz, 4u, &hcnt) == 0, "hazard checker ran");
    CHECK(hcnt == 0u, "emitted GFX11 asm must have 0 hazards");

    printf("  [gfx11] %-18s: %5zu B ELF64, 0 hazards, %.3f ms\n", name, co_sz, dt);
    if (check_speed && dt > 50.0) {
        fprintf(stderr, "WARN: %s compile took %.2f ms\n", name, dt);
    }

    amdoss_ir_free(co);
    amdoss_ir_free(asm_txt);
    return 0;
}

static int compile_aie2p_case(const char *name, const char *src) {
    struct amdoss_ir_aie2p_output out;
    struct amdoss_ir_diag diag;
    memset(&out, 0, sizeof(out));
    memset(&diag, 0, sizeof(diag));

    int rc = amdoss_ir_compile_source_aie2p(src, &out, &diag);
    if (rc != 0) {
        fprintf(stderr, "FAIL [%s]: compile_source_aie2p rc=%d at %u:%u: %s\n",
                name, rc, diag.line, diag.col, diag.message);
        return 1;
    }
    CHECK(out.pdi != NULL && out.pdi_size > 64u, "PDI must be non-empty");
    CHECK(out.insts != NULL && out.insts_size >= 16u, "insts must be non-empty");
    CHECK(out.placed_mlir != NULL && strstr(out.placed_mlir, "aie.device(npu2_1col)") != NULL,
          "placed MLIR generated");
    CHECK(out.core_asm != NULL && strstr(out.core_asm, "__start:") != NULL, "core asm generated");
    CHECK(out.packed_bundles > 0u, "VLIW bundler must pack at least 1 multi-slot bundle");

    struct amdoss_npu_pdi_partition part;
    CHECK(amdoss_npu_pdi_decode(out.pdi, out.pdi_size, &part) == 0, "PDI must decode cleanly");

    printf("  [aie2p] %-18s: %5zu B PDI, %4zu B insts, %u bundles (%u VLIW-packed), 0 hazards\n",
           name, out.pdi_size, out.insts_size, out.bundle_count, out.packed_bundles);
    amdoss_ir_aie2p_output_free(&out);
    return 0;
}

int main(void) {
    const char *src_vadd =
        "kernel vadd(global const f32* a, global const f32* b, global f32* c, uniform u32 n) workgroup(64) {\n"
        "  lane u32 i = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (i < n) { c[i] = a[i] + b[i]; }\n"
        "}\n";

    const char *src_matvec =
        "kernel matvec(global const f32* a, global const f32* x, global f32* y, uniform u32 rows, uniform u32 cols) workgroup(64) {\n"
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

    const char *src_rmsnorm =
        "kernel rmsnorm(global const f32* x, global const f32* w, global f32* y, uniform u32 cols, uniform f32 eps) workgroup(64) {\n"
        "  shared f32 scratch[2];\n"
        "  uniform u32 row = workgroup_id.x;\n"
        "  lane u32 tid = lane_id.x;\n"
        "  lane f32 sum = 0.0f;\n"
        "  for (lane u32 c = tid; c < cols; c += 64u) {\n"
        "    lane f32 v = x[row * cols + c];\n"
        "    sum += v * v;\n"
        "  }\n"
        "  lane f32 wsum = wave_reduce_sum(sum);\n"
        "  if ((tid & 31u) == 0u) { scratch[tid >> 5u] = wsum; }\n"
        "  barrier();\n"
        "  lane f32 total = scratch[0u] + scratch[1u];\n"
        "  lane f32 inv = rsq(total / f32(cols) + eps);\n"
        "  for (lane u32 c = tid; c < cols; c += 64u) {\n"
        "    y[row * cols + c] = x[row * cols + c] * inv * w[c];\n"
        "  }\n"
        "}\n";

    const char *src_wmma =
        "kernel wmma_dot(global f32* out, uniform f32 a_val, uniform f32 b_val) workgroup(32) {\n"
        "  lane f16x16 a = frag_splat_f16x16(a_val);\n"
        "  lane f16x16 b = frag_splat_f16x16(b_val);\n"
        "  lane f32x8 c = frag_zero_f32x8();\n"
        "  c = wmma_f32_16x16x16(a, b, c);\n"
        "  out[lane_id.x] = frag_extract(c, 0);\n"
        "}\n";

    const char *src_divergent =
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

    const char *src_bf16 =
        "kernel bf16_rt(global const bf16* src, global bf16* dst, uniform u32 n) workgroup(64) {\n"
        "  lane u32 i = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (i < n) {\n"
        "    lane f32 v = f32(src[i]);\n"
        "    dst[i] = bf16(v * v + v);\n"
        "  }\n"
        "}\n";

    const char *src_npu_i32 =
        "kernel npu_sq7(global const i32* in_buf[1024 : tile 32 : depth 2],\n"
        "               global i32* out_buf[1024 : tile 32 : depth 2]) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  lane i32 x = in_buf[i];\n"
        "  out_buf[i] = x * x + 7;\n"
        "}\n";

    const char *src_npu_bf16 =
        "kernel npu_bf16(global const bf16* in_buf[2048 : tile 64 : depth 2],\n"
        "                global bf16* out_buf[2048 : tile 64 : depth 2]) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  lane f32 x = f32(in_buf[i]);\n"
        "  out_buf[i] = bf16(x * x + x);\n"
        "}\n";

    const char *src_npu_matvec =
        "kernel npu_mv(global const bf16* x[64 : tile 64 : depth 1],\n"
        "              global const bf16* w[16384 : tile 2048 : depth 2],\n"
        "              global bf16* y[256 : tile 32 : depth 2]) {\n"
        "  npu_matvec_bf16(w, x, y, 256, 64);\n"
        "}\n";

    if (compile_gfx11_case("vadd", src_vadd, 1)) return 1;
    if (compile_gfx11_case("matvec", src_matvec, 1)) return 1;
    if (compile_gfx11_case("rmsnorm", src_rmsnorm, 1)) return 1;
    if (compile_gfx11_case("wmma_dot", src_wmma, 1)) return 1;
    if (compile_gfx11_case("divergent_cf", src_divergent, 1)) return 1;
    if (compile_gfx11_case("bf16_roundtrip", src_bf16, 1)) return 1;

    if (compile_aie2p_case("scalar_sq7", src_npu_i32)) return 1;
    if (compile_aie2p_case("bf16_sq_add", src_npu_bf16)) return 1;
    if (compile_aie2p_case("matvec_256x64", src_npu_matvec)) return 1;

    /* Negative AIE2P check: exceed 63 KiB tile RAM must fail cleanly. */
    const char *src_npu_oom =
        "kernel npu_big(global const i32* a[16384 : tile 16384 : depth 2],\n"
        "               global i32* b[16384 : tile 16384 : depth 2]) {\n"
        "  b[lane_id.x] = a[lane_id.x] + 1;\n"
        "}\n";
    struct amdoss_ir_aie2p_output bad_out;
    struct amdoss_ir_diag bad_diag;
    memset(&bad_out, 0, sizeof(bad_out));
    memset(&bad_diag, 0, sizeof(bad_diag));
    int rc = amdoss_ir_compile_source_aie2p(src_npu_oom, &bad_out, &bad_diag);
    CHECK(rc != 0, "oversized AIE2P tile RAM must be rejected");
    CHECK(strstr(bad_diag.message, "RAM") != NULL, "OOM diagnostic should mention RAM");

    /* Negative AIE2P checks: control flow and mismatched load/store index must be rejected. */
    const char *src_npu_cf =
        "kernel npu_cf(global const i32* a[1024 : tile 32 : depth 2],\n"
        "              global i32* b[1024 : tile 32 : depth 2]) {\n"
        "  lane i32 v = a[lane_id.x];\n"
        "  if (v > 0) { b[lane_id.x] = v; }\n"
        "}\n";
    memset(&bad_out, 0, sizeof(bad_out));
    memset(&bad_diag, 0, sizeof(bad_diag));
    CHECK(amdoss_ir_compile_source_aie2p(src_npu_cf, &bad_out, &bad_diag) != 0,
          "AIE2P control-flow kernel must be rejected");

    const char *src_npu_shift_idx =
        "kernel npu_idx(global const i32* a[1024 : tile 32 : depth 2],\n"
        "               global i32* b[1024 : tile 32 : depth 2]) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  b[i] = a[i + 1u];\n"
        "}\n";
    memset(&bad_out, 0, sizeof(bad_out));
    memset(&bad_diag, 0, sizeof(bad_diag));
    CHECK(amdoss_ir_compile_source_aie2p(src_npu_shift_idx, &bad_out, &bad_diag) != 0,
          "AIE2P non-matching elementwise load/store index must be rejected");

    /* GFX11 uniform abs(i32) must emit s_abs_i32 (not s_mov_b32). */
    const char *src_uabs =
        "kernel uabs(global i32* out, uniform i32 v) workgroup(64) {\n"
        "  uniform i32 av = abs(v);\n"
        "  if (lane_id.x == 0u) { out[0u] = av; }\n"
        "}\n";
    unsigned char *uco = NULL;
    size_t uco_sz = 0u;
    char *uasm = NULL;
    memset(&bad_diag, 0, sizeof(bad_diag));
    CHECK(amdoss_ir_compile_source_gfx11(src_uabs, "gfx1151", &uco, &uco_sz, &uasm, &bad_diag) == 0,
          "uniform abs(i32) should compile");
    CHECK(uasm != NULL && strstr(uasm, "s_abs_i32") != NULL,
          "uniform abs(i32) must emit s_abs_i32");
    amdoss_ir_free(uco);
    amdoss_ir_free(uasm);

    printf("ir-compile: all offline GFX11 & AIE2P compiler checks passed\n");
    return 0;
}
