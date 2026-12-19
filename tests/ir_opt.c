/* SPDX-License-Identifier: MIT */
/* Offline unit tests for libamdoss_ir verifier and SSA optimizer. */
#include "amdoss/ir.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, (msg)); \
        return 1; \
    } \
} while (0)

static int test_reject_divergent_barrier(void) {
    const char *src =
        "kernel bad_bar(global f32* out, uniform u32 n) workgroup(64) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  if (i < n) {\n"
        "    barrier();\n"
        "    out[i] = 1.0f;\n"
        "  }\n"
        "}\n";
    amdoss_ir_module *mod = NULL;
    struct amdoss_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    int rc = amdoss_ir_parse_source(src, &mod, &diag);
    CHECK(rc != 0 && mod == NULL, "barrier inside divergent if must be rejected");
    CHECK(strstr(diag.message, "barrier") != NULL, "diagnostic should mention barrier");
    return 0;
}

static int test_reject_divergent_wmma(void) {
    const char *src =
        "kernel bad_wmma(global f32* out, uniform u32 n) workgroup(32) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  if (i < n) {\n"
        "    lane f16x16 a = frag_splat_f16x16(1.0f);\n"
        "    lane f32x8 c = frag_zero_f32x8();\n"
        "    c = wmma_f32_16x16x16(a, a, c);\n"
        "    out[i] = frag_extract(c, 0);\n"
        "  }\n"
        "}\n";
    amdoss_ir_module *mod = NULL;
    struct amdoss_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    int rc = amdoss_ir_parse_source(src, &mod, &diag);
    CHECK(rc != 0 && mod == NULL, "wmma inside divergent if must be rejected");
    CHECK(strstr(diag.message, "wmma") != NULL, "diagnostic should mention wmma");
    return 0;
}

static int test_reject_non_pow2_div(void) {
    const char *src =
        "kernel bad_div(global u32* out, uniform u32 n) workgroup(64) {\n"
        "  lane u32 i = lane_id.x;\n"
        "  out[i] = i / 3u;\n"
        "}\n";
    amdoss_ir_module *mod = NULL;
    struct amdoss_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    int rc = amdoss_ir_parse_source(src, &mod, &diag);
    CHECK(rc != 0 && mod == NULL, "non-power-of-2 integer division must be rejected");
    return 0;
}

static int test_reject_lane_into_uniform(void) {
    const char *src =
        "kernel bad_scope(global u32* out) workgroup(64) {\n"
        "  uniform u32 u = 0u;\n"
        "  u = lane_id.x;\n"
        "  out[0u] = u;\n"
        "}\n";
    amdoss_ir_module *mod = NULL;
    struct amdoss_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    int rc = amdoss_ir_parse_source(src, &mod, &diag);
    CHECK(rc != 0 && mod == NULL, "storing lane value into uniform slot must be rejected");
    return 0;
}

static int test_optimizer_passes(void) {
    const char *src =
        "kernel opt_test(global const f32* a, global const f32* b, global f32* out, uniform u32 n) workgroup(64) {\n"
        "  lane u32 i = workgroup_id.x * 64u + lane_id.x;\n"
        "  if (i < n) {\n"
        "    lane f32 dead_val = 123.0f + 456.0f;\n"
        "    lane f32 c = 2.0f * 3.0f + 4.0f;\n"
        "    lane f32 x = a[i];\n"
        "    lane f32 y = b[i];\n"
        "    lane f32 z = x * y + c;\n"
        "    out[i] = z;\n"
        "  }\n"
        "}\n";
    amdoss_ir_module *mod = NULL;
    struct amdoss_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    int rc = amdoss_ir_parse_source(src, &mod, &diag);
    CHECK(rc == 0 && mod != NULL, "valid kernel should parse");

    rc = amdoss_ir_optimize(mod);
    CHECK(rc == 0, "optimizer should succeed");

    char *ir_text = NULL;
    rc = amdoss_ir_dump(mod, &ir_text);
    CHECK(rc == 0 && ir_text != NULL, "ir dump should succeed");

    /* Constant folding: 2.0*3.0+4.0 == 10 */
    CHECK(strstr(ir_text, "const.f32 10") != NULL, "optimizer should fold 2*3+4 to 10");
    /* FMA fusion: x*y + c -> fma */
    CHECK(strstr(ir_text, "= fma ") != NULL, "optimizer should fuse mul+add into fma");
    /* DCE: dead_val (123+456=579) eliminated */
    CHECK(strstr(ir_text, "579") == NULL, "optimizer should eliminate dead computation");

    amdoss_ir_free(ir_text);
    amdoss_ir_module_destroy(mod);
    return 0;
}

static int test_reject_divergent_break_barrier(void) {
    const char *src =
        "kernel bad_brk_bar(global f32* out, uniform u32 n) workgroup(64) {\n"
        "  for (uniform u32 k = 0u; k < n; k += 1u) {\n"
        "    if (lane_id.x == k) { break; }\n"
        "    barrier();\n"
        "  }\n"
        "  out[lane_id.x] = 1.0f;\n"
        "}\n";
    amdoss_ir_module *mod = NULL;
    struct amdoss_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    int rc = amdoss_ir_parse_source(src, &mod, &diag);
    CHECK(rc != 0 && mod == NULL, "barrier after divergent break in uniform loop must be rejected");
    CHECK(strstr(diag.message, "barrier") != NULL, "diagnostic should mention barrier");
    return 0;
}

static int test_reject_unroll_break(void) {
    const char *src =
        "kernel bad_unroll(global u32* out, uniform u32 n) workgroup(64) {\n"
        "  lane u32 acc = 0u;\n"
        "  unroll(4) for (uniform u32 k = 0u; k < n; k += 1u) {\n"
        "    if (k == 2u) { break; }\n"
        "    acc += k;\n"
        "  }\n"
        "  out[lane_id.x] = acc;\n"
        "}\n";
    amdoss_ir_module *mod = NULL;
    struct amdoss_ir_diag diag;
    memset(&diag, 0, sizeof(diag));
    int rc = amdoss_ir_parse_source(src, &mod, &diag);
    CHECK(rc != 0 && mod == NULL, "break inside unroll(N) loop must be rejected");
    CHECK(strstr(diag.message, "unroll") != NULL, "diagnostic should mention unroll");
    return 0;
}

int main(void) {
    if (test_reject_divergent_barrier()) return 1;
    if (test_reject_divergent_break_barrier()) return 1;
    if (test_reject_unroll_break()) return 1;
    if (test_reject_divergent_wmma()) return 1;
    if (test_reject_non_pow2_div()) return 1;
    if (test_reject_lane_into_uniform()) return 1;
    if (test_optimizer_passes()) return 1;
    printf("ir-opt: all checks passed\n");
    return 0;
}
