/* SPDX-License-Identifier: MIT */
/* libkiln_ops: Context lifecycle, kernel registry, shared assembly helpers,
 * and offline static verification. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "ops_internal.h"
#include "ops_nv_common.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ops_sb_add(struct ops_sb *s, const char *fmt, ...) {
    if (!s || s->err) return;
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(ap2);
        s->err = -EINVAL;
        return;
    }
    if (s->len + (size_t)n + 1 > s->cap) {
        size_t ncap = s->cap ? s->cap * 2 : 16384;
        while (ncap < s->len + (size_t)n + 1) ncap *= 2;
        char *nb = realloc(s->buf, ncap);
        if (!nb) {
            va_end(ap2);
            s->err = -ENOMEM;
            return;
        }
        s->buf = nb;
        s->cap = ncap;
    }
    vsnprintf(s->buf + s->len, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    s->len += (size_t)n;
}

void ops_sb_puts(struct ops_sb *s, const char *str) {
    if (!s || s->err || !str) return;
    size_t n = strlen(str);
    if (s->len + n + 1 > s->cap) {
        size_t ncap = s->cap ? s->cap * 2 : 16384;
        while (ncap < s->len + n + 1) ncap *= 2;
        char *nb = realloc(s->buf, ncap);
        if (!nb) {
            s->err = -ENOMEM;
            return;
        }
        s->buf = nb;
        s->cap = ncap;
    }
    memcpy(s->buf + s->len, str, n + 1);
    s->len += n;
}

void ops_sb_free(struct ops_sb *s) {
    if (!s) return;
    free(s->buf);
    s->buf = NULL;
    s->len = 0;
    s->cap = 0;
    s->err = 0;
}

void ops_emit_wave64_sum_f32(struct ops_sb *s, int v, int stmp) {
    ops_sb_add(s,
        "  s_nop 1\n"
        "  v_add_f32_dpp v%d, v%d, v%d row_shr:1 row_mask:0xf bank_mask:0xf\n  s_nop 0\n"
        "  v_add_f32_dpp v%d, v%d, v%d row_shr:2 row_mask:0xf bank_mask:0xf\n  s_nop 0\n"
        "  v_add_f32_dpp v%d, v%d, v%d row_shr:4 row_mask:0xf bank_mask:0xf\n  s_nop 0\n"
        "  v_add_f32_dpp v%d, v%d, v%d row_shr:8 row_mask:0xf bank_mask:0xf\n  s_nop 0\n"
        "  v_add_f32_dpp v%d, v%d, v%d row_bcast:15 row_mask:0xa bank_mask:0xf\n  s_nop 0\n"
        "  v_add_f32_dpp v%d, v%d, v%d row_bcast:31 row_mask:0xc bank_mask:0xf\n  s_nop 1\n"
        "  v_readlane_b32 s%d, v%d, 63\n"
        "  v_mov_b32_e32 v%d, s%d\n",
        v, v, v, v, v, v, v, v, v, v, v, v, v, v, v, v, v, v, stmp, v, v, stmp);
}

void ops_emit_wave64_max_f32(struct ops_sb *s, int v, int stmp) {
    ops_sb_add(s,
        "  s_nop 1\n"
        "  v_max_f32_dpp v%d, v%d, v%d row_shr:1 row_mask:0xf bank_mask:0xf\n  s_nop 0\n"
        "  v_max_f32_dpp v%d, v%d, v%d row_shr:2 row_mask:0xf bank_mask:0xf\n  s_nop 0\n"
        "  v_max_f32_dpp v%d, v%d, v%d row_shr:4 row_mask:0xf bank_mask:0xf\n  s_nop 0\n"
        "  v_max_f32_dpp v%d, v%d, v%d row_shr:8 row_mask:0xf bank_mask:0xf\n  s_nop 0\n"
        "  v_max_f32_dpp v%d, v%d, v%d row_bcast:15 row_mask:0xa bank_mask:0xf\n  s_nop 0\n"
        "  v_max_f32_dpp v%d, v%d, v%d row_bcast:31 row_mask:0xc bank_mask:0xf\n  s_nop 1\n"
        "  v_readlane_b32 s%d, v%d, 63\n"
        "  v_mov_b32_e32 v%d, s%d\n",
        v, v, v, v, v, v, v, v, v, v, v, v, v, v, v, v, v, v, stmp, v, v, stmp);
}

/* Emit exact 64x64->64 unsigned multiply: (lo, hi) = (lo, hi) * (clo, chi).
 * Uses t0, t1, t2, t3 as scratch VGPRs (t2=clo, t3=chi loaded as literals). */
static void emit_mul64_const(struct ops_sb *s, int lo, int hi,
                             uint32_t clo, uint32_t chi,
                             int t0, int t1, int t2, int t3) {
    ops_sb_add(s,
        "  v_mov_b32_e32 v%d, 0x%08x\n"
        "  v_mov_b32_e32 v%d, 0x%08x\n"
        "  v_mul_hi_u32 v%d, v%d, v%d\n"   /* t0 = hi(lo * clo) */
        "  v_mul_lo_u32 v%d, v%d, v%d\n"   /* t1 = lo(lo * chi) */
        "  v_add_u32_e32 v%d, v%d, v%d\n"  /* t0 += lo * chi */
        "  v_mul_lo_u32 v%d, v%d, v%d\n"   /* t1 = lo(hi * clo) */
        "  v_add_u32_e32 v%d, v%d, v%d\n"  /* hi_new = t0 + hi * clo */
        "  v_mul_lo_u32 v%d, v%d, v%d\n",  /* lo_new = lo(lo * clo) */
        t2, clo, t3, chi,
        t0, lo, t2,
        t1, lo, t3,
        t0, t0, t1,
        t1, hi, t2,
        hi, t0, t1,
        lo, lo, t2);
}

/* Exact 64-bit SplitMix64 counter RNG matching kiln_opt_sr_rand() bit-for-bit!
 * s_klo:s_khi holds precomputed mix64(k). Computes:
 *   z = (s_klo:s_khi) + idx * 0x9E3779B97F4A7C15ULL
 *   z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL
 *   z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL
 *   z = z ^ (z >> 31)
 *   v_out = (uint32_t)(z >> 32)
 */
void ops_emit_splitmix64_u32(struct ops_sb *s, int s_klo, int s_khi,
                             int v_idx_lo, int v_idx_hi, int v_out,
                             int v_t0, int v_t1, int v_t2, int v_t3, int v_t4, int v_t5) {
    /* (v_t4, v_t5) = idx */
    ops_sb_add(s,
        "  v_mov_b32_e32 v%d, v%d\n"
        "  v_mov_b32_e32 v%d, v%d\n",
        v_t4, v_idx_lo, v_t5, v_idx_hi);
    /* (v_t4, v_t5) *= 0x9E3779B97F4A7C15ULL */
    emit_mul64_const(s, v_t4, v_t5, 0x7F4A7C15u, 0x9E3779B9u, v_t0, v_t1, v_t2, v_t3);
    /* (v_t4, v_t5) += (s_klo, s_khi). Note: v_addc_co_u32 consumes the scalar bus
     * for carry-in vcc, so copy s_khi into VGPR v_t0 first to avoid bus collision. */
    ops_sb_add(s,
        "  v_mov_b32_e32 v%d, s%d\n"
        "  v_add_co_u32_e32 v%d, vcc, s%d, v%d\n"
        "  v_addc_co_u32_e32 v%d, vcc, v%d, v%d, vcc\n",
        v_t0, s_khi,
        v_t4, s_klo, v_t4,
        v_t5, v_t0, v_t5);
    /* z ^= z >> 30: lo ^= (lo >> 30) | (hi << 2); hi ^= (hi >> 30) */
    ops_sb_add(s,
        "  v_lshrrev_b32_e32 v%d, 30, v%d\n"
        "  v_lshlrev_b32_e32 v%d, 2, v%d\n"
        "  v_or_b32_e32 v%d, v%d, v%d\n"
        "  v_xor_b32_e32 v%d, v%d, v%d\n"
        "  v_lshrrev_b32_e32 v%d, 30, v%d\n"
        "  v_xor_b32_e32 v%d, v%d, v%d\n",
        v_t0, v_t4, v_t1, v_t5, v_t0, v_t0, v_t1, v_t4, v_t4, v_t0,
        v_t0, v_t5, v_t5, v_t5, v_t0);
    /* z *= 0xBF58476D1CE4E5B9ULL */
    emit_mul64_const(s, v_t4, v_t5, 0x1CE4E5B9u, 0xBF58476Du, v_t0, v_t1, v_t2, v_t3);
    /* z ^= z >> 27: lo ^= (lo >> 27) | (hi << 5); hi ^= (hi >> 27) */
    ops_sb_add(s,
        "  v_lshrrev_b32_e32 v%d, 27, v%d\n"
        "  v_lshlrev_b32_e32 v%d, 5, v%d\n"
        "  v_or_b32_e32 v%d, v%d, v%d\n"
        "  v_xor_b32_e32 v%d, v%d, v%d\n"
        "  v_lshrrev_b32_e32 v%d, 27, v%d\n"
        "  v_xor_b32_e32 v%d, v%d, v%d\n",
        v_t0, v_t4, v_t1, v_t5, v_t0, v_t0, v_t1, v_t4, v_t4, v_t0,
        v_t0, v_t5, v_t5, v_t5, v_t0);
    /* z *= 0x94D049BB133111EBULL */
    emit_mul64_const(s, v_t4, v_t5, 0x133111EBu, 0x94D049BBu, v_t0, v_t1, v_t2, v_t3);
    /* v_out = (z ^ (z >> 31)) >> 32 = hi ^ (hi >> 31) */
    ops_sb_add(s,
        "  v_lshrrev_b32_e32 v%d, 31, v%d\n"
        "  v_xor_b32_e32 v%d, v%d, v%d\n",
        v_t0, v_t5, v_out, v_t5, v_t0);
}

static const char *lookup_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    const char *src = ops_gemm_kernel_src(kid, owned_out);
    if (src) return src;
    src = ops_loss_kernel_src(kid, owned_out);
    if (src) return src;
    src = ops_attn_norm_kernel_src(kid, owned_out);
    if (src) return src;
    src = ops_opt_kernel_src(kid, owned_out);
    if (src) return src;
    src = ops_qat_rlvr_kernel_src(kid, owned_out);
    if (src) return src;
    src = ops_v3_advanced_kernel_src(kid, owned_out);
    if (src) return src;
    return ops_kv_compress_kernel_src(kid, owned_out);
}

static const char *lookup_nv_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    const char *src = ops_nv_gemm_kernel_src(kid, owned_out);
    if (src) return src;
    src = ops_nv_loss_kernel_src(kid, owned_out);
    if (src) return src;
    src = ops_nv_attn_norm_kernel_src(kid, owned_out);
    if (src) return src;
    src = ops_nv_opt_kernel_src(kid, owned_out);
    if (src) return src;
    src = ops_nv_qat_rlvr_kernel_src(kid, owned_out);
    if (src) return src;
    src = ops_nv_v3_advanced_kernel_src(kid, owned_out);
    if (src) return src;
    return ops_nv_kv_compress_kernel_src(kid, owned_out);
}

int kiln_ops_verify_all_nv_kernels(struct kiln_ops_verify_report *out) {
    struct kiln_ops_verify_report rep;
    memset(&rep, 0, sizeof(rep));
    rep.total_kernels = (uint32_t)OPS_KID_COUNT;
    int first_rc = 0;

    for (int i = 0; i < (int)OPS_KID_COUNT; ++i) {
        char *owned = NULL;
        const char *src = lookup_nv_kernel_src((enum kiln_ops_kid)i, &owned);
        if (!src) {
            if (!first_rc) {
                first_rc = -ENOENT;
                snprintf(rep.first_error, sizeof(rep.first_error),
                         "nv kid %d: missing PTX kernel source", i);
            }
            continue;
        }

        struct kiln_ptx_finding findings[16];
        size_t nf = 0;
        int vr = kiln_ptx_validate(src, "sm_121a", findings, 16, &nf);
        free(owned);
        if (vr == 0 && nf == 0) {
            rep.assembled_ok++;
            rep.hazard_free++;
        } else {
            rep.total_hazards += (uint32_t)(nf ? nf : 1u);
            if (!first_rc) {
                first_rc = vr ? vr : -EINVAL;
                if (nf > 0) {
                    snprintf(rep.first_error, sizeof(rep.first_error),
                             "nv kid %d line %u: %.96s", i, findings[0].line, findings[0].message);
                } else {
                    snprintf(rep.first_error, sizeof(rep.first_error),
                             "nv kid %d validator error %d", i, vr);
                }
            }
        }
    }

    if (out) *out = rep;
    return first_rc;
}

int kiln_ops_verify_all_kernels(struct kiln_ops_verify_report *out) {
    struct kiln_ops_verify_report rep;
    memset(&rep, 0, sizeof(rep));
    rep.total_kernels = (uint32_t)OPS_KID_COUNT;
    int first_rc = 0;

    for (int i = 0; i < (int)OPS_KID_COUNT; ++i) {
        char *owned = NULL;
        const char *src = lookup_kernel_src((enum kiln_ops_kid)i, &owned);
        if (!src) {
            if (!first_rc) {
                first_rc = -ENOENT;
                snprintf(rep.first_error, sizeof(rep.first_error),
                         "kid %d: missing kernel source", i);
            }
            continue;
        }

        struct kiln_gfx9_hazard hz[16];
        size_t nhz = 0;
        int hr = kiln_gfx9_check_hazards(src, hz, 16, &nhz);
        if (hr == 0 && nhz == 0) {
            rep.hazard_free++;
        } else {
            rep.total_hazards += (uint32_t)(nhz ? nhz : 1u);
            if (!first_rc) {
                first_rc = hr ? hr : -EINVAL;
                if (nhz > 0) {
                    snprintf(rep.first_error, sizeof(rep.first_error),
                             "kid %d hazard line %u: %s", i, hz[0].line, hz[0].message);
                } else {
                    snprintf(rep.first_error, sizeof(rep.first_error),
                             "kid %d hazard checker error %d", i, hr);
                }
            }
        }

        unsigned char *img = NULL;
        size_t img_sz = 0;
        struct kiln_co_diag diag;
        memset(&diag, 0, sizeof(diag));
        int ar = kiln_co_assemble_source(src, &img, &img_sz, &diag);
        free(img);
        free(owned);
        if (ar == 0) {
            rep.assembled_ok++;
        } else if (!first_rc) {
            first_rc = ar;
            snprintf(rep.first_error, sizeof(rep.first_error),
                     "kid %d asm line %u: %.64s (%.48s)", i, diag.line, diag.message, diag.text);
        }
    }

    if (out) *out = rep;
    return first_rc;
}

int kiln_ops_create(kiln_gpu *gpu, kiln_ops_ctx **out) {
    if (!gpu || !out) return -EINVAL;
    *out = NULL;
    kiln_ops_ctx *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) return -ENOMEM;
    ctx->gpu = gpu;
    if (kiln_gpu_vendor(gpu) == KILN_GPU_VENDOR_NVIDIA) {
        struct kiln_gpu_identity id;
        memset(&id, 0, sizeof(id));
        if (kiln_gpu_get_identity(gpu, &id) == 0 && id.compute_units > 0) {
            ctx->nv_sm_count = id.compute_units;
        }
    }
    *out = ctx;
    return 0;
}

void kiln_ops_destroy(kiln_ops_ctx *ctx) {
    if (!ctx) return;
    if (ctx->nv_splitk_buf) kiln_gpu_buffer_free(ctx->nv_splitk_buf);
    for (int i = 0; i < (int)OPS_KID_COUNT; ++i) {
        if (ctx->cache[i]) kiln_gpu_code_object_free(ctx->cache[i]);
    }
    for (int i = 0; i < (int)NV_FAST_KID_COUNT; ++i) {
        if (ctx->nv_fast_cache[i]) kiln_gpu_code_object_free(ctx->nv_fast_cache[i]);
    }
    free(ctx);
}

kiln_gpu *kiln_ops_gpu(const kiln_ops_ctx *ctx) {
    return ctx ? ctx->gpu : NULL;
}

int kiln_ops_sync(kiln_ops_ctx *ctx, uint32_t timeout_ms) {
    if (!ctx || !ctx->gpu) return -EINVAL;
    int r = kiln_gpu_flush(ctx->gpu);
    if (r != 0) return r;
    return kiln_gpu_wait_idle(ctx->gpu, timeout_ms);
}

int ops_get_co(kiln_ops_ctx *ctx, enum kiln_ops_kid kid,
               kiln_gpu_code_object **out_co) {
    if (!ctx || !out_co || (unsigned)kid >= (unsigned)OPS_KID_COUNT) return -EINVAL;
    if (ctx->cache[kid]) {
        *out_co = ctx->cache[kid];
        return 0;
    }

    if (kiln_gpu_vendor(ctx->gpu) == KILN_GPU_VENDOR_NVIDIA) {
        char *owned = NULL;
        const char *src = lookup_nv_kernel_src(kid, &owned);
        if (!src) return -ENOENT;

        struct kiln_ptx_finding findings[4];
        size_t nf = 0;
        int vr = kiln_ptx_validate(src, "sm_121a", findings, 4, &nf);
        if (vr != 0 || nf != 0) {
            free(owned);
            return vr ? vr : -EINVAL;
        }
        kiln_gpu_code_object *co = NULL;
        int r = kiln_gpu_code_object_load(ctx->gpu, src, (uint64_t)strlen(src), &co);
        free(owned);
        if (r != 0) return r;
        ctx->cache[kid] = co;
        *out_co = co;
        return 0;
    }

    char *owned = NULL;
    const char *src = lookup_kernel_src(kid, &owned);
    if (!src) return -ENOENT;

    unsigned char *img = NULL;
    size_t img_sz = 0;
    struct kiln_co_diag diag;
    memset(&diag, 0, sizeof(diag));
    int r = kiln_co_assemble_source(src, &img, &img_sz, &diag);
    free(owned);
    if (r != 0) {
        free(img);
        return r;
    }
    kiln_gpu_code_object *co = NULL;
    r = kiln_gpu_code_object_load(ctx->gpu, img, (uint64_t)img_sz, &co);
    free(img);
    if (r != 0) return r;
    ctx->cache[kid] = co;
    *out_co = co;
    return 0;
}

int ops_launch(kiln_ops_ctx *ctx, enum kiln_ops_kid kid,
               uint32_t wg_x, uint32_t wg_y, uint32_t wg_z,
               uint32_t grid_x, uint32_t grid_y, uint32_t grid_z,
               const void *kernarg, int barrier) {
    if (!ctx || !kernarg || !wg_x || !wg_y || !wg_z || !grid_x || !grid_y || !grid_z)
        return -EINVAL;
    kiln_gpu_code_object *co = NULL;
    int r = ops_get_co(ctx, kid, &co);
    if (r != 0) return r;
    struct kiln_gpu_kernel k = {
        .kernel_index = 0,
        .workgroup_size = { wg_x, wg_y, wg_z },
        .grid_workgroups = { grid_x, grid_y, grid_z },
        .kernarg = kernarg,
        .buffers = NULL,
        .buffer_count = 0,
    };
    return kiln_gpu_launch_kernel_async(ctx->gpu, co, &k, barrier);
}

int ops_launch_nv_fast(kiln_ops_ctx *ctx, enum kiln_nv_fast_kid fkid,
                       uint32_t wg_x, uint32_t wg_y, uint32_t wg_z,
                       uint32_t grid_x, uint32_t grid_y, uint32_t grid_z,
                       const void *kernarg, int barrier) {
    if (!ctx || !kernarg || !wg_x || !wg_y || !wg_z || !grid_x || !grid_y || !grid_z)
        return -EINVAL;
    if ((unsigned)fkid >= (unsigned)NV_FAST_KID_COUNT) return -EINVAL;
    if (kiln_gpu_vendor(ctx->gpu) != KILN_GPU_VENDOR_NVIDIA) return -ENOTSUP;

    kiln_gpu_code_object *co = ctx->nv_fast_cache[fkid];
    if (!co) {
        char *owned = NULL;
        const char *src = ops_nv_fast_kernel_src(fkid, &owned);
        if (!src) return -ENOENT;
        struct kiln_ptx_finding findings[4];
        size_t nf = 0;
        int vr = kiln_ptx_validate(src, "sm_121a", findings, 4, &nf);
        if (vr != 0 || nf != 0) {
            free(owned);
            return vr ? vr : -EINVAL;
        }
        int r = kiln_gpu_code_object_load(ctx->gpu, src, (uint64_t)strlen(src), &co);
        free(owned);
        if (r != 0) return r;
        ctx->nv_fast_cache[fkid] = co;
    }

    struct kiln_gpu_kernel k = {
        .kernel_index = 0,
        .workgroup_size = { wg_x, wg_y, wg_z },
        .grid_workgroups = { grid_x, grid_y, grid_z },
        .kernarg = kernarg,
        .buffers = NULL,
        .buffer_count = 0,
    };
    return kiln_gpu_launch_kernel_async(ctx->gpu, co, &k, barrier);
}
