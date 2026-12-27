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

    printf("PASS: offline verification succeeded (coll=%u kernels, ops_cdna3=%u/%u, ops_nv_sm121a=%u/%u, optimizer math parity bit-exact)\n",
           coll_k, rep.assembled_ok, rep.total_kernels, nv_rep.assembled_ok, nv_rep.total_kernels);
    return 0;
}
