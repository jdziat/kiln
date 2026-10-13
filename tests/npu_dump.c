/* SPDX-License-Identifier: MIT */
/* Decode the committed NPU images without hardware: walk every command of a
 * PDI's partition and of a standalone CDO, and check the fields the writer
 * promises. A malformed header or a short command must be refused. */
#include "amdoss/npu_pdi.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { \
  if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
    return 1; \
  } \
} while (0)

static unsigned char *read_file(const char *dir, const char *name, size_t *size) {
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return NULL; }
    fseek(f, 0, SEEK_END); *size = (size_t)ftell(f); rewind(f);
    unsigned char *p = malloc(*size ? *size : 1);
    if (!p || fread(p, 1, *size, f) != *size) { free(p); fclose(f); return NULL; }
    fclose(f);
    return p;
}

static int count_commands(const unsigned char *cdo, size_t size, size_t *ops, int *saw_dma) {
    struct amdoss_npu_cdo_op op;
    size_t at = 0, n = 0;
    int rc;
    while ((rc = amdoss_npu_cdo_decode(cdo, size, at, &op)) == 0) {
        CHECK(op.next_offset > at && op.next_offset <= size);
        if (op.op == 0x105) *saw_dma = 1;
        at = op.next_offset;
        ++n;
    }
    CHECK(rc == 1);
    CHECK(at == size);
    *ops = n;
    return 0;
}

int main(void) {
    const char *dir = getenv("AMDOSS_TEST_FIXTURES_DIR");
    CHECK(dir != NULL);
    size_t size = 0;
    unsigned char *pdi = read_file(dir, "npu_vector_add.pdi", &size);
    CHECK(pdi != NULL);

    struct amdoss_npu_pdi_partition part;
    CHECK(amdoss_npu_pdi_decode(pdi, size, &part) == 0);
    CHECK(part.id == 0x14ca8093u && part.extended_id == 1u);
    CHECK(part.size == 2916u);
    size_t ops = 0;
    int saw_dma = 0;
    CHECK(count_commands(part.body, part.size, &ops, &saw_dma) == 0);
    CHECK(ops == 104u && saw_dma);

    /* After a NOP, the first command disables the core: MASK_WRITE to
     * column 0, row 2, register 0x32000 (address 0x00232000). */
    struct amdoss_npu_cdo_op op;
    CHECK(amdoss_npu_cdo_decode(part.body, part.size, 0, &op) == 0);
    CHECK(op.op == 0x111u && op.n == 0 && op.args == NULL && op.offset == 20 && op.next_offset == 24);
    CHECK(amdoss_npu_cdo_decode(part.body, part.size, op.next_offset, &op) == 0);
    CHECK(op.op == 0x102u && op.n == 3);
    uint32_t addr = (uint32_t)op.args[0] | (uint32_t)op.args[1] << 8 |
                    (uint32_t)op.args[2] << 16 | (uint32_t)op.args[3] << 24;
    CHECK(addr == 0x00232000u);

    /* Truncating a command, corrupting the header, or running past the end is
     * an error, not a silent partial read. */
    unsigned char *broken = malloc(size);
    CHECK(broken != NULL);
    memcpy(broken, pdi, size);
    broken[0x150 + 4] ^= 0xff;
    CHECK(amdoss_npu_pdi_decode(broken, size, &part) == -EINVAL);
    memcpy(broken, pdi, size);
    CHECK(amdoss_npu_pdi_decode(broken, size - 4, &part) == -EINVAL);
    CHECK(amdoss_npu_pdi_decode(pdi, 0x160, &part) == -EINVAL);
    free(broken);
    free(pdi);
    printf("PASS: NPU PDI and CDO decode, %zu commands\n", ops);
    return 0;
}
