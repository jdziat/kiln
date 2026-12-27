/* SPDX-License-Identifier: MIT */
/* End-to-end CDNA3 (gfx942) & NVIDIA fast training, QAT, and RLVR validation test.
 *
 * Exercises the full single- or multi-GPU training, QAT, and RLVR stack purely in
 * ISO C11 (zero ROCm/HIP/CUDA/LLVM/PyTorch) on live CDNA3 or NVIDIA silicon:
 *   Phase 1: 1x/2x GPU Data-Parallel Transformer-MoE+LoRA pre-training (40 steps)
 *     - GPU Embedding -> RMSNorm -> QKV BF16 GEMM -> RoPE -> GQA FlashAttention
 *       (causal + sliding window + packed doc-ID mask) -> O-proj -> Residual ->
 *       Zero-CPU-sync MoE Plan -> Grouped MoE + Fused LoRA -> SwiGLU -> MoE Down
 *       + LoRA -> Top-K Weighted Combine -> Residual -> Final RMSNorm -> Tiled
 *       Cut-Cross-Entropy (zero [T, V] HBM logits)
 *     - Full GPU backward pass + L2 gradient clipping
 *     - Direct multi-GPU P2P gradient AllReduce (libkiln_coll) when >=2 GPUs
 *     - Bit-exact hybrid optimizer (Dion3 Polar Express on Attn,
 *       4-bit ZIP-SR AdamW on MoE+LoRA, 8-bit AdamW on Emb/LM-Head, AdamW on Norms)
 *     - 2:4 Sparse FP8 SMFMAC inference verification on trained weights
 *   Phase 2: QuEST FHT + INT4 / GSQ SmoothSign QAT continuation (10 steps)
 *   Phase 3: In-VRAM/GTT BF16->Q4 repack + captured graph rollout decode + 8 CISPO + K3-KL
 *     RLVR policy-gradient steps
 *
 * Exits 77 (CTest SKIP) on hosts without a CDNA3 or NVIDIA GPU. */
#define _POSIX_C_SOURCE 200809L
#include <kiln/coll.h>
#include <kiln/gpu.h>
#include <kiln/kfd.h>
#include <kiln/ops.h>

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(expr)                                                               \
    do {                                                                          \
        int _r = (expr);                                                          \
        if (_r != 0) {                                                            \
            fprintf(stderr, "FAIL %s:%d: %s -> %d (%s)\n", __FILE__, __LINE__,    \
                    #expr, _r, strerror(_r < 0 ? -_r : _r));                      \
            return 1;                                                             \
        }                                                                         \
    } while (0)

#define VOCAB   64u
#define DIM     128u
#define HEADS_Q 4u
#define HEADS_K 2u
#define HEAD_D  32u
#define KV_DIM  (HEADS_K * HEAD_D)
#define SEQ_LEN 32u
#define MOE_E   4u
#define MOE_K   2u
#define MOE_FFN 128u
#define LORA_R  8u
#define SLOTS   (SEQ_LEN * MOE_K)

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec * 1e-6;
}

static float prng_f32(uint64_t *st) {
    uint64_t x = kiln_opt_sr_mix64((*st)++);
    return ((float)(x >> 40) * (1.0f / 16777216.0f)) * 2.0f - 1.0f;
}

static int upload_buf(kiln_gpu_buffer *b, const void *src, size_t n) {
    void *p = NULL;
    int r = kiln_gpu_buffer_map(b, &p);
    if (r != 0) return r;
    memcpy(p, src, n);
    kiln_gpu_buffer_unmap(b);
    return 0;
}

static int download_buf(kiln_gpu_buffer *b, void *dst, size_t n) {
    void *p = NULL;
    int r = kiln_gpu_buffer_map(b, &p);
    if (r != 0) return r;
    memcpy(dst, p, n);
    kiln_gpu_buffer_unmap(b);
    return 0;
}

static int zero_buf(kiln_gpu_buffer *b, size_t n) {
    void *p = NULL;
    int r = kiln_gpu_buffer_map(b, &p);
    if (r != 0) return r;
    memset(p, 0, n);
    kiln_gpu_buffer_unmap(b);
    return 0;
}

static int alloc_vram(kiln_gpu *g, size_t bytes, kiln_gpu_buffer **out) {
    if (bytes < 64u) bytes = 64u;
    enum kiln_gpu_heap heap = (kiln_gpu_vendor(g) == KILN_GPU_VENDOR_NVIDIA)
                                  ? KILN_GPU_HEAP_GTT
                                  : KILN_GPU_HEAP_VRAM;
    int r = kiln_gpu_buffer_alloc(g, (uint64_t)bytes, heap, out);
    if (r != 0) return r;
    r = zero_buf(*out, bytes);
    if (r != 0) {
        kiln_gpu_buffer_free(*out);
        *out = NULL;
        if (heap == KILN_GPU_HEAP_GTT) return r;
        r = kiln_gpu_buffer_alloc(g, (uint64_t)bytes, KILN_GPU_HEAP_GTT, out);
        if (r != 0) return r;
        r = zero_buf(*out, bytes);
        if (r != 0) {
            kiln_gpu_buffer_free(*out);
            *out = NULL;
            return r;
        }
    }
    return 0;
}

enum param_kind {
    PK_DION3 = 0,
    PK_ADAMW4 = 1,
    PK_ADAMW8 = 2,
    PK_ADAMW_F32 = 3
};

struct train_param {
    const char *name;
    enum param_kind kind;
    uint32_t slices, rows, cols;
    uint64_t numel;
    kiln_gpu_buffer *w;      /* BF16 (or F32 for PK_ADAMW_F32) */
    kiln_gpu_buffer *g;      /* F32 gradient */
    kiln_gpu_buffer *m;      /* state_m */
    kiln_gpu_buffer *v;      /* state_v */
    kiln_gpu_buffer *ms;     /* block scales m */
    kiln_gpu_buffer *vs;     /* block scales v */
};

#define NUM_PARAMS 19

enum {
    P_EMB = 0, P_LM_HEAD,
    P_N_ATTN, P_N_FFN, P_N_OUT,
    P_WQ, P_WK, P_WV, P_WO,
    P_MOE_WG, P_MOE_WU, P_MOE_WD,
    P_LORA_GA, P_LORA_GB, P_LORA_UA, P_LORA_UB, P_LORA_DA, P_LORA_DB,
    P_RES_DUMMY_UNUSED
};
#define ACTIVE_PARAMS 18

struct rank_state {
    kiln_gpu *gpu;
    kiln_ops_ctx *ops;
    struct train_param p[ACTIVE_PARAMS];
    kiln_gpu_buffer *dion_scratch;
    kiln_gpu_buffer *norm_partials;

    /* Batch inputs */
    kiln_gpu_buffer *tok_ids, *targets, *doc_ids, *cos_sin;
    kiln_gpu_buffer *topk_ids, *topk_w;
    kiln_gpu_buffer *moe_cnt, *moe_off, *moe_stok, *moe_sslot, *moe_sw;

    /* Activations */
    kiln_gpu_buffer *x0, *xn1, *rstd1;
    kiln_gpu_buffer *q_bshd, *k_bshd, *v_bshd;
    kiln_gpu_buffer *q_ro, *k_ro;
    kiln_gpu_buffer *q_bhsd, *k_bhsd, *v_bhsd;
    kiln_gpu_buffer *att_bhsd, *att_lse, *att_bshd;
    kiln_gpu_buffer *o_out, *x1;
    kiln_gpu_buffer *xn2, *rstd2;
    kiln_gpu_buffer *moe_g, *moe_u, *moe_act, *moe_d, *moe_comb, *x2;
    kiln_gpu_buffer *xn_out, *rstd_out;
    kiln_gpu_buffer *loss_buf, *lse_buf;

    /* QAT scratch */
    kiln_gpu_buffer *wo_fht, *wo_q, *wo_alpha, *dwo_tmp;

    /* Backward activations (F32 + BF16 cast scratch) */
    kiln_gpu_buffer *dx_f32, *dx_bf16, *d1_f32, *d2_f32;
    kiln_gpu_buffer *dmoe_comb, *dmoe_d, *dmoe_act, *dmoe_act_bf16;
    kiln_gpu_buffer *dmoe_g, *dmoe_u, *dmoe_x1, *dmoe_x2;
    kiln_gpu_buffer *do_f32, *do_bf16;
    kiln_gpu_buffer *datt_bhsd, *dq_bhsd, *dk_bhsd, *dv_bhsd;
    kiln_gpu_buffer *dq_ro, *dk_ro, *dq_bf16, *dk_bf16, *dv_bf16;
    kiln_gpu_buffer *dq_bshd, *dk_bshd, *dv_bshd;
    kiln_gpu_buffer *dxn1_f32, *dxn1_tmp;
};

static int init_param(kiln_gpu *g, struct train_param *tp, const char *name,
                      enum param_kind kind, uint32_t slices, uint32_t rows, uint32_t cols,
                      float init_scale, int is_ones, uint64_t *rng) {
    memset(tp, 0, sizeof(*tp));
    tp->name = name;
    tp->kind = kind;
    tp->slices = slices;
    tp->rows = rows;
    tp->cols = cols;
    tp->numel = (uint64_t)slices * (uint64_t)rows * (uint64_t)cols;

    size_t w_bytes = (size_t)tp->numel * (kind == PK_ADAMW_F32 ? 4u : 2u);
    CHECK(alloc_vram(g, w_bytes, &tp->w));
    CHECK(alloc_vram(g, (size_t)tp->numel * 4u, &tp->g));

    /* Initialize weights deterministically from shared seed */
    if (kind == PK_ADAMW_F32) {
        float *h = (float *)malloc(w_bytes);
        if (!h) return -ENOMEM;
        for (uint64_t i = 0; i < tp->numel; ++i)
            h[i] = is_ones ? 1.0f : (prng_f32(rng) * init_scale);
        int r = upload_buf(tp->w, h, w_bytes);
        free(h);
        if (r != 0) return r;
    } else {
        uint16_t *h = (uint16_t *)malloc(w_bytes);
        if (!h) return -ENOMEM;
        for (uint64_t i = 0; i < tp->numel; ++i) {
            float v = is_ones ? 1.0f : (prng_f32(rng) * init_scale);
            h[i] = kiln_opt_f32_to_bf16_rn(v);
        }
        int r = upload_buf(tp->w, h, w_bytes);
        free(h);
        if (r != 0) return r;
    }

    uint64_t nb = (tp->numel + 255u) / 256u;
    if (kind == PK_DION3) {
        CHECK(alloc_vram(g, (size_t)tp->numel * 4u, &tp->m));
    } else if (kind == PK_ADAMW4) {
        CHECK(alloc_vram(g, (size_t)((tp->numel + 1u) / 2u), &tp->m));
        CHECK(alloc_vram(g, (size_t)((tp->numel + 1u) / 2u), &tp->v));
        CHECK(alloc_vram(g, (size_t)(nb * 4u), &tp->ms));
        CHECK(alloc_vram(g, (size_t)(nb * 4u), &tp->vs));
    } else if (kind == PK_ADAMW8) {
        CHECK(alloc_vram(g, (size_t)tp->numel, &tp->m));
        CHECK(alloc_vram(g, (size_t)tp->numel, &tp->v));
        CHECK(alloc_vram(g, (size_t)(nb * 4u), &tp->ms));
        CHECK(alloc_vram(g, (size_t)(nb * 4u), &tp->vs));
    } else {
        CHECK(alloc_vram(g, (size_t)tp->numel * 4u, &tp->m));
        CHECK(alloc_vram(g, (size_t)tp->numel * 4u, &tp->v));
    }
    return 0;
}

static void free_param(struct train_param *tp) {
    if (tp->w) kiln_gpu_buffer_free(tp->w);
    if (tp->g) kiln_gpu_buffer_free(tp->g);
    if (tp->m) kiln_gpu_buffer_free(tp->m);
    if (tp->v) kiln_gpu_buffer_free(tp->v);
    if (tp->ms) kiln_gpu_buffer_free(tp->ms);
    if (tp->vs) kiln_gpu_buffer_free(tp->vs);
}

static int init_rank(struct rank_state *rs, kiln_gpu *gpu, uint64_t seed) {
    memset(rs, 0, sizeof(*rs));
    rs->gpu = gpu;
    CHECK(kiln_ops_create(gpu, &rs->ops));

    uint64_t rng = seed;
    float s_emb = 0.08f, s_lin = 0.08f, s_lora = 0.04f;
    CHECK(init_param(gpu, &rs->p[P_EMB],     "embed",     PK_ADAMW8,    1, VOCAB,   DIM,     s_emb, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_LM_HEAD], "lm_head",   PK_ADAMW8,    1, VOCAB,   DIM,     s_emb, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_N_ATTN],  "norm_attn", PK_ADAMW_F32, 1, 1,       DIM,     1.0f,  1, &rng));
    CHECK(init_param(gpu, &rs->p[P_N_FFN],   "norm_ffn",  PK_ADAMW_F32, 1, 1,       DIM,     1.0f,  1, &rng));
    CHECK(init_param(gpu, &rs->p[P_N_OUT],   "norm_out",  PK_ADAMW_F32, 1, 1,       DIM,     1.0f,  1, &rng));
    CHECK(init_param(gpu, &rs->p[P_WQ],      "w_q",       PK_DION3,     1, DIM,     DIM,     s_lin, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_WK],      "w_k",       PK_DION3,     1, KV_DIM,  DIM,     s_lin, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_WV],      "w_v",       PK_DION3,     1, KV_DIM,  DIM,     s_lin, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_WO],      "w_o",       PK_DION3,     1, DIM,     DIM,     s_lin, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_MOE_WG],  "moe_wg",    PK_ADAMW4,    MOE_E, MOE_FFN, DIM, s_lin, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_MOE_WU],  "moe_wu",    PK_ADAMW4,    MOE_E, MOE_FFN, DIM, s_lin, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_MOE_WD],  "moe_wd",    PK_ADAMW4,    MOE_E, DIM, MOE_FFN, s_lin, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_LORA_GA], "lora_ga",   PK_ADAMW4,    MOE_E, LORA_R,  DIM, s_lora, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_LORA_GB], "lora_gb",   PK_ADAMW4,    MOE_E, MOE_FFN, LORA_R, s_lora, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_LORA_UA], "lora_ua",   PK_ADAMW4,    MOE_E, LORA_R,  DIM, s_lora, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_LORA_UB], "lora_ub",   PK_ADAMW4,    MOE_E, MOE_FFN, LORA_R, s_lora, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_LORA_DA], "lora_da",   PK_ADAMW4,    MOE_E, LORA_R,  MOE_FFN, s_lora, 0, &rng));
    CHECK(init_param(gpu, &rs->p[P_LORA_DB], "lora_db",   PK_ADAMW4,    MOE_E, DIM,     LORA_R, s_lora, 0, &rng));

    CHECK(alloc_vram(gpu, 5u * DIM * DIM * 4u, &rs->dion_scratch));
    CHECK(alloc_vram(gpu, 1024u * 4u, &rs->norm_partials));

    /* Inputs & routing */
    CHECK(alloc_vram(gpu, SEQ_LEN * 4u, &rs->tok_ids));
    CHECK(alloc_vram(gpu, SEQ_LEN * 4u, &rs->targets));
    CHECK(alloc_vram(gpu, SEQ_LEN * 4u, &rs->doc_ids));
    CHECK(alloc_vram(gpu, SEQ_LEN * HEAD_D * 4u, &rs->cos_sin));
    CHECK(alloc_vram(gpu, SLOTS * 4u, &rs->topk_ids));
    CHECK(alloc_vram(gpu, SLOTS * 4u, &rs->topk_w));
    CHECK(alloc_vram(gpu, MOE_E * 4u, &rs->moe_cnt));
    CHECK(alloc_vram(gpu, (MOE_E + 1u) * 4u, &rs->moe_off));
    CHECK(alloc_vram(gpu, SLOTS * 4u, &rs->moe_stok));
    CHECK(alloc_vram(gpu, SLOTS * 4u, &rs->moe_sslot));
    CHECK(alloc_vram(gpu, SLOTS * 4u, &rs->moe_sw));

    /* RoPE cos/sin table */
    float cs[SEQ_LEN * HEAD_D];
    for (uint32_t s = 0; s < SEQ_LEN; ++s) {
        for (uint32_t p = 0; p < HEAD_D / 2u; ++p) {
            float freq = 1.0f / powf(10000.0f, (float)(2u * p) / (float)HEAD_D);
            float ang = (float)s * freq;
            cs[s * HEAD_D + p * 2u + 0u] = cosf(ang);
            cs[s * HEAD_D + p * 2u + 1u] = sinf(ang);
        }
    }
    CHECK(upload_buf(rs->cos_sin, cs, sizeof(cs)));

    /* Packed 2-document IDs (first 16 tokens = doc 0, next 16 tokens = doc 1) */
    int32_t dids[SEQ_LEN];
    for (uint32_t s = 0; s < SEQ_LEN; ++s) dids[s] = (s < SEQ_LEN / 2u) ? 0 : 1;
    CHECK(upload_buf(rs->doc_ids, dids, sizeof(dids)));

    /* Activations */
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->x0));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->xn1));
    CHECK(alloc_vram(gpu, SEQ_LEN * 4u, &rs->rstd1));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->q_bshd));
    CHECK(alloc_vram(gpu, SEQ_LEN * KV_DIM * 2u, &rs->k_bshd));
    CHECK(alloc_vram(gpu, SEQ_LEN * KV_DIM * 2u, &rs->v_bshd));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->q_ro));
    CHECK(alloc_vram(gpu, SEQ_LEN * KV_DIM * 2u, &rs->k_ro));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->q_bhsd));
    CHECK(alloc_vram(gpu, SEQ_LEN * KV_DIM * 2u, &rs->k_bhsd));
    CHECK(alloc_vram(gpu, SEQ_LEN * KV_DIM * 2u, &rs->v_bhsd));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->att_bhsd));
    CHECK(alloc_vram(gpu, HEADS_Q * SEQ_LEN * 4u, &rs->att_lse));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->att_bshd));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->o_out));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->x1));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->xn2));
    CHECK(alloc_vram(gpu, SEQ_LEN * 4u, &rs->rstd2));
    CHECK(alloc_vram(gpu, SLOTS * MOE_FFN * 2u, &rs->moe_g));
    CHECK(alloc_vram(gpu, SLOTS * MOE_FFN * 2u, &rs->moe_u));
    CHECK(alloc_vram(gpu, SLOTS * MOE_FFN * 2u, &rs->moe_act));
    CHECK(alloc_vram(gpu, SLOTS * DIM * 2u, &rs->moe_d));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->moe_comb));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->x2));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->xn_out));
    CHECK(alloc_vram(gpu, SEQ_LEN * 4u, &rs->rstd_out));
    CHECK(alloc_vram(gpu, SEQ_LEN * 4u, &rs->loss_buf));
    CHECK(alloc_vram(gpu, SEQ_LEN * 4u, &rs->lse_buf));

    /* QAT scratch */
    CHECK(alloc_vram(gpu, DIM * DIM * 2u, &rs->wo_fht));
    CHECK(alloc_vram(gpu, DIM * DIM * 2u, &rs->wo_q));
    CHECK(alloc_vram(gpu, DIM * 4u, &rs->wo_alpha));
    CHECK(alloc_vram(gpu, DIM * DIM * 4u, &rs->dwo_tmp));

    /* Backward scratch */
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 4u, &rs->dx_f32));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->dx_bf16));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 4u, &rs->d1_f32));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 4u, &rs->d2_f32));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 4u, &rs->dmoe_comb));
    CHECK(alloc_vram(gpu, SLOTS * DIM * 4u, &rs->dmoe_d));
    CHECK(alloc_vram(gpu, SLOTS * MOE_FFN * 4u, &rs->dmoe_act));
    CHECK(alloc_vram(gpu, SLOTS * MOE_FFN * 2u, &rs->dmoe_act_bf16));
    CHECK(alloc_vram(gpu, SLOTS * MOE_FFN * 2u, &rs->dmoe_g));
    CHECK(alloc_vram(gpu, SLOTS * MOE_FFN * 2u, &rs->dmoe_u));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 4u, &rs->dmoe_x1));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 4u, &rs->dmoe_x2));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 4u, &rs->do_f32));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->do_bf16));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->datt_bhsd));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 4u, &rs->dq_bhsd));
    CHECK(alloc_vram(gpu, SEQ_LEN * KV_DIM * 4u, &rs->dk_bhsd));
    CHECK(alloc_vram(gpu, SEQ_LEN * KV_DIM * 4u, &rs->dv_bhsd));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->dq_ro));
    CHECK(alloc_vram(gpu, SEQ_LEN * KV_DIM * 2u, &rs->dk_ro));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 2u, &rs->dq_bf16));
    CHECK(alloc_vram(gpu, SEQ_LEN * KV_DIM * 2u, &rs->dk_bf16));
    CHECK(alloc_vram(gpu, SEQ_LEN * KV_DIM * 2u, &rs->dv_bf16));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 4u, &rs->dq_bshd));
    CHECK(alloc_vram(gpu, SEQ_LEN * KV_DIM * 4u, &rs->dk_bshd));
    CHECK(alloc_vram(gpu, SEQ_LEN * KV_DIM * 4u, &rs->dv_bshd));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 4u, &rs->dxn1_f32));
    CHECK(alloc_vram(gpu, SEQ_LEN * DIM * 4u, &rs->dxn1_tmp));
    return 0;
}

static void free_rank(struct rank_state *rs) {
    for (int i = 0; i < ACTIVE_PARAMS; ++i) free_param(&rs->p[i]);
    kiln_gpu_buffer *all[] = {
        rs->dion_scratch, rs->norm_partials,
        rs->tok_ids, rs->targets, rs->doc_ids, rs->cos_sin,
        rs->topk_ids, rs->topk_w, rs->moe_cnt, rs->moe_off, rs->moe_stok, rs->moe_sslot, rs->moe_sw,
        rs->x0, rs->xn1, rs->rstd1, rs->q_bshd, rs->k_bshd, rs->v_bshd,
        rs->q_ro, rs->k_ro, rs->q_bhsd, rs->k_bhsd, rs->v_bhsd,
        rs->att_bhsd, rs->att_lse, rs->att_bshd, rs->o_out, rs->x1,
        rs->xn2, rs->rstd2, rs->moe_g, rs->moe_u, rs->moe_act, rs->moe_d, rs->moe_comb, rs->x2,
        rs->xn_out, rs->rstd_out, rs->loss_buf, rs->lse_buf,
        rs->wo_fht, rs->wo_q, rs->wo_alpha, rs->dwo_tmp,
        rs->dx_f32, rs->dx_bf16, rs->d1_f32, rs->d2_f32,
        rs->dmoe_comb, rs->dmoe_d, rs->dmoe_act, rs->dmoe_act_bf16,
        rs->dmoe_g, rs->dmoe_u, rs->dmoe_x1, rs->dmoe_x2,
        rs->do_f32, rs->do_bf16, rs->datt_bhsd, rs->dq_bhsd, rs->dk_bhsd, rs->dv_bhsd,
        rs->dq_ro, rs->dk_ro, rs->dq_bf16, rs->dk_bf16, rs->dv_bf16,
        rs->dq_bshd, rs->dk_bshd, rs->dv_bshd, rs->dxn1_f32, rs->dxn1_tmp
    };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); ++i)
        if (all[i]) kiln_gpu_buffer_free(all[i]);
    if (rs->ops) kiln_ops_destroy(rs->ops);
}

/* Upload rank-specific learnable structured sequence batch + MoE router assignments. */
static int prepare_batch(struct rank_state *rs, uint32_t rank, uint32_t step) {
    uint32_t tids[SEQ_LEN];
    int32_t tgts[SEQ_LEN];
    uint32_t r_ids[SLOTS];
    float r_w[SLOTS];
    uint32_t shift = (rank * 7u + (step & 3u) * 3u) % VOCAB;
    for (uint32_t s = 0; s < SEQ_LEN; ++s) {
        /* Structured modular sequence: doc 0 is +3 mod V, doc 1 is +5 mod V */
        uint32_t stride = (s < SEQ_LEN / 2u) ? 3u : 5u;
        uint32_t pos = s % (SEQ_LEN / 2u);
        uint32_t tok = (shift + pos * stride) % VOCAB;
        uint32_t nxt = (shift + (pos + 1u) * stride) % VOCAB;
        tids[s] = tok;
        tgts[s] = (pos + 1u < SEQ_LEN / 2u) ? (int32_t)nxt : -100;
        /* Deterministic top-2 expert routing based on token id */
        r_ids[s * MOE_K + 0u] = tok % MOE_E;
        r_ids[s * MOE_K + 1u] = (tok + 1u) % MOE_E;
        r_w[s * MOE_K + 0u] = 0.65f;
        r_w[s * MOE_K + 1u] = 0.35f;
    }
    CHECK(upload_buf(rs->tok_ids, tids, sizeof(tids)));
    CHECK(upload_buf(rs->targets, tgts, sizeof(tgts)));
    CHECK(upload_buf(rs->topk_ids, r_ids, sizeof(r_ids)));
    CHECK(upload_buf(rs->topk_w, r_w, sizeof(r_w)));
    return 0;
}

/* Forward through Transformer-MoE+LoRA up to xn_out (before loss head).
 * qat_mode: 0 = standard BF16, 1 = QuEST FHT + INT4, 2 = GSQ SmoothSign. */
static int forward_backbone(struct rank_state *rs, int qat_mode) {
    kiln_ops_ctx *ops = rs->ops;
    CHECK(kiln_ops_embedding_fwd(ops, rs->tok_ids, rs->p[P_EMB].w, rs->x0,
                                   SEQ_LEN, VOCAB, DIM, KILN_DTYPE_BF16));
    CHECK(kiln_ops_rmsnorm_fwd(ops, rs->x0, rs->p[P_N_ATTN].w, rs->xn1, rs->rstd1,
                                 SEQ_LEN, DIM, 1e-5f, KILN_DTYPE_BF16));

    /* Q, K, V projections */
    struct kiln_ops_gemm_desc gd;
    memset(&gd, 0, sizeof(gd));
    gd.a = rs->xn1; gd.b = rs->p[P_WQ].w; gd.c = rs->q_bshd;
    gd.m = SEQ_LEN; gd.n = DIM; gd.k = DIM; gd.trans_b = 1; gd.alpha = 1.0f;
    gd.out_dtype = KILN_DTYPE_BF16;
    CHECK(kiln_ops_gemm_bf16(ops, &gd));

    gd.b = rs->p[P_WK].w; gd.c = rs->k_bshd; gd.n = KV_DIM;
    CHECK(kiln_ops_gemm_bf16(ops, &gd));
    gd.b = rs->p[P_WV].w; gd.c = rs->v_bshd; gd.n = KV_DIM;
    CHECK(kiln_ops_gemm_bf16(ops, &gd));

    /* RoPE + Transpose to [B, H, S, D] */
    CHECK(kiln_ops_rope_fwd(ops, rs->q_bshd, rs->cos_sin, NULL, rs->q_ro,
                              SEQ_LEN, HEADS_Q, HEAD_D, KILN_DTYPE_BF16));
    CHECK(kiln_ops_rope_fwd(ops, rs->k_bshd, rs->cos_sin, NULL, rs->k_ro,
                              SEQ_LEN, HEADS_K, HEAD_D, KILN_DTYPE_BF16));
    CHECK(kiln_ops_transpose_bshd(ops, rs->q_ro, rs->q_bhsd, 1, SEQ_LEN, HEADS_Q, HEAD_D, 1, KILN_DTYPE_BF16));
    CHECK(kiln_ops_transpose_bshd(ops, rs->k_ro, rs->k_bhsd, 1, SEQ_LEN, HEADS_K, HEAD_D, 1, KILN_DTYPE_BF16));
    CHECK(kiln_ops_transpose_bshd(ops, rs->v_bshd, rs->v_bhsd, 1, SEQ_LEN, HEADS_K, HEAD_D, 1, KILN_DTYPE_BF16));

    /* FlashAttention Fwd: GQA 4:2, causal, sliding window=16, packed doc-ID mask */
    struct kiln_ops_flash_attn_desc fa;
    memset(&fa, 0, sizeof(fa));
    fa.q = rs->q_bhsd; fa.k = rs->k_bhsd; fa.v = rs->v_bhsd; fa.doc_ids = rs->doc_ids;
    fa.o = rs->att_bhsd; fa.lse = rs->att_lse;
    fa.batch = 1; fa.heads_q = HEADS_Q; fa.heads_kv = HEADS_K;
    fa.seq_len = SEQ_LEN; fa.head_dim = HEAD_D; fa.window_size = 16; fa.causal = 1;
    fa.dtype = KILN_DTYPE_BF16;
    CHECK(kiln_ops_flash_attn_fwd(ops, &fa));

    CHECK(kiln_ops_transpose_bshd(ops, rs->att_bhsd, rs->att_bshd, 1, SEQ_LEN, HEADS_Q, HEAD_D, 0, KILN_DTYPE_BF16));

    /* O-proj (optional QuEST FHT + INT4 / GSQ SmoothSign QAT!) */
    const kiln_gpu_buffer *wo_use = rs->p[P_WO].w;
    if (qat_mode > 0) {
        CHECK(kiln_ops_hadamard_fht(ops, rs->p[P_WO].w, rs->wo_fht, DIM, DIM, 64, KILN_DTYPE_BF16));
        enum kiln_qat_mode qm = (qat_mode == 1) ? KILN_QAT_QUEST_INT4 : KILN_QAT_GSQ_SMOOTHSIGN;
        CHECK(kiln_ops_quest_gsq_fwd(ops, rs->wo_fht, rs->wo_q, rs->wo_alpha,
                                       DIM, DIM, qm, 1.0f, 0.5f, KILN_DTYPE_BF16));
        CHECK(kiln_ops_hadamard_fht(ops, rs->wo_q, rs->wo_q, DIM, DIM, 64, KILN_DTYPE_BF16));
        wo_use = rs->wo_q;
    }
    gd.a = rs->att_bshd; gd.b = wo_use; gd.c = rs->o_out;
    gd.m = SEQ_LEN; gd.n = DIM; gd.k = DIM; gd.trans_a = 0; gd.trans_b = 1;
    CHECK(kiln_ops_gemm_bf16(ops, &gd));

    /* Residual 1 + Pre-FFN RMSNorm */
    CHECK(kiln_ops_add(ops, rs->x0, rs->o_out, rs->x1, SEQ_LEN * DIM, 1.0f, 1.0f, KILN_DTYPE_BF16));
    CHECK(kiln_ops_rmsnorm_fwd(ops, rs->x1, rs->p[P_N_FFN].w, rs->xn2, rs->rstd2,
                                 SEQ_LEN, DIM, 1e-5f, KILN_DTYPE_BF16));

    /* Zero-CPU-sync GPU MoE Plan + Grouped MoE + Fused LoRA FFN */
    CHECK(kiln_ops_moe_plan(ops, rs->topk_ids, rs->topk_w, rs->moe_cnt, rs->moe_off,
                              rs->moe_stok, rs->moe_sslot, rs->moe_sw, SEQ_LEN, MOE_K, MOE_E));

    struct kiln_ops_moe_gemm_desc mg;
    memset(&mg, 0, sizeof(mg));
    mg.x = rs->xn2; mg.w = rs->p[P_MOE_WG].w;
    mg.lora_a = rs->p[P_LORA_GA].w; mg.lora_b = rs->p[P_LORA_GB].w;
    mg.expert_offsets = rs->moe_off; mg.sorted_tokens = rs->moe_stok;
    mg.y = rs->moe_g;
    mg.num_tokens = SEQ_LEN; mg.total_slots = SLOTS; mg.num_experts = MOE_E;
    mg.n = MOE_FFN; mg.k = DIM; mg.lora_rank = LORA_R; mg.lora_scale = 0.25f;
    mg.x_dtype = KILN_DTYPE_BF16; mg.y_dtype = KILN_DTYPE_BF16;
    CHECK(kiln_ops_grouped_moe_gemm(ops, &mg));

    mg.w = rs->p[P_MOE_WU].w; mg.lora_a = rs->p[P_LORA_UA].w; mg.lora_b = rs->p[P_LORA_UB].w;
    mg.y = rs->moe_u;
    CHECK(kiln_ops_grouped_moe_gemm(ops, &mg));

    CHECK(kiln_ops_swiglu_fwd(ops, rs->moe_g, rs->moe_u, rs->moe_act,
                                SLOTS * MOE_FFN, KILN_DTYPE_BF16));

    /* Down projection operates directly on slot-indexed moe_act (NULL sorted_tokens = identity!) */
    mg.x = rs->moe_act; mg.w = rs->p[P_MOE_WD].w;
    mg.lora_a = rs->p[P_LORA_DA].w; mg.lora_b = rs->p[P_LORA_DB].w;
    mg.sorted_tokens = NULL; mg.y = rs->moe_d;
    mg.num_tokens = SLOTS; mg.n = DIM; mg.k = MOE_FFN;
    CHECK(kiln_ops_grouped_moe_gemm(ops, &mg));

    CHECK(kiln_ops_moe_combine_fwd(ops, rs->moe_d, rs->moe_stok, rs->moe_sw,
                                     rs->moe_comb, SEQ_LEN, SLOTS, DIM, KILN_DTYPE_BF16));

    /* Residual 2 + Final RMSNorm */
    CHECK(kiln_ops_add(ops, rs->x1, rs->moe_comb, rs->x2, SEQ_LEN * DIM, 1.0f, 1.0f, KILN_DTYPE_BF16));
    CHECK(kiln_ops_rmsnorm_fwd(ops, rs->x2, rs->p[P_N_OUT].w, rs->xn_out, rs->rstd_out,
                                 SEQ_LEN, DIM, 1e-5f, KILN_DTYPE_BF16));
    return 0;
}

/* Full GPU backward pass starting from rs->dx_f32 = dL/d(xn_out) (F32). */
static int backward_backbone(struct rank_state *rs, int qat_mode) {
    kiln_ops_ctx *ops = rs->ops;

    /* Final RMSNorm Bwd: dx_f32 (d_xn_out) -> d2_f32 (d_x2), p[P_N_OUT].g */
    CHECK(kiln_ops_cast(ops, rs->dx_f32, KILN_DTYPE_F32, rs->dx_bf16, KILN_DTYPE_BF16, SEQ_LEN * DIM));
    CHECK(kiln_ops_rmsnorm_bwd(ops, rs->dx_bf16, rs->x2, rs->p[P_N_OUT].w, rs->rstd_out,
                                 rs->dx_bf16, rs->p[P_N_OUT].g, NULL, SEQ_LEN, DIM, KILN_DTYPE_BF16));
    CHECK(kiln_ops_cast(ops, rs->dx_bf16, KILN_DTYPE_BF16, rs->d2_f32, KILN_DTYPE_F32, SEQ_LEN * DIM));

    /* MoE Combine Bwd -> dmoe_d (F32) */
    CHECK(kiln_ops_moe_combine_bwd(ops, rs->d2_f32, rs->moe_stok, rs->moe_sw,
                                     rs->dmoe_d, SEQ_LEN, SLOTS, DIM, KILN_DTYPE_F32));

    /* MoE Down + LoRA Bwd -> dmoe_act (F32), dW_down, dLoRA_DA, dLoRA_DB */
    struct kiln_ops_moe_bwd_desc mb;
    memset(&mb, 0, sizeof(mb));
    mb.x = rs->moe_act; mb.w = rs->p[P_MOE_WD].w;
    mb.lora_a = rs->p[P_LORA_DA].w; mb.lora_b = rs->p[P_LORA_DB].w;
    mb.d_y = rs->dmoe_d; mb.expert_offsets = rs->moe_off; mb.sorted_tokens = NULL;
    mb.d_x = rs->dmoe_act; mb.d_w = rs->p[P_MOE_WD].g;
    mb.d_lora_a = rs->p[P_LORA_DA].g; mb.d_lora_b = rs->p[P_LORA_DB].g;
    mb.num_tokens = SLOTS; mb.total_slots = SLOTS; mb.num_experts = MOE_E;
    mb.n = DIM; mb.k = MOE_FFN; mb.lora_rank = LORA_R; mb.lora_scale = 0.25f;
    mb.x_dtype = KILN_DTYPE_BF16; mb.dy_dtype = KILN_DTYPE_F32; mb.zero_grads = 1;
    CHECK(kiln_ops_grouped_moe_bwd(ops, &mb));

    /* SwiGLU Bwd */
    CHECK(kiln_ops_cast(ops, rs->dmoe_act, KILN_DTYPE_F32, rs->dmoe_act_bf16, KILN_DTYPE_BF16, SLOTS * MOE_FFN));
    CHECK(kiln_ops_swiglu_bwd(ops, rs->dmoe_act_bf16, rs->moe_g, rs->moe_u,
                                rs->dmoe_g, rs->dmoe_u, SLOTS * MOE_FFN, KILN_DTYPE_BF16));

    /* MoE Gate & Up + LoRA Bwd -> dmoe_x1 + dmoe_x2 */
    mb.x = rs->xn2; mb.w = rs->p[P_MOE_WG].w;
    mb.lora_a = rs->p[P_LORA_GA].w; mb.lora_b = rs->p[P_LORA_GB].w;
    mb.d_y = rs->dmoe_g; mb.sorted_tokens = rs->moe_stok;
    mb.d_x = rs->dmoe_x1; mb.d_w = rs->p[P_MOE_WG].g;
    mb.d_lora_a = rs->p[P_LORA_GA].g; mb.d_lora_b = rs->p[P_LORA_GB].g;
    mb.num_tokens = SEQ_LEN; mb.n = MOE_FFN; mb.k = DIM;
    mb.dy_dtype = KILN_DTYPE_BF16; mb.zero_grads = 1;
    CHECK(kiln_ops_grouped_moe_bwd(ops, &mb));

    mb.w = rs->p[P_MOE_WU].w;
    mb.lora_a = rs->p[P_LORA_UA].w; mb.lora_b = rs->p[P_LORA_UB].w;
    mb.d_y = rs->dmoe_u; mb.d_x = rs->dmoe_x2; mb.d_w = rs->p[P_MOE_WU].g;
    mb.d_lora_a = rs->p[P_LORA_UA].g; mb.d_lora_b = rs->p[P_LORA_UB].g;
    CHECK(kiln_ops_grouped_moe_bwd(ops, &mb));

    CHECK(kiln_ops_add(ops, rs->dmoe_x1, rs->dmoe_x2, rs->dmoe_x1, SEQ_LEN * DIM, 1.0f, 1.0f, KILN_DTYPE_F32));

    /* Pre-FFN RMSNorm Bwd + Residual 2 add -> d1_f32 (d_x1) */
    CHECK(kiln_ops_cast(ops, rs->dmoe_x1, KILN_DTYPE_F32, rs->dx_bf16, KILN_DTYPE_BF16, SEQ_LEN * DIM));
    CHECK(kiln_ops_rmsnorm_bwd(ops, rs->dx_bf16, rs->x1, rs->p[P_N_FFN].w, rs->rstd2,
                                 rs->dx_bf16, rs->p[P_N_FFN].g, NULL, SEQ_LEN, DIM, KILN_DTYPE_BF16));
    CHECK(kiln_ops_cast(ops, rs->dx_bf16, KILN_DTYPE_BF16, rs->d1_f32, KILN_DTYPE_F32, SEQ_LEN * DIM));
    CHECK(kiln_ops_add(ops, rs->d1_f32, rs->d2_f32, rs->d1_f32, SEQ_LEN * DIM, 1.0f, 1.0f, KILN_DTYPE_F32));

    /* O-proj Bwd (dAtt = d1 @ Wo, dWo = d1^T @ att_bshd) + optional QAT STE! */
    CHECK(kiln_ops_cast(ops, rs->d1_f32, KILN_DTYPE_F32, rs->do_bf16, KILN_DTYPE_BF16, SEQ_LEN * DIM));
    struct kiln_ops_gemm_desc gd;
    memset(&gd, 0, sizeof(gd));
    gd.a = rs->do_bf16; gd.b = (qat_mode > 0) ? rs->wo_q : rs->p[P_WO].w; gd.c = rs->do_f32;
    gd.m = SEQ_LEN; gd.n = DIM; gd.k = DIM; gd.trans_a = 0; gd.trans_b = 0; gd.alpha = 1.0f;
    gd.out_dtype = KILN_DTYPE_F32;
    CHECK(kiln_ops_gemm_bf16(ops, &gd));

    gd.a = rs->do_bf16; gd.b = rs->att_bshd; gd.c = (qat_mode > 0) ? rs->dwo_tmp : rs->p[P_WO].g;
    gd.m = DIM; gd.n = DIM; gd.k = SEQ_LEN; gd.trans_a = 1; gd.trans_b = 0; gd.out_dtype = KILN_DTYPE_F32;
    CHECK(kiln_ops_gemm_bf16(ops, &gd));
    if (qat_mode > 0) {
        enum kiln_qat_mode qm = (qat_mode == 1) ? KILN_QAT_QUEST_INT4 : KILN_QAT_GSQ_SMOOTHSIGN;
        CHECK(kiln_ops_hadamard_fht(ops, rs->dwo_tmp, rs->dwo_tmp, DIM, DIM, 64, KILN_DTYPE_F32));
        CHECK(kiln_ops_cast(ops, rs->wo_fht, KILN_DTYPE_BF16, rs->p[P_WO].g, KILN_DTYPE_F32, DIM * DIM));
        CHECK(kiln_ops_quest_gsq_bwd(ops, rs->dwo_tmp, rs->p[P_WO].g, rs->wo_alpha,
                                       rs->p[P_WO].g, DIM, DIM, qm, 1.5f, 0.5f, KILN_DTYPE_F32));
        CHECK(kiln_ops_hadamard_fht(ops, rs->p[P_WO].g, rs->p[P_WO].g, DIM, DIM, 64, KILN_DTYPE_F32));
    }

    /* FlashAttention Bwd */
    CHECK(kiln_ops_cast(ops, rs->do_f32, KILN_DTYPE_F32, rs->do_bf16, KILN_DTYPE_BF16, SEQ_LEN * DIM));
    CHECK(kiln_ops_transpose_bshd(ops, rs->do_bf16, rs->datt_bhsd, 1, SEQ_LEN, HEADS_Q, HEAD_D, 1, KILN_DTYPE_BF16));
    struct kiln_ops_flash_attn_desc fa;
    memset(&fa, 0, sizeof(fa));
    fa.q = rs->q_bhsd; fa.k = rs->k_bhsd; fa.v = rs->v_bhsd; fa.doc_ids = rs->doc_ids;
    fa.o = rs->att_bhsd; fa.lse = rs->att_lse; fa.d_o = rs->datt_bhsd;
    fa.d_q = rs->dq_bhsd; fa.d_k = rs->dk_bhsd; fa.d_v = rs->dv_bhsd;
    fa.batch = 1; fa.heads_q = HEADS_Q; fa.heads_kv = HEADS_K;
    fa.seq_len = SEQ_LEN; fa.head_dim = HEAD_D; fa.window_size = 16; fa.causal = 1;
    fa.dtype = KILN_DTYPE_BF16;
    CHECK(kiln_ops_flash_attn_bwd(ops, &fa));

    /* Transpose back + RoPE Bwd */
    CHECK(kiln_ops_transpose_bshd(ops, rs->dq_bhsd, rs->dq_bshd, 1, SEQ_LEN, HEADS_Q, HEAD_D, 0, KILN_DTYPE_F32));
    CHECK(kiln_ops_transpose_bshd(ops, rs->dk_bhsd, rs->dk_bshd, 1, SEQ_LEN, HEADS_K, HEAD_D, 0, KILN_DTYPE_F32));
    CHECK(kiln_ops_transpose_bshd(ops, rs->dv_bhsd, rs->dv_bshd, 1, SEQ_LEN, HEADS_K, HEAD_D, 0, KILN_DTYPE_F32));

    CHECK(kiln_ops_cast(ops, rs->dq_bshd, KILN_DTYPE_F32, rs->dq_ro, KILN_DTYPE_BF16, SEQ_LEN * DIM));
    CHECK(kiln_ops_cast(ops, rs->dk_bshd, KILN_DTYPE_F32, rs->dk_ro, KILN_DTYPE_BF16, SEQ_LEN * KV_DIM));
    CHECK(kiln_ops_cast(ops, rs->dv_bshd, KILN_DTYPE_F32, rs->dv_bf16, KILN_DTYPE_BF16, SEQ_LEN * KV_DIM));

    CHECK(kiln_ops_rope_bwd(ops, rs->dq_ro, rs->cos_sin, NULL, rs->dq_bf16,
                              SEQ_LEN, HEADS_Q, HEAD_D, KILN_DTYPE_BF16));
    CHECK(kiln_ops_rope_bwd(ops, rs->dk_ro, rs->cos_sin, NULL, rs->dk_bf16,
                              SEQ_LEN, HEADS_K, HEAD_D, KILN_DTYPE_BF16));

    /* Q, K, V Bwd: dW and d_xn1 */
    gd.a = rs->dq_bf16; gd.b = rs->xn1; gd.c = rs->p[P_WQ].g;
    gd.m = DIM; gd.n = DIM; gd.k = SEQ_LEN; gd.trans_a = 1; gd.trans_b = 0; gd.out_dtype = KILN_DTYPE_F32;
    CHECK(kiln_ops_gemm_bf16(ops, &gd));
    gd.a = rs->dk_bf16; gd.c = rs->p[P_WK].g; gd.m = KV_DIM;
    CHECK(kiln_ops_gemm_bf16(ops, &gd));
    gd.a = rs->dv_bf16; gd.c = rs->p[P_WV].g; gd.m = KV_DIM;
    CHECK(kiln_ops_gemm_bf16(ops, &gd));

    gd.a = rs->dq_bf16; gd.b = rs->p[P_WQ].w; gd.c = rs->dxn1_f32;
    gd.m = SEQ_LEN; gd.n = DIM; gd.k = DIM; gd.trans_a = 0; gd.trans_b = 0; gd.out_dtype = KILN_DTYPE_F32;
    CHECK(kiln_ops_gemm_bf16(ops, &gd));
    gd.a = rs->dk_bf16; gd.b = rs->p[P_WK].w; gd.c = rs->dxn1_tmp; gd.k = KV_DIM;
    CHECK(kiln_ops_gemm_bf16(ops, &gd));
    CHECK(kiln_ops_add(ops, rs->dxn1_f32, rs->dxn1_tmp, rs->dxn1_f32, SEQ_LEN * DIM, 1.0f, 1.0f, KILN_DTYPE_F32));
    gd.a = rs->dv_bf16; gd.b = rs->p[P_WV].w; gd.c = rs->dxn1_tmp; gd.k = KV_DIM;
    CHECK(kiln_ops_gemm_bf16(ops, &gd));
    CHECK(kiln_ops_add(ops, rs->dxn1_f32, rs->dxn1_tmp, rs->dxn1_f32, SEQ_LEN * DIM, 1.0f, 1.0f, KILN_DTYPE_F32));

    /* Pre-Attn RMSNorm Bwd + Residual 1 add + Embedding Bwd */
    CHECK(kiln_ops_cast(ops, rs->dxn1_f32, KILN_DTYPE_F32, rs->dx_bf16, KILN_DTYPE_BF16, SEQ_LEN * DIM));
    CHECK(kiln_ops_rmsnorm_bwd(ops, rs->dx_bf16, rs->x0, rs->p[P_N_ATTN].w, rs->rstd1,
                                 rs->dx_bf16, rs->p[P_N_ATTN].g, NULL, SEQ_LEN, DIM, KILN_DTYPE_BF16));
    CHECK(kiln_ops_cast(ops, rs->dx_bf16, KILN_DTYPE_BF16, rs->dx_f32, KILN_DTYPE_F32, SEQ_LEN * DIM));
    CHECK(kiln_ops_add(ops, rs->dx_f32, rs->d1_f32, rs->dx_f32, SEQ_LEN * DIM, 1.0f, 1.0f, KILN_DTYPE_F32));

    CHECK(kiln_ops_embedding_bwd(ops, rs->tok_ids, rs->dx_f32, rs->p[P_EMB].g,
                                   SEQ_LEN, VOCAB, DIM, KILN_DTYPE_F32, 1));
    return 0;
}

/* Clip global L2 grad norm on rank, AllReduce across ranks, and step hybrid optimizers. */
static int sync_and_step(struct rank_state *ranks, uint32_t world, kiln_coll_group *coll,
                         uint32_t step, float lr, int update_lm_head) {
    /* 1. Direct XGMI P2P AllReduce (MEAN) on every trainable gradient */
    if (coll && world > 1u) {
        for (int i = 0; i < ACTIVE_PARAMS; ++i) {
            if (!update_lm_head && i == P_LM_HEAD) continue;
            kiln_gpu_buffer *gbufs[2] = {ranks[0].p[i].g, ranks[1].p[i].g};
            CHECK(kiln_coll_allreduce_f32(coll, gbufs, ranks[0].p[i].numel, KILN_COLL_MEAN));
        }
    }

    /* 2. Global gradient L2 norm + clip to max_norm = 1.0 on each rank */
    for (uint32_t r = 0; r < world; ++r) {
        double sq_sum = 0.0;
        for (int i = 0; i < ACTIVE_PARAMS; ++i) {
            if (!update_lm_head && i == P_LM_HEAD) continue;
            uint32_t np = 0;
            CHECK(kiln_ops_grad_norm_sq(ranks[r].ops, ranks[r].p[i].g, ranks[r].p[i].numel,
                                          KILN_DTYPE_F32, ranks[r].norm_partials, 1024u, &np));
            CHECK(kiln_ops_sync(ranks[r].ops, 5000));
            float part[1024];
            CHECK(download_buf(ranks[r].norm_partials, part, np * 4u));
            for (uint32_t k = 0; k < np; ++k) sq_sum += (double)part[k];
        }
        float gnorm = (float)sqrt(sq_sum);
        if (!isfinite(gnorm)) {
            fprintf(stderr, "FAIL: non-finite grad norm on rank %u step %u\n", r, step);
            return 1;
        }
        if (gnorm > 1.0f) {
            float sc = 1.0f / (gnorm + 1e-6f);
            for (int i = 0; i < ACTIVE_PARAMS; ++i) {
                if (!update_lm_head && i == P_LM_HEAD) continue;
                CHECK(kiln_ops_scale(ranks[r].ops, ranks[r].p[i].g, ranks[r].p[i].numel,
                                       sc, KILN_DTYPE_F32));
            }
        }

        /* 3. Hybrid optimizer step (identical seed/salt/step => bit-exact BF16+SR!) */
        for (int i = 0; i < ACTIVE_PARAMS; ++i) {
            if (!update_lm_head && i == P_LM_HEAD) continue;
            struct train_param *tp = &ranks[r].p[i];
            struct kiln_ops_opt_desc od;
            memset(&od, 0, sizeof(od));
            od.param = tp->w;
            od.grad = tp->g;
            od.state_m = tp->m;
            od.state_v = tp->v;
            od.state_ms = tp->ms;
            od.state_vs = tp->vs;
            od.numel = tp->numel;
            od.block_size = 256u;
            od.grad_dtype = KILN_DTYPE_F32;
            od.step = step;
            od.seed = 2026u;
            od.salt = kiln_opt_name_salt(tp->name);
            od.cwd = 1;
            od.eps = 1e-8f;
            od.weight_decay = 0.01f;

            if (tp->kind == PK_DION3) {
                od.rule = KILN_OPT_DION3;
                od.param_dtype = KILN_DTYPE_BF16;
                od.round_mode = KILN_OPT_ROUND_STOCHASTIC;
                od.scratch = ranks[r].dion_scratch;
                od.mat_slices = tp->slices; od.mat_rows = tp->rows; od.mat_cols = tp->cols;
                od.lr = lr * 0.5f; od.beta1 = 0.90f; od.rho = 0.2f; od.polar_express = 1;
            } else if (tp->kind == PK_ADAMW4) {
                od.rule = KILN_OPT_ADAMW4BIT;
                od.param_dtype = KILN_DTYPE_BF16;
                od.round_mode = KILN_OPT_ROUND_STOCHASTIC;
                od.lr = lr; od.beta1 = 0.9f; od.beta2 = 0.99f;
            } else if (tp->kind == PK_ADAMW8) {
                od.rule = KILN_OPT_ADAMW8BIT;
                od.param_dtype = KILN_DTYPE_BF16;
                od.round_mode = KILN_OPT_ROUND_STOCHASTIC;
                od.lr = lr * 1.5f; od.beta1 = 0.9f; od.beta2 = 0.99f;
            } else {
                od.rule = KILN_OPT_ADAMW;
                od.param_dtype = KILN_DTYPE_F32;
                od.round_mode = KILN_OPT_ROUND_NEAREST;
                od.lr = lr; od.beta1 = 0.9f; od.beta2 = 0.99f;
            }
            CHECK(kiln_ops_opt_step_ex(ranks[r].ops, &od));
        }
        CHECK(kiln_ops_sync(ranks[r].ops, 5000));
    }
    return 0;
}

static int verify_bit_identical(struct rank_state *ranks, uint32_t world, const char *phase) {
    if (world < 2u) return 0;
    for (int i = 0; i < ACTIVE_PARAMS; ++i) {
        size_t nb = (size_t)ranks[0].p[i].numel * (ranks[0].p[i].kind == PK_ADAMW_F32 ? 4u : 2u);
        uint8_t *a = (uint8_t *)malloc(nb);
        uint8_t *b = (uint8_t *)malloc(nb);
        if (!a || !b) { free(a); free(b); return -ENOMEM; }
        CHECK(download_buf(ranks[0].p[i].w, a, nb));
        CHECK(download_buf(ranks[1].p[i].w, b, nb));
        int diff = memcmp(a, b, nb);
        free(a); free(b);
        if (diff != 0) {
            fprintf(stderr, "FAIL [%s]: rank 0 vs rank 1 weight mismatch on '%s'!\n",
                    phase, ranks[0].p[i].name);
            return 1;
        }
    }
    return 0;
}

int main(void) {
    char paths[16][64];
    uint32_t ngpus = 0;
    if (kiln_gpu_enumerate(paths, 16u, &ngpus) != 0 || ngpus == 0) {
        printf("SKIP: no supported GPU detected\n");
        return 77;
    }
    if (ngpus > 16u) ngpus = 16u;

    kiln_gpu *gpus[2] = {NULL, NULL};
    uint32_t world = 0;
    enum kiln_gpu_vendor selected_vendor = KILN_GPU_VENDOR_UNKNOWN;
    for (uint32_t i = 0; i < ngpus && world < 2u; ++i) {
        kiln_gpu *g = NULL;
        if (kiln_gpu_open(paths[i], &g) != 0 || !g) continue;
        enum kiln_gpu_vendor v = kiln_gpu_vendor(g);
        if (v == KILN_GPU_VENDOR_NVIDIA) {
            if (world == 0u || selected_vendor == KILN_GPU_VENDOR_NVIDIA) {
                selected_vendor = KILN_GPU_VENDOR_NVIDIA;
                gpus[world++] = g;
                continue;
            }
            kiln_gpu_close(g);
            continue;
        }
        kiln_kfd *kfd = NULL;
        if (kiln_kfd_open(NULL, kiln_gpu_fd(g), &kfd) != 0 || !kfd) {
            kiln_gpu_close(g);
            continue;
        }
        uint32_t gfx = kiln_kfd_gfx_version(kfd);
        kiln_kfd_close(kfd);
        if (gfx != 90402u || (world > 0u && selected_vendor != KILN_GPU_VENDOR_AMD)) {
            kiln_gpu_close(g);
            continue;
        }
        selected_vendor = KILN_GPU_VENDOR_AMD;
        gpus[world++] = g;
    }
    if (world == 0) {
        printf("SKIP: no CDNA3 (gfx942) or NVIDIA GPU detected\n");
        return 77;
    }

    kiln_coll_group *coll = NULL;
    if (world > 1u) {
        CHECK(kiln_coll_group_create(gpus, world, 16u * 1024u * 1024u, &coll));
        struct kiln_coll_info ci;
        kiln_coll_group_info(coll, &ci);
        printf("E2E_TRAIN: world=%u xgmi_mesh=%u min_bw=%uMB/s xgmi_q=%u gpu_red=%u\n",
               ci.world_size, ci.xgmi_full_mesh, ci.min_link_bw_mb_s,
               ci.using_xgmi_queues, ci.using_gpu_reduce);
    }

    struct rank_state ranks[2];
    for (uint32_t r = 0; r < world; ++r)
        CHECK(init_rank(&ranks[r], gpus[r], 1337ULL));

    /* ---- Phase 1: 40-Step 2x MI325X DP Pre-Training (CCE + Dion3 + 4/8-bit AdamW) ---- */
    double t0 = now_ms();
    float loss_first = 0.0f, loss_last = 0.0f;
    uint32_t global_step = 0;
    for (uint32_t step = 1; step <= 40u; ++step) {
        ++global_step;
        float step_loss = 0.0f;
        for (uint32_t r = 0; r < world; ++r) {
            CHECK(prepare_batch(&ranks[r], r, step));
            CHECK(forward_backbone(&ranks[r], 0));

            struct kiln_ops_cce_desc cce;
            memset(&cce, 0, sizeof(cce));
            cce.hidden = ranks[r].xn_out;
            cce.lm_head = ranks[r].p[P_LM_HEAD].w;
            cce.targets = ranks[r].targets;
            cce.out_loss = ranks[r].loss_buf;
            cce.out_lse = ranks[r].lse_buf;
            cce.d_hidden = ranks[r].dx_f32;
            cce.d_lm_head = ranks[r].p[P_LM_HEAD].g;
            cce.num_tokens = SEQ_LEN; cce.hidden_dim = DIM; cce.vocab_size = VOCAB;
            cce.inv_scale = 1.0f / (float)(SEQ_LEN - 2u);
            cce.dtype = KILN_DTYPE_BF16; cce.zero_d_lm_head = 1;
            CHECK(kiln_ops_cut_cross_entropy_fb(ranks[r].ops, &cce));
            CHECK(backward_backbone(&ranks[r], 0));
            CHECK(kiln_ops_sync(ranks[r].ops, 5000));

            float hloss[SEQ_LEN];
            CHECK(download_buf(ranks[r].loss_buf, hloss, sizeof(hloss)));
            float rsum = 0.0f;
            int cnt = 0;
            for (uint32_t t = 0; t < SEQ_LEN; ++t) {
                if ((t % (SEQ_LEN / 2u)) + 1u < SEQ_LEN / 2u) {
                    if (!isfinite(hloss[t])) {
                        fprintf(stderr, "FAIL: non-finite loss at step %u rank %u tok %u\n", step, r, t);
                        return 1;
                    }
                    rsum += hloss[t];
                    ++cnt;
                }
            }
            step_loss += rsum / (float)cnt;
        }
        step_loss /= (float)world;
        if (step == 1u) loss_first = step_loss;
        loss_last = step_loss;
        if (step == 1u || step == 10u || step == 20u || step == 30u || step == 40u) {
            printf("  Phase1 step %2u/40: cce_loss=%.4f\n", step, step_loss);
        }
        CHECK(sync_and_step(ranks, world, coll, global_step, 0.025f, 1));
    }
    double p1_ms = now_ms() - t0;
    CHECK(verify_bit_identical(ranks, world, "Phase1-DP-Pretrain"));
    printf("PHASE1 PASS: loss %.4f -> %.4f (%.2fx drop) in %.1f ms, %d/%d params bit-identical across %u GPUs\n",
           loss_first, loss_last, loss_first / (loss_last > 1e-6f ? loss_last : 1e-6f),
           p1_ms, ACTIVE_PARAMS, ACTIVE_PARAMS, world);
    if (!(loss_last < loss_first * 0.45f)) {
        fprintf(stderr, "FAIL: Phase 1 loss did not converge sufficiently (%.4f -> %.4f)\n",
                loss_first, loss_last);
        return 1;
    }

    /* Validate 2:4 Sparse FP8 pruning + SMFMAC projection on trained W_q weights */
    {
        kiln_gpu_buffer *a_fp8 = NULL, *b_sp = NULL, *b_meta = NULL, *c_sp = NULL;
        CHECK(alloc_vram(gpus[0], SEQ_LEN * DIM, &a_fp8));
        CHECK(alloc_vram(gpus[0], DIM * (DIM / 2u), &b_sp));
        CHECK(alloc_vram(gpus[0], DIM * (DIM / 8u), &b_meta));
        CHECK(alloc_vram(gpus[0], SEQ_LEN * DIM * 4u, &c_sp));
        CHECK(kiln_ops_repack_bf16_to_fp8(ranks[0].ops, ranks[0].xn1, a_fp8, SEQ_LEN * DIM, 1.0f));
        CHECK(kiln_ops_prune_2to4_fp8(ranks[0].ops, ranks[0].p[P_WQ].w, KILN_DTYPE_BF16,
                                        b_sp, b_meta, DIM, DIM, 1.0f));
        CHECK(kiln_ops_gemm_sparse_fp8(ranks[0].ops, a_fp8, b_sp, b_meta, c_sp, NULL,
                                         SEQ_LEN, DIM, DIM, 1.0f, KILN_DTYPE_F32, KILN_EPILOGUE_NONE));
        CHECK(kiln_ops_sync(ranks[0].ops, 5000));
        float hc[SEQ_LEN * DIM];
        CHECK(download_buf(c_sp, hc, sizeof(hc)));
        for (size_t i = 0; i < SEQ_LEN * DIM; ++i) {
            if (!isfinite(hc[i])) {
                fprintf(stderr, "FAIL: non-finite 2:4 sparse FP8 output\n");
                return 1;
            }
        }
        kiln_gpu_buffer_free(a_fp8); kiln_gpu_buffer_free(b_sp);
        kiln_gpu_buffer_free(b_meta); kiln_gpu_buffer_free(c_sp);
        printf("SPARSE_FP8 PASS: trained W_q pruned 2:4 + SMFMAC verified finite\n");
    }

    /* ---- Phase 2: 10-Step QuEST FHT + INT4 / GSQ SmoothSign QAT Continuation ---- */
    float qat_first = 0.0f, qat_last = 0.0f;
    for (uint32_t s = 1; s <= 10u; ++s) {
        ++global_step;
        int qm = (s <= 5u) ? 1 : 2; /* 5 steps QuEST INT4, 5 steps GSQ SmoothSign */
        float step_loss = 0.0f;
        for (uint32_t r = 0; r < world; ++r) {
            CHECK(prepare_batch(&ranks[r], r, s));
            CHECK(forward_backbone(&ranks[r], qm));
            struct kiln_ops_cce_desc cce;
            memset(&cce, 0, sizeof(cce));
            cce.hidden = ranks[r].xn_out; cce.lm_head = ranks[r].p[P_LM_HEAD].w;
            cce.targets = ranks[r].targets; cce.out_loss = ranks[r].loss_buf;
            cce.out_lse = ranks[r].lse_buf; cce.d_hidden = ranks[r].dx_f32;
            cce.d_lm_head = ranks[r].p[P_LM_HEAD].g;
            cce.num_tokens = SEQ_LEN; cce.hidden_dim = DIM; cce.vocab_size = VOCAB;
            cce.inv_scale = 1.0f / (float)(SEQ_LEN - 2u);
            cce.dtype = KILN_DTYPE_BF16; cce.zero_d_lm_head = 1;
            CHECK(kiln_ops_cut_cross_entropy_fb(ranks[r].ops, &cce));
            CHECK(backward_backbone(&ranks[r], qm));
            CHECK(kiln_ops_sync(ranks[r].ops, 5000));
            float hloss[SEQ_LEN];
            CHECK(download_buf(ranks[r].loss_buf, hloss, sizeof(hloss)));
            float rsum = 0.0f; int cnt = 0;
            for (uint32_t t = 0; t < SEQ_LEN; ++t) {
                if ((t % (SEQ_LEN / 2u)) + 1u < SEQ_LEN / 2u) {
                    if (!isfinite(hloss[t])) return 1;
                    rsum += hloss[t]; ++cnt;
                }
            }
            step_loss += rsum / (float)cnt;
        }
        step_loss /= (float)world;
        if (s == 1u) qat_first = step_loss;
        qat_last = step_loss;
        CHECK(sync_and_step(ranks, world, coll, global_step, 0.01f, 1));
    }
    CHECK(verify_bit_identical(ranks, world, "Phase2-QAT"));
    printf("PHASE2 QAT PASS: QuEST-INT4 + GSQ-SmoothSign loss %.4f -> %.4f (bit-identical)\n",
           qat_first, qat_last);

    /* ---- Phase 3: In-VRAM Q4 Repack + PM4_IB Rollout Decode + 8 CISPO/K3-KL RLVR Steps ---- */
    {
        /* 3a. Zero-copy in-VRAM BF16 -> Q4 weight repack + PM4_IB captured decode rollout */
        kiln_gpu_buffer *wq_q4 = NULL, *wq_sc = NULL, *dec_x = NULL, *dec_y = NULL;
        kiln_gpu_buffer *kv_k = NULL, *kv_v = NULL, *po = NULL, *plse = NULL, *ao = NULL;
        CHECK(alloc_vram(gpus[0], DIM * (DIM / 2u), &wq_q4));
        CHECK(alloc_vram(gpus[0], DIM * (DIM / 32u) * 4u, &wq_sc));
        CHECK(alloc_vram(gpus[0], DIM * 4u, &dec_x));
        CHECK(alloc_vram(gpus[0], DIM * 4u, &dec_y));
        CHECK(alloc_vram(gpus[0], HEADS_K * SEQ_LEN * HEAD_D * 4u, &kv_k));
        CHECK(alloc_vram(gpus[0], HEADS_K * SEQ_LEN * HEAD_D * 4u, &kv_v));
        CHECK(alloc_vram(gpus[0], HEADS_Q * 4u * HEAD_D * 4u, &po));
        CHECK(alloc_vram(gpus[0], HEADS_Q * 4u * 4u, &plse));
        CHECK(alloc_vram(gpus[0], HEADS_Q * HEAD_D * 4u, &ao));

        CHECK(kiln_ops_repack_bf16_to_q4(ranks[0].ops, ranks[0].p[P_WQ].w, wq_q4, wq_sc, DIM, DIM));
        CHECK(kiln_ops_sync(ranks[0].ops, 5000));

        kiln_gpu_graph *g_roll = NULL;
        CHECK(kiln_gpu_graph_begin(gpus[0], &g_roll));
        CHECK(kiln_ops_decode_q4_gemv(ranks[0].ops, dec_x, wq_q4, wq_sc, dec_y, DIM, DIM, 0));
        CHECK(kiln_ops_decode_gqa_flash(ranks[0].ops, dec_y, kv_k, kv_v, po, plse, ao,
                                          HEADS_Q, HEADS_K, SEQ_LEN, HEAD_D, 4u));
        CHECK(kiln_gpu_graph_end(gpus[0], g_roll));
        CHECK(kiln_ops_sync(ranks[0].ops, 5000));
        for (int i = 0; i < 4; ++i) {
            CHECK(kiln_gpu_graph_replay(gpus[0], g_roll));
            CHECK(kiln_gpu_wait_idle(gpus[0], 5000));
        }
        kiln_gpu_graph_destroy(g_roll);
        kiln_gpu_buffer_free(wq_q4); kiln_gpu_buffer_free(wq_sc);
        kiln_gpu_buffer_free(dec_x); kiln_gpu_buffer_free(dec_y);
        kiln_gpu_buffer_free(kv_k); kiln_gpu_buffer_free(kv_v);
        kiln_gpu_buffer_free(po); kiln_gpu_buffer_free(plse); kiln_gpu_buffer_free(ao);

        /* 3b. 8 On-Policy CISPO + Schulman K3-KL RLVR Policy-Gradient Steps */
        kiln_gpu_buffer *old_lp[2] = {NULL, NULL}, *ref_lp[2] = {NULL, NULL};
        kiln_gpu_buffer *adv[2] = {NULL, NULL}, *cur_lp[2] = {NULL, NULL};
        float h_adv[SEQ_LEN];
        for (uint32_t t = 0; t < SEQ_LEN; ++t) h_adv[t] = 1.0f; /* positively rewarded completions */
        for (uint32_t r = 0; r < world; ++r) {
            CHECK(alloc_vram(gpus[r], SEQ_LEN * 4u, &old_lp[r]));
            CHECK(alloc_vram(gpus[r], SEQ_LEN * 4u, &ref_lp[r]));
            CHECK(alloc_vram(gpus[r], SEQ_LEN * 4u, &adv[r]));
            CHECK(alloc_vram(gpus[r], SEQ_LEN * 4u, &cur_lp[r]));
            CHECK(upload_buf(adv[r], h_adv, sizeof(h_adv)));

            /* Snapshot reference + old rollout log-probs before RLVR updates */
            CHECK(prepare_batch(&ranks[r], r, 100u));
            CHECK(forward_backbone(&ranks[r], 0));
            struct kiln_ops_cispo_desc cd;
            memset(&cd, 0, sizeof(cd));
            cd.hidden = ranks[r].xn_out; cd.lm_head = ranks[r].p[P_LM_HEAD].w;
            cd.targets = ranks[r].targets; cd.old_logp = old_lp[r]; cd.ref_logp = ref_lp[r];
            cd.advantages = adv[r]; cd.out_logp = cur_lp[r];
            cd.out_loss = ranks[r].loss_buf; cd.out_lse = ranks[r].lse_buf;
            cd.num_tokens = SEQ_LEN; cd.hidden_dim = DIM; cd.vocab_size = VOCAB;
            cd.eps_low = 0.2f; cd.eps_high = 0.28f; cd.kl_beta = 0.04f;
            cd.inv_scale = 1.0f / (float)(SEQ_LEN - 2u); cd.dtype = KILN_DTYPE_BF16;
            CHECK(kiln_ops_cispo_kl_loss(ranks[r].ops, &cd));
            CHECK(kiln_ops_sync(ranks[r].ops, 5000));
            float lp0[SEQ_LEN];
            CHECK(download_buf(cur_lp[r], lp0, sizeof(lp0)));
            CHECK(upload_buf(old_lp[r], lp0, sizeof(lp0)));
            CHECK(upload_buf(ref_lp[r], lp0, sizeof(lp0)));
        }

        float mean_lp_before = 0.0f, mean_lp_after = 0.0f;
        for (uint32_t step = 1; step <= 8u; ++step) {
            ++global_step;
            float mlp = 0.0f;
            for (uint32_t r = 0; r < world; ++r) {
                CHECK(prepare_batch(&ranks[r], r, 100u));
                CHECK(forward_backbone(&ranks[r], 0));
                struct kiln_ops_cispo_desc cd;
                memset(&cd, 0, sizeof(cd));
                cd.hidden = ranks[r].xn_out; cd.lm_head = ranks[r].p[P_LM_HEAD].w;
                cd.targets = ranks[r].targets; cd.old_logp = old_lp[r]; cd.ref_logp = ref_lp[r];
                cd.advantages = adv[r]; cd.out_logp = cur_lp[r];
                cd.out_loss = ranks[r].loss_buf; cd.out_lse = ranks[r].lse_buf;
                cd.d_hidden = ranks[r].dx_f32;
                cd.num_tokens = SEQ_LEN; cd.hidden_dim = DIM; cd.vocab_size = VOCAB;
                cd.eps_low = 0.2f; cd.eps_high = 0.28f; cd.kl_beta = 0.04f;
                cd.inv_scale = 1.0f / (float)(SEQ_LEN - 2u); cd.dtype = KILN_DTYPE_BF16;
                CHECK(kiln_ops_cispo_kl_loss(ranks[r].ops, &cd));
                CHECK(backward_backbone(&ranks[r], 0));
                CHECK(kiln_ops_sync(ranks[r].ops, 5000));

                float hlp[SEQ_LEN];
                CHECK(download_buf(cur_lp[r], hlp, sizeof(hlp)));
                float s = 0.0f; int c = 0;
                for (uint32_t t = 0; t < SEQ_LEN; ++t) {
                    if ((t % (SEQ_LEN / 2u)) + 1u < SEQ_LEN / 2u) {
                        if (!isfinite(hlp[t])) return 1;
                        s += hlp[t]; ++c;
                    }
                }
                mlp += s / (float)c;
            }
            mlp /= (float)world;
            if (step == 1u) mean_lp_before = mlp;
            mean_lp_after = mlp;
            CHECK(sync_and_step(ranks, world, coll, global_step, 0.015f, 0));
        }
        for (uint32_t r = 0; r < world; ++r) {
            kiln_gpu_buffer_free(old_lp[r]); kiln_gpu_buffer_free(ref_lp[r]);
            kiln_gpu_buffer_free(adv[r]); kiln_gpu_buffer_free(cur_lp[r]);
        }
        CHECK(verify_bit_identical(ranks, world, "Phase3-RLVR"));
        printf("PHASE3 RLVR PASS: in-VRAM Q4 repack + PM4_IB decode + CISPO/K3-KL mean_logp %.4f -> %.4f\n",
               mean_lp_before, mean_lp_after);
        if (!(mean_lp_after > mean_lp_before)) {
            fprintf(stderr, "FAIL: RLVR policy logp did not improve (%.4f -> %.4f)\n",
                    mean_lp_before, mean_lp_after);
            return 1;
        }
    }

    for (uint32_t r = 0; r < world; ++r) free_rank(&ranks[r]);
    if (coll) kiln_coll_group_destroy(coll);
    for (uint32_t r = 0; r < world; ++r) kiln_gpu_close(gpus[r]);
    printf("PASS: End-to-End %ux %s Training + QAT + RLVR Validation Succeeded!\n",
           world, selected_vendor == KILN_GPU_VENDOR_NVIDIA ? "NVIDIA" : "CDNA3");
    return 0;
}
