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
static int matches_vendor(const char *root, const char *name) {
    char path[4096];
    size_t placed_size = 0;
    snprintf(path, sizeof path, "%s/npu_irgen/%s/input_physical.mlir", root, name);
    char *placed = read_file(path, &placed_size);
    snprintf(path, sizeof path, "%s/npu_irgen/%s/npu_insts.mlir", root, name);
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

static int rejections(void) {
    static const char *base =
        "module {\n  aie.device(npu2_1col) {\n    %%shim = aie.tile(0, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}\n"
        "    aie.shim_dma_allocation @in_shim_alloc(%%shim, MM2S, 0)\n"
        "    aie.runtime_sequence(%%arg0: memref<16xi32>, %%arg1: memref<16xi32>) {\n%s    }\n  }\n}\n";
    char bad[2048];
    int ok = 1;
    /* Unsupported runtime operations must fail instead of being dropped. */
    snprintf(bad, sizeof bad, base, "      aiex.npu.write32 {address = 0 : ui32, value = 1 : ui32}\n");
    ok &= rejects(bad, "unsupported runtime operation");
    /* A transfer that is not a contiguous, 32-bit-aligned run must fail. */
    snprintf(bad, sizeof bad, base,
             "      %0 = aiex.dma_configure_task_for @in_shim_alloc {\n"
             "        aie.dma_bd(%arg0 : memref<16xi32>, 0, 16, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 17, stride = 1>]) {burst_length = 0 : i32}\n"
             "        aie.end\n      }\n");
    ok &= rejects(bad, "contiguous linear DMA layouts");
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
    int failures = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i)
        if (!matches_vendor(root, cases[i])) ++failures;
    if (!empty_sequence(root)) ++failures;
    if (!rejections()) ++failures;
    if (failures) { fprintf(stderr, "%d runtime lowering tests failed\n", failures); return 1; }
    return 0;
}
