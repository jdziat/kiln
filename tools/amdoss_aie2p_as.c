/* SPDX-License-Identifier: MIT */
/* amdoss-aie2p-as: assemble AIE2P core code into raw program memory or ELF. */
#include "amdoss/npu_asm.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *read_text(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *buf = NULL;
    size_t size = 0, cap = 0, n;
    char chunk[4096];
    while ((n = fread(chunk, 1, sizeof chunk, f))) {
        if (size + n + 1 > cap) {
            cap = (size + n + 1) * 2;
            char *grown = realloc(buf, cap);
            if (!grown) { free(buf); fclose(f); errno = ENOMEM; return NULL; }
            buf = grown;
        }
        memcpy(buf + size, chunk, n);
        size += n;
    }
    int failed = ferror(f);
    fclose(f);
    if (failed) { free(buf); errno = EIO; return NULL; }
    if (!buf && !(buf = malloc(1))) { errno = ENOMEM; return NULL; }
    buf[size] = 0;
    return buf;
}

int main(int argc, char **argv) {
    const char *out = NULL, *in = NULL;
    int raw = 0;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "--raw")) raw = 1;
        else if (strcmp(argv[i], "-o") == 0) { fprintf(stderr, "%s: -o needs an argument\n", argv[0]); return 2; }
        else if (*argv[i] == '-' && argv[i][1]) { fprintf(stderr, "%s: unknown option %s\n", argv[0], argv[i]); return 2; }
        else if (in) { fprintf(stderr, "%s: unexpected argument %s\n", argv[0], argv[i]); return 2; }
        else in = argv[i];
    }
    if (!in || !out) {
        fprintf(stderr, "usage: %s [--raw] -o output input.s\n", argv[0]);
        return 2;
    }
    char *src = read_text(in);
    if (!src) {
        int err = errno;
        fprintf(stderr, "%s: %s\n", err == ENOMEM ? argv[0] : in, strerror(err ? err : EIO));
        return 1;
    }
    uint8_t *code = NULL, *file = NULL;
    size_t code_size = 0, file_size = 0;
    unsigned line = 0;
    int rc = amdoss_aie2p_assemble(src, &code, &code_size, &line);
    free(src);
    if (rc) {
        const char *why = amdoss_aie2p_last_error();
        fprintf(stderr, "%s:%u: %s\n", in, line, why[0] ? why : rc < 0 ? strerror(-rc) : "assembly failed");
        return 1;
    }
    if (raw) {
        file = code;
        file_size = code_size;
        code = NULL;
    } else if ((rc = amdoss_aie2p_write_elf(code, code_size, &file, &file_size))) {
        fprintf(stderr, "%s: %s\n", out, amdoss_aie2p_last_error());
        free(code);
        return 1;
    }
    /* Write next to the target and rename, so a failed write leaves any
     * previous output untouched. */
    size_t tmp_len = strlen(out) + sizeof ".tmp";
    char *tmp = malloc(tmp_len);
    FILE *f = NULL;
    int ok = tmp != NULL, err = tmp ? 0 : ENOMEM;
    if (ok) {
        snprintf(tmp, tmp_len, "%s.tmp", out);
        f = fopen(tmp, "wb");
        if (!f) { ok = 0; err = errno; }
    }
    if (ok && fwrite(file, 1, file_size, f) != file_size) { ok = 0; err = errno; }
    if (f && fclose(f) && ok) { ok = 0; err = errno; }
    if (ok && rename(tmp, out)) { ok = 0; err = errno; }
    if (!ok) {
        fprintf(stderr, "%s: %s\n", out, strerror(err ? err : EIO));
        if (f) remove(tmp);
    }
    free(tmp);
    free(code);
    free(file);
    return ok ? 0 : 1;
}
