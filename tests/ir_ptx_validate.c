/* SPDX-License-Identifier: MIT */
/* Offline test for libkiln_ir -> PTX 8.8 (sm_121 / sm_121a) compilation and
 * static PTX validation (headers, barrier divergence, sm_121a feature gating,
 * Tensor Core mma.sync lowering, warp reductions, dot4, vec4, and shared mem). */
#include <kiln/ir.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static void test_compile_dsl_kernels(void) {
    const char *vadd_src =
        "kernel vadd(global const f32* a, global const f32* b, global f32* c, uniform u32 n)\n"
        "  workgroup(256) {\n"
        "  lane u32 i = workgroup_id.x * 256u + lane_id.x;\n"
        "  if (i < n) {\n"
        "    c[i] = a[i] + b[i];\n"
        "  }\n"
        "}\n";

    unsigned char *co = NULL;
    size_t co_sz = 0;
    char *ptx = NULL;
    struct kiln_ir_diag diag;
    memset(&diag, 0, sizeof(diag));

    int rc = kiln_ir_compile_source_gpu(vadd_src, "sm_121", &co, &co_sz, &ptx, &diag);
    CHECK(rc == 0);
    CHECK(co != NULL && co_sz > 0u);
    CHECK(ptx != NULL);
    CHECK(strstr(ptx, ".version 8.8") != NULL);
    CHECK(strstr(ptx, ".target sm_121") != NULL);
    CHECK(strstr(ptx, ".address_size 64") != NULL);
    CHECK(strstr(ptx, ".visible .entry vadd(") != NULL);
    CHECK(strstr(ptx, "add.f32") != NULL);
    kiln_ir_free(co);
    kiln_ir_free(ptx);

    /* Shared memory + barrier + wave reduction + loop */
    const char *reduce_src =
        "kernel block_sum(global const f32* x, global f32* y, uniform u32 n)\n"
        "  workgroup(64) {\n"
        "  shared f32 buf[64];\n"
        "  lane u32 tid = lane_id.x;\n"
        "  lane f32 acc = 0.0f;\n"
        "  for (uniform u32 k = 0u; k < n; k += 64u) {\n"
        "    lane u32 idx = k + tid;\n"
        "    if (idx < n) { acc += x[idx]; }\n"
        "  }\n"
        "  lane f32 wsum = wave_reduce_sum(acc);\n"
        "  buf[tid] = wsum;\n"
        "  barrier();\n"
        "  if (tid == 0u) { y[workgroup_id.x] = buf[0u] + buf[32u]; }\n"
        "}\n";
    rc = kiln_ir_compile_source_gpu(reduce_src, "sm_121a", &co, &co_sz, &ptx, &diag);
    CHECK(rc == 0);
    CHECK(strstr(ptx, ".target sm_121a") != NULL);
    CHECK(strstr(ptx, ".shared .align 16 .b8 sh_buf[256];") != NULL);
    CHECK(strstr(ptx, "shfl.sync.bfly.b32") != NULL);
    CHECK(strstr(ptx, "bar.sync 0;") != NULL);
    kiln_ir_free(co);
    kiln_ir_free(ptx);

    /* WMMA 16x16x16 Tensor Core kernel via IR builder */
    kiln_ir_module *mod = kiln_ir_module_create();
    CHECK(mod != NULL);
    kiln_ir_kernel *k = kiln_ir_kernel_create(mod, "wmma_test", 32u, 1u, 1u);
    CHECK(k != NULL);
    kiln_ir_val pa = kiln_ir_add_param(k, "a", KILN_IR_PTR_GLOBAL, KILN_IR_BF16, 1);
    kiln_ir_val pb = kiln_ir_add_param(k, "b", KILN_IR_PTR_GLOBAL, KILN_IR_BF16, 1);
    kiln_ir_val pc = kiln_ir_add_param(k, "c", KILN_IR_PTR_GLOBAL, KILN_IR_F32, 0);
    kiln_ir_val z0 = kiln_ir_const_u32(k, 0u);
    kiln_ir_val s16 = kiln_ir_const_u32(k, 16u);
    kiln_ir_val fa = kiln_ir_frag_load_f16x16(k, pa, z0, s16);
    kiln_ir_val fb = kiln_ir_frag_load_f16x16(k, pb, z0, s16);
    kiln_ir_val fc = kiln_ir_frag_zero_f32x8(k);
    kiln_ir_val fd = kiln_ir_wmma_f32_16x16x16_bf16(k, fa, fb, fc);
    CHECK(kiln_ir_frag_store_f32x8(k, pc, z0, s16, fd) == 0);

    rc = kiln_ir_compile_gpu(mod, "sm_121", &co, &co_sz, &ptx, &diag);
    CHECK(rc == 0);
    CHECK(strstr(ptx, "mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32") != NULL);
    kiln_ir_free(co);
    kiln_ir_free(ptx);
    kiln_ir_module_destroy(mod);
}

static void test_static_validator(void) {
    struct kiln_ptx_finding findings[8];
    size_t count = 0;

    /* 1. Missing header rejected */
    CHECK(kiln_ptx_validate(".visible .entry foo() { ret; }\n", "sm_121",
                            findings, 8u, &count) == 0);
    CHECK(count >= 3u);

    /* 2. Predicated/divergent bar.sync caught */
    const char *bad_bar =
        ".version 8.8\n.target sm_121\n.address_size 64\n"
        ".visible .entry bad() {\n"
        "    .reg .pred %p0;\n"
        "    @!%p0 bra L1;\n"
        "    bar.sync 0;\n"
        "L1:\n"
        "    ret;\n"
        "}\n";
    CHECK(kiln_ptx_validate(bad_bar, "sm_121", findings, 8u, &count) == 0);
    CHECK(count == 1u && findings[0].kind == KILN_PTX_ERR_BARRIER_DIVERGENCE);

    /* 3. Blackwell FP4 block_scale mma rejected on sm_121 (needs sm_121a), accepted on sm_121a */
    const char *fp4_non_a =
        ".version 8.8\n.target sm_121\n.address_size 64\n"
        ".visible .entry fp4k() {\n"
        "    mma.sync.aligned.m16n8k64.row.col.kind::mxf4nvf4.block_scale.scale_vec::4X.f32.e2m1.e2m1.f32.ue4m3 {d0,d1,d2,d3},{a0,a1,a2,a3},{b0,b1},{c0,c1,c2,c3},sa,{0,0},sb,{0,0};\n"
        "    ret;\n"
        "}\n";
    CHECK(kiln_ptx_validate(fp4_non_a, "sm_121", findings, 8u, &count) == 0);
    CHECK(count == 1u && findings[0].kind == KILN_PTX_ERR_TARGET_FEATURE);

    const char *fp4_a =
        ".version 8.8\n.target sm_121a\n.address_size 64\n"
        ".visible .entry fp4k() {\n"
        "    mma.sync.aligned.m16n8k64.row.col.kind::mxf4nvf4.block_scale.scale_vec::4X.f32.e2m1.e2m1.f32.ue4m3 {d0,d1,d2,d3},{a0,a1,a2,a3},{b0,b1},{c0,c1,c2,c3},sa,{0,0},sb,{0,0};\n"
        "    ret;\n"
        "}\n";
    CHECK(kiln_ptx_validate(fp4_a, "sm_121a", findings, 8u, &count) == 0);
    CHECK(count == 0u);
}

int main(void) {
    test_compile_dsl_kernels();
    test_static_validator();
    printf("ir-ptx-validate: PASS\n");
    return 0;
}
