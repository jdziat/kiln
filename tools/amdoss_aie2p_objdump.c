/* SPDX-License-Identifier: MIT */
/* amdoss-aie2p-objdump: disassemble AIE2P core code from an ELF (the PT_LOAD
 * segment at program address 0) or a raw program image. The listing
 * reassembles with amdoss-aie2p-as to the same bytes. --check instead
 * reports pipeline hazards and exits 1 if there are any. */
#include "amdoss/npu_asm.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* Find the executable segment that loads at program address 0. */
static int elf_text(const uint8_t *p, size_t size, const uint8_t **code, size_t *code_size) {
    enum { EM_AIE = 264, PT_LOAD = 1, PF_X = 1 };
    if (size < 52 || memcmp(p, "\177ELF\1\1", 6) || get16(p + 18) != EM_AIE) return -EINVAL;
    uint32_t phoff = get32(p + 28);
    uint16_t phentsize = get16(p + 42), phnum = get16(p + 44);
    if (phentsize < 32 || phoff > size || (size_t)phnum * phentsize > size - phoff) return -EINVAL;
    for (unsigned i = 0; i < phnum; ++i) {
        const uint8_t *ph = p + phoff + (size_t)i * phentsize;
        uint32_t off = get32(ph + 4), paddr = get32(ph + 12), filesz = get32(ph + 16), flags = get32(ph + 24);
        if (get32(ph) != PT_LOAD || !(flags & PF_X) || paddr) continue;
        if (off > size || filesz > size - off) return -EINVAL;
        *code = p + off;
        *code_size = filesz;
        return 0;
    }
    return -ENOENT;
}

int main(int argc, char **argv) {
    int raw = 0, check = 0;
    const char *in = NULL;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("usage: %s [--raw] [--check] core.elf|program.bin\n"
                   "  --raw    read program memory instead of an ELF\n"
                   "  --check  report register pipeline hazards instead of a listing\n", argv[0]);
            return 0;
        }
        if (!strcmp(argv[i], "--raw")) raw = 1;
        else if (!strcmp(argv[i], "--check")) check = 1;
        else if (*argv[i] == '-' && argv[i][1]) { fprintf(stderr, "%s: unknown option %s\n", argv[0], argv[i]); return 2; }
        else if (in) { fprintf(stderr, "%s: one input at a time\n", argv[0]); return 2; }
        else in = argv[i];
    }
    if (!in) {
        fprintf(stderr, "usage: %s [--raw] [--check] core.elf|program.bin\n", argv[0]);
        return 2;
    }
    FILE *f = strcmp(in, "-") ? fopen(in, "rb") : stdin;
    if (!f) { fprintf(stderr, "%s: %s\n", in, strerror(errno)); return 1; }
    uint8_t *data = NULL;
    size_t size = 0, cap = 0;
    for (;;) {
        if (size == cap) {
            size_t grown = cap ? cap * 2 : 65536;
            uint8_t *p = realloc(data, grown);
            if (!p) { fprintf(stderr, "%s: %s\n", argv[0], strerror(ENOMEM)); free(data); if (f != stdin) fclose(f); return 1; }
            data = p;
            cap = grown;
        }
        size_t got = fread(data + size, 1, cap - size, f);
        size += got;
        if (got == 0) break;
    }
    int read_error = ferror(f);
    if (f != stdin) fclose(f);
    if (read_error) { fprintf(stderr, "%s: read error\n", in); free(data); return 1; }
    const uint8_t *code = data;
    size_t code_size = size;
    if (!raw) {
        int rc = elf_text(data, size, &code, &code_size);
        if (rc) {
            fprintf(stderr, "%s: %s (use --raw for a program image)\n", in,
                    rc == -ENOENT ? "no executable segment at address 0" : "not an AIE ELF");
            free(data);
            return 1;
        }
    }
    if (check) {
        enum { SHOWN = 64 };
        struct amdoss_aie2p_hazard h[SHOWN];
        size_t count = 0, bad = 0;
        int rc = amdoss_aie2p_check(code, code_size, h, SHOWN, &count, &bad);
        if (rc) {
            fprintf(stderr, "%s: cannot decode the bundle at 0x%zx\n", in, bad);
            free(data);
            return 1;
        }
        for (size_t i = 0; i < count && i < SHOWN; ++i)
            printf("%s: %s %s: 0x%04zx writes, 0x%04zx %s %u cycle(s) later, needs %u\n", in,
                   h[i].kind == AMDOSS_AIE2P_HAZARD_RAW ? "read-after-write" : "write-after-write",
                   h[i].reg, h[i].writer, h[i].reader,
                   h[i].kind == AMDOSS_AIE2P_HAZARD_RAW ? "reads it" : "writes it",
                   h[i].distance, h[i].need);
        if (count > SHOWN) printf("%s: %zu more hazards\n", in, count - SHOWN);
        free(data);
        return count ? 1 : 0;
    }
    char *text = NULL;
    size_t bad = 0;
    int rc = amdoss_aie2p_disassemble(code, code_size, &text, &bad);
    if (rc) {
        fprintf(stderr, "%s: cannot decode the bundle at 0x%zx\n", in, bad);
        free(data);
        return 1;
    }
    fputs(text, stdout);
    free(text);
    free(data);
    return 0;
}
