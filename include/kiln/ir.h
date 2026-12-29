/* SPDX-License-Identifier: MIT */
/* Cleanroom typed SSA IR and multi-target kernel compiler (GFX11 GPU & AIE2P NPU).
 * Pure C11 with zero external runtime dependencies (no LLVM, ROCm, XRT, or MLIR-AIE). */
#ifndef KILN_IR_H
#define KILN_IR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct kiln_ir_module kiln_ir_module;
typedef struct kiln_ir_kernel kiln_ir_kernel;

/* 1-based SSA value handle; 0 denotes invalid / void. */
typedef uint32_t kiln_ir_val;

enum kiln_ir_type {
    KILN_IR_VOID = 0,
    KILN_IR_BOOL = 1,
    KILN_IR_I32 = 2,
    KILN_IR_U32 = 3,
    KILN_IR_I64 = 4,
    KILN_IR_U64 = 5,
    KILN_IR_F16 = 6,
    KILN_IR_BF16 = 7,
    KILN_IR_F32 = 8,
    KILN_IR_PTR_GLOBAL = 9,
    KILN_IR_PTR_SHARED = 10,
    KILN_IR_F32X8 = 11,   /* wave32 WMMA 8-VGPR fp32 accumulator fragment */
    KILN_IR_F16X16 = 12,  /* wave32 WMMA 8-VGPR packed 16xfp16/bf16 A/B fragment */
    KILN_IR_U8 = 13,
    KILN_IR_I8 = 14,
    KILN_IR_F32X4 = 15,   /* 128-bit 4-VGPR fp32 vector */
    KILN_IR_U32X4 = 16,   /* 128-bit 4-VGPR u32/packed vector */
    KILN_IR_I32X8 = 17    /* wave32 WMMA 8-VGPR i32 accumulator fragment */
};

enum kiln_ir_scope {
    KILN_IR_UNIFORM = 0,  /* scalar across wave (SGPR on GFX11) */
    KILN_IR_LANE = 1      /* per-lane varying (VGPR on GFX11) */
};

enum kiln_ir_builtin {
    KILN_IR_BUILTIN_WORKGROUP_ID_X = 0,
    KILN_IR_BUILTIN_WORKGROUP_ID_Y = 1,
    KILN_IR_BUILTIN_WORKGROUP_ID_Z = 2,
    KILN_IR_BUILTIN_LANE_ID_X = 3,
    KILN_IR_BUILTIN_LANE_ID_Y = 4,
    KILN_IR_BUILTIN_LANE_ID_Z = 5,
    KILN_IR_BUILTIN_WORKGROUP_SIZE_X = 6,
    KILN_IR_BUILTIN_WORKGROUP_SIZE_Y = 7,
    KILN_IR_BUILTIN_WORKGROUP_SIZE_Z = 8
};

enum kiln_ir_op {
    KILN_IR_OP_NOP = 0,
    KILN_IR_OP_PARAM,
    KILN_IR_OP_CONST_I32,
    KILN_IR_OP_CONST_U32,
    KILN_IR_OP_CONST_U64,
    KILN_IR_OP_CONST_F32,
    KILN_IR_OP_BUILTIN,
    KILN_IR_OP_CAST,

    /* Unary */
    KILN_IR_OP_NEG,
    KILN_IR_OP_ABS,
    KILN_IR_OP_NOT,
    KILN_IR_OP_SQRT,
    KILN_IR_OP_RSQ,
    KILN_IR_OP_EXP2,
    KILN_IR_OP_LOG2,
    KILN_IR_OP_RCP,

    /* Binary arithmetic & bitwise */
    KILN_IR_OP_ADD,
    KILN_IR_OP_SUB,
    KILN_IR_OP_MUL,
    KILN_IR_OP_DIV_F32,
    KILN_IR_OP_MIN,
    KILN_IR_OP_MAX,
    KILN_IR_OP_AND,
    KILN_IR_OP_OR,
    KILN_IR_OP_XOR,
    KILN_IR_OP_SHL,
    KILN_IR_OP_SHR,

    /* Ternary */
    KILN_IR_OP_FMA,
    KILN_IR_OP_SELECT,

    /* Comparisons (result is KILN_IR_BOOL) */
    KILN_IR_OP_CMP_EQ,
    KILN_IR_OP_CMP_NE,
    KILN_IR_OP_CMP_LT,
    KILN_IR_OP_CMP_LE,
    KILN_IR_OP_CMP_GT,
    KILN_IR_OP_CMP_GE,

    /* Memory & synchronization */
    KILN_IR_OP_LOAD_GLOBAL,     /* ptr, elem_idx -> elem_ty */
    KILN_IR_OP_STORE_GLOBAL,    /* ptr, elem_idx, val */
    KILN_IR_OP_LOAD_GLOBAL_V4,  /* ptr, elem_idx -> f32x4 / u32x4 (128-bit) */
    KILN_IR_OP_STORE_GLOBAL_V4, /* ptr, elem_idx, val (f32x4 / u32x4) */
    KILN_IR_OP_LOAD_SHARED,     /* shared_id, elem_idx -> elem_ty */
    KILN_IR_OP_STORE_SHARED,    /* shared_id, elem_idx, val */
    KILN_IR_OP_LOAD_SHARED_V4,  /* shared_id, elem_idx -> f32x4 / u32x4 (128-bit) */
    KILN_IR_OP_STORE_SHARED_V4, /* shared_id, elem_idx, val (f32x4 / u32x4) */
    KILN_IR_OP_VEC4_MAKE,       /* a, b, c, d -> f32x4 / u32x4 */
    KILN_IR_OP_VEC4_EXTRACT,    /* vec4, imm_idx (0..3) -> f32 / u32 */
    KILN_IR_OP_ATOMIC_ADD_U32,  /* ptr, elem_idx, val -> old u32 */
    KILN_IR_OP_BARRIER,

    /* Wave, dot-product & matrix intrinsics */
    KILN_IR_OP_WAVE_SHUFFLE,          /* val, src_lane -> f32/u32 */
    KILN_IR_OP_WAVE_REDUCE_SUM,       /* f32 -> f32 */
    KILN_IR_OP_WAVE_REDUCE_MAX,       /* f32 -> f32 */
    KILN_IR_OP_DOT2_F32_F16,          /* a(u32), b(u32), c(f32) -> f32 */
    KILN_IR_OP_DOT2_F32_BF16,         /* a(u32), b(u32), c(f32) -> f32 */
    KILN_IR_OP_DOT4_I32_I8,           /* a(u32), b(u32), c(i32) -> i32 (signed) */
    KILN_IR_OP_DOT4_U32_U8,           /* a(u32), b(u32), c(u32) -> u32 */
    KILN_IR_OP_FRAG_ZERO_F32X8,       /* -> f32x8 (all zeros) */
    KILN_IR_OP_FRAG_ZERO_I32X8,       /* -> i32x8 (all zeros) */
    KILN_IR_OP_FRAG_SPLAT_F16X16,     /* f32 scalar -> f16x16 fragment filled with f16(x) */
    KILN_IR_OP_FRAG_SPLAT_BF16X16,    /* f32 scalar -> f16x16 fragment filled with bf16(x) */
    KILN_IR_OP_FRAG_LOAD_F16X16,      /* ptr, base_elem_idx, stride_elems -> f16x16 */
    KILN_IR_OP_FRAG_LOAD_SHARED_F16X16, /* shared_id, base_elem_idx, stride_elems -> f16x16 */
    KILN_IR_OP_FRAG_STORE_F32X8,      /* ptr, base_elem_idx, stride_elems, frag(f32x8) */
    KILN_IR_OP_FRAG_EXTRACT_F32,      /* f32x8, imm_idx (0..7) -> f32 */
    KILN_IR_OP_FRAG_EXTRACT_I32,      /* i32x8, imm_idx (0..7) -> i32 */
    KILN_IR_OP_WMMA_F32_16X16X16,     /* a(f16x16), b(f16x16), c(f32x8) -> f32x8 (f16) */
    KILN_IR_OP_WMMA_F32_16X16X16_BF16, /* a(f16x16), b(f16x16), c(f32x8) -> f32x8 (bf16) */
    KILN_IR_OP_WMMA_I32_16X16X16_IU8,  /* a(u32x4), b(u32x4), c(i32x8) -> i32x8 (GFX11 iu8) */

    /* Mutable register slots (structured local variables & loop accumulators) */
    KILN_IR_OP_SLOT_ALLOC,
    KILN_IR_OP_SLOT_LOAD,
    KILN_IR_OP_SLOT_STORE,

    /* Structured control flow */
    KILN_IR_OP_IF_BEGIN,        /* cond (BOOL) */
    KILN_IR_OP_IF_ELSE,
    KILN_IR_OP_IF_END,
    KILN_IR_OP_LOOP_BEGIN,
    KILN_IR_OP_LOOP_COND,       /* cond (BOOL); lanes where cond==0 break */
    KILN_IR_OP_LOOP_BREAK,
    KILN_IR_OP_LOOP_CONTINUE,
    KILN_IR_OP_LOOP_STEP,
    KILN_IR_OP_LOOP_END,

    /* NPU high-level tile operation (for AIE2P matvec/elementwise lowering) */
    KILN_IR_OP_NPU_MATVEC_BF16  /* w_param, x_param, y_param, rows, cols */
};

struct kiln_ir_diag {
    unsigned line;
    unsigned col;
    char message[160];
};

/* GFX11 static hazard check finding. */
enum kiln_gfx11_hazard_kind {
    KILN_GFX11_HAZARD_VMCNT = 1,
    KILN_GFX11_HAZARD_LGKMCNT = 2,
    KILN_GFX11_HAZARD_VSCNT = 3,
    KILN_GFX11_HAZARD_DEPCTR = 4,
    KILN_GFX11_HAZARD_WMMA_OVERLAP = 5,
    KILN_GFX11_HAZARD_REG_BOUNDS = 6
};

struct kiln_gfx11_hazard {
    enum kiln_gfx11_hazard_kind kind;
    unsigned line;
    char reg[24];
    char message[128];
};

/* GFX9 / CDNA3 (gfx942) static hazard check finding. */
enum kiln_gfx9_hazard_kind {
    KILN_GFX9_HAZARD_VMCNT = 1,
    KILN_GFX9_HAZARD_LGKMCNT = 2,
    KILN_GFX9_HAZARD_STORE_BARRIER = 3,
    KILN_GFX9_HAZARD_VALU_SGPR_WAIT = 4,
    KILN_GFX9_HAZARD_MFMA_WAIT = 5,
    KILN_GFX9_HAZARD_REG_BOUNDS = 6,
    KILN_GFX9_HAZARD_DLOP_WAIT = 7,
    KILN_GFX9_HAZARD_TRANS_WAIT = 8
};

struct kiln_gfx9_hazard {
    enum kiln_gfx9_hazard_kind kind;
    unsigned line;
    char reg[24];
    char message[128];
};

/* NVIDIA PTX static validation finding (Blackwell sm_121 / PTX 8.8+). */
enum kiln_ptx_finding_kind {
    KILN_PTX_ERR_HEADER = 1,
    KILN_PTX_ERR_SYNTAX = 2,
    KILN_PTX_ERR_REG = 3,
    KILN_PTX_ERR_BARRIER_DIVERGENCE = 4,
    KILN_PTX_ERR_TARGET_FEATURE = 5,
    KILN_PTX_ERR_ENTRY = 6
};

struct kiln_ptx_finding {
    enum kiln_ptx_finding_kind kind;
    unsigned line;
    char token[32];
    char message[128];
};

/* Output bundle for AIE2P compilation (caller releases via kiln_ir_aie2p_output_free). */
struct kiln_ir_aie2p_output {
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

kiln_ir_module *kiln_ir_module_create(void);
void kiln_ir_module_destroy(kiln_ir_module *mod);

kiln_ir_kernel *kiln_ir_kernel_create(kiln_ir_module *mod, const char *name,
                                          uint32_t wg_x, uint32_t wg_y, uint32_t wg_z);
uint32_t kiln_ir_module_kernel_count(const kiln_ir_module *mod);
kiln_ir_kernel *kiln_ir_module_kernel(const kiln_ir_module *mod, uint32_t index);
const char *kiln_ir_kernel_name(const kiln_ir_kernel *k);

/* Declare kernel parameters. For pointers, elem_type is the pointee scalar type
 * (I32/U32/F16/BF16/F32) and is_const marks read-only inputs. */
kiln_ir_val kiln_ir_add_param(kiln_ir_kernel *k, const char *name,
                                  enum kiln_ir_type type,
                                  enum kiln_ir_type elem_type,
                                  int is_const);

/* Attach static buffer & tile shape metadata to a pointer parameter (required for AIE2P). */
int kiln_ir_param_set_shape(kiln_ir_kernel *k, kiln_ir_val param,
                              uint32_t buf_elems, uint32_t tile_elems,
                              uint32_t fifo_depth);

/* Set AIE2P NPU column count for data-parallel placement (1, 2, 4, or 8; default 1). */
int kiln_ir_kernel_set_npu_columns(kiln_ir_kernel *k, uint32_t cols);

/* Declare static shared (LDS) memory array; returns shared_id (>=0) or negative errno. */
int kiln_ir_add_shared(kiln_ir_kernel *k, const char *name,
                         enum kiln_ir_type elem_type, uint32_t count);

/* ---- IR Builder ---- */

kiln_ir_val kiln_ir_const_i32(kiln_ir_kernel *k, int32_t v);
kiln_ir_val kiln_ir_const_u32(kiln_ir_kernel *k, uint32_t v);
kiln_ir_val kiln_ir_const_u64(kiln_ir_kernel *k, uint64_t v);
kiln_ir_val kiln_ir_const_f32(kiln_ir_kernel *k, float v);
kiln_ir_val kiln_ir_builtin(kiln_ir_kernel *k, enum kiln_ir_builtin b);
kiln_ir_val kiln_ir_cast(kiln_ir_kernel *k, kiln_ir_val src,
                             enum kiln_ir_type dst_type);
kiln_ir_val kiln_ir_unary(kiln_ir_kernel *k, enum kiln_ir_op op,
                              kiln_ir_val a);
kiln_ir_val kiln_ir_binary(kiln_ir_kernel *k, enum kiln_ir_op op,
                               kiln_ir_val a, kiln_ir_val b);
kiln_ir_val kiln_ir_ternary(kiln_ir_kernel *k, enum kiln_ir_op op,
                                kiln_ir_val a, kiln_ir_val b, kiln_ir_val c);

kiln_ir_val kiln_ir_load_global(kiln_ir_kernel *k, kiln_ir_val ptr,
                                    kiln_ir_val elem_idx);
int kiln_ir_store_global(kiln_ir_kernel *k, kiln_ir_val ptr,
                           kiln_ir_val elem_idx, kiln_ir_val val);
/* Vectorized 128-bit (16-byte) loads and stores. Returns KILN_IR_F32X4 for f32
 * pointers/shared arrays and KILN_IR_U32X4 (four packed 32-bit dwords, e.g. for
 * dot4/dot2 inputs) for all integer and 16-bit floating-point element types.
 * Callers must ensure the byte offset (elem_idx * elem_bytes) is 16-byte aligned
 * for shared ds_load_b128/ds_store_b128 and frag_load_shared_f16x16 accesses. */
kiln_ir_val kiln_ir_load_global_v4(kiln_ir_kernel *k, kiln_ir_val ptr,
                                       kiln_ir_val elem_idx);
int kiln_ir_store_global_v4(kiln_ir_kernel *k, kiln_ir_val ptr,
                              kiln_ir_val elem_idx, kiln_ir_val val);
kiln_ir_val kiln_ir_load_shared(kiln_ir_kernel *k, int shared_id,
                                    kiln_ir_val elem_idx);
int kiln_ir_store_shared(kiln_ir_kernel *k, int shared_id,
                           kiln_ir_val elem_idx, kiln_ir_val val);
kiln_ir_val kiln_ir_load_shared_v4(kiln_ir_kernel *k, int shared_id,
                                       kiln_ir_val elem_idx);
int kiln_ir_store_shared_v4(kiln_ir_kernel *k, int shared_id,
                              kiln_ir_val elem_idx, kiln_ir_val val);
kiln_ir_val kiln_ir_vec4_make(kiln_ir_kernel *k, kiln_ir_val a,
                                  kiln_ir_val b, kiln_ir_val c, kiln_ir_val d);
kiln_ir_val kiln_ir_vec4_extract(kiln_ir_kernel *k, kiln_ir_val vec4,
                                     uint32_t index);
kiln_ir_val kiln_ir_atomic_add_u32(kiln_ir_kernel *k, kiln_ir_val ptr,
                                       kiln_ir_val elem_idx, kiln_ir_val val);
int kiln_ir_barrier(kiln_ir_kernel *k);

kiln_ir_val kiln_ir_wave_shuffle(kiln_ir_kernel *k, kiln_ir_val val,
                                     kiln_ir_val src_lane);
kiln_ir_val kiln_ir_wave_reduce(kiln_ir_kernel *k, enum kiln_ir_op op,
                                    kiln_ir_val val);

kiln_ir_val kiln_ir_dot(kiln_ir_kernel *k, enum kiln_ir_op op,
                            kiln_ir_val a, kiln_ir_val b, kiln_ir_val c);

kiln_ir_val kiln_ir_frag_zero_f32x8(kiln_ir_kernel *k);
kiln_ir_val kiln_ir_frag_zero_i32x8(kiln_ir_kernel *k);
kiln_ir_val kiln_ir_frag_splat_f16x16(kiln_ir_kernel *k, kiln_ir_val f32_val);
kiln_ir_val kiln_ir_frag_splat_bf16x16(kiln_ir_kernel *k, kiln_ir_val f32_val);
kiln_ir_val kiln_ir_frag_load_f16x16(kiln_ir_kernel *k, kiln_ir_val ptr,
                                         kiln_ir_val base_elem_idx,
                                         kiln_ir_val stride_elems);
kiln_ir_val kiln_ir_frag_load_shared_f16x16(kiln_ir_kernel *k, int shared_id,
                                                kiln_ir_val base_elem_idx,
                                                kiln_ir_val stride_elems);
int kiln_ir_frag_store_f32x8(kiln_ir_kernel *k, kiln_ir_val ptr,
                               kiln_ir_val base_elem_idx,
                               kiln_ir_val stride_elems,
                               kiln_ir_val frag);
kiln_ir_val kiln_ir_frag_extract_f32(kiln_ir_kernel *k, kiln_ir_val frag,
                                         uint32_t index);
kiln_ir_val kiln_ir_frag_extract_i32(kiln_ir_kernel *k, kiln_ir_val frag,
                                         uint32_t index);
kiln_ir_val kiln_ir_wmma_f32_16x16x16(kiln_ir_kernel *k, kiln_ir_val a,
                                          kiln_ir_val b, kiln_ir_val c);
kiln_ir_val kiln_ir_wmma_f32_16x16x16_bf16(kiln_ir_kernel *k, kiln_ir_val a,
                                               kiln_ir_val b, kiln_ir_val c);
kiln_ir_val kiln_ir_wmma_i32_16x16x16_iu8(kiln_ir_kernel *k, kiln_ir_val a,
                                          kiln_ir_val b, kiln_ir_val c,
                                          int a_signed, int b_signed);

kiln_ir_val kiln_ir_slot_alloc(kiln_ir_kernel *k, enum kiln_ir_type type,
                                   enum kiln_ir_scope scope, kiln_ir_val init);
kiln_ir_val kiln_ir_slot_load(kiln_ir_kernel *k, kiln_ir_val slot);
int kiln_ir_slot_store(kiln_ir_kernel *k, kiln_ir_val slot, kiln_ir_val val);

int kiln_ir_if_begin(kiln_ir_kernel *k, kiln_ir_val cond);
int kiln_ir_if_else(kiln_ir_kernel *k);
int kiln_ir_if_end(kiln_ir_kernel *k);
int kiln_ir_loop_begin(kiln_ir_kernel *k);
int kiln_ir_loop_cond(kiln_ir_kernel *k, kiln_ir_val cond);
int kiln_ir_loop_break(kiln_ir_kernel *k);
int kiln_ir_loop_continue(kiln_ir_kernel *k);
int kiln_ir_loop_step(kiln_ir_kernel *k);
int kiln_ir_loop_end(kiln_ir_kernel *k);

int kiln_ir_npu_matvec_bf16(kiln_ir_kernel *k, kiln_ir_val w_param,
                              kiln_ir_val x_param, kiln_ir_val y_param,
                              uint32_t rows, uint32_t cols);

/* ---- Verification, Optimization, Dumping ---- */

int kiln_ir_verify(const kiln_ir_module *mod, struct kiln_ir_diag *diag);
int kiln_ir_optimize(kiln_ir_module *mod);
int kiln_ir_dump(const kiln_ir_module *mod, char **out_text);

/* ---- Layer 2: Cleanroom DSL Parser ---- */

int kiln_ir_parse_source(const char *source, kiln_ir_module **out_mod,
                           struct kiln_ir_diag *diag);

/* ---- Layer 1: GFX11 Backend & Static Hazard Checker ---- */

int kiln_gfx11_check_hazards(const char *asm_source,
                               struct kiln_gfx11_hazard *out_hazards,
                               size_t max_hazards, size_t *out_count);

int kiln_ir_emit_gfx11_asm(const kiln_ir_module *mod, const char *target,
                             char **out_asm, struct kiln_ir_diag *diag);

int kiln_ir_compile_gfx11(const kiln_ir_module *mod, const char *target,
                            unsigned char **out_co, size_t *out_co_size,
                            char **out_asm, struct kiln_ir_diag *diag);

int kiln_ir_compile_source_gfx11(const char *source, const char *target,
                                   unsigned char **out_co, size_t *out_co_size,
                                   char **out_asm, struct kiln_ir_diag *diag);

/* ---- Layer 1 (CDNA3 / Instinct): GFX942 Wave64 Backend & Hazard Checker ---- */

int kiln_gfx9_check_hazards(const char *asm_source,
                              struct kiln_gfx9_hazard *out_hazards,
                              size_t max_hazards, size_t *out_count);

int kiln_ir_emit_gfx9_asm(const kiln_ir_module *mod, const char *target,
                            char **out_asm, struct kiln_ir_diag *diag);

int kiln_ir_compile_gfx9(const kiln_ir_module *mod, const char *target,
                           unsigned char **out_co, size_t *out_co_size,
                           char **out_asm, struct kiln_ir_diag *diag);

int kiln_ir_compile_source_gfx9(const char *source, const char *target,
                                  unsigned char **out_co, size_t *out_co_size,
                                  char **out_asm, struct kiln_ir_diag *diag);

/* ---- Layer 1 (NVIDIA Blackwell / DGX Spark): PTX 8.8 Backend & Validator ---- */

int kiln_ptx_validate(const char *ptx_source, const char *target,
                      struct kiln_ptx_finding *out_findings,
                      size_t max_findings, size_t *out_count);

int kiln_ir_emit_ptx(const kiln_ir_module *mod, const char *target,
                     char **out_ptx, struct kiln_ir_diag *diag);

int kiln_ir_compile_ptx(const kiln_ir_module *mod, const char *target,
                        unsigned char **out_co, size_t *out_co_size,
                        char **out_asm, struct kiln_ir_diag *diag);

int kiln_ir_compile_source_ptx(const char *source, const char *target,
                               unsigned char **out_co, size_t *out_co_size,
                               char **out_asm, struct kiln_ir_diag *diag);

/* ---- Layer 1 (Apple Silicon / Metal 4): LLVM-AIR 2.8 Backend ------------ */

int kiln_ir_emit_air(const kiln_ir_module *mod, const char *target,
                     char **out_air_ll, struct kiln_ir_diag *diag);

int kiln_ir_compile_air(const kiln_ir_module *mod, const char *target,
                        unsigned char **out_metallib, size_t *out_size,
                        char **out_air_ll, struct kiln_ir_diag *diag);

int kiln_ir_compile_source_air(const char *source, const char *target,
                               unsigned char **out_metallib, size_t *out_size,
                               char **out_air_ll, struct kiln_ir_diag *diag);

/* Unified GPU target dispatch: routes gfx908/gfx90a/gfx942/gfx950 to the
 * wave64 CDNA backend, sm_* targets to the NVIDIA Blackwell PTX backend,
 * air* / metal* / apple* targets to the Apple Silicon LLVM-AIR backend,
 * and gfx11* / gfx12* targets to the wave32 RDNA backend. */
int kiln_ir_emit_gpu_asm(const kiln_ir_module *mod, const char *target,
                           char **out_asm, struct kiln_ir_diag *diag);

int kiln_ir_compile_gpu(const kiln_ir_module *mod, const char *target,
                          unsigned char **out_co, size_t *out_co_size,
                          char **out_asm, struct kiln_ir_diag *diag);

int kiln_ir_compile_source_gpu(const char *source, const char *target,
                                 unsigned char **out_co, size_t *out_co_size,
                                 char **out_asm, struct kiln_ir_diag *diag);

/* ---- Layer 3: AIE2P NPU Backend ---- */

int kiln_ir_compile_aie2p(const kiln_ir_module *mod,
                            struct kiln_ir_aie2p_output *out,
                            struct kiln_ir_diag *diag);

int kiln_ir_compile_source_aie2p(const char *source,
                                   struct kiln_ir_aie2p_output *out,
                                   struct kiln_ir_diag *diag);

/* ---- Explicit Memory Free Helpers (safe across FFI / Python ctypes) ---- */

void kiln_ir_free(void *ptr);
void kiln_ir_aie2p_output_free(struct kiln_ir_aie2p_output *out);

#ifdef __cplusplus
}
#endif
#endif
