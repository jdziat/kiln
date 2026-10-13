/* SPDX-License-Identifier: MIT */
/* amdoss-npu-dump: print the commands in an NPU PDI or CDO file, one per line,
 * so a kernel image built with the in-repo toolchain can be inspected and
 * diffed. Register writes show the tile (column, row) and the register offset
 * within it; DMA writes show the target range. */
#include "amdoss/npu_pdi.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t word(const uint8_t *p, size_t i) {
    p += 4 * i;
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* AIE2P tile address: column << 25 | row << 20 | offset. */
static void print_address(uint64_t a) {
    printf("tile(%u,%u)+0x%05" PRIx64, (unsigned)(a >> 25) & 0x7f, (unsigned)(a >> 20) & 0x1f,
           a & 0xfffff);
}

static int dump(const uint8_t *cdo, size_t size, int verbose) {
    struct amdoss_npu_cdo_op op;
    size_t at = 0, count = 0;
    int rc;
    while ((rc = amdoss_npu_cdo_decode(cdo, size, at, &op)) == 0) {
        ++count;
        printf("%06zx  ", op.offset);
        switch (op.op) {
        case 0x111: printf("nop %zu\n", op.n); break;
        case 0x104: printf("delay %u\n", op.n ? word(op.args, 0) : 0); break;
        case 0x103:
            if (op.n != 2) goto bad;
            printf("write ");
            print_address(word(op.args, 0));
            printf(" = 0x%08x\n", word(op.args, 1));
            break;
        case 0x102:
            if (op.n != 3) goto bad;
            printf("mask_write ");
            print_address(word(op.args, 0));
            printf(" &0x%08x = 0x%08x\n", word(op.args, 1), word(op.args, 2));
            break;
        case 0x108:
            if (op.n != 3) goto bad;
            printf("write64 ");
            print_address((uint64_t)word(op.args, 0) << 32 | word(op.args, 1));
            printf(" = 0x%08x\n", word(op.args, 2));
            break;
        case 0x107:
            if (op.n != 4) goto bad;
            printf("mask_write64 ");
            print_address((uint64_t)word(op.args, 0) << 32 | word(op.args, 1));
            printf(" &0x%08x = 0x%08x\n", word(op.args, 2), word(op.args, 3));
            break;
        case 0x105: {
            if (op.n < 2) goto bad;
            uint64_t a = (uint64_t)word(op.args, 0) << 32 | word(op.args, 1);
            printf("dma_write ");
            print_address(a);
            printf(" %zu bytes\n", (op.n - 2) * 4);
            if (verbose)
                for (size_t i = 2; i < op.n; ++i)
                    printf("%s%08x%s", (i - 2) % 8 ? " " : "        ", word(op.args, i),
                           (i - 2) % 8 == 7 || i + 1 == op.n ? "\n" : "");
            break;
        }
        default:
            printf("op 0x%04x, %zu words\n", op.op, op.n);
            break;
        }
        at = op.next_offset;
        continue;
bad:
        fprintf(stderr, "command at 0x%zx: opcode 0x%x with %zu words\n", op.offset, op.op, op.n);
        return -EINVAL;
    }
    if (rc < 0) {
        fprintf(stderr, "malformed CDO at 0x%zx\n", at);
        return rc;
    }
    printf("%zu commands\n", count);
    return 0;
}

int main(int argc, char **argv) {
    int verbose = 0, arg = 1;
    if (arg < argc && !strcmp(argv[arg], "-v")) { verbose = 1; ++arg; }
    if (arg + 1 != argc) {
        fprintf(stderr, "usage: %s [-v] image.pdi|file.cdo\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(argv[arg], "rb");
    if (!f) { perror(argv[arg]); return 1; }
    uint8_t *data = NULL;
    size_t size = 0, cap = 0;
    for (;;) {
        if (size == cap) {
            cap = cap ? cap * 2 : 65536;
            uint8_t *grown = realloc(data, cap);
            if (!grown) { fclose(f); free(data); fputs("out of memory\n", stderr); return 1; }
            data = grown;
        }
        size_t got = fread(data + size, 1, cap - size, f);
        size += got;
        if (got == 0) break;
    }
    int read_error = ferror(f);
    fclose(f);
    if (read_error) { perror(argv[arg]); free(data); return 1; }

    int rc;
    struct amdoss_npu_pdi_partition part;
    if (size >= 4 && word(data, 0) == 0xdd) {
        rc = amdoss_npu_pdi_decode(data, size, &part);
        if (rc) {
            fprintf(stderr, "%s: not a valid PDI: %s\n", argv[arg], strerror(-rc));
            free(data);
            return 1;
        }
        printf("pdi id 0x%08x extended 0x%x, partition %zu bytes\n",
               part.id, part.extended_id, part.size);
        rc = dump(part.body, part.size, verbose);
    } else {
        rc = dump(data, size, verbose);
    }
    free(data);
    return rc ? 1 : 0;
}
