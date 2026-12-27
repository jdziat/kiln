/* SPDX-License-Identifier: MIT */
/* libkiln_ops: Cleanroom C11 frontier training, QAT, and RLVR primitives
 * for AMD Instinct CDNA3 (gfx942).
 *
 * Designed as a cleanroom kernel framework for LLM pre-training, QAT, and RLVR
 * pipelines (including llama.cpp / ggml backends and standalone C/C++ trainers):
 *   - Dense BF16, Dense FP8, and 2:4 Sparse FP8 (v_smfmac) GEMM
 *   - Zero-CPU-sync GPU Token-to-Expert Planner + Grouped MoE GEMM + Fused LoRA
 *   - Cut-Cross-Entropy (CCE) + Top-K JSD / Self-KL + Rho-1 Selective Backprop
 *   - FlashAttention Fwd+Bwd (causal, sliding-window / YaRN, doc-ID block mask)
 *   - RMSNorm Fwd+Bwd, RoPE Fwd+Bwd, SwiGLU / ReLU^2 Fwd+Bwd, MoD Compact/Scatter
 *   - Bit-exact GGML_OP_OPT_STEP_EX optimizers (SplitMix64 BF16+SR, 8-bit AdamW,
 *     4-bit ZIP-SR AdamW, 8/4-bit Lion, Cautious/CWD, Polar Express Muon / Dion3)
 *   - QuEST Fast Hadamard Transform + Trust-Region & GSQ SmoothSign QAT STE
 *   - Zero-copy in-VRAM BF16->Q4/FP8 weight repacking, Fused CISPO/DAPO/GRPO +
 *     K3-KL loss, and PM4_IB-capturable Q4/GQA RLVR rollout decode primitives
 *
 * Every op submits through kiln_gpu_launch_kernel_async(), so full training
 * steps and rollout decode loops capture transparently into kiln_gpu_graph
 * single-packet PM4_IB replays. Pure ISO C11, zero ROCm/HIP/LLVM dependencies. */
#ifndef KILN_OPS_H
#define KILN_OPS_H

#include <kiln/gpu.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct kiln_ops_ctx kiln_ops_ctx;

/* ---- Context & Offline Verification ------------------------------------ */

struct kiln_ops_verify_report {
    uint32_t total_kernels;
    uint32_t assembled_ok;
    uint32_t hazard_free;
    uint32_t total_hazards;
    char first_error[160];
};

/* Assemble and statically hazard-check every CDNA3 kernel in libkiln_ops
 * offline without requiring a GPU. Returns 0 iff every kernel assembles cleanly
 * and has zero static hazards. */
int kiln_ops_verify_all_kernels(struct kiln_ops_verify_report *out);

/* Statically validate every NVIDIA Blackwell (sm_121a) PTX 8.8 kernel in
 * libkiln_ops offline without requiring a GPU or NVIDIA driver. Returns 0 iff
 * every kernel emits valid PTX 8.8 with zero static validation findings. */
int kiln_ops_verify_all_nv_kernels(struct kiln_ops_verify_report *out);

int kiln_ops_create(kiln_gpu *gpu, kiln_ops_ctx **out);
void kiln_ops_destroy(kiln_ops_ctx *ctx);
kiln_gpu *kiln_ops_gpu(const kiln_ops_ctx *ctx);
/* Flush and wait for all enqueued ops on ctx's GPU to complete. */
int kiln_ops_sync(kiln_ops_ctx *ctx, uint32_t timeout_ms);

/* ---- Common Types & Flags ---------------------------------------------- */

enum kiln_ops_dtype {
    KILN_DTYPE_F32  = 0,
    KILN_DTYPE_BF16 = 1,
    KILN_DTYPE_FP16 = 2,
    KILN_DTYPE_FP8_E4M3FNUZ = 3,
    KILN_DTYPE_Q4_0 = 4,
    KILN_DTYPE_I8   = 5,
    KILN_DTYPE_U8   = 6
};

enum kiln_ops_epilogue {
    KILN_EPILOGUE_NONE  = 0,
    KILN_EPILOGUE_BIAS  = 1,
    KILN_EPILOGUE_SILU  = 2,   /* bias (if non-NULL) + SiLU */
    KILN_EPILOGUE_RELU2 = 3    /* bias (if non-NULL) + max(x,0)^2 */
};

/* ---- Bit-Exact Stochastic-Rounding & Quantized Optimizer Math ---------- */

#define KILN_OPT_NS_A            3.4445f
#define KILN_OPT_NS_B           (-4.7750f)
#define KILN_OPT_NS_C            2.0315f
#define KILN_OPT_NS_STEPS        5
#define KILN_OPT_DION3_GRAM_STEPS 7
#define KILN_OPT_NS_EPS          1e-7f
#define KILN_OPT_Q8_V_FLOOR      ((0.5f / 255.0f) * (0.5f / 255.0f))

static inline uint64_t kiln_opt_sr_mix64(uint64_t z) {
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static inline uint32_t kiln_opt_sr_rand(uint32_t seed, uint32_t salt,
                                          uint32_t step, uint32_t stream,
                                          uint64_t idx) {
    const uint64_t k = ((uint64_t)seed << 32 | (uint64_t)salt) ^
                       ((uint64_t)step * 0x9E3779B97F4A7C15ULL +
                        (uint64_t)stream * 0xD1B54A32D192ED03ULL);
    return (uint32_t)(kiln_opt_sr_mix64(
        kiln_opt_sr_mix64(k) + idx * 0x9E3779B97F4A7C15ULL) >> 32);
}

static inline uint32_t kiln_opt_name_salt(const char *name) {
    uint32_t h = 2166136261u;
    for (; name && *name; ++name) {
        h = (h ^ (uint8_t)*name) * 16777619u;
    }
    return h;
}

static inline uint32_t kiln_opt_f2u(float f) {
    union { float f; uint32_t u; } c;
    c.f = f;
    return c.u;
}

static inline float kiln_opt_u2f(uint32_t u) {
    union { float f; uint32_t u; } c;
    c.u = u;
    return c.f;
}

static inline uint16_t kiln_opt_f32_to_bf16_rn(float f) {
    uint32_t u = kiln_opt_f2u(f);
    if ((u & 0x7fffffffu) > 0x7f800000u) {
        return (uint16_t)((u >> 16) | 64u);
    }
    u += 0x7fffu + ((u >> 16) & 1u);
    return (uint16_t)(u >> 16);
}

static inline float kiln_opt_bf16_to_f32(uint16_t h) {
    return kiln_opt_u2f((uint32_t)h << 16);
}

static inline uint16_t kiln_opt_f32_to_bf16_sr(float f, uint32_t rnd) {
    const uint32_t u = kiln_opt_f2u(f);
    if ((u & 0x7fffffffu) >= 0x7f800000u) {
        return kiln_opt_f32_to_bf16_rn(f);
    }
    const uint32_t r = u + (rnd & 0xffffu);
    if ((r & 0x7fffffffu) >= 0x7f800000u) {
        return kiln_opt_f32_to_bf16_rn(f);
    }
    return (uint16_t)(r >> 16);
}

static inline void kiln_opt_polar_express_coeffs(int step, float *a, float *b, float *c) {
    switch (step) {
    case 0:  *a = 8.3864642f; *b = -24.3696499f; *c = 17.7251165f; break;
    case 1:  *a = 4.1423074f; *b =  -3.0181404f; *c =  0.5525975f; break;
    case 2:  *a = 3.9285941f; *b =  -2.8723305f; *c =  0.5365259f; break;
    case 3:  *a = 3.2762506f; *b =  -2.4117832f; *c =  0.4860086f; break;
    case 4:  *a = 2.3018249f; *b =  -1.6762778f; *c =  0.4229524f; break;
    default: *a = 1.8750000f; *b =  -1.2500000f; *c =  0.3750000f; break;
    }
}

static inline float kiln_opt_apply_update(float w, float lr, float wd,
                                            bool cwd, float upd_dir, float step_delta) {
    if (cwd) {
        if (wd > 0.0f && (upd_dir * w >= 0.0f)) {
            return w - lr * wd * w - step_delta;
        }
        return w - step_delta;
    }
    return w * (1.0f - lr * wd) - step_delta;
}

static inline int kiln_opt_q8_encode(float x, float absmax, float levels,
                                       bool is_signed, uint32_t rnd) {
    const float a = fabsf(x);
    const float denom = absmax > 1e-30f ? absmax : 1e-30f;
    const float y = sqrtf(a / denom) * levels;
    const float u = (float)(rnd >> 8) * (1.0f / 16777216.0f);
    float q = floorf(y + u);
    if (q < 0.0f) q = 0.0f;
    if (q > levels) q = levels;
    return is_signed ? (x < 0.0f ? -(int)q : (int)q) : (int)q;
}

static inline float kiln_opt_q8_decode(int q, float absmax, float levels) {
    const float f = (float)q / levels;
    return (f < 0.0f ? -f * f : f * f) * absmax;
}

static inline float kiln_opt_nf4_level(int code) {
    static const float tbl[16] = {
        -1.0f, -0.6961928009986877f, -0.5250730514526367f, -0.39491748809814453f,
        -0.28444138169288635f, -0.18477343022823334f, -0.09105003625154495f, 0.0f,
         0.07958029955625534f,  0.16093020141124725f,  0.24611230194568634f, 0.33791524171829224f,
         0.44070982933044434f,  0.5626170039176941f,   0.7229568362236023f,  1.0f,
    };
    return tbl[code & 15];
}

static inline float kiln_opt_nf4_decode(int code, float scale) {
    return kiln_opt_nf4_level(code) * scale;
}

static inline int kiln_opt_nf4_encode(float x, float absmax) {
    if (absmax <= 1e-30f) return 7;
    const float xn = x / absmax;
    if (xn <= -1.0f) return 0;
    if (xn >=  1.0f) return 15;
    int lo = 0, hi = 15;
    while (lo + 1 < hi) {
        const int mid = (lo + hi) >> 1;
        if (kiln_opt_nf4_level(mid) <= xn) lo = mid; else hi = mid;
    }
    return (xn - kiln_opt_nf4_level(lo)) >= (kiln_opt_nf4_level(hi) - xn) ? hi : lo;
}

static inline float kiln_opt_v4_decode(int code, float vmax) {
    const float f = (float)(code & 15) * (1.0f / 15.0f);
    return f * f * vmax;
}

static inline int kiln_opt_v4_encode_zipsr(float v, float vmax,
                                             float inv_sqrt_bc2, float eps,
                                             uint32_t rnd) {
    if (v <= 0.0f || vmax <= 1e-30f) return 0;
    const float vn = v / vmax;
    if (vn >= 1.0f) return 15;
    int k_lo = (int)floorf(sqrtf(vn) * 15.0f);
    if (k_lo < 0) k_lo = 0;
    if (k_lo > 14) k_lo = 14;
    const int k_hi = k_lo + 1;
    const float f_lo = (float)k_lo * (1.0f / 15.0f);
    const float f_hi = (float)k_hi * (1.0f / 15.0f);
    const float v_lo = f_lo * f_lo * vmax;
    const float v_hi = f_hi * f_hi * vmax;
    const float phi_lo = 1.0f / (sqrtf(v_lo) * inv_sqrt_bc2 + eps);
    const float phi_hi = 1.0f / (sqrtf(v_hi) * inv_sqrt_bc2 + eps);
    const float phi_v  = 1.0f / (sqrtf(v)    * inv_sqrt_bc2 + eps);
    const float denom  = phi_lo - phi_hi;
    float p_hi = denom > 1e-30f ? (phi_lo - phi_v) / denom : 0.0f;
    if (p_hi < 0.0f) p_hi = 0.0f;
    if (p_hi > 1.0f) p_hi = 1.0f;
    const float u = (float)(rnd >> 8) * (1.0f / 16777216.0f);
    return u < p_hi ? k_hi : k_lo;
}

/* ---- 1. GEMM (BF16 / FP8 / 2:4 Sparse FP8) & Grouped MoE + LoRA -------- */

struct kiln_ops_gemm_desc {
    const kiln_gpu_buffer *a;     /* [M, K] (or [K, M] if trans_a) */
    const kiln_gpu_buffer *b;     /* [N, K] if trans_b (NT), else [K, N] (NN) */
    kiln_gpu_buffer *c;           /* [M, N] output (F32 or BF16) */
    const kiln_gpu_buffer *bias;  /* optional [N] F32 bias, or NULL */
    uint32_t m;
    uint32_t n;
    uint32_t k;
    int trans_a;
    int trans_b;
    float alpha;                    /* 0.0f treated as 1.0f */
    float beta;                     /* 0.0f overwrite, 1.0f accumulate */
    enum kiln_ops_dtype out_dtype;/* KILN_DTYPE_F32 or KILN_DTYPE_BF16 */
    enum kiln_ops_epilogue epilogue;
};

/* Dense BF16 MFMA GEMM (supports NT, NN, TN for Fwd, dX, dW). */
int kiln_ops_gemm_bf16(kiln_ops_ctx *ctx, const struct kiln_ops_gemm_desc *desc);

/* Fused BF16 Gate+Up+SwiGLU FFN:
 *   Y[m, n] = SiLU(X[m] . W_gate[n]^T) * (X[m] . W_up[n]^T)
 * Layouts: X [m, k_in] BF16, W_gate [n_inter, k_in] BF16,
 *          W_up [n_inter, k_in] BF16, Y [m, n_inter] BF16.
 * Eliminates intermediate [m, n_inter] global HBM reads/writes.
 * On non-NVIDIA backends (where no scratch buffer is provided), returns -ENOTSUP. */
int kiln_ops_fused_ffn_bf16(kiln_ops_ctx *ctx,
                            const kiln_gpu_buffer *x_bf16,
                            const kiln_gpu_buffer *w_gate_bf16,
                            const kiln_gpu_buffer *w_up_bf16,
                            kiln_gpu_buffer *y_bf16,
                            uint32_t m, uint32_t n_inter, uint32_t k_in);

/* Dense FP8 (E4M3FNUZ) 8-wave 256x256x128 MFMA GEMM (A[M,K] * B[N,K]^T).
 * scale_ab multiplies the F32 accumulator before optional bias/epilogue. */
int kiln_ops_gemm_fp8(kiln_ops_ctx *ctx,
                        const kiln_gpu_buffer *a_fp8,
                        const kiln_gpu_buffer *b_fp8,
                        kiln_gpu_buffer *c_out,
                        const kiln_gpu_buffer *bias_f32,
                        uint32_t m, uint32_t n, uint32_t k,
                        float scale_ab,
                        enum kiln_ops_dtype out_dtype,
                        enum kiln_ops_epilogue epilogue);

/* Prune BF16 or FP8 dense matrix [M, K] (K multiple of 4) into 2:4 structured
 * sparse FP8 values [M, K/2] + packed 2-bit index metadata [M, K/16] u32 for
 * CDNA3 v_smfmac_f32_16x16x64_fp8_fp8. */
int kiln_ops_prune_2to4_fp8(kiln_ops_ctx *ctx,
                              const kiln_gpu_buffer *src,
                              enum kiln_ops_dtype src_dtype,
                              kiln_gpu_buffer *dst_vals_fp8,
                              kiln_gpu_buffer *dst_meta_u32,
                              uint32_t rows, uint32_t cols,
                              float inv_scale);

/* 2:4 Weight-Sparse FP8 SMFMAC GEMM: dense activations A_dense[M, K] *
 * 2:4 pruned weights (B_sparse[N, K/2], B_meta[N, K/8])^T. */
int kiln_ops_gemm_sparse_fp8(kiln_ops_ctx *ctx,
                               const kiln_gpu_buffer *a_dense_fp8,
                               const kiln_gpu_buffer *b_sparse_fp8,
                               const kiln_gpu_buffer *b_meta_u32,
                               kiln_gpu_buffer *c_out,
                               const kiln_gpu_buffer *bias_f32,
                               uint32_t m, uint32_t n, uint32_t k,
                               float scale_ab,
                               enum kiln_ops_dtype out_dtype,
                               enum kiln_ops_epilogue epilogue);

/* Zero-CPU-sync GPU Token-to-Expert Planner for MoE (eliminates host syncs
 * from torch.nonzero / argsort in grouped MoE and Expert-Parallel loops).
 * Inputs:
 *   topk_ids     : [T * top_k] uint32 expert indices in [0, num_experts)
 *   topk_weights : [T * top_k] float32 routing weights (optional, may be NULL)
 * Outputs (all in GPU VRAM, zero host roundtrip):
 *   expert_counts  : [num_experts] uint32
 *   expert_offsets : [num_experts + 1] uint32 prefix sums
 *   sorted_tokens  : [T * top_k] uint32 original token index (slot / top_k)
 *   sorted_slots   : [T * top_k] uint32 original flat slot index
 *   sorted_weights : [T * top_k] float32 (written when topk_weights != NULL) */
int kiln_ops_moe_plan(kiln_ops_ctx *ctx,
                        const kiln_gpu_buffer *topk_ids,
                        const kiln_gpu_buffer *topk_weights,
                        kiln_gpu_buffer *expert_counts,
                        kiln_gpu_buffer *expert_offsets,
                        kiln_gpu_buffer *sorted_tokens,
                        kiln_gpu_buffer *sorted_slots,
                        kiln_gpu_buffer *sorted_weights,
                        uint32_t num_tokens, uint32_t top_k, uint32_t num_experts);

/* Grouped MoE GEMM with optional fused LoRA A/B adapter in one GPU launch
 * sequence (zero CPU sync on expert counts!).
 * For each routed assignment s in [0, total_slots):
 *   e = expert owning slot s (via expert_offsets[e]..expert_offsets[e+1])
 *   tok = sorted_tokens[s]
 *   y[s, :] = x[tok, :] @ W[e]^T + lora_scale * ((x[tok, :] @ A[e]^T) @ B[e]^T)
 * W: [E, N, K] BF16; A: optional [E, R, K] BF16; B: optional [E, N, R] BF16. */
struct kiln_ops_moe_gemm_desc {
    const kiln_gpu_buffer *x;              /* [T, K] BF16 (or F32) */
    const kiln_gpu_buffer *w;              /* [E, N, K] BF16 */
    const kiln_gpu_buffer *lora_a;         /* optional [E, R, K] BF16, or NULL */
    const kiln_gpu_buffer *lora_b;         /* optional [E, N, R] BF16, or NULL */
    const kiln_gpu_buffer *expert_offsets; /* [E + 1] uint32 from moe_plan */
    const kiln_gpu_buffer *sorted_tokens;  /* [total_slots] uint32 from moe_plan, or NULL for identity slot index */
    kiln_gpu_buffer *y;                    /* [total_slots, N] F32 or BF16 */
    uint32_t num_tokens;
    uint32_t total_slots;
    uint32_t num_experts;
    uint32_t n;
    uint32_t k;
    uint32_t lora_rank;                      /* 0 when no LoRA */
    float lora_scale;                        /* alpha / r */
    enum kiln_ops_dtype x_dtype;           /* F32 or BF16 */
    enum kiln_ops_dtype y_dtype;           /* F32 or BF16 */
};

int kiln_ops_grouped_moe_gemm(kiln_ops_ctx *ctx,
                                const struct kiln_ops_moe_gemm_desc *desc);

/* Deterministic Top-K weighted MoE output combine Fwd & Bwd (zero atomics).
 * Forward:  out[t, n] = sum_{s: sorted_tokens[s] == t} w[s] * y_routed[s, n]
 * Backward: d_y_routed[s, n] = w[s] * d_out[sorted_tokens[s], n] */
int kiln_ops_moe_combine_fwd(kiln_ops_ctx *ctx,
                               const kiln_gpu_buffer *y_routed,
                               const kiln_gpu_buffer *sorted_tokens,
                               const kiln_gpu_buffer *sorted_weights, /* optional */
                               kiln_gpu_buffer *out,
                               uint32_t num_tokens, uint32_t total_slots,
                               uint32_t hidden_dim,
                               enum kiln_ops_dtype io_dtype);

int kiln_ops_moe_combine_bwd(kiln_ops_ctx *ctx,
                               const kiln_gpu_buffer *d_out,
                               const kiln_gpu_buffer *sorted_tokens,
                               const kiln_gpu_buffer *sorted_weights, /* optional */
                               kiln_gpu_buffer *d_y_routed,
                               uint32_t num_tokens, uint32_t total_slots,
                               uint32_t hidden_dim,
                               enum kiln_ops_dtype io_dtype);

/* Zero-CPU-sync Grouped MoE + Fused LoRA Backward (dX, dW, dLoRA_A, dLoRA_B).
 * All output gradient buffers are optional (NULL skips that gradient) and
 * stored in F32. When zero_grads != 0, non-NULL output grads are zeroed first. */
struct kiln_ops_moe_bwd_desc {
    const kiln_gpu_buffer *x;              /* [T, K] BF16 or F32 */
    const kiln_gpu_buffer *w;              /* [E, N, K] BF16 */
    const kiln_gpu_buffer *lora_a;         /* optional [E, R, K] BF16 */
    const kiln_gpu_buffer *lora_b;         /* optional [E, N, R] BF16 */
    const kiln_gpu_buffer *d_y;            /* [total_slots, N] F32 or BF16 */
    const kiln_gpu_buffer *expert_offsets; /* [E + 1] uint32 */
    const kiln_gpu_buffer *sorted_tokens;  /* [total_slots] uint32, or NULL for identity slot index */
    kiln_gpu_buffer *d_x;                  /* optional [T, K] F32 */
    kiln_gpu_buffer *d_w;                  /* optional [E, N, K] F32 */
    kiln_gpu_buffer *d_lora_a;             /* optional [E, R, K] F32 */
    kiln_gpu_buffer *d_lora_b;             /* optional [E, N, R] F32 */
    uint32_t num_tokens;
    uint32_t total_slots;
    uint32_t num_experts;
    uint32_t n;
    uint32_t k;
    uint32_t lora_rank;
    float lora_scale;
    enum kiln_ops_dtype x_dtype;           /* F32 or BF16 */
    enum kiln_ops_dtype dy_dtype;          /* F32 or BF16 */
    int zero_grads;
};

int kiln_ops_grouped_moe_bwd(kiln_ops_ctx *ctx,
                               const struct kiln_ops_moe_bwd_desc *desc);

/* ---- 2. Cut-Cross-Entropy (CCE) + Top-K JSD/Self-KL + Rho-1 ------------ */

/* Tiled Cut-Cross-Entropy Fwd + Bwd (zero [T, V] logits HBM materialization!).
 * Handles huge vocabularies (e.g. V = 262,272 large vocabularies) with O(T) scratch.
 * Supports:
 *   - Exact online log-sum-exp CE loss per token (out_loss[T] F32)
 *   - Optional Rho-1 selective token gradient mask (token_weights[T] F32:
 *     0.0 skips token backprop, >0 scales token gradient; NULL => 1/T)
 *   - Optional Top-K JSD / Self-KL distillation against teacher top-K ids/probs
 *     (teacher_topk_ids [T, top_k] u32, teacher_topk_probs [T, top_k] f32,
 *      kl_weight > 0.0f)
 *   - Writes exact d_hidden [T, D] F32 and accumulates d_weight [V, D] F32
 *     (either may be NULL for forward-only or d_hidden-only passes). */
struct kiln_ops_cce_desc {
    const kiln_gpu_buffer *hidden;             /* [T, D] BF16 or F32 */
    const kiln_gpu_buffer *lm_head;            /* [V, D] BF16 or F32 */
    const kiln_gpu_buffer *targets;            /* [T] int32 (-100 ignored) */
    const kiln_gpu_buffer *token_weights;      /* optional [T] F32 (Rho-1 mask), or NULL */
    const kiln_gpu_buffer *teacher_topk_ids;   /* optional [T, kl_topk] uint32 */
    const kiln_gpu_buffer *teacher_topk_probs; /* optional [T, kl_topk] F32 */
    kiln_gpu_buffer *out_loss;                 /* [T] F32 per-token loss */
    kiln_gpu_buffer *out_lse;                  /* [T] F32 scratch/log-sum-exp */
    kiln_gpu_buffer *d_hidden;                 /* optional [T, D] F32 */
    kiln_gpu_buffer *d_lm_head;                /* optional [V, D] F32 (zeroed or accumulated) */
    uint32_t num_tokens;
    uint32_t hidden_dim;
    uint32_t vocab_size;
    uint32_t kl_topk;                            /* 0 if no teacher KL */
    float kl_weight;                             /* e.g. 0.15 for self_kl / JSD */
    float inv_scale;                             /* global loss scale (e.g. 1/T) when token_weights==NULL */
    enum kiln_ops_dtype dtype;                 /* KILN_DTYPE_F32 or KILN_DTYPE_BF16 */
    int zero_d_lm_head;                          /* 1 to zero d_lm_head before accumulating */
};

int kiln_ops_cut_cross_entropy_fb(kiln_ops_ctx *ctx,
                                    const struct kiln_ops_cce_desc *desc);

/* Direct fused BF16 Cross-Entropy Fwd + Bwd on materialized logits [T, V]
 * with optional per-token Rho-1 gradient weight buffer. */
int kiln_ops_cross_entropy_bf16_fb(kiln_ops_ctx *ctx,
                                     const kiln_gpu_buffer *logits_bf16,
                                     const kiln_gpu_buffer *targets_i32,
                                     const kiln_gpu_buffer *token_weights_f32,
                                     kiln_gpu_buffer *out_loss_f32,
                                     kiln_gpu_buffer *d_logits_bf16,
                                     uint32_t num_tokens, uint32_t vocab_size,
                                     float inv_scale);

/* Rho-1 selective token gradient weighting: computes excess = loss - ref_loss,
 * keeps tokens with excess >= threshold (or non-negative excess when threshold
 * == -FLT_MAX) and outputs normalized weights summing to 1.0 (or 0.0 for
 * masked tokens). */
int kiln_ops_rho1_mask(kiln_ops_ctx *ctx,
                         const kiln_gpu_buffer *loss_f32,
                         const kiln_gpu_buffer *ref_loss_f32,
                         kiln_gpu_buffer *out_weights_f32,
                         uint32_t num_tokens, float excess_threshold,
                         float kept_scale);

/* ---- 3. FlashAttention, Norms, RoPE, Activations, MoD ------------------ */

struct kiln_ops_flash_attn_desc {
    const kiln_gpu_buffer *q;        /* [B, Hq, S, D] F32 or BF16 */
    const kiln_gpu_buffer *k;        /* [B, Hkv, S, D] */
    const kiln_gpu_buffer *v;        /* [B, Hkv, S, D] */
    const kiln_gpu_buffer *doc_ids;  /* optional [B, S] int32 document IDs (block-diagonal mask) */
    kiln_gpu_buffer *o;              /* [B, Hq, S, D] */
    kiln_gpu_buffer *lse;            /* [B, Hq, S] F32 log-sum-exp for backward */
    /* Backward-only fields: */
    const kiln_gpu_buffer *d_o;      /* [B, Hq, S, D] */
    kiln_gpu_buffer *d_q;            /* [B, Hq, S, D] F32 */
    kiln_gpu_buffer *d_k;            /* [B, Hkv, S, D] F32 */
    kiln_gpu_buffer *d_v;            /* [B, Hkv, S, D] F32 */
    uint32_t batch;
    uint32_t heads_q;
    uint32_t heads_kv;
    uint32_t seq_len;
    uint32_t head_dim;
    uint32_t window_size;              /* 0 = full causal/unmasked; >0 = sliding window */
    int causal;                        /* 1 = causal mask */
    float sm_scale;                    /* 0.0f -> 1 / sqrt(head_dim) */
    enum kiln_ops_dtype dtype;       /* F32 or BF16 */
};

int kiln_ops_flash_attn_fwd(kiln_ops_ctx *ctx,
                              const struct kiln_ops_flash_attn_desc *desc);
int kiln_ops_flash_attn_bwd(kiln_ops_ctx *ctx,
                              const struct kiln_ops_flash_attn_desc *desc);

int kiln_ops_rmsnorm_fwd(kiln_ops_ctx *ctx,
                           const kiln_gpu_buffer *x,
                           const kiln_gpu_buffer *weight_f32,
                           kiln_gpu_buffer *y,
                           kiln_gpu_buffer *out_rstd_f32,
                           uint32_t rows, uint32_t cols, float eps,
                           enum kiln_ops_dtype io_dtype);

int kiln_ops_rmsnorm_bwd(kiln_ops_ctx *ctx,
                           const kiln_gpu_buffer *dy,
                           const kiln_gpu_buffer *x,
                           const kiln_gpu_buffer *weight_f32,
                           const kiln_gpu_buffer *rstd_f32,
                           kiln_gpu_buffer *dx,
                           kiln_gpu_buffer *dw_f32,
                           kiln_gpu_buffer *dw_partial_f32,
                           uint32_t rows, uint32_t cols,
                           enum kiln_ops_dtype io_dtype);

int kiln_ops_rope_fwd(kiln_ops_ctx *ctx,
                        const kiln_gpu_buffer *x,
                        const kiln_gpu_buffer *cos_sin_f32, /* [max_seq, head_dim] interleaved (cos, sin) */
                        const kiln_gpu_buffer *pos_ids_u32, /* optional [B*S] u32, NULL -> 0..S-1 */
                        kiln_gpu_buffer *y,
                        uint32_t num_tokens, uint32_t num_heads, uint32_t head_dim,
                        enum kiln_ops_dtype io_dtype);

int kiln_ops_rope_bwd(kiln_ops_ctx *ctx,
                        const kiln_gpu_buffer *dy,
                        const kiln_gpu_buffer *cos_sin_f32,
                        const kiln_gpu_buffer *pos_ids_u32,
                        kiln_gpu_buffer *dx,
                        uint32_t num_tokens, uint32_t num_heads, uint32_t head_dim,
                        enum kiln_ops_dtype io_dtype);

int kiln_ops_swiglu_fwd(kiln_ops_ctx *ctx,
                          const kiln_gpu_buffer *gate,
                          const kiln_gpu_buffer *up,
                          kiln_gpu_buffer *out,
                          uint64_t count, enum kiln_ops_dtype io_dtype);

int kiln_ops_swiglu_bwd(kiln_ops_ctx *ctx,
                          const kiln_gpu_buffer *dout,
                          const kiln_gpu_buffer *gate,
                          const kiln_gpu_buffer *up,
                          kiln_gpu_buffer *dgate,
                          kiln_gpu_buffer *dup,
                          uint64_t count, enum kiln_ops_dtype io_dtype);

int kiln_ops_relu2_fwd(kiln_ops_ctx *ctx,
                         const kiln_gpu_buffer *x,
                         kiln_gpu_buffer *y,
                         uint64_t count, enum kiln_ops_dtype io_dtype);

int kiln_ops_relu2_bwd(kiln_ops_ctx *ctx,
                         const kiln_gpu_buffer *dy,
                         const kiln_gpu_buffer *x,
                         kiln_gpu_buffer *dx,
                         uint64_t count, enum kiln_ops_dtype io_dtype);

/* Mixture-of-Depths (MoD) token compaction and weighted residual scatter-add.
 * active_indices: [K_active] uint32 token indices selected by router. */
int kiln_ops_mod_compact(kiln_ops_ctx *ctx,
                           const kiln_gpu_buffer *x_full,
                           const kiln_gpu_buffer *active_indices,
                           kiln_gpu_buffer *x_compact,
                           uint32_t k_active, uint32_t hidden_dim,
                           enum kiln_ops_dtype io_dtype);

int kiln_ops_mod_scatter_add(kiln_ops_ctx *ctx,
                               const kiln_gpu_buffer *y_compact,
                               const kiln_gpu_buffer *active_indices,
                               const kiln_gpu_buffer *router_weights_f32, /* optional */
                               kiln_gpu_buffer *y_full,
                               uint32_t k_active, uint32_t hidden_dim,
                               enum kiln_ops_dtype io_dtype);

/* Token Embedding Lookup Fwd + Deterministic Scatter-Add Bwd (zero atomics). */
int kiln_ops_embedding_fwd(kiln_ops_ctx *ctx,
                             const kiln_gpu_buffer *token_ids_u32, /* [T] */
                             const kiln_gpu_buffer *table,         /* [V, D] */
                             kiln_gpu_buffer *out,                 /* [T, D] */
                             uint32_t num_tokens, uint32_t vocab_size,
                             uint32_t hidden_dim,
                             enum kiln_ops_dtype io_dtype);

int kiln_ops_embedding_bwd(kiln_ops_ctx *ctx,
                             const kiln_gpu_buffer *token_ids_u32, /* [T] */
                             const kiln_gpu_buffer *d_out,         /* [T, D] F32 or BF16 */
                             kiln_gpu_buffer *d_table_f32,         /* [V, D] F32 */
                             uint32_t num_tokens, uint32_t vocab_size,
                             uint32_t hidden_dim,
                             enum kiln_ops_dtype dout_dtype,
                             int zero_d_table);

/* Elementwise linear combination dst[i] = alpha * a[i] + beta * b[i] (F32 or BF16). */
int kiln_ops_add(kiln_ops_ctx *ctx,
                   const kiln_gpu_buffer *a,
                   const kiln_gpu_buffer *b,
                   kiln_gpu_buffer *dst,
                   uint64_t count, float alpha, float beta,
                   enum kiln_ops_dtype io_dtype);

/* Precision cast between F32 and BF16 (round-to-nearest-even). */
int kiln_ops_cast(kiln_ops_ctx *ctx,
                    const kiln_gpu_buffer *src, enum kiln_ops_dtype src_dtype,
                    kiln_gpu_buffer *dst, enum kiln_ops_dtype dst_dtype,
                    uint64_t count);

/* Partial sum-of-squares reduction for global L2 gradient norm clipping:
 * writes num_partials F32 partial sums (num_partials = ceil(count / 256), capped
 * to max_partials). */
int kiln_ops_grad_norm_sq(kiln_ops_ctx *ctx,
                            const kiln_gpu_buffer *grad,
                            uint64_t count, enum kiln_ops_dtype dtype,
                            kiln_gpu_buffer *out_partial_f32,
                            uint32_t max_partials, uint32_t *out_num_partials);

/* In-place scalar multiply buf[i] *= scale (F32 or BF16). */
int kiln_ops_scale(kiln_ops_ctx *ctx,
                     kiln_gpu_buffer *buf, uint64_t count,
                     float scale, enum kiln_ops_dtype io_dtype);

/* Attention layout transpose: [B, S, H, D] -> [B, H, S, D] (to_bhsd=1) or
 * [B, H, S, D] -> [B, S, H, D] (to_bhsd=0), in F32 or BF16. */
int kiln_ops_transpose_bshd(kiln_ops_ctx *ctx,
                              const kiln_gpu_buffer *src,
                              kiln_gpu_buffer *dst,
                              uint32_t batch, uint32_t seq_len,
                              uint32_t num_heads, uint32_t head_dim,
                              int to_bhsd, enum kiln_ops_dtype io_dtype);

/* ---- 4. Bit-Exact GGML_OP_OPT_STEP_EX Optimizers + Polar Express ------- */

enum kiln_opt_rule {
    KILN_OPT_ADAMW     = 0,
    KILN_OPT_ADAMW8BIT = 4,
    KILN_OPT_MEQMUON   = 5,
    KILN_OPT_NORMUON   = 6,
    KILN_OPT_ADAMW4BIT = 8,
    KILN_OPT_LION8BIT  = 9,
    KILN_OPT_LION4BIT  = 10,
    KILN_OPT_DION3     = 14
};

enum kiln_opt_round {
    KILN_OPT_ROUND_NEAREST    = 0,
    KILN_OPT_ROUND_STOCHASTIC = 1
};

struct kiln_ops_opt_desc {
    enum kiln_opt_rule rule;
    enum kiln_opt_round round_mode;
    enum kiln_ops_dtype param_dtype; /* F32 or BF16 */
    enum kiln_ops_dtype grad_dtype;  /* F32 or BF16 */
    kiln_gpu_buffer *param;          /* [numel] updated in-place */
    const kiln_gpu_buffer *grad;     /* [numel] */
    /* Optimizer state buffers (interpretation depends on rule):
     *   ADAMW:      m [numel] F32, v [numel] F32
     *   ADAMW8BIT:  m_q [nb*B] i8, m_s [nb] F32, v_q [nb*B] u8, v_s [nb] F32
     *   ADAMW4BIT:  m_q4 [nb*B/2] u8, m_s [nb] F32, v_q4 [nb*B/2] u8, v_s [nb] F32
     *   LION8BIT:   m_q [nb*B] i8, m_s [nb] F32 (v_q, v_s NULL)
     *   LION4BIT:   m_q4 [nb*B/2] u8, m_s [nb] F32 (v_q, v_s NULL)
     *   MEQMUON:    m [L*R*C] F32, scratch >= 2*L*R*C + L*min(R,C)^2 F32
     *   NORMUON:    m [L*R*C] F32, v [L*R] F32, scratch >= 2*L*R*C + L*min(R,C)^2 F32
     *   DION3:      m [L*R*C] F32, v = right basis Q [L*C*r] F32, scratch >= ... */
    kiln_gpu_buffer *state_m;
    kiln_gpu_buffer *state_v;
    kiln_gpu_buffer *state_ms;       /* blockwise absmax for m (8/4-bit) */
    kiln_gpu_buffer *state_vs;       /* blockwise absmax for v (8/4-bit) */
    kiln_gpu_buffer *scratch;        /* matrix-rule workspace (Muon / Dion3) */
    uint64_t numel;
    uint64_t elem_offset;              /* global offset for ZeRO shard RNG parity */
    uint32_t block_size;               /* 256 (default) for 8/4-bit; rank r for Dion3 */
    /* Matrix dimensions for MEQMUON / NORMUON / DION3 (numel == L * R * C): */
    uint32_t mat_slices;               /* L (>= 1) */
    uint32_t mat_rows;                 /* R */
    uint32_t mat_cols;                 /* C */
    /* Hyperparameters: */
    float lr;
    float beta1;
    float beta2;
    float eps;
    float weight_decay;
    float rho;                         /* Muon/Dion3 update scale (default 0.2) */
    uint32_t step;                     /* 1-based step counter */
    uint32_t seed;                     /* SplitMix64 user seed */
    uint32_t salt;                     /* FNV-1a parameter name salt */
    int cautious;                      /* Cautious Optimizer mask (arXiv:2411.16085) */
    int cwd;                           /* Cautious Weight Decay (ICLR 2026) */
    int polar_express;                 /* Polar Express 5/7-step polynomial (arXiv:2505.16932) */
};

int kiln_ops_opt_step_ex(kiln_ops_ctx *ctx, const struct kiln_ops_opt_desc *desc);

/* ---- 5. QAT (QuEST FHT + Trust-Region & GSQ SmoothSign) ---------------- */

/* Normalized Fast Walsh-Hadamard Transform along the last dimension in blocks
 * of block_size (64 or 128). Self-inverse: H * H = I. */
int kiln_ops_hadamard_fht(kiln_ops_ctx *ctx,
                            const kiln_gpu_buffer *x,
                            kiln_gpu_buffer *y,
                            uint32_t rows, uint32_t cols, uint32_t block_size,
                            enum kiln_ops_dtype io_dtype);

enum kiln_qat_mode {
    KILN_QAT_QUEST_TERNARY_158 = 0, /* 1.58-bit {-1, 0, +1} * alpha with QuEST trust-region */
    KILN_QAT_QUEST_INT4        = 1, /* symmetric 4-bit [-7..7] * alpha with QuEST trust-region */
    KILN_QAT_GSQ_SMOOTHSIGN    = 2  /* GSQ temperature-annealed SmoothSign STE (arXiv:2604.18556) */
};

/* QuEST / GSQ QAT Fake-Quantize Forward + Backward STE.
 * Per-row RMS scaling: alpha = scale_mult * sqrt(mean(x^2) + eps).
 * Forward outputs quantized weights y_q [rows, cols] and per-row alpha [rows].
 * Backward computes dx = dy * mask (QuEST trust region |x| <= clip_alpha) or
 * dx = dy * sech^2(x / (tau * alpha)) (GSQ SmoothSign). */
int kiln_ops_quest_gsq_fwd(kiln_ops_ctx *ctx,
                             const kiln_gpu_buffer *x,
                             kiln_gpu_buffer *y_q,
                             kiln_gpu_buffer *out_alpha_f32,
                             uint32_t rows, uint32_t cols,
                             enum kiln_qat_mode mode,
                             float scale_mult, float tau,
                             enum kiln_ops_dtype io_dtype);

int kiln_ops_quest_gsq_bwd(kiln_ops_ctx *ctx,
                             const kiln_gpu_buffer *dy,
                             const kiln_gpu_buffer *x,
                             const kiln_gpu_buffer *alpha_f32,
                             kiln_gpu_buffer *dx,
                             uint32_t rows, uint32_t cols,
                             enum kiln_qat_mode mode,
                             float clip_mult, float tau,
                             enum kiln_ops_dtype io_dtype);

/* ---- 6. RLVR Turbocharger (Repack, CISPO/K3-KL, Q4 Rollout Decode) ----- */

/* Zero-copy in-VRAM BF16 -> Q4_0 (32-element blocks: F32 scale + 16 packed
 * nibble bytes, or separated scales [rows, cols/32] + nibbles [rows, cols/2])
 * weight repacker for immediate post-step RLVR rollouts. */
int kiln_ops_repack_bf16_to_q4(kiln_ops_ctx *ctx,
                                 const kiln_gpu_buffer *w_bf16,
                                 kiln_gpu_buffer *out_q4_nibbles,
                                 kiln_gpu_buffer *out_q4_scales_f32,
                                 uint32_t rows, uint32_t cols);

/* Zero-copy in-VRAM BF16 -> FP8 (E4M3FNUZ) dynamic weight repacker. */
int kiln_ops_repack_bf16_to_fp8(kiln_ops_ctx *ctx,
                                  const kiln_gpu_buffer *w_bf16,
                                  kiln_gpu_buffer *out_fp8,
                                  uint64_t count, float inv_scale);

/* Fused CISPO / DAPO / GRPO Policy-Gradient + Schulman K3-KL Loss (tiled over
 * vocabulary, ZERO materialized [G*T, V] logits in HBM!).
 * Computes:
 *   log_pi(t) = logit(target[t]) - logsumexp(logits[t])
 *   ratio = exp(log_pi - old_logp)
 *   CISPO clipped IS weight = clamp(ratio, 1 - eps_low, 1 + eps_high) (detached)
 *   K3-KL = exp(ref_logp - log_pi) - (ref_logp - log_pi) - 1
 *   dL/d_log_pi = (-clipped_ratio * advantage + kl_beta * (1 - exp(ref_logp - log_pi))) * inv_scale
 * And backpropagates directly into d_hidden [T, D] F32! */
struct kiln_ops_cispo_desc {
    const kiln_gpu_buffer *hidden;       /* [T, D] BF16 or F32 */
    const kiln_gpu_buffer *lm_head;      /* [V, D] BF16 or F32 */
    const kiln_gpu_buffer *targets;      /* [T] int32 (-100 masked/prompt tokens) */
    const kiln_gpu_buffer *old_logp;     /* [T] F32 rollout policy log-prob */
    const kiln_gpu_buffer *ref_logp;     /* optional [T] F32 reference log-prob */
    const kiln_gpu_buffer *advantages;   /* [T] F32 group-normalized advantage */
    kiln_gpu_buffer *out_logp;           /* [T] F32 current log_pi */
    kiln_gpu_buffer *out_loss;           /* [T] F32 per-token total objective */
    kiln_gpu_buffer *out_lse;            /* [T] F32 scratch/log-sum-exp */
    kiln_gpu_buffer *d_hidden;           /* optional [T, D] F32 */
    uint32_t num_tokens;
    uint32_t hidden_dim;
    uint32_t vocab_size;
    float eps_low;                         /* e.g. 0.2 */
    float eps_high;                        /* e.g. 0.28 (DAPO/CISPO clip-higher) */
    float kl_beta;                         /* e.g. 0.04 (0 disables K3-KL) */
    float inv_scale;                       /* e.g. 1 / valid_tokens */
    enum kiln_ops_dtype dtype;           /* F32 or BF16 */
};

int kiln_ops_cispo_kl_loss(kiln_ops_ctx *ctx,
                             const struct kiln_ops_cispo_desc *desc);

/* High-speed Q4 decode GEMV (y[N] = W_q4[N, K] * x[K]) and fused Q4 FFN
 * Gate+Up+SwiGLU for PM4_IB-captured RLVR rollout generation. */
int kiln_ops_decode_q4_gemv(kiln_ops_ctx *ctx,
                              const kiln_gpu_buffer *x_f32,
                              const kiln_gpu_buffer *w_q4_nibbles,
                              const kiln_gpu_buffer *w_q4_scales_f32,
                              kiln_gpu_buffer *y_f32,
                              uint32_t n_out, uint32_t k_in,
                              int residual_add);

int kiln_ops_decode_ffn_q4_swiglu(kiln_ops_ctx *ctx,
                                    const kiln_gpu_buffer *x_f32,
                                    const kiln_gpu_buffer *w_gate_q4,
                                    const kiln_gpu_buffer *s_gate_f32,
                                    const kiln_gpu_buffer *w_up_q4,
                                    const kiln_gpu_buffer *s_up_f32,
                                    kiln_gpu_buffer *y_f32,
                                    uint32_t n_inter, uint32_t k_in);

/* Cooperative Split-K GQA FlashDecoding for single-token autoregressive RLVR
 * rollout steps (q [Hq, D], k_cache/v_cache [Hkv, seq_len, D] F32). */
int kiln_ops_decode_gqa_flash(kiln_ops_ctx *ctx,
                                const kiln_gpu_buffer *q_f32,
                                const kiln_gpu_buffer *k_cache_f32,
                                const kiln_gpu_buffer *v_cache_f32,
                                kiln_gpu_buffer *partial_out_f32,
                                kiln_gpu_buffer *partial_lse_f32,
                                kiln_gpu_buffer *out_f32,
                                uint32_t heads_q, uint32_t heads_kv,
                                uint32_t seq_len, uint32_t head_dim,
                                uint32_t split_k);

/* Batched multi-token speculative decode GQA FlashDecoding (M = 1..8).
 * Layouts:
 *   q_f32           : [num_q_tokens, heads_q, head_dim]
 *   k_cache_f32     : [heads_kv, seq_len, head_dim]
 *   v_cache_f32     : [heads_kv, seq_len, head_dim]
 *   partial_o_f32   : [num_q_tokens, heads_q, split_k, head_dim]
 *   partial_lse_f32 : [num_q_tokens, heads_q, split_k]
 *   out_f32         : [num_q_tokens, heads_q, head_dim]
 * When causal != 0, query token m (0..M-1) attends to KV positions
 * 0 .. (seq_len - M + m) inclusive. */
int kiln_ops_decode_gqa_flash_batch(kiln_ops_ctx *ctx,
                                    const kiln_gpu_buffer *q_f32,
                                    const kiln_gpu_buffer *k_cache_f32,
                                    const kiln_gpu_buffer *v_cache_f32,
                                    kiln_gpu_buffer *partial_o_f32,
                                    kiln_gpu_buffer *partial_lse_f32,
                                    kiln_gpu_buffer *out_f32,
                                    uint32_t num_q_tokens,
                                    uint32_t heads_q, uint32_t heads_kv,
                                    uint32_t seq_len, uint32_t head_dim,
                                    uint32_t split_k, int causal);

/* ---- 7. Phase 3 Advanced MoE RLVR, GSQ Codebook, & Native MXFP4 -------- */

/* Exact OCP MXFP4 (E2M1) 4-bit nibble lookup table (host reference). */
static inline float kiln_mxfp4_e2m1_decode(uint32_t nibble) {
    static const float tbl[16] = {
         0.0f,  0.5f,  1.0f,  1.5f,  2.0f,  3.0f,  4.0f,  6.0f,
        -0.0f, -0.5f, -1.0f, -1.5f, -2.0f, -3.0f, -4.0f, -6.0f,
    };
    return tbl[nibble & 15u];
}

/* Exact OCP MXFP4 E8M0 (UE8M0) shared exponent decode: 2^(e - 127), NaN for 255. */
static inline float kiln_mxfp4_ue8m0_decode(uint8_t e) {
    uint32_t bits;
    if (e == 255u) {
        bits = 0x7fc00000u; /* quiet NaN per OCP MXFP4 E8M0 spec */
    } else if (e == 0u) {
        bits = 0x00400000u; /* subnormal 2^-127 per OCP MXFP4 E8M0 spec */
    } else {
        bits = (uint32_t)e << 23;
    }
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

/* Sequence-level GSPO / token-level CISPO + Selective Reward-Aligned K3-KL
 * (OPDVR) objective over per-token log_pi (produced by tiled LSE). */
enum kiln_v3_rl_mode {
    KILN_V3_RL_GSPO  = 0, /* Sequence-level geometric-mean IS ratio (Qwen3-MoE) */
    KILN_V3_RL_CISPO = 1  /* Token-level clipped IS weight (MiniMax-M1) */
};

struct kiln_ops_gspo_desc {
    const kiln_gpu_buffer *log_pi;       /* [T] F32 current policy log_pi */
    const kiln_gpu_buffer *old_logp;     /* [T] F32 rollout policy log_pi_old */
    const kiln_gpu_buffer *ref_logp;     /* optional [T] F32 base teacher log_ref */
    const kiln_gpu_buffer *advantages;   /* [T] F32 per-token / per-seq advantage */
    const kiln_gpu_buffer *kl_weights;   /* optional [T] F32 selective OPDVR beta */
    const kiln_gpu_buffer *targets;      /* [T] int32 (<0 = prompt/pad masked) */
    const kiln_gpu_buffer *seq_offsets;  /* [B + 1] uint32 token ranges per seq */
    kiln_gpu_buffer *out_loss;           /* [T] F32 per-token total loss */
    kiln_gpu_buffer *out_dlogp;          /* [T] F32 scalar dL/d_log_pi */
    kiln_gpu_buffer *out_seq_ratios;     /* [B] F32 diagnostic seq IS ratios */
    uint32_t num_seqs;
    uint32_t num_tokens;
    enum kiln_v3_rl_mode mode;
    float eps_low;                       /* e.g. 0.20 */
    float eps_high;                      /* e.g. 0.28 */
    float default_kl_beta;               /* used when kl_weights == NULL */
    float inv_scale;                     /* e.g. 1 / valid_tokens */
};

int kiln_ops_gspo_seq_loss(kiln_ops_ctx *ctx, const struct kiln_ops_gspo_desc *desc);

/* Fused Tiled Vocab-Linear Backward (Liger-style, ZERO [T, V] materialization):
 * computes d_hidden[T, D] from arbitrary per-token scalar d_logp[T] and lse[T]. */
struct kiln_ops_tiled_vocab_bwd_desc {
    const kiln_gpu_buffer *hidden;       /* [T, D] F32 or BF16 */
    const kiln_gpu_buffer *lm_head;      /* [V, D] F32 or BF16 */
    const kiln_gpu_buffer *targets;      /* [T] int32 (<0 skipped) */
    const kiln_gpu_buffer *lse;          /* [T] F32 logsumexp */
    const kiln_gpu_buffer *d_logp;       /* [T] F32 dL/d_log_pi */
    kiln_gpu_buffer *d_hidden;           /* [T, D] F32 output */
    uint32_t num_tokens;
    uint32_t hidden_dim;
    uint32_t vocab_size;
    enum kiln_ops_dtype dtype;           /* F32 or BF16 */
};

int kiln_ops_tiled_vocab_dhidden(kiln_ops_ctx *ctx,
                                   const struct kiln_ops_tiled_vocab_bwd_desc *desc);

/* Batched Per-Expert Hessian Accumulation: H[e, i, j] = sum_{t in e} X[t, i]*X[t, j]
 * (+ damp on diagonal i==j). Pairs directly with kiln_ops_moe_plan sorted tokens. */
int kiln_ops_hessian_accum(kiln_ops_ctx *ctx,
                             const kiln_gpu_buffer *x_sorted_f32, /* [M, D] F32 */
                             const kiln_gpu_buffer *expert_offsets_u32, /* [E + 1] u32 */
                             kiln_gpu_buffer *out_h_f32,          /* [E, D, D] F32 */
                             uint32_t num_experts, uint32_t dim, float damp);

/* Native Stock-GGUF Codebook GSQ (IQ2_XXS / IQ1_M / IQ2_S / IQ3_S) & PV-Tuning
 * Gumbel-Softmax Forward + Backward kernels on gfx942. */
int kiln_ops_gsq_codebook_fwd(kiln_ops_ctx *ctx,
                                const kiln_gpu_buffer *logits_f32,    /* [G, K] */
                                const kiln_gpu_buffer *cand_vals_f32, /* [G, K, Vd] */
                                const kiln_gpu_buffer *scales_f32,    /* [G / gpsb] */
                                kiln_gpu_buffer *out_probs_f32,       /* [G, K] */
                                kiln_gpu_buffer *out_wq_f32,          /* [G, Vd] */
                                uint32_t n_groups, uint32_t top_k,
                                uint32_t vec_dim, uint32_t groups_per_sb,
                                float tau, float noise_scale,
                                uint32_t seed, uint32_t step);

int kiln_ops_gsq_codebook_bwd(kiln_ops_ctx *ctx,
                                const kiln_gpu_buffer *dw_f32,        /* [G, Vd] */
                                const kiln_gpu_buffer *probs_f32,     /* [G, K] */
                                const kiln_gpu_buffer *cand_vals_f32, /* [G, K, Vd] */
                                const kiln_gpu_buffer *scales_f32,    /* [G / gpsb] */
                                kiln_gpu_buffer *out_dlogits_f32,     /* [G, K] */
                                kiln_gpu_buffer *out_dscale_grp_f32,  /* [G] */
                                uint32_t n_groups, uint32_t top_k,
                                uint32_t vec_dim, uint32_t groups_per_sb,
                                float tau);

/* Zero-copy in-VRAM BF16/F32 -> OCP MXFP4 (E2M1 nibbles + UE8M0 block-32 scales). */
int kiln_ops_repack_to_mxfp4(kiln_ops_ctx *ctx,
                               const kiln_gpu_buffer *w_src,
                               enum kiln_ops_dtype src_dtype,
                               kiln_gpu_buffer *out_q_u8,      /* [rows, cols/2] */
                               kiln_gpu_buffer *out_scales_u8, /* [rows, cols/32] */
                               uint32_t rows, uint32_t cols);

/* Fused Native MXFP4 Grouped-MoE GEMM (on-the-fly E2M1+UE8M0 dequant in registers,
 * zero BF16 expert materialization; supports MoE Routing Replay via expert_offsets). */
int kiln_ops_mxfp4_moe_gemm(kiln_ops_ctx *ctx,
                              const kiln_gpu_buffer *x_sorted_f32,      /* [M, K] */
                              const kiln_gpu_buffer *w_q_u8,            /* [E, N, K/2] */
                              const kiln_gpu_buffer *w_scales_u8,       /* [E, N, K/32] */
                              const kiln_gpu_buffer *expert_offsets_u32,/* [E + 1] */
                              kiln_gpu_buffer *y_out_f32,               /* [M, N] */
                              uint32_t num_experts, uint32_t n_out, uint32_t k_in);

/* Native BF16-I/O MXFP4 Grouped-MoE GEMM (on-the-fly E2M1+UE8M0 dequant,
 * BF16 activations & BF16 outputs for 2x lower activation/output bandwidth). */
int kiln_ops_mxfp4_moe_gemm_bf16(kiln_ops_ctx *ctx,
                                 const kiln_gpu_buffer *x_sorted_bf16,
                                 const kiln_gpu_buffer *w_q_u8,
                                 const kiln_gpu_buffer *w_scales_u8,
                                 const kiln_gpu_buffer *expert_offsets_u32,
                                 kiln_gpu_buffer *y_out_bf16,
                                 uint32_t num_experts, uint32_t n_out, uint32_t k_in);

/* ---- 8. Bundle 2 Frontier Extensions (Items 11, 12, 14, 16) ------------ */

/* Item #11: Zero-runtime-cost SwiGLU expert channel smoothing (AWQ/SmoothQuant
 * folded losslessly into W_up and W_down before 2-bit stock-GGUF quantization):
 *   W_up[j, k]   *= smooth[j]
 *   W_down[o, j] /= smooth[j]
 * Preserves W_down @ (silu(W_gate x) * (W_up x)) bit-for-bit with 0 inference cost. */
int kiln_ops_smooth_up_down(kiln_ops_ctx *ctx,
                              kiln_gpu_buffer *w_up_f32,     /* [inter, hidden] in-place */
                              kiln_gpu_buffer *w_down_f32,   /* [hidden, inter] in-place */
                              const kiln_gpu_buffer *smooth_f32, /* [inter] positive scales */
                              uint32_t hidden_dim, uint32_t inter_dim);

/* Item #12: Fused GPU LDLQ / GPTQ Hessian error-feedback column update:
 * For column j (0 <= j < cols), updates trailing columns c in (j, cols):
 *   W[r, c] -= err_col[r] * l_inv_row[c]
 * Eliminates sequential error accumulation before Stock-GGUF Codebook GSQ (#2). */
int kiln_ops_ldlq_col_update(kiln_ops_ctx *ctx,
                               kiln_gpu_buffer *w_f32,           /* [rows, cols] in-place */
                               const kiln_gpu_buffer *err_col_f32,   /* [rows] = W_q[:,j] - W[:,j] */
                               const kiln_gpu_buffer *l_inv_row_f32, /* [cols] L^{-1}[j, :] */
                               uint32_t rows, uint32_t cols, uint32_t col_j);

/* Item #14: Fused IcePop (double-sided ratio mask) + KPop (binary-KL mask) +
 * RSPO (Router-Shift Policy Optimization soft rescaling) per-token IS weights:
 *   ratio_ti  = exp(clamp(log_pi - old_logp, -10, 10))
 *   kl_ti     = ratio_ti - 1 - (log_pi - old_logp)
 *   mask      = (ratio_ti in [icepop_lo, icepop_hi]) && (kl_ti <= kpop_kl_max)
 *   out_w[t]  = mask ? clamp(ratio_ti * max(rspo_floor, rs_ratio[t]), r_lo, r_hi) : 0 */
int kiln_ops_rspo_icepop_mask(kiln_ops_ctx *ctx,
                                const kiln_gpu_buffer *log_pi_f32,    /* [T] */
                                const kiln_gpu_buffer *old_logp_f32,  /* [T] */
                                const kiln_gpu_buffer *rs_ratio_f32,  /* [T] router-shift ratio */
                                kiln_gpu_buffer *out_weight_f32,      /* [T] effective detached IS w */
                                kiln_gpu_buffer *out_keep_u32,        /* [T] 1 if kept, 0 if masked */
                                uint32_t num_tokens,
                                float icepop_lo, float icepop_hi,
                                float kpop_kl_max, float rspo_floor,
                                float clip_lo, float clip_hi);

/* Item #16: Fused SimKO (Simple Pass@K Policy Optimization) asymmetric top-K
 * logit gradient to prevent RLVR probability over-concentration:
 *   - For verified-correct high-entropy tokens (adv > 0 && entropy >= ent_thr):
 *     distributes positive push across top-K plausible probabilities (p_k / sum_topk).
 *   - For verified-incorrect tokens (adv < 0):
 *     amplifies penalty on top-1 probability by neg_top1_mult. */
int kiln_ops_simko_topk_grad(kiln_ops_ctx *ctx,
                               const kiln_gpu_buffer *topk_probs_f32, /* [T, K] softmax probs of top-K */
                               const kiln_gpu_buffer *entropy_f32,    /* [T] token entropy */
                               const kiln_gpu_buffer *adv_f32,        /* [T] signed advantage */
                               kiln_gpu_buffer *out_dlogits_f32,      /* [T, K] dL/d(topk_logits) */
                               uint32_t num_tokens, uint32_t top_k,
                               float entropy_thr, float neg_top1_mult,
                               float scale);

/* Fused Rectangular Multi-Step Householder-r Gated Delta Net (GDN) Fwd + Bwd
 * for NemoChonk / DeltaProduct architectures (d_k <= 128, d_v <= 64, 1 <= r <= 4):
 * avoids 2x v-padding and r-times q/g sequence expansion.
 *
 * Recurrence per (b, h) and token t in [0, T):
 *   S <- exp(clamp(g[b, h, t], -80, 0)) * S           (saved in s_hist if non-NULL)
 *   for u = 0..r-1:
 *     delta = beta[b, h, t, u] * (v[b, h, t, u, :] - S^T @ k[b, h, t, u, :])
 *     S    += k[b, h, t, u, :] @ delta^T
 *   out[b, h, t, :] = S^T @ q[b, h, t, :] */
struct kiln_ops_gdn_hh_fwd_desc {
    const kiln_gpu_buffer *q;           /* [B*H, T, d_k] F32 */
    const kiln_gpu_buffer *k;           /* [B*H, T, r, d_k] F32 */
    const kiln_gpu_buffer *v;           /* [B*H, T, r, d_v] F32 */
    const kiln_gpu_buffer *g;           /* [B*H, T] F32 (log decay <= 0) */
    const kiln_gpu_buffer *beta;        /* [B*H, T, r] F32 */
    const kiln_gpu_buffer *init_state;  /* optional [B*H, d_k, d_v] F32 */
    kiln_gpu_buffer *out;               /* [B*H, T, d_v] F32 */
    kiln_gpu_buffer *final_state;       /* optional [B*H, d_k, d_v] F32 */
    kiln_gpu_buffer *s_hist;            /* optional [B*H, T, d_k, d_v] F32 (post-decay pre-update S) */
    uint32_t batch_heads;
    uint32_t seq_len;
    uint32_t householder_r;             /* 1..4 (NemoChonk = 3) */
    uint32_t d_k;                       /* 1..128 */
    uint32_t d_v;                       /* 1..64 */
};

int kiln_ops_gdn_householder_fwd(kiln_ops_ctx *ctx,
                                   const struct kiln_ops_gdn_hh_fwd_desc *desc);

struct kiln_ops_gdn_hh_bwd_desc {
    const kiln_gpu_buffer *q;             /* [B*H, T, d_k] F32 */
    const kiln_gpu_buffer *k;             /* [B*H, T, r, d_k] F32 */
    const kiln_gpu_buffer *v;             /* [B*H, T, r, d_v] F32 */
    const kiln_gpu_buffer *g;             /* [B*H, T] F32 */
    const kiln_gpu_buffer *beta;          /* [B*H, T, r] F32 */
    const kiln_gpu_buffer *s_hist;        /* [B*H, T, d_k, d_v] F32 from fwd */
    const kiln_gpu_buffer *dout;          /* [B*H, T, d_v] F32 */
    const kiln_gpu_buffer *d_final_state; /* optional [B*H, d_k, d_v] F32 */
    kiln_gpu_buffer *dq;                  /* [B*H, T, d_k] F32 */
    kiln_gpu_buffer *dk;                  /* [B*H, T, r, d_k] F32 */
    kiln_gpu_buffer *dv;                  /* [B*H, T, r, d_v] F32 */
    kiln_gpu_buffer *dg;                  /* [B*H, T] F32 */
    kiln_gpu_buffer *dbeta;               /* [B*H, T, r] F32 */
    kiln_gpu_buffer *d_init_state;        /* optional [B*H, d_k, d_v] F32 */
    uint32_t batch_heads;
    uint32_t seq_len;
    uint32_t householder_r;               /* 1..4 */
    uint32_t d_k;                         /* 1..128 */
    uint32_t d_v;                         /* 1..64 */
};

int kiln_ops_gdn_householder_bwd(kiln_ops_ctx *ctx,
                                   const struct kiln_ops_gdn_hh_bwd_desc *desc);

/* ---- 9. Extreme Compressed KV-Cache Primitives (Module 7) -------------- *
 *  A. TurboQuant / PolarQuant + 1-bit QJL (Google Research, ICLR 2026)     *
 *     Bit-exact with salamander-turboquant-qjl (SplitMix64 signs, FWHT,    *
 *     Gaussian Lloyd-Max 2/3-bit centroids, 1-bit QJL residual sketch,     *
 *     and in-kernel DuoAttention streaming/retrieval head dispatch).       *
 *  B. OSCAR (Together AI, ICLR 2026)                                       *
 *     Offline Spectral Covariance-Aware Orthogonal Rotation (R_K, R_V) +   *
 *     clipped 2-bit INT2 KV packing (36 B/vec @ d=128 = 2.25 bpw, 7.1x) +  *
 *     exact FP16 sink & recent window protection + fused INT2 decode.      *
 *  C. 2KB Token / KVBits (Bicsi, Dec 2026)                                 *
 *     Shared cross-layer INT4 latent code (32-elem blocks = 18 B, e.g.     *
 *     112 blocks = 2,016 B < 2 KB/token across all layers = 64-72x) with   *
 *     cyclic sector sharding + direct code-space attention (folds W_K into *
 *     q_code, accumulates z_code, projects W_V^T once; zero BF16 unpack).  */

static inline uint64_t kiln_kv_splitmix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

static inline uint16_t kiln_kv_f32_to_fp16(float f) {
    uint32_t bits = kiln_opt_f2u(f);
    uint16_t sign = (uint16_t)((bits >> 16) & 0x8000u);
    uint32_t exp  = (bits >> 23) & 0xffu;
    uint32_t mant = bits & 0x007fffffu;
    if (exp == 255u) {
        return mant == 0u ? (uint16_t)(sign | 0x7c00u)
                          : (uint16_t)(sign | 0x7e00u | (uint16_t)(mant >> 13));
    }
    int32_t nexp = (int32_t)exp - 127 + 15;
    if (nexp >= 31) return (uint16_t)(sign | 0x7bffu);
    if (nexp <= 0) {
        if (nexp < -10) return sign;
        uint32_t fm = mant | 0x00800000u;
        uint32_t sh = (uint32_t)(14 - nexp);
        uint32_t half_lsb = 1u << (sh - 1u);
        uint32_t rem = fm & ((1u << sh) - 1u);
        uint32_t res = fm >> sh;
        if (rem > half_lsb || (rem == half_lsb && (res & 1u))) ++res;
        return (uint16_t)(sign | (uint16_t)res);
    }
    uint32_t rm = mant >> 13;
    uint32_t rem = mant & 0x1fffu;
    if (rem > 0x1000u || (rem == 0x1000u && (rm & 1u))) {
        if (++rm == 0x0400u) {
            rm = 0u;
            if (nexp + 1 >= 31) return (uint16_t)(sign | 0x7bffu);
            return (uint16_t)(sign | (uint16_t)((nexp + 1) << 10));
        }
    }
    return (uint16_t)(sign | (uint16_t)(nexp << 10) | (uint16_t)rm);
}

static inline float kiln_kv_fp16_to_f32(uint16_t h) {
    uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
    uint32_t exp  = (h >> 10) & 0x1fu;
    uint32_t mant = h & 0x03ffu;
    uint32_t bits = 0u;
    if (exp == 0u) {
        if (mant == 0u) {
            bits = sign;
        } else {
            int32_t e = -14;
            while ((mant & 0x0400u) == 0u) { mant <<= 1; --e; }
            mant &= 0x03ffu;
            bits = sign | ((uint32_t)(e + 127) << 23) | (mant << 13);
        }
    } else if (exp == 31u) {
        bits = sign | 0x7f800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    return kiln_opt_u2f(bits);
}

static inline size_t kiln_kv_tq_qjl_vec_bytes(uint32_t d, uint32_t bits, bool with_qjl) {
    if ((d != 64u && d != 128u && d != 256u) || (bits != 2u && bits != 3u)) return 0u;
    size_t idx_b  = (bits == 2u) ? (size_t)(d / 4u) : (size_t)((d * 3u) / 8u);
    size_t qjl_b  = with_qjl ? (size_t)(d / 8u) : 0u;
    size_t meta_b = with_qjl ? 4u : 2u;
    return meta_b + idx_b + qjl_b;
}

static inline size_t kiln_kv_oscar_vec_bytes(uint32_t d) {
    if (d == 0u || (d & 3u) != 0u) return 0u;
    return 4u + (size_t)(d / 4u); /* FP16 scale + FP16 zero + packed INT2 */
}

static inline size_t kiln_kv_2kb_token_bytes(uint32_t d_lat) {
    if (d_lat == 0u || (d_lat & 31u) != 0u) return 0u;
    return (size_t)(d_lat / 32u) * 18u; /* 18 B per 32-elem INT4+FP16 block */
}

/* Host reference helpers for offline verification & CPU fallback */
int kiln_kv_tq_qjl_pack_cpu(const float *x, uint32_t d, uint32_t bits, bool with_qjl,
                            uint64_t rot_seed, uint64_t jl_seed, uint8_t *dst);
float kiln_kv_tq_qjl_dot_cpu(const float *q, const uint8_t *packed_k, uint32_t d,
                             uint32_t bits, bool with_qjl,
                             uint64_t rot_seed, uint64_t jl_seed);
int kiln_kv_oscar_pack_cpu(const float *x, const float *rot_mat, uint32_t d,
                           float clip_sigma, uint8_t *dst);
int kiln_kv_oscar_decode_cpu(const float *q, const uint8_t *k_packed,
                             const uint8_t *v_packed, const float *rot_k,
                             const float *rot_v, const uint16_t *k_exact_fp16,
                             const uint16_t *v_exact_fp16, float *out,
                             uint32_t n_head_q, uint32_t n_head_kv,
                             uint32_t n_kv, uint32_t d, float scale,
                             uint32_t n_sink, uint32_t n_recent);
int kiln_kv_2kb_encode_cpu(const float *z_lat, uint32_t d_lat, uint8_t *dst);
int kiln_kv_2kb_decode_cpu(const float *q, const uint8_t *codes_packed,
                           const float *wk_dec, const float *wv_dec,
                           const uint16_t *k_exact_fp16,
                           const uint16_t *v_exact_fp16, float *out,
                           uint32_t n_head_q, uint32_t n_head_kv,
                           uint32_t n_kv, uint32_t d_head, uint32_t d_lat,
                           uint32_t slice_block_off, uint32_t slice_blocks,
                           float scale, uint32_t n_sink, uint32_t n_recent);

/* A. TurboQuant / PolarQuant + 1-bit QJL GPU Ops (CDNA3) */
struct kiln_ops_kv_tq_qjl_pack_desc {
    const kiln_gpu_buffer *src_f32;   /* [n_tokens, n_head_kv, d] F32 */
    kiln_gpu_buffer *dst_packed;      /* [n_head_kv, n_tokens, vec_bytes] U8 */
    uint32_t n_tokens;
    uint32_t n_head_kv;
    uint32_t d;                       /* 64, 128, or 256 */
    uint32_t bits;                    /* 2 or 3 */
    bool with_qjl;
    uint64_t rot_seed;
    uint64_t jl_seed;
};

int kiln_ops_kv_tq_qjl_pack(kiln_ops_ctx *ctx,
                            const struct kiln_ops_kv_tq_qjl_pack_desc *desc);

struct kiln_ops_kv_tq_qjl_decode_desc {
    const kiln_gpu_buffer *q_f32;              /* [n_head_q, d] F32 */
    const kiln_gpu_buffer *k_packed;           /* [n_head_kv, n_kv, k_stride] U8 */
    const kiln_gpu_buffer *v_packed;           /* [n_head_kv, n_kv, v_stride] U8 (or NULL if v_fp16) */
    const kiln_gpu_buffer *v_fp16;             /* optional [n_head_kv, n_kv, d] FP16 */
    const kiln_gpu_buffer *duo_is_streaming;   /* optional [n_head_kv] U8 */
    kiln_gpu_buffer *out_f32;                  /* [n_head_q, d] F32 */
    uint32_t n_head_q;
    uint32_t n_head_kv;
    uint32_t n_kv;
    uint32_t d;                                /* 64, 128, or 256 */
    uint32_t k_bits;                           /* 2 or 3 */
    uint32_t v_bits;                           /* 2 or 3 */
    bool k_with_qjl;
    bool v_with_qjl;
    float scale;
    uint64_t rot_seed;
    uint64_t jl_seed;
    uint32_t duo_sink_len;
    uint32_t duo_window_len;
};

int kiln_ops_kv_tq_qjl_decode(kiln_ops_ctx *ctx,
                              const struct kiln_ops_kv_tq_qjl_decode_desc *desc);

/* B. OSCAR Covariance-Aware Orthogonal Rotation + INT2 KV GPU Ops (CDNA3) */
struct kiln_ops_kv_oscar_pack_desc {
    const kiln_gpu_buffer *src_f32;   /* [n_tokens, n_head_kv, d] F32 */
    const kiln_gpu_buffer *rot_f32;   /* [n_head_kv, d, d] F32 orthogonal matrix */
    kiln_gpu_buffer *dst_packed;      /* [n_head_kv, n_tokens, 4 + d/4] U8 */
    uint32_t n_tokens;
    uint32_t n_head_kv;
    uint32_t d;                       /* 64, 128, or 256 */
    float clip_sigma;                 /* <= 0 uses exact min/max; e.g. 2.15f for Gaussian clip */
};

int kiln_ops_kv_oscar_pack(kiln_ops_ctx *ctx,
                           const struct kiln_ops_kv_oscar_pack_desc *desc);

struct kiln_ops_kv_oscar_decode_desc {
    const kiln_gpu_buffer *q_f32;        /* [n_head_q, d] F32 */
    const kiln_gpu_buffer *k_packed;     /* [n_head_kv, n_kv, 4 + d/4] U8 */
    const kiln_gpu_buffer *v_packed;     /* [n_head_kv, n_kv, 4 + d/4] U8 */
    const kiln_gpu_buffer *rot_k_f32;    /* [n_head_kv, d, d] F32 */
    const kiln_gpu_buffer *rot_v_f32;    /* [n_head_kv, d, d] F32 */
    const kiln_gpu_buffer *k_exact_fp16; /* optional [n_head_kv, n_kv, d] FP16 for sink/recent */
    const kiln_gpu_buffer *v_exact_fp16; /* optional [n_head_kv, n_kv, d] FP16 for sink/recent */
    kiln_gpu_buffer *out_f32;            /* [n_head_q, d] F32 */
    uint32_t n_head_q;
    uint32_t n_head_kv;
    uint32_t n_kv;
    uint32_t d;                          /* 64, 128, or 256 */
    float scale;
    uint32_t n_sink;                     /* exact FP16 sink prefix tokens */
    uint32_t n_recent;                   /* exact FP16 recent tail tokens */
};

int kiln_ops_kv_oscar_decode(kiln_ops_ctx *ctx,
                             const struct kiln_ops_kv_oscar_decode_desc *desc);

/* C. 2KB Token (Shared Cross-Layer INT4 Code-Space Attention) GPU Ops (CDNA3) */
struct kiln_ops_kv_2kb_encode_desc {
    const kiln_gpu_buffer *z_lat_f32;    /* [n_tokens, d_lat] F32 latent projections */
    kiln_gpu_buffer *dst_codes;          /* [n_tokens, (d_lat/32)*18] U8 packed INT4+FP16 */
    uint32_t n_tokens;
    uint32_t d_lat;                      /* multiple of 32 (e.g. 3584 -> 2016 B < 2 KB/tok) */
};

int kiln_ops_kv_2kb_encode(kiln_ops_ctx *ctx,
                           const struct kiln_ops_kv_2kb_encode_desc *desc);

struct kiln_ops_kv_2kb_decode_desc {
    const kiln_gpu_buffer *q_f32;        /* [n_head_q, d_head] F32 */
    const kiln_gpu_buffer *codes_packed; /* [n_kv, (d_lat/32)*18] U8 shared cross-layer codes */
    const kiln_gpu_buffer *wk_dec_f32;   /* [n_head_kv, d_slice, d_head] F32 linear K decoder */
    const kiln_gpu_buffer *wv_dec_f32;   /* [n_head_kv, d_slice, d_head] F32 linear V decoder */
    const kiln_gpu_buffer *k_exact_fp16; /* optional [n_head_kv, n_kv, d_head] FP16 sink/recent */
    const kiln_gpu_buffer *v_exact_fp16; /* optional [n_head_kv, n_kv, d_head] FP16 sink/recent */
    kiln_gpu_buffer *scratch_f32;        /* [n_head_q, 2 * d_slice] F32 (q_code + z_code) */
    kiln_gpu_buffer *out_f32;            /* [n_head_q, d_head] F32 */
    uint32_t n_head_q;
    uint32_t n_head_kv;
    uint32_t n_kv;
    uint32_t d_head;                     /* e.g. 64 or 128 */
    uint32_t d_lat;                      /* total shared latent dim, multiple of 32 */
    uint32_t slice_block_off;            /* cyclic sector start block for this layer */
    uint32_t slice_blocks;               /* blocks read by this layer (d_slice = slice_blocks * 32) */
    float scale;
    uint32_t n_sink;
    uint32_t n_recent;
};

int kiln_ops_kv_2kb_decode(kiln_ops_ctx *ctx,
                           const struct kiln_ops_kv_2kb_decode_desc *desc);

#ifdef __cplusplus
}
#endif
#endif
