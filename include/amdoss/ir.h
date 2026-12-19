/* SPDX-License-Identifier: MIT */
/* Cleanroom typed SSA IR and multi-target kernel compiler (GFX11 GPU & AIE2P NPU).
 * Pure C11 with zero external runtime dependencies (no LLVM, ROCm, XRT, or MLIR-AIE). */
#ifndef AMDOSS_IR_H
#define AMDOSS_IR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct amdoss_ir_module amdoss_ir_module;
typedef struct amdoss_ir_kernel amdoss_ir_kernel;

/* 1-based SSA value handle; 0 denotes invalid / void. */
typedef uint32_t amdoss_ir_val;

enum amdoss_ir_type {
    AMDOSS_IR_VOID = 0,
    AMDOSS_IR_BOOL = 1,
    AMDOSS_IR_I32 = 2,
    AMDOSS_IR_U32 = 3,
    AMDOSS_IR_I64 = 4,
    AMDOSS_IR_U64 = 5,
    AMDOSS_IR_F16 = 6,
    AMDOSS_IR_BF16 = 7,
    AMDOSS_IR_F32 = 8,
    AMDOSS_IR_PTR_GLOBAL = 9,
    AMDOSS_IR_PTR_SHARED = 10,
    AMDOSS_IR_F32X8 = 11,   /* wave32 WMMA 8-VGPR fp32 accumulator fragment */
    AMDOSS_IR_F16X16 = 12,  /* wave32 WMMA 8-VGPR packed 16xfp16/bf16 A/B fragment */
    AMDOSS_IR_U8 = 13,
    AMDOSS_IR_I8 = 14,
    AMDOSS_IR_F32X4 = 15,   /* 128-bit 4-VGPR fp32 vector */
    AMDOSS_IR_U32X4 = 16    /* 128-bit 4-VGPR u32/packed vector */
};

enum amdoss_ir_scope {
    AMDOSS_IR_UNIFORM = 0,  /* scalar across wave (SGPR on GFX11) */
    AMDOSS_IR_LANE = 1      /* per-lane varying (VGPR on GFX11) */
};

enum amdoss_ir_builtin {
    AMDOSS_IR_BUILTIN_WORKGROUP_ID_X = 0,
    AMDOSS_IR_BUILTIN_WORKGROUP_ID_Y = 1,
    AMDOSS_IR_BUILTIN_WORKGROUP_ID_Z = 2,
    AMDOSS_IR_BUILTIN_LANE_ID_X = 3,
    AMDOSS_IR_BUILTIN_LANE_ID_Y = 4,
    AMDOSS_IR_BUILTIN_LANE_ID_Z = 5,
    AMDOSS_IR_BUILTIN_WORKGROUP_SIZE_X = 6,
    AMDOSS_IR_BUILTIN_WORKGROUP_SIZE_Y = 7,
    AMDOSS_IR_BUILTIN_WORKGROUP_SIZE_Z = 8
};

enum amdoss_ir_op {
    AMDOSS_IR_OP_NOP = 0,
    AMDOSS_IR_OP_PARAM,
    AMDOSS_IR_OP_CONST_I32,
    AMDOSS_IR_OP_CONST_U32,
    AMDOSS_IR_OP_CONST_U64,
    AMDOSS_IR_OP_CONST_F32,
    AMDOSS_IR_OP_BUILTIN,
    AMDOSS_IR_OP_CAST,

    /* Unary */
    AMDOSS_IR_OP_NEG,
    AMDOSS_IR_OP_ABS,
    AMDOSS_IR_OP_NOT,
    AMDOSS_IR_OP_SQRT,
    AMDOSS_IR_OP_RSQ,
    AMDOSS_IR_OP_EXP2,
    AMDOSS_IR_OP_LOG2,
    AMDOSS_IR_OP_RCP,

    /* Binary arithmetic & bitwise */
    AMDOSS_IR_OP_ADD,
    AMDOSS_IR_OP_SUB,
    AMDOSS_IR_OP_MUL,
    AMDOSS_IR_OP_DIV_F32,
    AMDOSS_IR_OP_MIN,
    AMDOSS_IR_OP_MAX,
    AMDOSS_IR_OP_AND,
    AMDOSS_IR_OP_OR,
    AMDOSS_IR_OP_XOR,
    AMDOSS_IR_OP_SHL,
    AMDOSS_IR_OP_SHR,

    /* Ternary */
    AMDOSS_IR_OP_FMA,
    AMDOSS_IR_OP_SELECT,

    /* Comparisons (result is AMDOSS_IR_BOOL) */
    AMDOSS_IR_OP_CMP_EQ,
    AMDOSS_IR_OP_CMP_NE,
    AMDOSS_IR_OP_CMP_LT,
    AMDOSS_IR_OP_CMP_LE,
    AMDOSS_IR_OP_CMP_GT,
    AMDOSS_IR_OP_CMP_GE,

    /* Memory & synchronization */
    AMDOSS_IR_OP_LOAD_GLOBAL,     /* ptr, elem_idx -> elem_ty */
    AMDOSS_IR_OP_STORE_GLOBAL,    /* ptr, elem_idx, val */
    AMDOSS_IR_OP_LOAD_GLOBAL_V4,  /* ptr, elem_idx -> f32x4 / u32x4 (128-bit) */
    AMDOSS_IR_OP_STORE_GLOBAL_V4, /* ptr, elem_idx, val (f32x4 / u32x4) */
    AMDOSS_IR_OP_LOAD_SHARED,     /* shared_id, elem_idx -> elem_ty */
    AMDOSS_IR_OP_STORE_SHARED,    /* shared_id, elem_idx, val */
    AMDOSS_IR_OP_LOAD_SHARED_V4,  /* shared_id, elem_idx -> f32x4 / u32x4 (128-bit) */
    AMDOSS_IR_OP_STORE_SHARED_V4, /* shared_id, elem_idx, val (f32x4 / u32x4) */
    AMDOSS_IR_OP_VEC4_MAKE,       /* a, b, c, d -> f32x4 / u32x4 */
    AMDOSS_IR_OP_VEC4_EXTRACT,    /* vec4, imm_idx (0..3) -> f32 / u32 */
    AMDOSS_IR_OP_ATOMIC_ADD_U32,  /* ptr, elem_idx, val -> old u32 */
    AMDOSS_IR_OP_BARRIER,

    /* Wave, dot-product & matrix intrinsics */
    AMDOSS_IR_OP_WAVE_SHUFFLE,          /* val, src_lane -> f32/u32 */
    AMDOSS_IR_OP_WAVE_REDUCE_SUM,       /* f32 -> f32 */
    AMDOSS_IR_OP_WAVE_REDUCE_MAX,       /* f32 -> f32 */
    AMDOSS_IR_OP_DOT2_F32_F16,          /* a(u32), b(u32), c(f32) -> f32 */
    AMDOSS_IR_OP_DOT2_F32_BF16,         /* a(u32), b(u32), c(f32) -> f32 */
    AMDOSS_IR_OP_DOT4_I32_I8,           /* a(u32), b(u32), c(i32) -> i32 (signed) */
    AMDOSS_IR_OP_DOT4_U32_U8,           /* a(u32), b(u32), c(u32) -> u32 */
    AMDOSS_IR_OP_FRAG_ZERO_F32X8,       /* -> f32x8 (all zeros) */
    AMDOSS_IR_OP_FRAG_SPLAT_F16X16,     /* f32 scalar -> f16x16 fragment filled with f16(x) */
    AMDOSS_IR_OP_FRAG_SPLAT_BF16X16,    /* f32 scalar -> f16x16 fragment filled with bf16(x) */
    AMDOSS_IR_OP_FRAG_LOAD_F16X16,      /* ptr, base_elem_idx, stride_elems -> f16x16 */
    AMDOSS_IR_OP_FRAG_LOAD_SHARED_F16X16, /* shared_id, base_elem_idx, stride_elems -> f16x16 */
    AMDOSS_IR_OP_FRAG_STORE_F32X8,      /* ptr, base_elem_idx, stride_elems, frag(f32x8) */
    AMDOSS_IR_OP_FRAG_EXTRACT_F32,      /* f32x8, imm_idx (0..7) -> f32 */
    AMDOSS_IR_OP_WMMA_F32_16X16X16,     /* a(f16x16), b(f16x16), c(f32x8) -> f32x8 (f16) */
    AMDOSS_IR_OP_WMMA_F32_16X16X16_BF16, /* a(f16x16), b(f16x16), c(f32x8) -> f32x8 (bf16) */

    /* Mutable register slots (structured local variables & loop accumulators) */
    AMDOSS_IR_OP_SLOT_ALLOC,
    AMDOSS_IR_OP_SLOT_LOAD,
    AMDOSS_IR_OP_SLOT_STORE,

    /* Structured control flow */
    AMDOSS_IR_OP_IF_BEGIN,        /* cond (BOOL) */
    AMDOSS_IR_OP_IF_ELSE,
    AMDOSS_IR_OP_IF_END,
    AMDOSS_IR_OP_LOOP_BEGIN,
    AMDOSS_IR_OP_LOOP_COND,       /* cond (BOOL); lanes where cond==0 break */
    AMDOSS_IR_OP_LOOP_BREAK,
    AMDOSS_IR_OP_LOOP_CONTINUE,
    AMDOSS_IR_OP_LOOP_STEP,
    AMDOSS_IR_OP_LOOP_END,

    /* NPU high-level tile operation (for AIE2P matvec/elementwise lowering) */
    AMDOSS_IR_OP_NPU_MATVEC_BF16  /* w_param, x_param, y_param, rows, cols */
};

struct amdoss_ir_diag {
    unsigned line;
    unsigned col;
    char message[160];
};

/* GFX11 static hazard check finding. */
enum amdoss_gfx11_hazard_kind {
    AMDOSS_GFX11_HAZARD_VMCNT = 1,
    AMDOSS_GFX11_HAZARD_LGKMCNT = 2,
    AMDOSS_GFX11_HAZARD_VSCNT = 3,
    AMDOSS_GFX11_HAZARD_DEPCTR = 4,
    AMDOSS_GFX11_HAZARD_WMMA_OVERLAP = 5,
    AMDOSS_GFX11_HAZARD_REG_BOUNDS = 6
};

struct amdoss_gfx11_hazard {
    enum amdoss_gfx11_hazard_kind kind;
    unsigned line;
    char reg[24];
    char message[128];
};

/* GFX9 / CDNA3 (gfx942) static hazard check finding. */
enum amdoss_gfx9_hazard_kind {
    AMDOSS_GFX9_HAZARD_VMCNT = 1,
    AMDOSS_GFX9_HAZARD_LGKMCNT = 2,
    AMDOSS_GFX9_HAZARD_STORE_BARRIER = 3,
    AMDOSS_GFX9_HAZARD_VALU_SGPR_WAIT = 4,
    AMDOSS_GFX9_HAZARD_MFMA_WAIT = 5,
    AMDOSS_GFX9_HAZARD_REG_BOUNDS = 6,
    AMDOSS_GFX9_HAZARD_DLOP_WAIT = 7,
    AMDOSS_GFX9_HAZARD_TRANS_WAIT = 8
};

struct amdoss_gfx9_hazard {
    enum amdoss_gfx9_hazard_kind kind;
    unsigned line;
    char reg[24];
    char message[128];
};

/* Output bundle for AIE2P compilation (caller releases via amdoss_ir_aie2p_output_free). */
struct amdoss_ir_aie2p_output {
    uint8_t *pdi;
    size_t pdi_size;
    uint8_t *insts;
    size_t insts_size;
    char *placed_mlir;
    char *core_asm;
    uint32_t bundle_count;
    uint32_t packed_bundles;
    uint32_t columns;
};

/* ---- Module & Kernel Lifecycle ---- */

amdoss_ir_module *amdoss_ir_module_create(void);
void amdoss_ir_module_destroy(amdoss_ir_module *mod);

amdoss_ir_kernel *amdoss_ir_kernel_create(amdoss_ir_module *mod, const char *name,
                                          uint32_t wg_x, uint32_t wg_y, uint32_t wg_z);
uint32_t amdoss_ir_module_kernel_count(const amdoss_ir_module *mod);
amdoss_ir_kernel *amdoss_ir_module_kernel(const amdoss_ir_module *mod, uint32_t index);
const char *amdoss_ir_kernel_name(const amdoss_ir_kernel *k);

/* Declare kernel parameters. For pointers, elem_type is the pointee scalar type
 * (I32/U32/F16/BF16/F32) and is_const marks read-only inputs. */
amdoss_ir_val amdoss_ir_add_param(amdoss_ir_kernel *k, const char *name,
                                  enum amdoss_ir_type type,
                                  enum amdoss_ir_type elem_type,
                                  int is_const);

/* Attach static buffer & tile shape metadata to a pointer parameter (required for AIE2P). */
int amdoss_ir_param_set_shape(amdoss_ir_kernel *k, amdoss_ir_val param,
                              uint32_t buf_elems, uint32_t tile_elems,
                              uint32_t fifo_depth);

/* Set AIE2P NPU column count for data-parallel placement (1, 2, 4, or 8; default 1). */
int amdoss_ir_kernel_set_npu_columns(amdoss_ir_kernel *k, uint32_t cols);

/* Declare static shared (LDS) memory array; returns shared_id (>=0) or negative errno. */
int amdoss_ir_add_shared(amdoss_ir_kernel *k, const char *name,
                         enum amdoss_ir_type elem_type, uint32_t count);

/* ---- IR Builder ---- */

amdoss_ir_val amdoss_ir_const_i32(amdoss_ir_kernel *k, int32_t v);
amdoss_ir_val amdoss_ir_const_u32(amdoss_ir_kernel *k, uint32_t v);
amdoss_ir_val amdoss_ir_const_u64(amdoss_ir_kernel *k, uint64_t v);
amdoss_ir_val amdoss_ir_const_f32(amdoss_ir_kernel *k, float v);
amdoss_ir_val amdoss_ir_builtin(amdoss_ir_kernel *k, enum amdoss_ir_builtin b);
amdoss_ir_val amdoss_ir_cast(amdoss_ir_kernel *k, amdoss_ir_val src,
                             enum amdoss_ir_type dst_type);
amdoss_ir_val amdoss_ir_unary(amdoss_ir_kernel *k, enum amdoss_ir_op op,
                              amdoss_ir_val a);
amdoss_ir_val amdoss_ir_binary(amdoss_ir_kernel *k, enum amdoss_ir_op op,
                               amdoss_ir_val a, amdoss_ir_val b);
amdoss_ir_val amdoss_ir_ternary(amdoss_ir_kernel *k, enum amdoss_ir_op op,
                                amdoss_ir_val a, amdoss_ir_val b, amdoss_ir_val c);

amdoss_ir_val amdoss_ir_load_global(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                                    amdoss_ir_val elem_idx);
int amdoss_ir_store_global(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                           amdoss_ir_val elem_idx, amdoss_ir_val val);
/* Vectorized 128-bit (16-byte) loads and stores. Returns AMDOSS_IR_F32X4 for f32
 * pointers/shared arrays and AMDOSS_IR_U32X4 (four packed 32-bit dwords, e.g. for
 * dot4/dot2 inputs) for all integer and 16-bit floating-point element types.
 * Callers must ensure the byte offset (elem_idx * elem_bytes) is 16-byte aligned
 * for shared ds_load_b128/ds_store_b128 and frag_load_shared_f16x16 accesses. */
amdoss_ir_val amdoss_ir_load_global_v4(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                                       amdoss_ir_val elem_idx);
int amdoss_ir_store_global_v4(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                              amdoss_ir_val elem_idx, amdoss_ir_val val);
amdoss_ir_val amdoss_ir_load_shared(amdoss_ir_kernel *k, int shared_id,
                                    amdoss_ir_val elem_idx);
int amdoss_ir_store_shared(amdoss_ir_kernel *k, int shared_id,
                           amdoss_ir_val elem_idx, amdoss_ir_val val);
amdoss_ir_val amdoss_ir_load_shared_v4(amdoss_ir_kernel *k, int shared_id,
                                       amdoss_ir_val elem_idx);
int amdoss_ir_store_shared_v4(amdoss_ir_kernel *k, int shared_id,
                              amdoss_ir_val elem_idx, amdoss_ir_val val);
amdoss_ir_val amdoss_ir_vec4_make(amdoss_ir_kernel *k, amdoss_ir_val a,
                                  amdoss_ir_val b, amdoss_ir_val c, amdoss_ir_val d);
amdoss_ir_val amdoss_ir_vec4_extract(amdoss_ir_kernel *k, amdoss_ir_val vec4,
                                     uint32_t index);
amdoss_ir_val amdoss_ir_atomic_add_u32(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                                       amdoss_ir_val elem_idx, amdoss_ir_val val);
int amdoss_ir_barrier(amdoss_ir_kernel *k);

amdoss_ir_val amdoss_ir_wave_shuffle(amdoss_ir_kernel *k, amdoss_ir_val val,
                                     amdoss_ir_val src_lane);
amdoss_ir_val amdoss_ir_wave_reduce(amdoss_ir_kernel *k, enum amdoss_ir_op op,
                                    amdoss_ir_val val);

amdoss_ir_val amdoss_ir_dot(amdoss_ir_kernel *k, enum amdoss_ir_op op,
                            amdoss_ir_val a, amdoss_ir_val b, amdoss_ir_val c);

amdoss_ir_val amdoss_ir_frag_zero_f32x8(amdoss_ir_kernel *k);
amdoss_ir_val amdoss_ir_frag_splat_f16x16(amdoss_ir_kernel *k, amdoss_ir_val f32_val);
amdoss_ir_val amdoss_ir_frag_splat_bf16x16(amdoss_ir_kernel *k, amdoss_ir_val f32_val);
amdoss_ir_val amdoss_ir_frag_load_f16x16(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                                         amdoss_ir_val base_elem_idx,
                                         amdoss_ir_val stride_elems);
amdoss_ir_val amdoss_ir_frag_load_shared_f16x16(amdoss_ir_kernel *k, int shared_id,
                                                amdoss_ir_val base_elem_idx,
                                                amdoss_ir_val stride_elems);
int amdoss_ir_frag_store_f32x8(amdoss_ir_kernel *k, amdoss_ir_val ptr,
                               amdoss_ir_val base_elem_idx,
                               amdoss_ir_val stride_elems,
                               amdoss_ir_val frag);
amdoss_ir_val amdoss_ir_frag_extract_f32(amdoss_ir_kernel *k, amdoss_ir_val frag,
                                         uint32_t index);
amdoss_ir_val amdoss_ir_wmma_f32_16x16x16(amdoss_ir_kernel *k, amdoss_ir_val a,
                                          amdoss_ir_val b, amdoss_ir_val c);
amdoss_ir_val amdoss_ir_wmma_f32_16x16x16_bf16(amdoss_ir_kernel *k, amdoss_ir_val a,
                                               amdoss_ir_val b, amdoss_ir_val c);

amdoss_ir_val amdoss_ir_slot_alloc(amdoss_ir_kernel *k, enum amdoss_ir_type type,
                                   enum amdoss_ir_scope scope, amdoss_ir_val init);
amdoss_ir_val amdoss_ir_slot_load(amdoss_ir_kernel *k, amdoss_ir_val slot);
int amdoss_ir_slot_store(amdoss_ir_kernel *k, amdoss_ir_val slot, amdoss_ir_val val);

int amdoss_ir_if_begin(amdoss_ir_kernel *k, amdoss_ir_val cond);
int amdoss_ir_if_else(amdoss_ir_kernel *k);
int amdoss_ir_if_end(amdoss_ir_kernel *k);
int amdoss_ir_loop_begin(amdoss_ir_kernel *k);
int amdoss_ir_loop_cond(amdoss_ir_kernel *k, amdoss_ir_val cond);
int amdoss_ir_loop_break(amdoss_ir_kernel *k);
int amdoss_ir_loop_continue(amdoss_ir_kernel *k);
int amdoss_ir_loop_step(amdoss_ir_kernel *k);
int amdoss_ir_loop_end(amdoss_ir_kernel *k);

int amdoss_ir_npu_matvec_bf16(amdoss_ir_kernel *k, amdoss_ir_val w_param,
                              amdoss_ir_val x_param, amdoss_ir_val y_param,
                              uint32_t rows, uint32_t cols);

/* ---- Verification, Optimization, Dumping ---- */

int amdoss_ir_verify(const amdoss_ir_module *mod, struct amdoss_ir_diag *diag);
int amdoss_ir_optimize(amdoss_ir_module *mod);
int amdoss_ir_dump(const amdoss_ir_module *mod, char **out_text);

/* ---- Layer 2: Cleanroom DSL Parser ---- */

int amdoss_ir_parse_source(const char *source, amdoss_ir_module **out_mod,
                           struct amdoss_ir_diag *diag);

/* ---- Layer 1: GFX11 Backend & Static Hazard Checker ---- */

int amdoss_gfx11_check_hazards(const char *asm_source,
                               struct amdoss_gfx11_hazard *out_hazards,
                               size_t max_hazards, size_t *out_count);

int amdoss_ir_emit_gfx11_asm(const amdoss_ir_module *mod, const char *target,
                             char **out_asm, struct amdoss_ir_diag *diag);

int amdoss_ir_compile_gfx11(const amdoss_ir_module *mod, const char *target,
                            unsigned char **out_co, size_t *out_co_size,
                            char **out_asm, struct amdoss_ir_diag *diag);

int amdoss_ir_compile_source_gfx11(const char *source, const char *target,
                                   unsigned char **out_co, size_t *out_co_size,
                                   char **out_asm, struct amdoss_ir_diag *diag);

/* ---- Layer 1 (CDNA3 / Instinct): GFX942 Wave64 Backend & Hazard Checker ---- */

int amdoss_gfx9_check_hazards(const char *asm_source,
                              struct amdoss_gfx9_hazard *out_hazards,
                              size_t max_hazards, size_t *out_count);

int amdoss_ir_emit_gfx9_asm(const amdoss_ir_module *mod, const char *target,
                            char **out_asm, struct amdoss_ir_diag *diag);

int amdoss_ir_compile_gfx9(const amdoss_ir_module *mod, const char *target,
                           unsigned char **out_co, size_t *out_co_size,
                           char **out_asm, struct amdoss_ir_diag *diag);

int amdoss_ir_compile_source_gfx9(const char *source, const char *target,
                                  unsigned char **out_co, size_t *out_co_size,
                                  char **out_asm, struct amdoss_ir_diag *diag);

/* Unified GPU target dispatch: routes gfx908/gfx90a/gfx942/gfx950 to the
 * wave64 CDNA backend and gfx11* targets to the wave32 RDNA3 backend. */
int amdoss_ir_emit_gpu_asm(const amdoss_ir_module *mod, const char *target,
                           char **out_asm, struct amdoss_ir_diag *diag);

int amdoss_ir_compile_gpu(const amdoss_ir_module *mod, const char *target,
                          unsigned char **out_co, size_t *out_co_size,
                          char **out_asm, struct amdoss_ir_diag *diag);

int amdoss_ir_compile_source_gpu(const char *source, const char *target,
                                 unsigned char **out_co, size_t *out_co_size,
                                 char **out_asm, struct amdoss_ir_diag *diag);

/* ---- Layer 3: AIE2P NPU Backend ---- */

int amdoss_ir_compile_aie2p(const amdoss_ir_module *mod,
                            struct amdoss_ir_aie2p_output *out,
                            struct amdoss_ir_diag *diag);

int amdoss_ir_compile_source_aie2p(const char *source,
                                   struct amdoss_ir_aie2p_output *out,
                                   struct amdoss_ir_diag *diag);

/* ---- Explicit Memory Free Helpers (safe across FFI / Python ctypes) ---- */

void amdoss_ir_free(void *ptr);
void amdoss_ir_aie2p_output_free(struct amdoss_ir_aie2p_output *out);

#ifdef __cplusplus
}
#endif
#endif
