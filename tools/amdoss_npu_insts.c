/* SPDX-License-Identifier: MIT */
/* amdoss-npu-insts: lower a runtime sequence to the NPU instruction stream. */
#include "amdoss/npu_insts.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *read_text(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *buf = NULL;
    size_t cap = 0, n;
    char chunk[4096];
    *size = 0;
    while ((n = fread(chunk, 1, sizeof chunk, f))) {
        if (*size + n + 1 > cap) {
            cap = (*size + n + 1) * 2;
            char *grown = realloc(buf, cap);
            if (!grown) { free(buf); fclose(f); errno = ENOMEM; return NULL; }
            buf = grown;
        }
        memcpy(buf + *size, chunk, n);
        *size += n;
    }
    int failed = ferror(f);
    fclose(f);
    if (failed) { free(buf); errno = EIO; return NULL; }
    if (!buf && !(buf = malloc(1))) { errno = ENOMEM; return NULL; }
    buf[*size] = 0;
    return buf;
}

/* Write next to the target and rename, so a failed write leaves any previous
 * output untouched. */
static int write_file(const char *path, const void *data, size_t size) {
    size_t tmp_len = strlen(path) + sizeof ".tmp";
    char *tmp = malloc(tmp_len);
    if (!tmp) return ENOMEM;
    snprintf(tmp, tmp_len, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    int err = f ? 0 : errno;
    if (f && fwrite(data, 1, size, f) != size) err = errno ? errno : EIO;
    if (f && fclose(f) && !err) err = errno ? errno : EIO;
    if (!err && rename(tmp, path)) err = errno;
    if (err && f) remove(tmp);
    free(tmp);
    return err;
}

int main(int argc, char **argv) {
    const char *in = NULL, *out = NULL, *sequence = NULL;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("usage: %s [--sequence NAME] -o insts.bin npu_insts.mlir\n", argv[0]);
            return 0;
        }
        if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "--sequence") && i + 1 < argc) sequence = argv[++i];
        else if (*argv[i] == '-' && argv[i][1]) {
            fprintf(stderr, "%s: unknown or incomplete option %s\n", argv[0], argv[i]);
            return 2;
        } else if (in) {
            fprintf(stderr, "%s: unexpected argument %s\n", argv[0], argv[i]);
            return 2;
        } else {
            in = argv[i];
        }
    }
    if (!in || !out) {
        fprintf(stderr, "usage: %s [--sequence NAME] -o insts.bin npu_insts.mlir\n", argv[0]);
        return 2;
    }
    size_t size;
    char *text = read_text(in, &size);
    if (!text) {
        fprintf(stderr, "%s: %s\n", in, strerror(errno ? errno : EIO));
        return 1;
    }
    void *insts = NULL;
    size_t insts_size = 0;
    int rc = amdoss_npu_insts_generate(text, size, sequence, &insts, &insts_size);
    free(text);
    if (rc) {
        const char *why = amdoss_npu_insts_last_error();
        fprintf(stderr, "%s: %s\n", in, why[0] ? why : strerror(-rc));
        return 1;
    }
    int err = write_file(out, insts, insts_size);
    free(insts);
    if (err) {
        fprintf(stderr, "%s: %s\n", out, strerror(err));
        return 1;
    }
    return 0;
}
