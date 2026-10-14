/* SPDX-License-Identifier: MIT */
#include "amdoss/npu_irgen.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *read_all(FILE *f, size_t *size) {
    size_t capacity = 4096, used = 0;
    char *data = malloc(capacity);
    while (data) {
        used += fread(data + used, 1, capacity - used, f);
        if (used < capacity) break;
        char *grown = capacity <= SIZE_MAX / 2 ? realloc(data, capacity *= 2) : NULL;
        if (!grown) { free(data); return NULL; }
        data = grown;
    }
    if (data && ferror(f)) { free(data); return NULL; }
    *size = used;
    return data;
}

int main(int argc, char **argv) {
    int symbols = argc == 4 && !strcmp(argv[1], "--symbols");
    if (argc != 3 && !symbols) {
        fprintf(stderr, "usage: %s [--symbols] placed.mlir output\n"
                        "  --symbols writes AIE2P assembler .equ lines for core FIFO buffers and locks\n",
                argv[0]);
        return 2;
    }
    argv += symbols;
    FILE *in = strcmp(argv[1], "-") ? fopen(argv[1], "rb") : stdin;
    if (!in) { perror(argv[1]); return 1; }
    size_t size = 0, out_size = 0;
    char *text = read_all(in, &size), *out = NULL, error[256] = {0};
    if (in != stdin) fclose(in);
    if (!text) { fprintf(stderr, "%s: read failed\n", argv[1]); return 1; }
    int rc = (symbols ? amdoss_npu_irgen_symbols : amdoss_npu_irgen)(text, size, &out, &out_size,
                                                                    error, sizeof error);
    free(text);
    if (rc) { fprintf(stderr, "%s: %s\n", argv[1], error[0] ? error : strerror(-rc)); return 1; }
    FILE *o = strcmp(argv[2], "-") ? fopen(argv[2], "wb") : stdout;
    int ok = o && fwrite(out, 1, out_size, o) == out_size;
    if (o && (o == stdout ? fflush(stdout) : fclose(o))) ok = 0;
    free(out);
    if (!ok) { perror(argv[2]); return 1; }
    return 0;
}
