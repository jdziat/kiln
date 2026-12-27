/* SPDX-License-Identifier: MIT */
/* Internal shared definitions for libkiln_ops modules. */
#ifndef KILN_OPS_INTERNAL_H
#define KILN_OPS_INTERNAL_H

#include <kiln/codeobj.h>
#include <kiln/gpu.h>
#include <kiln/ir.h>
#include <kiln/ops.h>

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

enum kiln_ops_kid {
    /* Module 1: GEMM, 2:4 Sparse FP8, Grouped MoE + LoRA (src/ops_gemm.c) */
    OPS_KID_GEMM_BF16_GEN = 0,
    OPS_KID_GEMM_BF16_MFMA,
    OPS_KID_GEMM_FP8_GEN,
    OPS_KID_GEMM_FP8_FAST,
    OPS_KID_GEMM_FP8_FAST_BS,
    OPS_KID_GEMM_FP8_FAST_F32,
    OPS_KID_PRUNE_2TO4_FP8,
    OPS_KID_GEMM_SPARSE_FP8_GEN,
    OPS_KID_GEMM_SPARSE_FP8_FAST,
    OPS_KID_GEMM_SPARSE_FP8_FAST_BS,
    OPS_KID_GEMM_SPARSE_FP8_FAST_F32,
    OPS_KID_MOE_PLAN_HIST,
    OPS_KID_MOE_PLAN_SCAN,
    OPS_KID_MOE_PLAN_SCATTER,
    OPS_KID_MOE_GROUPED_GEMM,
    OPS_KID_MOE_COMBINE_FWD,
    OPS_KID_MOE_COMBINE_BWD,
    OPS_KID_MOE_BWD_DX,
    OPS_KID_MOE_BWD_DW,
    OPS_KID_MOE_BWD_DLORA,

    /* Module 2: Cut-Cross-Entropy + Top-K JSD/KL + Rho-1 (src/ops_loss.c) */
    OPS_KID_CCE_LSE,
    OPS_KID_CCE_DHIDDEN,
    OPS_KID_CCE_DWEIGHT,
    OPS_KID_CE_BF16_FB,
    OPS_KID_RHO1_MASK,

    /* Module 3: FlashAttention, RMSNorm, RoPE, Activations, MoD (src/ops_attn_norm.c) */
    OPS_KID_FLASH_ATTN_FWD,
    OPS_KID_FLASH_ATTN_BWD_D,
    OPS_KID_FLASH_ATTN_BWD_DQ,
    OPS_KID_FLASH_ATTN_BWD_DKV,
    OPS_KID_RMSNORM_FWD,
    OPS_KID_RMSNORM_BWD_DX,
    OPS_KID_RMSNORM_BWD_DW,
    OPS_KID_ROPE_FB,
    OPS_KID_SWIGLU_FWD,
    OPS_KID_SWIGLU_BWD,
    OPS_KID_RELU2_FWD,
    OPS_KID_RELU2_BWD,
    OPS_KID_MOD_COMPACT,
    OPS_KID_MOD_SCATTER_ADD,
    OPS_KID_EMBEDDING_FWD,
    OPS_KID_EMBEDDING_BWD,
    OPS_KID_ELEM_ADD,
    OPS_KID_ELEM_CAST,
    OPS_KID_GRAD_NORM_SQ,
    OPS_KID_ELEM_SCALE,
    OPS_KID_TRANSPOSE_BSHD,

    /* Module 4: Quantized & Polar Express Optimizers (src/ops_opt.c) */
    OPS_KID_OPT_ADAMW,
    OPS_KID_OPT_ADAMW8BIT,
    OPS_KID_OPT_ADAMW4BIT,
    OPS_KID_OPT_LION_Q,
    OPS_KID_OPT_MUON_MOM,
    OPS_KID_OPT_MAT_GEMM_F32,
    OPS_KID_OPT_MAT_GEMM_F32_MFMA,
    OPS_KID_OPT_GRAM_POLY,
    OPS_KID_OPT_MUON_APPLY,
    OPS_KID_OPT_DION3_NORM,

    /* Module 5: QAT (FHT/QuEST/GSQ) & RLVR (Repack/CISPO/Decode) (src/ops_qat_rlvr.c) */
    OPS_KID_HADAMARD_FHT,
    OPS_KID_QUEST_GSQ_FWD,
    OPS_KID_QUEST_GSQ_BWD,
    OPS_KID_REPACK_BF16_Q4,
    OPS_KID_REPACK_BF16_FP8,
    OPS_KID_CISPO_LSE,
    OPS_KID_CISPO_DHIDDEN,
    OPS_KID_DECODE_Q4_GEMV,
    OPS_KID_DECODE_FFN_Q4,
    OPS_KID_DECODE_GQA_S1,
    OPS_KID_DECODE_GQA_S2,

    /* Module 6: Phase 3 Advanced MoE RLVR, GSQ Codebook, & Native MXFP4 (src/ops_v3_advanced.c) */
    OPS_KID_V3_GSPO_SEQ_LOSS,
    OPS_KID_V3_TILED_VOCAB_BWD,
    OPS_KID_V3_HESSIAN_ACCUM,
    OPS_KID_V3_GSQ_CODEBOOK_FWD,
    OPS_KID_V3_GSQ_CODEBOOK_BWD,
    OPS_KID_V3_REPACK_MXFP4,
    OPS_KID_V3_MXFP4_MOE_GEMM,
    /* Bundle 2 extensions (Items 11, 12, 14, 16) */
    OPS_KID_V3_SMOOTH_UP_DOWN,
    OPS_KID_V3_LDLQ_COL_UPDATE,
    OPS_KID_V3_RSPO_ICEPOP_MASK,
    OPS_KID_V3_SIMKO_TOPK_GRAD,
    OPS_KID_V3_GDN_HH_FWD,
    OPS_KID_V3_GDN_HH_BWD,

    /* Module 7: Extreme Compressed KV-Cache Kernels (src/ops_kv_compress.c) */
    OPS_KID_KV_TQ_QJL_PACK,
    OPS_KID_KV_TQ_QJL_DECODE,
    OPS_KID_KV_OSCAR_PACK,
    OPS_KID_KV_OSCAR_DECODE,
    OPS_KID_KV_2KB_ENCODE,
    OPS_KID_KV_2KB_DECODE,

    OPS_KID_COUNT
};

/* NVIDIA Blackwell high-performance specialized kernel IDs (kept separate
 * from OPS_KID_COUNT so AMD CDNA3 kernel registry stays untouched). */
enum kiln_nv_fast_kid {
    NV_FAST_BF16_128x128 = 0,
    NV_FAST_BF16_64x128,
    NV_FAST_BF16_128x128_SK,
    NV_FAST_BF16_SMALL_M,
    NV_FAST_FP8_128x128,
    NV_FAST_FP8_64x128,
    NV_FAST_FP8_128x128_SK,
    NV_FAST_FP8_SMALL_M,
    NV_FAST_SPLITK_REDUCE,
    NV_FAST_FA_FWD_MMA_D128,
    NV_FAST_DECODE_GQA_GRP_S1,
    NV_FAST_DECODE_GQA_GRP_S2,
    NV_FAST_DECODE_GQA_BATCH_S1,
    NV_FAST_DECODE_GQA_BATCH_S2,
    NV_FAST_RMSNORM_BF16,
    NV_FAST_SWIGLU_BF16,
    NV_FAST_FUSED_FFN_BF16_SMALL_M,
    NV_FAST_FUSED_FFN_BF16_MMA,
    NV_FAST_MOE_BF16_MMA,
    NV_FAST_MOE_BF16_MMA_M64,
    NV_FAST_MOE_MXFP4_MMA,
    NV_FAST_MOE_MXFP4_BF16_MMA,
    NV_FAST_KID_COUNT
};

struct kiln_ops_ctx {
    kiln_gpu *gpu;
    uint32_t nv_sm_count;
    kiln_gpu_buffer *nv_splitk_buf;
    uint64_t nv_splitk_cap;
    kiln_gpu_code_object *cache[OPS_KID_COUNT];
    kiln_gpu_code_object *nv_fast_cache[NV_FAST_KID_COUNT];
};

/* Dynamic assembly string builder with clean OOM tracking. */
struct ops_sb {
    char *buf;
    size_t len;
    size_t cap;
    int err;
};

void ops_sb_add(struct ops_sb *s, const char *fmt, ...);
void ops_sb_puts(struct ops_sb *s, const char *str);
void ops_sb_free(struct ops_sb *s);

/* Per-module kernel source generators. Return either a static string literal
 * (*owned_out = NULL) or a malloc'd string (*owned_out = ptr). Return NULL
 * if kid does not belong to that module. */
const char *ops_gemm_kernel_src(enum kiln_ops_kid kid, char **owned_out);
const char *ops_loss_kernel_src(enum kiln_ops_kid kid, char **owned_out);
const char *ops_attn_norm_kernel_src(enum kiln_ops_kid kid, char **owned_out);
const char *ops_opt_kernel_src(enum kiln_ops_kid kid, char **owned_out);
const char *ops_qat_rlvr_kernel_src(enum kiln_ops_kid kid, char **owned_out);
const char *ops_v3_advanced_kernel_src(enum kiln_ops_kid kid, char **owned_out);
const char *ops_kv_compress_kernel_src(enum kiln_ops_kid kid, char **owned_out);

/* Resolve, lazily compile + hazard-check + cache a kernel code object. */
int ops_get_co(kiln_ops_ctx *ctx, enum kiln_ops_kid kid,
               kiln_gpu_code_object **out_co);

/* Launch helper through kiln_gpu_launch_kernel_async (PM4_IB graph-safe!). */
int ops_launch(kiln_ops_ctx *ctx, enum kiln_ops_kid kid,
               uint32_t wg_x, uint32_t wg_y, uint32_t wg_z,
               uint32_t grid_x, uint32_t grid_y, uint32_t grid_z,
               const void *kernarg, int barrier);

/* Launch NVIDIA Blackwell specialized fast-path kernel. */
int ops_launch_nv_fast(kiln_ops_ctx *ctx, enum kiln_nv_fast_kid fkid,
                       uint32_t wg_x, uint32_t wg_y, uint32_t wg_z,
                       uint32_t grid_x, uint32_t grid_y, uint32_t grid_z,
                       const void *kernarg, int barrier);

/* Common assembly helper: emit wave64 DPP sum reduction on VGPR vreg, leaving
 * full-wave sum in all lanes (uses s_tmp as scratch SGPR). */
void ops_emit_wave64_sum_f32(struct ops_sb *s, int vreg, int s_tmp);
/* Common assembly helper: emit wave64 DPP max reduction on VGPR vreg, leaving
 * full-wave max in all lanes (uses s_tmp as scratch SGPR). */
void ops_emit_wave64_max_f32(struct ops_sb *s, int vreg, int s_tmp);

/* Common assembly helper: emit exact 64-bit SplitMix64 counter RNG
 * matching kiln_opt_sr_rand(seed, salt, step, stream, idx) bit-for-bit!
 * Inputs:
 *   s_klo, s_khi : precomputed 64-bit mix64(k) in scalar pair (computed on host!)
 *   v_idx_lo, v_idx_hi : 64-bit global element index (elem_offset + i)
 * Outputs:
 *   v_out : 32-bit random word (upper 32 bits of mix64(k_mixed + idx * GOLDEN))
 * Scratch VGPRs: v_t0..v_t5 (6 VGPRs, distinct from inputs/output). */
void ops_emit_splitmix64_u32(struct ops_sb *s, int s_klo, int s_khi,
                             int v_idx_lo, int v_idx_hi, int v_out,
                             int v_t0, int v_t1, int v_t2, int v_t3, int v_t4, int v_t5);

#endif
