/* SPDX-License-Identifier: MIT */
/* libkiln_ops Module 7: Extreme Compressed KV-Cache Kernels (CDNA3 / gfx942)
 *   1. TurboQuant / PolarQuant + 1-bit QJL (Google Research, ICLR 2026)
 *      - Bit-exact with salamander-turboquant-qjl (SplitMix64 signs, FWHT,
 *        Gaussian Lloyd-Max 2/3-bit centroids, 1-bit QJL residual sketch,
 *        and in-kernel DuoAttention streaming/retrieval head dispatch).
 *   2. OSCAR (Together AI, ICLR 2026)
 *      - Per-head covariance-aware orthogonal rotation (R_K, R_V) + clipped
 *        asymmetric/symmetric INT2 packing (36 B/vec @ d=128 = 2.25 bpw, 7.1x)
 *        + exact FP16 sink/recent window + fused INT2 FlashAttention decode.
 *   3. 2KB Token / KVBits (Bicsi, Dec 2026)
 *      - Shared cross-layer INT4 latent codes (32-elem blocks = 18 B; e.g.
 *        112 blocks = 2,016 B < 2 KB/token = 64-72x) with cyclic sector
 *        sharding + direct code-space attention (zero BF16 KV unpacking!). */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "ops_internal.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Host Reference Implementations (Bit-exact with GPU kernels & Salamander)
 * ========================================================================= */

static const float k_tq_c2[4] = {
    -1.510418f, -0.452780f, 0.452780f, 1.510418f
};
static const float k_tq_b2[3] = {
    -0.981599f, 0.0f, 0.981599f
};
static const float k_tq_c3[8] = {
    -2.151946f, -1.343909f, -0.756005f, -0.245094f,
     0.245094f,  0.756005f,  1.343909f,  2.151946f
};
static const float k_tq_b3[7] = {
    -1.747927f, -1.049957f, -0.500550f, 0.0f,
     0.500550f,  1.049957f,  1.747927f
};

#define KILN_TQ_SQRT_PI_OVER_2 1.2533141373155002512f
#define KILN_TQ_SQRT_2_OVER_PI 0.79788456080286535588f

static inline void kv_write_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static inline uint16_t kv_read_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void kv_fill_sign_words(uint64_t seed, uint32_t out_u32[8]) {
    for (uint64_t blk = 0; blk < 4; ++blk) {
        uint64_t bits = kiln_kv_splitmix64(seed ^ (blk * 0x517cc1b727220a95ULL));
        out_u32[blk * 2 + 0] = (uint32_t)(bits & 0xffffffffu);
        out_u32[blk * 2 + 1] = (uint32_t)(bits >> 32);
    }
}

static void kv_apply_signs(float *x, uint32_t d, uint64_t seed, float scale) {
    uint32_t i = 0;
    uint64_t blk = 0;
    while (i < d) {
        uint64_t bits = kiln_kv_splitmix64(seed ^ (blk * 0x517cc1b727220a95ULL));
        uint32_t n = (d - i < 64u) ? (d - i) : 64u;
        for (uint32_t b = 0; b < n; ++b) {
            x[i + b] *= ((bits >> b) & 1ULL) ? scale : -scale;
        }
        i += n;
        ++blk;
    }
}

static void kv_fwht_inplace(float *x, uint32_t d) {
    for (uint32_t len = 1; len < d; len <<= 1) {
        uint32_t step = len << 1;
        for (uint32_t i = 0; i < d; i += step) {
            for (uint32_t j = 0; j < len; ++j) {
                float a = x[i + j];
                float b = x[i + j + len];
                x[i + j]       = a + b;
                x[i + j + len] = a - b;
            }
        }
    }
}

static inline uint8_t kv_tq_q2(float z) {
    if (z < k_tq_b2[1]) return (z < k_tq_b2[0]) ? 0u : 1u;
    return (z < k_tq_b2[2]) ? 2u : 3u;
}

static inline uint8_t kv_tq_q3(float z) {
    if (z < k_tq_b3[3]) {
        if (z < k_tq_b3[1]) return (z < k_tq_b3[0]) ? 0u : 1u;
        return (z < k_tq_b3[2]) ? 2u : 3u;
    }
    if (z < k_tq_b3[5]) return (z < k_tq_b3[4]) ? 4u : 5u;
    return (z < k_tq_b3[6]) ? 6u : 7u;
}

int kiln_kv_tq_qjl_pack_cpu(const float *x, uint32_t d, uint32_t bits, bool with_qjl,
                            uint64_t rot_seed, uint64_t jl_seed, uint8_t *dst) {
    if (!x || !dst) return -EINVAL;
    size_t req = kiln_kv_tq_qjl_vec_bytes(d, bits, with_qjl);
    if (req == 0u) return -EINVAL;

    double norm_sq = 0.0;
    for (uint32_t i = 0; i < d; ++i) norm_sq += (double)x[i] * (double)x[i];
    float norm_x = (float)sqrt(norm_sq);
    if (norm_x <= 0.0f || !isfinite(norm_x)) {
        memset(dst, 0, req);
        return 0;
    }

    float u[256];
    float r[256];
    memcpy(u, x, d * sizeof(float));
    kv_apply_signs(u, d, rot_seed, 1.0f);
    kv_fwht_inplace(u, d);
    float inv_sqrt_d = 1.0f / sqrtf((float)d);
    float inv_scale = inv_sqrt_d / norm_x;
    for (uint32_t i = 0; i < d; ++i) u[i] *= inv_scale;

    float sqrt_d = sqrtf((float)d);
    kv_write_u16_le(dst, kiln_kv_f32_to_fp16(norm_x));
    uint8_t *idx_dst = dst + (with_qjl ? 4u : 2u);
    double r_norm_sq = 0.0;

    if (bits == 2u) {
        for (uint32_t i = 0; i < d; i += 4u) {
            uint8_t p = 0;
            for (uint32_t k = 0; k < 4u; ++k) {
                uint8_t q = kv_tq_q2(u[i + k] * sqrt_d);
                p |= (uint8_t)(q << (k * 2u));
                if (with_qjl) {
                    float rv = u[i + k] - k_tq_c2[q] * inv_sqrt_d;
                    r[i + k] = rv;
                    r_norm_sq += (double)rv * (double)rv;
                }
            }
            idx_dst[i / 4u] = p;
        }
    } else {
        uint8_t *out_p = idx_dst;
        for (uint32_t i = 0; i < d; i += 8u) {
            uint32_t w = 0;
            for (uint32_t k = 0; k < 8u; ++k) {
                uint8_t q = kv_tq_q3(u[i + k] * sqrt_d);
                w |= ((uint32_t)q << (k * 3u));
                if (with_qjl) {
                    float rv = u[i + k] - k_tq_c3[q] * inv_sqrt_d;
                    r[i + k] = rv;
                    r_norm_sq += (double)rv * (double)rv;
                }
            }
            out_p[0] = (uint8_t)(w & 0xffu);
            out_p[1] = (uint8_t)((w >> 8) & 0xffu);
            out_p[2] = (uint8_t)((w >> 16) & 0xffu);
            out_p += 3;
        }
    }

    if (with_qjl) {
        float norm_r = (float)sqrt(r_norm_sq);
        kv_write_u16_le(dst + 2u, kiln_kv_f32_to_fp16(norm_r));
        size_t idx_b = (bits == 2u) ? (size_t)(d / 4u) : (size_t)((d * 3u) / 8u);
        uint8_t *qjl_dst = dst + 4u + idx_b;
        if (norm_r <= 0.0f || !isfinite(norm_r)) {
            memset(qjl_dst, 0, d / 8u);
        } else {
            kv_apply_signs(r, d, jl_seed, 1.0f);
            kv_fwht_inplace(r, d);
            for (uint32_t i = 0; i < d; i += 8u) {
                uint8_t sb = 0;
                for (uint32_t k = 0; k < 8u; ++k) {
                    if (r[i + k] >= 0.0f) sb |= (uint8_t)(1u << k);
                }
                qjl_dst[i / 8u] = sb;
            }
        }
    }
    return 0;
}

float kiln_kv_tq_qjl_dot_cpu(const float *q, const uint8_t *packed_k, uint32_t d,
                             uint32_t bits, bool with_qjl,
                             uint64_t rot_seed, uint64_t jl_seed) {
    if (!q || !packed_k || kiln_kv_tq_qjl_vec_bytes(d, bits, with_qjl) == 0u) return 0.0f;
    float norm_x = kiln_kv_fp16_to_f32(kv_read_u16_le(packed_k));
    if (norm_x == 0.0f) return 0.0f;

    float q_rot[256], q_jl[256];
    float inv_sqrt_d = 1.0f / sqrtf((float)d);
    memcpy(q_rot, q, d * sizeof(float));
    kv_apply_signs(q_rot, d, rot_seed, 1.0f);
    kv_fwht_inplace(q_rot, d);
    for (uint32_t i = 0; i < d; ++i) q_rot[i] *= inv_sqrt_d;

    const uint8_t *idx_src = packed_k + (with_qjl ? 4u : 2u);
    float mse_dot = 0.0f;
    if (bits == 2u) {
        for (uint32_t i = 0; i < d; i += 4u) {
            uint8_t p = idx_src[i / 4u];
            mse_dot += q_rot[i + 0] * k_tq_c2[(p >> 0) & 3u]
                     + q_rot[i + 1] * k_tq_c2[(p >> 2) & 3u]
                     + q_rot[i + 2] * k_tq_c2[(p >> 4) & 3u]
                     + q_rot[i + 3] * k_tq_c2[(p >> 6) & 3u];
        }
    } else {
        const uint8_t *ip = idx_src;
        for (uint32_t i = 0; i < d; i += 8u) {
            uint32_t w = (uint32_t)ip[0] | ((uint32_t)ip[1] << 8) | ((uint32_t)ip[2] << 16);
            ip += 3;
            for (uint32_t k = 0; k < 8u; ++k) {
                mse_dot += q_rot[i + k] * k_tq_c3[(w >> (k * 3u)) & 7u];
            }
        }
    }

    float res = norm_x * inv_sqrt_d * mse_dot;
    if (with_qjl) {
        float norm_r = kiln_kv_fp16_to_f32(kv_read_u16_le(packed_k + 2u));
        if (norm_r > 0.0f) {
            memcpy(q_jl, q_rot, d * sizeof(float));
            kv_apply_signs(q_jl, d, jl_seed, 1.0f);
            kv_fwht_inplace(q_jl, d);
            size_t idx_b = (bits == 2u) ? (size_t)(d / 4u) : (size_t)((d * 3u) / 8u);
            const uint8_t *qjl_src = packed_k + 4u + idx_b;
            float qsum = 0.0f;
            for (uint32_t i = 0; i < d; i += 8u) {
                uint8_t sb = qjl_src[i / 8u];
                for (uint32_t k = 0; k < 8u; ++k) {
                    qsum += q_jl[i + k] * (((sb >> k) & 1u) ? 1.0f : -1.0f);
                }
            }
            res += norm_x * norm_r * (KILN_TQ_SQRT_PI_OVER_2 / (float)d) * qsum;
        }
    }
    return res;
}

int kiln_kv_oscar_pack_cpu(const float *x, const float *rot_mat, uint32_t d,
                           float clip_sigma, uint8_t *dst) {
    if (!x || !dst || d == 0u || d > 256u || (d & 3u) != 0u) return -EINVAL;
    float y[256];
    if (rot_mat) {
        for (uint32_t r = 0; r < d; ++r) {
            double acc = 0.0;
            const float *row = rot_mat + (size_t)r * d;
            for (uint32_t c = 0; c < d; ++c) acc += (double)row[c] * (double)x[c];
            y[r] = (float)acc;
        }
    } else {
        memcpy(y, x, d * sizeof(float));
    }

    float lo = y[0], hi = y[0];
    if (clip_sigma > 0.0f) {
        double sum = 0.0, sum2 = 0.0;
        for (uint32_t i = 0; i < d; ++i) {
            sum  += (double)y[i];
            sum2 += (double)y[i] * (double)y[i];
        }
        double mean = sum / (double)d;
        double var  = sum2 / (double)d - mean * mean;
        float sd    = (var > 0.0) ? (float)sqrt(var) : 0.0f;
        lo = (float)mean - clip_sigma * sd;
        hi = (float)mean + clip_sigma * sd;
    } else {
        for (uint32_t i = 1; i < d; ++i) {
            if (y[i] < lo) lo = y[i];
            if (y[i] > hi) hi = y[i];
        }
    }

    float scale = (hi > lo) ? (hi - lo) * (1.0f / 3.0f) : 0.0f;
    uint16_t h_scale = kiln_kv_f32_to_fp16(scale);
    uint16_t h_zero  = kiln_kv_f32_to_fp16(lo);
    kv_write_u16_le(dst + 0, h_scale);
    kv_write_u16_le(dst + 2, h_zero);

    float r_scale = kiln_kv_fp16_to_f32(h_scale);
    float r_zero  = kiln_kv_fp16_to_f32(h_zero);
    float inv_s   = (r_scale > 1e-30f) ? (1.0f / r_scale) : 0.0f;
    uint8_t *qdst = dst + 4;
    for (uint32_t i = 0; i < d; i += 4u) {
        uint8_t p = 0;
        for (uint32_t k = 0; k < 4u; ++k) {
            float fq = (y[i + k] - r_zero) * inv_s;
            int qi = (int)lrintf(fq);
            if (qi < 0) qi = 0;
            if (qi > 3) qi = 3;
            p |= (uint8_t)((uint32_t)qi << (k * 2u));
        }
        qdst[i / 4u] = p;
    }
    return 0;
}

int kiln_kv_oscar_decode_cpu(const float *q, const uint8_t *k_packed,
                             const uint8_t *v_packed, const float *rot_k,
                             const float *rot_v, const uint16_t *k_exact_fp16,
                             const uint16_t *v_exact_fp16, float *out,
                             uint32_t n_head_q, uint32_t n_head_kv,
                             uint32_t n_kv, uint32_t d, float scale,
                             uint32_t n_sink, uint32_t n_recent) {
    if (!q || !k_packed || !v_packed || !out || !n_head_q || !n_head_kv ||
        (n_head_q % n_head_kv) != 0u || d == 0u || d > 256u || (d & 3u) != 0u) {
        return -EINVAL;
    }
    const size_t stride = kiln_kv_oscar_vec_bytes(d);
    const uint32_t gqa = n_head_q / n_head_kv;
    const bool has_exact = (k_exact_fp16 != NULL && v_exact_fp16 != NULL);

    for (uint32_t hq = 0; hq < n_head_q; ++hq) {
        uint32_t hkv = hq / gqa;
        const float *qh = q + (size_t)hq * d;
        const float *rk = rot_k ? (rot_k + (size_t)hkv * d * d) : NULL;
        const float *rv = rot_v ? (rot_v + (size_t)hkv * d * d) : NULL;

        float q_rot[256];
        if (rk) {
            for (uint32_t r = 0; r < d; ++r) {
                double a = 0.0;
                const float *row = rk + (size_t)r * d;
                for (uint32_t c = 0; c < d; ++c) a += (double)row[c] * (double)qh[c];
                q_rot[r] = (float)a;
            }
        } else {
            memcpy(q_rot, qh, d * sizeof(float));
        }

        float acc_rot[256]   = {0};
        float acc_exact[256] = {0};
        float m_max = -INFINITY;
        float l_sum = 0.0f;

        for (uint32_t t = 0; t < n_kv; ++t) {
            bool is_exact = has_exact && (t < n_sink || (n_recent > 0u && t + n_recent >= n_kv));
            float dot = 0.0f;
            if (is_exact) {
                const uint16_t *ke = k_exact_fp16 + ((size_t)hkv * n_kv + t) * d;
                for (uint32_t i = 0; i < d; ++i) dot += qh[i] * kiln_kv_fp16_to_f32(ke[i]);
            } else {
                const uint8_t *kp = k_packed + ((size_t)hkv * n_kv + t) * stride;
                float ks = kiln_kv_fp16_to_f32(kv_read_u16_le(kp + 0));
                float kz = kiln_kv_fp16_to_f32(kv_read_u16_le(kp + 2));
                const uint8_t *kq = kp + 4;
                for (uint32_t i = 0; i < d; i += 4u) {
                    uint8_t p = kq[i / 4u];
                    dot += q_rot[i + 0] * (kz + (float)((p >> 0) & 3u) * ks)
                         + q_rot[i + 1] * (kz + (float)((p >> 2) & 3u) * ks)
                         + q_rot[i + 2] * (kz + (float)((p >> 4) & 3u) * ks)
                         + q_rot[i + 3] * (kz + (float)((p >> 6) & 3u) * ks);
                }
            }
            float logit = dot * scale;
            float m_new = (logit > m_max) ? logit : m_max;
            float alpha = isfinite(m_max) ? expf(m_max - m_new) : 0.0f;
            float w     = expf(logit - m_new);
            l_sum = l_sum * alpha + w;
            m_max = m_new;
            for (uint32_t i = 0; i < d; ++i) {
                acc_rot[i]   *= alpha;
                acc_exact[i] *= alpha;
            }
            if (is_exact) {
                const uint16_t *ve = v_exact_fp16 + ((size_t)hkv * n_kv + t) * d;
                for (uint32_t i = 0; i < d; ++i) acc_exact[i] += w * kiln_kv_fp16_to_f32(ve[i]);
            } else {
                const uint8_t *vp = v_packed + ((size_t)hkv * n_kv + t) * stride;
                float vs = kiln_kv_fp16_to_f32(kv_read_u16_le(vp + 0));
                float vz = kiln_kv_fp16_to_f32(kv_read_u16_le(vp + 2));
                const uint8_t *vq = vp + 4;
                for (uint32_t i = 0; i < d; i += 4u) {
                    uint8_t p = vq[i / 4u];
                    acc_rot[i + 0] += w * (vz + (float)((p >> 0) & 3u) * vs);
                    acc_rot[i + 1] += w * (vz + (float)((p >> 2) & 3u) * vs);
                    acc_rot[i + 2] += w * (vz + (float)((p >> 4) & 3u) * vs);
                    acc_rot[i + 3] += w * (vz + (float)((p >> 6) & 3u) * vs);
                }
            }
        }

        float inv_l = (l_sum > 0.0f) ? (1.0f / l_sum) : 0.0f;
        float *oh = out + (size_t)hq * d;
        for (uint32_t c = 0; c < d; ++c) {
            double v_unrot = 0.0;
            if (rv) {
                for (uint32_t r = 0; r < d; ++r) {
                    v_unrot += (double)rv[(size_t)r * d + c] * (double)acc_rot[r];
                }
            } else {
                v_unrot = (double)acc_rot[c];
            }
            oh[c] = (acc_exact[c] + (float)v_unrot) * inv_l;
        }
    }
    return 0;
}

int kiln_kv_2kb_encode_cpu(const float *z_lat, uint32_t d_lat, uint8_t *dst) {
    if (!z_lat || !dst || d_lat == 0u || (d_lat & 31u) != 0u) return -EINVAL;
    uint32_t nb = d_lat / 32u;
    for (uint32_t b = 0; b < nb; ++b) {
        const float *zb = z_lat + (size_t)b * 32u;
        uint8_t *db = dst + (size_t)b * 18u;
        float amax = 0.0f;
        for (uint32_t k = 0; k < 32u; ++k) {
            float a = fabsf(zb[k]);
            if (a > amax) amax = a;
        }
        float d_blk = amax * (1.0f / 7.0f);
        uint16_t hd = kiln_kv_f32_to_fp16(d_blk);
        kv_write_u16_le(db, hd);
        float rd = kiln_kv_fp16_to_f32(hd);
        float inv_d = (rd > 1e-30f) ? (1.0f / rd) : 0.0f;
        for (uint32_t k = 0; k < 16u; ++k) {
            int q0 = (int)lrintf(zb[k] * inv_d) + 8;
            int q1 = (int)lrintf(zb[k + 16u] * inv_d) + 8;
            if (q0 < 0) q0 = 0; else if (q0 > 15) q0 = 15;
            if (q1 < 0) q1 = 0; else if (q1 > 15) q1 = 15;
            db[2u + k] = (uint8_t)((uint32_t)q0 | ((uint32_t)q1 << 4));
        }
    }
    return 0;
}

int kiln_kv_2kb_decode_cpu(const float *q, const uint8_t *codes_packed,
                           const float *wk_dec, const float *wv_dec,
                           const uint16_t *k_exact_fp16,
                           const uint16_t *v_exact_fp16, float *out,
                           uint32_t n_head_q, uint32_t n_head_kv,
                           uint32_t n_kv, uint32_t d_head, uint32_t d_lat,
                           uint32_t slice_block_off, uint32_t slice_blocks,
                           float scale, uint32_t n_sink, uint32_t n_recent) {
    if (!q || !codes_packed || !wk_dec || !wv_dec || !out || !n_head_q || !n_head_kv ||
        (n_head_q % n_head_kv) != 0u || !d_head || !d_lat || (d_lat & 31u) != 0u ||
        !slice_blocks || slice_blocks > d_lat / 32u) {
        return -EINVAL;
    }
    const uint32_t n_lat_blocks = d_lat / 32u;
    const uint32_t d_slice      = slice_blocks * 32u;
    const size_t tok_stride     = (size_t)n_lat_blocks * 18u;
    const uint32_t gqa          = n_head_q / n_head_kv;
    const bool has_exact        = (k_exact_fp16 != NULL && v_exact_fp16 != NULL);

    float *q_code = (float *)malloc((size_t)d_slice * sizeof(float));
    float *z_code = (float *)malloc((size_t)d_slice * sizeof(float));
    float *acc_ex = (float *)malloc((size_t)d_head  * sizeof(float));
    if (!q_code || !z_code || !acc_ex) {
        free(q_code); free(z_code); free(acc_ex);
        return -ENOMEM;
    }

    for (uint32_t hq = 0; hq < n_head_q; ++hq) {
        uint32_t hkv = hq / gqa;
        const float *qh = q + (size_t)hq * d_head;
        const float *wk = wk_dec + (size_t)hkv * d_slice * d_head;
        const float *wv = wv_dec + (size_t)hkv * d_slice * d_head;

        /* Step 1: Fold linear key decoder into query ONCE: q_code = W_K @ q */
        for (uint32_t j = 0; j < d_slice; ++j) {
            double a = 0.0;
            const float *row = wk + (size_t)j * d_head;
            for (uint32_t m = 0; m < d_head; ++m) a += (double)row[m] * (double)qh[m];
            q_code[j] = (float)a;
            z_code[j] = 0.0f;
        }
        memset(acc_ex, 0, (size_t)d_head * sizeof(float));

        /* Step 2: Direct code-space online-softmax attention (zero BF16 unpack!) */
        float m_max = -INFINITY;
        float l_sum = 0.0f;
        for (uint32_t t = 0; t < n_kv; ++t) {
            bool is_exact = has_exact && (t < n_sink || (n_recent > 0u && t + n_recent >= n_kv));
            float dot = 0.0f;
            if (is_exact) {
                const uint16_t *ke = k_exact_fp16 + ((size_t)hkv * n_kv + t) * d_head;
                for (uint32_t m = 0; m < d_head; ++m) dot += qh[m] * kiln_kv_fp16_to_f32(ke[m]);
            } else {
                const uint8_t *ct = codes_packed + (size_t)t * tok_stride;
                for (uint32_t b = 0; b < slice_blocks; ++b) {
                    uint32_t bp = (slice_block_off + b) % n_lat_blocks;
                    const uint8_t *blk = ct + (size_t)bp * 18u;
                    float bd = kiln_kv_fp16_to_f32(kv_read_u16_le(blk));
                    const float *qb = q_code + (size_t)b * 32u;
                    float bdot = 0.0f;
                    for (uint32_t k = 0; k < 16u; ++k) {
                        uint8_t byte = blk[2u + k];
                        float v0 = (float)((int)(byte & 0x0fu) - 8);
                        float v1 = (float)((int)(byte >> 4) - 8);
                        bdot += qb[k] * v0 + qb[k + 16u] * v1;
                    }
                    dot += bd * bdot;
                }
            }

            float logit = dot * scale;
            float m_new = (logit > m_max) ? logit : m_max;
            float alpha = isfinite(m_max) ? expf(m_max - m_new) : 0.0f;
            float w     = expf(logit - m_new);
            l_sum = l_sum * alpha + w;
            m_max = m_new;
            for (uint32_t j = 0; j < d_slice; ++j) z_code[j] *= alpha;
            for (uint32_t m = 0; m < d_head; ++m)  acc_ex[m] *= alpha;

            if (is_exact) {
                const uint16_t *ve = v_exact_fp16 + ((size_t)hkv * n_kv + t) * d_head;
                for (uint32_t m = 0; m < d_head; ++m) acc_ex[m] += w * kiln_kv_fp16_to_f32(ve[m]);
            } else {
                const uint8_t *ct = codes_packed + (size_t)t * tok_stride;
                for (uint32_t b = 0; b < slice_blocks; ++b) {
                    uint32_t bp = (slice_block_off + b) % n_lat_blocks;
                    const uint8_t *blk = ct + (size_t)bp * 18u;
                    float wbd = w * kiln_kv_fp16_to_f32(kv_read_u16_le(blk));
                    float *zb = z_code + (size_t)b * 32u;
                    for (uint32_t k = 0; k < 16u; ++k) {
                        uint8_t byte = blk[2u + k];
                        zb[k]       += wbd * (float)((int)(byte & 0x0fu) - 8);
                        zb[k + 16u] += wbd * (float)((int)(byte >> 4) - 8);
                    }
                }
            }
        }

        /* Step 3: Project accumulated latent code ONCE: out = (acc_ex + W_V^T @ z_code) / l */
        float inv_l = (l_sum > 0.0f) ? (1.0f / l_sum) : 0.0f;
        float *oh = out + (size_t)hq * d_head;
        for (uint32_t m = 0; m < d_head; ++m) {
            double a = 0.0;
            for (uint32_t j = 0; j < d_slice; ++j) {
                a += (double)wv[(size_t)j * d_head + m] * (double)z_code[j];
            }
            oh[m] = (acc_ex[m] + (float)a) * inv_l;
        }
    }

    free(q_code);
    free(z_code);
    free(acc_ex);
    return 0;
}

/* =========================================================================
 * CDNA3 (gfx942) AMDGCN Kernels (Zero-Hazard, Wave64, PM4_IB Graph-Safe)
 * ========================================================================= */

/* In-place LDS FWHT butterfly over D elements (D in {64, 128, 256})
 * stored at LDS byte offset `lds_base` using 1 Wave64 (lockstep, 0 s_barriers!). */
static void emit_lds_fwht_wave64_safe(struct ops_sb *s, int lds_base, int s_d,
                                      int s_len, int s_half, int v_p, int v_o0,
                                      int v_o1, int v_a, int v_b, int v_sum,
                                      const char *pfx) {
    ops_sb_add(s,
        "  s_mov_b32 s%d, 1\n"
        "  s_lshr_b32 s%d, s%d, 1\n"
        ".L%s_len:\n"
        "  s_cmp_lt_u32 s%d, s%d\n"
        "  s_cbranch_scc0 .L%s_dn\n"
        "  v_mov_b32_e32 v%d, v0\n"
        ".L%s_p:\n"
        "  v_cmp_gt_u32_e32 vcc, s%d, v%d\n"
        "  s_and_saveexec_b64 s[60:61], vcc\n"
        "  s_cbranch_execz .L%s_pnx\n"
        "  s_sub_u32 s62, s%d, 1\n"
        "  v_and_b32_e32 v%d, s62, v%d\n"
        "  v_sub_u32_e32 v%d, v%d, v%d\n"
        "  v_lshlrev_b32_e32 v%d, 1, v%d\n"
        "  v_add_u32_e32 v%d, v%d, v%d\n"
        "  v_add_u32_e32 v%d, s%d, v%d\n"
        "  v_lshlrev_b32_e32 v%d, 2, v%d\n"
        "  v_lshlrev_b32_e32 v%d, 2, v%d\n"
        "  ds_read_b32 v%d, v%d offset:%d\n"
        "  ds_read_b32 v%d, v%d offset:%d\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_add_f32_e32 v%d, v%d, v%d\n"
        "  v_sub_f32_e32 v%d, v%d, v%d\n"
        "  ds_write_b32 v%d, v%d offset:%d\n"
        "  ds_write_b32 v%d, v%d offset:%d\n"
        "  s_waitcnt lgkmcnt(0)\n"
        ".L%s_pnx:\n"
        "  s_mov_b64 exec, s[60:61]\n"
        "  v_add_u32_e32 v%d, 64, v%d\n"
        "  v_cmp_gt_u32_e32 vcc, s%d, v%d\n"
        "  s_and_b64 vcc, exec, vcc\n"
        "  s_cbranch_vccnz .L%s_p\n"
        "  s_lshl_b32 s%d, s%d, 1\n"
        "  s_branch .L%s_len\n"
        ".L%s_dn:\n",
        s_len, s_half, s_d,
        pfx, s_len, s_d, pfx,
        v_p,
        pfx, s_half, v_p, pfx,
        s_len,
        v_o0, v_p,
        v_o1, v_p, v_o0,
        v_o1, v_o1,
        v_o0, v_o1, v_o0,
        v_o1, s_len, v_o0,
        v_o0, v_o0,
        v_o1, v_o1,
        v_a, v_o0, lds_base,
        v_b, v_o1, lds_base,
        v_sum, v_a, v_b,
        v_b,   v_a, v_b,
        v_o0, v_sum, lds_base,
        v_o1, v_b,   lds_base,
        pfx,
        v_p, v_p,
        s_half, v_p, pfx,
        s_len, s_len, pfx, pfx);
}

/* ---- 1. OPS_KID_KV_TQ_QJL_PACK (CDNA3 Wave64) -------------------------- */
struct ka_kv_tq_pack {
    uint64_t src_va;         /* 0x00 [n_tokens, n_head_kv, d] F32 */
    uint64_t dst_va;         /* 0x08 [n_head_kv, n_tokens, vec_bytes] U8 */
    uint32_t n_tokens;       /* 0x10 */
    uint32_t n_head_kv;      /* 0x14 */
    uint32_t d;              /* 0x18 (64, 128, 256) */
    uint32_t bits;           /* 0x1C (2 or 3) */
    uint32_t with_qjl;       /* 0x20 (0 or 1) */
    uint32_t vec_bytes;      /* 0x24 */
    float    sqrt_d;         /* 0x28 */
    float    inv_sqrt_d;     /* 0x2C */
    uint32_t rot_m[8];       /* 0x30..0x4C precomputed SplitMix64 sign bits (256 bits) */
    uint32_t jl_m[8];        /* 0x50..0x6C precomputed SplitMix64 sign bits (256 bits) */
};

static char *gen_kv_tq_qjl_pack(void) {
    /* Grid = {n_tokens, n_head_kv, 1}, WG = {64, 1, 1}, LDS = 2048 B:
     *   LDS[0..1023]    : u_buf[256] (F32)
     *   LDS[1024..2047] : r_buf[256] (F32) / q_idx[256] (U32) */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_kv_tq_qjl_pack\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 32\n  .sgprs 72\n  .lds 2048\n  .kernarg_size 112\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* src_va[4:5], dst_va[6:7] */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* n_tok(8), n_hkv(9), d(10), bits(11) */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* with_qjl(12), vec_bytes(13), sqrt_d(14), inv_sqrt_d(15) */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* rot_m[0..3] */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x40\n" /* rot_m[4..7] */
        "  s_load_dwordx4 s[24:27], s[0:1], 0x50\n" /* jl_m[0..3] */
        "  s_load_dwordx4 s[28:31], s[0:1], 0x60\n" /* jl_m[4..7] */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; src_ptr = src_va + ((tok*n_hkv + hkv)*d)*4\n"
        "  s_mul_i32 s32, s2, s9\n"
        "  s_add_u32 s32, s32, s3\n"
        "  s_mul_i32 s32, s32, s10\n"
        "  s_lshl_b32 s33, s32, 2\n"
        "  s_lshr_b32 s34, s32, 30\n"
        "  s_add_u32  s4, s4, s33\n"
        "  s_addc_u32 s5, s5, s34\n"
        "  ; dst_ptr = dst_va + (hkv*n_tok + tok)*vec_bytes\n"
        "  s_mul_i32 s32, s3, s8\n"
        "  s_add_u32 s32, s32, s2\n"
        "  s_mul_i32    s33, s32, s13\n"
        "  s_mul_hi_u32 s34, s32, s13\n"
        "  s_add_u32  s6, s6, s33\n"
        "  s_addc_u32 s7, s7, s34\n"
        "  ; Load x[0..d-1] into LDS[0..4*d-1], apply rot signs, accumulate norm_sq in v10\n"
        "  v_mov_b32_e32 v10, 0\n"
        "  s_mov_b32 s36, 0\n"                 /* chunk = 0, 64, 128, 192 */
        ".Ltp_ld:\n"
        "  s_cmp_lt_u32 s36, s10\n"
        "  s_cbranch_scc0 .Ltp_ld_dn\n"
        "  v_add_u32_e32 v1, s36, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  global_load_dword v3, v2, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_fmac_f32_e32 v10, v3, v3\n"
        "  ; Select rot sign bit for lane v0 in chunk (s36 >> 6)\n"
        "  s_lshr_b32 s37, s36, 6\n"
        "  s_mov_b32 s38, s16\n  s_mov_b32 s39, s17\n"
        "  s_cmp_eq_u32 s37, 1\n  s_cbranch_scc0 .Ltp_rm2\n"
        "  s_mov_b32 s38, s18\n  s_mov_b32 s39, s19\n  s_branch .Ltp_rmok\n"
        ".Ltp_rm2:\n"
        "  s_cmp_eq_u32 s37, 2\n  s_cbranch_scc0 .Ltp_rm3\n"
        "  s_mov_b32 s38, s20\n  s_mov_b32 s39, s21\n  s_branch .Ltp_rmok\n"
        ".Ltp_rm3:\n"
        "  s_cmp_eq_u32 s37, 3\n  s_cbranch_scc0 .Ltp_rmok\n"
        "  s_mov_b32 s38, s22\n  s_mov_b32 s39, s23\n"
        ".Ltp_rmok:\n"
        "  v_cmp_gt_u32_e32 vcc, 32, v0\n"
        "  v_mov_b32_e32 v4, s38\n"
        "  v_cndmask_b32_e32 v4, s39, v4, vcc\n" /* word for low/high 32 lanes */
        "  v_and_b32_e32 v5, 31, v0\n"
        "  v_lshrrev_b32_e32 v4, v5, v4\n"
        "  v_and_b32_e32 v4, 1, v4\n"
        "  v_cmp_eq_u32_e32 vcc, 1, v4\n"
        "  v_xor_b32_e32 v6, 0x80000000, v3\n"
        "  v_cndmask_b32_e32 v3, v6, v3, vcc\n"
        "  ds_write_b32 v2, v3 offset:0\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s36, s36, 64\n"
        "  s_branch .Ltp_ld\n"
        ".Ltp_ld_dn:\n");
    ops_emit_wave64_sum_f32(&s, 10, 40);
    ops_sb_add(&s,
        "  ; v10 = norm_x = sqrt(norm_sq)\n"
        "  v_sqrt_f32_e32 v10, v10\n  s_nop 1\n"
        "  v_readlane_b32 s40, v10, 0\n"        /* s40 = norm_x */
        "  ; Write FP16(norm_x) at dst+0 (lane 0)\n"
        "  v_cvt_f16_f32_e32 v11, v10\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n"
        "  s_and_saveexec_b64 s[60:61], vcc\n"
        "  v_mov_b32_e32 v2, 0\n"
        "  global_store_short v2, v11, s[6:7]\n"
        "  s_mov_b64 exec, s[60:61]\n");
    /* FWHT on LDS[0..4*d-1] */
    emit_lds_fwht_wave64_safe(&s, 0, 10, 42, 43, 1, 2, 3, 4, 5, 6, "tpw");
    ops_sb_add(&s,
        "  ; Normalize u_i *= inv_sqrt_d / max(norm_x, 1e-30), quantize to 2/3-bit, compute r_i & r_norm_sq\n"
        "  v_max_f32_e32 v12, 0x0d800000, v10\n" /* max(norm_x, ~1e-30) */
        "  v_rcp_f32_e32 v12, v12\n  s_nop 0\n"
        "  v_mul_f32_e32 v13, s15, v12\n"        /* inv_norm_rot = inv_sqrt_d / norm_x */
        "  v_mov_b32_e32 v14, 0\n"               /* r_norm_sq */
        "  s_mov_b32 s36, 0\n"
        ".Ltp_q:\n"
        "  s_cmp_lt_u32 s36, s10\n"
        "  s_cbranch_scc0 .Ltp_q_dn\n"
        "  v_add_u32_e32 v1, s36, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:0\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_mul_f32_e32 v3, v3, v13\n"          /* u_i */
        "  v_mul_f32_e32 v4, s14, v3\n"          /* z = u_i * sqrt_d */
        "  s_cmp_eq_u32 s11, 2\n"
        "  s_cbranch_scc0 .Ltp_q3\n"
        "  ; 2-bit Lloyd-Max quantize: b2 = {-0.981599, 0.0, +0.981599}\n"
        "  v_mov_b32_e32 v5, 0\n"
        "  v_mov_b32_e32 v6, 0xbfc15564\n"       /* -1.510418 */
        "  v_cmp_le_f32_e32 vcc, 0xbf7b4a33, v4\n" /* z >= -0.981599 */
        "  v_mov_b32_e32 v7, 1\n  v_cndmask_b32_e32 v5, v5, v7, vcc\n"
        "  v_mov_b32_e32 v7, 0xbee7d378\n"       /* -0.452780 */
        "  v_cndmask_b32_e32 v6, v6, v7, vcc\n"
        "  v_cmp_le_f32_e32 vcc, 0, v4\n"        /* z >= 0.0 */
        "  v_mov_b32_e32 v7, 2\n  v_cndmask_b32_e32 v5, v5, v7, vcc\n"
        "  v_mov_b32_e32 v7, 0x3ee7d378\n"       /* +0.452780 */
        "  v_cndmask_b32_e32 v6, v6, v7, vcc\n"
        "  v_cmp_le_f32_e32 vcc, 0x3f7b4a33, v4\n" /* z >= +0.981599 */
        "  v_mov_b32_e32 v7, 3\n  v_cndmask_b32_e32 v5, v5, v7, vcc\n"
        "  v_mov_b32_e32 v7, 0x3fc15564\n"       /* +1.510418 */
        "  v_cndmask_b32_e32 v6, v6, v7, vcc\n"
        "  s_branch .Ltp_qst\n"
        ".Ltp_q3:\n"
        "  ; 3-bit Lloyd-Max quantize: 8 centroids\n"
        "  v_mov_b32_e32 v5, 0\n"
        "  v_mov_b32_e32 v6, 0xc009b98f\n"       /* -2.151946 */
        "  v_cmp_le_f32_e32 vcc, 0xbfdfbc1a, v4\n" /* -1.747927 */
        "  v_mov_b32_e32 v7, 1\n  v_cndmask_b32_e32 v5, v5, v7, vcc\n"
        "  v_mov_b32_e32 v7, 0xbfac053c\n"       /* -1.343909 */
        "  v_cndmask_b32_e32 v6, v6, v7, vcc\n"
        "  v_cmp_le_f32_e32 vcc, 0xbf8664bd, v4\n" /* -1.049957 */
        "  v_mov_b32_e32 v7, 2\n  v_cndmask_b32_e32 v5, v5, v7, vcc\n"
        "  v_mov_b32_e32 v7, 0xbf418987\n"       /* -0.756005 */
        "  v_cndmask_b32_e32 v6, v6, v7, vcc\n"
        "  v_cmp_le_f32_e32 vcc, 0xbf00240b, v4\n" /* -0.500550 */
        "  v_mov_b32_e32 v7, 3\n  v_cndmask_b32_e32 v5, v5, v7, vcc\n"
        "  v_mov_b32_e32 v7, 0xbe7afb9e\n"       /* -0.245094 */
        "  v_cndmask_b32_e32 v6, v6, v7, vcc\n"
        "  v_cmp_le_f32_e32 vcc, 0, v4\n"
        "  v_mov_b32_e32 v7, 4\n  v_cndmask_b32_e32 v5, v5, v7, vcc\n"
        "  v_mov_b32_e32 v7, 0x3e7afb9e\n"       /* +0.245094 */
        "  v_cndmask_b32_e32 v6, v6, v7, vcc\n"
        "  v_cmp_le_f32_e32 vcc, 0x3f00240b, v4\n" /* +0.500550 */
        "  v_mov_b32_e32 v7, 5\n  v_cndmask_b32_e32 v5, v5, v7, vcc\n"
        "  v_mov_b32_e32 v7, 0x3f418987\n"       /* +0.756005 */
        "  v_cndmask_b32_e32 v6, v6, v7, vcc\n"
        "  v_cmp_le_f32_e32 vcc, 0x3f8664bd, v4\n" /* +1.049957 */
        "  v_mov_b32_e32 v7, 6\n  v_cndmask_b32_e32 v5, v5, v7, vcc\n"
        "  v_mov_b32_e32 v7, 0x3fac053c\n"       /* +1.343909 */
        "  v_cndmask_b32_e32 v6, v6, v7, vcc\n"
        "  v_cmp_le_f32_e32 vcc, 0x3fdfbc1a, v4\n" /* +1.747927 */
        "  v_mov_b32_e32 v7, 7\n  v_cndmask_b32_e32 v5, v5, v7, vcc\n"
        "  v_mov_b32_e32 v7, 0x4009b98f\n"       /* +2.151946 */
        "  v_cndmask_b32_e32 v6, v6, v7, vcc\n");
    ops_sb_add(&s,
        ".Ltp_qst:\n"
        "  ; Store q_idx to LDS[1024 + i*4], residual r_i = u_i - c*inv_sqrt_d to LDS[0 + i*4]\n"
        "  ds_write_b32 v2, v5 offset:1024\n"
        "  v_mul_f32_e32 v6, s15, v6\n"
        "  v_sub_f32_e32 v8, v3, v6\n"
        "  v_fmac_f32_e32 v14, v8, v8\n"
        "  ds_write_b32 v2, v8 offset:0\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s36, s36, 64\n"
        "  s_branch .Ltp_q\n"
        ".Ltp_q_dn:\n"
        "  ; Pack 2-bit or 3-bit indices from LDS[1024..] -> dst + (with_qjl ? 4 : 2)\n"
        "  s_cmp_eq_u32 s12, 0\n"
        "  s_cselect_b32 s44, 2, 4\n"           /* idx_off */
        "  s_cmp_eq_u32 s11, 2\n"
        "  s_cbranch_scc0 .Ltp_pk3\n"
        "  ; 2-bit pack: d/4 <= 64 bytes -> 1 lane per byte!\n"
        "  s_lshr_b32 s45, s10, 2\n"
        "  v_cmp_gt_u32_e32 vcc, s45, v0\n"
        "  s_and_saveexec_b64 s[60:61], vcc\n"
        "  v_lshlrev_b32_e32 v2, 4, v0\n"        /* byte*4*4 = byte*16 */
        "  ds_read_b32 v3, v2 offset:1024\n"
        "  ds_read_b32 v4, v2 offset:1028\n"
        "  ds_read_b32 v5, v2 offset:1032\n"
        "  ds_read_b32 v6, v2 offset:1036\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_lshlrev_b32_e32 v4, 2, v4\n"
        "  v_lshlrev_b32_e32 v5, 4, v5\n"
        "  v_lshlrev_b32_e32 v6, 6, v6\n"
        "  v_or_b32_e32 v3, v3, v4\n"
        "  v_or_b32_e32 v5, v5, v6\n"
        "  v_or_b32_e32 v3, v3, v5\n"
        "  v_add_u32_e32 v1, s44, v0\n"
        "  global_store_byte v1, v3, s[6:7]\n"
        "  s_mov_b64 exec, s[60:61]\n"
        "  s_branch .Ltp_qjl\n");
    ops_sb_add(&s,
        ".Ltp_pk3:\n"
        "  ; 3-bit pack: d/8 <= 32 groups (3 bytes/group) -> 1 lane per group!\n"
        "  s_lshr_b32 s45, s10, 3\n"
        "  v_cmp_gt_u32_e32 vcc, s45, v0\n"
        "  s_and_saveexec_b64 s[60:61], vcc\n"
        "  v_lshlrev_b32_e32 v2, 5, v0\n"        /* group * 32 B in LDS */
        "  ds_read_b32 v3,  v2 offset:1024\n"
        "  ds_read_b32 v4,  v2 offset:1028\n"
        "  ds_read_b32 v5,  v2 offset:1032\n"
        "  ds_read_b32 v6,  v2 offset:1036\n"
        "  ds_read_b32 v7,  v2 offset:1040\n"
        "  ds_read_b32 v8,  v2 offset:1044\n"
        "  ds_read_b32 v9,  v2 offset:1048\n"
        "  ds_read_b32 v15, v2 offset:1052\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_lshlrev_b32_e32 v4,  3,  v4\n"
        "  v_lshlrev_b32_e32 v5,  6,  v5\n"
        "  v_lshlrev_b32_e32 v6,  9,  v6\n"
        "  v_lshlrev_b32_e32 v7,  12, v7\n"
        "  v_lshlrev_b32_e32 v8,  15, v8\n"
        "  v_lshlrev_b32_e32 v9,  18, v9\n"
        "  v_lshlrev_b32_e32 v15, 21, v15\n"
        "  v_or_b32_e32 v3, v3, v4\n  v_or_b32_e32 v5, v5, v6\n"
        "  v_or_b32_e32 v7, v7, v8\n  v_or_b32_e32 v9, v9, v15\n"
        "  v_or_b32_e32 v3, v3, v5\n  v_or_b32_e32 v7, v7, v9\n"
        "  v_or_b32_e32 v3, v3, v7\n"
        "  v_mul_lo_u32 v1, 3, v0\n"
        "  v_add_u32_e32 v1, s44, v1\n"
        "  global_store_byte v1, v3, s[6:7] offset:0\n"
        "  v_lshrrev_b32_e32 v4, 8, v3\n"
        "  global_store_byte v1, v4, s[6:7] offset:1\n"
        "  v_lshrrev_b32_e32 v5, 16, v3\n"
        "  global_store_byte v1, v5, s[6:7] offset:2\n"
        "  s_mov_b64 exec, s[60:61]\n"
        ".Ltp_qjl:\n"
        "  s_cmp_eq_u32 s12, 0\n"
        "  s_cbranch_scc1 .Ltp_exit\n");
    ops_emit_wave64_sum_f32(&s, 14, 46);
    ops_sb_add(&s,
        "  v_sqrt_f32_e32 v14, v14\n  s_nop 0\n"
        "  v_cvt_f16_f32_e32 v15, v14\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n"
        "  s_and_saveexec_b64 s[60:61], vcc\n"
        "  v_mov_b32_e32 v2, 2\n"
        "  global_store_short v2, v15, s[6:7]\n"
        "  s_mov_b64 exec, s[60:61]\n"
        "  ; Apply jl_m signs to r_buf in LDS[0..4*d-1]\n"
        "  s_mov_b32 s36, 0\n"
        ".Ltp_jls:\n"
        "  s_cmp_lt_u32 s36, s10\n"
        "  s_cbranch_scc0 .Ltp_jls_dn\n"
        "  v_add_u32_e32 v1, s36, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:0\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshr_b32 s37, s36, 6\n"
        "  s_mov_b32 s38, s24\n  s_mov_b32 s39, s25\n"
        "  s_cmp_eq_u32 s37, 1\n  s_cbranch_scc0 .Ltp_jm2\n"
        "  s_mov_b32 s38, s26\n  s_mov_b32 s39, s27\n  s_branch .Ltp_jmok\n"
        ".Ltp_jm2:\n"
        "  s_cmp_eq_u32 s37, 2\n  s_cbranch_scc0 .Ltp_jm3\n"
        "  s_mov_b32 s38, s28\n  s_mov_b32 s39, s29\n  s_branch .Ltp_jmok\n"
        ".Ltp_jm3:\n"
        "  s_cmp_eq_u32 s37, 3\n  s_cbranch_scc0 .Ltp_jmok\n"
        "  s_mov_b32 s38, s30\n  s_mov_b32 s39, s31\n"
        ".Ltp_jmok:\n"
        "  v_cmp_gt_u32_e32 vcc, 32, v0\n"
        "  v_mov_b32_e32 v4, s38\n"
        "  v_cndmask_b32_e32 v4, s39, v4, vcc\n"
        "  v_and_b32_e32 v5, 31, v0\n"
        "  v_lshrrev_b32_e32 v4, v5, v4\n"
        "  v_and_b32_e32 v4, 1, v4\n"
        "  v_cmp_eq_u32_e32 vcc, 1, v4\n"
        "  v_xor_b32_e32 v6, 0x80000000, v3\n"
        "  v_cndmask_b32_e32 v3, v6, v3, vcc\n"
        "  ds_write_b32 v2, v3 offset:0\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s36, s36, 64\n"
        "  s_branch .Ltp_jls\n"
        ".Ltp_jls_dn:\n");
    emit_lds_fwht_wave64_safe(&s, 0, 10, 42, 43, 1, 2, 3, 4, 5, 6, "tpj");
    ops_sb_add(&s,
        "  ; Pack d/8 QJL sign bytes (bit k = (r[i+k] >= 0.0f) ? 1 : 0) at dst + 4 + idx_bytes\n"
        "  s_lshr_b32 s45, s10, 2\n"
        "  s_lshr_b32 s46, s10, 3\n"
        "  s_add_u32  s47, s45, s46\n"           /* 3*d/8 */
        "  s_cmp_eq_u32 s11, 2\n"
        "  s_cselect_b32 s45, s45, s47\n"        /* idx_bytes */
        "  s_add_u32 s45, s45, 4\n"              /* qjl_off */
        "  v_cmp_gt_u32_e32 vcc, s46, v0\n"      /* lane < d/8 (<= 32) */
        "  s_and_saveexec_b64 s[60:61], vcc\n"
        "  v_lshlrev_b32_e32 v2, 5, v0\n"        /* byte * 8 * 4 */
        "  v_mov_b32_e32 v3, 0\n"
        "  s_mov_b32 s48, 0\n"
        ".Ltp_jlp:\n"
        "  s_cmp_lt_u32 s48, 8\n"
        "  s_cbranch_scc0 .Ltp_jlst\n"
        "  s_lshl_b32 s49, s48, 2\n"
        "  v_add_u32_e32 v4, s49, v2\n"
        "  ds_read_b32 v5, v4 offset:0\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_cmp_le_f32_e32 vcc, 0, v5\n"        /* r >= 0.0f */
        "  v_mov_b32_e32 v6, 1\n"
        "  v_lshlrev_b32_e32 v6, s48, v6\n"
        "  v_or_b32_e32 v7, v3, v6\n"
        "  v_cndmask_b32_e32 v3, v3, v7, vcc\n"
        "  s_add_u32 s48, s48, 1\n"
        "  s_branch .Ltp_jlp\n"
        ".Ltp_jlst:\n"
        "  v_add_u32_e32 v1, s45, v0\n"
        "  global_store_byte v1, v3, s[6:7]\n"
        "  s_mov_b64 exec, s[60:61]\n"
        ".Ltp_exit:\n"
        "  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 2. OPS_KID_KV_TQ_QJL_DECODE (CDNA3 Wave64) ------------------------ */
struct ka_kv_tq_decode {
    uint64_t q_va;           /* 0x00 [n_head_q, d] F32 */
    uint64_t k_va;           /* 0x08 [n_head_kv, n_kv, k_stride] U8 */
    uint64_t v_va;           /* 0x10 [n_head_kv, n_kv, v_stride] U8 (or FP16 V) */
    uint64_t duo_va;         /* 0x18 optional [n_head_kv] U8 */
    uint64_t out_va;         /* 0x20 [n_head_q, d] F32 */
    uint32_t gqa_ratio;      /* 0x28 */
    uint32_t n_kv;           /* 0x2C */
    uint32_t d;              /* 0x30 (64, 128, 256) */
    uint32_t flags;          /* 0x34 bit0=k3b, bit1=v3b, bit2=k_qjl, bit3=v_qjl, bit4=v_fp16, bit5=has_duo */
    uint32_t k_stride;       /* 0x38 */
    uint32_t v_stride;       /* 0x3C */
    float    scale;          /* 0x40 */
    float    inv_sqrt_d;     /* 0x44 */
    float    qjl_k_coeff;    /* 0x48 sqrt(pi/2) / d */
    float    qjl_v_coeff;    /* 0x4C sqrt(2/pi) / d */
    uint32_t duo_sink;       /* 0x50 */
    uint32_t duo_win;        /* 0x54 */
    uint32_t rot_m[8];       /* 0x58..0x74 */
    uint32_t jl_m[8];        /* 0x78..0x94 */
};

/* Helper: emit centroid decode from 2/3-bit code in `v_code` (0..7) -> F32 in `v_val` */
static void emit_tq_centroid_decode(struct ops_sb *s, int s_is3b, int v_code, int v_val, int v_tmp, const char *pfx) {
    ops_sb_add(s,
        "  s_cmp_eq_u32 s%d, 0\n"
        "  s_cbranch_scc0 .L%s_c3\n"
        "  v_mov_b32_e32 v%d, 0xbfc15564\n"      /* -1.510418 */
        "  v_cmp_eq_u32_e32 vcc, 1, v%d\n"
        "  v_mov_b32_e32 v%d, 0xbee7d378\n"      /* -0.452780 */
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 2, v%d\n"
        "  v_mov_b32_e32 v%d, 0x3ee7d378\n"      /* +0.452780 */
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 3, v%d\n"
        "  v_mov_b32_e32 v%d, 0x3fc15564\n"      /* +1.510418 */
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  s_branch .L%s_cdn\n"
        ".L%s_c3:\n"
        "  v_mov_b32_e32 v%d, 0xc009b98f\n"      /* -2.151946 */
        "  v_cmp_eq_u32_e32 vcc, 1, v%d\n"
        "  v_mov_b32_e32 v%d, 0xbfac053c\n"      /* -1.343909 */
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 2, v%d\n"
        "  v_mov_b32_e32 v%d, 0xbf418987\n"      /* -0.756005 */
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 3, v%d\n"
        "  v_mov_b32_e32 v%d, 0xbe7afb9e\n"      /* -0.245094 */
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 4, v%d\n"
        "  v_mov_b32_e32 v%d, 0x3e7afb9e\n"      /* +0.245094 */
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 5, v%d\n"
        "  v_mov_b32_e32 v%d, 0x3f418987\n"      /* +0.756005 */
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 6, v%d\n"
        "  v_mov_b32_e32 v%d, 0x3fac053c\n"      /* +1.343909 */
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 7, v%d\n"
        "  v_mov_b32_e32 v%d, 0x4009b98f\n"      /* +2.151946 */
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        ".L%s_cdn:\n",
        s_is3b, pfx,
        v_val,
        v_code, v_tmp, v_val, v_val, v_tmp,
        v_code, v_tmp, v_val, v_val, v_tmp,
        v_code, v_tmp, v_val, v_val, v_tmp,
        pfx, pfx,
        v_val,
        v_code, v_tmp, v_val, v_val, v_tmp,
        v_code, v_tmp, v_val, v_val, v_tmp,
        v_code, v_tmp, v_val, v_val, v_tmp,
        v_code, v_tmp, v_val, v_val, v_tmp,
        v_code, v_tmp, v_val, v_val, v_tmp,
        v_code, v_tmp, v_val, v_val, v_tmp,
        v_code, v_tmp, v_val, v_val, v_tmp,
        pfx);
}

static char *gen_kv_tq_qjl_decode(void) {
    /* Grid = {n_head_q, 1, 1}, WG = {64, 1, 1}, LDS = 4096 B:
     *   LDS[0..1023]    : q_rot[256]
     *   LDS[1024..2047] : q_jl[256]
     *   LDS[2048..3071] : acc_rot[256] (or acc_fp16)
     *   LDS[3072..4095] : acc_jl[256] */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_kv_tq_qjl_decode\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 40\n  .sgprs 88\n  .lds 4096\n  .kernarg_size 152\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* q_va[4:5], k_va[6:7] */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* v_va[8:9], duo_va[10:11] */
        "  s_load_dwordx2 s[12:13], s[0:1], 0x20\n" /* out_va[12:13] */
        "  s_load_dwordx2 s[14:15], s[0:1], 0x28\n" /* gqa(14), n_kv(15) */
        "  s_load_dwordx2 s[16:17], s[0:1], 0x30\n" /* d(16), flags(17) */
        "  s_load_dwordx2 s[18:19], s[0:1], 0x38\n" /* k_str(18), v_str(19) */
        "  s_load_dwordx2 s[20:21], s[0:1], 0x40\n" /* scale(20), inv_sqrt_d(21) */
        "  s_load_dwordx2 s[22:23], s[0:1], 0x48\n" /* qjl_kc(22), qjl_vc(23) */
        "  s_load_dwordx2 s[24:25], s[0:1], 0x50\n" /* duo_sink(24), duo_win(25) */
        "  s_load_dwordx2 s[26:27], s[0:1], 0x58\n" /* rot_m[0..1] */
        "  s_load_dwordx2 s[28:29], s[0:1], 0x60\n" /* rot_m[2..3] */
        "  s_load_dwordx2 s[30:31], s[0:1], 0x68\n" /* rot_m[4..5] */
        "  s_load_dwordx2 s[32:33], s[0:1], 0x70\n" /* rot_m[6..7] */
        "  s_load_dwordx2 s[34:35], s[0:1], 0x78\n" /* jl_m[0..1] */
        "  s_load_dwordx2 s[36:37], s[0:1], 0x80\n" /* jl_m[2..3] */
        "  s_load_dwordx2 s[38:39], s[0:1], 0x88\n" /* jl_m[4..5] */
        "  s_load_dwordx2 s[40:41], s[0:1], 0x90\n" /* jl_m[6..7] */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; hkv = hq / gqa_ratio (integer loop, gqa <= 32)\n"
        "  s_mov_b32 s42, 0\n  s_mov_b32 s43, s2\n"
        ".Ltd_div:\n"
        "  s_cmp_ge_u32 s43, s14\n"
        "  s_cbranch_scc0 .Ltd_divd\n"
        "  s_sub_u32 s43, s43, s14\n  s_add_u32 s42, s42, 1\n  s_branch .Ltd_div\n"
        ".Ltd_divd:\n"
        "  ; Check duo_is_streaming[hkv] -> s44 (0 or 1)\n"
        "  s_mov_b32 s44, 0\n"
        "  s_and_b32 s45, s17, 32\n"
        "  s_cmp_eq_u32 s45, 0\n"
        "  s_cbranch_scc1 .Ltd_noduo\n"
        "  v_mov_b32_e32 v1, s42\n"
        "  global_load_ubyte v2, v1, s[10:11]\n"
        "  s_waitcnt vmcnt(0)\n  s_nop 1\n"
        "  v_readlane_b32 s44, v2, 0\n"
        ".Ltd_noduo:\n"
        "  ; Advance q_va & out_va by hq * d * 4; k_va & v_va by hkv * n_kv * stride\n"
        "  s_mul_i32 s45, s2, s16\n  s_lshl_b32 s45, s45, 2\n"
        "  s_add_u32 s4, s4, s45\n  s_addc_u32 s5, s5, 0\n"
        "  s_add_u32 s12, s12, s45\n  s_addc_u32 s13, s13, 0\n"
        "  s_mul_i32 s45, s42, s15\n"
        "  s_mul_i32 s46, s45, s18\n  s_mul_hi_u32 s47, s45, s18\n"
        "  s_add_u32 s6, s6, s46\n  s_addc_u32 s7, s7, s47\n"
        "  s_mul_i32 s46, s45, s19\n  s_mul_hi_u32 s47, s45, s19\n"
        "  s_add_u32 s8, s8, s46\n  s_addc_u32 s9, s9, s47\n"
        "  ; Load q[0..d-1] with rot_m signs -> LDS[0..], zero acc_rot & acc_jl\n"
        "  v_mov_b32_e32 v30, 0\n"
        "  s_mov_b32 s48, 0\n"
        ".Ltd_qld:\n"
        "  s_cmp_lt_u32 s48, s16\n"
        "  s_cbranch_scc0 .Ltd_qld_dn\n"
        "  v_add_u32_e32 v1, s48, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  global_load_dword v3, v2, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  s_lshr_b32 s49, s48, 6\n"
        "  s_mov_b32 s50, s26\n  s_mov_b32 s51, s27\n"
        "  s_cmp_eq_u32 s49, 1\n  s_cbranch_scc0 .Ltd_rm2\n"
        "  s_mov_b32 s50, s28\n  s_mov_b32 s51, s29\n  s_branch .Ltd_rmok\n"
        ".Ltd_rm2:\n"
        "  s_cmp_eq_u32 s49, 2\n  s_cbranch_scc0 .Ltd_rm3\n"
        "  s_mov_b32 s50, s30\n  s_mov_b32 s51, s31\n  s_branch .Ltd_rmok\n"
        ".Ltd_rm3:\n"
        "  s_cmp_eq_u32 s49, 3\n  s_cbranch_scc0 .Ltd_rmok\n"
        "  s_mov_b32 s50, s32\n  s_mov_b32 s51, s33\n"
        ".Ltd_rmok:\n"
        "  v_cmp_gt_u32_e32 vcc, 32, v0\n"
        "  v_mov_b32_e32 v4, s50\n"
        "  v_cndmask_b32_e32 v4, s51, v4, vcc\n"
        "  v_and_b32_e32 v5, 31, v0\n"
        "  v_lshrrev_b32_e32 v4, v5, v4\n"
        "  v_and_b32_e32 v4, 1, v4\n"
        "  v_cmp_eq_u32_e32 vcc, 1, v4\n"
        "  v_xor_b32_e32 v6, 0x80000000, v3\n"
        "  v_cndmask_b32_e32 v3, v6, v3, vcc\n"
        "  ds_write_b32 v2, v3  offset:0\n"
        "  ds_write_b32 v2, v30 offset:2048\n"
        "  ds_write_b32 v2, v30 offset:3072\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s48, s48, 64\n"
        "  s_branch .Ltd_qld\n"
        ".Ltd_qld_dn:\n");
    emit_lds_fwht_wave64_safe(&s, 0, 16, 48, 49, 1, 2, 3, 4, 5, 6, "tdq");
    ops_sb_add(&s,
        "  ; Scale q_rot *= inv_sqrt_d and prepare q_jl = S * q_rot in LDS[1024..]\n"
        "  s_mov_b32 s48, 0\n"
        ".Ltd_qsc:\n"
        "  s_cmp_lt_u32 s48, s16\n"
        "  s_cbranch_scc0 .Ltd_qsc_dn\n"
        "  v_add_u32_e32 v1, s48, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:0\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_mul_f32_e32 v3, s21, v3\n"
        "  ds_write_b32 v2, v3 offset:0\n"
        "  s_lshr_b32 s49, s48, 6\n"
        "  s_mov_b32 s50, s34\n  s_mov_b32 s51, s35\n"
        "  s_cmp_eq_u32 s49, 1\n  s_cbranch_scc0 .Ltd_jm2\n"
        "  s_mov_b32 s50, s36\n  s_mov_b32 s51, s37\n  s_branch .Ltd_jmok\n"
        ".Ltd_jm2:\n"
        "  s_cmp_eq_u32 s49, 2\n  s_cbranch_scc0 .Ltd_jm3\n"
        "  s_mov_b32 s50, s38\n  s_mov_b32 s51, s39\n  s_branch .Ltd_jmok\n"
        ".Ltd_jm3:\n"
        "  s_cmp_eq_u32 s49, 3\n  s_cbranch_scc0 .Ltd_jmok\n"
        "  s_mov_b32 s50, s40\n  s_mov_b32 s51, s41\n"
        ".Ltd_jmok:\n"
        "  v_cmp_gt_u32_e32 vcc, 32, v0\n"
        "  v_mov_b32_e32 v4, s50\n"
        "  v_cndmask_b32_e32 v4, s51, v4, vcc\n"
        "  v_and_b32_e32 v5, 31, v0\n"
        "  v_lshrrev_b32_e32 v4, v5, v4\n"
        "  v_and_b32_e32 v4, 1, v4\n"
        "  v_cmp_eq_u32_e32 vcc, 1, v4\n"
        "  v_xor_b32_e32 v6, 0x80000000, v3\n"
        "  v_cndmask_b32_e32 v3, v6, v3, vcc\n"
        "  ds_write_b32 v2, v3 offset:1024\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s48, s48, 64\n"
        "  s_branch .Ltd_qsc\n"
        ".Ltd_qsc_dn:\n");
    emit_lds_fwht_wave64_safe(&s, 1024, 16, 48, 49, 1, 2, 3, 4, 5, 6, "tdj");
    ops_sb_add(&s,
        "  ; Decode flags: s52=k3b, s53=v3b, s54=k_qjl, s55=v_qjl, s56=v_fp16\n"
        "  s_and_b32 s52, s17, 1\n"
        "  s_bfe_u32 s53, s17, 0x00010001\n"
        "  s_bfe_u32 s54, s17, 0x00010002\n"
        "  s_bfe_u32 s55, s17, 0x00010003\n"
        "  s_bfe_u32 s56, s17, 0x00010004\n"
        "  ; Compute skip_end = (duo_win < n_kv) ? (n_kv - duo_win) : 0 -> s57\n"
        "  s_cmp_lt_u32 s25, s15\n"
        "  s_sub_u32 s57, s15, s25\n"
        "  s_cselect_b32 s57, s57, 0\n"
        "  ; Online softmax state: s58 = m_max (-inf), s59 = l_sum (0.0)\n"
        "  s_mov_b32 s58, 0xff800000\n"
        "  s_mov_b32 s59, 0\n"
        "  s_mov_b32 s64, 0\n"                   /* t = 0 */
        ".Ltd_tlp:\n"
        "  s_cmp_lt_u32 s64, s15\n"
        "  s_cbranch_scc0 .Ltd_fin\n"
        "  ; DuoAttention streaming head skip: if s44 != 0 && t >= duo_sink && t < skip_end -> jump to skip_end\n"
        "  s_cmp_eq_u32 s44, 0\n  s_cbranch_scc1 .Ltd_tgo\n"
        "  s_cmp_ge_u32 s64, s24\n  s_cbranch_scc0 .Ltd_tgo\n"
        "  s_cmp_lt_u32 s64, s57\n  s_cbranch_scc0 .Ltd_tgo\n"
        "  s_mov_b32 s64, s57\n  s_branch .Ltd_tlp\n"
        ".Ltd_tgo:\n"
        "  ; kp = k_va + t * k_stride -> s[66:67]\n"
        "  s_mul_i32 s68, s64, s18\n  s_mul_hi_u32 s69, s64, s18\n"
        "  s_add_u32 s66, s6, s68\n  s_addc_u32 s67, s7, s69\n"
        "  v_mov_b32_e32 v1, 0\n"
        "  global_load_ushort v2, v1, s[66:67]\n" /* norm_x fp16 */
        "  s_waitcnt vmcnt(0)\n"
        "  v_cvt_f32_f16_e32 v20, v2\n"          /* v20 = norm_x */
        "  v_mov_b32_e32 v21, 0\n"               /* mse_dot */
        "  v_mov_b32_e32 v22, 0\n"               /* qjl_dot */
        "  s_cmp_eq_u32 s54, 0\n"
        "  s_cselect_b32 s70, 2, 4\n"            /* k_idx_off */
        "  ; Precompute k_qjl_off -> s71\n"
        "  s_lshr_b32 s71, s16, 2\n"
        "  s_lshr_b32 s72, s16, 3\n"
        "  s_add_u32  s72, s71, s72\n"
        "  s_cmp_eq_u32 s52, 0\n"
        "  s_cselect_b32 s71, s71, s72\n"
        "  s_add_u32 s71, s71, 4\n"
        "  s_mov_b32 s48, 0\n"
        ".Ltd_kd:\n"
        "  s_cmp_lt_u32 s48, s16\n"
        "  s_cbranch_scc0 .Ltd_kd_dn\n"
        "  v_add_u32_e32 v1, s48, v0\n"          /* coord i */
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:0\n"        /* q_rot[i] */
        "  ds_read_b32 v4, v2 offset:1024\n"     /* q_jl[i] */
        "  s_cmp_eq_u32 s52, 0\n"
        "  s_cbranch_scc0 .Ltd_k3\n"
        "  v_lshrrev_b32_e32 v5, 2, v1\n"
        "  v_add_u32_e32 v5, s70, v5\n"
        "  global_load_ubyte v6, v5, s[66:67]\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_and_b32_e32 v7, 3, v1\n"
        "  v_lshlrev_b32_e32 v7, 1, v7\n"
        "  v_lshrrev_b32_e32 v6, v7, v6\n"
        "  v_and_b32_e32 v6, 3, v6\n"
        "  s_branch .Ltd_kdec\n"
        ".Ltd_k3:\n"
        "  v_lshrrev_b32_e32 v5, 3, v1\n"
        "  v_mul_lo_u32 v5, 3, v5\n"
        "  v_add_u32_e32 v5, s70, v5\n"
        "  global_load_ubyte v6, v5, s[66:67] offset:0\n"
        "  global_load_ubyte v7, v5, s[66:67] offset:1\n"
        "  global_load_ubyte v8, v5, s[66:67] offset:2\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_lshlrev_b32_e32 v7, 8, v7\n"
        "  v_lshlrev_b32_e32 v8, 16, v8\n"
        "  v_or_b32_e32 v6, v6, v7\n"
        "  v_or_b32_e32 v6, v6, v8\n"
        "  v_and_b32_e32 v7, 7, v1\n"
        "  v_mul_lo_u32 v7, 3, v7\n"
        "  v_lshrrev_b32_e32 v6, v7, v6\n"
        "  v_and_b32_e32 v6, 7, v6\n"
        ".Ltd_kdec:\n");
    emit_tq_centroid_decode(&s, 52, 6, 9, 10, "tdkc");
    ops_sb_add(&s,
        "  v_fmac_f32_e32 v21, v3, v9\n"
        "  s_cmp_eq_u32 s54, 0\n"
        "  s_cbranch_scc1 .Ltd_knx\n"
        "  v_lshrrev_b32_e32 v5, 3, v1\n"
        "  v_add_u32_e32 v5, s71, v5\n"
        "  global_load_ubyte v6, v5, s[66:67]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_and_b32_e32 v7, 7, v1\n"
        "  v_lshrrev_b32_e32 v6, v7, v6\n"
        "  v_and_b32_e32 v6, 1, v6\n"
        "  v_cmp_eq_u32_e32 vcc, 1, v6\n"
        "  v_xor_b32_e32 v8, 0x80000000, v4\n"
        "  v_cndmask_b32_e32 v8, v8, v4, vcc\n"
        "  v_add_f32_e32 v22, v22, v8\n"
        ".Ltd_knx:\n"
        "  s_add_u32 s48, s48, 64\n"
        "  s_branch .Ltd_kd\n"
        ".Ltd_kd_dn:\n");
    ops_emit_wave64_sum_f32(&s, 21, 72);
    ops_emit_wave64_sum_f32(&s, 22, 73);
    ops_sb_add(&s,
        "  ; logit = scale * (norm_x * inv_sqrt_d * mse_dot + norm_x * norm_r * qjl_k_coeff * qjl_dot)\n"
        "  v_mul_f32_e32 v21, s21, v21\n"
        "  v_mul_f32_e32 v21, v20, v21\n"
        "  s_cmp_eq_u32 s54, 0\n"
        "  s_cbranch_scc1 .Ltd_sm\n"
        "  v_mov_b32_e32 v1, 2\n"
        "  global_load_ushort v2, v1, s[66:67]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_cvt_f32_f16_e32 v2, v2\n"           /* norm_r */
        "  v_mul_f32_e32 v22, s22, v22\n"
        "  v_mul_f32_e32 v22, v2,  v22\n"
        "  v_fmac_f32_e32 v21, v20, v22\n"
        ".Ltd_sm:\n"
        "  v_mul_f32_e32 v21, s20, v21\n"        /* logit */
        "  ; Online softmax update (s58=m_max, s59=l_sum)\n"
        "  v_max_f32_e32 v23, s58, v21\n"        /* m_new */
        "  v_subrev_f32_e32 v24, s58, v23\n"     /* m_new - m_max */
        "  v_xor_b32_e32 v24, 0x80000000, v24\n" /* m_max - m_new */
        "  v_mul_f32_e32 v24, 0x3fb8aa3b, v24\n"
        "  v_exp_f32_e32 v24, v24\n  s_nop 0\n"  /* alpha */
        "  v_sub_f32_e32 v25, v21, v23\n"        /* logit - m_new */
        "  v_mul_f32_e32 v25, 0x3fb8aa3b, v25\n"
        "  v_exp_f32_e32 v25, v25\n  s_nop 1\n"  /* w */
        "  v_readlane_b32 s58, v23, 0\n"
        "  v_mov_b32_e32 v26, s59\n"
        "  v_mul_f32_e32 v26, v26, v24\n"
        "  v_add_f32_e32 v26, v26, v25\n  s_nop 1\n"
        "  v_readlane_b32 s59, v26, 0\n"
        "  ; Accumulate V (FP16 or packed TQ+QJL) into LDS[2048..] & LDS[3072..]\n"
        "  s_mul_i32 s68, s64, s19\n  s_mul_hi_u32 s69, s64, s19\n"
        "  s_add_u32 s66, s8, s68\n  s_addc_u32 s67, s9, s69\n"
        "  s_cmp_eq_u32 s56, 0\n"
        "  s_cbranch_scc1 .Ltd_vpk\n"
        "  ; FP16 V direct accumulation into LDS[2048..]\n"
        "  s_mov_b32 s48, 0\n"
        ".Ltd_vf16:\n"
        "  s_cmp_lt_u32 s48, s16\n"
        "  s_cbranch_scc0 .Ltd_tnx\n"
        "  v_add_u32_e32 v1, s48, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  v_lshlrev_b32_e32 v5, 1, v1\n"
        "  ds_read_b32 v3, v2 offset:2048\n"
        "  global_load_ushort v6, v5, s[66:67]\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_cvt_f32_f16_e32 v6, v6\n"
        "  v_mul_f32_e32 v3, v3, v24\n"
        "  v_fmac_f32_e32 v3, v25, v6\n"
        "  ds_write_b32 v2, v3 offset:2048\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s48, s48, 64\n"
        "  s_branch .Ltd_vf16\n");
    ops_sb_add(&s,
        ".Ltd_vpk:\n"
        "  v_mov_b32_e32 v1, 0\n"
        "  global_load_ushort v2, v1, s[66:67]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_cvt_f32_f16_e32 v27, v2\n"          /* norm_v */
        "  v_mul_f32_e32 v28, v25, v27\n"        /* w * norm_v */
        "  v_mul_f32_e32 v29, s21, v28\n"        /* w * norm_v * inv_sqrt_d */
        "  v_mov_b32_e32 v31, 0\n"
        "  s_cmp_eq_u32 s55, 0\n"
        "  s_cbranch_scc1 .Ltd_vnr\n"
        "  v_mov_b32_e32 v1, 2\n"
        "  global_load_ushort v2, v1, s[66:67]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_cvt_f32_f16_e32 v31, v2\n"
        "  v_mul_f32_e32 v31, v28, v31\n"        /* w * norm_v * norm_rv */
        ".Ltd_vnr:\n"
        "  s_cmp_eq_u32 s55, 0\n"
        "  s_cselect_b32 s70, 2, 4\n"
        "  s_lshr_b32 s71, s16, 2\n"
        "  s_lshr_b32 s72, s16, 3\n"
        "  s_add_u32  s72, s71, s72\n"
        "  s_cmp_eq_u32 s53, 0\n"
        "  s_cselect_b32 s71, s71, s72\n"
        "  s_add_u32 s71, s71, 4\n"
        "  s_mov_b32 s48, 0\n"
        ".Ltd_vd:\n"
        "  s_cmp_lt_u32 s48, s16\n"
        "  s_cbranch_scc0 .Ltd_tnx\n"
        "  v_add_u32_e32 v1, s48, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:2048\n"
        "  s_cmp_eq_u32 s53, 0\n"
        "  s_cbranch_scc0 .Ltd_v3\n"
        "  v_lshrrev_b32_e32 v5, 2, v1\n"
        "  v_add_u32_e32 v5, s70, v5\n"
        "  global_load_ubyte v6, v5, s[66:67]\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_and_b32_e32 v7, 3, v1\n"
        "  v_lshlrev_b32_e32 v7, 1, v7\n"
        "  v_lshrrev_b32_e32 v6, v7, v6\n"
        "  v_and_b32_e32 v6, 3, v6\n"
        "  s_branch .Ltd_vdec\n"
        ".Ltd_v3:\n"
        "  v_lshrrev_b32_e32 v5, 3, v1\n"
        "  v_mul_lo_u32 v5, 3, v5\n"
        "  v_add_u32_e32 v5, s70, v5\n"
        "  global_load_ubyte v6, v5, s[66:67] offset:0\n"
        "  global_load_ubyte v7, v5, s[66:67] offset:1\n"
        "  global_load_ubyte v8, v5, s[66:67] offset:2\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_lshlrev_b32_e32 v7, 8, v7\n"
        "  v_lshlrev_b32_e32 v8, 16, v8\n"
        "  v_or_b32_e32 v6, v6, v7\n"
        "  v_or_b32_e32 v6, v6, v8\n"
        "  v_and_b32_e32 v7, 7, v1\n"
        "  v_mul_lo_u32 v7, 3, v7\n"
        "  v_lshrrev_b32_e32 v6, v7, v6\n"
        "  v_and_b32_e32 v6, 7, v6\n"
        ".Ltd_vdec:\n");
    emit_tq_centroid_decode(&s, 53, 6, 9, 10, "tdvc");
    ops_sb_add(&s,
        "  v_mul_f32_e32 v3, v3, v24\n"
        "  v_fmac_f32_e32 v3, v29, v9\n"
        "  ds_write_b32 v2, v3 offset:2048\n"
        "  s_cmp_eq_u32 s55, 0\n"
        "  s_cbranch_scc1 .Ltd_vnx\n"
        "  ds_read_b32 v4, v2 offset:3072\n"
        "  v_lshrrev_b32_e32 v5, 3, v1\n"
        "  v_add_u32_e32 v5, s71, v5\n"
        "  global_load_ubyte v6, v5, s[66:67]\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_and_b32_e32 v7, 7, v1\n"
        "  v_lshrrev_b32_e32 v6, v7, v6\n"
        "  v_and_b32_e32 v6, 1, v6\n"
        "  v_cmp_eq_u32_e32 vcc, 1, v6\n"
        "  v_xor_b32_e32 v8, 0x80000000, v31\n"
        "  v_cndmask_b32_e32 v8, v8, v31, vcc\n"
        "  v_mul_f32_e32 v4, v4, v24\n"
        "  v_add_f32_e32 v4, v4, v8\n"
        "  ds_write_b32 v2, v4 offset:3072\n"
        ".Ltd_vnx:\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s48, s48, 64\n"
        "  s_branch .Ltd_vd\n"
        ".Ltd_tnx:\n"
        "  s_add_u32 s64, s64, 1\n"
        "  s_branch .Ltd_tlp\n"
        ".Ltd_fin:\n"
        "  ; If packed V + v_qjl: acc_rot += qjl_v_coeff * D_jl * H_d * acc_jl\n"
        "  s_cmp_eq_u32 s56, 0\n  s_cbranch_scc0 .Ltd_st_fp16\n"
        "  s_cmp_eq_u32 s55, 0\n  s_cbranch_scc1 .Ltd_unrot\n");
    emit_lds_fwht_wave64_safe(&s, 3072, 16, 48, 49, 1, 2, 3, 4, 5, 6, "tdja");
    ops_sb_add(&s,
        "  s_mov_b32 s48, 0\n"
        ".Ltd_mrg:\n"
        "  s_cmp_lt_u32 s48, s16\n"
        "  s_cbranch_scc0 .Ltd_unrot\n"
        "  v_add_u32_e32 v1, s48, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:2048\n"
        "  ds_read_b32 v4, v2 offset:3072\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshr_b32 s49, s48, 6\n"
        "  s_mov_b32 s50, s34\n  s_mov_b32 s51, s35\n"
        "  s_cmp_eq_u32 s49, 1\n  s_cbranch_scc0 .Ltd_aj2\n"
        "  s_mov_b32 s50, s36\n  s_mov_b32 s51, s37\n  s_branch .Ltd_ajok\n"
        ".Ltd_aj2:\n"
        "  s_cmp_eq_u32 s49, 2\n  s_cbranch_scc0 .Ltd_aj3\n"
        "  s_mov_b32 s50, s38\n  s_mov_b32 s51, s39\n  s_branch .Ltd_ajok\n"
        ".Ltd_aj3:\n"
        "  s_cmp_eq_u32 s49, 3\n  s_cbranch_scc0 .Ltd_ajok\n"
        "  s_mov_b32 s50, s40\n  s_mov_b32 s51, s41\n"
        ".Ltd_ajok:\n"
        "  v_cmp_gt_u32_e32 vcc, 32, v0\n"
        "  v_mov_b32_e32 v5, s50\n"
        "  v_cndmask_b32_e32 v5, s51, v5, vcc\n"
        "  v_and_b32_e32 v6, 31, v0\n"
        "  v_lshrrev_b32_e32 v5, v6, v5\n"
        "  v_and_b32_e32 v5, 1, v5\n"
        "  v_cmp_eq_u32_e32 vcc, 1, v5\n"
        "  v_xor_b32_e32 v7, 0x80000000, v4\n"
        "  v_cndmask_b32_e32 v4, v7, v4, vcc\n"
        "  v_fmac_f32_e32 v3, s23, v4\n"
        "  ds_write_b32 v2, v3 offset:2048\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s48, s48, 64\n"
        "  s_branch .Ltd_mrg\n"
        ".Ltd_unrot:\n");
    /* Single final R^T unrotation: D_rot * (inv_sqrt_d * H_d * acc_rot) / l_sum */
    emit_lds_fwht_wave64_safe(&s, 2048, 16, 48, 49, 1, 2, 3, 4, 5, 6, "tdur");
    ops_sb_add(&s,
        "  v_mov_b32_e32 v26, s59\n"
        "  v_max_f32_e32 v26, 0x0d800000, v26\n"
        "  v_rcp_f32_e32 v26, v26\n  s_nop 0\n"
        "  v_mul_f32_e32 v26, s21, v26\n"        /* inv_sqrt_d / l_sum */
        "  s_mov_b32 s48, 0\n"
        ".Ltd_st:\n"
        "  s_cmp_lt_u32 s48, s16\n"
        "  s_cbranch_scc0 .Ltd_exit\n"
        "  v_add_u32_e32 v1, s48, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:2048\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshr_b32 s49, s48, 6\n"
        "  s_mov_b32 s50, s26\n  s_mov_b32 s51, s27\n"
        "  s_cmp_eq_u32 s49, 1\n  s_cbranch_scc0 .Ltd_ur2\n"
        "  s_mov_b32 s50, s28\n  s_mov_b32 s51, s29\n  s_branch .Ltd_urok\n"
        ".Ltd_ur2:\n"
        "  s_cmp_eq_u32 s49, 2\n  s_cbranch_scc0 .Ltd_ur3\n"
        "  s_mov_b32 s50, s30\n  s_mov_b32 s51, s31\n  s_branch .Ltd_urok\n"
        ".Ltd_ur3:\n"
        "  s_cmp_eq_u32 s49, 3\n  s_cbranch_scc0 .Ltd_urok\n"
        "  s_mov_b32 s50, s32\n  s_mov_b32 s51, s33\n"
        ".Ltd_urok:\n"
        "  v_cmp_gt_u32_e32 vcc, 32, v0\n"
        "  v_mov_b32_e32 v4, s50\n"
        "  v_cndmask_b32_e32 v4, s51, v4, vcc\n"
        "  v_and_b32_e32 v5, 31, v0\n"
        "  v_lshrrev_b32_e32 v4, v5, v4\n"
        "  v_and_b32_e32 v4, 1, v4\n"
        "  v_cmp_eq_u32_e32 vcc, 1, v4\n"
        "  v_xor_b32_e32 v6, 0x80000000, v3\n"
        "  v_cndmask_b32_e32 v3, v6, v3, vcc\n"
        "  v_mul_f32_e32 v3, v3, v26\n"
        "  global_store_dword v2, v3, s[12:13]\n"
        "  s_add_u32 s48, s48, 64\n"
        "  s_branch .Ltd_st\n"
        ".Ltd_st_fp16:\n"
        "  v_mov_b32_e32 v26, s59\n"
        "  v_max_f32_e32 v26, 0x0d800000, v26\n"
        "  v_rcp_f32_e32 v26, v26\n  s_nop 0\n"
        "  s_mov_b32 s48, 0\n"
        ".Ltd_sf16:\n"
        "  s_cmp_lt_u32 s48, s16\n"
        "  s_cbranch_scc0 .Ltd_exit\n"
        "  v_add_u32_e32 v1, s48, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:2048\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_mul_f32_e32 v3, v3, v26\n"
        "  global_store_dword v2, v3, s[12:13]\n"
        "  s_add_u32 s48, s48, 64\n"
        "  s_branch .Ltd_sf16\n"
        ".Ltd_exit:\n"
        "  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 3. OPS_KID_KV_OSCAR_PACK (CDNA3 Wave64) --------------------------- */
struct ka_kv_oscar_pack {
    uint64_t src_va;         /* 0x00 [n_tokens, n_head_kv, d] F32 */
    uint64_t rot_va;         /* 0x08 optional [n_head_kv, d, d] F32 */
    uint64_t dst_va;         /* 0x10 [n_head_kv, n_tokens, stride] U8 */
    uint32_t n_tokens;       /* 0x18 */
    uint32_t n_head_kv;      /* 0x1C */
    uint32_t d;              /* 0x20 (64, 128, 256) */
    uint32_t stride;         /* 0x24 (4 + d/4) */
    float    clip_sigma;     /* 0x28 (<=0 -> exact min/max) */
    float    inv_d;          /* 0x2C (1.0f / d) */
    uint32_t has_rot;        /* 0x30 */
    uint32_t pad;            /* 0x34 */
};

static char *gen_kv_oscar_pack(void) {
    /* Grid = {n_tokens, n_head_kv, 1}, WG = {64, 1, 1}, LDS = 2048 B:
     *   LDS[0..1023]    : x[256]
     *   LDS[1024..2047] : y_rot[256] */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_kv_oscar_pack\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 28\n  .sgprs 56\n  .lds 2048\n  .kernarg_size 56\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* src_va[4:5], rot_va[6:7] */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* dst_va[8:9], n_tok(10), n_hkv(11) */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* d(12), stride(13), clip_sigma(14), inv_d(15) */
        "  s_load_dword   s16,      s[0:1], 0x30\n" /* has_rot(16) */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; src_ptr = src_va + ((tok*n_hkv + hkv)*d)*4\n"
        "  s_mul_i32 s20, s2, s11\n  s_add_u32 s20, s20, s3\n  s_mul_i32 s20, s20, s12\n"
        "  s_lshl_b32 s21, s20, 2\n  s_lshr_b32 s22, s20, 30\n"
        "  s_add_u32 s4, s4, s21\n  s_addc_u32 s5, s5, s22\n"
        "  ; rot_ptr = rot_va + hkv * d * d * 4\n"
        "  s_mul_i32 s20, s12, s12\n  s_mul_i32 s20, s3, s20\n"
        "  s_lshl_b32 s21, s20, 2\n  s_lshr_b32 s22, s20, 30\n"
        "  s_add_u32 s6, s6, s21\n  s_addc_u32 s7, s7, s22\n"
        "  ; dst_ptr = dst_va + (hkv*n_tok + tok)*stride\n"
        "  s_mul_i32 s20, s3, s10\n  s_add_u32 s20, s20, s2\n"
        "  s_mul_i32 s21, s20, s13\n  s_mul_hi_u32 s22, s20, s13\n"
        "  s_add_u32 s8, s8, s21\n  s_addc_u32 s9, s9, s22\n"
        "  ; Load x[0..d-1] into LDS[0..]\n"
        "  s_mov_b32 s24, 0\n"
        ".Lop_ld:\n"
        "  s_cmp_lt_u32 s24, s12\n  s_cbranch_scc0 .Lop_rot\n"
        "  v_add_u32_e32 v1, s24, v0\n  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  global_load_dword v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
        "  ds_write_b32 v2, v3 offset:0\n"
        "  ds_write_b32 v2, v3 offset:1024\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s24, s24, 64\n  s_branch .Lop_ld\n"
        ".Lop_rot:\n"
        "  s_cmp_eq_u32 s16, 0\n  s_cbranch_scc1 .Lop_stat\n"
        "  ; y_rot[r] = dot(R[r, :], x[:]) into LDS[1024..]\n"
        "  s_lshl_b32 s25, s12, 2\n"             /* row_stride = d * 4 */
        "  s_mov_b32 s24, 0\n"                   /* r = 0..d-1 */
        ".Lop_rlp:\n"
        "  s_cmp_lt_u32 s24, s12\n  s_cbranch_scc0 .Lop_stat\n"
        "  s_mul_i32 s26, s24, s25\n  s_mul_hi_u32 s27, s24, s25\n"
        "  s_add_u32 s28, s6, s26\n  s_addc_u32 s29, s7, s27\n"
        "  v_mov_b32_e32 v10, 0\n"
        "  s_mov_b32 s30, 0\n"
        ".Lop_clp:\n"
        "  s_cmp_lt_u32 s30, s12\n  s_cbranch_scc0 .Lop_rdn\n"
        "  v_add_u32_e32 v1, s30, v0\n  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:0\n"
        "  global_load_dword v4, v2, s[28:29]\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_fmac_f32_e32 v10, v3, v4\n"
        "  s_add_u32 s30, s30, 64\n  s_branch .Lop_clp\n"
        ".Lop_rdn:\n");
    ops_emit_wave64_sum_f32(&s, 10, 31);
    ops_sb_add(&s,
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n"
        "  s_and_saveexec_b64 s[32:33], vcc\n"
        "  s_lshl_b32 s34, s24, 2\n  v_mov_b32_e32 v2, s34\n"
        "  ds_write_b32 v2, v10 offset:1024\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_mov_b64 exec, s[32:33]\n"
        "  s_add_u32 s24, s24, 1\n  s_branch .Lop_rlp\n"
        ".Lop_stat:\n"
        "  ; Compute sum, sum2, min, max across y_rot[0..d-1]\n"
        "  v_mov_b32_e32 v10, 0\n"               /* sum */
        "  v_mov_b32_e32 v11, 0\n"               /* sum2 */
        "  v_mov_b32_e32 v12, 0x7f800000\n"      /* min (+inf) */
        "  v_mov_b32_e32 v13, 0xff800000\n"      /* max (-inf) */
        "  s_mov_b32 s24, 0\n"
        ".Lop_stlp:\n"
        "  s_cmp_lt_u32 s24, s12\n  s_cbranch_scc0 .Lop_stred\n"
        "  v_add_u32_e32 v1, s24, v0\n  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:1024\n  s_waitcnt lgkmcnt(0)\n"
        "  v_add_f32_e32 v10, v10, v3\n"
        "  v_fmac_f32_e32 v11, v3, v3\n"
        "  v_min_f32_e32 v12, v12, v3\n"
        "  v_max_f32_e32 v13, v13, v3\n"
        "  s_add_u32 s24, s24, 64\n  s_branch .Lop_stlp\n"
        ".Lop_stred:\n");
    ops_emit_wave64_sum_f32(&s, 10, 31);
    ops_emit_wave64_sum_f32(&s, 11, 32);
    ops_emit_wave64_max_f32(&s, 13, 33);
    /* min via max(-x) */
    ops_sb_add(&s, "  v_xor_b32_e32 v12, 0x80000000, v12\n");
    ops_emit_wave64_max_f32(&s, 12, 34);
    ops_sb_add(&s,
        "  v_xor_b32_e32 v12, 0x80000000, v12\n" /* v12 = min, v13 = max */
        "  ; If clip_sigma > 0: lo = mean - clip_sigma*sd, hi = mean + clip_sigma*sd\n"
        "  v_mov_b32_e32 v14, s14\n"
        "  v_cmp_lt_f32_e32 vcc, 0, v14\n"
        "  s_cbranch_vccz .Lop_rng\n"
        "  v_mul_f32_e32 v10, s15, v10\n"        /* mean */
        "  v_mul_f32_e32 v11, s15, v11\n"        /* E[x^2] */
        "  v_mul_f32_e32 v15, v10, v10\n"
        "  v_sub_f32_e32 v11, v11, v15\n"
        "  v_max_f32_e32 v11, 0, v11\n"
        "  v_sqrt_f32_e32 v11, v11\n  s_nop 0\n" /* sd */
        "  v_mul_f32_e32 v15, v14, v11\n"        /* clip_sigma * sd */
        "  v_sub_f32_e32 v12, v10, v15\n"        /* lo */
        "  v_add_f32_e32 v13, v10, v15\n"        /* hi */
        ".Lop_rng:\n"
        "  v_sub_f32_e32 v16, v13, v12\n"
        "  v_max_f32_e32 v16, 0, v16\n"
        "  v_mul_f32_e32 v16, 0x3eaaaaab, v16\n" /* scale = (hi - lo) / 3 */
        "  ; Round scale & lo through FP16 for bit-exact quantizer match\n"
        "  v_cvt_f16_f32_e32 v17, v16\n"
        "  v_cvt_f16_f32_e32 v18, v12\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n"
        "  s_and_saveexec_b64 s[32:33], vcc\n"
        "  v_mov_b32_e32 v2, 0\n"
        "  global_store_short v2, v17, s[8:9] offset:0\n"
        "  global_store_short v2, v18, s[8:9] offset:2\n"
        "  s_mov_b64 exec, s[32:33]\n"
        "  v_cvt_f32_f16_e32 v16, v17\n"         /* r_scale */
        "  v_cvt_f32_f16_e32 v12, v18\n"         /* r_zero */
        "  v_max_f32_e32 v19, 0x0d800000, v16\n"
        "  v_rcp_f32_e32 v19, v19\n  s_nop 0\n"
        "  v_cmp_lt_f32_e32 vcc, 0x0d800000, v16\n"
        "  v_mov_b32_e32 v20, 0\n"
        "  v_cndmask_b32_e32 v19, v20, v19, vcc\n" /* inv_s */
        "  ; Pack d/4 <= 64 INT2 bytes -> dst + 4 + byte_idx\n"
        "  s_lshr_b32 s35, s12, 2\n"
        "  v_cmp_gt_u32_e32 vcc, s35, v0\n"
        "  s_and_saveexec_b64 s[32:33], vcc\n"
        "  v_lshlrev_b32_e32 v2, 4, v0\n"
        "  ds_read_b32 v3, v2 offset:1024\n"
        "  ds_read_b32 v4, v2 offset:1028\n"
        "  ds_read_b32 v5, v2 offset:1032\n"
        "  ds_read_b32 v6, v2 offset:1036\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; Quantize each to 0..3: clamp(rndne((y - r_zero) * inv_s), 0, 3)\n"
        "  v_sub_f32_e32 v3, v3, v12\n  v_mul_f32_e32 v3, v3, v19\n  v_rndne_f32_e32 v3, v3\n"
        "  v_max_f32_e32 v3, 0, v3\n  v_min_f32_e32 v3, 0x40400000, v3\n  v_cvt_i32_f32_e32 v3, v3\n"
        "  v_sub_f32_e32 v4, v4, v12\n  v_mul_f32_e32 v4, v4, v19\n  v_rndne_f32_e32 v4, v4\n"
        "  v_max_f32_e32 v4, 0, v4\n  v_min_f32_e32 v4, 0x40400000, v4\n  v_cvt_i32_f32_e32 v4, v4\n"
        "  v_sub_f32_e32 v5, v5, v12\n  v_mul_f32_e32 v5, v5, v19\n  v_rndne_f32_e32 v5, v5\n"
        "  v_max_f32_e32 v5, 0, v5\n  v_min_f32_e32 v5, 0x40400000, v5\n  v_cvt_i32_f32_e32 v5, v5\n"
        "  v_sub_f32_e32 v6, v6, v12\n  v_mul_f32_e32 v6, v6, v19\n  v_rndne_f32_e32 v6, v6\n"
        "  v_max_f32_e32 v6, 0, v6\n  v_min_f32_e32 v6, 0x40400000, v6\n  v_cvt_i32_f32_e32 v6, v6\n"
        "  v_lshlrev_b32_e32 v4, 2, v4\n  v_lshlrev_b32_e32 v5, 4, v5\n  v_lshlrev_b32_e32 v6, 6, v6\n"
        "  v_or_b32_e32 v3, v3, v4\n  v_or_b32_e32 v5, v5, v6\n  v_or_b32_e32 v3, v3, v5\n"
        "  v_add_u32_e32 v1, 4, v0\n"
        "  global_store_byte v1, v3, s[8:9]\n"
        "  s_mov_b64 exec, s[32:33]\n"
        "  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 4. OPS_KID_KV_OSCAR_DECODE (CDNA3 Wave64) ------------------------- */
struct ka_kv_oscar_decode {
    uint64_t q_va;           /* 0x00 [n_head_q, d] F32 */
    uint64_t k_va;           /* 0x08 [n_head_kv, n_kv, stride] U8 */
    uint64_t v_va;           /* 0x10 [n_head_kv, n_kv, stride] U8 */
    uint64_t rot_k_va;       /* 0x18 optional [n_head_kv, d, d] F32 */
    uint64_t rot_v_va;       /* 0x20 optional [n_head_kv, d, d] F32 */
    uint64_t k_ex_va;        /* 0x28 optional [n_head_kv, n_kv, d] FP16 */
    uint64_t v_ex_va;        /* 0x30 optional [n_head_kv, n_kv, d] FP16 */
    uint64_t out_va;         /* 0x38 [n_head_q, d] F32 */
    uint32_t gqa_ratio;      /* 0x40 */
    uint32_t n_kv;           /* 0x44 */
    uint32_t d;              /* 0x48 (64, 128, 256) */
    uint32_t stride;         /* 0x4C (4 + d/4) */
    float    scale;          /* 0x50 */
    uint32_t n_sink;         /* 0x54 */
    uint32_t n_recent;       /* 0x58 */
    uint32_t flags;          /* 0x5C bit0=has_rk, bit1=has_rv, bit2=has_exact */
};

static char *gen_kv_oscar_decode(void) {
    /* Grid = {n_head_q, 1, 1}, WG = {64, 1, 1}, LDS = 4096 B:
     *   LDS[0..1023]    : q_raw[256]
     *   LDS[1024..2047] : q_rot[256]
     *   LDS[2048..3071] : acc_rot[256]
     *   LDS[3072..4095] : acc_exact[256] */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_kv_oscar_decode\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 32\n  .sgprs 76\n  .lds 4096\n  .kernarg_size 96\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* q_va[4:5], k_va[6:7] */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* v_va[8:9], rot_k_va[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* rot_v_va[12:13], k_ex_va[14:15] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* v_ex_va[16:17], out_va[18:19] */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x40\n" /* gqa(20), n_kv(21), d(22), stride(23) */
        "  s_load_dwordx4 s[24:27], s[0:1], 0x50\n" /* scale(24), n_sink(25), n_recent(26), flags(27) */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; hkv = hq / gqa -> s28\n"
        "  s_mov_b32 s28, 0\n  s_mov_b32 s29, s2\n"
        ".Lod_div:\n"
        "  s_cmp_ge_u32 s29, s20\n  s_cbranch_scc0 .Lod_divd\n"
        "  s_sub_u32 s29, s29, s20\n  s_add_u32 s28, s28, 1\n  s_branch .Lod_div\n"
        ".Lod_divd:\n"
        "  ; Offset q & out by hq*d*4; k & v by hkv*n_kv*stride; rot_k & rot_v by hkv*d*d*4; exact by hkv*n_kv*d*2\n"
        "  s_mul_i32 s30, s2, s22\n  s_lshl_b32 s30, s30, 2\n"
        "  s_add_u32 s4, s4, s30\n  s_addc_u32 s5, s5, 0\n"
        "  s_add_u32 s18, s18, s30\n  s_addc_u32 s19, s19, 0\n"
        "  s_mul_i32 s30, s28, s21\n"
        "  s_mul_i32 s31, s30, s23\n  s_mul_hi_u32 s32, s30, s23\n"
        "  s_add_u32 s6, s6, s31\n  s_addc_u32 s7, s7, s32\n"
        "  s_add_u32 s8, s8, s31\n  s_addc_u32 s9, s9, s32\n"
        "  s_mul_i32 s31, s30, s22\n  s_lshl_b32 s32, s31, 1\n  s_lshr_b32 s33, s31, 31\n"
        "  s_add_u32 s14, s14, s32\n  s_addc_u32 s15, s15, s33\n"
        "  s_add_u32 s16, s16, s32\n  s_addc_u32 s17, s17, s33\n"
        "  s_mul_i32 s30, s22, s22\n  s_mul_i32 s30, s28, s30\n"
        "  s_lshl_b32 s31, s30, 2\n  s_lshr_b32 s32, s30, 30\n"
        "  s_add_u32 s10, s10, s31\n  s_addc_u32 s11, s11, s32\n"
        "  s_add_u32 s12, s12, s31\n  s_addc_u32 s13, s13, s32\n"
        "  ; Load q_raw -> LDS[0..] & LDS[1024..], zero acc_rot & acc_exact\n"
        "  v_mov_b32_e32 v20, 0\n"
        "  s_mov_b32 s34, 0\n"
        ".Lod_qld:\n"
        "  s_cmp_lt_u32 s34, s22\n  s_cbranch_scc0 .Lod_qrot\n"
        "  v_add_u32_e32 v1, s34, v0\n  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  global_load_dword v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
        "  ds_write_b32 v2, v3  offset:0\n"
        "  ds_write_b32 v2, v3  offset:1024\n"
        "  ds_write_b32 v2, v20 offset:2048\n"
        "  ds_write_b32 v2, v20 offset:3072\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s34, s34, 64\n  s_branch .Lod_qld\n"
        ".Lod_qrot:\n"
        "  s_and_b32 s35, s27, 1\n  s_cmp_eq_u32 s35, 0\n  s_cbranch_scc1 .Lod_tinit\n"
        "  s_lshl_b32 s36, s22, 2\n"             /* d * 4 */
        "  s_mov_b32 s34, 0\n"
        ".Lod_qr:\n"
        "  s_cmp_lt_u32 s34, s22\n  s_cbranch_scc0 .Lod_tinit\n"
        "  s_mul_i32 s37, s34, s36\n  s_mul_hi_u32 s38, s34, s36\n"
        "  s_add_u32 s40, s10, s37\n  s_addc_u32 s41, s11, s38\n"
        "  v_mov_b32_e32 v10, 0\n  s_mov_b32 s39, 0\n"
        ".Lod_qc:\n"
        "  s_cmp_lt_u32 s39, s22\n  s_cbranch_scc0 .Lod_qrdn\n"
        "  v_add_u32_e32 v1, s39, v0\n  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:0\n"
        "  global_load_dword v4, v2, s[40:41]\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_fmac_f32_e32 v10, v3, v4\n"
        "  s_add_u32 s39, s39, 64\n  s_branch .Lod_qc\n"
        ".Lod_qrdn:\n");
    ops_emit_wave64_sum_f32(&s, 10, 42);
    ops_sb_add(&s,
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n"
        "  s_and_saveexec_b64 s[44:45], vcc\n"
        "  s_lshl_b32 s43, s34, 2\n  v_mov_b32_e32 v2, s43\n"
        "  ds_write_b32 v2, v10 offset:1024\n  s_waitcnt lgkmcnt(0)\n"
        "  s_mov_b64 exec, s[44:45]\n"
        "  s_add_u32 s34, s34, 1\n  s_branch .Lod_qr\n"
        ".Lod_tinit:\n"
        "  ; recent_start = (n_recent < n_kv) ? (n_kv - n_recent) : 0 -> s46\n"
        "  s_cmp_lt_u32 s26, s21\n"
        "  s_sub_u32 s46, s21, s26\n"
        "  s_cselect_b32 s46, s46, 0\n"
        "  s_cmp_eq_u32 s26, 0\n"
        "  s_cselect_b32 s46, s21, s46\n"
        "  s_and_b32 s47, s27, 4\n"              /* has_exact */
        "  s_mov_b32 s48, 0xff800000\n"          /* m_max */
        "  s_mov_b32 s49, 0\n"                   /* l_sum */
        "  s_mov_b32 s50, 0\n"                   /* t = 0 */
        ".Lod_tlp:\n"
        "  s_cmp_lt_u32 s50, s21\n  s_cbranch_scc0 .Lod_fin\n"
        "  ; Determine is_exact (s51): has_exact && (t < n_sink || t >= recent_start)\n"
        "  s_mov_b32 s51, 0\n"
        "  s_cmp_eq_u32 s47, 0\n  s_cbranch_scc1 .Lod_kint2\n"
        "  s_cmp_lt_u32 s50, s25\n  s_cbranch_scc1 .Lod_kex\n"
        "  s_cmp_ge_u32 s50, s46\n  s_cbranch_scc0 .Lod_kint2\n"
        ".Lod_kex:\n"
        "  s_mov_b32 s51, 1\n"
        "  s_mul_i32 s52, s50, s22\n  s_lshl_b32 s53, s52, 1\n  s_lshr_b32 s54, s52, 31\n"
        "  s_add_u32 s56, s14, s53\n  s_addc_u32 s57, s15, s54\n"
        "  v_mov_b32_e32 v10, 0\n  s_mov_b32 s34, 0\n"
        ".Lod_kexlp:\n"
        "  s_cmp_lt_u32 s34, s22\n  s_cbranch_scc0 .Lod_kred\n"
        "  v_add_u32_e32 v1, s34, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n  v_lshlrev_b32_e32 v5, 1, v1\n"
        "  ds_read_b32 v3, v2 offset:0\n"
        "  global_load_ushort v4, v5, s[56:57]\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_cvt_f32_f16_e32 v4, v4\n"
        "  v_fmac_f32_e32 v10, v3, v4\n"
        "  s_add_u32 s34, s34, 64\n  s_branch .Lod_kexlp\n"
        ".Lod_kint2:\n"
        "  s_mul_i32 s52, s50, s23\n  s_mul_hi_u32 s53, s50, s23\n"
        "  s_add_u32 s56, s6, s52\n  s_addc_u32 s57, s7, s53\n"
        "  v_mov_b32_e32 v1, 0\n"
        "  global_load_ushort v11, v1, s[56:57] offset:0\n"
        "  global_load_ushort v12, v1, s[56:57] offset:2\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_cvt_f32_f16_e32 v11, v11\n"         /* ks */
        "  v_cvt_f32_f16_e32 v12, v12\n"         /* kz */
        "  v_mov_b32_e32 v10, 0\n  s_mov_b32 s34, 0\n"
        ".Lod_k2lp:\n"
        "  s_cmp_lt_u32 s34, s22\n  s_cbranch_scc0 .Lod_kred\n"
        "  v_add_u32_e32 v1, s34, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  v_lshrrev_b32_e32 v5, 2, v1\n  v_add_u32_e32 v5, 4, v5\n"
        "  ds_read_b32 v3, v2 offset:1024\n"
        "  global_load_ubyte v6, v5, s[56:57]\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_and_b32_e32 v7, 3, v1\n  v_lshlrev_b32_e32 v7, 1, v7\n"
        "  v_lshrrev_b32_e32 v6, v7, v6\n  v_and_b32_e32 v6, 3, v6\n"
        "  v_cvt_f32_i32_e32 v6, v6\n"
        "  v_mov_b32_e32 v8, v12\n"
        "  v_fmac_f32_e32 v8, v6, v11\n"         /* kz + q * ks */
        "  v_fmac_f32_e32 v10, v3, v8\n"
        "  s_add_u32 s34, s34, 64\n  s_branch .Lod_k2lp\n"
        ".Lod_kred:\n");
    ops_emit_wave64_sum_f32(&s, 10, 58);
    ops_sb_add(&s,
        "  v_mul_f32_e32 v10, s24, v10\n"        /* logit */
        "  v_max_f32_e32 v13, s48, v10\n"        /* m_new */
        "  v_subrev_f32_e32 v14, s48, v13\n"
        "  v_xor_b32_e32 v14, 0x80000000, v14\n"
        "  v_mul_f32_e32 v14, 0x3fb8aa3b, v14\n"
        "  v_exp_f32_e32 v14, v14\n  s_nop 0\n"  /* alpha */
        "  v_sub_f32_e32 v15, v10, v13\n"
        "  v_mul_f32_e32 v15, 0x3fb8aa3b, v15\n"
        "  v_exp_f32_e32 v15, v15\n  s_nop 1\n"  /* w */
        "  v_readlane_b32 s48, v13, 0\n"
        "  v_mov_b32_e32 v16, s49\n"
        "  v_mul_f32_e32 v16, v16, v14\n"
        "  v_add_f32_e32 v16, v16, v15\n  s_nop 1\n"
        "  v_readlane_b32 s49, v16, 0\n"
        "  ; Rescale acc_rot & acc_exact by alpha and accumulate V\n"
        "  s_cmp_eq_u32 s51, 0\n  s_cbranch_scc1 .Lod_vint2\n"
        "  s_mul_i32 s52, s50, s22\n  s_lshl_b32 s53, s52, 1\n  s_lshr_b32 s54, s52, 31\n"
        "  s_add_u32 s56, s16, s53\n  s_addc_u32 s57, s17, s54\n"
        "  s_mov_b32 s34, 0\n"
        ".Lod_vexlp:\n"
        "  s_cmp_lt_u32 s34, s22\n  s_cbranch_scc0 .Lod_tnx\n"
        "  v_add_u32_e32 v1, s34, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n  v_lshlrev_b32_e32 v5, 1, v1\n"
        "  ds_read_b32 v3, v2 offset:2048\n"
        "  ds_read_b32 v4, v2 offset:3072\n"
        "  global_load_ushort v6, v5, s[56:57]\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_cvt_f32_f16_e32 v6, v6\n"
        "  v_mul_f32_e32 v3, v3, v14\n"
        "  v_mul_f32_e32 v4, v4, v14\n"
        "  v_fmac_f32_e32 v4, v15, v6\n"
        "  ds_write_b32 v2, v3 offset:2048\n"
        "  ds_write_b32 v2, v4 offset:3072\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s34, s34, 64\n  s_branch .Lod_vexlp\n");
    ops_sb_add(&s,
        ".Lod_vint2:\n"
        "  s_mul_i32 s52, s50, s23\n  s_mul_hi_u32 s53, s50, s23\n"
        "  s_add_u32 s56, s8, s52\n  s_addc_u32 s57, s9, s53\n"
        "  v_mov_b32_e32 v1, 0\n"
        "  global_load_ushort v11, v1, s[56:57] offset:0\n"
        "  global_load_ushort v12, v1, s[56:57] offset:2\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_cvt_f32_f16_e32 v11, v11\n"
        "  v_cvt_f32_f16_e32 v12, v12\n"
        "  s_mov_b32 s34, 0\n"
        ".Lod_v2lp:\n"
        "  s_cmp_lt_u32 s34, s22\n  s_cbranch_scc0 .Lod_tnx\n"
        "  v_add_u32_e32 v1, s34, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  v_lshrrev_b32_e32 v5, 2, v1\n  v_add_u32_e32 v5, 4, v5\n"
        "  ds_read_b32 v3, v2 offset:2048\n"
        "  ds_read_b32 v4, v2 offset:3072\n"
        "  global_load_ubyte v6, v5, s[56:57]\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_and_b32_e32 v7, 3, v1\n  v_lshlrev_b32_e32 v7, 1, v7\n"
        "  v_lshrrev_b32_e32 v6, v7, v6\n  v_and_b32_e32 v6, 3, v6\n"
        "  v_cvt_f32_i32_e32 v6, v6\n"
        "  v_mov_b32_e32 v8, v12\n  v_fmac_f32_e32 v8, v6, v11\n"
        "  v_mul_f32_e32 v3, v3, v14\n  v_fmac_f32_e32 v3, v15, v8\n"
        "  v_mul_f32_e32 v4, v4, v14\n"
        "  ds_write_b32 v2, v3 offset:2048\n"
        "  ds_write_b32 v2, v4 offset:3072\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s34, s34, 64\n  s_branch .Lod_v2lp\n");
    ops_sb_add(&s,
        ".Lod_tnx:\n"
        "  s_add_u32 s50, s50, 1\n  s_branch .Lod_tlp\n"
        ".Lod_fin:\n"
        "  ; Final unrotate: out[c] = (acc_exact[c] + sum_r rot_v[r, c] * acc_rot[r]) / l_sum\n"
        "  v_mov_b32_e32 v16, s49\n"
        "  v_max_f32_e32 v16, 0x0d800000, v16\n"
        "  v_rcp_f32_e32 v16, v16\n  s_nop 0\n"
        "  s_and_b32 s35, s27, 2\n"              /* has_rv */
        "  s_lshl_b32 s36, s22, 2\n"             /* d * 4 */
        "  s_mov_b32 s34, 0\n"
        ".Lod_out:\n"
        "  s_cmp_lt_u32 s34, s22\n  s_cbranch_scc0 .Lod_exit\n"
        "  v_add_u32_e32 v1, s34, v0\n  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v4, v2 offset:3072\n"     /* acc_exact[c] */
        "  s_cmp_eq_u32 s35, 0\n  s_cbranch_scc0 .Lod_urv\n"
        "  ds_read_b32 v3, v2 offset:2048\n  s_waitcnt lgkmcnt(0)\n"
        "  v_add_f32_e32 v3, v3, v4\n"
        "  v_mul_f32_e32 v3, v3, v16\n"
        "  global_store_dword v2, v3, s[18:19]\n"
        "  s_add_u32 s34, s34, 64\n  s_branch .Lod_out\n"
        ".Lod_urv:\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_mov_b32_e32 v3, 0\n"
        "  s_mov_b32 s39, 0\n"                   /* r = 0..d-1 */
        "  s_mov_b32 s40, s12\n  s_mov_b32 s41, s13\n"
        ".Lod_urvlp:\n"
        "  s_cmp_lt_u32 s39, s22\n  s_cbranch_scc0 .Lod_urvst\n"
        "  s_lshl_b32 s42, s39, 2\n  v_mov_b32_e32 v5, s42\n"
        "  ds_read_b32 v6, v5 offset:2048\n"     /* acc_rot[r] broadcast */
        "  global_load_dword v7, v2, s[40:41]\n" /* rot_v[r, c] coalesced! */
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_fmac_f32_e32 v3, v6, v7\n"
        "  s_add_u32 s40, s40, s36\n  s_addc_u32 s41, s41, 0\n"
        "  s_add_u32 s39, s39, 1\n  s_branch .Lod_urvlp\n"
        ".Lod_urvst:\n"
        "  v_add_f32_e32 v3, v3, v4\n"
        "  v_mul_f32_e32 v3, v3, v16\n"
        "  global_store_dword v2, v3, s[18:19]\n"
        "  s_add_u32 s34, s34, 64\n  s_branch .Lod_out\n"
        ".Lod_exit:\n"
        "  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 5. OPS_KID_KV_2KB_ENCODE (CDNA3 Wave64) --------------------------- */
struct ka_kv_2kb_encode {
    uint64_t z_va;           /* 0x00 [n_tokens, d_lat] F32 */
    uint64_t dst_va;         /* 0x08 [n_tokens, n_lat_blocks * 18] U8 */
    uint32_t d_lat;          /* 0x10 */
    uint32_t n_lat_blocks;   /* 0x14 */
    uint32_t tok_stride;     /* 0x18 (n_lat_blocks * 18) */
    uint32_t pad;            /* 0x1C */
};

static char *gen_kv_2kb_encode(void) {
    /* Grid = {n_lat_blocks, n_tokens, 1}, WG = {64, 1, 1}, LDS = 256 B:
     *   Lanes 0..31 encode one 32-element INT4 block (18 B: FP16 scale + 16 B nibbles). */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_kv_2kb_encode\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 16\n  .sgprs 32\n  .lds 256\n  .kernarg_size 32\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* z_va[4:5], dst_va[6:7] */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* d_lat(8), nb(9), tok_str(10), pad */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; z_ptr = z_va + (tok*d_lat + blk*32)*4\n"
        "  s_mul_i32 s12, s3, s8\n  s_lshl_b32 s13, s2, 5\n  s_add_u32 s12, s12, s13\n"
        "  s_lshl_b32 s14, s12, 2\n  s_lshr_b32 s15, s12, 30\n"
        "  s_add_u32 s4, s4, s14\n  s_addc_u32 s5, s5, s15\n"
        "  ; dst_ptr = dst_va + tok*tok_stride + blk*18\n"
        "  s_mul_i32 s12, s3, s10\n  s_mul_hi_u32 s13, s3, s10\n"
        "  s_mul_i32 s14, s2, 18\n"
        "  s_add_u32 s12, s12, s14\n  s_addc_u32 s13, s13, 0\n"
        "  s_add_u32 s6, s6, s12\n  s_addc_u32 s7, s7, s13\n"
        "  v_mov_b32_e32 v3, 0\n  v_mov_b32_e32 v4, 0\n"
        "  v_cmp_gt_u32_e32 vcc, 32, v0\n"
        "  s_and_saveexec_b64 s[16:17], vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v0\n"
        "  global_load_dword v3, v2, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_and_b32_e32 v4, 0x7fffffff, v3\n"   /* |z[k]| */
        "  s_mov_b64 exec, s[16:17]\n");
    ops_emit_wave64_max_f32(&s, 4, 18);
    ops_sb_add(&s,
        "  v_mul_f32_e32 v5, 0x3e124925, v4\n"   /* amax / 7.0f */
        "  v_cvt_f16_f32_e32 v6, v5\n"
        "  v_cvt_f32_f16_e32 v5, v6\n"           /* rd */
        "  v_max_f32_e32 v7, 0x0d800000, v5\n"
        "  v_rcp_f32_e32 v7, v7\n  s_nop 0\n"
        "  v_cmp_lt_f32_e32 vcc, 0x0d800000, v5\n"
        "  v_mov_b32_e32 v8, 0\n"
        "  v_cndmask_b32_e32 v7, v8, v7, vcc\n"  /* inv_d */
        "  v_cmp_gt_u32_e32 vcc, 32, v0\n"
        "  s_and_saveexec_b64 s[16:17], vcc\n"
        "  v_mul_f32_e32 v3, v3, v7\n"
        "  v_rndne_f32_e32 v3, v3\n"
        "  v_add_f32_e32 v3, 0x41000000, v3\n"   /* + 8.0f */
        "  v_max_f32_e32 v3, 0, v3\n"
        "  v_min_f32_e32 v3, 0x41700000, v3\n"   /* clamp [0, 15] */
        "  v_cvt_i32_f32_e32 v3, v3\n"
        "  v_lshlrev_b32_e32 v2, 2, v0\n"
        "  ds_write_b32 v2, v3 offset:0\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_mov_b64 exec, s[16:17]\n"
        "  ; Lane 0 stores FP16 scale; lanes 0..15 pack (q[k] | q[k+16]<<4) -> dst+2+k\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n"
        "  s_and_saveexec_b64 s[16:17], vcc\n"
        "  v_mov_b32_e32 v2, 0\n"
        "  global_store_short v2, v6, s[6:7]\n"
        "  s_mov_b64 exec, s[16:17]\n"
        "  v_cmp_gt_u32_e32 vcc, 16, v0\n"
        "  s_and_saveexec_b64 s[16:17], vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v0\n"
        "  ds_read_b32 v3, v2 offset:0\n"
        "  ds_read_b32 v4, v2 offset:64\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_lshlrev_b32_e32 v4, 4, v4\n"
        "  v_or_b32_e32 v3, v3, v4\n"
        "  v_add_u32_e32 v1, 2, v0\n"
        "  global_store_byte v1, v3, s[6:7]\n"
        "  s_mov_b64 exec, s[16:17]\n"
        "  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 6. OPS_KID_KV_2KB_DECODE (CDNA3 Wave64) --------------------------- */
struct ka_kv_2kb_decode {
    uint64_t q_va;           /* 0x00 [n_head_q, d_head] F32 */
    uint64_t codes_va;       /* 0x08 [n_kv, n_lat_blocks * 18] U8 */
    uint64_t wk_va;          /* 0x10 [n_head_kv, d_slice, d_head] F32 */
    uint64_t wv_va;          /* 0x18 [n_head_kv, d_slice, d_head] F32 */
    uint64_t k_ex_va;        /* 0x20 optional [n_head_kv, n_kv, d_head] FP16 */
    uint64_t v_ex_va;        /* 0x28 optional [n_head_kv, n_kv, d_head] FP16 */
    uint64_t scr_va;         /* 0x30 [n_head_q, 2 * d_slice] F32 */
    uint64_t out_va;         /* 0x38 [n_head_q, d_head] F32 */
    uint32_t gqa_ratio;      /* 0x40 */
    uint32_t n_kv;           /* 0x44 */
    uint32_t d_head;         /* 0x48 */
    uint32_t n_lat_blocks;   /* 0x4C */
    uint32_t slice_off;      /* 0x50 */
    uint32_t slice_blocks;   /* 0x54 */
    uint32_t tok_stride;     /* 0x58 (n_lat_blocks * 18) */
    float    scale;          /* 0x5C */
    uint32_t n_sink;         /* 0x60 */
    uint32_t n_recent;       /* 0x64 */
    uint32_t has_exact;      /* 0x68 */
    uint32_t pad;            /* 0x6C */
};

static char *gen_kv_2kb_decode(void) {
    /* Grid = {n_head_q, 1, 1}, WG = {64, 1, 1}, LDS = 2048 B:
     *   LDS[0..1023]    : q_raw[d_head] (d_head <= 256)
     *   LDS[1024..2047] : acc_exact[d_head]
     *   scr_va (per head): q_code[d_slice] at +0, z_code[d_slice] at +d_slice*4.
     *   Directly attends to packed INT4 cyclic sector slices with ZERO BF16 KV unpack! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_kv_2kb_decode\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 32\n  .sgprs 84\n  .lds 2048\n  .kernarg_size 112\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* q_va[4:5], codes_va[6:7] */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* wk_va[8:9], wv_va[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* k_ex_va[12:13], v_ex_va[14:15] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* scr_va[16:17], out_va[18:19] */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x40\n" /* gqa(20), n_kv(21), d_head(22), n_lat_b(23) */
        "  s_load_dwordx4 s[24:27], s[0:1], 0x50\n" /* slice_off(24), slice_b(25), tok_str(26), scale(27) */
        "  s_load_dwordx4 s[28:31], s[0:1], 0x60\n" /* n_sink(28), n_recent(29), has_ex(30), pad */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; hkv = hq / gqa -> s32; d_slice = slice_blocks * 32 -> s33\n"
        "  s_mov_b32 s32, 0\n  s_mov_b32 s34, s2\n"
        ".L2k_div:\n"
        "  s_cmp_ge_u32 s34, s20\n  s_cbranch_scc0 .L2k_divd\n"
        "  s_sub_u32 s34, s34, s20\n  s_add_u32 s32, s32, 1\n  s_branch .L2k_div\n"
        ".L2k_divd:\n"
        "  s_lshl_b32 s33, s25, 5\n"             /* d_slice */
        "  ; Offset q, out by hq*d_head*4; scr_q by hq*2*d_slice*4; scr_z = scr_q + d_slice*4\n"
        "  s_mul_i32 s34, s2, s22\n  s_lshl_b32 s34, s34, 2\n"
        "  s_add_u32 s4, s4, s34\n  s_addc_u32 s5, s5, 0\n"
        "  s_add_u32 s18, s18, s34\n  s_addc_u32 s19, s19, 0\n"
        "  s_lshl_b32 s35, s33, 3\n"             /* 2 * d_slice * 4 */
        "  s_mul_i32 s36, s2, s35\n  s_mul_hi_u32 s37, s2, s35\n"
        "  s_add_u32 s16, s16, s36\n  s_addc_u32 s17, s17, s37\n" /* q_code_va */
        "  s_lshl_b32 s35, s33, 2\n"
        "  s_add_u32 s38, s16, s35\n  s_addc_u32 s39, s17, 0\n"   /* z_code_va */
        "  ; Offset wk, wv by hkv * d_slice * d_head * 4\n"
        "  s_mul_i32 s36, s33, s22\n  s_mul_i32 s36, s32, s36\n"
        "  s_lshl_b32 s37, s36, 2\n  s_lshr_b32 s35, s36, 30\n"
        "  s_add_u32 s8, s8, s37\n  s_addc_u32 s9, s9, s35\n"
        "  s_add_u32 s10, s10, s37\n  s_addc_u32 s11, s11, s35\n"
        "  ; Offset k_ex, v_ex by hkv * n_kv * d_head * 2\n"
        "  s_mul_i32 s36, s32, s21\n  s_mul_i32 s36, s36, s22\n"
        "  s_lshl_b32 s37, s36, 1\n  s_lshr_b32 s35, s36, 31\n"
        "  s_add_u32 s12, s12, s37\n  s_addc_u32 s13, s13, s35\n"
        "  s_add_u32 s14, s14, s37\n  s_addc_u32 s15, s15, s35\n"
        "  ; Load q_raw -> LDS[0..], zero acc_exact -> LDS[1024..]\n"
        "  v_mov_b32_e32 v20, 0\n  s_mov_b32 s40, 0\n"
        ".L2k_qld:\n"
        "  s_cmp_lt_u32 s40, s22\n  s_cbranch_scc0 .L2k_fold\n"
        "  v_add_u32_e32 v1, s40, v0\n  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  global_load_dword v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
        "  ds_write_b32 v2, v3  offset:0\n"
        "  ds_write_b32 v2, v20 offset:1024\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s40, s40, 64\n  s_branch .L2k_qld\n"
        ".L2k_fold:\n"
        "  ; Step 1: Fold W_K into q_code[0..d_slice-1] and zero z_code[0..d_slice-1]\n"
        "  s_lshl_b32 s41, s22, 2\n"             /* d_head * 4 */
        "  s_mov_b32 s40, 0\n"                   /* j = 0..d_slice-1 */
        "  s_mov_b32 s42, s8\n  s_mov_b32 s43, s9\n"
        ".L2k_flp:\n"
        "  s_cmp_lt_u32 s40, s33\n  s_cbranch_scc0 .L2k_tinit\n"
        "  v_mov_b32_e32 v10, 0\n  s_mov_b32 s44, 0\n"
        ".L2k_fdot:\n"
        "  s_cmp_lt_u32 s44, s22\n  s_cbranch_scc0 .L2k_fdn\n"
        "  v_add_u32_e32 v1, s44, v0\n  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:0\n"
        "  global_load_dword v4, v2, s[42:43]\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_fmac_f32_e32 v10, v3, v4\n"
        "  s_add_u32 s44, s44, 64\n  s_branch .L2k_fdot\n"
        ".L2k_fdn:\n");
    ops_emit_wave64_sum_f32(&s, 10, 45);
    ops_sb_add(&s,
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n"
        "  s_and_saveexec_b64 s[46:47], vcc\n"
        "  s_lshl_b32 s45, s40, 2\n  v_mov_b32_e32 v2, s45\n"
        "  global_store_dword v2, v10, s[16:17]\n"
        "  global_store_dword v2, v20, s[38:39]\n"
        "  s_mov_b64 exec, s[46:47]\n"
        "  s_add_u32 s42, s42, s41\n  s_addc_u32 s43, s43, 0\n"
        "  s_add_u32 s40, s40, 1\n  s_branch .L2k_flp\n"
        ".L2k_tinit:\n"
        "  s_cmp_lt_u32 s29, s21\n"
        "  s_sub_u32 s48, s21, s29\n"
        "  s_cselect_b32 s48, s48, 0\n"
        "  s_cmp_eq_u32 s29, 0\n"
        "  s_cselect_b32 s48, s21, s48\n"        /* recent_start */
        "  s_mov_b32 s50, 0xff800000\n"          /* m_max */
        "  s_mov_b32 s51, 0\n"                   /* l_sum */
        "  s_mov_b32 s52, 0\n"                   /* t = 0 */
        ".L2k_tlp:\n"
        "  s_cmp_lt_u32 s52, s21\n  s_cbranch_scc0 .L2k_vdec\n"
        "  s_mov_b32 s53, 0\n"                   /* is_exact */
        "  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc1 .L2k_kc\n"
        "  s_cmp_lt_u32 s52, s28\n  s_cbranch_scc1 .L2k_kex\n"
        "  s_cmp_ge_u32 s52, s48\n  s_cbranch_scc0 .L2k_kc\n"
        ".L2k_kex:\n"
        "  s_mov_b32 s53, 1\n"
        "  s_mul_i32 s54, s52, s22\n  s_lshl_b32 s55, s54, 1\n  s_lshr_b32 s56, s54, 31\n"
        "  s_add_u32 s58, s12, s55\n  s_addc_u32 s59, s13, s56\n"
        "  v_mov_b32_e32 v10, 0\n  s_mov_b32 s40, 0\n"
        ".L2k_kexlp:\n"
        "  s_cmp_lt_u32 s40, s22\n  s_cbranch_scc0 .L2k_kred\n"
        "  v_add_u32_e32 v1, s40, v0\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n  v_lshlrev_b32_e32 v5, 1, v1\n"
        "  ds_read_b32 v3, v2 offset:0\n"
        "  global_load_ushort v4, v5, s[58:59]\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_cvt_f32_f16_e32 v4, v4\n"
        "  v_fmac_f32_e32 v10, v3, v4\n"
        "  s_add_u32 s40, s40, 64\n  s_branch .L2k_kexlp\n"
        ".L2k_kc:\n"
        "  ; Direct INT4 code-space dot over cyclic sector slice [slice_off .. +slice_blocks)\n"
        "  s_mul_i32 s54, s52, s26\n  s_mul_hi_u32 s55, s52, s26\n"
        "  s_add_u32 s58, s6, s54\n  s_addc_u32 s59, s7, s55\n" /* codes[t] */
        "  v_mov_b32_e32 v10, 0\n"
        "  s_mov_b32 s40, 0\n"                   /* b = 0..slice_blocks-1 */
        "  s_mov_b32 s41, s24\n"                 /* bp = slice_off (wrapped mod n_lat_blocks) */
        ".L2k_blp:\n"
        "  s_cmp_lt_u32 s40, s25\n  s_cbranch_scc0 .L2k_kred\n"
        "  s_cmp_ge_u32 s41, s23\n  s_cbranch_scc0 .L2k_bwrap\n"
        "  s_sub_u32 s41, s41, s23\n"
        ".L2k_bwrap:\n"
        "  ; Lanes 0..31 process one 32-elem INT4 block (18 B at codes[t] + bp*18)\n"
        "  v_cmp_gt_u32_e32 vcc, 32, v0\n"
        "  s_and_saveexec_b64 s[46:47], vcc\n"
        "  s_mul_i32 s56, s41, 18\n"
        "  s_add_u32 s60, s58, s56\n  s_addc_u32 s61, s59, 0\n"
        "  v_mov_b32_e32 v1, 0\n"
        "  global_load_ushort v2, v1, s[60:61]\n" /* bd FP16 */
        "  v_and_b32_e32 v3, 15, v0\n  v_add_u32_e32 v3, 2, v3\n"
        "  global_load_ubyte v4, v3, s[60:61]\n"
        "  s_lshl_b32 s57, s40, 5\n"
        "  v_add_u32_e32 v5, s57, v0\n  v_lshlrev_b32_e32 v5, 2, v5\n"
        "  global_load_dword v6, v5, s[16:17]\n" /* q_code[b*32 + lane] */
        "  s_waitcnt vmcnt(0)\n"
        "  v_cvt_f32_f16_e32 v2, v2\n"
        "  v_cmp_le_u32_e32 vcc, 16, v0\n"
        "  v_lshrrev_b32_e32 v7, 4, v4\n"
        "  v_and_b32_e32 v4, 15, v4\n"
        "  v_cndmask_b32_e32 v4, v4, v7, vcc\n"
        "  v_subrev_u32_e32 v4, 8, v4\n"
        "  v_cvt_f32_i32_e32 v4, v4\n"
        "  v_mul_f32_e32 v4, v2, v4\n"
        "  v_fmac_f32_e32 v10, v6, v4\n"
        "  s_mov_b64 exec, s[46:47]\n"
        "  s_add_u32 s40, s40, 1\n  s_add_u32 s41, s41, 1\n  s_branch .L2k_blp\n"
        ".L2k_kred:\n");
    ops_emit_wave64_sum_f32(&s, 10, 62);
    ops_sb_add(&s,
        "  v_mul_f32_e32 v10, s27, v10\n"
        "  v_max_f32_e32 v13, s50, v10\n"
        "  v_subrev_f32_e32 v14, s50, v13\n"
        "  v_xor_b32_e32 v14, 0x80000000, v14\n"
        "  v_mul_f32_e32 v14, 0x3fb8aa3b, v14\n"
        "  v_exp_f32_e32 v14, v14\n  s_nop 0\n"  /* alpha */
        "  v_sub_f32_e32 v15, v10, v13\n"
        "  v_mul_f32_e32 v15, 0x3fb8aa3b, v15\n"
        "  v_exp_f32_e32 v15, v15\n  s_nop 1\n"  /* w */
        "  v_readlane_b32 s50, v13, 0\n"
        "  v_mov_b32_e32 v16, s51\n"
        "  v_mul_f32_e32 v16, v16, v14\n"
        "  v_add_f32_e32 v16, v16, v15\n  s_nop 1\n"
        "  v_readlane_b32 s51, v16, 0\n"
        "  ; Rescale acc_exact in LDS[1024..] (+ add exact V if s53==1)\n"
        "  s_mul_i32 s54, s52, s22\n  s_lshl_b32 s55, s54, 1\n  s_lshr_b32 s56, s54, 31\n"
        "  s_add_u32 s60, s14, s55\n  s_addc_u32 s61, s15, s56\n"
        "  s_mov_b32 s40, 0\n"
        ".L2k_exv:\n"
        "  s_cmp_lt_u32 s40, s22\n  s_cbranch_scc0 .L2k_zup\n"
        "  v_add_u32_e32 v1, s40, v0\n  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:1024\n  s_waitcnt lgkmcnt(0)\n"
        "  v_mul_f32_e32 v3, v3, v14\n"
        "  s_cmp_eq_u32 s53, 0\n  s_cbranch_scc1 .L2k_exvst\n"
        "  v_lshlrev_b32_e32 v5, 1, v1\n"
        "  global_load_ushort v4, v5, s[60:61]\n  s_waitcnt vmcnt(0)\n"
        "  v_cvt_f32_f16_e32 v4, v4\n"
        "  v_fmac_f32_e32 v3, v15, v4\n"
        ".L2k_exvst:\n"
        "  ds_write_b32 v2, v3 offset:1024\n  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s40, s40, 64\n  s_branch .L2k_exv\n");
    ops_sb_add(&s,
        ".L2k_zup:\n"
        "  ; Rescale z_code[0..d_slice-1] by alpha (+ accumulate w * bd * int4 if s53==0)\n"
        "  s_mov_b32 s40, 0\n  s_mov_b32 s41, s24\n"
        ".L2k_zlp:\n"
        "  s_cmp_lt_u32 s40, s25\n  s_cbranch_scc0 .L2k_tnx\n"
        "  s_cmp_ge_u32 s41, s23\n  s_cbranch_scc0 .L2k_zwr\n"
        "  s_sub_u32 s41, s41, s23\n"
        ".L2k_zwr:\n"
        "  v_cmp_gt_u32_e32 vcc, 32, v0\n"
        "  s_and_saveexec_b64 s[46:47], vcc\n"
        "  s_lshl_b32 s57, s40, 5\n"
        "  v_add_u32_e32 v5, s57, v0\n  v_lshlrev_b32_e32 v5, 2, v5\n"
        "  global_load_dword v6, v5, s[38:39]\n  s_waitcnt vmcnt(0)\n"
        "  v_mul_f32_e32 v6, v6, v14\n"
        "  s_cmp_eq_u32 s53, 0\n  s_cbranch_scc0 .L2k_zst\n"
        "  s_mul_i32 s56, s41, 18\n"
        "  s_add_u32 s60, s58, s56\n  s_addc_u32 s61, s59, 0\n"
        "  v_mov_b32_e32 v1, 0\n"
        "  global_load_ushort v2, v1, s[60:61]\n"
        "  v_and_b32_e32 v3, 15, v0\n  v_add_u32_e32 v3, 2, v3\n"
        "  global_load_ubyte v4, v3, s[60:61]\n  s_waitcnt vmcnt(0)\n"
        "  v_cvt_f32_f16_e32 v2, v2\n"
        "  v_cmp_le_u32_e32 vcc, 16, v0\n"
        "  v_lshrrev_b32_e32 v7, 4, v4\n  v_and_b32_e32 v4, 15, v4\n"
        "  v_cndmask_b32_e32 v4, v4, v7, vcc\n"
        "  v_subrev_u32_e32 v4, 8, v4\n  v_cvt_f32_i32_e32 v4, v4\n"
        "  v_mul_f32_e32 v4, v2, v4\n"
        "  v_fmac_f32_e32 v6, v15, v4\n"
        ".L2k_zst:\n"
        "  global_store_dword v5, v6, s[38:39]\n"
        "  s_mov_b64 exec, s[46:47]\n"
        "  s_add_u32 s40, s40, 1\n  s_add_u32 s41, s41, 1\n  s_branch .L2k_zlp\n"
        ".L2k_tnx:\n"
        "  s_add_u32 s52, s52, 1\n  s_branch .L2k_tlp\n");
    ops_sb_add(&s,
        ".L2k_vdec:\n"
        "  ; Step 3: Project out[m] = (acc_exact[m] + sum_j wv[j, m] * z_code[j]) / l_sum\n"
        "  v_mov_b32_e32 v16, s51\n"
        "  v_max_f32_e32 v16, 0x0d800000, v16\n"
        "  v_rcp_f32_e32 v16, v16\n  s_nop 0\n"
        "  s_lshl_b32 s41, s22, 2\n"             /* d_head * 4 */
        "  s_mov_b32 s40, 0\n"
        ".L2k_out:\n"
        "  s_cmp_lt_u32 s40, s22\n  s_cbranch_scc0 .L2k_exit\n"
        "  v_add_u32_e32 v1, s40, v0\n  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  ds_read_b32 v3, v2 offset:1024\n  s_waitcnt lgkmcnt(0)\n"
        "  s_mov_b32 s42, s10\n  s_mov_b32 s43, s11\n"
        "  s_mov_b32 s44, 0\n"
        ".L2k_jlp:\n"
        "  s_cmp_lt_u32 s44, s33\n  s_cbranch_scc0 .L2k_ost\n"
        "  s_lshl_b32 s45, s44, 2\n  v_mov_b32_e32 v4, s45\n"
        "  global_load_dword v5, v4, s[38:39]\n" /* z_code[j] */
        "  global_load_dword v6, v2, s[42:43]\n" /* wv[j, m] coalesced */
        "  s_waitcnt vmcnt(0)\n"
        "  v_fmac_f32_e32 v3, v5, v6\n"
        "  s_add_u32 s42, s42, s41\n  s_addc_u32 s43, s43, 0\n"
        "  s_add_u32 s44, s44, 1\n  s_branch .L2k_jlp\n"
        ".L2k_ost:\n"
        "  v_mul_f32_e32 v3, v3, v16\n"
        "  global_store_dword v2, v3, s[18:19]\n"
        "  s_add_u32 s40, s40, 64\n  s_branch .L2k_out\n"
        ".L2k_exit:\n"
        "  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

const char *ops_kv_compress_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    char *s = NULL;
    switch (kid) {
    case OPS_KID_KV_TQ_QJL_PACK:   s = gen_kv_tq_qjl_pack();   break;
    case OPS_KID_KV_TQ_QJL_DECODE: s = gen_kv_tq_qjl_decode(); break;
    case OPS_KID_KV_OSCAR_PACK:    s = gen_kv_oscar_pack();    break;
    case OPS_KID_KV_OSCAR_DECODE:  s = gen_kv_oscar_decode();  break;
    case OPS_KID_KV_2KB_ENCODE:    s = gen_kv_2kb_encode();    break;
    case OPS_KID_KV_2KB_DECODE:    s = gen_kv_2kb_decode();    break;
    default: return NULL;
    }
    *owned_out = s;
    return s;
}

/* =========================================================================
 * Public GPU Launchers
 * ========================================================================= */

int kiln_ops_kv_tq_qjl_pack(kiln_ops_ctx *ctx,
                            const struct kiln_ops_kv_tq_qjl_pack_desc *desc) {
    if (!ctx || !desc || !desc->src_f32 || !desc->dst_packed ||
        !desc->n_tokens || !desc->n_head_kv) return -EINVAL;
    size_t vb = kiln_kv_tq_qjl_vec_bytes(desc->d, desc->bits, desc->with_qjl);
    if (vb == 0u) return -EINVAL;

    struct ka_kv_tq_pack ka;
    memset(&ka, 0, sizeof(ka));
    ka.src_va     = kiln_gpu_buffer_address(desc->src_f32);
    ka.dst_va     = kiln_gpu_buffer_address(desc->dst_packed);
    ka.n_tokens   = desc->n_tokens;
    ka.n_head_kv  = desc->n_head_kv;
    ka.d          = desc->d;
    ka.bits       = desc->bits;
    ka.with_qjl   = desc->with_qjl ? 1u : 0u;
    ka.vec_bytes  = (uint32_t)vb;
    ka.sqrt_d     = sqrtf((float)desc->d);
    ka.inv_sqrt_d = 1.0f / ka.sqrt_d;
    kv_fill_sign_words(desc->rot_seed, ka.rot_m);
    kv_fill_sign_words(desc->jl_seed,  ka.jl_m);
    return ops_launch(ctx, OPS_KID_KV_TQ_QJL_PACK,
                      64u, 1u, 1u, desc->n_tokens, desc->n_head_kv, 1u, &ka, 1);
}

int kiln_ops_kv_tq_qjl_decode(kiln_ops_ctx *ctx,
                              const struct kiln_ops_kv_tq_qjl_decode_desc *desc) {
    if (!ctx || !desc || !desc->q_f32 || !desc->k_packed || !desc->out_f32 ||
        !desc->n_head_q || !desc->n_head_kv || (desc->n_head_q % desc->n_head_kv) != 0u ||
        !desc->n_kv) return -EINVAL;
    const bool v_fp16 = (desc->v_packed == NULL && desc->v_fp16 != NULL);
    if (!v_fp16 && !desc->v_packed) return -EINVAL;
    size_t k_str = kiln_kv_tq_qjl_vec_bytes(desc->d, desc->k_bits, desc->k_with_qjl);
    size_t v_str = v_fp16 ? ((size_t)desc->d * 2u)
                          : kiln_kv_tq_qjl_vec_bytes(desc->d, desc->v_bits, desc->v_with_qjl);
    if (k_str == 0u || v_str == 0u) return -EINVAL;

    struct ka_kv_tq_decode ka;
    memset(&ka, 0, sizeof(ka));
    ka.q_va        = kiln_gpu_buffer_address(desc->q_f32);
    ka.k_va        = kiln_gpu_buffer_address(desc->k_packed);
    ka.v_va        = kiln_gpu_buffer_address(v_fp16 ? desc->v_fp16 : desc->v_packed);
    ka.duo_va      = desc->duo_is_streaming ? kiln_gpu_buffer_address(desc->duo_is_streaming) : 0ULL;
    ka.out_va      = kiln_gpu_buffer_address(desc->out_f32);
    ka.gqa_ratio   = desc->n_head_q / desc->n_head_kv;
    ka.n_kv        = desc->n_kv;
    ka.d           = desc->d;
    ka.flags       = (desc->k_bits == 3u ? 1u : 0u)
                   | (desc->v_bits == 3u ? 2u : 0u)
                   | (desc->k_with_qjl   ? 4u : 0u)
                   | (desc->v_with_qjl   ? 8u : 0u)
                   | (v_fp16             ? 16u : 0u)
                   | (desc->duo_is_streaming ? 32u : 0u);
    ka.k_stride    = (uint32_t)k_str;
    ka.v_stride    = (uint32_t)v_str;
    ka.scale       = desc->scale;
    ka.inv_sqrt_d  = 1.0f / sqrtf((float)desc->d);
    ka.qjl_k_coeff = KILN_TQ_SQRT_PI_OVER_2 / (float)desc->d;
    ka.qjl_v_coeff = KILN_TQ_SQRT_2_OVER_PI / (float)desc->d;
    ka.duo_sink    = desc->duo_sink_len;
    ka.duo_win     = desc->duo_window_len;
    kv_fill_sign_words(desc->rot_seed, ka.rot_m);
    kv_fill_sign_words(desc->jl_seed,  ka.jl_m);
    return ops_launch(ctx, OPS_KID_KV_TQ_QJL_DECODE,
                      64u, 1u, 1u, desc->n_head_q, 1u, 1u, &ka, 1);
}

int kiln_ops_kv_oscar_pack(kiln_ops_ctx *ctx,
                           const struct kiln_ops_kv_oscar_pack_desc *desc) {
    if (!ctx || !desc || !desc->src_f32 || !desc->dst_packed ||
        !desc->n_tokens || !desc->n_head_kv ||
        (desc->d != 64u && desc->d != 128u && desc->d != 256u)) return -EINVAL;
    struct ka_kv_oscar_pack ka;
    memset(&ka, 0, sizeof(ka));
    ka.src_va     = kiln_gpu_buffer_address(desc->src_f32);
    ka.rot_va     = desc->rot_f32 ? kiln_gpu_buffer_address(desc->rot_f32) : 0ULL;
    ka.dst_va     = kiln_gpu_buffer_address(desc->dst_packed);
    ka.n_tokens   = desc->n_tokens;
    ka.n_head_kv  = desc->n_head_kv;
    ka.d          = desc->d;
    ka.stride     = (uint32_t)kiln_kv_oscar_vec_bytes(desc->d);
    ka.clip_sigma = desc->clip_sigma;
    ka.inv_d      = 1.0f / (float)desc->d;
    ka.has_rot    = desc->rot_f32 ? 1u : 0u;
    return ops_launch(ctx, OPS_KID_KV_OSCAR_PACK,
                      64u, 1u, 1u, desc->n_tokens, desc->n_head_kv, 1u, &ka, 1);
}

int kiln_ops_kv_oscar_decode(kiln_ops_ctx *ctx,
                             const struct kiln_ops_kv_oscar_decode_desc *desc) {
    if (!ctx || !desc || !desc->q_f32 || !desc->k_packed || !desc->v_packed ||
        !desc->out_f32 || !desc->n_head_q || !desc->n_head_kv ||
        (desc->n_head_q % desc->n_head_kv) != 0u || !desc->n_kv ||
        (desc->d != 64u && desc->d != 128u && desc->d != 256u)) return -EINVAL;
    const bool has_ex = (desc->k_exact_fp16 != NULL && desc->v_exact_fp16 != NULL);
    struct ka_kv_oscar_decode ka;
    memset(&ka, 0, sizeof(ka));
    ka.q_va      = kiln_gpu_buffer_address(desc->q_f32);
    ka.k_va      = kiln_gpu_buffer_address(desc->k_packed);
    ka.v_va      = kiln_gpu_buffer_address(desc->v_packed);
    ka.rot_k_va  = desc->rot_k_f32 ? kiln_gpu_buffer_address(desc->rot_k_f32) : 0ULL;
    ka.rot_v_va  = desc->rot_v_f32 ? kiln_gpu_buffer_address(desc->rot_v_f32) : 0ULL;
    ka.k_ex_va   = has_ex ? kiln_gpu_buffer_address(desc->k_exact_fp16) : 0ULL;
    ka.v_ex_va   = has_ex ? kiln_gpu_buffer_address(desc->v_exact_fp16) : 0ULL;
    ka.out_va    = kiln_gpu_buffer_address(desc->out_f32);
    ka.gqa_ratio = desc->n_head_q / desc->n_head_kv;
    ka.n_kv      = desc->n_kv;
    ka.d         = desc->d;
    ka.stride    = (uint32_t)kiln_kv_oscar_vec_bytes(desc->d);
    ka.scale     = desc->scale;
    ka.n_sink    = desc->n_sink;
    ka.n_recent  = desc->n_recent;
    ka.flags     = (desc->rot_k_f32 ? 1u : 0u)
                 | (desc->rot_v_f32 ? 2u : 0u)
                 | (has_ex          ? 4u : 0u);
    return ops_launch(ctx, OPS_KID_KV_OSCAR_DECODE,
                      64u, 1u, 1u, desc->n_head_q, 1u, 1u, &ka, 1);
}

int kiln_ops_kv_2kb_encode(kiln_ops_ctx *ctx,
                           const struct kiln_ops_kv_2kb_encode_desc *desc) {
    if (!ctx || !desc || !desc->z_lat_f32 || !desc->dst_codes ||
        !desc->n_tokens || !desc->d_lat || (desc->d_lat & 31u) != 0u) return -EINVAL;
    uint32_t nb = desc->d_lat / 32u;
    struct ka_kv_2kb_encode ka;
    memset(&ka, 0, sizeof(ka));
    ka.z_va         = kiln_gpu_buffer_address(desc->z_lat_f32);
    ka.dst_va       = kiln_gpu_buffer_address(desc->dst_codes);
    ka.d_lat        = desc->d_lat;
    ka.n_lat_blocks = nb;
    ka.tok_stride   = nb * 18u;
    return ops_launch(ctx, OPS_KID_KV_2KB_ENCODE,
                      64u, 1u, 1u, nb, desc->n_tokens, 1u, &ka, 1);
}

int kiln_ops_kv_2kb_decode(kiln_ops_ctx *ctx,
                           const struct kiln_ops_kv_2kb_decode_desc *desc) {
    if (!ctx || !desc || !desc->q_f32 || !desc->codes_packed ||
        !desc->wk_dec_f32 || !desc->wv_dec_f32 || !desc->scratch_f32 ||
        !desc->out_f32 || !desc->n_head_q || !desc->n_head_kv ||
        (desc->n_head_q % desc->n_head_kv) != 0u || !desc->n_kv ||
        !desc->d_head || desc->d_head > 256u || !desc->d_lat ||
        (desc->d_lat & 31u) != 0u || !desc->slice_blocks) return -EINVAL;
    uint32_t nb = desc->d_lat / 32u;
    const bool has_ex = (desc->k_exact_fp16 != NULL && desc->v_exact_fp16 != NULL);
    struct ka_kv_2kb_decode ka;
    memset(&ka, 0, sizeof(ka));
    ka.q_va         = kiln_gpu_buffer_address(desc->q_f32);
    ka.codes_va     = kiln_gpu_buffer_address(desc->codes_packed);
    ka.wk_va        = kiln_gpu_buffer_address(desc->wk_dec_f32);
    ka.wv_va        = kiln_gpu_buffer_address(desc->wv_dec_f32);
    ka.k_ex_va      = has_ex ? kiln_gpu_buffer_address(desc->k_exact_fp16) : 0ULL;
    ka.v_ex_va      = has_ex ? kiln_gpu_buffer_address(desc->v_exact_fp16) : 0ULL;
    ka.scr_va       = kiln_gpu_buffer_address(desc->scratch_f32);
    ka.out_va       = kiln_gpu_buffer_address(desc->out_f32);
    ka.gqa_ratio    = desc->n_head_q / desc->n_head_kv;
    ka.n_kv         = desc->n_kv;
    ka.d_head       = desc->d_head;
    ka.n_lat_blocks = nb;
    ka.slice_off    = desc->slice_block_off % nb;
    ka.slice_blocks = desc->slice_blocks;
    ka.tok_stride   = nb * 18u;
    ka.scale        = desc->scale;
    ka.n_sink       = desc->n_sink;
    ka.n_recent     = desc->n_recent;
    ka.has_exact    = has_ex ? 1u : 0u;
    return ops_launch(ctx, OPS_KID_KV_2KB_DECODE,
                      64u, 1u, 1u, desc->n_head_q, 1u, 1u, &ka, 1);
}
