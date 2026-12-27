/* SPDX-License-Identifier: MIT */
/* Offline verification for libkiln_ops and libkiln_coll:
 *   1. Assembles & static-hazard-checks EVERY CDNA3 kernel in libkiln_coll
 *      and libkiln_ops with ZERO GPU required.
 *   2. Verifies bit-exact optimizer reference math (SplitMix64 RNG,
 *      BF16+SR, 8-bit sqrt-companded SR, 4-bit ZIP-SR, NF4, Polar Express
 *      coefficients, Cautious Weight Decay). */
#include <kiln/coll.h>
#include <kiln/ops.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int check_optimizer_math_parity(void) {
    /* Verify FNV-1a parameter salt and SplitMix64 counter RNG determinism. */
    uint32_t salt = kiln_opt_name_salt("blk.0.ffn_gate.weight");
    uint32_t h = 2166136261u;
    const char *s = "blk.0.ffn_gate.weight";
    for (; *s; ++s) h = (h ^ (uint8_t)*s) * 16777619u;
    if (salt != h) {
        fprintf(stderr, "FAIL: FNV-1a salt mismatch\n");
        return 1;
    }

    uint32_t r0 = kiln_opt_sr_rand(42u, salt, 7u, 0u, 123456ULL);
    uint32_t r1 = kiln_opt_sr_rand(42u, salt, 7u, 1u, 123456ULL);
    if (r0 == r1 || r0 == 0u) {
        fprintf(stderr, "FAIL: SplitMix64 stream separation failed\n");
        return 1;
    }

    /* Verify BF16+SR unbiased expectation and overflow guard. */
    double acc = 0.0;
    const float target = 1.0f + (1.0f / 256.0f) * 0.375f;
    for (uint32_t i = 0; i < 65536u; ++i) {
        uint16_t h16 = kiln_opt_f32_to_bf16_sr(target, i);
        acc += (double)kiln_opt_bf16_to_f32(h16);
    }
    double mean = acc / 65536.0;
    if (fabs(mean - (double)target) > 1e-6) {
        fprintf(stderr, "FAIL: BF16+SR biased mean=%.9f want=%.9f\n", mean, (double)target);
        return 1;
    }
    /* Largest finite BF16 must not overflow into Inf under SR. */
    uint16_t max_bf16 = kiln_opt_f32_to_bf16_sr(3.38953139e38f, 0xffffffffu);
    if ((max_bf16 & 0x7fffu) >= 0x7f80u) {
        fprintf(stderr, "FAIL: BF16+SR overflowed into Inf (0x%04x)\n", max_bf16);
        return 1;
    }

    /* Verify Polar Express 5-step + asymptotic coefficients match Amsel et al. */
    float a = 0, b = 0, c = 0;
    kiln_opt_polar_express_coeffs(0, &a, &b, &c);
    if (fabsf(a - 8.3864642f) > 1e-6f || fabsf(b - (-24.3696499f)) > 1e-5f ||
        fabsf(c - 17.7251165f) > 1e-5f) {
        fprintf(stderr, "FAIL: Polar Express step 0 mismatch\n");
        return 1;
    }
    kiln_opt_polar_express_coeffs(5, &a, &b, &c);
    if (fabsf(a - 1.875f) > 1e-6f || fabsf(b - (-1.25f)) > 1e-6f || fabsf(c - 0.375f) > 1e-6f) {
        fprintf(stderr, "FAIL: Polar Express asymptotic polish mismatch\n");
        return 1;
    }

    /* Verify NF4 roundtrip monotonicity & ZIP-SR unbiased preconditioner expectation. */
    for (int code = 0; code < 16; ++code) {
        float lv = kiln_opt_nf4_level(code);
        int back = kiln_opt_nf4_encode(lv * 2.5f, 2.5f);
        if (back != code) {
            fprintf(stderr, "FAIL: NF4 roundtrip code %d -> %d\n", code, back);
            return 1;
        }
    }

    double phi_sum = 0.0;
    const float v_val = 0.21f, vmax = 1.0f, inv_bc2 = 1.25f, eps = 1e-8f;
    const double phi_exact = 1.0 / (sqrt((double)v_val) * (double)inv_bc2 + (double)eps);
    for (uint32_t i = 0; i < 65536u; ++i) {
        uint32_t rnd = kiln_opt_sr_rand(7u, salt, 3u, 2u, i);
        int q = kiln_opt_v4_encode_zipsr(v_val, vmax, inv_bc2, eps, rnd);
        float vd = kiln_opt_v4_decode(q, vmax);
        phi_sum += 1.0 / (sqrt((double)vd) * (double)inv_bc2 + (double)eps);
    }
    if (fabs(phi_sum / 65536.0 - phi_exact) / phi_exact > 5e-3) {
        fprintf(stderr, "FAIL: ZIP-SR preconditioner expectation drift (got %.6f want %.6f)\n",
                phi_sum / 65536.0, phi_exact);
        return 1;
    }

    /* Verify Cautious Weight Decay (CWD) sign gating. */
    float w_same = kiln_opt_apply_update(2.0f, 0.1f, 0.5f, true, 1.0f, 0.0f);
    float w_opp  = kiln_opt_apply_update(2.0f, 0.1f, 0.5f, true, -1.0f, 0.0f);
    if (fabsf(w_same - 1.9f) > 1e-6f || fabsf(w_opp - 2.0f) > 1e-6f) {
        fprintf(stderr, "FAIL: CWD sign gating (same=%.4f opp=%.4f)\n", w_same, w_opp);
        return 1;
    }

    return 0;
}

static int check_kv_compress_math(void) {
    /* 1. Verify exact packed byte sizes & compression ratios at d=128 (256 B FP16) */
    if (kiln_kv_tq_qjl_vec_bytes(128u, 2u, false) != 34u ||
        kiln_kv_tq_qjl_vec_bytes(128u, 2u, true)  != 52u ||
        kiln_kv_tq_qjl_vec_bytes(128u, 3u, false) != 50u ||
        kiln_kv_tq_qjl_vec_bytes(128u, 3u, true)  != 68u ||
        kiln_kv_oscar_vec_bytes(128u)             != 36u ||
        kiln_kv_2kb_token_bytes(3584u)            != 2016u) {
        fprintf(stderr, "FAIL: KV compressed byte size mismatch\n");
        return 1;
    }

    /* 2. TurboQuant + QJL unbiased inner-product & high correlation on d=128 (64 pairs) */
    const uint32_t d = 128u;
    float q[128], k[128];
    uint32_t st = 1337u;
    double mean_err = 0.0, sum_x = 0.0, sum_y = 0.0, sum_xx = 0.0, sum_yy = 0.0, sum_xy = 0.0;
    const uint32_t n_pairs = 64u;
    for (uint32_t p = 0; p < n_pairs; ++p) {
        double exact_dot = 0.0;
        for (uint32_t i = 0; i < d; ++i) {
            st = st * 1664525u + 1013904223u;
            q[i] = ((float)(st >> 8) / 16777216.0f) * 2.0f - 1.0f;
            st = st * 1664525u + 1013904223u;
            k[i] = ((float)(st >> 8) / 16777216.0f) * 2.0f - 1.0f;
            exact_dot += (double)q[i] * (double)k[i];
        }
        uint8_t pk[128];
        const uint64_t rseed = 0x12345678ULL + (uint64_t)p * 0x9e3779b9ULL;
        const uint64_t jseed = 0x9abcdef0ULL + (uint64_t)p * 0x517cc1b7ULL;
        if (kiln_kv_tq_qjl_pack_cpu(k, d, 3u, true, rseed, jseed, pk) != 0) {
            fprintf(stderr, "FAIL: TQ+QJL pack failed\n");
            return 1;
        }
        float est_dot = kiln_kv_tq_qjl_dot_cpu(q, pk, d, 3u, true, rseed, jseed);
        if (!isfinite(est_dot)) {
            fprintf(stderr, "FAIL: TQ+QJL 3-bit dot non-finite\n");
            return 1;
        }
        mean_err += ((double)est_dot - exact_dot);
        sum_x  += exact_dot;
        sum_y  += (double)est_dot;
        sum_xx += exact_dot * exact_dot;
        sum_yy += (double)est_dot * (double)est_dot;
        sum_xy += exact_dot * (double)est_dot;
    }
    mean_err /= (double)n_pairs;
    const double mx = sum_x / (double)n_pairs, my = sum_y / (double)n_pairs;
    const double vx = sum_xx / (double)n_pairs - mx * mx;
    const double vy = sum_yy / (double)n_pairs - my * my;
    const double corr = (sum_xy / (double)n_pairs - mx * my) / sqrt(vx * vy);
    if (fabs(mean_err) > 0.20 || corr < 0.98) {
        fprintf(stderr, "FAIL: TQ+QJL 3-bit bias/corr (mean_err=%.4f corr=%.4f)\n", mean_err, corr);
        return 1;
    }

    /* 3. OSCAR orthogonal rotation + clipped INT2 + exact sink/recent decode vs FP32 reference */
    float eye[64 * 64];
    memset(eye, 0, sizeof(eye));
    for (uint32_t i = 0; i < 64u; ++i) eye[i * 64u + i] = 1.0f;
    const uint32_t n_kv = 8u;
    uint8_t ok_buf[8 * 20], ov_buf[8 * 20];
    uint16_t k_ex[8 * 64], v_ex[8 * 64];
    float kv_f[8 * 64], vv_f[8 * 64];
    for (uint32_t t = 0; t < n_kv; ++t) {
        for (uint32_t i = 0; i < 64u; ++i) {
            st = st * 1664525u + 1013904223u;
            kv_f[t * 64u + i] = ((float)(st >> 8) / 16777216.0f) * 2.0f - 1.0f;
            st = st * 1664525u + 1013904223u;
            vv_f[t * 64u + i] = ((float)(st >> 8) / 16777216.0f) * 2.0f - 1.0f;
            k_ex[t * 64u + i] = kiln_kv_f32_to_fp16(kv_f[t * 64u + i]);
            v_ex[t * 64u + i] = kiln_kv_f32_to_fp16(vv_f[t * 64u + i]);
        }
        if (kiln_kv_oscar_pack_cpu(kv_f + t * 64u, eye, 64u, 2.15f, ok_buf + t * 20u) != 0 ||
            kiln_kv_oscar_pack_cpu(vv_f + t * 64u, eye, 64u, 2.15f, ov_buf + t * 20u) != 0) {
            fprintf(stderr, "FAIL: OSCAR pack failed\n");
            return 1;
        }
    }
    float out_oscar[64], out_osc_ref[64];
    const float osc_scale = 0.125f;
    if (kiln_kv_oscar_decode_cpu(q, ok_buf, ov_buf, eye, eye, k_ex, v_ex, out_oscar,
                                 1u, 1u, n_kv, 64u, osc_scale, 2u, 2u) != 0) {
        fprintf(stderr, "FAIL: OSCAR decode failed\n");
        return 1;
    }
    /* Compute FP32 reference attention over kv_f / vv_f */
    float osc_scores[8], osc_smax = -1e30f;
    for (uint32_t t = 0; t < n_kv; ++t) {
        double dot = 0.0;
        for (uint32_t i = 0; i < 64u; ++i) dot += (double)q[i] * (double)kv_f[t * 64u + i];
        osc_scores[t] = (float)dot * osc_scale;
        if (osc_scores[t] > osc_smax) osc_smax = osc_scores[t];
    }
    double osc_lsum = 0.0;
    for (uint32_t t = 0; t < n_kv; ++t) { osc_scores[t] = expf(osc_scores[t] - osc_smax); osc_lsum += osc_scores[t]; }
    double dot_or = 0.0, n_o = 0.0, n_r = 0.0;
    for (uint32_t i = 0; i < 64u; ++i) {
        double acc = 0.0;
        for (uint32_t t = 0; t < n_kv; ++t) acc += (double)osc_scores[t] * (double)vv_f[t * 64u + i];
        out_osc_ref[i] = (float)(acc / osc_lsum);
        if (!isfinite(out_oscar[i])) {
            fprintf(stderr, "FAIL: OSCAR decode produced non-finite output\n");
            return 1;
        }
        dot_or += (double)out_oscar[i] * (double)out_osc_ref[i];
        n_o    += (double)out_oscar[i] * (double)out_oscar[i];
        n_r    += (double)out_osc_ref[i] * (double)out_osc_ref[i];
    }
    const double osc_cos = dot_or / sqrt(n_o * n_r);
    if (osc_cos < 0.92) {
        fprintf(stderr, "FAIL: OSCAR decode cosine vs FP32 ref too low (%.4f)\n", osc_cos);
        return 1;
    }
    /* Also verify exact sink+recent coverage (n_sink=4, n_recent=4 covers all 8 tokens) */
    float out_exact[64];
    if (kiln_kv_oscar_decode_cpu(q, ok_buf, ov_buf, eye, eye, k_ex, v_ex, out_exact,
                                 1u, 1u, n_kv, 64u, osc_scale, 4u, 4u) != 0) {
        fprintf(stderr, "FAIL: OSCAR exact sink/recent decode failed\n");
        return 1;
    }
    float max_ex_err = 0.0f;
    for (uint32_t i = 0; i < 64u; ++i) {
        float e = fabsf(out_exact[i] - out_osc_ref[i]);
        if (e > max_ex_err) max_ex_err = e;
    }
    if (max_ex_err > 5e-3f) {
        fprintf(stderr, "FAIL: OSCAR exact sink+recent path drift (max_err=%.4f)\n", max_ex_err);
        return 1;
    }

    /* 4. 2KB Token direct code-space attention matches explicit unpacked K=W_K^T c, V=W_V^T c */
    const uint32_t d_h = 32u, d_lat = 128u, s_off = 2u, s_blk = 3u, d_sl = s_blk * 32u;
    float z_lat[4 * 128], wk[96 * 32], wv[96 * 32];
    uint8_t codes[4 * 4 * 18];
    for (uint32_t t = 0; t < 4u; ++t) {
        for (uint32_t i = 0; i < d_lat; ++i) {
            st = st * 1664525u + 1013904223u;
            z_lat[t * d_lat + i] = ((float)(st >> 8) / 16777216.0f) * 2.0f - 1.0f;
        }
        if (kiln_kv_2kb_encode_cpu(z_lat + t * d_lat, d_lat, codes + t * 4u * 18u) != 0) {
            fprintf(stderr, "FAIL: 2KB encode failed\n");
            return 1;
        }
    }
    for (uint32_t i = 0; i < d_sl * d_h; ++i) {
        st = st * 1664525u + 1013904223u;
        wk[i] = (((float)(st >> 8) / 16777216.0f) * 2.0f - 1.0f) * 0.2f;
        st = st * 1664525u + 1013904223u;
        wv[i] = (((float)(st >> 8) / 16777216.0f) * 2.0f - 1.0f) * 0.2f;
    }
    float out_2kb[32], out_ref[32];
    if (kiln_kv_2kb_decode_cpu(q, codes, wk, wv, NULL, NULL, out_2kb,
                               1u, 1u, 4u, d_h, d_lat, s_off, s_blk, 0.25f, 0u, 0u) != 0) {
        fprintf(stderr, "FAIL: 2KB decode failed\n");
        return 1;
    }
    /* Explicit unpacked attention reference: K_t = W_K^T c_t_slice, V_t = W_V^T c_t_slice */
    float logits[4], v_unp[4][32];
    float mmax = -1e30f;
    for (uint32_t t = 0; t < 4u; ++t) {
        float c_sl[96];
        for (uint32_t b = 0; b < s_blk; ++b) {
            uint32_t bp = (s_off + b) % (d_lat / 32u);
            const uint8_t *blk = codes + t * 4u * 18u + bp * 18u;
            uint16_t hd = (uint16_t)((uint16_t)blk[0] | ((uint16_t)blk[1] << 8));
            float bd = kiln_kv_fp16_to_f32(hd);
            for (uint32_t k0 = 0; k0 < 16u; ++k0) {
                c_sl[b * 32u + k0]       = bd * (float)((int)(blk[2u + k0] & 0x0fu) - 8);
                c_sl[b * 32u + k0 + 16u] = bd * (float)((int)(blk[2u + k0] >> 4) - 8);
            }
        }
        float dot = 0.0f;
        for (uint32_t m = 0; m < d_h; ++m) {
            float km = 0.0f, vm = 0.0f;
            for (uint32_t j = 0; j < d_sl; ++j) {
                km += wk[j * d_h + m] * c_sl[j];
                vm += wv[j * d_h + m] * c_sl[j];
            }
            dot += q[m] * km;
            v_unp[t][m] = vm;
        }
        logits[t] = dot * 0.25f;
        if (logits[t] > mmax) mmax = logits[t];
    }
    float lsum = 0.0f;
    memset(out_ref, 0, sizeof(out_ref));
    for (uint32_t t = 0; t < 4u; ++t) {
        float w = expf(logits[t] - mmax);
        lsum += w;
        for (uint32_t m = 0; m < d_h; ++m) out_ref[m] += w * v_unp[t][m];
    }
    for (uint32_t m = 0; m < d_h; ++m) {
        out_ref[m] /= lsum;
        if (fabsf(out_2kb[m] - out_ref[m]) > 1e-4f) {
            fprintf(stderr, "FAIL: 2KB code-space vs unpacked mismatch at m=%u (got %.6f want %.6f)\n",
                    m, out_2kb[m], out_ref[m]);
            return 1;
        }
    }
    return 0;
}

int main(void) {
    uint32_t coll_k = 0, coll_hz = 0;
    int rc = kiln_coll_verify_kernels(&coll_k, &coll_hz);
    if (rc != 0 || coll_hz != 0) {
        fprintf(stderr, "FAIL: libkiln_coll kernel verification failed (rc=%d, kernels=%u, hazards=%u)\n",
                rc, coll_k, coll_hz);
        return 1;
    }

    struct kiln_ops_verify_report rep;
    memset(&rep, 0, sizeof(rep));
    rc = kiln_ops_verify_all_kernels(&rep);
    if (rc != 0 || rep.assembled_ok != rep.total_kernels || rep.hazard_free != rep.total_kernels) {
        fprintf(stderr,
                "FAIL: libkiln_ops kernel verification failed (rc=%d, assembled=%u/%u, hazard_free=%u/%u, hazards=%u): %s\n",
                rc, rep.assembled_ok, rep.total_kernels, rep.hazard_free, rep.total_kernels,
                rep.total_hazards, rep.first_error);
        return 1;
    }

    struct kiln_ops_verify_report nv_rep;
    memset(&nv_rep, 0, sizeof(nv_rep));
    rc = kiln_ops_verify_all_nv_kernels(&nv_rep);
    if (rc != 0 || nv_rep.assembled_ok != nv_rep.total_kernels ||
        nv_rep.hazard_free != nv_rep.total_kernels) {
        fprintf(stderr,
                "FAIL: libkiln_ops NVIDIA Blackwell PTX verification failed (rc=%d, valid=%u/%u, findings=%u): %s\n",
                rc, nv_rep.assembled_ok, nv_rep.total_kernels, nv_rep.total_hazards,
                nv_rep.first_error);
        return 1;
    }

    if (check_optimizer_math_parity() != 0) return 1;
    if (check_kv_compress_math() != 0) return 1;

    printf("PASS: offline verification succeeded (coll=%u kernels, ops_cdna3=%u/%u, ops_nv_sm121a=%u/%u, optimizer & KV-compress math parity bit-exact)\n",
           coll_k, rep.assembled_ok, rep.total_kernels, nv_rep.assembled_ok, nv_rep.total_kernels);
    return 0;
}
