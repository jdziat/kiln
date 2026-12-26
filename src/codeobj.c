/* SPDX-License-Identifier: MIT */
/* In-repo kernel toolchain, back half: assembled GFX11 code in, loadable
 * AMDHSA code object out. The layout matches what kiln_gpu_code_object_load
 * reads (descriptors in .rodata, ".kd" symbols in kernel order, msgpack
 * metadata in an NT_AMDGPU_METADATA note) and the descriptor words follow
 * what llvm-mc emits for gfx11 .amdhsa_kernel directives. */
#include <kiln/asm.h>
#include <kiln/codeobj.h>

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    ELF_HEADER_SIZE = 64, ELF_SECTION_SIZE = 64, ELF_SYMBOL_SIZE = 24,
    KD_SIZE = 64, KD_ALIGN = 64, TEXT_ALIGN = 256, CODE_TAIL = 64,
    MAX_KERNEL_NAME = 63, MAX_KERNELS = 1024, MAX_ARGS = 32,
    SHF_ALLOC = 2, SHF_EXEC = 4, SHT_PROGBITS = 1, SHT_SYMTAB = 2, SHT_STRTAB = 3,
    SHT_NOTE = 7, NT_AMDGPU_METADATA = 0x20, EM_AMDGPU = 0xe0, ET_DYN = 3,
    ELFOSABI_AMDGPU_HSA = 0x40, ELFABIVERSION_AMDGPU_HSA_V4 = 2
};

#define S_CODE_END 0xBF9F0000u
#define S_NOP_0    0xBF800000u

static const struct { const char *name; uint32_t mach; } targets[] = {
    { "gfx908",  0x30 }, { "gfx90a",  0x3f }, { "gfx942",  0x4c }, { "gfx950",  0x4f },
    { "gfx1100", 0x41 }, { "gfx1101", 0x46 }, { "gfx1102", 0x47 },
    { "gfx1103", 0x44 }, { "gfx1150", 0x43 }, { "gfx1151", 0x4a },
    { "gfx1200", 0x48 }, { "gfx1201", 0x4e },
};

static int mach_is_gfx9(uint32_t mach) {
    return mach == 0x30u || mach == 0x3fu || mach == 0x4cu || mach == 0x4fu;
}

static int mach_is_gfx12(uint32_t mach) {
    return mach == 0x48u || mach == 0x4eu;
}

static int mach_has_unified_vgprs(uint32_t mach) {
    return mach == 0x3fu || mach == 0x4cu || mach == 0x4fu;
}

int kiln_co_target_mach(const char *name) {
    if (!name) return -EINVAL;
    for (size_t i = 0; i < sizeof(targets) / sizeof(*targets); ++i)
        if (!strcmp(name, targets[i].name)) return (int)targets[i].mach;
    return -ENOTSUP;
}

const char *kiln_co_target_name(uint32_t mach) {
    for (size_t i = 0; i < sizeof(targets) / sizeof(*targets); ++i)
        if (targets[i].mach == mach) return targets[i].name;
    return NULL;
}

/* ---- growable byte buffer ---- */

struct bytes { unsigned char *p; size_t len, cap; int err; };

static void put(struct bytes *b, const void *data, size_t n) {
    if (b->err) return;
    if (b->len + n > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (cap < b->len + n) cap *= 2;
        unsigned char *grown = realloc(b->p, cap);
        if (!grown) { b->err = -ENOMEM; return; }
        b->p = grown; b->cap = cap;
    }
    if (n) memcpy(b->p + b->len, data, n);
    b->len += n;
}
static void put_le(struct bytes *b, uint64_t v, unsigned n) {
    unsigned char t[8];
    for (unsigned i = 0; i < n; ++i) t[i] = (unsigned char)(v >> (8 * i));
    put(b, t, n);
}
static void pad_to(struct bytes *b, size_t align) {
    static const unsigned char zeros[256];
    while (b->len % align && !b->err) put(b, zeros, align - b->len % align > 256 ? 256 : align - b->len % align);
}

/* Pad code with s_code_end words. The loader scans every PROGBITS section in
 * 64-byte strides for kernel descriptors and accepts an all-zero block as
 * one, so zero fill between kernels would show up as phantom kernels. */
static void pad_code_word(struct bytes *b, size_t align, uint32_t word) {
    while (b->len % align && !b->err) put_le(b, word, 4);
}

/* ---- MessagePack writer (the subset the metadata note uses) ---- */

static void mp_map(struct bytes *b, unsigned n) { put_le(b, 0x80u | n, 1); }
static void mp_array(struct bytes *b, unsigned n) {
    if (n < 16) put_le(b, 0x90u | n, 1);
    else put(b, (unsigned char[]){ 0xdc, (unsigned char)(n >> 8), (unsigned char)n }, 3);
}
static void mp_str(struct bytes *b, const char *s) {
    size_t n = strlen(s);
    if (n < 32) put_le(b, 0xa0u | n, 1); else { put_le(b, 0xd9, 1); put_le(b, n, 1); }
    put(b, s, n);
}
static void mp_uint(struct bytes *b, uint32_t v) {
    if (v < 128) put_le(b, v, 1);
    else if (v < 256) { put_le(b, 0xcc, 1); put_le(b, v, 1); }
    else if (v < 65536) { put_le(b, 0xcd, 1); put(b, (unsigned char[]){ (unsigned char)(v >> 8), (unsigned char)v }, 2); }
    else put(b, (unsigned char[]){ 0xce, (unsigned char)(v >> 24), (unsigned char)(v >> 16),
                                  (unsigned char)(v >> 8), (unsigned char)v }, 5);
}
static void mp_bool(struct bytes *b, int v) { put_le(b, v ? 0xc3 : 0xc2, 1); }

/* ---- diagnostics ---- */

static int co_fail(struct kiln_co_diag *diag, int err, unsigned line, const char *text,
                   const char *fmt, ...) {
    if (diag) {
        va_list ap;
        diag->line = line;
        snprintf(diag->text, sizeof(diag->text), "%s", text ? text : "");
        va_start(ap, fmt);
        vsnprintf(diag->message, sizeof(diag->message), fmt, ap);
        va_end(ap);
    }
    return err;
}

/* ---- kernel descriptor ---- */

static uint32_t kernarg_extent(const struct kiln_co_kernel *k) {
    uint32_t end = 0;
    for (uint32_t i = 0; i < k->arg_count; ++i)
        if (k->args[i].offset + k->args[i].size > end) end = k->args[i].offset + k->args[i].size;
    return k->kernarg_size > end ? k->kernarg_size : end;
}

static uint32_t user_sgpr_count(uint32_t flags) {
    uint32_t n = 2; /* kernarg segment pointer */
    if (flags & KILN_CO_DISPATCH_PTR) n += 2;
    if (flags & KILN_CO_QUEUE_PTR) n += 2;
    if (flags & KILN_CO_DISPATCH_ID) n += 2;
    return n;
}

static void put_descriptor(struct bytes *b, uint32_t mach, const struct kiln_co_kernel *k,
                           int64_t entry_delta) {
    int is_gfx9 = mach_is_gfx9(mach);
    int is_gfx12 = mach_is_gfx12(mach);
    int wave64 = is_gfx9 || ((k->flags & KILN_CO_WAVE64) != 0);
    uint32_t rsrc3 = 0;
    uint32_t vgpr_blocks = 0;
    if (is_gfx9) {
        if (mach_has_unified_vgprs(mach)) {
            uint32_t arch_aligned = (k->vgpr_count + 3u) & ~3u;
            if (arch_aligned < 4u) arch_aligned = 4u;
            uint32_t accum_offset = (arch_aligned / 4u) - 1u;
            rsrc3 = accum_offset & 0x3Fu;
            uint32_t total_vgprs = arch_aligned + k->accvgpr_count;
            vgpr_blocks = (total_vgprs + 7u) / 8u - 1u;
        } else {
            uint32_t vg = k->vgpr_count > k->accvgpr_count ? k->vgpr_count : k->accvgpr_count;
            vgpr_blocks = (vg + 3u) / 4u - 1u;
        }
    } else {
        uint32_t granule = wave64 ? 4 : 8;
        vgpr_blocks = (k->vgpr_count + granule - 1) / granule - 1;
    }
    /* SGPRs are always allocated in blocks of 8. On GFX9 (CDNA), hardware
     * reserves 6 extra SGPR slots for FLAT_SCRATCH (2) + XNACK_MASK (2) +
     * VCC (2) at the top of the wave's SGPR file (matches clang -mcpu=gfx942);
     * validate() caps sgpr_count at 102 so eff_sgprs <= 108 (sgpr_blocks <= 13).
     * On GFX12 (RDNA4), SGPR allocation is fixed in hardware and rsrc1[9:6]
     * must be 0 (matches llvm-mc -mcpu=gfx1200/gfx1201). */
    uint32_t eff_sgprs = k->sgpr_count;
    if (is_gfx9) eff_sgprs += 6u;
    uint32_t sgpr_blocks = is_gfx12 ? 0u : (eff_sgprs ? (eff_sgprs + 7u) / 8u - 1u : 0u);
    /* GFX942 default: FLOAT_DENORM=0xc0 (bits 19:12), DX10_CLAMP (21), IEEE_MODE (23) -> 0x00ac0000.
     * GFX11 default:  FLOAT_DENORM=0xc0, DX10_CLAMP, IEEE_MODE, WGP_MODE, MEM_ORDERED -> 0x60af0000.
     * GFX12 default:  FLOAT_DENORM=0xc0, MEM_ORDERED (29), FWD_PROGRESS (30), WGP_MODE (31) -> 0xe00c0000. */
    uint32_t rsrc1_base = is_gfx12 ? 0xe00c0000u : is_gfx9 ? 0x00ac0000u : 0x60af0000u;
    uint32_t rsrc1 = rsrc1_base | (vgpr_blocks & (is_gfx12 ? 0xFFu : 0x3Fu)) | ((sgpr_blocks & 0xFu) << 6);
    uint32_t rsrc2 = (user_sgpr_count(k->flags) << 1) | (k->private_segment_size ? 1u : 0u);
    if (k->flags & KILN_CO_WORKGROUP_ID_X) rsrc2 |= 1u << 7;
    if (k->flags & KILN_CO_WORKGROUP_ID_Y) rsrc2 |= 1u << 8;
    if (k->flags & KILN_CO_WORKGROUP_ID_Z) rsrc2 |= 1u << 9;
    rsrc2 |= (k->workitem_id_dims & 3u) << 11;
    uint16_t props = 1u << 3;   /* kernarg segment pointer */
    if (k->flags & KILN_CO_DISPATCH_PTR) props |= 1u << 1;
    if (k->flags & KILN_CO_QUEUE_PTR) props |= 1u << 2;
    if (k->flags & KILN_CO_DISPATCH_ID) props |= 1u << 4;
    if (!wave64) props |= 1u << 10;

    put_le(b, k->group_segment_size, 4);
    put_le(b, k->private_segment_size, 4);
    put_le(b, kernarg_extent(k), 4);
    put_le(b, 0, 4);
    put_le(b, (uint64_t)entry_delta, 8);
    for (int i = 0; i < 20; ++i) put_le(b, 0, 1);
    put_le(b, rsrc3, 4);        /* compute_pgm_rsrc3 (accum_offset on CDNA2/3) */
    put_le(b, rsrc1, 4);
    put_le(b, rsrc2, 4);
    put_le(b, props, 2);
    put_le(b, 0, 2);        /* no kernarg preload */
    put_le(b, 0, 4);
}

/* ---- metadata note ---- */

static void put_metadata(struct bytes *b, uint32_t mach, const char *target,
                         const struct kiln_co_kernel *kernels, uint32_t count) {
    int is_gfx9 = mach_is_gfx9(mach);
    mp_map(b, 3);
    mp_str(b, "amdhsa.kernels");
    mp_array(b, count);
    for (uint32_t i = 0; i < count; ++i) {
        const struct kiln_co_kernel *k = &kernels[i];
        char symbol[MAX_KERNEL_NAME + 4];
        snprintf(symbol, sizeof(symbol), "%s.kd", k->name);
        mp_map(b, is_gfx9 ? 12 : 11);
        if (is_gfx9) {
            mp_str(b, ".agpr_count"); mp_uint(b, k->accvgpr_count);
        }
        mp_str(b, ".args");
        mp_array(b, k->arg_count);
        for (uint32_t a = 0; a < k->arg_count; ++a) {
            const struct kiln_co_arg *arg = &k->args[a];
            int buffer = arg->kind == KILN_CO_ARG_GLOBAL_BUFFER;
            int local = arg->kind == KILN_CO_ARG_LOCAL_BUFFER;
            mp_map(b, buffer ? 5 : local ? 4 : 3);
            mp_str(b, ".offset"); mp_uint(b, arg->offset);
            mp_str(b, ".size"); mp_uint(b, arg->size);
            mp_str(b, ".value_kind");
            mp_str(b, buffer ? "global_buffer" : local ? "dynamic_shared_pointer" : "by_value");
            if (buffer || local) { mp_str(b, ".address_space"); mp_str(b, buffer ? "global" : "local"); }
            if (buffer) { mp_str(b, ".is_const"); mp_bool(b, arg->is_const); }
        }
        mp_str(b, ".group_segment_fixed_size"); mp_uint(b, k->group_segment_size);
        mp_str(b, ".kernarg_segment_align"); mp_uint(b, 8);
        mp_str(b, ".kernarg_segment_size"); mp_uint(b, kernarg_extent(k));
        mp_str(b, ".max_flat_workgroup_size");
        mp_uint(b, k->max_flat_workgroup_size ? k->max_flat_workgroup_size : 1024);
        mp_str(b, ".name"); mp_str(b, k->name);
        mp_str(b, ".private_segment_fixed_size"); mp_uint(b, k->private_segment_size);
        mp_str(b, ".sgpr_count"); mp_uint(b, k->sgpr_count);
        mp_str(b, ".symbol"); mp_str(b, symbol);
        mp_str(b, ".vgpr_count"); mp_uint(b, k->vgpr_count);
        mp_str(b, ".wavefront_size"); mp_uint(b, (is_gfx9 || (k->flags & KILN_CO_WAVE64)) ? 64 : 32);
    }
    mp_str(b, "amdhsa.target"); mp_str(b, target);
    mp_str(b, "amdhsa.version");
    mp_array(b, 2); mp_uint(b, 1); mp_uint(b, 2);
}

/* ---- validation ---- */

/* Highest VGPR and SGPR index the kernel's code names, or -1 for none. The
 * scan reads operand text: vN, sN, v[a:b], s[a:b] and true16 vN.l/vN.h. A
 * register name must start a word, so vcc_lo, labels such as .Ls1 and names
 * inside sendmsg()/hwreg() do not count. Returns the source line (1-based
 * within code) of the first VGPR use above vgpr_limit, or 0. */
static unsigned register_usage(const char *code, uint32_t vgpr_limit, uint32_t agpr_limit,
                               int *max_vgpr, int *max_agpr, int *max_sgpr) {
    unsigned line = 1, over_line = 0;
    *max_vgpr = *max_agpr = *max_sgpr = -1;
    for (const char *p = code; *p; ++p) {
        if (*p == '\n') { ++line; continue; }
        /* Skip the mnemonic: register names only appear after whitespace. */
        if (p == code || p[-1] == '\n') {
            while (*p && *p != '\n' && *p != ' ' && *p != '\t') ++p;
            if (!*p) break;
            if (*p == '\n') { ++line; continue; }
        }
        if ((*p != 'v' && *p != 'a' && *p != 's') ||
            (p > code && (isalnum((unsigned char)p[-1]) || p[-1] == '_' || p[-1] == '.')))
            continue;
        char kind = *p;
        const char *q = p + 1;
        long hi;
        char *end;
        if (*q == '[') {
            long lo = strtol(q + 1, &end, 10);
            if (end == q + 1 || *end != ':') continue;
            hi = strtol(end + 1, &end, 10);
            if (*end != ']' || hi < lo) continue;
        } else if (isdigit((unsigned char)*q)) {
            hi = strtol(q, &end, 10);
            if (isalpha((unsigned char)*end) || *end == '_') continue;
        } else {
            continue;
        }
        int *max = (kind == 'v') ? max_vgpr : (kind == 'a') ? max_agpr : max_sgpr;
        if (hi > *max) *max = (int)hi;
        if (kind == 'v' && (uint32_t)hi >= vgpr_limit && !over_line) over_line = line;
        if (kind == 'a' && (uint32_t)hi >= agpr_limit && !over_line) over_line = line;
        p = end;
    }
    return over_line;
}

static int validate(uint32_t mach, const struct kiln_co_kernel *k, struct kiln_co_diag *diag) {
    int is_gfx9 = mach_is_gfx9(mach);
    if (!k->name || !k->code) return co_fail(diag, -EINVAL, 0, "", "kernel needs a name and code");
    size_t n = strlen(k->name);
    if (!n || n > MAX_KERNEL_NAME)
        return co_fail(diag, -EINVAL, 0, k->name, "kernel name must be 1..%d characters", MAX_KERNEL_NAME);
    for (size_t i = 0; i < n; ++i)
        if (!isalnum((unsigned char)k->name[i]) && k->name[i] != '_')
            return co_fail(diag, -EINVAL, 0, k->name, "kernel name is not a C identifier");
    if (k->vgpr_count < 1 || k->vgpr_count > 256)
        return co_fail(diag, -ERANGE, 0, k->name, "vgpr_count must be 1..256");
    if (k->accvgpr_count > 256 || (k->accvgpr_count && !is_gfx9))
        return co_fail(diag, -ERANGE, 0, k->name, "accvgpr_count invalid for target");
    if (mach_has_unified_vgprs(mach) && ((k->vgpr_count + 3u) & ~3u) + k->accvgpr_count > 512u)
        return co_fail(diag, -ERANGE, 0, k->name, "unified VGPR+AccVGPR count exceeds 512");
    uint32_t sgpr_max = is_gfx9 ? 102u : 106u;
    if (k->sgpr_count > sgpr_max)
        return co_fail(diag, -ERANGE, 0, k->name, "sgpr_count must be at most %u", sgpr_max);
    if (k->group_segment_size > 65536)
        return co_fail(diag, -ERANGE, 0, k->name, "LDS size must be at most 65536 bytes");
    if (k->max_flat_workgroup_size > 1024)
        return co_fail(diag, -ERANGE, 0, k->name, "max workgroup size must be at most 1024");
    int max_vgpr, max_agpr, max_sgpr;
    unsigned over = register_usage(k->code, k->vgpr_count, k->accvgpr_count,
                                   &max_vgpr, &max_agpr, &max_sgpr);
    if (over) {
        unsigned line = over + (k->first_line ? k->first_line - 1 : 0);
        if (max_vgpr >= (int)k->vgpr_count)
            return co_fail(diag, -ERANGE, line, k->name,
                           "kernel %s uses v%d but declares %u VGPRs", k->name, max_vgpr, k->vgpr_count);
        return co_fail(diag, -ERANGE, line, k->name,
                       "kernel %s uses a%d but declares %u AccVGPRs", k->name, max_agpr, k->accvgpr_count);
    }
    if (max_agpr >= 0 && !k->accvgpr_count)
        return co_fail(diag, -ERANGE, k->first_line ? k->first_line - 1 : 0, k->name,
                       "kernel %s uses a%d but declares 0 AccVGPRs", k->name, max_agpr);
    if (k->sgpr_count && max_sgpr >= (int)k->sgpr_count)
        return co_fail(diag, -ERANGE, k->first_line ? k->first_line - 1 : 0, k->name,
                       "kernel %s uses s%d but declares %u SGPRs", k->name, max_sgpr, k->sgpr_count);
    if (k->arg_count > MAX_ARGS || (k->arg_count && !k->args))
        return co_fail(diag, -EINVAL, 0, k->name, "too many or missing kernel arguments");
    for (uint32_t i = 0; i < k->arg_count; ++i) {
        const struct kiln_co_arg *a = &k->args[i];
        if (a->kind < KILN_CO_ARG_BY_VALUE || a->kind > KILN_CO_ARG_LOCAL_BUFFER || !a->size)
            return co_fail(diag, -EINVAL, 0, k->name, "argument %u has a bad kind or size", i);
        /* Natural alignment: the size rounded up to a power of two, capped at 8. */
        uint32_t align = 1;
        while (align < a->size && align < 8) align <<= 1;
        if (a->offset % align)
            return co_fail(diag, -EINVAL, 0, k->name, "argument %u is misaligned", i);
    }
    return 0;
}

/* ---- ELF emission ---- */

int kiln_co_build(uint32_t mach, const struct kiln_co_kernel *kernels, uint32_t count,
                    unsigned char **out_image, size_t *out_size, struct kiln_co_diag *diag) {
    if (out_image) *out_image = NULL;
    if (out_size) *out_size = 0;
    if (diag) memset(diag, 0, sizeof(*diag));
    if (!kernels || !count || count > MAX_KERNELS || !out_image || !out_size) return -EINVAL;
    const char *target_name = kiln_co_target_name(mach);
    if (!target_name) return co_fail(diag, -ENOTSUP, 0, "", "unsupported target id 0x%x", mach);

    int r = 0;
    struct bytes text = { 0 }, rodata = { 0 }, note = { 0 }, symtab = { 0 }, strtab = { 0 };
    struct bytes elf = { 0 };
    uint64_t *code_off = calloc(count, sizeof(*code_off));
    uint64_t *code_len = calloc(count, sizeof(*code_len));
    if (!code_off || !code_len) { r = -ENOMEM; goto done; }

    enum kiln_isa isa = mach_is_gfx9(mach) ? KILN_ISA_GFX942
                      : mach_is_gfx12(mach) ? KILN_ISA_GFX12
                      : KILN_ISA_GFX11;
    uint32_t pad_word = mach_is_gfx9(mach) ? S_NOP_0 : S_CODE_END;

    /* Assemble each kernel into .text at a 256-byte boundary, followed by
     * non-zero padding (s_code_end on GFX11, s_nop 0 on GFX9) so instruction
     * prefetch never runs off the end. */
    for (uint32_t i = 0; i < count; ++i) {
        r = validate(mach, &kernels[i], diag);
        if (r) goto done;
        for (uint32_t j = 0; j < i; ++j)
            if (!strcmp(kernels[i].name, kernels[j].name)) {
                r = co_fail(diag, -EEXIST, 0, kernels[i].name, "duplicate kernel name");
                goto done;
            }
        size_t lines = 1;
        for (const char *p = kernels[i].code; *p; ++p) if (*p == '\n') ++lines;
        size_t cap = lines * 12;
        unsigned char *code = malloc(cap ? cap : 1);
        if (!code) { r = -ENOMEM; goto done; }
        struct kiln_asm_diag ad;
        int n = kiln_asm_assemble_diag_isa(isa, kernels[i].code, code, cap, &ad);
        if (n < 0) {
            unsigned line = ad.line ? ad.line + (kernels[i].first_line ? kernels[i].first_line - 1 : 0) : 0;
            r = co_fail(diag, n, line, ad.text, "kernel %s: %s", kernels[i].name, ad.message);
            free(code);
            goto done;
        }
        if (!n) {
            r = co_fail(diag, -EINVAL, 0, kernels[i].name, "kernel has no instructions");
            free(code);
            goto done;
        }
        pad_code_word(&text, TEXT_ALIGN, pad_word);
        code_off[i] = text.len;
        code_len[i] = (uint64_t)n;
        put(&text, code, (size_t)n);
        free(code);
        for (unsigned t = 0; t < CODE_TAIL / 4; ++t) put_le(&text, pad_word, 4);
        if (text.err) { r = text.err; goto done; }
    }
    pad_code_word(&text, TEXT_ALIGN, pad_word);

    /* File layout (virtual address == file offset for allocatable sections):
     * ELF header | .note | .rodata (descriptors) | .text | .symtab | .strtab |
     * .shstrtab | section headers. */
    put_metadata(&note, mach, target_name, kernels, count);
    struct bytes note_sec = { 0 };
    put_le(&note_sec, 7, 4);
    put_le(&note_sec, note.len, 4);
    put_le(&note_sec, NT_AMDGPU_METADATA, 4);
    put(&note_sec, "AMDGPU\0\0", 8);
    put(&note_sec, note.p, note.len);
    pad_to(&note_sec, 4);
    if (note_sec.err) { r = note_sec.err; free(note_sec.p); goto done; }

    size_t note_off = 0x100;
    size_t rodata_off = (note_off + note_sec.len + KD_ALIGN - 1) / KD_ALIGN * KD_ALIGN;
    size_t rodata_size = (size_t)count * KD_SIZE;
    size_t text_off = (rodata_off + rodata_size + TEXT_ALIGN - 1) / TEXT_ALIGN * TEXT_ALIGN;

    put(&strtab, "", 1);
    put(&symtab, (unsigned char[ELF_SYMBOL_SIZE]){ 0 }, ELF_SYMBOL_SIZE);
    for (uint32_t i = 0; i < count; ++i) {
        const struct kiln_co_kernel *k = &kernels[i];
        uint64_t kd_addr = rodata_off + (uint64_t)i * KD_SIZE;
        uint64_t entry = text_off + code_off[i];
        put_descriptor(&rodata, mach, k, (int64_t)entry - (int64_t)kd_addr);

        char kd_name[MAX_KERNEL_NAME + 4];
        snprintf(kd_name, sizeof(kd_name), "%s.kd", k->name);
        for (int pass = 0; pass < 2; ++pass) {
            uint32_t name_off = (uint32_t)strtab.len;
            put(&strtab, pass ? kd_name : k->name, strlen(pass ? kd_name : k->name) + 1);
            put_le(&symtab, name_off, 4);
            put_le(&symtab, pass ? 0x11 : 0x12, 1);   /* GLOBAL OBJECT / FUNC */
            put_le(&symtab, 3, 1);                    /* STV_PROTECTED */
            put_le(&symtab, pass ? 2 : 3, 2);         /* .rodata / .text */
            put_le(&symtab, pass ? kd_addr : entry, 8);
            put_le(&symtab, pass ? KD_SIZE : code_len[i], 8);
        }
    }
    static const char shstr_names[] =
        "\0.note\0.rodata\0.text\0.symtab\0.strtab\0.shstrtab";
    enum { N_NOTE = 1, N_RODATA = 7, N_TEXT = 15, N_SYMTAB = 21, N_STRTAB = 29, N_SHSTR = 37 };
    struct bytes shstr = { 0 };
    put(&shstr, shstr_names, sizeof(shstr_names));

    size_t symtab_off = (text_off + text.len + 7) / 8 * 8;
    size_t strtab_off = symtab_off + symtab.len;
    size_t shstr_off = strtab_off + strtab.len;
    size_t shdr_off = (shstr_off + shstr.len + 7) / 8 * 8;

    put(&elf, "\x7f" "ELF\x02\x01\x01", 7);
    put_le(&elf, ELFOSABI_AMDGPU_HSA, 1);
    put_le(&elf, ELFABIVERSION_AMDGPU_HSA_V4, 1);
    for (int i = 0; i < 7; ++i) put_le(&elf, 0, 1);
    put_le(&elf, ET_DYN, 2);
    put_le(&elf, EM_AMDGPU, 2);
    put_le(&elf, 1, 4);
    put_le(&elf, 0, 8);                 /* entry */
    put_le(&elf, 0, 8);                 /* phoff: no program headers */
    put_le(&elf, shdr_off, 8);
    uint32_t e_flags = mach_is_gfx9(mach) ? (mach | 0x500u) : mach;
    put_le(&elf, e_flags, 4);
    put_le(&elf, ELF_HEADER_SIZE, 2);
    put_le(&elf, 0, 2); put_le(&elf, 0, 2);
    put_le(&elf, ELF_SECTION_SIZE, 2);
    put_le(&elf, 7, 2);
    put_le(&elf, 6, 2);                 /* .shstrtab index */
    while (elf.len < note_off) put_le(&elf, 0, 1);
    put(&elf, note_sec.p, note_sec.len);
    while (elf.len < rodata_off) put_le(&elf, 0, 1);
    put(&elf, rodata.p, rodata.len);
    while (elf.len < text_off) put_le(&elf, 0, 1);
    put(&elf, text.p, text.len);
    while (elf.len < symtab_off) put_le(&elf, 0, 1);
    put(&elf, symtab.p, symtab.len);
    put(&elf, strtab.p, strtab.len);
    put(&elf, shstr.p, shstr.len);
    while (elf.len < shdr_off) put_le(&elf, 0, 1);

    struct sh { uint32_t name, type; uint64_t flags, addr, off, size; uint32_t link, info; uint64_t align, entsize; };
    const struct sh headers[7] = {
        { 0 },
        { N_NOTE, SHT_NOTE, 0, 0, note_off, note_sec.len, 0, 0, 4, 0 },
        { N_RODATA, SHT_PROGBITS, SHF_ALLOC, rodata_off, rodata_off, rodata_size, 0, 0, KD_ALIGN, 0 },
        { N_TEXT, SHT_PROGBITS, SHF_ALLOC | SHF_EXEC, text_off, text_off, text.len, 0, 0, TEXT_ALIGN, 0 },
        { N_SYMTAB, SHT_SYMTAB, 0, 0, symtab_off, symtab.len, 5, 1, 8, ELF_SYMBOL_SIZE },
        { N_STRTAB, SHT_STRTAB, 0, 0, strtab_off, strtab.len, 0, 0, 1, 0 },
        { N_SHSTR, SHT_STRTAB, 0, 0, shstr_off, shstr.len, 0, 0, 1, 0 },
    };
    for (int i = 0; i < 7; ++i) {
        put_le(&elf, headers[i].name, 4); put_le(&elf, headers[i].type, 4);
        put_le(&elf, headers[i].flags, 8); put_le(&elf, headers[i].addr, 8);
        put_le(&elf, headers[i].off, 8); put_le(&elf, headers[i].size, 8);
        put_le(&elf, headers[i].link, 4); put_le(&elf, headers[i].info, 4);
        put_le(&elf, headers[i].align, 8); put_le(&elf, headers[i].entsize, 8);
    }
    free(note_sec.p);
    free(shstr.p);
    if (text.err || rodata.err || note.err || symtab.err || strtab.err || elf.err) {
        r = -ENOMEM;
        free(elf.p);
        goto done;
    }
    *out_image = elf.p;
    *out_size = elf.len;
    r = 0;
done:
    free(text.p); free(rodata.p); free(note.p); free(symtab.p); free(strtab.p);
    free(code_off); free(code_len);
    return r;
}

/* ---- kernel source parser ---- */

struct parsed_kernel {
    struct kiln_co_kernel k;
    struct kiln_co_arg args[MAX_ARGS];
    char name[MAX_KERNEL_NAME + 1];
    char *code;
};

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') ++s;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) s[--n] = 0;
    return s;
}

static int parse_u32(const char *s, uint32_t *out) {
    char *end;
    errno = 0;
    unsigned long long v = strtoull(s, &end, 0);
    if (errno || end == s || *end || v > 0xffffffffull) return -EINVAL;
    *out = (uint32_t)v;
    return 0;
}

/* A line is a directive when its first word starts with '.' and is not a
 * label (labels end in ':'). */
static int is_directive(const char *line) {
    if (*line != '.') return 0;
    size_t n = strcspn(line, " \t");
    return line[n ? n - 1 : 0] != ':';
}

static int apply_directive(struct parsed_kernel *pk, char *line, unsigned lineno,
                           struct kiln_co_diag *diag) {
    struct kiln_co_kernel *k = &pk->k;
    char *word = strtok(line, " \t");
    char *a1 = strtok(NULL, " \t"), *a2 = strtok(NULL, " \t"), *a3 = strtok(NULL, " \t");
    char *a4 = strtok(NULL, " \t");
    uint32_t v = 0;
    if (!strcmp(word, ".wave32")) { k->flags &= ~KILN_CO_WAVE64; return 0; }
    if (!strcmp(word, ".wave64")) { k->flags |= KILN_CO_WAVE64; return 0; }
    if (!strcmp(word, ".dispatch_ptr")) { k->flags |= KILN_CO_DISPATCH_PTR; return 0; }
    if (!strcmp(word, ".queue_ptr")) { k->flags |= KILN_CO_QUEUE_PTR; return 0; }
    if (!strcmp(word, ".dispatch_id")) { k->flags |= KILN_CO_DISPATCH_ID; return 0; }
    if (!strcmp(word, ".workgroup_id")) {
        if (!a1 || a4) return co_fail(diag, -EINVAL, lineno, word, ".workgroup_id takes one to three of x, y, z");
        for (char *d = a1; d; d = (d == a1) ? a2 : (d == a2) ? a3 : NULL) {
            uint32_t bit;
            if (!strcmp(d, "x")) bit = KILN_CO_WORKGROUP_ID_X;
            else if (!strcmp(d, "y")) bit = KILN_CO_WORKGROUP_ID_Y;
            else if (!strcmp(d, "z")) bit = KILN_CO_WORKGROUP_ID_Z;
            else return co_fail(diag, -EINVAL, lineno, d, "unknown workgroup id dimension");
            if (k->flags & bit) return co_fail(diag, -EINVAL, lineno, d, "workgroup id dimension repeated");
            k->flags |= bit;
        }
        return 0;
    }
    struct { const char *name; uint32_t *field; } numeric[] = {
        { ".workitem_id_dims", &k->workitem_id_dims }, { ".vgprs", &k->vgpr_count },
        { ".accvgprs", &k->accvgpr_count }, { ".sgprs", &k->sgpr_count },
        { ".lds", &k->group_segment_size },
        { ".scratch", &k->private_segment_size }, { ".kernarg_size", &k->kernarg_size },
        { ".max_workgroup_size", &k->max_flat_workgroup_size },
    };
    for (size_t i = 0; i < sizeof(numeric) / sizeof(*numeric); ++i) {
        if (strcmp(word, numeric[i].name)) continue;
        if (!a1 || a2 || parse_u32(a1, &v))
            return co_fail(diag, -EINVAL, lineno, word, "%s needs one number", word);
        *numeric[i].field = v;
        return 0;
    }
    if (!strcmp(word, ".arg")) {
        /* .arg KIND OFFSET SIZE [const] */
        struct kiln_co_arg *arg;
        uint32_t off, size;
        if (!a1 || !a2 || !a3 || parse_u32(a2, &off) || parse_u32(a3, &size) ||
            (a4 && strcmp(a4, "const")))
            return co_fail(diag, -EINVAL, lineno, word, ".arg needs KIND OFFSET SIZE [const]");
        if (k->arg_count >= MAX_ARGS) return co_fail(diag, -E2BIG, lineno, word, "too many arguments");
        arg = &pk->args[k->arg_count];
        memset(arg, 0, sizeof(*arg));
        if (!strcmp(a1, "global_buffer")) arg->kind = KILN_CO_ARG_GLOBAL_BUFFER;
        else if (!strcmp(a1, "by_value")) arg->kind = KILN_CO_ARG_BY_VALUE;
        else if (!strcmp(a1, "local_buffer")) arg->kind = KILN_CO_ARG_LOCAL_BUFFER;
        else return co_fail(diag, -EINVAL, lineno, a1, "unknown argument kind");
        arg->offset = off; arg->size = size; arg->is_const = a4 != NULL;
        ++k->arg_count;
        return 0;
    }
    return co_fail(diag, -EINVAL, lineno, word, "unknown directive");
}

int kiln_co_assemble_source(const char *source, unsigned char **out_image, size_t *out_size,
                              struct kiln_co_diag *diag) {
    if (out_image) *out_image = NULL;
    if (out_size) *out_size = 0;
    if (diag) memset(diag, 0, sizeof(*diag));
    if (!source || !out_image || !out_size) return -EINVAL;

    char *copy = strdup(source);
    struct parsed_kernel *parsed = calloc(MAX_KERNELS, sizeof(*parsed));
    struct kiln_co_kernel *kernels = calloc(MAX_KERNELS, sizeof(*kernels));
    if (!copy || !parsed || !kernels) { free(copy); free(parsed); free(kernels); return -ENOMEM; }

    int r = 0;
    int mach = -1;
    uint32_t count = 0;
    struct parsed_kernel *cur = NULL;
    size_t body_cap = 0, body_len = 0;
    unsigned lineno = 0;
    char *save = NULL;
    for (char *line = copy; line; line = save) {
        char *nl = strchr(line, '\n');
        if (nl) { *nl = 0; save = nl + 1; } else save = NULL;
        ++lineno;
        char *semi = strchr(line, ';');
        if (semi) *semi = 0;
        char *s = trim(line);
        char original[96];
        snprintf(original, sizeof(original), "%s", s);

        if (cur && !*s) { /* keep blank lines so diagnostics report source lines */
        } else if (!*s) {
            continue;
        }
        if (!cur) {
            if (!strncmp(s, ".target", 7) && (s[7] == ' ' || s[7] == '\t')) {
                mach = kiln_co_target_mach(trim(s + 7));
                if (mach < 0) { r = co_fail(diag, mach, lineno, original, "unknown target"); goto done; }
            } else if (!strncmp(s, ".kernel", 7) && (s[7] == ' ' || s[7] == '\t')) {
                if (count >= MAX_KERNELS) { r = co_fail(diag, -E2BIG, lineno, original, "too many kernels"); goto done; }
                cur = &parsed[count];
                snprintf(cur->name, sizeof(cur->name), "%s", trim(s + 7));
                cur->k.name = cur->name;
                cur->k.args = cur->args;
                cur->k.first_line = lineno + 1;
                cur->k.flags = 0;
                cur->code = NULL;
                body_cap = body_len = 0;
            } else {
                r = co_fail(diag, -EINVAL, lineno, original, "expected .target or .kernel");
                goto done;
            }
            continue;
        }
        if (!strcmp(s, ".end_kernel")) {
            cur->k.code = cur->code ? cur->code : "";
            kernels[count] = cur->k;
            ++count;
            cur = NULL;
            continue;
        }
        size_t need = body_len + strlen(s) + 2;
        if (need > body_cap) {
            size_t cap = body_cap ? body_cap * 2 : 256;
            while (cap < need) cap *= 2;
            char *grown = realloc(cur->code, cap);
            if (!grown) { r = -ENOMEM; goto done; }
            cur->code = grown; body_cap = cap;
        }
        if (is_directive(s) && strcmp(s, ".text")) {
            r = apply_directive(cur, s, lineno, diag);
            if (r) {
                if (diag) snprintf(diag->text, sizeof(diag->text), "%s", original);
                goto done;
            }
            cur->code[body_len++] = '\n';   /* keep line numbering */
        } else {
            size_t n = strlen(s);
            memcpy(cur->code + body_len, s, n);
            body_len += n;
            cur->code[body_len++] = '\n';
        }
        cur->code[body_len] = 0;
    }
    if (cur) { r = co_fail(diag, -EINVAL, lineno, cur->name, "missing .end_kernel"); goto done; }
    if (mach < 0) { r = co_fail(diag, -EINVAL, 0, "", "missing .target"); goto done; }
    if (!count) { r = co_fail(diag, -EINVAL, 0, "", "no kernels"); goto done; }
    r = kiln_co_build((uint32_t)mach, kernels, count, out_image, out_size, diag);
done:
    for (uint32_t i = 0; i < MAX_KERNELS; ++i) free(parsed[i].code);
    free(copy); free(parsed); free(kernels);
    return r;
}

