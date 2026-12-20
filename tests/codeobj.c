/* SPDX-License-Identifier: MIT */
/* Host-only checks for the in-repo kernel toolchain. Each tests/kernels
 * *.amdoss.s source is assembled with amdoss_co_assemble_source and its
 * kernels' machine code is compared byte for byte with the object clang
 * produced from the matching OpenCL C (tests/fixtures). Error paths must
 * report the source line instead of emitting a broken object.
 *   amdoss-codeobj-test <kernels-dir> <fixtures-dir> */
#include <amdoss/codeobj.h>
#include <errno.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

static uint16_t rd16(const unsigned char *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const unsigned char *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }

static unsigned char *slurp(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *buf = malloc((size_t)n + 1);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); buf = NULL; }
    fclose(f);
    if (buf) { buf[n] = 0; *size = (size_t)n; }
    return buf;
}

/* Find a symbol and return a pointer to its bytes in the file image. */
static const unsigned char *symbol_bytes(const unsigned char *img, size_t size, const char *name,
                                         uint64_t *len) {
    uint64_t shoff = rd64(img + 0x28);
    unsigned shnum = rd16(img + 0x3c);
    for (unsigned i = 0; i < shnum; ++i) {
        const unsigned char *sh = img + shoff + (uint64_t)i * 64;
        if (rd32(sh + 4) != 2) continue;   /* SHT_SYMTAB */
        const unsigned char *strs = img + shoff + (uint64_t)rd32(sh + 40) * 64;
        uint64_t sym_off = rd64(sh + 24), sym_size = rd64(sh + 32);
        uint64_t str_off = rd64(strs + 24);
        for (uint64_t o = 0; o + 24 <= sym_size; o += 24) {
            const unsigned char *sym = img + sym_off + o;
            if (strcmp((const char *)img + str_off + rd32(sym), name)) continue;
            unsigned shndx = rd16(sym + 6);
            const unsigned char *sec = img + shoff + (uint64_t)shndx * 64;
            uint64_t addr = rd64(sym + 8) - rd64(sec + 16) + rd64(sec + 24);
            *len = rd64(sym + 16);
            return addr + *len <= size ? img + addr : NULL;
        }
    }
    return NULL;
}

static int check_kernel_file(const char *kernels_dir, const char *fixtures_dir, const char *base,
                             const char *const *names) {
    char path[512];
    size_t src_size, ref_size;
    snprintf(path, sizeof(path), "%s/%s.amdoss.s", kernels_dir, base);
    unsigned char *src = slurp(path, &src_size);
    CHECK(src);
    snprintf(path, sizeof(path), "%s/%s.co", fixtures_dir, base);
    unsigned char *ref = slurp(path, &ref_size);
    CHECK(ref);

    unsigned char *img = NULL;
    size_t img_size = 0;
    struct amdoss_co_diag diag;
    int r = amdoss_co_assemble_source((const char *)src, &img, &img_size, &diag);
    if (r < 0) fprintf(stderr, "%s: line %u: %s\n", base, diag.line, diag.message);
    CHECK(r == 0);
    CHECK(img_size > 0x100 && !memcmp(img, "\x7f" "ELF", 4));
    CHECK(rd16(img + 0x12) == 0xe0 && (rd32(img + 0x30) & 0xff) == 0x4a);

    for (const char *const *n = names; *n; ++n) {
        uint64_t a_len, b_len;
        const unsigned char *a = symbol_bytes(img, img_size, *n, &a_len);
        const unsigned char *b = symbol_bytes(ref, ref_size, *n, &b_len);
        if (!a || !b || a_len != b_len || memcmp(a, b, a_len)) {
            fprintf(stderr, "FAIL %s/%s: machine code differs from clang\n", base, *n);
            return 1;
        }
        /* The 64-byte kernel descriptor must also match clang's, apart from
         * the entry address (bytes 16..17), which differs because our text
         * layout is not clang's. This pins rsrc1/rsrc2 and the code
         * properties, where the SGPR/VGPR block counts live. */
        char kd[80];
        snprintf(kd, sizeof(kd), "%s.kd", *n);
        uint64_t ka, kb;
        const unsigned char *da = symbol_bytes(img, img_size, kd, &ka);
        const unsigned char *db = symbol_bytes(ref, ref_size, kd, &kb);
        if (!da || !db || ka != 64 || kb != 64) {
            fprintf(stderr, "FAIL %s/%s: kernel descriptor not found\n", base, *n);
            return 1;
        }
        for (unsigned i = 0; i < 64; ++i) {
            if (i == 16 || i == 17) continue;   /* entry address */
            if (da[i] != db[i]) {
                fprintf(stderr, "FAIL %s/%s: descriptor byte %u: %02x != clang's %02x\n",
                        base, *n, i, da[i], db[i]);
                return 1;
            }
        }
    }
    free(img); free(src); free(ref);
    return 0;
}

static int check_errors(void) {
    unsigned char *img = NULL;
    size_t size = 0;
    struct amdoss_co_diag diag;

    /* The bad instruction is on source line 7. */
    const char *bad_insn =
        ".target gfx1151\n.kernel k\n  .vgprs 4\n  .sgprs 4\n\n  v_mov_b32_e32 v0, 0\n"
        "  v_bogus_op v0, v1\n  s_endpgm\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(bad_insn, &img, &size, &diag) < 0);
    CHECK(img == NULL && diag.line == 7 && strstr(diag.text, "v_bogus_op"));

    const char *bad_dir = ".target gfx1151\n.kernel k\n  .vgprs 4\n  .frobnicate 3\n  s_endpgm\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(bad_dir, &img, &size, &diag) < 0 && diag.line == 4);

    const char *no_target = ".kernel k\n  .vgprs 4\n  s_endpgm\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(no_target, &img, &size, &diag) < 0);
    const char *bad_target = ".target gfx900\n.kernel k\n  .vgprs 4\n  s_endpgm\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(bad_target, &img, &size, &diag) < 0);
    const char *unterminated = ".target gfx1151\n.kernel k\n  .vgprs 4\n  s_endpgm\n";
    CHECK(amdoss_co_assemble_source(unterminated, &img, &size, &diag) < 0);
    const char *no_vgprs = ".target gfx1151\n.kernel k\n  s_endpgm\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(no_vgprs, &img, &size, &diag) < 0);
    const char *dup = ".target gfx1151\n.kernel k\n  .vgprs 4\n  s_endpgm\n.end_kernel\n"
                      ".kernel k\n  .vgprs 4\n  s_endpgm\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(dup, &img, &size, &diag) < 0);
    const char *undefined_label = ".target gfx1151\n.kernel k\n  .vgprs 4\n  s_branch nowhere\n  s_endpgm\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(undefined_label, &img, &size, &diag) < 0 && diag.line == 4);
    const char *empty = ".target gfx1151\n.kernel k\n  .vgprs 4\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(empty, &img, &size, &diag) < 0);

    /* Registers past the declared allocation belong to another wave. */
    const char *vgpr_over = ".target gfx1151\n.kernel k\n  .vgprs 4\n  v_mov_b32 v1, 0\n"
                            "  global_load_b64 v[3:4], v1, s[0:1]\n  s_endpgm\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(vgpr_over, &img, &size, &diag) == -ERANGE);
    CHECK(img == NULL && size == 0);
    CHECK(diag.line == 5 && strstr(diag.message, "v4"));
    const char *sgpr_over = ".target gfx1151\n.kernel k\n  .vgprs 4\n  .sgprs 8\n"
                            "  s_mov_b32 s8, 0\n  s_endpgm\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(sgpr_over, &img, &size, &diag) == -ERANGE);
    CHECK(img == NULL && size == 0);
    const char *lds_over = ".target gfx1151\n.kernel k\n  .vgprs 4\n  .lds 65540\n  s_endpgm\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(lds_over, &img, &size, &diag) == -ERANGE);
    CHECK(img == NULL && size == 0);
    const char *wg_over = ".target gfx1151\n.kernel k\n  .vgprs 4\n  .max_workgroup_size 2048\n"
                          "  s_endpgm\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(wg_over, &img, &size, &diag) == -ERANGE);
    CHECK(img == NULL && size == 0);
    /* Special registers, labels and named fields are not numbered GPRs, and
     * the top register of an allocation is in range. */
    const char *in_range = ".target gfx1151\n.kernel k\n  .vgprs 4\n  .sgprs 8\n"
                           "  v_cmp_eq_u32 vcc_lo, s7, v3\n  s_cbranch_vccz .Ls9\n"
                           "  s_getreg_b32 s6, hwreg(HW_REG_HW_ID1)\n  v_mov_b32 v3, 0\n"
                           ".Ls9:\n  s_sendmsg sendmsg(MSG_DEALLOC_VGPRS)\n  s_endpgm\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(in_range, &img, &size, &diag) == 0);
    free(img);
    img = NULL;
    CHECK(amdoss_co_target_mach("gfx1151") == 0x4a && amdoss_co_target_mach("nope") < 0);
    CHECK(!strcmp(amdoss_co_target_name(0x41), "gfx1100") && !amdoss_co_target_name(0x99));

    /* A kernel whose body uses DPP instructions assembles and lands the
     * same words the assembler produced on their own. */
    const char *dpp = ".target gfx1151\n.kernel k\n  .vgprs 8\n  .sgprs 8\n"
                      "  v_mov_b32_dpp v0, v1 quad_perm:[1,0,0,0] row_mask:0xf bank_mask:0xf\n"
                      "  v_add_f32_dpp v2, v2, v3 quad_perm:[0,1,2,3] row_mask:0xa bank_mask:0x5\n"
                      "  s_endpgm\n.end_kernel\n";
    CHECK(amdoss_co_assemble_source(dpp, &img, &size, &diag) == 0);
    uint64_t klen;
    const unsigned char *code = symbol_bytes(img, size, "k", &klen);
    CHECK(code && klen == 20);   /* two DPP instructions plus s_endpgm */
    CHECK(rd32(code + 0) == 0x7E0002FAu && rd32(code + 4) == 0xFF000101u);
    CHECK(rd32(code + 8) == 0x060406FAu && rd32(code + 12) == 0xA500E402u);
    free(img);
    img = NULL;
    return 0;
}

/* Two kernels land on separate 256-byte boundaries with s_code_end between
 * them, never zero fill the loader could mistake for a descriptor. */
static int check_layout(void) {
    const char *src = ".target gfx1151\n.kernel a\n  .vgprs 4\n  s_endpgm\n.end_kernel\n"
                      ".kernel b\n  .vgprs 4\n  s_nop 0\n  s_endpgm\n.end_kernel\n";
    unsigned char *img = NULL;
    size_t size = 0;
    struct amdoss_co_diag diag;
    CHECK(amdoss_co_assemble_source(src, &img, &size, &diag) == 0);
    uint64_t la, lb;
    const unsigned char *a = symbol_bytes(img, size, "a", &la);
    const unsigned char *b = symbol_bytes(img, size, "b", &lb);
    CHECK(a && b && la == 4 && lb == 8);
    CHECK(((uintptr_t)(a - img)) % 256 == 0 && ((uintptr_t)(b - img)) % 256 == 0);
    for (const unsigned char *p = a + la; p < b; p += 4) CHECK(rd32(p) == 0xBF9F0000u);
    free(img);
    return 0;
}

static int check_gfx9_sgpr_granule(void) {
    /* Verify GFX9 reserves 6 extra SGPRs (FLAT_SCRATCH + XNACK_MASK + VCC) matching clang -mcpu=gfx942:
     *   .sgprs 26 -> (26+6+7)/8 - 1 = 3 (32 physical SGPRs)
     *   .sgprs 27 -> (27+6+7)/8 - 1 = 4 (40 physical SGPRs)
     *   .sgprs 30 -> (30+6+7)/8 - 1 = 4 (40 physical SGPRs)
     *   .sgprs 102 -> (102+6+7)/8 - 1 = 13 (112 physical SGPRs) */
    static const struct { unsigned sgprs; uint32_t want_blocks; } cases[] = {
        { 26u, 3u }, { 27u, 4u }, { 30u, 4u }, { 96u, 12u }, { 102u, 13u },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char src[256];
        snprintf(src, sizeof(src),
                 ".target gfx942\n.kernel k\n  .vgprs 14\n  .sgprs %u\n  .wave64\n  s_endpgm\n.end_kernel\n",
                 cases[i].sgprs);
        unsigned char *img = NULL; size_t size = 0; struct amdoss_co_diag d = { 0 };
        CHECK(amdoss_co_assemble_source(src, &img, &size, &d) == 0);
        size_t kd_len = 0;
        const unsigned char *kd = symbol_bytes(img, size, "k.kd", &kd_len);
        CHECK(kd && kd_len >= 64);
        uint32_t rsrc1 = rd32(kd + 48);
        uint32_t blocks = (rsrc1 >> 6) & 0xFu;
        CHECK(blocks == cases[i].want_blocks);
        free(img);
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: %s kernels-dir fixtures-dir\n", argv[0]); return 2; }
    static const char *const vadd[] = { "vadd", NULL }, *const pair[] = { "fill_a", "fill_b", NULL },
        *const local[] = { "local_sum", NULL }, *const grid2d[] = { "grid2d", NULL },
        *const scratch[] = { "scratch", NULL };
    int failures = 0;
    failures += check_kernel_file(argv[1], argv[2], "vadd", vadd);
    failures += check_kernel_file(argv[1], argv[2], "pair", pair);
    failures += check_kernel_file(argv[1], argv[2], "local", local);
    failures += check_kernel_file(argv[1], argv[2], "grid2d", grid2d);
    failures += check_kernel_file(argv[1], argv[2], "scratch", scratch);
    failures += check_errors();
    failures += check_layout();
    failures += check_gfx9_sgpr_granule();
    if (!failures) printf("PASS: in-repo toolchain reproduces clang's kernels and rejects bad source\n");
    return failures ? 1 : 0;
}
