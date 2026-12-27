/* SPDX-License-Identifier: MIT */
/* Cleanroom NVIDIA CUBIN ELF64 (EM_CUDA = 0xBE) parser and zero-libcuda
 * PTX -> CUBIN JIT bridge (via dlopen("libnvidia-ptxjitcompiler.so.1") with
 * optional ptxas fallback). Pure ISO C11, zero CUDA Toolkit build deps. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <kiln/nv.h>

#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* Standard ELF64 constants (self-contained, zero <elf.h> assumption) */
enum {
    NV_ELF_MAGIC0 = 0x7F,
    NV_ELF_CLASS64 = 2,
    NV_ELF_DATA2LSB = 1,
    NV_EM_CUDA = 0xBE,
    NV_SHT_PROGBITS = 1,
    NV_SHT_SYMTAB = 2,
    NV_SHT_STRTAB = 3,
    NV_SHT_RELA = 4,
    NV_SHT_NOBITS = 8,
    NV_SHT_REL = 9,
    NV_SHF_ALLOC = 0x2,

    /* .nv.info EIATTR codes */
    NV_EIFMT_NVAL = 0x01,
    NV_EIFMT_BVAL = 0x02,
    NV_EIFMT_HVAL = 0x03,
    NV_EIFMT_SVAL = 0x04,

    NV_EIATTR_PARAM_CBANK = 0x0A,
    NV_EIATTR_MIN_STACK_SIZE = 0x12,
    NV_EIATTR_KPARAM_INFO = 0x17,
    NV_EIATTR_MAX_THREADS = 0x1D,
    NV_EIATTR_REGCOUNT = 0x2F,

    /* R_CUDA_* relocation types */
    NV_R_CUDA_64 = 2,
    NV_R_CUDA_ABS32_LO_20 = 0x38,
    NV_R_CUDA_ABS32_HI_20 = 0x39
};

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void wr64(uint8_t *p, uint64_t v) {
    wr32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    wr32(p + 4, (uint32_t)(v >> 32));
}

static size_t align_up_sz(size_t v, size_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

/* Return a strictly NUL-terminated string within [tab, tab + tab_sz), or NULL
 * if off is out of bounds or no NUL terminator exists before tab_sz. */
static const char *bounded_strtab_get(const char *tab, size_t tab_sz, uint32_t off) {
    if (!tab || (size_t)off >= tab_sz) return NULL;
    size_t max_len = tab_sz - (size_t)off;
    if (memchr(tab + off, '\0', max_len) == NULL) return NULL;
    return tab + off;
}

int kiln_nv_is_cubin(const void *data, size_t size) {
    if (!data || size < 64u) return 0;
    const uint8_t *b = (const uint8_t *)data;
    if (b[0] != NV_ELF_MAGIC0 || b[1] != 'E' || b[2] != 'L' || b[3] != 'F') return 0;
    if (b[4] != NV_ELF_CLASS64 || b[5] != NV_ELF_DATA2LSB) return 0;
    return rd16(b + 18) == NV_EM_CUDA;
}

int kiln_nv_is_ptx(const void *data, size_t size) {
    if (!data || size < 8u) return 0;
    const char *s = (const char *)data;
    size_t i = 0;
    while (i < size) {
        while (i < size && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
        if (i + 1u < size && s[i] == '/' && s[i + 1u] == '/') {
            while (i < size && s[i] != '\n') ++i;
            continue;
        }
        if (i + 1u < size && s[i] == '/' && s[i + 1u] == '*') {
            i += 2u;
            while (i + 1u < size && !(s[i] == '*' && s[i + 1u] == '/')) ++i;
            if (i + 1u < size) i += 2u;
            continue;
        }
        break;
    }
    return (size - i >= 8u && memcmp(s + i, ".version", 8u) == 0);
}

struct elf_shdr {
    uint32_t name_off;
    uint32_t type;
    uint64_t flags;
    uint64_t addr;
    uint64_t offset;
    uint64_t size;
    uint32_t link;
    uint32_t info;
    uint64_t addralign;
    uint64_t entsize;
    const char *name;
    uint64_t flat_off; /* offset in laid-out flat GPU image */
    int in_image;
};

static int find_or_add_kernel(struct kiln_nv_cubin *out, const char *name,
                              uint32_t *cap) {
    for (uint32_t i = 0; i < out->kernel_count; ++i) {
        if (strcmp(out->kernels[i].name, name) == 0) return (int)i;
    }
    if (out->kernel_count >= KILN_NV_MAX_KERNELS) return -ENOSPC;
    if (out->kernel_count >= *cap) {
        uint32_t ncap = *cap ? *cap * 2u : 8u;
        struct kiln_nv_cubin_kernel *nk = realloc(out->kernels, ncap * sizeof(*nk));
        if (!nk) return -ENOMEM;
        out->kernels = nk;
        *cap = ncap;
    }
    uint32_t idx = out->kernel_count++;
    struct kiln_nv_cubin_kernel *k = &out->kernels[idx];
    memset(k, 0, sizeof(*k));
    snprintf(k->name, sizeof(k->name), "%s", name);
    k->local_mem_bytes = 0x240u;
    k->cbuf0_param_offset = 0x160u;
    return (int)idx;
}

static void parse_nv_info_section(const uint8_t *sec, size_t sec_sz,
                                  const char *sec_name,
                                  struct kiln_nv_cubin *out,
                                  uint32_t *kcap,
                                  const uint8_t *symtab, size_t symtab_sz,
                                  const char *strtab, size_t strtab_sz) {
    const char *kname = NULL;
    if (strncmp(sec_name, ".nv.info.", 9) == 0) kname = sec_name + 9;
    int target_k = -1;
    if (kname && kname[0] != '\0') {
        target_k = find_or_add_kernel(out, kname, kcap);
    }

    size_t off = 0;
    while (off + 4u <= sec_sz) {
        uint8_t fmt = sec[off];
        uint8_t attr = sec[off + 1u];
        uint16_t val_or_sz = rd16(sec + off + 2u);
        size_t payload_sz = (fmt == NV_EIFMT_SVAL) ? (size_t)val_or_sz : 0u;
        if (off + 4u + payload_sz > sec_sz) break;
        const uint8_t *p = sec + off + 4u;

        if (fmt == NV_EIFMT_SVAL) {
            if (target_k >= 0 && attr == NV_EIATTR_PARAM_CBANK && payload_sz >= 8u) {
                struct kiln_nv_cubin_kernel *k = &out->kernels[target_k];
                k->cbuf0_param_offset = rd16(p + 4);
                k->cbuf0_param_size = rd16(p + 6);
            } else if (target_k >= 0 && attr == NV_EIATTR_KPARAM_INFO && payload_sz >= 12u) {
                struct kiln_nv_cubin_kernel *k = &out->kernels[target_k];
                if (k->arg_count < KILN_NV_MAX_ARGS) {
                    uint16_t ord = rd16(p + 4);
                    uint16_t aoff = rd16(p + 6);
                    uint32_t packed = rd32(p + 8);
                    uint32_t asz = (packed >> 18) & 0x3FFFu;
                    struct kiln_nv_cubin_arg *a = &k->args[k->arg_count++];
                    a->ordinal = ord;
                    a->offset = aoff;
                    a->size = asz;
                }
            } else if (target_k >= 0 && attr == NV_EIATTR_MAX_THREADS && payload_sz >= 12u) {
                struct kiln_nv_cubin_kernel *k = &out->kernels[target_k];
                uint32_t mx = rd32(p) * rd32(p + 4) * rd32(p + 8);
                if (mx > 0u) k->max_threads = mx;
            } else if (attr == NV_EIATTR_REGCOUNT && payload_sz >= 8u) {
                uint32_t sym_idx = rd32(p);
                uint32_t regs = rd32(p + 4);
                if (symtab && strtab && (size_t)sym_idx < symtab_sz / 24u) {
                    uint32_t st_name = rd32(symtab + (size_t)sym_idx * 24u);
                    const char *sym_name = bounded_strtab_get(strtab, strtab_sz, st_name);
                    if (sym_name && sym_name[0] != '\0') {
                        int ki = find_or_add_kernel(out, sym_name, kcap);
                        if (ki >= 0) out->kernels[ki].reg_count = regs;
                    }
                } else if (target_k >= 0) {
                    out->kernels[target_k].reg_count = regs;
                }
            } else if (attr == NV_EIATTR_MIN_STACK_SIZE && payload_sz >= 8u) {
                uint32_t sym_idx = rd32(p);
                uint32_t stack = rd32(p + 4);
                if (symtab && strtab && (size_t)sym_idx < symtab_sz / 24u) {
                    uint32_t st_name = rd32(symtab + (size_t)sym_idx * 24u);
                    const char *sym_name = bounded_strtab_get(strtab, strtab_sz, st_name);
                    if (sym_name && sym_name[0] != '\0') {
                        int ki = find_or_add_kernel(out, sym_name, kcap);
                        if (ki >= 0) out->kernels[ki].local_mem_bytes = stack + 0x240u;
                    }
                } else if (target_k >= 0) {
                    out->kernels[target_k].local_mem_bytes = stack + 0x240u;
                }
            }
        }
        off += 4u + payload_sz;
    }
}

int kiln_nv_cubin_parse(const void *cubin, size_t size,
                        struct kiln_nv_cubin *out) {
    if (!cubin || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    if (!kiln_nv_is_cubin(cubin, size)) return -ENOEXEC;

    const uint8_t *b = (const uint8_t *)cubin;
    uint32_t e_flags = rd32(b + 48);
    uint64_t e_shoff = rd64(b + 40);
    uint16_t e_shentsize = rd16(b + 58);
    uint16_t e_shnum = rd16(b + 60);
    uint16_t e_shstrndx = rd16(b + 62);

    out->sm_arch = e_flags & 0xFFu;
    if (e_shentsize < 64u || e_shnum == 0u || e_shstrndx >= e_shnum) return -ENOEXEC;
    if (e_shoff > size || (size_t)e_shnum * (size_t)e_shentsize > size - e_shoff) return -ENOEXEC;

    struct elf_shdr *sh = calloc(e_shnum, sizeof(*sh));
    if (!sh) return -ENOMEM;

    for (uint16_t i = 0; i < e_shnum; ++i) {
        const uint8_t *s = b + e_shoff + (size_t)i * e_shentsize;
        sh[i].name_off = rd32(s + 0);
        sh[i].type = rd32(s + 4);
        sh[i].flags = rd64(s + 8);
        sh[i].addr = rd64(s + 16);
        sh[i].offset = rd64(s + 24);
        sh[i].size = rd64(s + 32);
        sh[i].link = rd32(s + 40);
        sh[i].info = rd32(s + 44);
        sh[i].addralign = rd64(s + 48);
        sh[i].entsize = rd64(s + 56);
        if (sh[i].type != NV_SHT_NOBITS && (sh[i].offset > size || sh[i].size > size - sh[i].offset)) {
            free(sh);
            return -ENOEXEC;
        }
    }

    if (sh[e_shstrndx].type == NV_SHT_NOBITS ||
        sh[e_shstrndx].offset > size ||
        sh[e_shstrndx].size > size - sh[e_shstrndx].offset) {
        free(sh);
        return -ENOEXEC;
    }

    const char *shstr = (const char *)(b + sh[e_shstrndx].offset);
    size_t shstr_sz = (size_t)sh[e_shstrndx].size;
    const uint8_t *symtab = NULL;
    size_t symtab_sz = 0;
    const char *strtab = NULL;
    size_t strtab_sz = 0;

    for (uint16_t i = 0; i < e_shnum; ++i) {
        const char *sname = bounded_strtab_get(shstr, shstr_sz, sh[i].name_off);
        sh[i].name = sname ? sname : "";
        if (sh[i].type == NV_SHT_SYMTAB) {
            symtab = b + sh[i].offset;
            symtab_sz = (size_t)sh[i].size;
            if (sh[i].link < e_shnum && sh[sh[i].link].type == NV_SHT_STRTAB) {
                strtab = (const char *)(b + sh[sh[i].link].offset);
                strtab_sz = (size_t)sh[sh[i].link].size;
            }
        }
    }

    /* Lay out all loadable sections (.text.*, .nv.constant*, etc.) into one
     * flat 128-byte-aligned image + 4 KiB zero tail for instruction prefetch. */
    size_t flat_cursor = 0;
    for (uint16_t i = 0; i < e_shnum; ++i) {
        int is_text = (strncmp(sh[i].name, ".text.", 6) == 0);
        int is_cbuf = (strncmp(sh[i].name, ".nv.constant", 12) == 0);
        if ((sh[i].flags & NV_SHF_ALLOC) || is_text || is_cbuf) {
            if (strncmp(sh[i].name, ".nv.shared.", 11) == 0) continue;
            if (sh[i].type == NV_SHT_NOBITS && !is_cbuf) continue;
            size_t align = sh[i].addralign > 128u ? (size_t)sh[i].addralign : 128u;
            if ((align & (align - 1u)) != 0u) align = 128u;
            flat_cursor = align_up_sz(flat_cursor, align);
            sh[i].flat_off = flat_cursor;
            sh[i].in_image = 1;
            flat_cursor += (size_t)sh[i].size;
        }
    }

    size_t total_img = align_up_sz(flat_cursor, 4096u) + 4096u;
    out->image = calloc(1, total_img);
    if (!out->image) {
        free(sh);
        return -ENOMEM;
    }
    out->image_size = total_img;

    uint32_t kcap = 0;
    for (uint16_t i = 0; i < e_shnum; ++i) {
        if (sh[i].in_image && sh[i].type != NV_SHT_NOBITS && sh[i].size > 0u) {
            memcpy(out->image + sh[i].flat_off, b + sh[i].offset, (size_t)sh[i].size);
        }
        if (strncmp(sh[i].name, ".text.", 6) == 0 && sh[i].name[6] != '\0') {
            int ki = find_or_add_kernel(out, sh[i].name + 6, &kcap);
            if (ki < 0) { kiln_nv_cubin_free(out); free(sh); return ki; }
            out->kernels[ki].text_offset = sh[i].flat_off;
            out->kernels[ki].text_size = (uint32_t)sh[i].size;
            /* NVIDIA CUBINs encode regcount in sh_info[31:24] when > 0 */
            uint32_t hdr_regs = (sh[i].info >> 24) & 0xFFu;
            if (hdr_regs > 0u && out->kernels[ki].reg_count == 0u) {
                out->kernels[ki].reg_count = hdr_regs;
            }
        }
    }

    /* Attach .nv.shared.<name>, .nv.constant<N>[.<name>], and .nv.info* metadata */
    for (uint16_t i = 0; i < e_shnum; ++i) {
        if (strncmp(sh[i].name, ".nv.shared.", 11) == 0) {
            int ki = find_or_add_kernel(out, sh[i].name + 11, &kcap);
            if (ki >= 0) out->kernels[ki].shared_mem_bytes = (uint32_t)sh[i].size;
        } else if (strncmp(sh[i].name, ".nv.constant", 12) == 0 && isdigit((unsigned char)sh[i].name[12])) {
            char *endp = NULL;
            unsigned long bank = strtoul(sh[i].name + 12, &endp, 10);
            if (bank < KILN_NV_MAX_CONSTBUFS) {
                if (endp && *endp == '.' && endp[1] != '\0') {
                    int ki = find_or_add_kernel(out, endp + 1, &kcap);
                    if (ki >= 0) {
                        out->kernels[ki].cbuf_offset[bank] = sh[i].flat_off;
                        out->kernels[ki].cbuf_size[bank] = (uint32_t)sh[i].size;
                        if (bank + 1u > out->kernels[ki].cbuf_count)
                            out->kernels[ki].cbuf_count = (uint32_t)(bank + 1u);
                    }
                } else {
                    for (uint32_t k = 0; k < out->kernel_count; ++k) {
                        out->kernels[k].cbuf_offset[bank] = sh[i].flat_off;
                        out->kernels[k].cbuf_size[bank] = (uint32_t)sh[i].size;
                        if (bank + 1u > out->kernels[k].cbuf_count)
                            out->kernels[k].cbuf_count = (uint32_t)(bank + 1u);
                    }
                }
            }
        } else if (strncmp(sh[i].name, ".nv.info", 8) == 0 && sh[i].type != NV_SHT_NOBITS) {
            parse_nv_info_section(b + sh[i].offset, (size_t)sh[i].size, sh[i].name,
                                  out, &kcap, symtab, symtab_sz, strtab, strtab_sz);
        }
    }

    /* Collect R_CUDA_* relocations against in-image sections */
    uint32_t rcap = 0;
    for (uint16_t i = 0; i < e_shnum; ++i) {
        if ((sh[i].type != NV_SHT_REL && sh[i].type != NV_SHT_RELA) || !symtab) continue;
        if (sh[i].info >= e_shnum || !sh[sh[i].info].in_image) continue;
        size_t esz = sh[i].entsize ? (size_t)sh[i].entsize : (sh[i].type == NV_SHT_RELA ? 24u : 16u);
        if (esz < 16u || esz > sh[i].size) continue;
        for (size_t ro = 0; ro <= sh[i].size - esz; ro += esz) {
            const uint8_t *rp = b + sh[i].offset + ro;
            uint64_t r_off = rd64(rp);
            uint64_t r_info = rd64(rp + 8);
            int64_t r_addend = (sh[i].type == NV_SHT_RELA && esz >= 24u) ? (int64_t)rd64(rp + 16) : 0;
            uint32_t r_type = (uint32_t)(r_info & 0xFFFFFFFFULL);
            uint32_t r_sym = (uint32_t)(r_info >> 32);
            if ((size_t)r_sym >= symtab_sz / 24u) continue;
            const uint8_t *sym = symtab + (size_t)r_sym * 24u;
            uint16_t st_shndx = rd16(sym + 6);
            uint64_t st_val = rd64(sym + 8);
            if (st_shndx >= e_shnum || !sh[st_shndx].in_image) continue;
            if (out->reloc_count >= rcap) {
                uint32_t nrc = rcap ? rcap * 2u : 16u;
                struct kiln_nv_cubin_reloc *nr = realloc(out->relocs, nrc * sizeof(*nr));
                if (!nr) { kiln_nv_cubin_free(out); free(sh); return -ENOMEM; }
                out->relocs = nr;
                rcap = nrc;
            }
            struct kiln_nv_cubin_reloc *rl = &out->relocs[out->reloc_count++];
            rl->apply_offset = sh[sh[i].info].flat_off + r_off;
            rl->sym_offset = (uint64_t)((int64_t)(sh[st_shndx].flat_off + st_val) + r_addend);
            rl->type = r_type;
        }
    }

    /* Sort KPARAM_INFO arguments by ordinal and derive max_threads if unset */
    for (uint32_t k = 0; k < out->kernel_count; ++k) {
        struct kiln_nv_cubin_kernel *kn = &out->kernels[k];
        if (kn->reg_count == 0u) kn->reg_count = 32u;
        if (kn->max_threads == 0u) kn->max_threads = kiln_nv_max_threads_for_regs(kn->reg_count);
        for (uint32_t a = 0; a < kn->arg_count; ++a) {
            for (uint32_t c = a + 1u; c < kn->arg_count; ++c) {
                if (kn->args[c].ordinal < kn->args[a].ordinal) {
                    struct kiln_nv_cubin_arg tmp = kn->args[a];
                    kn->args[a] = kn->args[c];
                    kn->args[c] = tmp;
                }
            }
        }
        /* Recompute param_size from args if EIATTR_PARAM_CBANK wasn't present */
        if (kn->cbuf0_param_size == 0u && kn->arg_count > 0u) {
            uint32_t end = 0;
            for (uint32_t a = 0; a < kn->arg_count; ++a) {
                uint32_t e = kn->args[a].offset + kn->args[a].size;
                if (e > end) end = e;
            }
            kn->cbuf0_param_size = end;
        }
    }

    free(sh);
    return out->kernel_count > 0u ? 0 : -ENOEXEC;
}

void kiln_nv_cubin_free(struct kiln_nv_cubin *c) {
    if (!c) return;
    free(c->image);
    free(c->kernels);
    free(c->relocs);
    memset(c, 0, sizeof(*c));
}

int kiln_nv_cubin_apply_relocs(const struct kiln_nv_cubin *c,
                               uint8_t *mapped_image, uint64_t gpu_va) {
    if (!c || !mapped_image) return -EINVAL;
    for (uint32_t i = 0; i < c->reloc_count; ++i) {
        const struct kiln_nv_cubin_reloc *r = &c->relocs[i];
        uint64_t target = gpu_va + r->sym_offset;
        if (r->type == NV_R_CUDA_64) {
            if (r->apply_offset + 8u > c->image_size) return -EFAULT;
            wr64(mapped_image + r->apply_offset, target);
        } else if (r->type == NV_R_CUDA_ABS32_LO_20) {
            if (r->apply_offset + 8u > c->image_size) return -EFAULT;
            wr32(mapped_image + r->apply_offset + 4u, (uint32_t)(target & 0xFFFFFFFFULL));
        } else if (r->type == NV_R_CUDA_ABS32_HI_20) {
            if (r->apply_offset + 8u > c->image_size) return -EFAULT;
            wr32(mapped_image + r->apply_offset + 4u, (uint32_t)(target >> 32));
        } else {
            return -ENOTSUP;
        }
    }
    return 0;
}

/* ---- PTX -> CUBIN JIT Bridge (libnvidia-ptxjitcompiler.so.1 / ptxas) --- */

typedef void *nvptx_handle;
typedef int (*nvptx_create_fn)(nvptx_handle *, size_t, const char *);
typedef int (*nvptx_destroy_fn)(nvptx_handle *);
typedef int (*nvptx_compile_fn)(nvptx_handle, int, const char *const *);
typedef int (*nvptx_get_prog_sz_fn)(nvptx_handle, size_t *);
typedef int (*nvptx_get_prog_fn)(nvptx_handle, void *);
typedef int (*nvptx_get_err_sz_fn)(nvptx_handle, size_t *);
typedef int (*nvptx_get_err_fn)(nvptx_handle, char *);

static int ptx_compile_via_lib(const char *ptx, size_t ptx_len, const char *arch,
                               uint8_t **out_cubin, size_t *out_size,
                               char *err_log, size_t err_log_size) {
    static const char *const libs[] = {
        "libnvidia-ptxjitcompiler.so.1",
        "libnvidia-ptxjitcompiler.so",
        "/usr/lib/aarch64-linux-gnu/libnvidia-ptxjitcompiler.so.1",
        "/usr/lib/x86_64-linux-gnu/libnvidia-ptxjitcompiler.so.1",
    };
    void *dl = NULL;
    for (size_t i = 0; i < sizeof(libs) / sizeof(*libs); ++i) {
        dl = dlopen(libs[i], RTLD_LAZY | RTLD_LOCAL);
        if (dl) break;
    }
    if (!dl) return -ENOENT;

    nvptx_create_fn fn_create = NULL;
    nvptx_destroy_fn fn_destroy = NULL;
    nvptx_compile_fn fn_compile = NULL;
    nvptx_get_prog_sz_fn fn_prog_sz = NULL;
    nvptx_get_prog_fn fn_prog = NULL;
    nvptx_get_err_sz_fn fn_err_sz = NULL;
    nvptx_get_err_fn fn_err = NULL;

    *(void **)(&fn_create) = dlsym(dl, "nvPTXCompilerCreate");
    *(void **)(&fn_destroy) = dlsym(dl, "nvPTXCompilerDestroy");
    *(void **)(&fn_compile) = dlsym(dl, "nvPTXCompilerCompile");
    *(void **)(&fn_prog_sz) = dlsym(dl, "nvPTXCompilerGetCompiledProgramSize");
    *(void **)(&fn_prog) = dlsym(dl, "nvPTXCompilerGetCompiledProgram");
    *(void **)(&fn_err_sz) = dlsym(dl, "nvPTXCompilerGetErrorLogSize");
    *(void **)(&fn_err) = dlsym(dl, "nvPTXCompilerGetErrorLog");

    if (!fn_create || !fn_destroy || !fn_compile || !fn_prog_sz || !fn_prog) {
        dlclose(dl);
        return -ENOSYS;
    }

    nvptx_handle h = NULL;
    if (fn_create(&h, ptx_len, ptx) != 0 || !h) {
        dlclose(dl);
        return -EINVAL;
    }

    char gpu_opt[64];
    snprintf(gpu_opt, sizeof(gpu_opt), "--gpu-name=%s", arch ? arch : "sm_121");
    const char *opts[] = { gpu_opt, "-O3" };
    int rc = fn_compile(h, 2, opts);
    if (rc != 0) {
        if (err_log && err_log_size > 0u && fn_err_sz && fn_err) {
            size_t esz = 0;
            if (fn_err_sz(h, &esz) == 0 && esz > 0u) {
                char *tmp = malloc(esz + 1u);
                if (tmp) {
                    if (fn_err(h, tmp) == 0) {
                        tmp[esz] = '\0';
                        snprintf(err_log, err_log_size, "%s", tmp);
                    }
                    free(tmp);
                }
            }
        }
        fn_destroy(&h);
        dlclose(dl);
        return -EINVAL;
    }

    size_t bin_sz = 0;
    if (fn_prog_sz(h, &bin_sz) != 0 || bin_sz == 0u) {
        fn_destroy(&h);
        dlclose(dl);
        return -EIO;
    }
    uint8_t *buf = malloc(bin_sz);
    if (!buf) {
        fn_destroy(&h);
        dlclose(dl);
        return -ENOMEM;
    }
    if (fn_prog(h, buf) != 0) {
        free(buf);
        fn_destroy(&h);
        dlclose(dl);
        return -EIO;
    }

    fn_destroy(&h);
    dlclose(dl);
    *out_cubin = buf;
    *out_size = bin_sz;
    return 0;
}

static int ptx_compile_via_ptxas(const char *ptx, size_t ptx_len, const char *arch,
                                 uint8_t **out_cubin, size_t *out_size,
                                 char *err_log, size_t err_log_size) {
    char ptx_path[] = "/tmp/kiln_ptx_XXXXXX";
    char cubin_path[] = "/tmp/kiln_cubin_XXXXXX";
    int pfd = mkstemp(ptx_path);
    if (pfd < 0) return -errno;
    int cfd = mkstemp(cubin_path);
    if (cfd < 0) {
        int e = errno;
        close(pfd);
        unlink(ptx_path);
        return -e;
    }
    close(cfd);

    size_t written = 0;
    while (written < ptx_len) {
        ssize_t w = write(pfd, ptx + written, ptx_len - written);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(pfd);
            unlink(ptx_path);
            unlink(cubin_path);
            return -errno;
        }
        written += (size_t)w;
    }
    close(pfd);

    int pipefd[2] = { -1, -1 };
    if (pipe(pipefd) != 0) {
        unlink(ptx_path);
        unlink(cubin_path);
        return -errno;
    }

    pid_t pid = fork();
    if (pid < 0) {
        int e = errno;
        close(pipefd[0]);
        close(pipefd[1]);
        unlink(ptx_path);
        unlink(cubin_path);
        return -e;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        const char *garch = arch ? arch : "sm_121";
        execlp("ptxas", "ptxas", "-arch", garch, "-O3", "-o", cubin_path, ptx_path, (char *)NULL);
        _exit(127);
    }

    close(pipefd[1]);
    if (err_log && err_log_size > 1u) {
        ssize_t n = read(pipefd[0], err_log, err_log_size - 1u);
        if (n > 0) err_log[n] = '\0';
        else err_log[0] = '\0';
    }
    close(pipefd[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    unlink(ptx_path);

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        int rc = (WIFEXITED(status) && WEXITSTATUS(status) == 127) ? -ENOENT : -EINVAL;
        unlink(cubin_path);
        return rc;
    }

    FILE *f = fopen(cubin_path, "rb");
    unlink(cubin_path);
    if (!f) return -errno;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -EIO; }
    long sz = ftell(f);
    if (sz <= 0) { fclose(f); return -EIO; }
    rewind(f);
    uint8_t *buf = malloc((size_t)sz);
    if (!buf) { fclose(f); return -ENOMEM; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return -EIO; }
    *out_cubin = buf;
    *out_size = (size_t)sz;
    return 0;
}

static char *rewrite_ptx_target(const char *ptx, size_t ptx_len, const char *arch,
                                size_t *out_len) {
    if (!ptx || !arch || !arch[0]) return NULL;
    const char *p = ptx;
    const char *end = ptx + ptx_len;
    while (p < end) {
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        size_t llen = eol ? (size_t)(eol - p) : (size_t)(end - p);
        const char *s = p;
        while (s < p + llen && (*s == ' ' || *s == '\t')) ++s;
        if ((size_t)(p + llen - s) >= 8u && memcmp(s, ".target ", 8) == 0) {
            const char *ts = s + 8;
            while (ts < p + llen && (*ts == ' ' || *ts == '\t')) ++ts;
            const char *te = ts;
            while (te < p + llen && !isspace((unsigned char)*te) && *te != ',' && *te != ';') ++te;
            size_t alen = strlen(arch);
            if ((size_t)(te - ts) == alen && memcmp(ts, arch, alen) == 0) return NULL;
            size_t pre = (size_t)(ts - ptx);
            size_t post = (size_t)(end - te);
            char *nb = malloc(pre + alen + post + 1u);
            if (!nb) return NULL;
            memcpy(nb, ptx, pre);
            memcpy(nb + pre, arch, alen);
            memcpy(nb + pre + alen, te, post);
            nb[pre + alen + post] = '\0';
            *out_len = pre + alen + post;
            return nb;
        }
        if (!eol) break;
        p = eol + 1;
    }
    return NULL;
}

/* ---- Compact Pure-ISO-C11 SHA-256 & Persistent On-Disk CUBIN Cache ----- */

struct nv_sha256_ctx {
    uint32_t state[8];
    uint64_t total_bytes;
    uint8_t  buf[64];
    size_t   buf_len;
};

static uint32_t sha256_rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

static void nv_sha256_transform(uint32_t state[8], const uint8_t block[64]) {
    static const uint32_t k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
        0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
        0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
        0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
        0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
        0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
        0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
        0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
    };

    uint32_t w[64] = {0};
    for (size_t i = 0; i < 16u; ++i) {
        w[i] = ((uint32_t)block[i * 4u] << 24) |
               ((uint32_t)block[i * 4u + 1u] << 16) |
               ((uint32_t)block[i * 4u + 2u] << 8) |
               (uint32_t)block[i * 4u + 3u];
    }
    for (size_t i = 16u; i < 64u; ++i) {
        uint32_t s0 = sha256_rotr(w[i - 15u], 7u) ^ sha256_rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
        uint32_t s1 = sha256_rotr(w[i - 2u], 17u) ^ sha256_rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (size_t i = 0; i < 64u; ++i) {
        uint32_t S1 = sha256_rotr(e, 6u) ^ sha256_rotr(e, 11u) ^ sha256_rotr(e, 25u);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + k[i] + w[i];
        uint32_t S0 = sha256_rotr(a, 2u) ^ sha256_rotr(a, 13u) ^ sha256_rotr(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }

    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

static void nv_sha256_init(struct nv_sha256_ctx *ctx) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
}

static void nv_sha256_update(struct nv_sha256_ctx *ctx, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    ctx->total_bytes += (uint64_t)len;
    if (ctx->buf_len > 0u) {
        size_t take = 64u - ctx->buf_len;
        if (take > len) take = len;
        memcpy(ctx->buf + ctx->buf_len, p, take);
        ctx->buf_len += take;
        p += take;
        len -= take;
        if (ctx->buf_len == 64u) {
            nv_sha256_transform(ctx->state, ctx->buf);
            ctx->buf_len = 0u;
        }
    }
    while (len >= 64u) {
        nv_sha256_transform(ctx->state, p);
        p += 64u;
        len -= 64u;
    }
    if (len > 0u) {
        memcpy(ctx->buf, p, len);
        ctx->buf_len = len;
    }
}

static void nv_sha256_final(struct nv_sha256_ctx *ctx, uint8_t out[32]) {
    uint64_t bit_len = ctx->total_bytes * 8ULL;
    ctx->buf[ctx->buf_len++] = 0x80u;
    if (ctx->buf_len > 56u) {
        memset(ctx->buf + ctx->buf_len, 0, 64u - ctx->buf_len);
        nv_sha256_transform(ctx->state, ctx->buf);
        ctx->buf_len = 0u;
    }
    memset(ctx->buf + ctx->buf_len, 0, 56u - ctx->buf_len);
    for (size_t i = 0; i < 8u; ++i) {
        ctx->buf[56u + i] = (uint8_t)(bit_len >> (56u - i * 8u));
    }
    nv_sha256_transform(ctx->state, ctx->buf);
    for (size_t i = 0; i < 8u; ++i) {
        out[i * 4u]      = (uint8_t)(ctx->state[i] >> 24);
        out[i * 4u + 1u] = (uint8_t)(ctx->state[i] >> 16);
        out[i * 4u + 2u] = (uint8_t)(ctx->state[i] >> 8);
        out[i * 4u + 3u] = (uint8_t)(ctx->state[i]);
    }
}

static void nv_sha256_hex(const uint8_t digest[32], char hex[65]) {
    static const char lut[] = "0123456789abcdef";
    for (size_t i = 0; i < 32u; ++i) {
        hex[i * 2u]      = lut[(digest[i] >> 4) & 0xFu];
        hex[i * 2u + 1u] = lut[digest[i] & 0xFu];
    }
    hex[64] = '\0';
}

static void cubin_cache_driver_tag(char *out, size_t out_sz) {
    snprintf(out, out_sz, "unknown");
    FILE *f = fopen("/sys/module/nvidia/version", "r");
    if (!f) return;
    char line[64] = {0};
    if (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r' ||
                            line[len - 1u] == ' ' || line[len - 1u] == '\t')) {
            line[--len] = '\0';
        }
        if (len > 0u) snprintf(out, out_sz, "%s", line);
    }
    fclose(f);
}

static void cubin_cache_compiler_tag(char *out, size_t out_sz) {
    static char cached[64] = {0};
    if (cached[0] == '\0') {
        snprintf(cached, sizeof(cached), "none");
        static const char *const libs[] = {
            "libnvidia-ptxjitcompiler.so.1",
            "libnvidia-ptxjitcompiler.so",
            "/usr/lib/aarch64-linux-gnu/libnvidia-ptxjitcompiler.so.1",
            "/usr/lib/x86_64-linux-gnu/libnvidia-ptxjitcompiler.so.1",
            NULL
        };
        for (int i = 0; libs[i]; ++i) {
            void *dl = dlopen(libs[i], RTLD_LAZY | RTLD_LOCAL);
            if (!dl) continue;
            typedef int (*get_ver_fn)(unsigned int *, unsigned int *);
            get_ver_fn fn_ver = NULL;
            *(void **)(&fn_ver) = dlsym(dl, "nvPTXCompilerGetVersion");
            unsigned int maj = 0, min = 0;
            if (fn_ver && fn_ver(&maj, &min) == 0) {
                snprintf(cached, sizeof(cached), "jit-%u.%u", maj, min);
                dlclose(dl);
                break;
            }
            dlclose(dl);
        }
        if (strcmp(cached, "none") == 0) {
            static const char *const bins[] = {
                "/usr/local/cuda/bin/ptxas", "/usr/bin/ptxas", NULL
            };
            for (int i = 0; bins[i]; ++i) {
                struct stat st;
                if (stat(bins[i], &st) == 0 && S_ISREG(st.st_mode)) {
                    snprintf(cached, sizeof(cached), "ptxas-%lld-%lld",
                             (long long)st.st_size, (long long)st.st_mtime);
                    break;
                }
            }
        }
    }
    snprintf(out, out_sz, "%s", cached);
}

static int cubin_cache_build_paths(const char *ptx, size_t ptx_len, const char *arch,
                                   char *dir_out, size_t dir_sz,
                                   char *path_out, size_t path_sz) {
    const char *no_cache = getenv("KILN_NO_CUBIN_CACHE");
    if (no_cache && strcmp(no_cache, "1") == 0) return 0;

    const char *xdg = getenv("XDG_CACHE_HOME");
    const char *home = getenv("HOME");
    int dn = -1;
    if (xdg && xdg[0] != '\0') {
        dn = snprintf(dir_out, dir_sz, "%s/kiln/cubin", xdg);
    } else if (home && home[0] != '\0') {
        dn = snprintf(dir_out, dir_sz, "%s/.cache/kiln/cubin", home);
    } else {
        return 0;
    }
    if (dn < 0 || (size_t)dn >= dir_sz) return 0;

    const char *arch_str = (arch && arch[0] != '\0') ? arch : "sm_121";
    char drv_tag[64] = {0};
    char comp_tag[64] = {0};
    cubin_cache_driver_tag(drv_tag, sizeof(drv_tag));
    cubin_cache_compiler_tag(comp_tag, sizeof(comp_tag));

    uint8_t len_le[8] = {0};
    wr64(len_le, (uint64_t)ptx_len);

    struct nv_sha256_ctx ctx;
    nv_sha256_init(&ctx);
    nv_sha256_update(&ctx, "kiln-cubin-v2", 14u);
    nv_sha256_update(&ctx, arch_str, strlen(arch_str) + 1u);
    nv_sha256_update(&ctx, drv_tag, strlen(drv_tag) + 1u);
    nv_sha256_update(&ctx, comp_tag, strlen(comp_tag) + 1u);
    nv_sha256_update(&ctx, len_le, sizeof(len_le));
    nv_sha256_update(&ctx, ptx, ptx_len);

    uint8_t digest[32] = {0};
    char hex[65] = {0};
    nv_sha256_final(&ctx, digest);
    nv_sha256_hex(digest, hex);

    int pn = snprintf(path_out, path_sz, "%s/%s.cubin", dir_out, hex);
    if (pn < 0 || (size_t)pn >= path_sz) return 0;
    return 1;
}

static int cubin_cache_mkdir_p(const char *path) {
    char tmp[1024] = {0};
    int n = snprintf(tmp, sizeof(tmp), "%s", path);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
    for (char *p = tmp + 1; *p != '\0'; ++p) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int cubin_cache_load(const char *cache_path, uint8_t **out_cubin, size_t *out_size) {
    int fd = open(cache_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;

    struct stat st;
    memset(&st, 0, sizeof(st));
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size < 64 || st.st_size > (off_t)(256u << 20)) {
        close(fd);
        return 0;
    }

    size_t fsz = (size_t)st.st_size;
    uint8_t *buf = malloc(fsz);
    if (!buf) {
        close(fd);
        return 0;
    }

    size_t got = 0;
    while (got < fsz) {
        ssize_t r = read(fd, buf + got, fsz - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            free(buf);
            close(fd);
            return 0;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    close(fd);

    if (got != fsz || !kiln_nv_is_cubin(buf, fsz)) {
        free(buf);
        return 0;
    }

    *out_cubin = buf;
    *out_size = fsz;
    return 1;
}

static void cubin_cache_store(const char *dir, const char *cache_path,
                              const uint8_t *cubin, size_t size) {
    if (!dir || !cache_path || !cubin || size < 64u) return;
    if (cubin_cache_mkdir_p(dir) != 0) return;

    char tmp_path[1152] = {0};
    int tn = snprintf(tmp_path, sizeof(tmp_path), "%s.%ld.tmp",
                      cache_path, (long)getpid());
    if (tn <= 0 || (size_t)tn >= sizeof(tmp_path)) return;

    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) return;

    size_t written = 0;
    while (written < size) {
        ssize_t w = write(fd, cubin + written, size - written);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlink(tmp_path);
            return;
        }
        written += (size_t)w;
    }
    if (close(fd) != 0) {
        unlink(tmp_path);
        return;
    }
    if (rename(tmp_path, cache_path) != 0) {
        unlink(tmp_path);
    }
}

int kiln_nv_ptx_to_cubin(const char *ptx, size_t ptx_len, const char *arch,
                         uint8_t **out_cubin, size_t *out_size,
                         char *err_log, size_t err_log_size) {
    if (!ptx || ptx_len == 0u || !out_cubin || !out_size) return -EINVAL;
    *out_cubin = NULL;
    *out_size = 0u;
    if (err_log && err_log_size > 0u) err_log[0] = '\0';

    size_t rw_len = 0;
    char *rw = rewrite_ptx_target(ptx, ptx_len, arch, &rw_len);
    const char *src = rw ? rw : ptx;
    size_t src_len = rw ? rw_len : ptx_len;

    char cache_dir[960] = {0};
    char cache_path[1088] = {0};
    int use_cache = cubin_cache_build_paths(src, src_len, arch,
                                            cache_dir, sizeof(cache_dir),
                                            cache_path, sizeof(cache_path));
    if (use_cache && cubin_cache_load(cache_path, out_cubin, out_size)) {
        free(rw);
        return 0;
    }

    int rc = ptx_compile_via_lib(src, src_len, arch, out_cubin, out_size, err_log, err_log_size);
    if (rc == -ENOENT || rc == -ENOSYS) {
        rc = ptx_compile_via_ptxas(src, src_len, arch, out_cubin, out_size, err_log, err_log_size);
    }
    if (rc == 0 && use_cache && *out_cubin && kiln_nv_is_cubin(*out_cubin, *out_size)) {
        cubin_cache_store(cache_dir, cache_path, *out_cubin, *out_size);
    }
    free(rw);
    return rc;
}
