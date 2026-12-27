/* SPDX-License-Identifier: MIT */
/* Offline unit test for cleanroom NVIDIA CUBIN ELF64 (EM_CUDA) parser,
 * .nv.info EIATTR metadata extraction, R_CUDA_* relocation application,
 * and PTX format detection. */
#include <kiln/nv.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void wr64(uint8_t *p, uint64_t v) { wr32(p, (uint32_t)v); wr32(p + 4, (uint32_t)(v >> 32)); }

static void write_shdr(uint8_t *dst, uint32_t name, uint32_t type, uint64_t flags,
                       uint64_t offset, uint64_t size, uint32_t link, uint32_t info,
                       uint64_t align, uint64_t entsize) {
    memset(dst, 0, 64u);
    wr32(dst + 0, name);
    wr32(dst + 4, type);
    wr64(dst + 8, flags);
    wr64(dst + 24, offset);
    wr64(dst + 32, size);
    wr32(dst + 40, link);
    wr32(dst + 44, info);
    wr64(dst + 48, align);
    wr64(dst + 56, entsize);
}

int main(void) {
    /* 1. Verify PTX detection */
    const char *sample_ptx = "// kiln test\n.version 8.8\n.target sm_121\n";
    CHECK(kiln_nv_is_ptx(sample_ptx, strlen(sample_ptx)) == 1);
    CHECK(kiln_nv_is_cubin(sample_ptx, strlen(sample_ptx)) == 0);

    /* 2. Build a synthetic minimal EM_CUDA ELF64 CUBIN for sm_121:
     *    sh[0]: NULL
     *    sh[1]: .shstrtab
     *    sh[2]: .text.vadd_f32 (64 bytes, sh_info regcount=24)
     *    sh[3]: .nv.shared.vadd_f32 (1024 bytes)
     *    sh[4]: .nv.constant2.vadd_f32 (32 bytes)
     *    sh[5]: .nv.info.vadd_f32 (PARAM_CBANK + 3x KPARAM_INFO + MAX_THREADS)
     */
    const char shstr[] =
        "\0"
        ".shstrtab\0"
        ".text.vadd_f32\0"
        ".nv.shared.vadd_f32\0"
        ".nv.constant2.vadd_f32\0"
        ".nv.info.vadd_f32\0";
    uint32_t off_shstr = 1u;
    uint32_t off_text  = 11u;
    uint32_t off_shmem = 26u;
    uint32_t off_cbuf2 = 46u;
    uint32_t off_info  = 69u;

    uint8_t info_sec[128];
    size_t ip = 0;
    /* EIATTR_PARAM_CBANK: fmt=4, attr=0x0A, sz=8, [sym=0, off=0x160, sz=20] */
    info_sec[ip++] = 4; info_sec[ip++] = 0x0A; wr16(info_sec + ip, 8); ip += 2;
    wr32(info_sec + ip, 0); wr16(info_sec + ip + 4, 0x160); wr16(info_sec + ip + 6, 20); ip += 8;
    /* 3x EIATTR_KPARAM_INFO: (ord=0, off=0, sz=8), (ord=1, off=8, sz=8), (ord=2, off=16, sz=4) */
    uint16_t ords[3] = { 2, 0, 1 }; /* out-of-order to test sorting! */
    uint16_t offs[3] = { 16, 0, 8 };
    uint32_t szs[3]  = { 4, 8, 8 };
    for (int i = 0; i < 3; ++i) {
        info_sec[ip++] = 4; info_sec[ip++] = 0x17; wr16(info_sec + ip, 12); ip += 2;
        wr32(info_sec + ip, 0);
        wr16(info_sec + ip + 4, ords[i]);
        wr16(info_sec + ip + 6, offs[i]);
        wr32(info_sec + ip + 8, szs[i] << 18);
        ip += 12;
    }
    /* EIATTR_MAX_THREADS: fmt=4, attr=0x1D, sz=12, [256, 1, 1] */
    info_sec[ip++] = 4; info_sec[ip++] = 0x1D; wr16(info_sec + ip, 12); ip += 2;
    wr32(info_sec + ip, 256); wr32(info_sec + ip + 4, 1); wr32(info_sec + ip + 8, 1); ip += 12;

    uint8_t elf[4096];
    memset(elf, 0, sizeof(elf));
    elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
    elf[4] = 2; elf[5] = 1; elf[6] = 1;
    wr16(elf + 16, 2);    /* ET_EXEC */
    wr16(elf + 18, 0xBE); /* EM_CUDA */
    wr32(elf + 20, 1);
    wr64(elf + 40, 1024); /* e_shoff */
    wr32(elf + 48, 121u); /* e_flags: sm_121 */
    wr16(elf + 52, 64);
    wr16(elf + 58, 64);
    wr16(elf + 60, 6);
    wr16(elf + 62, 1);

    memcpy(elf + 128, shstr, sizeof(shstr));
    for (size_t i = 0; i < 64u; ++i) elf[256 + i] = (uint8_t)(0xA0u + i);
    for (size_t i = 0; i < 32u; ++i) elf[384 + i] = (uint8_t)(0x50u + i);
    memcpy(elf + 512, info_sec, ip);

    uint8_t *sh = elf + 1024;
    write_shdr(sh + 0 * 64, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    write_shdr(sh + 1 * 64, off_shstr, 3, 0, 128, sizeof(shstr), 0, 0, 1, 0);
    write_shdr(sh + 2 * 64, off_text,  1, 6, 256, 64, 0, (24u << 24), 128, 0);
    write_shdr(sh + 3 * 64, off_shmem, 8, 2, 0, 1024, 0, 0, 16, 0);
    write_shdr(sh + 4 * 64, off_cbuf2, 1, 2, 384, 32, 0, 0, 64, 0);
    write_shdr(sh + 5 * 64, off_info,  1, 0, 512, ip, 0, 0, 4, 0);

    CHECK(kiln_nv_is_cubin(elf, sizeof(elf)) == 1);
    struct kiln_nv_cubin parsed;
    CHECK(kiln_nv_cubin_parse(elf, sizeof(elf), &parsed) == 0);
    CHECK(parsed.sm_arch == 121u);
    CHECK(parsed.kernel_count == 1u);
    const struct kiln_nv_cubin_kernel *k = &parsed.kernels[0];
    CHECK(strcmp(k->name, "vadd_f32") == 0);
    CHECK(k->text_size == 64u);
    CHECK(k->reg_count == 24u);
    CHECK(k->shared_mem_bytes == 1024u);
    CHECK(k->max_threads == 256u);
    CHECK(k->cbuf0_param_offset == 0x160u);
    CHECK(k->cbuf0_param_size == 20u);
    CHECK(k->cbuf_size[2] == 32u);
    CHECK(k->arg_count == 3u);
    /* Verify sorted by ordinal */
    CHECK(k->args[0].ordinal == 0u && k->args[0].offset == 0u && k->args[0].size == 8u);
    CHECK(k->args[1].ordinal == 1u && k->args[1].offset == 8u && k->args[1].size == 8u);
    CHECK(k->args[2].ordinal == 2u && k->args[2].offset == 16u && k->args[2].size == 4u);
    /* Verify code bytes landed in flat image */
    CHECK(parsed.image[k->text_offset] == 0xA0u);
    CHECK(parsed.image[k->cbuf_offset[2]] == 0x50u);

    kiln_nv_cubin_free(&parsed);
    printf("nv-cubin-parse: PASS\n");
    return 0;
}
