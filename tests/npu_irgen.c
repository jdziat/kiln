/* SPDX-License-Identifier: MIT */
#include "amdoss/npu_cdo.h"
#include "amdoss/npu_irgen.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

static char *read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    char *data = NULL;
    long n;
    if (f && !fseek(f, 0, SEEK_END) && (n = ftell(f)) >= 0 && !fseek(f, 0, SEEK_SET) &&
        (data = malloc((size_t)n + 1)) && fread(data, 1, (size_t)n, f) == (size_t)n) {
        data[n] = 0;
        *size = (size_t)n;
    } else {
        free(data);
        data = NULL;
    }
    if (f) fclose(f);
    return data;
}

static int same_cdo(const char *a, size_t na, const char *b, size_t nb, int kind) {
    void *x = NULL, *y = NULL;
    size_t nx = 0, ny = 0;
    int rc = amdoss_npu_cdo_generate(kind, a, na, &x, &nx);
    if (rc) fprintf(stderr, "generated CDO: %s\n", amdoss_npu_cdo_last_error());
    if (!rc) rc = amdoss_npu_cdo_generate(kind, b, nb, &y, &ny);
    int same = !rc && nx == ny && !memcmp(x, y, nx);
    free(x);
    free(y);
    return same;
}

static int check_case(const char *root, const char *name) {
    char path[512], error[256];
    size_t placed_size, vendor_size, out_size;
    snprintf(path, sizeof path, "%s/npu_irgen/%s/placed.mlir", root, name);
    char *placed = read_file(path, &placed_size), *out = NULL;
    snprintf(path, sizeof path, "%s/npu_irgen/%s/input_physical.mlir", root, name);
    char *vendor = read_file(path, &vendor_size);
    CHECK(placed && vendor);
    int rc = amdoss_npu_irgen(placed, placed_size, &out, &out_size, error, sizeof error);
    if (rc) fprintf(stderr, "%s: %s\n", name, error);
    CHECK(!rc && out && strlen(out) == out_size);
    for (int kind = AMDOSS_NPU_CDO_INIT; kind <= AMDOSS_NPU_CDO_ENABLE; ++kind)
        if (!same_cdo(out, out_size, vendor, vendor_size, kind)) {
            const char *dump_dir = getenv("AMDOSS_IRGEN_DUMP");
            if (dump_dir) {
                char dump[512];
                snprintf(dump, sizeof dump, "%s/%s.%d.mlir", dump_dir, name, kind);
                FILE *f = fopen(dump, "wb");
                if (f) { fwrite(out, 1, out_size, f); fclose(f); }
            }
            fprintf(stderr, "%s: CDO %d differs\n", name, kind);
            if (!dump_dir) fprintf(stderr, "%s", out);
            return 1;
        }
    free(out);
    free(placed);
    free(vendor);
    return 0;
}

int main(void) {
    const char *root = getenv("AMDOSS_TEST_FIXTURES_DIR");
    if (!root) root = "tests/fixtures";
    const char *cases[] = {"big", "ctl", "depth3", "direct", "linked", "lk_eq",
                           "lk_out_big", "lk_out_small", "lk_up", "mt", "twocol", "vadd", "vector_scalar_add_asm"};
    int failed = 0;
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) failed |= check_case(root, cases[i]);
    char *out = (char *)1, error[64];
    size_t size = 1;
    CHECK(amdoss_npu_irgen("module {", 8, &out, &size, error, sizeof error) < 0 && !out && !size && error[0]);
    static const char bf16[] =
        "module { aie.device(npu2_1col) { %t = aie.tile(0, 2) %s = aie.tile(0, 0)\n"
        "aie.objectfifo @in(%s, {%t}, 2 : i32) : !aie.objectfifo<memref<64xbf16>>\n"
        "%c = aie.core(%t) { aie.end } aie.runtime_sequence(%a: memref<64xbf16>) { } } }";
    CHECK(!amdoss_npu_irgen(bf16, sizeof bf16 - 1, &out, &size, error, sizeof error));
    CHECK(strstr(out, "memref<64xbf16>") && !strstr(out, "xi8>"));
    void *cdo = NULL;
    size_t cdo_size = 0;
    CHECK(!amdoss_npu_cdo_generate(AMDOSS_NPU_CDO_INIT, out, size, &cdo, &cdo_size));
    free(cdo);
    free(out);
    static const char names[] =
        "module { aie.device(npu2_1col) { %t = aie.tile(0, 2) %s = aie.tile(0, 0)\n"
        "aie.objectfifo @x(%s, {%t}, 2 : i32) : !aie.objectfifo<memref<64xi32>>\n"
        "aie.objectfifo @x_cons(%t, {%s}, 2 : i32) : !aie.objectfifo<memref<64xi32>>\n"
        "%c = aie.core(%t) { aie.end } aie.runtime_sequence(%a: memref<64xi32>) { } } }";
    CHECK(!amdoss_npu_irgen(names, sizeof names - 1, &out, &size, error, sizeof error));
    cdo = NULL;
    CHECK(!amdoss_npu_cdo_generate(AMDOSS_NPU_CDO_INIT, out, size, &cdo, &cdo_size));
    free(cdo);
    free(out);
    static const char ambiguous[] =
        "module { aie.device(npu2_1col) { %t = aie.tile(0, 2) %m = aie.tile(0, 1) %s = aie.tile(0, 0)\n"
        "aie.objectfifo @a(%s, {%m}, 2 : i32) : !aie.objectfifo<memref<64xi32>>\n"
        "aie.objectfifo @b(%m, {%t}, 2 : i32) : !aie.objectfifo<memref<64xi32>>\n"
        "aie.objectfifo @c(%t, {%m}, 2 : i32) : !aie.objectfifo<memref<64xi32>>\n"
        "aie.objectfifo @d(%m, {%s}, 2 : i32) : !aie.objectfifo<memref<64xi32>>\n"
        "aie.objectfifo.link [@a] -> [@b]([] [0]) aie.objectfifo.link [@c] -> [@d]([] [0])\n"
        "%k = aie.core(%t) { aie.end } aie.runtime_sequence(%x: memref<64xi32>) { "
        "%0 = aiex.dma_configure_task_for @b { aie.end } } } }";
    CHECK(!amdoss_npu_irgen(ambiguous, sizeof ambiguous - 1, &out, &size, error, sizeof error));
    CHECK(strstr(out, "@a_shim_alloc") && !strstr(out, "@b_shim_alloc"));
    free(out);
    return failed;
}
