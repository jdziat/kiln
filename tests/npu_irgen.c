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

/* The core symbols must name the buffers and locks the physical IR places on
 * the compute tile, in the core's view: data memory at 0x70000 and local
 * locks from 48. */
static int check_symbols(const char *root) {
    char path[512], error[256] = {0};
    size_t placed_size = 0, size = 0, ir_size = 0;
    snprintf(path, sizeof path, "%s/npu_irgen/vector_scalar_add_asm/placed.mlir", root);
    char *placed = read_file(path, &placed_size), *out = NULL, *ir = NULL;
    CHECK(placed);
    int rc = amdoss_npu_irgen_symbols(placed, placed_size, &out, &size, error, sizeof error);
    if (rc) fprintf(stderr, "symbols: %s\n", error);
    CHECK(!rc && out && strlen(out) == size);
    CHECK(!amdoss_npu_irgen(placed, placed_size, &ir, &ir_size, error, sizeof error));
    static const char *const pairs[][2] = {
        {".equ in_fwd_buff_0, 0x78000\n", "address = 32768 : i32, mem_bank = 2 : i32, sym_name = \"e3_buff_0_in_fwd\""},
        {".equ in_fwd_buff_1, 0x7c000\n", "address = 49152 : i32, mem_bank = 3 : i32, sym_name = \"e3_buff_1_in_fwd\""},
        {".equ in_fwd_prod_lock, 0x30\n", "aie.lock(%tile_0_2, 0) {init = 2 : i32, sym_name = \"e3_prod_lock_0_in_fwd\""},
        {".equ in_fwd_cons_lock, 0x31\n", "aie.lock(%tile_0_2, 1) {init = 0 : i32, sym_name = \"e3_cons_lock_0_in_fwd\""},
        {".equ out_buff_0, 0x70400\n", "address = 1024 : i32, mem_bank = 0 : i32, sym_name = \"e4_buff_0_out\""},
        {".equ out_prod_lock, 0x32\n", "aie.lock(%tile_0_2, 2) {init = 2 : i32, sym_name = \"e4_prod_lock_0_out\""},
        {".equ out_bytes, 128\n", "memref<32xi32>"},
    };
    for (size_t i = 0; i < sizeof pairs / sizeof pairs[0]; ++i) {
        if (!strstr(out, pairs[i][0]) || !strstr(ir, pairs[i][1]))
            fprintf(stderr, "symbols: %s does not match the physical IR\n%s", pairs[i][0], out);
        CHECK(strstr(out, pairs[i][0]) && strstr(ir, pairs[i][1]));
    }
    /* Shim and memtile ends are not visible to the core program. */
    CHECK(!strstr(out, "in_buff") && !strstr(out, "out_fwd"));
    free(out);
    free(ir);
    /* Shared-memory FIFOs from tile (1, 3) to each neighbour: every far end
     * names the owner ring through its south, west or north view (data base
     * 0x40000 + 0x10000 * view, locks 16 * view) or, for the west neighbour,
     * through its own memory, where MLIR-AIE puts that ring. */
    snprintf(path, sizeof path, "%s/npu_irgen/neighbors/placed.mlir", root);
    free(placed);
    placed = read_file(path, &placed_size);
    CHECK(placed);
    static const struct { unsigned col, row; const char *line; } views[] = {
        {1, 3, ".equ toN_buff_0, 0x70480\n"}, {1, 3, ".equ toS_prod_lock, 0x34\n"},
        {1, 3, ".equ toW_buff_0, 0x50400\n"}, {1, 3, ".equ toW_cons_lock, 0x11\n"},
        {1, 4, ".equ toN_buff_0, 0x40480\n"}, {1, 4, ".equ toN_cons_lock, 0x3\n"},
        {1, 2, ".equ toS_buff_1, 0x6c000\n"}, {1, 2, ".equ toS_prod_lock, 0x24\n"},
        {2, 3, ".equ toE_buff_0, 0x50400\n"}, {2, 3, ".equ toE_cons_lock, 0x17\n"},
        {0, 3, ".equ toW_buff_0, 0x70400\n"}, {0, 3, ".equ toW_prod_lock, 0x30\n"},
    };
    for (size_t i = 0; i < sizeof views / sizeof views[0]; ++i) {
        rc = amdoss_npu_irgen_tile_symbols(placed, placed_size, views[i].col, views[i].row,
                                           &out, &size, error, sizeof error);
        CHECK(!rc && out);
        if (!strstr(out, views[i].line))
            fprintf(stderr, "tile (%u, %u) lacks %s%s", views[i].col, views[i].row, views[i].line, out);
        CHECK(strstr(out, views[i].line));
        free(out);
    }
    /* Each core sees only its own ends; an undeclared tile is refused. */
    CHECK(!amdoss_npu_irgen_tile_symbols(placed, placed_size, 1, 4, &out, &size, error, sizeof error));
    CHECK(!strstr(out, "toS") && !strstr(out, "toE"));
    free(out);
    out = (char *)1;
    CHECK(amdoss_npu_irgen_tile_symbols(placed, placed_size, 3, 3, &out, &size, error, sizeof error) == -ENOENT);
    CHECK(!out && strstr(error, "(3, 3)"));
    /* FIFO names that cannot be assembler symbols are refused. */
    static const char dashed[] =
        "module { aie.device(npu2_1col) { %t = aie.tile(0, 2) %s = aie.tile(0, 0)\n"
        "aie.objectfifo @a-b(%s, {%t}, 2 : i32) : !aie.objectfifo<memref<64xi32>>\n"
        "%c = aie.core(%t) { aie.end } aie.runtime_sequence(%a: memref<64xi32>) { } } }";
    out = NULL;
    CHECK(amdoss_npu_irgen_symbols(dashed, sizeof dashed - 1, &out, &size, error, sizeof error) == -EINVAL);
    CHECK(!out && strstr(error, "a-b"));
    /* So are names too long for the assembler's symbol tokens. */
    static const char longer[] =
        "module { aie.device(npu2_1col) { %t = aie.tile(0, 2) %s = aie.tile(0, 0)\n"
        "aie.objectfifo @a_fifo_name_that_is_far_too_long_for_symbols(%s, {%t}, 2 : i32) : !aie.objectfifo<memref<64xi32>>\n"
        "%c = aie.core(%t) { aie.end } aie.runtime_sequence(%a: memref<64xi32>) { } } }";
    CHECK(amdoss_npu_irgen_symbols(longer, sizeof longer - 1, &out, &size, error, sizeof error) == -EINVAL);
    CHECK(!out && strstr(error, "at most"));
    free(placed);
    return 0;
}

int main(void) {
    const char *root = getenv("AMDOSS_TEST_FIXTURES_DIR");
    if (!root) root = "tests/fixtures";
    if (check_symbols(root)) return 1;
    const char *cases[] = {"big", "ctl", "depth3", "direct", "linked", "lk_eq",
                           "lk_out_big", "lk_out_small", "lk_up", "matvec_bf16", "mt",
                           "neighbors", "pipeline2_asm", "twocol", "vadd",
                           "vector_scalar_add_asm"};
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
