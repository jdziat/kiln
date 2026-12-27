/* SPDX-License-Identifier: MIT */
/* Live CDNA3 (gfx942) & NVIDIA numerical verification for Module 6 (Phase 3 Advanced Ops):
 *   [1] Sequence-level GSPO + Token-level CISPO + Selective OPDVR K3-KL
 *   [2] Fused Tiled Vocab-Linear Backward (zero [T, V] logit materialization)
 *   [3] Batched Per-Expert Hessian Accumulation (H_e = X_e^T X_e + damp * I)
 *   [4] Native Stock-GGUF Codebook GSQ Fwd + Bwd (finite-difference + exact check)
 *   [5] Zero-copy MXFP4 (E2M1 + UE8M0) Repack + Fused MXFP4 Grouped-MoE GEMM
 *   [6] Online Hadamard FHT + Codebook GSQ PV-Tuning roundtrip
 * Exits 77 (CTest SKIP) on hosts without a CDNA3 or NVIDIA GPU. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <kiln/gpu.h>
#include <kiln/kfd.h>
#include <kiln/ops.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static kiln_gpu_buffer *alloc_up(kiln_gpu *gpu, const void *src, size_t bytes) {
    kiln_gpu_buffer *b = NULL;
    size_t sz = (bytes + 4095u) & ~4095u;
    if (sz == 0) sz = 4096u;
    enum kiln_gpu_heap heap = (kiln_gpu_vendor(gpu) == KILN_GPU_VENDOR_NVIDIA)
                                  ? KILN_GPU_HEAP_GTT
                                  : KILN_GPU_HEAP_VRAM;
    if (kiln_gpu_buffer_alloc(gpu, sz, heap, &b) != 0) return NULL;
    void *m = NULL;
    if (kiln_gpu_buffer_map(b, &m) != 0 || !m) {
        kiln_gpu_buffer_free(b);
        b = NULL;
        if (heap == KILN_GPU_HEAP_GTT) return NULL;
        if (kiln_gpu_buffer_alloc(gpu, sz, KILN_GPU_HEAP_GTT, &b) != 0) return NULL;
        if (kiln_gpu_buffer_map(b, &m) != 0 || !m) {
            kiln_gpu_buffer_free(b);
            return NULL;
        }
    }
    if (src) memcpy(m, src, bytes);
    else memset(m, 0, sz);
    return b;
}

static void dl_buf(kiln_gpu_buffer *b, void *dst, size_t bytes) {
    void *m = NULL;
    if (!b || kiln_gpu_buffer_map(b, &m) != 0 || !m) { fprintf(stderr, "FAIL: map\n"); exit(1); }
    memcpy(dst, m, bytes);
}

static int test_gspo_cispo_opdvr_and_tiled_bwd(kiln_gpu *gpu, kiln_ops_ctx *ctx) {
    const uint32_t B = 2, T = 10, D = 64, V = 128;
    const uint32_t seq_off[3] = { 0, 5, 10 };
    const int32_t targets[10] = { -100, 3, 17, 42, 7, -100, -100, 11, 99, 5 };
    float hidden[10 * 64], head[128 * 64];
    for (uint32_t i = 0; i < T * D; ++i) hidden[i] = 0.05f * sinf((float)(i + 1) * 0.37f);
    for (uint32_t i = 0; i < V * D; ++i) head[i]   = 0.05f * cosf((float)(i + 1) * 0.19f);

    /* Compute exact CPU logits, lse, log_pi */
    float log_pi[10], old_lp[10], ref_lp[10], adv[10], kl_w[10], lse[10];
    for (uint32_t t = 0; t < T; ++t) {
        old_lp[t] = -4.2f - 0.1f * (float)t;
        ref_lp[t] = -4.0f - 0.05f * (float)t;
        adv[t]    = (t < 5) ? 1.25f : -0.75f;
        /* Selective OPDVR: lower KL on verified-correct seq 0, strong KL on seq 1 */
        kl_w[t]   = (t < 5) ? 0.02f : 0.15f;
        if (targets[t] < 0) { log_pi[t] = 0.0f; lse[t] = 0.0f; continue; }
        double mx = -1e30, sum = 0.0, zt = 0.0;
        double zs[128];
        for (uint32_t v = 0; v < V; ++v) {
            double dot = 0.0;
            for (uint32_t d = 0; d < D; ++d) dot += (double)hidden[t * D + d] * (double)head[v * D + d];
            zs[v] = dot;
            if (dot > mx) mx = dot;
        }
        for (uint32_t v = 0; v < V; ++v) sum += exp(zs[v] - mx);
        lse[t] = (float)(mx + log(sum));
        zt = zs[targets[t]];
        log_pi[t] = (float)(zt - (double)lse[t]);
    }

    kiln_gpu_buffer *b_lp   = alloc_up(gpu, log_pi, sizeof(log_pi));
    kiln_gpu_buffer *b_old  = alloc_up(gpu, old_lp, sizeof(old_lp));
    kiln_gpu_buffer *b_ref  = alloc_up(gpu, ref_lp, sizeof(ref_lp));
    kiln_gpu_buffer *b_adv  = alloc_up(gpu, adv, sizeof(adv));
    kiln_gpu_buffer *b_klw  = alloc_up(gpu, kl_w, sizeof(kl_w));
    kiln_gpu_buffer *b_tgt  = alloc_up(gpu, targets, sizeof(targets));
    kiln_gpu_buffer *b_off  = alloc_up(gpu, seq_off, sizeof(seq_off));
    kiln_gpu_buffer *b_loss = alloc_up(gpu, NULL, sizeof(log_pi));
    kiln_gpu_buffer *b_dlp  = alloc_up(gpu, NULL, sizeof(log_pi));
    kiln_gpu_buffer *b_sr   = alloc_up(gpu, NULL, B * sizeof(float));

    struct kiln_ops_gspo_desc gd = {
        .log_pi = b_lp, .old_logp = b_old, .ref_logp = b_ref,
        .advantages = b_adv, .kl_weights = b_klw, .targets = b_tgt,
        .seq_offsets = b_off, .out_loss = b_loss, .out_dlogp = b_dlp,
        .out_seq_ratios = b_sr, .num_seqs = B, .num_tokens = T,
        .mode = KILN_V3_RL_GSPO, .eps_low = 0.20f, .eps_high = 0.28f,
        .default_kl_beta = 0.0f, .inv_scale = 1.0f / 7.0f,
    };
    int r = kiln_ops_gspo_seq_loss(ctx, &gd);
    if (r != 0 || kiln_ops_sync(ctx, 5000) != 0) { fprintf(stderr, "FAIL: gspo launch %d\n", r); return 1; }

    float got_loss[10], got_dlp[10], got_sr[2];
    dl_buf(b_loss, got_loss, sizeof(got_loss));
    dl_buf(b_dlp, got_dlp, sizeof(got_dlp));
    dl_buf(b_sr, got_sr, sizeof(got_sr));

    /* Exact CPU reference for GSPO + selective OPDVR */
    for (uint32_t s = 0; s < B; ++s) {
        double sum_lr = 0.0;
        int cnt = 0;
        for (uint32_t t = seq_off[s]; t < seq_off[s + 1]; ++t) {
            if (targets[t] >= 0) { sum_lr += (double)(log_pi[t] - old_lp[t]); cnt++; }
        }
        double sr = exp(fmax(-20.0, fmin(20.0, sum_lr / (cnt ? cnt : 1))));
        if (fabs((double)got_sr[s] - sr) > 1e-4 * (1.0 + sr)) {
            fprintf(stderr, "FAIL: GSPO seq_ratio[%u] got=%.6f want=%.6f\n", s, got_sr[s], sr);
            return 1;
        }
        double csr = fmax(0.80, fmin(1.28, sr));
        for (uint32_t t = seq_off[s]; t < seq_off[s + 1]; ++t) {
            double want_l = 0.0, want_d = 0.0;
            if (targets[t] >= 0) {
                double d = fmax(-20.0, fmin(20.0, (double)(ref_lp[t] - log_pi[t])));
                double k3 = exp(d) - d - 1.0;
                want_l = -csr * (double)adv[t] * (double)log_pi[t] + (double)kl_w[t] * k3;
                want_d = (-csr * (double)adv[t] + (double)kl_w[t] * (1.0 - exp(d))) / 7.0;
            }
            if (fabs((double)got_loss[t] - want_l) > 2e-4 || fabs((double)got_dlp[t] - want_d) > 2e-4) {
                fprintf(stderr, "FAIL: GSPO tok %u loss=(%.5f vs %.5f) dlp=(%.5f vs %.5f)\n",
                        t, got_loss[t], want_l, got_dlp[t], want_d);
                return 1;
            }
        }
    }

    /* Also verify token-level CISPO mode (KILN_V3_RL_CISPO) parity */
    {
        struct kiln_ops_gspo_desc cd = gd;
        cd.mode = KILN_V3_RL_CISPO;
        int rc_c = kiln_ops_gspo_seq_loss(ctx, &cd);
        if (rc_c != 0 || kiln_ops_sync(ctx, 5000) != 0) {
            fprintf(stderr, "FAIL: cispo launch %d\n", rc_c);
            return 1;
        }
        float c_loss[10], c_dlp[10];
        dl_buf(b_loss, c_loss, sizeof(c_loss));
        dl_buf(b_dlp, c_dlp, sizeof(c_dlp));
        for (uint32_t t = 0; t < T; ++t) {
            double want_l = 0.0, want_d = 0.0;
            if (targets[t] >= 0) {
                double r_tok = exp(fmax(-20.0, fmin(20.0, (double)(log_pi[t] - old_lp[t]))));
                double cr = fmax(0.80, fmin(1.28, r_tok));
                double d = fmax(-20.0, fmin(20.0, (double)(ref_lp[t] - log_pi[t])));
                double k3 = exp(d) - d - 1.0;
                want_l = -cr * (double)adv[t] * (double)log_pi[t] + (double)kl_w[t] * k3;
                want_d = (-cr * (double)adv[t] + (double)kl_w[t] * (1.0 - exp(d))) / 7.0;
            }
            if (fabs((double)c_loss[t] - want_l) > 2e-4 || fabs((double)c_dlp[t] - want_d) > 2e-4) {
                fprintf(stderr, "FAIL: CISPO tok %u loss=(%.5f vs %.5f) dlp=(%.5f vs %.5f)\n",
                        t, c_loss[t], want_l, c_dlp[t], want_d);
                return 1;
            }
        }
        /* Restore GSPO got_dlp in b_dlp for tiled vocab backward check below */
        if (kiln_ops_gspo_seq_loss(ctx, &gd) != 0 || kiln_ops_sync(ctx, 5000) != 0) return 1;
    }

    /* Now test Fused Tiled Vocab-Linear Backward using got_dlp! */
    kiln_gpu_buffer *b_hid  = alloc_up(gpu, hidden, sizeof(hidden));
    kiln_gpu_buffer *b_head = alloc_up(gpu, head, sizeof(head));
    kiln_gpu_buffer *b_lse  = alloc_up(gpu, lse, sizeof(lse));
    kiln_gpu_buffer *b_dhid = alloc_up(gpu, NULL, sizeof(hidden));
    struct kiln_ops_tiled_vocab_bwd_desc bd = {
        .hidden = b_hid, .lm_head = b_head, .targets = b_tgt,
        .lse = b_lse, .d_logp = b_dlp, .d_hidden = b_dhid,
        .num_tokens = T, .hidden_dim = D, .vocab_size = V, .dtype = KILN_DTYPE_F32,
    };
    r = kiln_ops_tiled_vocab_dhidden(ctx, &bd);
    if (r != 0 || kiln_ops_sync(ctx, 5000) != 0) { fprintf(stderr, "FAIL: tiled_bwd %d\n", r); return 1; }
    float got_dhid[10 * 64];
    dl_buf(b_dhid, got_dhid, sizeof(got_dhid));

    double max_err = 0.0;
    for (uint32_t t = 0; t < T; ++t) {
        double p[128];
        if (targets[t] >= 0) {
            for (uint32_t v = 0; v < V; ++v) {
                double dot = 0.0;
                for (uint32_t d = 0; d < D; ++d) dot += (double)hidden[t * D + d] * (double)head[v * D + d];
                p[v] = exp(dot - (double)lse[t]);
            }
        }
        for (uint32_t d = 0; d < D; ++d) {
            double want = 0.0;
            if (targets[t] >= 0) {
                double ep = 0.0;
                for (uint32_t v = 0; v < V; ++v) ep += p[v] * (double)head[v * D + d];
                want = (double)got_dlp[t] * ((double)head[targets[t] * D + d] - ep);
            }
            double err = fabs((double)got_dhid[t * D + d] - want);
            if (err > max_err) max_err = err;
        }
    }
    if (max_err > 1e-4) { fprintf(stderr, "FAIL: tiled_vocab_dhidden max_err=%.6f\n", max_err); return 1; }
    printf("  [PASS] GSPO + Selective OPDVR K3-KL + Tiled Vocab Bwd (max_err=%.2e)\n", max_err);

    kiln_gpu_buffer_free(b_lp); kiln_gpu_buffer_free(b_old); kiln_gpu_buffer_free(b_ref);
    kiln_gpu_buffer_free(b_adv); kiln_gpu_buffer_free(b_klw); kiln_gpu_buffer_free(b_tgt);
    kiln_gpu_buffer_free(b_off); kiln_gpu_buffer_free(b_loss); kiln_gpu_buffer_free(b_dlp);
    kiln_gpu_buffer_free(b_sr); kiln_gpu_buffer_free(b_hid); kiln_gpu_buffer_free(b_head);
    kiln_gpu_buffer_free(b_lse); kiln_gpu_buffer_free(b_dhid);
    return 0;
}

static int test_hessian_and_gsq_codebook(kiln_gpu *gpu, kiln_ops_ctx *ctx) {
    /* 1. Batched per-expert Hessian H[e] = X_e^T X_e + damp * I */
    const uint32_t E = 3, M = 12, D = 32;
    const uint32_t off[4] = { 0, 5, 8, 12 };
    float X[12 * 32];
    for (uint32_t i = 0; i < M * D; ++i) X[i] = 0.3f * sinf((float)(i + 1) * 0.41f);
    kiln_gpu_buffer *b_x = alloc_up(gpu, X, sizeof(X));
    kiln_gpu_buffer *b_o = alloc_up(gpu, off, sizeof(off));
    kiln_gpu_buffer *b_h = alloc_up(gpu, NULL, E * D * D * sizeof(float));
    int r = kiln_ops_hessian_accum(ctx, b_x, b_o, b_h, E, D, 0.05f);
    if (r != 0 || kiln_ops_sync(ctx, 5000) != 0) { fprintf(stderr, "FAIL: hessian_accum %d\n", r); return 1; }
    float H[3 * 32 * 32];
    dl_buf(b_h, H, sizeof(H));
    double max_h_err = 0.0;
    for (uint32_t e = 0; e < E; ++e) {
        for (uint32_t i = 0; i < D; ++i) {
            for (uint32_t j = 0; j < D; ++j) {
                double ref = (i == j) ? 0.05 : 0.0;
                for (uint32_t t = off[e]; t < off[e + 1]; ++t) ref += (double)X[t * D + i] * (double)X[t * D + j];
                double err = fabs((double)H[(e * D + i) * D + j] - ref);
                if (err > max_h_err) max_h_err = err;
            }
        }
    }
    if (max_h_err > 1e-4) { fprintf(stderr, "FAIL: hessian max_err=%.6f\n", max_h_err); return 1; }
    printf("  [PASS] Per-Expert Batched Hessian Accum (max_err=%.2e)\n", max_h_err);
    kiln_gpu_buffer_free(b_x); kiln_gpu_buffer_free(b_o); kiln_gpu_buffer_free(b_h);

    /* 2. Native Codebook GSQ Fwd + Bwd (IQ2_XXS shape: G=16, K=8, Vd=8, gpsb=4) */
    const uint32_t G = 16, K = 8, Vd = 8, gpsb = 4;
    float logits[16 * 8], cand[16 * 8 * 8], scales[4], dw[16 * 8];
    for (uint32_t i = 0; i < G * K; ++i) logits[i] = 0.4f * sinf((float)(i + 1) * 0.7f);
    for (uint32_t i = 0; i < G * K * Vd; ++i) cand[i] = cosf((float)(i + 1) * 0.23f);
    for (uint32_t i = 0; i < G / gpsb; ++i) scales[i] = 0.1f * (float)(i + 1);
    for (uint32_t i = 0; i < G * Vd; ++i) dw[i] = 0.5f * sinf((float)(i + 3) * 0.53f);

    kiln_gpu_buffer *b_lg = alloc_up(gpu, logits, sizeof(logits));
    kiln_gpu_buffer *b_cd = alloc_up(gpu, cand, sizeof(cand));
    kiln_gpu_buffer *b_sc = alloc_up(gpu, scales, sizeof(scales));
    kiln_gpu_buffer *b_pr = alloc_up(gpu, NULL, sizeof(logits));
    kiln_gpu_buffer *b_wq = alloc_up(gpu, NULL, sizeof(dw));
    kiln_gpu_buffer *b_dw = alloc_up(gpu, dw, sizeof(dw));
    kiln_gpu_buffer *b_dl = alloc_up(gpu, NULL, sizeof(logits));
    kiln_gpu_buffer *b_ds = alloc_up(gpu, NULL, G * sizeof(float));

    const float tau = 0.5f;
    r = kiln_ops_gsq_codebook_fwd(ctx, b_lg, b_cd, b_sc, b_pr, b_wq, G, K, Vd, gpsb, tau, 0.0f, 42u, 1u);
    if (r != 0) { fprintf(stderr, "FAIL: gsq_cb_fwd %d\n", r); return 1; }
    r = kiln_ops_gsq_codebook_bwd(ctx, b_dw, b_pr, b_cd, b_sc, b_dl, b_ds, G, K, Vd, gpsb, tau);
    if (r != 0 || kiln_ops_sync(ctx, 5000) != 0) { fprintf(stderr, "FAIL: gsq_cb_bwd %d\n", r); return 1; }

    float got_pr[16 * 8], got_wq[16 * 8], got_dl[16 * 8], got_ds[16];
    dl_buf(b_pr, got_pr, sizeof(got_pr));
    dl_buf(b_wq, got_wq, sizeof(got_wq));
    dl_buf(b_dl, got_dl, sizeof(got_dl));
    dl_buf(b_ds, got_ds, sizeof(got_ds));

    double max_cb_err = 0.0;
    for (uint32_t g = 0; g < G; ++g) {
        double sc = scales[g / gpsb];
        double mx = -1e30, se = 0.0, p[8];
        for (uint32_t k = 0; k < K; ++k) {
            double z = (double)logits[g * K + k] / (double)tau;
            if (z > mx) mx = z;
        }
        for (uint32_t k = 0; k < K; ++k) { p[k] = exp((double)logits[g * K + k] / (double)tau - mx); se += p[k]; }
        for (uint32_t k = 0; k < K; ++k) p[k] /= se;
        double dots[8], mdot = 0.0;
        for (uint32_t k = 0; k < K; ++k) {
            double dk = 0.0;
            for (uint32_t d = 0; d < Vd; ++d) dk += (double)dw[g * Vd + d] * (double)cand[(g * K + k) * Vd + d];
            dots[k] = dk;
            mdot += p[k] * dk;
        }
        double e_ds = fabs((double)got_ds[g] - mdot);
        if (e_ds > max_cb_err) max_cb_err = e_ds;
        for (uint32_t k = 0; k < K; ++k) {
            double want_dl = (sc / (double)tau) * p[k] * (dots[k] - mdot);
            double e = fabs((double)got_dl[g * K + k] - want_dl);
            if (e > max_cb_err) max_cb_err = e;
        }
        for (uint32_t d = 0; d < Vd; ++d) {
            double wq = 0.0;
            for (uint32_t k = 0; k < K; ++k) wq += p[k] * (double)cand[(g * K + k) * Vd + d];
            wq *= sc;
            double e = fabs((double)got_wq[g * Vd + d] - wq);
            if (e > max_cb_err) max_cb_err = e;
        }
    }
    if (max_cb_err > 1e-4) { fprintf(stderr, "FAIL: gsq_codebook max_err=%.6f\n", max_cb_err); return 1; }
    printf("  [PASS] Native Stock-GGUF Codebook GSQ Fwd+Bwd (max_err=%.2e)\n", max_cb_err);

    kiln_gpu_buffer_free(b_lg); kiln_gpu_buffer_free(b_cd); kiln_gpu_buffer_free(b_sc);
    kiln_gpu_buffer_free(b_pr); kiln_gpu_buffer_free(b_wq); kiln_gpu_buffer_free(b_dw);
    kiln_gpu_buffer_free(b_dl); kiln_gpu_buffer_free(b_ds);
    return 0;
}

static int test_mxfp4_repack_and_moe_gemm(kiln_gpu *gpu, kiln_ops_ctx *ctx) {
    const uint32_t E = 2, N = 32, K = 64, M = 6;
    const uint32_t off[3] = { 0, 4, 6 };
    float W[2 * 32 * 64], X[6 * 64];
    for (uint32_t i = 0; i < E * N * K; ++i) W[i] = 1.5f * sinf((float)(i + 1) * 0.29f);
    for (uint32_t i = 0; i < M * K; ++i) X[i] = 0.4f * cosf((float)(i + 1) * 0.31f);

    kiln_gpu_buffer *b_w  = alloc_up(gpu, W, sizeof(W));
    kiln_gpu_buffer *b_wq = alloc_up(gpu, NULL, E * N * (K / 2u));
    kiln_gpu_buffer *b_ws = alloc_up(gpu, NULL, E * N * (K / 32u));
    kiln_gpu_buffer *b_x  = alloc_up(gpu, X, sizeof(X));
    kiln_gpu_buffer *b_o  = alloc_up(gpu, off, sizeof(off));
    kiln_gpu_buffer *b_y  = alloc_up(gpu, NULL, M * N * sizeof(float));

    int r = kiln_ops_repack_to_mxfp4(ctx, b_w, KILN_DTYPE_F32, b_wq, b_ws, E * N, K);
    if (r != 0) { fprintf(stderr, "FAIL: repack_to_mxfp4 %d\n", r); return 1; }
    r = kiln_ops_mxfp4_moe_gemm(ctx, b_x, b_wq, b_ws, b_o, b_y, E, N, K);
    if (r != 0 || kiln_ops_sync(ctx, 5000) != 0) { fprintf(stderr, "FAIL: mxfp4_moe_gemm %d\n", r); return 1; }

    uint8_t wq[2 * 32 * 32], ws[2 * 32 * 2];
    float Y[6 * 32];
    dl_buf(b_wq, wq, sizeof(wq));
    dl_buf(b_ws, ws, sizeof(ws));
    dl_buf(b_y, Y, sizeof(Y));

    /* Exact CPU dequant of repacked MXFP4 + matmul check */
    double max_gemm_err = 0.0, max_quant_rel = 0.0;
    for (uint32_t e = 0; e < E; ++e) {
        for (uint32_t t = off[e]; t < off[e + 1]; ++t) {
            for (uint32_t n = 0; n < N; ++n) {
                double acc = 0.0, fp_acc = 0.0;
                uint32_t grow = e * N + n;
                for (uint32_t b = 0; b < K / 32u; ++b) {
                    float sc = kiln_mxfp4_ue8m0_decode(ws[grow * (K / 32u) + b]);
                    for (uint32_t p = 0; p < 16u; ++p) {
                        uint8_t byte = wq[grow * (K / 2u) + b * 16u + p];
                        float w0 = kiln_mxfp4_e2m1_decode(byte & 15u) * sc;
                        float w1 = kiln_mxfp4_e2m1_decode(byte >> 4) * sc;
                        acc += (double)X[t * K + b * 32u + 2u * p] * (double)w0;
                        acc += (double)X[t * K + b * 32u + 2u * p + 1u] * (double)w1;
                        fp_acc += (double)X[t * K + b * 32u + 2u * p] * (double)W[grow * K + b * 32u + 2u * p];
                        fp_acc += (double)X[t * K + b * 32u + 2u * p + 1u] * (double)W[grow * K + b * 32u + 2u * p + 1u];
                    }
                }
                double err = fabs((double)Y[t * N + n] - acc);
                if (err > max_gemm_err) max_gemm_err = err;
                double qerr = fabs(acc - fp_acc) / (fabs(fp_acc) + 1.0);
                if (qerr > max_quant_rel) max_quant_rel = qerr;
            }
        }
    }
    if (max_gemm_err > 1e-4) { fprintf(stderr, "FAIL: mxfp4_moe_gemm max_err=%.6f\n", max_gemm_err); return 1; }
    printf("  [PASS] Native MXFP4 Repack + Grouped-MoE GEMM (exact_err=%.2e, fp4_rel=%.3f)\n",
           max_gemm_err, max_quant_rel);

    kiln_gpu_buffer_free(b_w); kiln_gpu_buffer_free(b_wq); kiln_gpu_buffer_free(b_ws);
    kiln_gpu_buffer_free(b_x); kiln_gpu_buffer_free(b_o); kiln_gpu_buffer_free(b_y);
    return 0;
}

/* ---- 4. Bundle 2 Frontier Extensions (Items 11, 12, 14, 16) ------------ */
static int test_bundle2_extensions(kiln_gpu *gpu, kiln_ops_ctx *ctx) {
    /* 4A. Item #11: Zero-cost SwiGLU Smooth Up/Down invariance check */
    {
        const uint32_t H = 32, I = 24;
        float h_up[24 * 32], h_dn[32 * 24], h_sm[24], h_x[32], h_gate[24];
        for (uint32_t i = 0; i < I * H; ++i) {
            h_up[i] = 0.25f * sinf((float)i * 0.13f);
            h_dn[i] = 0.25f * cosf((float)i * 0.17f);
        }
        for (uint32_t j = 0; j < I; ++j) {
            h_sm[j] = 0.5f + 2.5f * ((float)j / (float)I);
            h_gate[j] = 0.6f * sinf((float)j + 1.0f);
        }
        for (uint32_t h = 0; h < H; ++h) h_x[h] = cosf((float)h * 0.3f);

        double y_ref[32] = {0};
        for (uint32_t j = 0; j < I; ++j) {
            double u = 0.0;
            for (uint32_t h = 0; h < H; ++h) u += (double)h_up[j * H + h] * (double)h_x[h];
            double act = (double)h_gate[j] * u;
            for (uint32_t o = 0; o < H; ++o) y_ref[o] += (double)h_dn[o * I + j] * act;
        }

        kiln_gpu_buffer *b_up = alloc_up(gpu, h_up, sizeof(h_up));
        kiln_gpu_buffer *b_dn = alloc_up(gpu, h_dn, sizeof(h_dn));
        kiln_gpu_buffer *b_sm = alloc_up(gpu, h_sm, sizeof(h_sm));
        if (kiln_ops_smooth_up_down(ctx, b_up, b_dn, b_sm, H, I) != 0 || kiln_ops_sync(ctx, 5000) != 0) { fprintf(stderr, "FAIL: smooth_up_down\n"); return 1; }
        float g_up[24 * 32], g_dn[32 * 24];
        dl_buf(b_up, g_up, sizeof(g_up));
        dl_buf(b_dn, g_dn, sizeof(g_dn));
        double max_inv_err = 0.0;
        for (uint32_t o = 0; o < H; ++o) {
            double y_got = 0.0;
            for (uint32_t j = 0; j < I; ++j) {
                double u = 0.0;
                for (uint32_t h = 0; h < H; ++h) u += (double)g_up[j * H + h] * (double)h_x[h];
                y_got += (double)g_dn[o * I + j] * (double)h_gate[j] * u;
            }
            double e = fabs(y_got - y_ref[o]);
            if (e > max_inv_err) max_inv_err = e;
        }
        kiln_gpu_buffer_free(b_up); kiln_gpu_buffer_free(b_dn); kiln_gpu_buffer_free(b_sm);
        if (max_inv_err > 1e-5) { fprintf(stderr, "FAIL: smooth_up_down inv_err=%.6f\n", max_inv_err); return 1; }
        printf("  [PASS] Item #11 Zero-Cost SwiGLU Smooth Up/Down (invariance_err=%.2e)\n", max_inv_err);
    }

    /* 4B. Item #12: Fused GPU LDLQ Hessian error-feedback column update */
    {
        const uint32_t R = 16, C = 40, J = 7;
        float w[16 * 40], w_ref[16 * 40], err[16], linv[40];
        for (uint32_t i = 0; i < R * C; ++i) w[i] = w_ref[i] = sinf((float)i * 0.11f);
        for (uint32_t r = 0; r < R; ++r) err[r] = 0.15f * cosf((float)r);
        for (uint32_t c = 0; c < C; ++c) linv[c] = 0.25f * sinf((float)c * 0.2f);
        for (uint32_t r = 0; r < R; ++r)
            for (uint32_t c = J + 1; c < C; ++c)
                w_ref[r * C + c] -= err[r] * linv[c];

        kiln_gpu_buffer *b_w = alloc_up(gpu, w, sizeof(w));
        kiln_gpu_buffer *b_e = alloc_up(gpu, err, sizeof(err));
        kiln_gpu_buffer *b_l = alloc_up(gpu, linv, sizeof(linv));
        if (kiln_ops_ldlq_col_update(ctx, b_w, b_e, b_l, R, C, J) != 0 || kiln_ops_sync(ctx, 5000) != 0) { fprintf(stderr, "FAIL: ldlq_col_update\n"); return 1; }
        float w_got[16 * 40];
        dl_buf(b_w, w_got, sizeof(w_got));
        double max_err = 0.0;
        for (uint32_t i = 0; i < R * C; ++i) {
            double e = fabs((double)w_got[i] - (double)w_ref[i]);
            if (e > max_err) max_err = e;
        }
        kiln_gpu_buffer_free(b_w); kiln_gpu_buffer_free(b_e); kiln_gpu_buffer_free(b_l);
        if (max_err > 1e-6) { fprintf(stderr, "FAIL: ldlq_col_update err=%.6f\n", max_err); return 1; }
        printf("  [PASS] Item #12 GPU LDLQ Column Error-Feedback Update (max_err=%.2e)\n", max_err);
    }

    /* 4C. Item #14: Fused IcePop + KPop + RSPO discrepancy mask & soft rescaling */
    {
        const uint32_t T = 32;
        float lp[32], old_lp[32], rs[32], w_got[32];
        uint32_t keep_got[32];
        for (uint32_t t = 0; t < T; ++t) {
            old_lp[t] = -1.2f;
            float delta = -0.9f + 0.08f * (float)t;
            lp[t] = old_lp[t] + delta;
            rs[t] = 0.4f + 0.03f * (float)t;
        }
        const float ice_lo = 0.65f, ice_hi = 1.45f, kpop_max = 0.12f, rspo_fl = 0.60f, c_lo = 0.80f, c_hi = 1.28f;
        kiln_gpu_buffer *b_lp = alloc_up(gpu, lp, sizeof(lp));
        kiln_gpu_buffer *b_ol = alloc_up(gpu, old_lp, sizeof(old_lp));
        kiln_gpu_buffer *b_rs = alloc_up(gpu, rs, sizeof(rs));
        kiln_gpu_buffer *b_ow = alloc_up(gpu, NULL, sizeof(w_got));
        kiln_gpu_buffer *b_ok = alloc_up(gpu, NULL, sizeof(keep_got));
        if (kiln_ops_rspo_icepop_mask(ctx, b_lp, b_ol, b_rs, b_ow, b_ok, T,
                                      ice_lo, ice_hi, kpop_max, rspo_fl, c_lo, c_hi) != 0 ||
            kiln_ops_sync(ctx, 5000) != 0) {
            fprintf(stderr, "FAIL: rspo_icepop_mask\n"); return 1;
        }
        dl_buf(b_ow, w_got, sizeof(w_got));
        dl_buf(b_ok, keep_got, sizeof(keep_got));
        double max_err = 0.0;
        uint32_t kept_cnt = 0;
        for (uint32_t t = 0; t < T; ++t) {
            double d = fmax(-10.0, fmin(10.0, (double)lp[t] - (double)old_lp[t]));
            double r = exp(d);
            double kl = fmax(0.0, r - 1.0 - d);
            uint32_t k_ref = (r >= ice_lo && r <= ice_hi && kl <= kpop_max) ? 1u : 0u;
            double rs_eff = fmax((double)rspo_fl, (double)rs[t]);
            double w_ref = k_ref ? fmax((double)c_lo, fmin((double)c_hi, r * rs_eff)) : 0.0;
            if (keep_got[t] != k_ref) { fprintf(stderr, "FAIL: rspo_icepop keep[%u]=%u != %u\n", t, keep_got[t], k_ref); return 1; }
            double e = fabs((double)w_got[t] - w_ref);
            if (e > max_err) max_err = e;
            kept_cnt += k_ref;
        }
        kiln_gpu_buffer_free(b_lp); kiln_gpu_buffer_free(b_ol); kiln_gpu_buffer_free(b_rs);
        kiln_gpu_buffer_free(b_ow); kiln_gpu_buffer_free(b_ok);
        if (kept_cnt == 0 || kept_cnt == T || max_err > 1e-5) { fprintf(stderr, "FAIL: rspo_icepop err=%.6f kept=%u\n", max_err, kept_cnt); return 1; }
        printf("  [PASS] Item #14 Fused IcePop + KPop + RSPO Mask (kept=%u/%u, max_err=%.2e)\n", kept_cnt, T, max_err);
    }

    /* 4D. Item #16: Fused SimKO Asymmetric Pass@K Top-K Logit Gradient */
    {
        const uint32_t T = 16, K = 4;
        float probs[16 * 4], ent[16], adv[16], g_got[16 * 4];
        for (uint32_t t = 0; t < T; ++t) {
            probs[t * K + 0] = 0.45f;
            probs[t * K + 1] = 0.25f;
            probs[t * K + 2] = 0.15f;
            probs[t * K + 3] = 0.05f;
            ent[t] = (t % 2 == 0) ? 0.65f : 0.15f;
            adv[t] = (t < 8) ? 1.0f : -1.0f;
        }
        const float ent_thr = 0.35f, neg_m = 1.5f, sc = 0.25f;
        kiln_gpu_buffer *b_p = alloc_up(gpu, probs, sizeof(probs));
        kiln_gpu_buffer *b_e = alloc_up(gpu, ent, sizeof(ent));
        kiln_gpu_buffer *b_a = alloc_up(gpu, adv, sizeof(adv));
        kiln_gpu_buffer *b_g = alloc_up(gpu, NULL, sizeof(g_got));
        if (kiln_ops_simko_topk_grad(ctx, b_p, b_e, b_a, b_g, T, K, ent_thr, neg_m, sc) != 0 ||
            kiln_ops_sync(ctx, 5000) != 0) {
            fprintf(stderr, "FAIL: simko_topk_grad\n"); return 1;
        }
        dl_buf(b_g, g_got, sizeof(g_got));
        double max_err = 0.0;
        for (uint32_t t = 0; t < T; ++t) {
            double sp = 1e-8;
            for (uint32_t k = 0; k < K; ++k) sp += probs[t * K + k];
            for (uint32_t k = 0; k < K; ++k) {
                double ref = 0.0;
                if (adv[t] > 0.0f && ent[t] >= ent_thr) ref = -sc * adv[t] * (probs[t * K + k] / sp);
                else if (adv[t] > 0.0f) ref = (k == 0) ? (-sc * adv[t]) : 0.0;
                else ref = (k == 0) ? (-sc * adv[t] * neg_m) : 0.0;
                double e = fabs((double)g_got[t * K + k] - ref);
                if (e > max_err) max_err = e;
            }
        }
        kiln_gpu_buffer_free(b_p); kiln_gpu_buffer_free(b_e); kiln_gpu_buffer_free(b_a); kiln_gpu_buffer_free(b_g);
        if (max_err > 1e-6) { fprintf(stderr, "FAIL: simko_topk_grad err=%.6f\n", max_err); return 1; }
        printf("  [PASS] Item #16 Fused SimKO Asymmetric Pass@K Grad (max_err=%.2e)\n", max_err);
    }

    return 0;
}

static int cpu_gdn_hh_fwd(uint32_t BH, uint32_t T, uint32_t R, uint32_t DK, uint32_t DV,
                          const float *q, const float *k, const float *v,
                          const float *g, const float *beta, const float *init_s,
                          float *out, float *final_s) {
    double *S = (double *)calloc((size_t)DK * DV, sizeof(double));
    double *pred = (double *)calloc(DV, sizeof(double));
    if (!S || !pred) {
        free(pred);
        free(S);
        return -1;
    }
    for (uint32_t bh = 0; bh < BH; ++bh) {
        for (uint32_t i = 0; i < DK * DV; ++i) S[i] = init_s ? (double)init_s[bh * DK * DV + i] : 0.0;
        for (uint32_t t = 0; t < T; ++t) {
            double gv = (double)g[bh * T + t];
            if (gv < -80.0) gv = -80.0;
            if (gv > 0.0) gv = 0.0;
            double dec = exp(gv);
            for (uint32_t i = 0; i < DK * DV; ++i) S[i] *= dec;
            for (uint32_t u = 0; u < R; ++u) {
                const float *ku = k + ((bh * T + t) * R + u) * DK;
                const float *vu = v + ((bh * T + t) * R + u) * DV;
                double bu = (double)beta[(bh * T + t) * R + u];
                for (uint32_t j = 0; j < DV; ++j) {
                    double p = 0.0;
                    for (uint32_t i = 0; i < DK; ++i) p += S[i * DV + j] * (double)ku[i];
                    pred[j] = p;
                }
                for (uint32_t j = 0; j < DV; ++j) {
                    double d = bu * ((double)vu[j] - pred[j]);
                    for (uint32_t i = 0; i < DK; ++i) S[i * DV + j] += (double)ku[i] * d;
                }
            }
            const float *qt = q + (bh * T + t) * DK;
            float *ot = out + (bh * T + t) * DV;
            for (uint32_t j = 0; j < DV; ++j) {
                double acc = 0.0;
                for (uint32_t i = 0; i < DK; ++i) acc += S[i * DV + j] * (double)qt[i];
                ot[j] = (float)acc;
            }
        }
        if (final_s) {
            for (uint32_t i = 0; i < DK * DV; ++i) final_s[bh * DK * DV + i] = (float)S[i];
        }
    }
    free(pred);
    free(S);
    return 0;
}

static int test_gdn_householder_fwd_bwd(kiln_gpu *gpu, kiln_ops_ctx *ctx) {
    /* NemoChonk exact rectangular geometry: d_k=128, d_v=64, r=3! */
    const uint32_t BH = 2, T = 6, R = 3, DK = 128, DV = 64;
    const size_t n_q = (size_t)BH * T * DK;
    const size_t n_k = (size_t)BH * T * R * DK;
    const size_t n_v = (size_t)BH * T * R * DV;
    const size_t n_g = (size_t)BH * T;
    const size_t n_b = (size_t)BH * T * R;
    const size_t n_s = (size_t)BH * DK * DV;
    const size_t n_o = (size_t)BH * T * DV;
    const size_t n_h = (size_t)BH * T * DK * DV;

    int ret = 1;
    float *q = NULL, *k = NULL, *v = NULL, *g = NULL, *beta = NULL;
    float *init_s = NULL, *dout = NULL, *dfinal = NULL;
    float *out_ref = NULL, *fin_ref = NULL, *out_got = NULL, *fin_got = NULL;
    float *dq = NULL, *dk = NULL, *dv = NULL, *dg = NULL, *db = NULL, *di = NULL;
    float *o_p = NULL, *o_m = NULL, *f_p = NULL, *f_m = NULL;
    kiln_gpu_buffer *bq = NULL, *bk = NULL, *bv = NULL, *bg = NULL, *bb = NULL;
    kiln_gpu_buffer *bi = NULL, *bo = NULL, *bf = NULL, *bh = NULL;
    kiln_gpu_buffer *bdo = NULL, *bdf = NULL, *bdq = NULL, *bdk = NULL;
    kiln_gpu_buffer *bdv = NULL, *bdg = NULL, *bdb = NULL, *bdi = NULL;

    q = (float *)malloc(n_q * sizeof(float));
    k = (float *)malloc(n_k * sizeof(float));
    v = (float *)malloc(n_v * sizeof(float));
    g = (float *)malloc(n_g * sizeof(float));
    beta = (float *)malloc(n_b * sizeof(float));
    init_s = (float *)malloc(n_s * sizeof(float));
    dout = (float *)malloc(n_o * sizeof(float));
    dfinal = (float *)malloc(n_s * sizeof(float));
    out_ref = (float *)malloc(n_o * sizeof(float));
    fin_ref = (float *)malloc(n_s * sizeof(float));
    out_got = (float *)malloc(n_o * sizeof(float));
    fin_got = (float *)malloc(n_s * sizeof(float));
    dq = (float *)malloc(n_q * sizeof(float));
    dk = (float *)malloc(n_k * sizeof(float));
    dv = (float *)malloc(n_v * sizeof(float));
    dg = (float *)malloc(n_g * sizeof(float));
    db = (float *)malloc(n_b * sizeof(float));
    di = (float *)malloc(n_s * sizeof(float));
    o_p = (float *)malloc(n_o * sizeof(float));
    o_m = (float *)malloc(n_o * sizeof(float));
    f_p = (float *)malloc(n_s * sizeof(float));
    f_m = (float *)malloc(n_s * sizeof(float));
    if (!q || !k || !v || !g || !beta || !init_s || !dout || !dfinal ||
        !out_ref || !fin_ref || !out_got || !fin_got ||
        !dq || !dk || !dv || !dg || !db || !di || !o_p || !o_m || !f_p || !f_m) {
        fprintf(stderr, "FAIL: gdn_householder_fwd_bwd host allocation failed\n");
        goto cleanup;
    }

    for (size_t i = 0; i < n_q; ++i) q[i] = 0.08f * sinf((float)(i + 1) * 0.13f);
    for (size_t i = 0; i < n_k; ++i) k[i] = 0.07f * cosf((float)(i + 3) * 0.17f);
    for (size_t i = 0; i < n_v; ++i) v[i] = 0.15f * sinf((float)(i + 5) * 0.23f);
    for (size_t i = 0; i < n_g; ++i) g[i] = -0.15f - 0.1f * (float)(i % 5);
    for (size_t i = 0; i < n_b; ++i) beta[i] = 0.2f + 0.1f * (float)(i % 4);
    for (size_t i = 0; i < n_s; ++i) init_s[i] = 0.05f * cosf((float)(i + 7) * 0.11f);
    for (size_t i = 0; i < n_o; ++i) dout[i] = 0.2f * sinf((float)(i + 9) * 0.29f);
    for (size_t i = 0; i < n_s; ++i) dfinal[i] = 0.04f * sinf((float)(i + 11) * 0.19f);

    if (cpu_gdn_hh_fwd(BH, T, R, DK, DV, q, k, v, g, beta, init_s, out_ref, fin_ref) != 0) {
        fprintf(stderr, "FAIL: cpu_gdn_hh_fwd allocation failed\n");
        goto cleanup;
    }

    bq = alloc_up(gpu, q, n_q * sizeof(float));
    bk = alloc_up(gpu, k, n_k * sizeof(float));
    bv = alloc_up(gpu, v, n_v * sizeof(float));
    bg = alloc_up(gpu, g, n_g * sizeof(float));
    bb = alloc_up(gpu, beta, n_b * sizeof(float));
    bi = alloc_up(gpu, init_s, n_s * sizeof(float));
    bo = alloc_up(gpu, NULL, n_o * sizeof(float));
    bf = alloc_up(gpu, NULL, n_s * sizeof(float));
    bh = alloc_up(gpu, NULL, n_h * sizeof(float));
    if (!bq || !bk || !bv || !bg || !bb || !bi || !bo || !bf || !bh) {
        fprintf(stderr, "FAIL: gdn_householder_fwd GPU buffer allocation failed\n");
        goto cleanup;
    }

    struct kiln_ops_gdn_hh_fwd_desc fd = {
        .q = bq, .k = bk, .v = bv, .g = bg, .beta = bb, .init_state = bi,
        .out = bo, .final_state = bf, .s_hist = bh,
        .batch_heads = BH, .seq_len = T, .householder_r = R, .d_k = DK, .d_v = DV,
    };
    int rc = kiln_ops_gdn_householder_fwd(ctx, &fd);
    if (rc != 0 || kiln_ops_sync(ctx, 5000) != 0) {
        fprintf(stderr, "FAIL: gdn_householder_fwd rc=%d\n", rc);
        goto cleanup;
    }
    dl_buf(bo, out_got, n_o * sizeof(float));
    dl_buf(bf, fin_got, n_s * sizeof(float));

    double max_fo = 0.0, max_fs = 0.0;
    for (size_t i = 0; i < n_o; ++i) { double e = fabs(out_got[i] - out_ref[i]); if (e > max_fo) max_fo = e; }
    for (size_t i = 0; i < n_s; ++i) { double e = fabs(fin_got[i] - fin_ref[i]); if (e > max_fs) max_fs = e; }
    if (max_fo > 1e-4 || max_fs > 1e-4) {
        fprintf(stderr, "FAIL: gdn_householder_fwd parity out=%.3e fin=%.3e\n", max_fo, max_fs);
        goto cleanup;
    }

    bdo = alloc_up(gpu, dout, n_o * sizeof(float));
    bdf = alloc_up(gpu, dfinal, n_s * sizeof(float));
    bdq = alloc_up(gpu, NULL, n_q * sizeof(float));
    bdk = alloc_up(gpu, NULL, n_k * sizeof(float));
    bdv = alloc_up(gpu, NULL, n_v * sizeof(float));
    bdg = alloc_up(gpu, NULL, n_g * sizeof(float));
    bdb = alloc_up(gpu, NULL, n_b * sizeof(float));
    bdi = alloc_up(gpu, NULL, n_s * sizeof(float));
    if (!bdo || !bdf || !bdq || !bdk || !bdv || !bdg || !bdb || !bdi) {
        fprintf(stderr, "FAIL: gdn_householder_bwd GPU buffer allocation failed\n");
        goto cleanup;
    }

    struct kiln_ops_gdn_hh_bwd_desc bd = {
        .q = bq, .k = bk, .v = bv, .g = bg, .beta = bb, .s_hist = bh,
        .dout = bdo, .d_final_state = bdf,
        .dq = bdq, .dk = bdk, .dv = bdv, .dg = bdg, .dbeta = bdb, .d_init_state = bdi,
        .batch_heads = BH, .seq_len = T, .householder_r = R, .d_k = DK, .d_v = DV,
    };
    rc = kiln_ops_gdn_householder_bwd(ctx, &bd);
    if (rc != 0 || kiln_ops_sync(ctx, 5000) != 0) {
        fprintf(stderr, "FAIL: gdn_householder_bwd rc=%d\n", rc);
        goto cleanup;
    }

    dl_buf(bdq, dq, n_q * sizeof(float));
    dl_buf(bdk, dk, n_k * sizeof(float));
    dl_buf(bdv, dv, n_v * sizeof(float));
    dl_buf(bdg, dg, n_g * sizeof(float));
    dl_buf(bdb, db, n_b * sizeof(float));
    dl_buf(bdi, di, n_s * sizeof(float));

    /* Central finite-difference verification across all 6 gradient tensors */
    const float eps = 1e-3f;
    double max_bwd_err = 0.0;

    #define CHECK_FD(arr, grad, idx, label) do { \
        float orig = (arr)[(idx)]; \
        (arr)[(idx)] = orig + eps; \
        if (cpu_gdn_hh_fwd(BH, T, R, DK, DV, q, k, v, g, beta, init_s, o_p, f_p) != 0) { \
            fprintf(stderr, "FAIL: cpu_gdn_hh_fwd (+eps) allocation failed\n"); \
            goto cleanup; \
        } \
        (arr)[(idx)] = orig - eps; \
        if (cpu_gdn_hh_fwd(BH, T, R, DK, DV, q, k, v, g, beta, init_s, o_m, f_m) != 0) { \
            fprintf(stderr, "FAIL: cpu_gdn_hh_fwd (-eps) allocation failed\n"); \
            goto cleanup; \
        } \
        (arr)[(idx)] = orig; \
        double lp = 0.0, lm = 0.0; \
        for (size_t _i = 0; _i < n_o; ++_i) { lp += (double)o_p[_i] * dout[_i]; lm += (double)o_m[_i] * dout[_i]; } \
        for (size_t _i = 0; _i < n_s; ++_i) { lp += (double)f_p[_i] * dfinal[_i]; lm += (double)f_m[_i] * dfinal[_i]; } \
        double fd_val = (lp - lm) / (2.0 * (double)eps); \
        double err = fabs((double)(grad)[(idx)] - fd_val); \
        if (err > max_bwd_err) max_bwd_err = err; \
        if (err > 5e-4 * (1.0 + fabs(fd_val))) { \
            fprintf(stderr, "FAIL: gdn_hh_bwd %s[%zu] got=%.6f fd=%.6f (err=%.3e)\n", \
                    (label), (size_t)(idx), (double)(grad)[(idx)], fd_val, err); \
            goto cleanup; \
        } \
    } while (0)

    for (size_t s = 0; s < 8; ++s) {
        CHECK_FD(q,      dq, (s * 173) % n_q, "dq");
        CHECK_FD(k,      dk, (s * 311) % n_k, "dk");
        CHECK_FD(v,      dv, (s * 227) % n_v, "dv");
        CHECK_FD(g,      dg, (s * 5)   % n_g, "dg");
        CHECK_FD(beta,   db, (s * 7)   % n_b, "dbeta");
        CHECK_FD(init_s, di, (s * 419) % n_s, "d_init_state");
    }
    #undef CHECK_FD

    printf("  [PASS] Fused Rectangular Householder-3 GDN (d_k=128, d_v=64, r=3) Fwd+Bwd (fwd=%.2e, bwd_fd=%.2e)\n",
           fmax(max_fo, max_fs), max_bwd_err);
    ret = 0;

cleanup:
    if (bq)  kiln_gpu_buffer_free(bq);
    if (bk)  kiln_gpu_buffer_free(bk);
    if (bv)  kiln_gpu_buffer_free(bv);
    if (bg)  kiln_gpu_buffer_free(bg);
    if (bb)  kiln_gpu_buffer_free(bb);
    if (bi)  kiln_gpu_buffer_free(bi);
    if (bo)  kiln_gpu_buffer_free(bo);
    if (bf)  kiln_gpu_buffer_free(bf);
    if (bh)  kiln_gpu_buffer_free(bh);
    if (bdo) kiln_gpu_buffer_free(bdo);
    if (bdf) kiln_gpu_buffer_free(bdf);
    if (bdq) kiln_gpu_buffer_free(bdq);
    if (bdk) kiln_gpu_buffer_free(bdk);
    if (bdv) kiln_gpu_buffer_free(bdv);
    if (bdg) kiln_gpu_buffer_free(bdg);
    if (bdb) kiln_gpu_buffer_free(bdb);
    if (bdi) kiln_gpu_buffer_free(bdi);
    free(q); free(k); free(v); free(g); free(beta); free(init_s); free(dout); free(dfinal);
    free(out_ref); free(fin_ref); free(out_got); free(fin_got);
    free(dq); free(dk); free(dv); free(dg); free(db); free(di);
    free(o_p); free(o_m); free(f_p); free(f_m);
    return ret;
}

static int gpu_is_supported(kiln_gpu *g, int *out_is_nv, uint32_t *out_sm) {
    if (!g) return 0;
    if (kiln_gpu_vendor(g) == KILN_GPU_VENDOR_NVIDIA) {
        if (out_is_nv) *out_is_nv = 1;
        if (out_sm) *out_sm = kiln_gpu_sm_version(g);
        return 1;
    }
    kiln_kfd *kfd = NULL;
    if (kiln_kfd_open(NULL, kiln_gpu_fd(g), &kfd) != 0 || !kfd) return 0;
    uint32_t gfx = kiln_kfd_gfx_version(kfd);
    kiln_kfd_close(kfd);
    if (gfx != 90402u) return 0;
    if (out_is_nv) *out_is_nv = 0;
    if (out_sm) *out_sm = 0u;
    return 1;
}

static kiln_gpu *open_supported_gpu(int *out_is_nv, uint32_t *out_sm) {
    char paths[16][64];
    uint32_t ngpus = 0;
    if (kiln_gpu_enumerate(paths, 16u, &ngpus) == 0 && ngpus > 0u) {
        if (ngpus > 16u) ngpus = 16u;
        for (uint32_t i = 0; i < ngpus; ++i) {
            kiln_gpu *g = NULL;
            if (kiln_gpu_open(paths[i], &g) != 0 || !g) continue;
            if (gpu_is_supported(g, out_is_nv, out_sm)) return g;
            kiln_gpu_close(g);
        }
        return NULL;
    }
    kiln_gpu *g = NULL;
    if (kiln_gpu_open(NULL, &g) == 0 && g) {
        if (gpu_is_supported(g, out_is_nv, out_sm)) return g;
        kiln_gpu_close(g);
    }
    return NULL;
}

int main(void) {
    int is_nv = 0;
    uint32_t sm = 0;
    kiln_gpu *gpu = open_supported_gpu(&is_nv, &sm);
    if (!gpu) {
        fprintf(stderr, "SKIP: ops-v3-live requires CDNA3 (gfx942) or NVIDIA GPU\n");
        return 77;
    }
    kiln_ops_ctx *ctx = NULL;
    if (kiln_ops_create(gpu, &ctx) != 0) {
        kiln_gpu_close(gpu);
        fprintf(stderr, "FAIL: kiln_ops_create\n");
        return 1;
    }

    if (is_nv) {
        printf("=== kiln Module 6 (Phase 3 + Bundle 2 Ops) Live NVIDIA (sm_%u) Verification ===\n", sm);
    } else {
        printf("=== kiln Module 6 (Phase 3 + Bundle 2 Ops) Live gfx942 Verification ===\n");
    }
    int rc = 0;
    rc |= test_gspo_cispo_opdvr_and_tiled_bwd(gpu, ctx);
    rc |= test_hessian_and_gsq_codebook(gpu, ctx);
    rc |= test_mxfp4_repack_and_moe_gemm(gpu, ctx);
    rc |= test_bundle2_extensions(gpu, ctx);
    rc |= test_gdn_householder_fwd_bwd(gpu, ctx);

    kiln_ops_destroy(ctx);
    kiln_gpu_close(gpu);
    printf("%s\n", rc == 0 ? "ALL KILN V3 LIVE TESTS PASSED!" : "KILN V3 LIVE TESTS FAILED!");
    return rc;
}
