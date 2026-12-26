/* SPDX-License-Identifier: MIT */
/* Offline compilation tests for Layer 1 (GFX11), Layer 2 (.kiln.k), and Layer 3 (AIE2P). */
#include "kiln/ir.h"
#include "kiln/npu_pdi.h"

#include <errno.h>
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
    struct kiln_ir_diag diag;
    memset(&diag, 0, sizeof(diag));

    double t0 = now_ms();
    int rc = kiln_ir_compile_source_gfx11(src, "gfx1151", &co, &co_sz, &asm_txt, &diag);
    double dt = now_ms() - t0;
    if (rc != 0) {
        fprintf(stderr, "FAIL [%s]: compile_source_gfx11 rc=%d at %u:%u: %s\n",
                name, rc, diag.line, diag.col, diag.message);
        return 1;
    }
    CHECK(co != NULL && co_sz > 64u, "code object must be non-empty ELF64");
    CHECK(co[0] == 0x7f && co[1] == 'E' && co[2] == 'L' && co[3] == 'F', "valid ELF magic");
    CHECK(asm_txt != NULL && strlen(asm_txt) > 32u, "asm output must be non-empty");

    struct kiln_gfx11_hazard hz[4];
    size_t hcnt = 99u;
    CHECK(kiln_gfx11_check_hazards(asm_txt, hz, 4u, &hcnt) == 0, "hazard checker ran");
    CHECK(hcnt == 0u, "emitted GFX11 asm must have 0 hazards");

    printf("  [gfx11] %-18s: %5zu B ELF64, 0 hazards, %.3f ms\n", name, co_sz, dt);
    if (check_speed && dt > 50.0) {
        fprintf(stderr, "WARN: %s compile took %.2f ms\n", name, dt);
    }

    kiln_ir_free(co);
    kiln_ir_free(asm_txt);
    return 0;
}

static int compile_aie2p_case(const char *name, const char *src, uint32_t expected_cols) {
    struct kiln_ir_aie2p_output out;
    struct kiln_ir_diag diag;
    memset(&out, 0, sizeof(out));
    memset(&diag, 0, sizeof(diag));

    int rc = kiln_ir_compile_source_aie2p(src, &out, &diag);
    if (rc != 0) {
        fprintf(stderr, "FAIL [%s]: compile_source_aie2p rc=%d at %u:%u: %s\n",
                name, rc, diag.line, diag.col, diag.message);
        return 1;
    }
    const char *exp_dev = (expected_cols == 1u) ? "aie.device(npu2_1col)"
                          : (expected_cols == 2u ? "aie.device(npu2_2col)"
                             : (expected_cols == 4u ? "aie.device(npu2_4col)"
                                : "aie.device(npu2)"));
    CHECK(out.pdi != NULL && out.pdi_size > 64u, "PDI must be non-empty");
    CHECK(out.insts != NULL && out.insts_size >= 16u, "insts must be non-empty");
    CHECK(out.columns == expected_cols, "output columns must match expected");
    CHECK(out.placed_mlir != NULL && strstr(out.placed_mlir, exp_dev) != NULL,
          "placed MLIR device must match column count");
    CHECK(out.core_asm != NULL && strstr(out.core_asm, "__start:") != NULL, "core asm generated");
    CHECK(out.packed_bundles > 0u, "VLIW bundler must pack at least 1 multi-slot bundle");

    struct kiln_npu_pdi_partition part;
    CHECK(kiln_npu_pdi_decode(out.pdi, out.pdi_size, &part) == 0, "PDI must decode cleanly");

    printf("  [aie2p] %-18s: %u col, %5zu B PDI, %4zu B insts, %u bundles (%u VLIW-packed), 0 hazards\n",
           name, out.columns, out.pdi_size, out.insts_size, out.bundle_count, out.packed_bundles);
    kiln_ir_aie2p_output_free(&out);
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

    if (compile_aie2p_case("scalar_sq7", src_npu_i32, 1u)) return 1;
    if (compile_aie2p_case("bf16_sq_add", src_npu_bf16, 1u)) return 1;
    if (compile_aie2p_case("matvec_256x64", src_npu_matvec, 1u)) return 1;

    /* Track 2 multi-column AIE2P cases (2, 4, and 8 columns -> npu2_2col, npu2_4col, npu2). */
    const char *src_npu_i32_8c =
        "kernel npu_sq7_8c(global const i32* in_buf[8192 : tile 32 : depth 2],\n"
        "                  global i32* out_buf[8192 : tile 32 : depth 2]) columns(8) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  lane i32 x = in_buf[i];\n"
        "  out_buf[i] = x * x + 7;\n"
        "}\n";
    const char *src_npu_bf16_4c =
        "kernel npu_bf16_4c(global const bf16* in_buf[8192 : tile 64 : depth 2],\n"
        "                   global bf16* out_buf[8192 : tile 64 : depth 2]) columns(4) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  lane f32 x = f32(in_buf[i]);\n"
        "  out_buf[i] = bf16(x * x + x);\n"
        "}\n";
    const char *src_npu_mv_2c =
        "kernel npu_mv_2c(global const bf16* x[64 : tile 64 : depth 1],\n"
        "                 global const bf16* w[32768 : tile 2048 : depth 2],\n"
        "                 global bf16* y[512 : tile 32 : depth 2]) columns(2) {\n"
        "  npu_matvec_bf16(w, x, y, 512, 64);\n"
        "}\n";
    const char *src_npu_mv_8c =
        "kernel npu_mv_8c(global const bf16* x[64 : tile 64 : depth 1],\n"
        "                 global const bf16* w[131072 : tile 2048 : depth 2],\n"
        "                 global bf16* y[2048 : tile 32 : depth 2]) columns(8) {\n"
        "  npu_matvec_bf16(w, x, y, 2048, 64);\n"
        "}\n";
    if (compile_aie2p_case("scalar_sq7_8col", src_npu_i32_8c, 8u)) return 1;
    if (compile_aie2p_case("bf16_sq_add_4col", src_npu_bf16_4c, 4u)) return 1;
    if (compile_aie2p_case("matvec_512x64_2c", src_npu_mv_2c, 2u)) return 1;
    if (compile_aie2p_case("matvec_2048x64_8c", src_npu_mv_8c, 8u)) return 1;

    /* Negative multi-column checks: indivisible shard and >32-char FIFO symbol name. */
    const char *src_npu_bad_shard =
        "kernel bad_sh(global const i32* a[160 : tile 32 : depth 2],\n"
        "              global i32* b[160 : tile 32 : depth 2]) columns(8) {\n"
        "  b[lane_id.x] = a[lane_id.x] + 1;\n"
        "}\n";
    struct kiln_ir_aie2p_output bad_mc;
    struct kiln_ir_diag bad_mc_diag;
    memset(&bad_mc, 0, sizeof(bad_mc));
    memset(&bad_mc_diag, 0, sizeof(bad_mc_diag));
    CHECK(kiln_ir_compile_source_aie2p(src_npu_bad_shard, &bad_mc, &bad_mc_diag) != 0,
          "non-divisible 8-column shard must be rejected");

    const char *src_npu_long_name =
        "kernel bad_nm(global const i32* this_fifo_name_is_far_too_long_for_cols[8192 : tile 32 : depth 2],\n"
        "              global i32* out_buf[8192 : tile 32 : depth 2]) columns(8) {\n"
        "  out_buf[lane_id.x] = this_fifo_name_is_far_too_long_for_cols[lane_id.x] + 1;\n"
        "}\n";
    memset(&bad_mc, 0, sizeof(bad_mc));
    memset(&bad_mc_diag, 0, sizeof(bad_mc_diag));
    CHECK(kiln_ir_compile_source_aie2p(src_npu_long_name, &bad_mc, &bad_mc_diag) != 0,
          "multi-column param name > 32 chars must be rejected");

    /* Negative AIE2P check: exceed 63 KiB tile RAM must fail cleanly. */
    const char *src_npu_oom =
        "kernel npu_big(global const i32* a[16384 : tile 16384 : depth 2],\n"
        "               global i32* b[16384 : tile 16384 : depth 2]) {\n"
        "  b[lane_id.x] = a[lane_id.x] + 1;\n"
        "}\n";
    struct kiln_ir_aie2p_output bad_out;
    struct kiln_ir_diag bad_diag;
    memset(&bad_out, 0, sizeof(bad_out));
    memset(&bad_diag, 0, sizeof(bad_diag));
    int rc = kiln_ir_compile_source_aie2p(src_npu_oom, &bad_out, &bad_diag);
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
    CHECK(kiln_ir_compile_source_aie2p(src_npu_cf, &bad_out, &bad_diag) != 0,
          "AIE2P control-flow kernel must be rejected");

    const char *src_npu_shift_idx =
        "kernel npu_idx(global const i32* a[1024 : tile 32 : depth 2],\n"
        "               global i32* b[1024 : tile 32 : depth 2]) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  b[i] = a[i + 1u];\n"
        "}\n";
    memset(&bad_out, 0, sizeof(bad_out));
    memset(&bad_diag, 0, sizeof(bad_diag));
    CHECK(kiln_ir_compile_source_aie2p(src_npu_shift_idx, &bad_out, &bad_diag) != 0,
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
    CHECK(kiln_ir_compile_source_gfx11(src_uabs, "gfx1151", &uco, &uco_sz, &uasm, &bad_diag) == 0,
          "uniform abs(i32) should compile");
    CHECK(uasm != NULL && strstr(uasm, "s_abs_i32") != NULL,
          "uniform abs(i32) must emit s_abs_i32");
    kiln_ir_free(uco);
    kiln_ir_free(uasm);

    /* GFX11 Track 1 checks: dot4_i32_i8 (neg_lo:[1,1,0]), load4 (b128), FIFO vmcnt(N),
     * u64 64-bit VADDR, wmma_bf16 + frag_load_shared + frag_store, unroll(4), mbcnt wave_reduce. */
    const char *src_q8_pipe =
        "kernel q8_pipe(global const i8* w, global const i8* x, global i32* out,\n"
        "               uniform u32 cols) workgroup(64) {\n"
        "  lane u32 row = workgroup_id.x * 64u + lane_id.x;\n"
        "  lane i32 acc = 0;\n"
        "  unroll(4) for (uniform u32 k = 0u; k < cols; k += 16u) {\n"
        "    lane u32x4 wv = load4(w, row * cols + k);\n"
        "    lane u32x4 xv = load4(x, k);\n"
        "    acc = dot4_i32_i8(vec4_get(wv, 0), vec4_get(xv, 0), acc);\n"
        "    acc = dot4_i32_i8(vec4_get(wv, 1), vec4_get(xv, 1), acc);\n"
        "    acc = dot4_i32_i8(vec4_get(wv, 2), vec4_get(xv, 2), acc);\n"
        "    acc = dot4_i32_i8(vec4_get(wv, 3), vec4_get(xv, 3), acc);\n"
        "  }\n"
        "  out[row] = acc;\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_q8_pipe, "gfx1151", &uco, &uco_sz, &uasm, &bad_diag) == 0,
          "q8_pipe should compile");
    CHECK(uasm && strstr(uasm, "global_load_b128") != NULL, "load4 must emit global_load_b128");
    CHECK(strstr(uasm, "v_dot4_i32_iu8") != NULL && strstr(uasm, "neg_lo:[1,1,0]") != NULL,
          "dot4_i32_i8 must emit v_dot4_i32_iu8 with neg_lo:[1,1,0]");
    CHECK(strstr(uasm, "s_waitcnt vmcnt(1)\n") != NULL, "paired loads must emit FIFO s_waitcnt vmcnt(1)");
    kiln_ir_free(uco);
    kiln_ir_free(uasm);

    const char *src_u64 =
        "kernel addr64(global const f32* a, global f32* b, uniform u64 base_off, uniform u32 n) workgroup(64) {\n"
        "  lane u32 tid = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (tid < n) {\n"
        "    lane u64 idx = base_off + u64(tid);\n"
        "    b[idx] = a[idx] * 2.0f;\n"
        "  }\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_u64, "gfx1151", &uco, &uco_sz, &uasm, &bad_diag) == 0,
          "u64 VADDR kernel should compile");
    CHECK(uasm && strstr(uasm, "v_lshlrev_b64") != NULL &&
          strstr(uasm, "v_add_co_u32") != NULL &&
          strstr(uasm, "v_add_co_ci_u32_e64") != NULL &&
          strstr(uasm, ", off") != NULL,
          "u64 indexing must scale in 64-bit and use VADDR off mode");
    kiln_ir_free(uco);
    kiln_ir_free(uasm);

    const char *src_wmma_bf16 =
        "kernel wmma_bf16_sh(global const bf16* a, global const bf16* b, global f32* c) workgroup(32) {\n"
        "  shared bf16 sa[256];\n"
        "  lane u32 tid = lane_id.x;\n"
        "  for (uniform u32 k = 0u; k < 256u; k += 32u) {\n"
        "    sa[k + tid] = a[k + tid];\n"
        "  }\n"
        "  barrier();\n"
        "  lane f16x16 fa = frag_load_shared_f16x16(sa, 0u, 16u);\n"
        "  lane f16x16 fb = frag_load_f16x16(b, 0u, 16u);\n"
        "  lane f32x8 acc = frag_zero_f32x8();\n"
        "  acc = wmma_f32_16x16x16_bf16(fa, fb, acc);\n"
        "  frag_store_f32x8(c, 0u, 16u, acc);\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_wmma_bf16, "gfx1151", &uco, &uco_sz, &uasm, &bad_diag) == 0,
          "wmma_bf16_sh should compile");
    CHECK(uasm && strstr(uasm, "ds_load_b128") != NULL &&
          strstr(uasm, "v_wmma_f32_16x16x16_bf16") != NULL &&
          strstr(uasm, "v_mbcnt_lo_u32_b32") != NULL,
          "wmma_bf16_sh must emit ds_load_b128, v_wmma_f32_16x16x16_bf16, and v_mbcnt_lo_u32_b32");
    kiln_ir_free(uco);
    kiln_ir_free(uasm);

    /* Divergent continue before barrier, barrier before divergent break, and divergent frag_load
     * must all be rejected by kiln_ir_verify. */
    const char *src_div_cont =
        "kernel div_cont(global f32* a, uniform u32 n) workgroup(64) {\n"
        "  for (uniform u32 i = 0u; i < n; i += 1u) {\n"
        "    if (lane_id.x == i) { continue; }\n"
        "    barrier();\n"
        "  }\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_div_cont, "gfx1151", &uco, &uco_sz, NULL, &bad_diag) != 0,
          "divergent continue followed by barrier must be rejected");

    const char *src_bar_before_brk =
        "kernel bar_before_brk(global f32* a, uniform u32 n) workgroup(64) {\n"
        "  for (uniform u32 i = 0u; i < n; i += 1u) {\n"
        "    barrier();\n"
        "    if (lane_id.x == i) { break; }\n"
        "  }\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_bar_before_brk, "gfx1151", &uco, &uco_sz, NULL, &bad_diag) != 0,
          "barrier before divergent break in same loop must be rejected");

    const char *src_div_frag =
        "kernel div_frag(global const f16* a, global f32* c) workgroup(32) {\n"
        "  if (lane_id.x < 16u) {\n"
        "    lane f16x16 fa = frag_load_f16x16(a, 0u, 16u);\n"
        "    lane f32x8 acc = frag_zero_f32x8();\n"
        "    c[lane_id.x] = frag_extract(acc, 0) + f32(lane_id.x);\n"
        "  }\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_div_frag, "gfx1151", &uco, &uco_sz, NULL, &bad_diag) != 0,
          "frag_load inside divergent if must be rejected");

    /* 64-bit VGPR multiply with two uniform/staged operands and uniform CAST from VGPR source. */
    const char *src_u64_mul_cast =
        "kernel mul64_cast(global const u32* a, global u64* out, uniform u64 x, uniform u64 y,\n"
        "                  uniform f32 fval) workgroup(64) {\n"
        "  uniform u8 b = u8(fval);\n"
        "  lane u64 p = x * y + u64(u32(b)) + u64(a[lane_id.x]);\n"
        "  out[lane_id.x] = p;\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_u64_mul_cast, "gfx1151", &uco, &uco_sz, &uasm, &bad_diag) == 0,
          "u64 staged mul and float-to-u8 uniform cast must compile cleanly with 0 hazards");
    kiln_ir_free(uco);
    kiln_ir_free(uasm);

    /* Statement-form atomic_add (unused return value) followed immediately by 32-bit ALU
     * reusing the expired VGPR must emit s_waitcnt vmcnt(0) to prevent WAW corruption. */
    const char *src_atomic_waw =
        "kernel atomic_waw(global u32* counter, global u32* out) workgroup(64) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  atomic_add(counter, i, 1u);\n"
        "  lane u32 x = i + 3u;\n"
        "  out[i] = x;\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_atomic_waw, "gfx1151", &uco, &uco_sz, &uasm, &bad_diag) == 0,
          "statement-form atomic_add followed by ALU must compile with 0 WAW hazards");
    CHECK(uasm && strstr(uasm, "s_waitcnt vmcnt(0)") != NULL,
          "unused atomic_add destination reuse must emit s_waitcnt vmcnt(0)");
    kiln_ir_free(uco);
    kiln_ir_free(uasm);

    /* 64-bit signed arithmetic right shift (s_ashr_i64 / v_ashrrev_i64) and u64->u8 SGPR cast. */
    const char *src_i64_shr_u8 =
        "kernel i64_ops(global const i64* in_a, global i64* out_a, uniform i64 uval,\n"
        "               uniform u32 sh, global u8* out_b) workgroup(64) {\n"
        "  uniform i64 ushr = uval >> sh;\n"
        "  uniform u8 lo8 = u8(ushr);\n"
        "  lane i64 lv = in_a[lane_id.x] >> sh;\n"
        "  out_a[lane_id.x] = lv + ushr;\n"
        "  if (lane_id.x == 0u) { out_b[0u] = lo8; }\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_i64_shr_u8, "gfx1151", &uco, &uco_sz, &uasm, &bad_diag) == 0,
          "i64 SHR and u64->u8 uniform cast must compile with 0 hazards");
    CHECK(uasm && strstr(uasm, "s_ashr_i64") != NULL && strstr(uasm, "v_ashrrev_i64") != NULL,
          "signed i64 SHR must emit s_ashr_i64 and v_ashrrev_i64");
    kiln_ir_free(uco);
    kiln_ir_free(uasm);

    /* unroll(N) guardrails: reject lane-varying init and shared decl inside unroll body,
     * while allowing break inside a nested inner loop. */
    const char *src_unroll_lane_init =
        "kernel bad_uinit(global f32* a, uniform u32 n) workgroup(64) {\n"
        "  unroll(2) for (uniform u32 i = lane_id.x; i < n; i += 1u) { a[i] = 1.0f; }\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_unroll_lane_init, "gfx1151", &uco, &uco_sz, NULL, &bad_diag) != 0,
          "unroll(N) with lane-varying init must be rejected");

    const char *src_unroll_shared =
        "kernel bad_ushared(global f32* a, uniform u32 n) workgroup(64) {\n"
        "  unroll(2) for (uniform u32 i = 0u; i < n; i += 1u) { shared f32 t[16]; a[i] = t[0u]; }\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_unroll_shared, "gfx1151", &uco, &uco_sz, NULL, &bad_diag) != 0,
          "shared declaration inside unroll(N) body must be rejected");

    const char *src_unroll_nested_brk =
        "kernel ok_unested(global u32* a, uniform u32 n) workgroup(64) {\n"
        "  unroll(2) for (uniform u32 i = 0u; i < n; i += 1u) {\n"
        "    for (uniform u32 j = 0u; j < 4u; j += 1u) {\n"
        "      if (j == 2u) { break; }\n"
        "      a[lane_id.x] = i + j;\n"
        "    }\n"
        "  }\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_unroll_nested_brk, "gfx1151", &uco, &uco_sz, NULL, &bad_diag) == 0,
          "break inside a nested loop inside unroll(N) must be allowed");
    kiln_ir_free(uco);

    /* f16/bf16 to u8/i8 numeric conversion must convert via f32, not raw bit masking. */
    const char *src_fp16_to_i8 =
        "kernel fp16_i8(global const f16* a, global const bf16* b, global i8* oi, global u8* ou) workgroup(64) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  oi[i] = i8(a[i]);\n"
        "  ou[i] = u8(b[i]);\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_fp16_to_i8, "gfx1151", &uco, &uco_sz, &uasm, &bad_diag) == 0,
          "f16/bf16 to i8/u8 cast must compile cleanly");
    CHECK(uasm && strstr(uasm, "v_cvt_f32_f16_e32") != NULL &&
          strstr(uasm, "v_cvt_i32_f32_e32") != NULL &&
          strstr(uasm, "v_cvt_u32_f32_e32") != NULL,
          "f16/bf16 to i8/u8 cast must emit float-to-int conversion");
    kiln_ir_free(uco);
    kiln_ir_free(uasm);

    const char *src_bar_before_cont =
        "kernel bar_before_cont(global f32* a, uniform u32 n) workgroup(64) {\n"
        "  for (uniform u32 i = 0u; i < n; i += 1u) {\n"
        "    barrier();\n"
        "    if (lane_id.x == i) { continue; }\n"
        "  }\n"
        "}\n";
    CHECK(kiln_ir_compile_source_gfx11(src_bar_before_cont, "gfx1151", &uco, &uco_sz, NULL, &bad_diag) != 0,
          "barrier before divergent continue in same loop must be rejected");

    /* GFX12 (RDNA4, gfx1200 / gfx1201) offline compiler + hazard checks:
     * ttmp9 workgroup_id.x, split wait counters, s_barrier_signal/wait,
     * TH_ATOMIC_RETURN, and 4-VGPR RDNA4 WMMA operands. */
    const char *src_gfx12_wmma =
        "kernel g12_wmma(global const f16* a, global const f16* bt, global f32* c, global u32* cnt) workgroup(32) {\n"
        "  shared f16 sa[256];\n"
        "  lane u32 tid = lane_id.x;\n"
        "  uniform u32 wg = workgroup_id.x;\n"
        "  for (uniform u32 k = 0u; k < 256u; k += 32u) { sa[k + tid] = a[k + tid]; }\n"
        "  c[tid] = 0.0f;\n"
        "  barrier();\n"
        "  lane f16x16 fa = frag_load_shared_f16x16(sa, 0u, 16u);\n"
        "  lane f16x16 fb = frag_load_f16x16(bt, 0u, 16u);\n"
        "  lane f32x8 acc = frag_zero_f32x8();\n"
        "  acc = wmma_f32_16x16x16(fa, fb, acc);\n"
        "  frag_store_f32x8(c, wg * 256u, 16u, acc);\n"
        "  lane u32 prev = atomic_add(cnt, 0u, 1u);\n"
        "  if (prev == 999999u) { c[0u] = 0.0f; }\n"
        "}\n";
    const char *g12_tgts[2] = { "gfx1200", "gfx1201" };
    for (int gi = 0; gi < 2; ++gi) {
        uco = NULL; uco_sz = 0u; uasm = NULL;
        memset(&bad_diag, 0, sizeof(bad_diag));
        CHECK(kiln_ir_compile_source_gpu(src_gfx12_wmma, g12_tgts[gi], &uco, &uco_sz, &uasm, &bad_diag) == 0,
              "GFX12 WMMA+LDS+barrier+atomic kernel must compile with 0 hazards");
        CHECK(uco != NULL && uco_sz > 256u && uco[0] == 0x7fu && uco[1] == 'E',
              "GFX12 output must be a valid ELF64 code object");
        CHECK(uasm != NULL &&
              strstr(uasm, "ttmp9") != NULL &&
              strstr(uasm, "s_wait_kmcnt 0") != NULL &&
              strstr(uasm, "s_wait_dscnt 0") != NULL &&
              strstr(uasm, "s_wait_loadcnt") != NULL &&
              strstr(uasm, "s_wait_storecnt 0") != NULL &&
              strstr(uasm, "s_barrier_signal -1") != NULL &&
              strstr(uasm, "s_barrier_wait -1") != NULL &&
              strstr(uasm, "th:TH_ATOMIC_RETURN") != NULL &&
              strstr(uasm, "v_wmma_f32_16x16x16_f16") != NULL,
              "GFX12 emitted assembly must use native RDNA4 instructions");
        struct kiln_gfx11_hazard g12_haz[8];
        size_t g12_hcnt = 99u;
        CHECK(kiln_gfx11_check_hazards(uasm, g12_haz, 8u, &g12_hcnt) == 0 && g12_hcnt == 0u,
              "GFX12 emitted assembly must pass static hazard checker with 0 hazards");
        kiln_ir_free(uco);
        kiln_ir_free(uasm);
    }

    /* GFX11 INT8 16x16x16 WMMA (iu8) C builder + typed i32x8 accumulator check. */
    {
        kiln_ir_module *m_iu8 = kiln_ir_module_create();
        CHECK(m_iu8 != NULL, "iu8 module create");
        kiln_ir_kernel *k_iu8 = kiln_ir_kernel_create(m_iu8, "wmma_iu8_test", 32, 1, 1);
        CHECK(k_iu8 != NULL, "iu8 kernel create");
        kiln_ir_val p_a   = kiln_ir_add_param(k_iu8, "a",   KILN_IR_PTR_GLOBAL, KILN_IR_U32, 1);
        kiln_ir_val p_b   = kiln_ir_add_param(k_iu8, "b",   KILN_IR_PTR_GLOBAL, KILN_IR_U32, 1);
        kiln_ir_val p_out = kiln_ir_add_param(k_iu8, "out", KILN_IR_PTR_GLOBAL, KILN_IR_I32, 0);
        kiln_ir_val tid   = kiln_ir_builtin(k_iu8, KILN_IR_BUILTIN_LANE_ID_X);
        kiln_ir_val va    = kiln_ir_load_global_v4(k_iu8, p_a, tid);
        kiln_ir_val vb    = kiln_ir_load_global_v4(k_iu8, p_b, tid);
        kiln_ir_val acc_f = kiln_ir_frag_zero_f32x8(k_iu8);
        CHECK(kiln_ir_wmma_i32_16x16x16_iu8(k_iu8, va, vb, acc_f, 1, 1) == 0u,
              "wmma_i32_16x16x16_iu8 must reject f32x8 accumulator");
        kiln_ir_val acc_i = kiln_ir_frag_zero_i32x8(k_iu8);
        acc_i = kiln_ir_wmma_i32_16x16x16_iu8(k_iu8, va, vb, acc_i, 1, 1);
        CHECK(acc_i != 0u, "wmma_i32_16x16x16_iu8 with i32x8 accumulator");
        kiln_ir_val elem0 = kiln_ir_frag_extract_i32(k_iu8, acc_i, 0u);
        CHECK(elem0 != 0u, "frag_extract_i32 on i32x8 accumulator");
        CHECK(kiln_ir_store_global(k_iu8, p_out, tid, elem0) == 0, "store i32 result");
        uco = NULL; uco_sz = 0u; uasm = NULL;
        memset(&bad_diag, 0, sizeof(bad_diag));
        CHECK(kiln_ir_compile_gfx11(m_iu8, "gfx1151", &uco, &uco_sz, &uasm, &bad_diag) == 0,
              "wmma_iu8_test should compile on gfx1151");
        CHECK(uco != NULL && uco_sz > 256u && uco[0] == 0x7fu && uco[1] == 'E',
              "wmma_iu8_test ELF64");
        CHECK(uasm != NULL &&
              strstr(uasm, "v_wmma_i32_16x16x16_iu8") != NULL &&
              strstr(uasm, "neg_lo:[1,1,0]") != NULL,
              "wmma_iu8_test must emit v_wmma_i32_16x16x16_iu8 with neg_lo:[1,1,0]");
        struct kiln_gfx11_hazard iu8_haz[8];
        size_t iu8_hcnt = 99u;
        CHECK(kiln_gfx11_check_hazards(uasm, iu8_haz, 8u, &iu8_hcnt) == 0 && iu8_hcnt == 0u,
              "wmma_iu8_test must pass static hazard checker with 0 hazards");
        kiln_ir_free(uco);
        kiln_ir_free(uasm);
        CHECK(kiln_ir_emit_gfx9_asm(m_iu8, "gfx942", &uasm, &bad_diag) == -ENOTSUP,
              "GFX9 backend must reject GFX11 WMMA iu8 with -ENOTSUP");
        kiln_ir_module_destroy(m_iu8);
    }

    printf("ir-compile: all offline GFX11, GFX12 & AIE2P compiler checks passed\n");
    return 0;
}
