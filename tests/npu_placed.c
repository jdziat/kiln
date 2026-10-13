/* SPDX-License-Identifier: MIT */
#include "../src/npu_placed.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

static char *read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *data = NULL;
    long n;
    if (!fseek(f, 0, SEEK_END) && (n = ftell(f)) >= 0 && !fseek(f, 0, SEEK_SET) &&
        (data = malloc((size_t)n + 1)) && fread(data, 1, (size_t)n, f) == (size_t)n) {
        data[n] = 0;
        *size = (size_t)n;
    } else {
        free(data);
        data = NULL;
    }
    fclose(f);
    return data;
}

static int parse_case(const char *root, const char *name, struct npu_placed **out) {
    char path[512], error[256];
    size_t size;
    snprintf(path, sizeof path, "%s/npu_irgen/%s/placed.mlir", root, name);
    char *text = read_file(path, &size);
    if (!text) return -EIO;
    int rc = npu_placed_parse(text, size, out, error, sizeof error);
    if (rc) fprintf(stderr, "%s: %s\n", name, error);
    free(text);
    return rc;
}

static int rejects(const char *text, const char *needle) {
    struct npu_placed *d = (void *)1;
    char error[256];
    int rc = npu_placed_parse(text, strlen(text), &d, error, sizeof error);
    if (rc != -EINVAL || d || !strstr(error, needle))
        fprintf(stderr, "unexpected rejection result: %d %s\n", rc, error);
    return rc == -EINVAL && !d && strstr(error, needle);
}

int main(void) {
    const char *root = getenv("AMDOSS_TEST_FIXTURES_DIR");
    if (!root) root = "tests/fixtures";
    const char *cases[] = {"big", "ctl", "depth3", "direct", "linked", "lk_eq",
                           "lk_out_big", "lk_out_small", "lk_up", "mt", "twocol", "vadd"};
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        struct npu_placed *d = NULL;
        CHECK(parse_case(root, cases[i], &d) == 0 && d && d->runtime_size);
        free(d);
    }
    struct npu_placed *d = NULL;
    CHECK(parse_case(root, "mt", &d) == 0);
    CHECK(d->columns == 8 && d->tile_count == 3 && d->fifo_count == 6 && d->link_count == 3);
    CHECK(!strcmp(d->fifos[2].name, "b") && d->fifos[2].producer == 0 && d->fifos[2].consumer == 2);
    CHECK(d->links[1].input == 2 && d->links[1].output == 3 && d->tiles[0].core);
    free(d);

    CHECK(rejects("module { aie.device(npu1) { } }", "unsupported device"));
    CHECK(rejects("module { aie.device(npu2_1col) { %t = aie.tile(1, 2) } }", "outside"));
    CHECK(rejects("module { aie.device(npu2_1col) { %a = aie.tile(0, 2) %s = aie.tile(0, 0) "
                  "aie.objectfifo @f(%s, {%a}, 2 : i32) : !aie.objectfifo<memref<4x4xi32>> } }",
                  "unsupported FIFO"));
    CHECK(rejects("module { aie.device(npu2_1col) { %a = aie.tile(0, 2) "
                  "%c = aie.core(%a) { aie.end } %d = aie.core(%a) { aie.end } } }", "duplicate core"));
    CHECK(rejects("module { aie.device(npu2_1col) { %a = aie.tile(0, 2) %s = aie.tile(0, 0) "
                  "aie.objectfifo @f(%s, {%a}, 2 : i32) : !aie.objectfifo<memref<4xi32>> "
                  "aie.objectfifo @f(%a, {%s}, 2 : i32) : !aie.objectfifo<memref<4xi32>> } }",
                  "duplicate FIFO"));
    CHECK(rejects("module { aie.device(npu2_1col) { aie.runtime_sequence() { ", "unterminated"));
    return 0;
}
