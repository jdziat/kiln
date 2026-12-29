/* SPDX-License-Identifier: MIT */
/* Cleanroom Apple Metal .metallib (MTLB) binary container parser & packer,
 * self-contained FIPS 180-4 SHA-256, and LLVM-AIR bitcode bridge.
 *
 * Pure ISO C11 with zero Xcode / Metal.framework build dependencies so it
 * compiles and tests cleanly on both Linux and macOS. 100% SIP-safe. */
#if defined(__APPLE__)
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#else
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include <kiln/gpu_apple.h>

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---- Little-Endian Read / Write Helpers -------------------------------- */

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

static void wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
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

/* ---- Self-Contained FIPS 180-4 SHA-256 --------------------------------- */

static const uint32_t k_sha256_k[64] = {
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

static inline uint32_t rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

static void sha256_transform(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)block[i * 4 + 0] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8)  |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + k_sha256_k[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

void kiln_apple_sha256(const void *data, size_t len, uint8_t out_hash[32]) {
    uint32_t state[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    const uint8_t *p = (const uint8_t *)data;
    size_t rem = len;
    while (rem >= 64u) {
        sha256_transform(state, p);
        p += 64u;
        rem -= 64u;
    }
    uint8_t pad[128];
    memset(pad, 0, sizeof(pad));
    if (rem > 0u) memcpy(pad, p, rem);
    pad[rem] = 0x80u;
    size_t total_pad = (rem < 56u) ? 64u : 128u;
    uint64_t bit_len = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; ++i) {
        pad[total_pad - 1u - (size_t)i] = (uint8_t)((bit_len >> (i * 8)) & 0xFFu);
    }
    sha256_transform(state, pad);
    if (total_pad == 128u) sha256_transform(state, pad + 64u);
    for (int i = 0; i < 8; ++i) {
        out_hash[i * 4 + 0] = (uint8_t)((state[i] >> 24) & 0xFFu);
        out_hash[i * 4 + 1] = (uint8_t)((state[i] >> 16) & 0xFFu);
        out_hash[i * 4 + 2] = (uint8_t)((state[i] >> 8) & 0xFFu);
        out_hash[i * 4 + 3] = (uint8_t)(state[i] & 0xFFu);
    }
}

/* ---- Format Detectors -------------------------------------------------- */

int kiln_apple_is_metallib(const void *data, size_t size) {
    if (!data || size < 88u) return 0;
    const uint8_t *b = (const uint8_t *)data;
    return b[0] == 'M' && b[1] == 'T' && b[2] == 'L' && b[3] == 'B';
}

int kiln_apple_is_air_ll(const void *data, size_t size) {
    if (!data || size < 16u) return 0;
    const char *s = (const char *)data;
    size_t scan = size < 1024u ? size : 1024u;
    /* Look for LLVM IR header markers targeting AIR */
    for (size_t i = 0; i + 12u <= scan; ++i) {
        if (memcmp(s + i, "target triple", 13u <= scan - i ? 13u : 0u) == 0 &&
            i + 13u <= scan) {
            return 1;
        }
        if (memcmp(s + i, "air64", 5u) == 0) return 1;
        if (memcmp(s + i, "; ModuleID", 10u) == 0) return 1;
    }
    return 0;
}

int kiln_apple_is_msl(const void *data, size_t size) {
    if (!data || size < 12u) return 0;
    if (kiln_apple_is_metallib(data, size) || kiln_apple_is_air_ll(data, size)) return 0;
    const char *s = (const char *)data;
    size_t scan = size < 2048u ? size : 2048u;
    for (size_t i = 0; i + 6u <= scan; ++i) {
        if (memcmp(s + i, "kernel ", 7u <= scan - i ? 7u : 0u) == 0 && i + 7u <= scan) return 1;
        if (memcmp(s + i, "metal_stdlib", 12u <= scan - i ? 12u : 0u) == 0 && i + 12u <= scan) return 1;
    }
    return 0;
}

/* ---- MTLB (.metallib) Binary Container Parser -------------------------- */

/* Apple MTLB Header Layout (88 bytes = 0x58):
 *   0x00: char[4]  magic = "MTLB"
 *   0x04: uint16   platform (0x8001 = macOS 64-bit)
 *   0x06: uint16   format_minor (2)
 *   0x08: uint16   format_patch (9)
 *   0x0A: uint8    file_type (0 = executable)
 *   0x0B: uint8    os_kind (0x81 = macOS)
 *   0x0C: uint16   os_major (e.g. 26)
 *   0x0E: uint16   os_minor (e.g. 0)
 *   0x10: uint64   file_size
 *   0x18: uint64   func_list_off
 *   0x20: uint64   func_list_size
 *   0x28: uint64   public_meta_off
 *   0x30: uint64   public_meta_size
 *   0x38: uint64   private_meta_off
 *   0x40: uint64   private_meta_size
 *   0x48: uint64   bitcode_off
 *   0x50: uint64   bitcode_size
 */

int kiln_apple_metallib_parse(const void *data, size_t size,
                              struct kiln_apple_metallib *out) {
    if (!data || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    if (!kiln_apple_is_metallib(data, size)) return -ENOEXEC;

    const uint8_t *b = (const uint8_t *)data;
    out->platform       = rd16(b + 0x04);
    out->format_major   = 1u;
    out->format_minor   = rd16(b + 0x06);
    out->format_patch   = rd16(b + 0x08);
    out->file_type      = b[0x0A];
    out->os_kind        = b[0x0B];
    out->os_major       = rd16(b + 0x0C);
    out->os_minor       = rd16(b + 0x0E);
    out->file_size      = rd64(b + 0x10);
    out->func_list_off  = rd64(b + 0x18);
    out->func_list_size = rd64(b + 0x20);
    out->bitcode_off    = rd64(b + 0x48);
    out->bitcode_size   = rd64(b + 0x50);

    if (out->func_list_off > size || out->func_list_size > size - out->func_list_off)
        return -ENOEXEC;
    if (out->bitcode_off > size || out->bitcode_size > size - out->bitcode_off)
        return -ENOEXEC;
    if (out->func_list_off + 4u > size)
        return -ENOEXEC;

    const uint8_t *fl = b + out->func_list_off;
    uint32_t fcount = rd32(fl);
    if (fcount > KILN_APPLE_MAX_KERNELS) return -ENOEXEC;
    if (fcount == 0u) return 0;

    out->funcs = calloc(fcount, sizeof(*out->funcs));
    if (!out->funcs) return -ENOMEM;

    size_t pos = 4u;
    size_t fl_limit = (size_t)out->func_list_size + 4u;
    if (out->func_list_off + fl_limit > size) fl_limit = size - (size_t)out->func_list_off;

    for (uint32_t i = 0; i < fcount; ++i) {
        if (pos + 4u > fl_limit) {
            kiln_apple_metallib_free(out);
            return -ENOEXEC;
        }
        uint32_t entry_len = rd32(fl + pos);
        if (entry_len < 8u || pos + entry_len > fl_limit) {
            kiln_apple_metallib_free(out);
            return -ENOEXEC;
        }
        size_t epos = pos + 4u;
        size_t eend = pos + entry_len;
        struct kiln_apple_metallib_func *f = &out->funcs[i];

        while (epos + 4u <= eend) {
            const char *tag = (const char *)(fl + epos);
            if (memcmp(tag, "ENDT", 4) == 0) {
                epos += 4u;
                break;
            }
            if (epos + 6u > eend) break;
            uint16_t tlen = rd16(fl + epos + 4u);
            if (epos + 6u + tlen > eend) break;
            const uint8_t *val = fl + epos + 6u;

            if (memcmp(tag, "NAME", 4) == 0 && tlen > 0u) {
                size_t copy = tlen < sizeof(f->name) - 1u ? tlen : sizeof(f->name) - 1u;
                memcpy(f->name, val, copy);
                f->name[copy] = '\0';
            } else if (memcmp(tag, "TYPE", 4) == 0 && tlen >= 1u) {
                f->type = val[0];
            } else if (memcmp(tag, "HASH", 4) == 0 && tlen >= 32u) {
                memcpy(f->hash, val, 32u);
            } else if (memcmp(tag, "MDSZ", 4) == 0 && tlen >= 8u) {
                f->bitcode_size = rd64(val);
            } else if (memcmp(tag, "OFFT", 4) == 0 && tlen >= 24u) {
                f->bitcode_offset = rd64(val + 16u);
            } else if (memcmp(tag, "VERS", 4) == 0 && tlen >= 8u) {
                f->air_major  = rd16(val + 0u);
                f->air_minor  = rd16(val + 2u);
                f->lang_major = rd16(val + 4u);
                f->lang_minor = rd16(val + 6u);
            }
            epos += 6u + tlen;
        }
        out->func_count = i + 1u;
        pos += entry_len;
    }
    return 0;
}

void kiln_apple_metallib_free(struct kiln_apple_metallib *lib) {
    if (!lib) return;
    free(lib->funcs);
    memset(lib, 0, sizeof(*lib));
}

/* ---- MTLB (.metallib) Binary Container Packer -------------------------- */

struct byte_buf {
    uint8_t *data;
    size_t   len;
    size_t   cap;
    int      oom;
};

static void bb_reserve(struct byte_buf *b, size_t add) {
    if (b->oom) return;
    if (b->len + add <= b->cap) return;
    size_t ncap = b->cap ? b->cap * 2u : 512u;
    while (ncap < b->len + add) ncap *= 2u;
    uint8_t *nd = realloc(b->data, ncap);
    if (!nd) { b->oom = 1; return; }
    b->data = nd;
    b->cap = ncap;
}

static void bb_append(struct byte_buf *b, const void *src, size_t n) {
    bb_reserve(b, n);
    if (b->oom) return;
    memcpy(b->data + b->len, src, n);
    b->len += n;
}

static void bb_u8(struct byte_buf *b, uint8_t v) { bb_append(b, &v, 1u); }

static void bb_u16(struct byte_buf *b, uint16_t v) {
    uint8_t tmp[2];
    wr16(tmp, v);
    bb_append(b, tmp, 2u);
}

static void bb_u32(struct byte_buf *b, uint32_t v) {
    uint8_t tmp[4];
    wr32(tmp, v);
    bb_append(b, tmp, 4u);
}

static void bb_u64(struct byte_buf *b, uint64_t v) {
    uint8_t tmp[8];
    wr64(tmp, v);
    bb_append(b, tmp, 8u);
}

static void bb_tag(struct byte_buf *b, const char tag[4], const void *val, uint16_t len) {
    bb_append(b, tag, 4u);
    bb_u16(b, len);
    if (len > 0u) bb_append(b, val, len);
}

/* Return 1 if payload already starts with Apple LLVM bitcode wrapper (0x0B17C0DE). */
static int is_wrapped_bc(const uint8_t *bc, size_t sz) {
    return sz >= 20u && bc[0] == 0xDEu && bc[1] == 0xC0u && bc[2] == 0x17u && bc[3] == 0x0Bu;
}

int kiln_apple_metallib_pack(const struct kiln_apple_metallib_entry *entries,
                             uint32_t entry_count,
                             uint8_t **out_data, size_t *out_size) {
    if (!entries || entry_count == 0u || entry_count > KILN_APPLE_MAX_KERNELS ||
        !out_data || !out_size) {
        return -EINVAL;
    }
    *out_data = NULL;
    *out_size = 0;

    /* Prepare wrapped bitcode chunks and per-entry offsets. */
    struct byte_buf bc_sec = {0};
    struct byte_buf pub_sec = {0};
    struct byte_buf priv_sec = {0};
    struct byte_buf fl_sec = {0};

    /* Per-function directory starts with uint32 count. */
    bb_u32(&fl_sec, entry_count);

    for (uint32_t i = 0; i < entry_count; ++i) {
        const struct kiln_apple_metallib_entry *e = &entries[i];
        if (!e->name || e->name[0] == '\0' || !e->bitcode || e->bitcode_size < 4u) {
            free(bc_sec.data); free(pub_sec.data); free(priv_sec.data); free(fl_sec.data);
            return -EINVAL;
        }

        uint64_t bc_off   = (uint64_t)bc_sec.len;
        uint64_t pub_off  = (uint64_t)pub_sec.len;
        uint64_t priv_off = (uint64_t)priv_sec.len;

        /* Wrap raw LLVM bitcode ("BC\xC0\xDE") with the 20-byte Apple bitcode
         * wrapper header (0x0B17C0DE) if not already wrapped. */
        if (is_wrapped_bc(e->bitcode, e->bitcode_size)) {
            bb_append(&bc_sec, e->bitcode, e->bitcode_size);
        } else {
            uint8_t hdr[20];
            wr32(hdr + 0,  0x0B17C0DEu);          /* wrapper magic */
            wr32(hdr + 4,  0u);                   /* version */
            wr32(hdr + 8,  20u);                  /* bitcode offset */
            wr32(hdr + 12, (uint32_t)e->bitcode_size);
            wr32(hdr + 16, 0xFFFFFFFFu);          /* cpu_type = generic AIR */
            bb_append(&bc_sec, hdr, 20u);
            bb_append(&bc_sec, e->bitcode, e->bitcode_size);
        }
        uint64_t bc_len = (uint64_t)bc_sec.len - bc_off;

        /* Empty per-function public & private metadata entries: uint32(4) + "ENDT" */
        bb_u32(&pub_sec, 4u);
        bb_append(&pub_sec, "ENDT", 4u);
        bb_u32(&priv_sec, 4u);
        bb_append(&priv_sec, "ENDT", 4u);

        uint8_t hash[32];
        kiln_apple_sha256(bc_sec.data + bc_off, (size_t)bc_len, hash);

        /* Build one function list entry. */
        struct byte_buf fe = {0};
        bb_u32(&fe, 0u); /* placeholder for entry byte length */

        size_t nlen = strlen(e->name) + 1u;
        bb_tag(&fe, "NAME", e->name, (uint16_t)nlen);

        uint8_t ftype = e->type ? e->type : (uint8_t)KILN_APPLE_FUNC_KERNEL;
        bb_tag(&fe, "TYPE", &ftype, 1u);
        bb_tag(&fe, "HASH", hash, 32u);

        uint8_t mdsz[8];
        wr64(mdsz, bc_len);
        bb_tag(&fe, "MDSZ", mdsz, 8u);

        uint8_t offt[24];
        wr64(offt + 0,  pub_off);
        wr64(offt + 8,  priv_off);
        wr64(offt + 16, bc_off);
        bb_tag(&fe, "OFFT", offt, 24u);

        uint8_t vers[8];
        wr16(vers + 0, e->air_major ? e->air_major : 2u);
        wr16(vers + 2, e->air_minor ? e->air_minor : 8u);
        wr16(vers + 4, e->lang_major ? e->lang_major : 4u);
        wr16(vers + 6, e->lang_minor);
        bb_tag(&fe, "VERS", vers, 8u);

        bb_append(&fe, "ENDT", 4u);

        if (fe.oom) {
            free(fe.data);
            free(bc_sec.data); free(pub_sec.data); free(priv_sec.data); free(fl_sec.data);
            return -ENOMEM;
        }
        wr32(fe.data, (uint32_t)fe.len);
        bb_append(&fl_sec, fe.data, fe.len);
        free(fe.data);
    }

    /* Function list section terminates with "ENDT"; header's func_list_size
     * records the byte span of all function entries (excluding the 4-byte count
     * and trailing ENDT, matching Apple's metallib tool on macOS 26.5). */
    uint64_t fl_entries_size = (uint64_t)(fl_sec.len - 4u);
    bb_append(&fl_sec, "ENDT", 4u);

    if (bc_sec.oom || pub_sec.oom || priv_sec.oom || fl_sec.oom) {
        free(bc_sec.data); free(pub_sec.data); free(priv_sec.data); free(fl_sec.data);
        return -ENOMEM;
    }

    const uint64_t header_size   = 88u;
    const uint64_t fl_off        = header_size;
    const uint64_t pub_off_file  = fl_off + (uint64_t)fl_sec.len;
    const uint64_t priv_off_file = pub_off_file + (uint64_t)pub_sec.len;
    const uint64_t bc_off_file   = priv_off_file + (uint64_t)priv_sec.len;
    const uint64_t total_size    = bc_off_file + (uint64_t)bc_sec.len;

    struct byte_buf out = {0};
    bb_reserve(&out, (size_t)total_size);
    /* 88-byte MTLB header matching Apple metalfe 32023.883 / macOS 26.5 */
    bb_append(&out, "MTLB", 4u);
    bb_u16(&out, 0x8001u);        /* platform: macOS 64-bit */
    bb_u16(&out, 2u);             /* format_minor */
    bb_u16(&out, 9u);             /* format_patch */
    bb_u8(&out,  0u);             /* file_type = executable */
    bb_u8(&out,  0x81u);          /* os_kind = macOS */
    bb_u16(&out, 26u);            /* os_major = macOS 26 */
    bb_u16(&out, 0u);             /* os_minor = 0 */
    bb_u64(&out, total_size);
    bb_u64(&out, fl_off);
    bb_u64(&out, fl_entries_size);
    bb_u64(&out, pub_off_file);
    bb_u64(&out, (uint64_t)pub_sec.len);
    bb_u64(&out, priv_off_file);
    bb_u64(&out, (uint64_t)priv_sec.len);
    bb_u64(&out, bc_off_file);
    bb_u64(&out, (uint64_t)bc_sec.len);

    bb_append(&out, fl_sec.data, fl_sec.len);
    bb_append(&out, pub_sec.data, pub_sec.len);
    bb_append(&out, priv_sec.data, priv_sec.len);
    bb_append(&out, bc_sec.data, bc_sec.len);

    free(bc_sec.data);
    free(pub_sec.data);
    free(priv_sec.data);
    free(fl_sec.data);

    if (out.oom) {
        free(out.data);
        return -ENOMEM;
    }
    *out_data = out.data;
    *out_size = out.len;
    return 0;
}

/* ---- LLVM-AIR (.ll) -> .air -> MTLB (.metallib) Bridge ----------------- */

static int run_tool_capture(const char *const argv[], char *err_log, size_t err_log_size) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return -errno;
    pid_t pid = fork();
    if (pid < 0) {
        int e = -errno;
        close(pipefd[0]);
        close(pipefd[1]);
        return e;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDERR_FILENO);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(pipefd[1]);
    size_t pos = 0;
    char discard[512];
    for (;;) {
        ssize_t n;
        if (err_log && err_log_size > 1u && pos + 1u < err_log_size) {
            n = read(pipefd[0], err_log + pos, err_log_size - 1u - pos);
            if (n > 0) {
                pos += (size_t)n;
                continue;
            }
        } else {
            n = read(pipefd[0], discard, sizeof(discard));
            if (n > 0) continue;
        }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    if (err_log && err_log_size > 0u) {
        err_log[pos] = '\0';
    }
    close(pipefd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -errno;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return -EIO;
    return 0;
}

static uint8_t *read_entire_file(const char *path, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz <= 0) { fclose(f); return NULL; }
    rewind(f);
    uint8_t *buf = malloc((size_t)sz);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_size = (size_t)sz;
    return buf;
}

int kiln_apple_air_ll_to_metallib(const char *air_ll, size_t air_ll_len,
                                  const char *const *kernel_names,
                                  uint32_t kernel_count,
                                  uint8_t **out_metallib, size_t *out_size,
                                  char *err_log, size_t err_log_size) {
    if (!air_ll || air_ll_len == 0u || !kernel_names || kernel_count == 0u ||
        !out_metallib || !out_size) {
        return -EINVAL;
    }
    *out_metallib = NULL;
    *out_size = 0;
    if (err_log && err_log_size > 0u) err_log[0] = '\0';

    char tmpl[] = "/tmp/kiln-air-XXXXXX";
    char *dir = mkdtemp(tmpl);
    if (!dir) return -errno;

    char ll_path[256], air_path[256];
    snprintf(ll_path, sizeof(ll_path), "%s/mod.ll", dir);
    snprintf(air_path, sizeof(air_path), "%s/mod.air", dir);

    FILE *f = fopen(ll_path, "wb");
    if (!f) { rmdir(dir); return -errno; }
    if (fwrite(air_ll, 1, air_ll_len, f) != air_ll_len) {
        fclose(f);
        unlink(ll_path);
        rmdir(dir);
        return -EIO;
    }
    fclose(f);

    const char *argv_xcrun[] = { "xcrun", "air-as", ll_path, "-o", air_path, NULL };
    int rc = run_tool_capture(argv_xcrun, err_log, err_log_size);
    if (rc != 0) {
        const char *argv_metal_as[] = { "xcrun", "metal-as", ll_path, "-o", air_path, NULL };
        rc = run_tool_capture(argv_metal_as, err_log, err_log_size);
    }
    if (rc != 0) {
        unlink(ll_path);
        unlink(air_path);
        rmdir(dir);
        return -ENOTSUP;
    }

    size_t air_sz = 0;
    uint8_t *air_bc = read_entire_file(air_path, &air_sz);
    unlink(ll_path);
    unlink(air_path);
    rmdir(dir);
    if (!air_bc) return -EIO;

    struct kiln_apple_metallib_entry *entries = calloc(kernel_count, sizeof(*entries));
    if (!entries) { free(air_bc); return -ENOMEM; }
    for (uint32_t i = 0; i < kernel_count; ++i) {
        entries[i].name         = kernel_names[i];
        entries[i].bitcode      = air_bc;
        entries[i].bitcode_size = air_sz;
        entries[i].type         = (uint8_t)KILN_APPLE_FUNC_KERNEL;
        entries[i].air_major    = 2u;
        entries[i].air_minor    = 8u;
        entries[i].lang_major   = 4u;
        entries[i].lang_minor   = 0u;
    }

    rc = kiln_apple_metallib_pack(entries, kernel_count, out_metallib, out_size);
    free(entries);
    free(air_bc);
    return rc;
}
