/* SPDX-License-Identifier: MIT */
/* amdoss-as: assemble a kernel source file into an AMDHSA code object with
 * the in-repo toolchain.
 *   amdoss-as [-o out.co] kernel.s
 * With "-" as the input, source is read from standard input. */
#include <amdoss/codeobj.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *read_all(FILE *f, size_t *len) {
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    while (buf) {
        if (n + 1 >= cap) {   /* keep room for at least one byte and the NUL */
            char *grown = realloc(buf, cap *= 2);
            if (!grown) { free(buf); return NULL; }
            buf = grown;
        }
        size_t got = fread(buf + n, 1, cap - n - 1, f);
        n += got;
        if (got == 0) break;
    }
    if (buf && ferror(f)) { free(buf); return NULL; }
    if (buf) { buf[n] = 0; *len = n; }
    return buf;
}

int main(int argc, char **argv) {
    const char *in = NULL, *out = "a.co";
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) { printf("usage: %s [-o out.co] kernel.s\n", argv[0]); return 0; }
        if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!in) in = argv[i];
        else { fprintf(stderr, "usage: %s [-o out.co] kernel.s\n", argv[0]); return 2; }
    }
    if (!in) { fprintf(stderr, "usage: %s [-o out.co] kernel.s\n", argv[0]); return 2; }

    FILE *f = strcmp(in, "-") ? fopen(in, "rb") : stdin;
    if (!f) { perror(in); return 1; }
    size_t len = 0;
    char *source = read_all(f, &len);
    if (f != stdin) fclose(f);
    if (!source) { fprintf(stderr, "%s: cannot read input\n", in); return 1; }

    unsigned char *image = NULL;
    size_t size = 0;
    struct amdoss_co_diag diag;
    int r = amdoss_co_assemble_source(source, &image, &size, &diag);
    free(source);
    if (r < 0) {
        fprintf(stderr, "%s:%u: error: %s (%d)\n    %s\n", in, diag.line, diag.message, r, diag.text);
        return 1;
    }
    FILE *o = fopen(out, "wb");
    if (!o) { perror(out); free(image); return 1; }
    int bad = fwrite(image, 1, size, o) != size;
    if (fclose(o) || bad) {
        perror(out);
        remove(out);   /* never leave a truncated code object behind */
        free(image);
        return 1;
    }
    free(image);
    return 0;
}
