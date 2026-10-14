/* SPDX-License-Identifier: MIT */
/* amdoss-npu-cdo: lower MLIR-AIE physical IR to the init and enable CDOs, and
 * core ELFs to the elfs CDO. */
#include "amdoss/npu_cdo.h"
#include "amdoss/npu_pdi.h"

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

static int generate(enum amdoss_npu_cdo_kind kind, const char *in, const char *text,
                    size_t size, const char *out) {
    void *cdo = NULL;
    size_t cdo_size = 0;
    int rc = amdoss_npu_cdo_generate(kind, text, size, &cdo, &cdo_size);
    if (rc) {
        const char *why = amdoss_npu_cdo_last_error();
        fprintf(stderr, "%s: %s\n", in, why[0] ? why : strerror(-rc));
        return 1;
    }
    int err = write_file(out, cdo, cdo_size);
    free(cdo);
    if (err) {
        fprintf(stderr, "%s: %s\n", out, strerror(err));
        return 1;
    }
    return 0;
}

#define MAX_CORES 64

struct core_arg { unsigned column, row; const char *path; };

static int parse_core(const char *arg, struct core_arg *c) {
    char *end;
    unsigned long col = strtoul(arg, &end, 10);
    if (end == arg || *end != ',') return -1;
    const char *r = end + 1;
    unsigned long row = strtoul(r, &end, 10);
    if (end == r || *end != '=' || !end[1] || col > 255 || row > 255) return -1;
    c->column = (unsigned)col;
    c->row = (unsigned)row;
    c->path = end + 1;
    return 0;
}

static int write_elfs(const struct core_arg *cores, size_t n, const char *out) {
    struct amdoss_aie2p_elf elfs[MAX_CORES];
    char *data[MAX_CORES] = {0};
    int rc = 1;
    for (size_t i = 0; i < n; ++i) {
        size_t size;
        data[i] = read_text(cores[i].path, &size);
        if (!data[i]) {
            fprintf(stderr, "%s: %s\n", cores[i].path, strerror(errno ? errno : EIO));
            goto done;
        }
        elfs[i] = (struct amdoss_aie2p_elf){(uint8_t)cores[i].column, (uint8_t)cores[i].row, data[i], size};
    }
    void *cdo = NULL;
    size_t cdo_size = 0;
    int err = amdoss_aie2p_elfs_cdo(elfs, n, &cdo, &cdo_size);
    if (err) {
        fprintf(stderr, "%s: cannot lower core ELFs: %s\n", out, strerror(-err));
        goto done;
    }
    err = write_file(out, cdo, cdo_size);
    free(cdo);
    if (err) fprintf(stderr, "%s: %s\n", out, strerror(err));
    else rc = 0;
done:
    for (size_t i = 0; i < n; ++i) free(data[i]);
    return rc;
}

int main(int argc, char **argv) {
    const char *init = NULL, *enable = NULL, *elfs = NULL, *in = NULL;
    int no_cores = 0;
    struct core_arg cores[MAX_CORES];
    size_t n_cores = 0;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("usage: %s [--init init.cdo] [--enable enable.cdo] [input_physical.mlir]\n"
                   "       [--elfs elfs.cdo (--core COL,ROW=core.elf ... | --no-cores)]\n", argv[0]);
            return 0;
        }
        if (!strcmp(argv[i], "--init") && i + 1 < argc) init = argv[++i];
        else if (!strcmp(argv[i], "--enable") && i + 1 < argc) enable = argv[++i];
        else if (!strcmp(argv[i], "--elfs") && i + 1 < argc) elfs = argv[++i];
        else if (!strcmp(argv[i], "--no-cores")) no_cores = 1;
        else if (!strcmp(argv[i], "--core") && i + 1 < argc) {
            if (n_cores == MAX_CORES || parse_core(argv[++i], &cores[n_cores])) {
                fprintf(stderr, "%s: bad or too many --core arguments\n", argv[0]);
                return 2;
            }
            ++n_cores;
        } else if (!strcmp(argv[i], "--init") || !strcmp(argv[i], "--enable") ||
                   !strcmp(argv[i], "--elfs") || !strcmp(argv[i], "--core")) {
            fprintf(stderr, "%s: %s needs an argument\n", argv[0], argv[i]);
            return 2;
        } else if (*argv[i] == '-' && argv[i][1]) {
            fprintf(stderr, "%s: unknown option %s\n", argv[0], argv[i]);
            return 2;
        } else if (in) {
            fprintf(stderr, "%s: unexpected argument %s\n", argv[0], argv[i]);
            return 2;
        } else {
            in = argv[i];
        }
    }
    if ((!!elfs != (n_cores || no_cores)) || (no_cores && n_cores) || (!in && (init || enable)) ||
        (in && !init && !enable) || (!in && !elfs)) {
        fprintf(stderr, "usage: %s [--init init.cdo] [--enable enable.cdo] [input_physical.mlir]\n"
                        "       [--elfs elfs.cdo (--core COL,ROW=core.elf ... | --no-cores)]\n", argv[0]);
        return 2;
    }
    if (elfs && write_elfs(cores, n_cores, elfs)) return 1;
    if (!in) return 0;
    size_t size;
    char *text = read_text(in, &size);
    if (!text) {
        fprintf(stderr, "%s: %s\n", in, strerror(errno ? errno : EIO));
        return 1;
    }
    int rc = 0;
    if (init) rc |= generate(AMDOSS_NPU_CDO_INIT, in, text, size, init);
    if (!rc && enable) rc |= generate(AMDOSS_NPU_CDO_ENABLE, in, text, size, enable);
    free(text);
    return rc;
}
