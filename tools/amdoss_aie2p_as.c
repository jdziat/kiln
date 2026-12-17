/* SPDX-License-Identifier: MIT */
/* amdoss-aie2p-as: assemble AIE2P core code into raw program memory or ELF.
 * --check additionally reports register pipeline hazards (AIE2P has no
 * interlocks) and exits 1 if the program has any. */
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

/* Several inputs assemble as one program in order, so a generated .equ file
 * can precede the core source. Each gets a trailing newline. */
enum { MAX_INPUTS = 16 };

/* Turn a line of the concatenated source into an input file and its line. */
static const char *source_line(const unsigned *lines, size_t n_in, char *const *in, unsigned *line) {
    size_t k = 0;
    while (k + 1 < n_in && *line > lines[k]) *line -= lines[k++];
    return in[k];
}

/* Name a byte offset by the source line that produced it. */
static void print_place(const char *out, const unsigned *map, size_t offset, const unsigned *lines,
                        size_t n_in, char *const *in) {
    unsigned line = map ? map[offset] : 0;
    if (line) {
        const char *file = source_line(lines, n_in, in, &line);
        fprintf(stderr, "%s:%u (0x%04zx)", file, line, offset);
    } else {
        fprintf(stderr, "%s+0x%04zx", out, offset);
    }
}

/* Insert `nops` standalone "nop\n" lines immediately before 1-based line `target_line`. */
static char *insert_nops_before_line(const char *src, unsigned target_line, unsigned nops) {
    if (!target_line || !nops) return NULL;
    size_t pos = 0;
    unsigned cur = 1;
    while (src[pos] && cur < target_line) {
        if (src[pos] == '\n') ++cur;
        ++pos;
    }
    if (cur != target_line) return NULL;
    size_t src_len = strlen(src);
    size_t add_len = (size_t)nops * 4u; /* "nop\n" */
    char *out = malloc(src_len + add_len + 1u);
    if (!out) return NULL;
    memcpy(out, src, pos);
    for (unsigned i = 0; i < nops; ++i) memcpy(out + pos + (size_t)i * 4u, "nop\n", 4u);
    memcpy(out + pos + add_len, src + pos, src_len - pos + 1u);
    return out;
}

int main(int argc, char **argv) {
    const char *out = NULL;
    char *in[MAX_INPUTS];
    size_t n_in = 0;
    int raw = 0, check = 0, schedule = 0;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("usage: %s [--raw] [--check] [--schedule] -o output input.s...\n"
                   "  --raw       write program memory instead of an ELF\n"
                   "  --check     reject register pipeline hazards\n"
                   "  --schedule  automatically insert NOP bundles to resolve straight-line hazards\n",
                   argv[0]);
            return 0;
        }
        if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "--raw")) raw = 1;
        else if (!strcmp(argv[i], "--check")) check = 1;
        else if (!strcmp(argv[i], "--schedule")) { schedule = 1; check = 1; }
        else if (strcmp(argv[i], "-o") == 0) { fprintf(stderr, "%s: -o needs an argument\n", argv[0]); return 2; }
        else if (*argv[i] == '-' && argv[i][1]) { fprintf(stderr, "%s: unknown option %s\n", argv[0], argv[i]); return 2; }
        else if (n_in == MAX_INPUTS) { fprintf(stderr, "%s: more than %d inputs\n", argv[0], MAX_INPUTS); return 2; }
        else in[n_in++] = argv[i];
    }
    if (!n_in || !out) {
        fprintf(stderr, "usage: %s [--raw] [--check] [--schedule] -o output input.s...\n", argv[0]);
        return 2;
    }
    char *src = NULL;
    size_t src_size = 0;
    unsigned lines[MAX_INPUTS];
    for (size_t k = 0; k < n_in; ++k) {
        char *part = read_text(in[k]);
        if (!part) {
            int err = errno;
            fprintf(stderr, "%s: %s\n", err == ENOMEM ? argv[0] : in[k], strerror(err ? err : EIO));
            free(src);
            return 1;
        }
        size_t len = strlen(part);
        lines[k] = 1;
        for (size_t c = 0; c < len; ++c) lines[k] += part[c] == '\n';
        if (len && part[len - 1] == '\n') --lines[k];
        char *grown = realloc(src, src_size + len + 2);
        if (!grown) { fprintf(stderr, "%s: %s\n", argv[0], strerror(ENOMEM)); free(part); free(src); return 1; }
        src = grown;
        memcpy(src + src_size, part, len);
        src_size += len;
        if (!len || part[len - 1] != '\n') src[src_size++] = '\n';
        src[src_size] = 0;
        free(part);
    }
    uint8_t *code = NULL, *file = NULL;
    size_t code_size = 0, file_size = 0;
    unsigned line = 0;
    unsigned *map = NULL;
    int rc = 0;

    for (unsigned pass = 0; pass < (schedule ? 128u : 1u); ++pass) {
        free(code); code = NULL;
        free(map); map = NULL;
        rc = amdoss_aie2p_assemble_lines(src, &code, &code_size, check ? &map : NULL, &line);
        if (rc) {
            const char *why = amdoss_aie2p_last_error();
            const char *src_file = source_line(lines, n_in, in, &line);
            fprintf(stderr, "%s:%u: %s\n", src_file, line,
                    why[0] ? why : rc < 0 ? strerror(-rc) : "assembly failed");
            free(src);
            return 1;
        }
        if (!schedule) break;
        struct amdoss_aie2p_hazard h[64];
        size_t count = 0, bad = 0;
        if (amdoss_aie2p_check(code, code_size, h, 64, &count, &bad) != 0 || count == 0)
            break;
        /* Pick the first straight-line hazard (reader after writer) and insert
         * the exact NOP deficit right before the reader line. */
        int fixed = 0;
        for (size_t i = 0; i < count && i < 64; ++i) {
            if (h[i].reader > h[i].writer && h[i].need > h[i].distance && map && map[h[i].reader]) {
                unsigned target = map[h[i].reader];
                unsigned nops = h[i].need - h[i].distance;
                char *patched = insert_nops_before_line(src, target, nops);
                if (!patched) break;
                free(src);
                src = patched;
                fixed = 1;
                break;
            }
        }
        if (!fixed) break;
    }
    free(src);
    if (check) {
        enum { SHOWN = 64 };
        struct amdoss_aie2p_hazard h[SHOWN];
        size_t count = 0, bad = 0;
        rc = amdoss_aie2p_check(code, code_size, h, SHOWN, &count, &bad);
        if (rc) {
            fprintf(stderr, "%s: cannot decode the bundle at 0x%zx\n", out, bad);
            free(code);
            free(map);
            return 1;
        }
        for (size_t i = 0; i < count && i < SHOWN; ++i) {
            int raw_hazard = h[i].kind == AMDOSS_AIE2P_HAZARD_RAW;
            print_place(out, map, h[i].reader, lines, n_in, in);
            fprintf(stderr, ": %s %s %u cycle(s) after it is written at ",
                    raw_hazard ? "read-after-write: reads" : "write-after-write: writes", h[i].reg,
                    h[i].distance);
            print_place(out, map, h[i].writer, lines, n_in, in);
            fprintf(stderr, "; needs %u\n", h[i].need);
        }
        if (count > SHOWN) fprintf(stderr, "%s: %zu more hazards\n", out, count - SHOWN);
        free(map);
        if (count) { free(code); return 1; }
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
