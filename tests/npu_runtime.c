/* SPDX-License-Identifier: MIT */
#include "amdoss/npu_runtime.h"
#include "amdoss/npu_insts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return NULL; }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    char *p = malloc((size_t)n + 1);
    if (p && fread(p, 1, (size_t)n, f) != (size_t)n) { free(p); p = NULL; }
    fclose(f);
    if (p) { p[n] = 0; *size = (size_t)n; }
    return p;
}

/* Lowering the same physical design as the vendor pipeline must produce an
 * instruction stream with identical bytes, not merely equivalent register
 * writes. The runtime operands are embedded in the debug info. */
static int matches_vendor(const char *root, const char *corpus, const char *name) {
    char path[4096];
    size_t placed_size = 0;
    snprintf(path, sizeof path, "%s/%s/%s/input_physical.mlir", root, corpus, name);
    char *placed = read_file(path, &placed_size);
    snprintf(path, sizeof path, "%s/%s/%s/npu_insts.mlir", root, corpus, name);
    size_t mlir_size = 0;
    char *vendor_mlir = read_file(path, &mlir_size);
    char *ours = NULL;
    size_t ours_size = 0;
    void *ours_bin = NULL, *vendor_bin = NULL;
    size_t ours_bin_size = 0, vendor_bin_size = 0;
    int ok = 0;
    char diagnostic[256];
    if (!placed || !vendor_mlir) goto done;
    if (amdoss_npu_runtime(placed, placed_size, &ours, &ours_size, diagnostic, sizeof diagnostic)) {
        fprintf(stderr, "FAIL %s: %s\n", name, diagnostic);
        goto done;
    }
    if (amdoss_npu_insts_generate(ours, ours_size, NULL, &ours_bin, &ours_bin_size) ||
        amdoss_npu_insts_generate(vendor_mlir, mlir_size, NULL, &vendor_bin, &vendor_bin_size)) {
        fprintf(stderr, "FAIL %s: %s\n", name, amdoss_npu_insts_last_error());
        goto done;
    }
    if (ours_bin_size != vendor_bin_size || memcmp(ours_bin, vendor_bin, vendor_bin_size)) {
        fprintf(stderr, "FAIL %s: instruction bytes differ from the vendor pipeline\n", name);
        goto done;
    }
    ok = 1;
 done:
    free(placed);
    free(vendor_mlir);
    free(ours);
    free(ours_bin);
    free(vendor_bin);
    return ok;
}

/* An empty sequence must still produce a well-formed, empty instruction
 * stream so designs without host-side DMA work keep building. */
static int empty_sequence(const char *root) {
    size_t size = 0;
    char path[4096];
    snprintf(path, sizeof path, "%s/npu_irgen/big/input_physical.mlir", root);
    char *placed = read_file(path, &size);
    char *out = NULL;
    size_t out_size = 0;
    int ok = 0;
    char diagnostic[256];
    if (!placed) return 0;
    if (amdoss_npu_runtime(placed, size, &out, &out_size, diagnostic, sizeof diagnostic)) {
        fprintf(stderr, "FAIL empty runtime sequence: %s\n", diagnostic);
    } else if (out_size == 0 || !strstr(out, "aie.runtime_sequence(%arg0")) {
        fprintf(stderr, "FAIL empty runtime sequence lost its arguments\n");
    } else {
        ok = 1;
    }
    free(placed);
    free(out);
    return ok;
}

static int rejects(const char *text, const char *needle) {
    char *out = NULL;
    size_t size = 0;
    char diagnostic[256];
    int rc = amdoss_npu_runtime(text, strlen(text), &out, &size, diagnostic, sizeof diagnostic);
    int ok = rc != 0 && out == NULL && size == 0 && strstr(diagnostic, needle);
    if (!ok) fprintf(stderr, "FAIL expected rejection (%s): rc=%d out=%s error=%s\n",
                     needle, rc, out ? out : "(allocated)", diagnostic);
    free(out);
    return ok;
}

/* An inner stride other than 1 must reach the BD as a d0 wrap and step
 * instead of collapsing to a contiguous run: 8 i32 every other word gives
 * d0_size = 8, d0_stride = 1 in word 3, d1_size = 1 in word 4 and an 8-word
 * length in word 0. */
static int strided_layout(const char *base) {
    char text[2048], *out = NULL, diagnostic[256];
    size_t size = 0;
    snprintf(text, sizeof text, base,
             "      %0 = aiex.dma_configure_task_for @in_shim_alloc {\n"
             "        aie.dma_bd(%arg0 : memref<16xi32>, 0, 8, [<size = 8, stride = 2>]) {burst_length = 0 : i32}\n"
             "        aie.end\n      }\n");
    int rc = amdoss_npu_runtime(text, strlen(text), &out, &size, diagnostic, sizeof diagnostic);
    int ok = !rc && strstr(out, "dense<[8, 0, 0, 8388609, 3222274048, 33554432, 0, 33554432]>");
    if (!ok) fprintf(stderr, "FAIL strided layout: %s\n", rc ? diagnostic : out);
    free(out);
    return ok;
}

/* A dma_wait syncs one queue. Waiting on one S2MM channel leaves a BD queued
 * on the other S2MM channel pending, while an S2MM wait retires the inputs. */
static int queues_retire_separately(void) {
    static const char *base =
        "module {\n  aie.device(npu2_1col) {\n    %%shim = aie.tile(0, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}\n"
        "    aie.shim_dma_allocation @in(%%shim, MM2S, 0)\n"
        "    aie.shim_dma_allocation @out0(%%shim, S2MM, 0)\n"
        "    aie.shim_dma_allocation @out1(%%shim, S2MM, 1)\n"
        "    aie.runtime_sequence(%%arg0: memref<16xi32>) {\n"
        "      aiex.npu.dma_memcpy_nd(%%arg0[0, 0, 0, 0][1, 1, 1, 16][0, 0, 0, 1]) {id = 0 : i64, metadata = @in} : memref<16xi32>\n"
        "      aiex.npu.dma_memcpy_nd(%%arg0[0, 0, 0, 0][1, 1, 1, 16][0, 0, 0, 1]) {id = 1 : i64, metadata = @out1} : memref<16xi32>\n"
        "      aiex.npu.dma_memcpy_nd(%%arg0[0, 0, 0, 0][1, 1, 1, 16][0, 0, 0, 1]) {id = 2 : i64, metadata = @out0} : memref<16xi32>\n"
        "      aiex.npu.dma_wait {symbol = @out0}\n"
        "      aiex.npu.dma_memcpy_nd(%%arg0[0, 0, 0, 0][1, 1, 1, 16][0, 0, 0, 1]) {id = %u : i64, metadata = @in} : memref<16xi32>\n"
        "    }\n  }\n}\n";
    char text[2048], *out = NULL, diagnostic[256];
    size_t size = 0;
    snprintf(text, sizeof text, base, 0u); /* the input queue was retired */
    int rc = amdoss_npu_runtime(text, strlen(text), &out, &size, diagnostic, sizeof diagnostic);
    int ok = !rc;
    if (!ok) fprintf(stderr, "FAIL retired input BD: %s\n", diagnostic);
    free(out);
    snprintf(text, sizeof text, base, 1u); /* out1 was never waited on */
    return rejects(text, "before a dma_wait") && ok;
}

static int rejections(void) {
    static const char *base =
        "module {\n  aie.device(npu2_1col) {\n    %%shim = aie.tile(0, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}\n"
        "    aie.shim_dma_allocation @in_shim_alloc(%%shim, MM2S, 0)\n"
        "    aie.runtime_sequence(%%arg0: memref<16xi32>, %%arg1: memref<16xi32>) {\n%s    }\n  }\n}\n";
    char bad[2048];
    int ok = 1;
    /* Unsupported runtime operations must fail instead of being dropped. */
    snprintf(bad, sizeof bad, base, "      aiex.npu.preempt {level = 1 : ui8}\n");
    ok &= rejects(bad, "unsupported runtime operation");
    /* A BD written by dma_memcpy_nd cannot be claimed by a later task. */
    snprintf(bad, sizeof bad, base,
             "      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 0][1, 1, 1, 16][0, 0, 0, 1]) {id = 0 : i64, metadata = @in_shim_alloc} : memref<16xi32>\n"
             "      %0 = aiex.dma_configure_task_for @in_shim_alloc {\n"
             "        aie.dma_bd(%arg0 : memref<16xi32>, 0, 16) {bd_id = 0 : i32}\n"
             "        aie.end\n      }\n");
    ok &= rejects(bad, "invalid or occupied DMA BD ID");
    /* Reprogramming a queued BD before a dma_wait would rewrite a pending
     * transfer's descriptor. */
    snprintf(bad, sizeof bad, base,
             "      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 0][1, 1, 1, 16][0, 0, 0, 1]) {id = 0 : i64, metadata = @in_shim_alloc} : memref<16xi32>\n"
             "      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][1, 1, 1, 16][0, 0, 0, 1]) {id = 0 : i64, metadata = @in_shim_alloc} : memref<16xi32>\n");
    ok &= rejects(bad, "before a dma_wait");
    ok &= queues_retire_separately();
    /* A zero-stride outer dimension is a queue repeat (8 bits), wider than
     * the 6-bit strided iteration count. */
    {
        char text[2048], *out = NULL, diagnostic[256];
        size_t size = 0;
        snprintf(text, sizeof text, base,
                 "      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 0][200, 1, 1, 16][0, 0, 0, 1]) {id = 0 : i64, metadata = @in_shim_alloc} : memref<16xi32>\n");
        int rc = amdoss_npu_runtime(text, strlen(text), &out, &size, diagnostic, sizeof diagnostic);
        if (rc || !strstr(out, "value = 13041664 : ui32")) {
            fprintf(stderr, "FAIL zero-stride repeat of 200: %s\n", rc ? diagnostic : out);
            ok = 0;
        }
        free(out);
    }
    /* Wraps must fit their register fields: a strided outer count of 65
     * overflows the 6-bit iteration wrap. */
    ok &= rejects("module {\n  aie.device(npu2_1col) {\n    %shim = aie.tile(0, 0)\n"
                  "    aie.shim_dma_allocation @in_shim_alloc(%shim, MM2S, 0)\n"
                  "    aie.runtime_sequence(%arg0: memref<1024xi32>) {\n"
                  "      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 0][65, 1, 1, 4][4, 0, 0, 1]) {id = 0 : i64, metadata = @in_shim_alloc} : memref<1024xi32>\n"
                  "    }\n  }\n}\n", "wrap exceeds shim hardware range");
    /* Sub-word strided d0 and zero-stride task repeats have no exact encoding. */
    snprintf(bad, sizeof bad, base,
             "      %0 = aiex.dma_configure_task_for @in_shim_alloc {\n"
             "        aie.dma_bd(%arg1 : memref<16xi32>, 0, 8, [<size = 2, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 8, stride = 1>]) {burst_length = 0 : i32}\n"
             "        aie.end\n      }\n");
    ok &= rejects(bad, "needs repeat_count = 1");
    ok &= strided_layout(base);
    /* writebd must spell out every field so none silently defaults. */
    snprintf(bad, sizeof bad, base, "      aiex.npu.writebd {bd_id = 1 : i32, column = 0 : i32, row = 0 : i32}\n");
    ok &= rejects(bad, "writebd is missing");
    /* A layout that reads past the runtime buffer must fail. */
    snprintf(bad, sizeof bad, base,
             "      %0 = aiex.dma_configure_task_for @in_shim_alloc {\n"
             "        aie.dma_bd(%arg0 : memref<16xi32>, 0, 16, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 17, stride = 1>]) {burst_length = 0 : i32}\n"
             "        aie.end\n      }\n");
    ok &= rejects(bad, "exceeds runtime buffer");
    /* Unknown hardware burst lengths must not silently map to a value. */
    snprintf(bad, sizeof bad, base,
             "      %0 = aiex.dma_configure_task_for @in_shim_alloc {\n"
             "        aie.dma_bd(%arg0 : memref<16xi32>, 0, 16) {burst_length = 96 : i32}\n"
             "        aie.end\n      }\n      aiex.dma_start_task(%0)\n");
    ok &= rejects(bad, "unsupported NPU2 burst length");
    snprintf(bad, sizeof bad, base,
             "      %0 = aiex.dma_configure_task_for @missing { aie.end }\n");
    ok &= rejects(bad, "unknown shim allocation");
    /* Await releases the BD ID, as in MLIR-AIE, so the task cannot restart. */
    snprintf(bad, sizeof bad, base,
             "      %0 = aiex.dma_configure_task_for @in_shim_alloc {\n"
             "        aie.dma_bd(%arg0 : memref<16xi32>, 0, 16) {burst_length = 0 : i32}\n"
             "        aie.end\n      } {issue_token = true}\n"
             "      aiex.dma_start_task(%0)\n      aiex.dma_await_task(%0)\n"
             "      aiex.dma_start_task(%0)\n");
    ok &= rejects(bad, "awaited or freed");
    return ok;
}

int main(void) {
    const char *root = getenv("AMDOSS_TEST_FIXTURES_DIR");
    if (!root) root = "tests/fixtures";
    const char *cases[] = {"big", "ctl", "depth3", "direct", "lk_eq", "lk_out_big",
                           "lk_out_small", "lk_up", "mt", "twocol", "vadd",
                           "vector_scalar_add_asm"};
    /* Vendor-compiled designs whose runtime sequences use strided ND
     * transfers, dma_memcpy_nd/dma_wait, writebd and raw register writes. */
    const char *designs[] = {"cascade_4c", "gemm_8c", "rmsnorm", "softmax", "vector_scalar_mul"};
    int failures = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i)
        if (!matches_vendor(root, "npu_irgen", cases[i])) ++failures;
    for (size_t i = 0; i < sizeof designs / sizeof designs[0]; ++i)
        if (!matches_vendor(root, "npu_runtime", designs[i])) ++failures;
    if (!empty_sequence(root)) ++failures;
    if (!rejections()) ++failures;
    if (failures) { fprintf(stderr, "%d runtime lowering tests failed\n", failures); return 1; }
    return 0;
}
