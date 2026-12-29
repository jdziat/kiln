/* SPDX-License-Identifier: MIT */
/* Cleanroom libkiln_ir to Apple Silicon LLVM-AIR 2.8 (Metal 4.0) backend.
 * Pure ISO C11 with zero LLVM / Xcode build dependencies.
 *
 * Emits valid Apple LLVM-AIR textual IR (air64_v28-apple-macosx26.0.0) with
 * full !air.kernel / !air.version / !air.language_version metadata, and packs
 * assembled AIR bitcode into SIP-safe MTLB .metallib containers via
 * kiln_apple_air_ll_to_metallib(). */
#include "ir_internal.h"
#include <kiln/gpu_apple.h>

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int air_target_supported(const char *target) {
    if (!target) return 0;
    return strncmp(target, "air", 3) == 0 ||
           strncmp(target, "metal", 5) == 0 ||
           strncmp(target, "apple", 5) == 0;
}

static const char *air_ll_type(enum kiln_ir_type t) {
    switch (t) {
    case KILN_IR_VOID:       return "void";
    case KILN_IR_BOOL:       return "i1";
    case KILN_IR_I8:
    case KILN_IR_U8:         return "i8";
    case KILN_IR_F16:        return "half";
    case KILN_IR_BF16:       return "i16";
    case KILN_IR_I32:
    case KILN_IR_U32:        return "i32";
    case KILN_IR_I64:
    case KILN_IR_U64:        return "i64";
    case KILN_IR_F32:        return "float";
    case KILN_IR_F32X4:      return "<4 x float>";
    case KILN_IR_U32X4:      return "<4 x i32>";
    default:                 return "i32";
    }
}

static const char *air_msl_type_name(enum kiln_ir_type t) {
    switch (t) {
    case KILN_IR_I8:   return "char";
    case KILN_IR_U8:   return "uchar";
    case KILN_IR_F16:  return "half";
    case KILN_IR_BF16: return "ushort";
    case KILN_IR_I32:  return "int";
    case KILN_IR_U32:  return "uint";
    case KILN_IR_I64:  return "long";
    case KILN_IR_U64:  return "ulong";
    case KILN_IR_F32:  return "float";
    default:           return "uint";
    }
}

static uint32_t air_type_align(enum kiln_ir_type t) {
    uint32_t b = ir_type_bytes(t);
    return b ? b : 4u;
}

/* Format an IEEE-754 float as LLVM IR's exact 64-bit hex float literal. */
static void air_fmt_f32_const(uint32_t f32_bits, char buf[32]) {
    float fv = 0.0f;
    memcpy(&fv, &f32_bits, sizeof(fv));
    double dv = (double)fv;
    uint64_t dbits = 0;
    memcpy(&dbits, &dv, sizeof(dbits));
    snprintf(buf, 32, "0x%016llX", (unsigned long long)dbits);
}

static const char *air_val_name(kiln_ir_val v, char buf[32]) {
    snprintf(buf, 32, "%%v%u", v);
    return buf;
}

/* Track which AIR intrinsics are referenced by a module so we only emit
 * declarations for the ones actually used. */
struct air_intr_uses {
    int fma_f32;
    int fabs_f32;
    int sqrt_f32;
    int rsq_f32;
    int exp2_f32;
    int log2_f32;
    int barrier;
    int simd_sum_f32;
    int simd_max_f32;
    int simd_shuffle_f32;
    int simd_shuffle_i32;
};

struct air_cf_frame {
    int is_loop;
    int has_else;
    int closed; /* current block already terminated (br) */
    uint32_t id;
};

static enum kiln_ir_type ptr_elem_type(const kiln_ir_kernel *k, kiln_ir_val ptr_val) {
    if (ptr_val == 0u || ptr_val > k->inst_count) return KILN_IR_F32;
    const struct ir_inst *in = &k->insts[ptr_val - 1u];
    if (in->op == KILN_IR_OP_PARAM && in->imm_u32 < k->param_count) {
        return k->params[in->imm_u32].elem_type;
    }
    return KILN_IR_F32;
}

static void emit_idx_i64(struct ir_strbuf *sb, const kiln_ir_kernel *k,
                         kiln_ir_val idx_val, uint32_t tmp_id, char out_reg[32]) {
    char ir[32];
    air_val_name(idx_val, ir);
    enum kiln_ir_type it = k->insts[idx_val - 1u].type;
    if (it == KILN_IR_I64 || it == KILN_IR_U64) {
        snprintf(out_reg, 32, "%s", ir);
    } else if (it == KILN_IR_I32) {
        snprintf(out_reg, 32, "%%idx_%u", tmp_id);
        ir_sb_printf(sb, "  %s = sext i32 %s to i64\n", out_reg, ir);
    } else {
        snprintf(out_reg, 32, "%%idx_%u", tmp_id);
        ir_sb_printf(sb, "  %s = zext %s %s to i64\n", out_reg, air_ll_type(it), ir);
    }
}

static int emit_kernel_air(const kiln_ir_kernel *k, struct ir_strbuf *sb,
                           struct air_intr_uses *intr,
                           struct kiln_ir_diag *diag) {
    /* Shared (threadgroup) memory globals in addrspace(3). */
    for (uint32_t i = 0; i < k->shared_count; ++i) {
        const struct ir_shared *sh = &k->shared[i];
        ir_sb_printf(sb, "@sh_%s_%s = internal unnamed_addr addrspace(3) global [%u x %s] undef, align 16\n",
                     k->name, sh->name, sh->count, air_ll_type(sh->elem_type));
    }

    /* Function signature:
     *   params[0..P-1]: pointers -> <elem> addrspace(1)*
     *                   scalars  -> <ty> addrspace(2)*
     *   followed by built-in threadgroup/thread IDs as <3 x i32>:
     *     %tgid (threadgroup_position_in_grid)
     *     %tid  (thread_position_in_threadgroup)
     *     %tgsz (threads_per_threadgroup)
     */
    ir_sb_printf(sb, "\ndefine void @%s(", k->name);
    for (uint32_t i = 0; i < k->param_count; ++i) {
        const struct ir_param *p = &k->params[i];
        if (i > 0u) ir_sb_append(sb, ", ");
        if (p->type == KILN_IR_PTR_GLOBAL) {
            ir_sb_printf(sb, "%s addrspace(1)* nocapture noundef %s\"air-buffer-no-alias\" %%arg_%u",
                         air_ll_type(p->elem_type),
                         p->is_const ? "readonly " : "",
                         i);
        } else {
            uint32_t sz = air_type_align(p->type);
            ir_sb_printf(sb, "%s addrspace(2)* nocapture noundef readonly align %u dereferenceable(%u) \"air-buffer-no-alias\" %%arg_%u",
                         air_ll_type(p->type), sz, sz, i);
        }
    }
    if (k->param_count > 0u) ir_sb_append(sb, ", ");
    ir_sb_append(sb, "<3 x i32> noundef %tgid, <3 x i32> noundef %tid, <3 x i32> noundef %tgsz) local_unnamed_addr #0 {\n");
    ir_sb_append(sb, "entry:\n");

    /* Allocate stack slots for mutable KILN_IR_OP_SLOT_ALLOC up front in entry block. */
    enum kiln_ir_type *slot_types = NULL;
    if (k->slot_count > 0u) {
        slot_types = calloc(k->slot_count, sizeof(*slot_types));
        if (!slot_types) return -ENOMEM;
        for (uint32_t i = 0; i < k->inst_count; ++i) {
            const struct ir_inst *in = &k->insts[i];
            if (in->dead) continue;
            if (in->op == KILN_IR_OP_SLOT_ALLOC && in->imm_u32 < k->slot_count) {
                slot_types[in->imm_u32] = in->type;
                ir_sb_printf(sb, "  %%slot_%u = alloca %s, align %u\n",
                             in->imm_u32, air_ll_type(in->type), air_type_align(in->type));
            }
        }
    }

    struct air_cf_frame cf[IR_MAX_CF_DEPTH];
    uint32_t cf_sp = 0u;
    uint32_t label_seq = 0u;
    uint32_t tmp_seq = 0u;
    int block_terminated = 0;

    for (uint32_t i = 0; i < k->inst_count; ++i) {
        const struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        kiln_ir_val v = i + 1u;
        char dv[32], av[32], bv[32], cv[32];
        air_val_name(v, dv);
        air_val_name(in->a, av);
        air_val_name(in->b, bv);
        air_val_name(in->c, cv);

        /* Structured control flow labels always reopen emission. */
        if (in->op == KILN_IR_OP_IF_ELSE || in->op == KILN_IR_OP_IF_END ||
            in->op == KILN_IR_OP_LOOP_STEP || in->op == KILN_IR_OP_LOOP_END) {
            /* handled below */
        } else if (block_terminated) {
            continue;
        }

        switch (in->op) {
        case KILN_IR_OP_NOP:
            break;

        case KILN_IR_OP_PARAM: {
            const struct ir_param *p = &k->params[in->imm_u32];
            if (p->type == KILN_IR_PTR_GLOBAL) {
                ir_sb_printf(sb, "  %s = getelementptr inbounds %s, %s addrspace(1)* %%arg_%u, i64 0\n",
                             dv, air_ll_type(p->elem_type), air_ll_type(p->elem_type), in->imm_u32);
            } else {
                ir_sb_printf(sb, "  %s = load %s, %s addrspace(2)* %%arg_%u, align %u\n",
                             dv, air_ll_type(p->type), air_ll_type(p->type),
                             in->imm_u32, air_type_align(p->type));
            }
            break;
        }

        case KILN_IR_OP_CONST_I32: {
            int32_t sv;
            memcpy(&sv, &in->imm_u32, sizeof(sv));
            ir_sb_printf(sb, "  %s = add i32 0, %d\n", dv, sv);
            break;
        }
        case KILN_IR_OP_CONST_U32:
            ir_sb_printf(sb, "  %s = add i32 0, %u\n", dv, in->imm_u32);
            break;
        case KILN_IR_OP_CONST_U64: {
            uint64_t uv = ((uint64_t)in->imm2_u32 << 32) | (uint64_t)in->imm_u32;
            ir_sb_printf(sb, "  %s = add i64 0, %llu\n", dv, (unsigned long long)uv);
            break;
        }
        case KILN_IR_OP_CONST_F32: {
            char fhex[32];
            air_fmt_f32_const(in->imm_u32, fhex);
            ir_sb_printf(sb, "  %s = fadd float 0.0, %s\n", dv, fhex);
            break;
        }

        case KILN_IR_OP_BUILTIN: {
            const char *vec = "%tid";
            unsigned lane = 0u;
            switch (in->imm_u32) {
            case KILN_IR_BUILTIN_WORKGROUP_ID_X:   vec = "%tgid"; lane = 0u; break;
            case KILN_IR_BUILTIN_WORKGROUP_ID_Y:   vec = "%tgid"; lane = 1u; break;
            case KILN_IR_BUILTIN_WORKGROUP_ID_Z:   vec = "%tgid"; lane = 2u; break;
            case KILN_IR_BUILTIN_LANE_ID_X:        vec = "%tid";  lane = 0u; break;
            case KILN_IR_BUILTIN_LANE_ID_Y:        vec = "%tid";  lane = 1u; break;
            case KILN_IR_BUILTIN_LANE_ID_Z:        vec = "%tid";  lane = 2u; break;
            case KILN_IR_BUILTIN_WORKGROUP_SIZE_X: vec = "%tgsz"; lane = 0u; break;
            case KILN_IR_BUILTIN_WORKGROUP_SIZE_Y: vec = "%tgsz"; lane = 1u; break;
            case KILN_IR_BUILTIN_WORKGROUP_SIZE_Z: vec = "%tgsz"; lane = 2u; break;
            default: break;
            }
            ir_sb_printf(sb, "  %s = extractelement <3 x i32> %s, i64 %u\n", dv, vec, lane);
            break;
        }

        case KILN_IR_OP_CAST: {
            enum kiln_ir_type st = k->insts[in->a - 1u].type;
            enum kiln_ir_type dt = in->type;
            const char *slt = air_ll_type(st);
            const char *dlt = air_ll_type(dt);
            if (strcmp(slt, dlt) == 0) {
                if (dt == KILN_IR_F32)
                    ir_sb_printf(sb, "  %s = fadd float %s, 0.0\n", dv, av);
                else
                    ir_sb_printf(sb, "  %s = add %s %s, 0\n", dv, dlt, av);
            } else if (dt == KILN_IR_F32) {
                if (st == KILN_IR_I32 || st == KILN_IR_I8 || st == KILN_IR_I64)
                    ir_sb_printf(sb, "  %s = sitofp %s %s to float\n", dv, slt, av);
                else if (st == KILN_IR_U32 || st == KILN_IR_U8 || st == KILN_IR_U64)
                    ir_sb_printf(sb, "  %s = uitofp %s %s to float\n", dv, slt, av);
                else if (st == KILN_IR_F16)
                    ir_sb_printf(sb, "  %s = fpext half %s to float\n", dv, av);
                else if (st == KILN_IR_BF16) {
                    uint32_t t0 = ++tmp_seq;
                    ir_sb_printf(sb, "  %%z_%u = zext i16 %s to i32\n", t0, av);
                    ir_sb_printf(sb, "  %%sh_%u = shl i32 %%z_%u, 16\n", t0, t0);
                    ir_sb_printf(sb, "  %s = bitcast i32 %%sh_%u to float\n", dv, t0);
                } else {
                    ir_sb_printf(sb, "  %s = bitcast %s %s to float\n", dv, slt, av);
                }
            } else if (st == KILN_IR_F32) {
                if (dt == KILN_IR_I32 || dt == KILN_IR_I8 || dt == KILN_IR_I64)
                    ir_sb_printf(sb, "  %s = fptosi float %s to %s\n", dv, av, dlt);
                else if (dt == KILN_IR_U32 || dt == KILN_IR_U8 || dt == KILN_IR_U64)
                    ir_sb_printf(sb, "  %s = fptoui float %s to %s\n", dv, av, dlt);
                else if (dt == KILN_IR_F16)
                    ir_sb_printf(sb, "  %s = fptrunc float %s to half\n", dv, av);
                else if (dt == KILN_IR_BF16) {
                    uint32_t t0 = ++tmp_seq;
                    ir_sb_printf(sb, "  %%bc_%u = bitcast float %s to i32\n", t0, av);
                    ir_sb_printf(sb, "  %%sr_%u = lshr i32 %%bc_%u, 16\n", t0, t0);
                    ir_sb_printf(sb, "  %s = trunc i32 %%sr_%u to i16\n", dv, t0);
                } else {
                    ir_sb_printf(sb, "  %s = bitcast float %s to %s\n", dv, av, dlt);
                }
            } else {
                uint32_t sb_bytes = ir_type_bytes(st);
                uint32_t db_bytes = ir_type_bytes(dt);
                if (db_bytes > sb_bytes) {
                    int is_signed = (st == KILN_IR_I8 || st == KILN_IR_I32 || st == KILN_IR_I64);
                    ir_sb_printf(sb, "  %s = %s %s %s to %s\n",
                                 dv, is_signed ? "sext" : "zext", slt, av, dlt);
                } else if (db_bytes < sb_bytes) {
                    ir_sb_printf(sb, "  %s = trunc %s %s to %s\n", dv, slt, av, dlt);
                } else {
                    ir_sb_printf(sb, "  %s = bitcast %s %s to %s\n", dv, slt, av, dlt);
                }
            }
            break;
        }

        case KILN_IR_OP_NEG:
            if (in->type == KILN_IR_F32)
                ir_sb_printf(sb, "  %s = fneg fast float %s\n", dv, av);
            else
                ir_sb_printf(sb, "  %s = sub %s 0, %s\n", dv, air_ll_type(in->type), av);
            break;

        case KILN_IR_OP_ABS:
            if (in->type == KILN_IR_F32) {
                intr->fabs_f32 = 1;
                ir_sb_printf(sb, "  %s = call fast float @air.fabs.f32(float %s) #3\n", dv, av);
            } else {
                uint32_t t0 = ++tmp_seq;
                const char *lt = air_ll_type(in->type);
                ir_sb_printf(sb, "  %%cmp_%u = icmp slt %s %s, 0\n", t0, lt, av);
                ir_sb_printf(sb, "  %%neg_%u = sub %s 0, %s\n", t0, lt, av);
                ir_sb_printf(sb, "  %s = select i1 %%cmp_%u, %s %%neg_%u, %s %s\n",
                             dv, t0, lt, t0, lt, av);
            }
            break;

        case KILN_IR_OP_NOT:
            ir_sb_printf(sb, "  %s = xor %s %s, -1\n", dv, air_ll_type(in->type), av);
            break;

        case KILN_IR_OP_SQRT:
            intr->sqrt_f32 = 1;
            ir_sb_printf(sb, "  %s = call fast float @air.fast_sqrt.f32(float %s) #3\n", dv, av);
            break;
        case KILN_IR_OP_RSQ:
            intr->rsq_f32 = 1;
            ir_sb_printf(sb, "  %s = call fast float @air.fast_rsqrt.f32(float %s) #3\n", dv, av);
            break;
        case KILN_IR_OP_EXP2:
            intr->exp2_f32 = 1;
            ir_sb_printf(sb, "  %s = call fast float @air.fast_exp2.f32(float %s) #3\n", dv, av);
            break;
        case KILN_IR_OP_LOG2:
            intr->log2_f32 = 1;
            ir_sb_printf(sb, "  %s = call fast float @air.fast_log2.f32(float %s) #3\n", dv, av);
            break;
        case KILN_IR_OP_RCP:
            ir_sb_printf(sb, "  %s = fdiv fast float 1.000000e+00, %s\n", dv, av);
            break;

        case KILN_IR_OP_ADD:
            if (in->type == KILN_IR_F32)
                ir_sb_printf(sb, "  %s = fadd fast float %s, %s\n", dv, av, bv);
            else
                ir_sb_printf(sb, "  %s = add %s %s, %s\n", dv, air_ll_type(in->type), av, bv);
            break;
        case KILN_IR_OP_SUB:
            if (in->type == KILN_IR_F32)
                ir_sb_printf(sb, "  %s = fsub fast float %s, %s\n", dv, av, bv);
            else
                ir_sb_printf(sb, "  %s = sub %s %s, %s\n", dv, air_ll_type(in->type), av, bv);
            break;
        case KILN_IR_OP_MUL:
            if (in->type == KILN_IR_F32)
                ir_sb_printf(sb, "  %s = fmul fast float %s, %s\n", dv, av, bv);
            else
                ir_sb_printf(sb, "  %s = mul %s %s, %s\n", dv, air_ll_type(in->type), av, bv);
            break;
        case KILN_IR_OP_DIV_F32:
            ir_sb_printf(sb, "  %s = fdiv fast float %s, %s\n", dv, av, bv);
            break;

        case KILN_IR_OP_MIN:
        case KILN_IR_OP_MAX: {
            uint32_t t0 = ++tmp_seq;
            const char *lt = air_ll_type(in->type);
            if (in->type == KILN_IR_F32) {
                ir_sb_printf(sb, "  %%mm_%u = fcmp fast %s float %s, %s\n",
                             t0, in->op == KILN_IR_OP_MIN ? "olt" : "ogt", av, bv);
            } else {
                int s = (in->type == KILN_IR_I32 || in->type == KILN_IR_I64 || in->type == KILN_IR_I8);
                const char *pred = (in->op == KILN_IR_OP_MIN) ? (s ? "slt" : "ult") : (s ? "sgt" : "ugt");
                ir_sb_printf(sb, "  %%mm_%u = icmp %s %s %s, %s\n", t0, pred, lt, av, bv);
            }
            ir_sb_printf(sb, "  %s = select i1 %%mm_%u, %s %s, %s %s\n", dv, t0, lt, av, lt, bv);
            break;
        }

        case KILN_IR_OP_AND:
            ir_sb_printf(sb, "  %s = and %s %s, %s\n", dv, air_ll_type(in->type), av, bv);
            break;
        case KILN_IR_OP_OR:
            ir_sb_printf(sb, "  %s = or %s %s, %s\n", dv, air_ll_type(in->type), av, bv);
            break;
        case KILN_IR_OP_XOR:
            ir_sb_printf(sb, "  %s = xor %s %s, %s\n", dv, air_ll_type(in->type), av, bv);
            break;
        case KILN_IR_OP_SHL:
            ir_sb_printf(sb, "  %s = shl %s %s, %s\n", dv, air_ll_type(in->type), av, bv);
            break;
        case KILN_IR_OP_SHR: {
            int s = (in->type == KILN_IR_I32 || in->type == KILN_IR_I64 || in->type == KILN_IR_I8);
            ir_sb_printf(sb, "  %s = %s %s %s, %s\n",
                         dv, s ? "ashr" : "lshr", air_ll_type(in->type), av, bv);
            break;
        }

        case KILN_IR_OP_FMA:
            intr->fma_f32 = 1;
            ir_sb_printf(sb, "  %s = call fast float @air.fma.f32(float %s, float %s, float %s) #3\n",
                         dv, av, bv, cv);
            break;

        case KILN_IR_OP_SELECT:
            ir_sb_printf(sb, "  %s = select i1 %s, %s %s, %s %s\n",
                         dv, av, air_ll_type(in->type), bv, air_ll_type(in->type), cv);
            break;

        case KILN_IR_OP_CMP_EQ:
        case KILN_IR_OP_CMP_NE:
        case KILN_IR_OP_CMP_LT:
        case KILN_IR_OP_CMP_LE:
        case KILN_IR_OP_CMP_GT:
        case KILN_IR_OP_CMP_GE: {
            enum kiln_ir_type ct = k->insts[in->a - 1u].type;
            if (ct == KILN_IR_F32) {
                const char *pred = "oeq";
                if (in->op == KILN_IR_OP_CMP_NE) pred = "une";
                else if (in->op == KILN_IR_OP_CMP_LT) pred = "olt";
                else if (in->op == KILN_IR_OP_CMP_LE) pred = "ole";
                else if (in->op == KILN_IR_OP_CMP_GT) pred = "ogt";
                else if (in->op == KILN_IR_OP_CMP_GE) pred = "oge";
                ir_sb_printf(sb, "  %s = fcmp fast %s float %s, %s\n", dv, pred, av, bv);
            } else {
                int s = (ct == KILN_IR_I32 || ct == KILN_IR_I64 || ct == KILN_IR_I8);
                const char *pred = "eq";
                if (in->op == KILN_IR_OP_CMP_NE) pred = "ne";
                else if (in->op == KILN_IR_OP_CMP_LT) pred = s ? "slt" : "ult";
                else if (in->op == KILN_IR_OP_CMP_LE) pred = s ? "sle" : "ule";
                else if (in->op == KILN_IR_OP_CMP_GT) pred = s ? "sgt" : "ugt";
                else if (in->op == KILN_IR_OP_CMP_GE) pred = s ? "sge" : "uge";
                ir_sb_printf(sb, "  %s = icmp %s %s %s, %s\n", dv, pred, air_ll_type(ct), av, bv);
            }
            break;
        }

        case KILN_IR_OP_LOAD_GLOBAL: {
            enum kiln_ir_type et = ptr_elem_type(k, in->a);
            const char *elt = air_ll_type(et);
            uint32_t t0 = ++tmp_seq;
            char idx64[32];
            emit_idx_i64(sb, k, in->b, t0, idx64);
            ir_sb_printf(sb, "  %%gep_%u = getelementptr inbounds %s, %s addrspace(1)* %s, i64 %s\n",
                         t0, elt, elt, av, idx64);
            ir_sb_printf(sb, "  %s = load %s, %s addrspace(1)* %%gep_%u, align %u\n",
                         dv, elt, elt, t0, air_type_align(et));
            break;
        }

        case KILN_IR_OP_STORE_GLOBAL: {
            enum kiln_ir_type et = ptr_elem_type(k, in->a);
            const char *elt = air_ll_type(et);
            uint32_t t0 = ++tmp_seq;
            char idx64[32];
            emit_idx_i64(sb, k, in->b, t0, idx64);
            ir_sb_printf(sb, "  %%gep_%u = getelementptr inbounds %s, %s addrspace(1)* %s, i64 %s\n",
                         t0, elt, elt, av, idx64);
            ir_sb_printf(sb, "  store %s %s, %s addrspace(1)* %%gep_%u, align %u\n",
                         elt, cv, elt, t0, air_type_align(et));
            break;
        }

        case KILN_IR_OP_LOAD_GLOBAL_V4: {
            enum kiln_ir_type et = ptr_elem_type(k, in->a);
            const char *elt = air_ll_type(et);
            const char *vlt = air_ll_type(in->type);
            uint32_t t0 = ++tmp_seq;
            char idx64[32];
            emit_idx_i64(sb, k, in->b, t0, idx64);
            ir_sb_printf(sb, "  %%gep_%u = getelementptr inbounds %s, %s addrspace(1)* %s, i64 %s\n",
                         t0, elt, elt, av, idx64);
            ir_sb_printf(sb, "  %%vp_%u = bitcast %s addrspace(1)* %%gep_%u to %s addrspace(1)*\n",
                         t0, elt, t0, vlt);
            ir_sb_printf(sb, "  %s = load %s, %s addrspace(1)* %%vp_%u, align 16\n",
                         dv, vlt, vlt, t0);
            break;
        }

        case KILN_IR_OP_STORE_GLOBAL_V4: {
            enum kiln_ir_type et = ptr_elem_type(k, in->a);
            const char *elt = air_ll_type(et);
            const char *vlt = air_ll_type(k->insts[in->c - 1u].type);
            uint32_t t0 = ++tmp_seq;
            char idx64[32];
            emit_idx_i64(sb, k, in->b, t0, idx64);
            ir_sb_printf(sb, "  %%gep_%u = getelementptr inbounds %s, %s addrspace(1)* %s, i64 %s\n",
                         t0, elt, elt, av, idx64);
            ir_sb_printf(sb, "  %%vp_%u = bitcast %s addrspace(1)* %%gep_%u to %s addrspace(1)*\n",
                         t0, elt, t0, vlt);
            ir_sb_printf(sb, "  store %s %s, %s addrspace(1)* %%vp_%u, align 16\n",
                         vlt, cv, vlt, t0);
            break;
        }

        case KILN_IR_OP_LOAD_SHARED: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            const char *elt = air_ll_type(sh->elem_type);
            uint32_t t0 = ++tmp_seq;
            char idx64[32];
            emit_idx_i64(sb, k, in->a, t0, idx64);
            ir_sb_printf(sb, "  %%sgep_%u = getelementptr inbounds [%u x %s], [%u x %s] addrspace(3)* @sh_%s_%s, i64 0, i64 %s\n",
                         t0, sh->count, elt, sh->count, elt, k->name, sh->name, idx64);
            ir_sb_printf(sb, "  %s = load %s, %s addrspace(3)* %%sgep_%u, align %u\n",
                         dv, elt, elt, t0, air_type_align(sh->elem_type));
            break;
        }

        case KILN_IR_OP_STORE_SHARED: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            const char *elt = air_ll_type(sh->elem_type);
            uint32_t t0 = ++tmp_seq;
            char idx64[32];
            emit_idx_i64(sb, k, in->a, t0, idx64);
            ir_sb_printf(sb, "  %%sgep_%u = getelementptr inbounds [%u x %s], [%u x %s] addrspace(3)* @sh_%s_%s, i64 0, i64 %s\n",
                         t0, sh->count, elt, sh->count, elt, k->name, sh->name, idx64);
            ir_sb_printf(sb, "  store %s %s, %s addrspace(3)* %%sgep_%u, align %u\n",
                         elt, bv, elt, t0, air_type_align(sh->elem_type));
            break;
        }

        case KILN_IR_OP_VEC4_MAKE: {
            const char *vlt = air_ll_type(in->type);
            const char *slt = (in->type == KILN_IR_F32X4) ? "float" : "i32";
            char d_val[32];
            air_val_name(in->d, d_val);
            uint32_t t0 = ++tmp_seq;
            ir_sb_printf(sb, "  %%vm0_%u = insertelement %s undef, %s %s, i64 0\n", t0, vlt, slt, av);
            ir_sb_printf(sb, "  %%vm1_%u = insertelement %s %%vm0_%u, %s %s, i64 1\n", t0, vlt, t0, slt, bv);
            ir_sb_printf(sb, "  %%vm2_%u = insertelement %s %%vm1_%u, %s %s, i64 2\n", t0, vlt, t0, slt, cv);
            ir_sb_printf(sb, "  %s = insertelement %s %%vm2_%u, %s %s, i64 3\n", dv, vlt, t0, slt, d_val);
            break;
        }

        case KILN_IR_OP_VEC4_EXTRACT: {
            const char *vlt = air_ll_type(k->insts[in->a - 1u].type);
            ir_sb_printf(sb, "  %s = extractelement %s %s, i64 %u\n", dv, vlt, av, in->imm_u32);
            break;
        }

        case KILN_IR_OP_ATOMIC_ADD_U32: {
            uint32_t t0 = ++tmp_seq;
            char idx64[32];
            emit_idx_i64(sb, k, in->b, t0, idx64);
            ir_sb_printf(sb, "  %%agep_%u = getelementptr inbounds i32, i32 addrspace(1)* %s, i64 %s\n",
                         t0, av, idx64);
            ir_sb_printf(sb, "  %s = atomicrmw add i32 addrspace(1)* %%agep_%u, i32 %s monotonic, align 4\n",
                         dv, t0, cv);
            break;
        }

        case KILN_IR_OP_BARRIER:
            intr->barrier = 1;
            ir_sb_append(sb, "  call void @air.wg.barrier(i32 2, i32 1) #4\n");
            break;

        case KILN_IR_OP_WAVE_REDUCE_SUM:
            intr->simd_sum_f32 = 1;
            ir_sb_printf(sb, "  %s = call fast float @air.simd_sum.f32(float %s) #4\n", dv, av);
            break;

        case KILN_IR_OP_WAVE_REDUCE_MAX:
            intr->simd_max_f32 = 1;
            ir_sb_printf(sb, "  %s = call fast float @air.simd_max.f32(float %s) #4\n", dv, av);
            break;

        case KILN_IR_OP_WAVE_SHUFFLE: {
            uint32_t t0 = ++tmp_seq;
            ir_sb_printf(sb, "  %%lane_%u = trunc i32 %s to i16\n", t0, bv);
            if (in->type == KILN_IR_F32) {
                intr->simd_shuffle_f32 = 1;
                ir_sb_printf(sb, "  %s = call fast float @air.simd_shuffle.f32(float %s, i16 %%lane_%u) #4\n",
                             dv, av, t0);
            } else {
                intr->simd_shuffle_i32 = 1;
                ir_sb_printf(sb, "  %s = call i32 @air.simd_shuffle.i32(i32 %s, i16 %%lane_%u) #4\n",
                             dv, av, t0);
            }
            break;
        }

        case KILN_IR_OP_SLOT_ALLOC:
            if (in->a) {
                ir_sb_printf(sb, "  store %s %s, %s* %%slot_%u, align %u\n",
                             air_ll_type(in->type), av, air_ll_type(in->type),
                             in->imm_u32, air_type_align(in->type));
            }
            break;

        case KILN_IR_OP_SLOT_LOAD: {
            enum kiln_ir_type st = slot_types ? slot_types[in->imm_u32] : in->type;
            ir_sb_printf(sb, "  %s = load %s, %s* %%slot_%u, align %u\n",
                         dv, air_ll_type(st), air_ll_type(st),
                         in->imm_u32, air_type_align(st));
            break;
        }

        case KILN_IR_OP_SLOT_STORE: {
            enum kiln_ir_type st = slot_types ? slot_types[in->imm_u32] : k->insts[in->a - 1u].type;
            ir_sb_printf(sb, "  store %s %s, %s* %%slot_%u, align %u\n",
                         air_ll_type(st), av, air_ll_type(st),
                         in->imm_u32, air_type_align(st));
            break;
        }

        case KILN_IR_OP_IF_BEGIN: {
            if (cf_sp >= IR_MAX_CF_DEPTH) {
                ir_diag_set(diag, in->line, 0, "AIR backend: control flow nesting exceeded");
                free(slot_types);
                return -EINVAL;
            }
            uint32_t id = ++label_seq;
            cf[cf_sp].is_loop = 0;
            cf[cf_sp].has_else = 0;
            cf[cf_sp].closed = 0;
            cf[cf_sp].id = id;
            cf_sp++;
            ir_sb_printf(sb, "  br i1 %s, label %%if_then_%u, label %%if_else_%u\n", av, id, id);
            ir_sb_printf(sb, "if_then_%u:\n", id);
            block_terminated = 0;
            break;
        }

        case KILN_IR_OP_IF_ELSE: {
            if (cf_sp == 0u || cf[cf_sp - 1u].is_loop) {
                free(slot_types);
                return -EINVAL;
            }
            uint32_t id = cf[cf_sp - 1u].id;
            cf[cf_sp - 1u].has_else = 1;
            if (!block_terminated) ir_sb_printf(sb, "  br label %%if_end_%u\n", id);
            ir_sb_printf(sb, "if_else_%u:\n", id);
            block_terminated = 0;
            break;
        }

        case KILN_IR_OP_IF_END: {
            if (cf_sp == 0u || cf[cf_sp - 1u].is_loop) {
                free(slot_types);
                return -EINVAL;
            }
            uint32_t id = cf[cf_sp - 1u].id;
            int has_else = cf[cf_sp - 1u].has_else;
            cf_sp--;
            if (!block_terminated) ir_sb_printf(sb, "  br label %%if_end_%u\n", id);
            if (!has_else) {
                ir_sb_printf(sb, "if_else_%u:\n", id);
                ir_sb_printf(sb, "  br label %%if_end_%u\n", id);
            }
            ir_sb_printf(sb, "if_end_%u:\n", id);
            block_terminated = 0;
            break;
        }

        case KILN_IR_OP_LOOP_BEGIN: {
            if (cf_sp >= IR_MAX_CF_DEPTH) {
                free(slot_types);
                return -EINVAL;
            }
            uint32_t id = ++label_seq;
            cf[cf_sp].is_loop = 1;
            cf[cf_sp].has_else = 0;
            cf[cf_sp].closed = 0;
            cf[cf_sp].id = id;
            cf_sp++;
            ir_sb_printf(sb, "  br label %%loop_hdr_%u\n", id);
            ir_sb_printf(sb, "loop_hdr_%u:\n", id);
            block_terminated = 0;
            break;
        }

        case KILN_IR_OP_LOOP_COND: {
            uint32_t id = cf[cf_sp - 1u].id;
            ir_sb_printf(sb, "  br i1 %s, label %%loop_body_%u, label %%loop_exit_%u\n", av, id, id);
            ir_sb_printf(sb, "loop_body_%u:\n", id);
            block_terminated = 0;
            break;
        }

        case KILN_IR_OP_LOOP_BREAK: {
            for (int f = (int)cf_sp - 1; f >= 0; --f) {
                if (cf[f].is_loop) {
                    ir_sb_printf(sb, "  br label %%loop_exit_%u\n", cf[f].id);
                    block_terminated = 1;
                    break;
                }
            }
            break;
        }

        case KILN_IR_OP_LOOP_CONTINUE: {
            for (int f = (int)cf_sp - 1; f >= 0; --f) {
                if (cf[f].is_loop) {
                    ir_sb_printf(sb, "  br label %%loop_step_%u\n", cf[f].id);
                    block_terminated = 1;
                    break;
                }
            }
            break;
        }

        case KILN_IR_OP_LOOP_STEP: {
            uint32_t id = cf[cf_sp - 1u].id;
            cf[cf_sp - 1u].has_else = 1; /* mark explicit step emitted */
            if (!block_terminated) ir_sb_printf(sb, "  br label %%loop_step_%u\n", id);
            ir_sb_printf(sb, "loop_step_%u:\n", id);
            block_terminated = 0;
            break;
        }

        case KILN_IR_OP_LOOP_END: {
            if (cf_sp == 0u || !cf[cf_sp - 1u].is_loop) {
                free(slot_types);
                return -EINVAL;
            }
            uint32_t id = cf[cf_sp - 1u].id;
            int has_step = cf[cf_sp - 1u].has_else;
            cf_sp--;
            if (!has_step) {
                if (!block_terminated) ir_sb_printf(sb, "  br label %%loop_step_%u\n", id);
                ir_sb_printf(sb, "loop_step_%u:\n", id);
                block_terminated = 0;
            }
            if (!block_terminated) ir_sb_printf(sb, "  br label %%loop_hdr_%u\n", id);
            ir_sb_printf(sb, "loop_exit_%u:\n", id);
            block_terminated = 0;
            break;
        }

        default:
            ir_diag_set(diag, in->line, 0, "AIR backend: unsupported IR opcode %u", (unsigned)in->op);
            free(slot_types);
            return -ENOTSUP;
        }
    }

    if (!block_terminated) {
        ir_sb_append(sb, "  ret void\n");
    }
    ir_sb_append(sb, "}\n");
    free(slot_types);
    return sb->oom ? -ENOMEM : 0;
}

int kiln_ir_emit_air(const kiln_ir_module *mod, const char *target,
                     char **out_air_ll, struct kiln_ir_diag *diag) {
    if (!mod || !out_air_ll) return -EINVAL;
    *out_air_ll = NULL;
    if (target && !air_target_supported(target)) {
        ir_diag_set(diag, 0, 0, "AIR backend: unsupported target '%s'", target);
        return -EINVAL;
    }
    int vrc = kiln_ir_verify(mod, diag);
    if (vrc != 0) return vrc;

    struct ir_strbuf sb;
    ir_sb_init(&sb);

    ir_sb_append(&sb,
        "; ModuleID = 'kiln_ir_module'\n"
        "source_filename = \"kiln_ir_module.metal\"\n"
        "target datalayout = \"e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-"
        "f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-"
        "v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32\"\n"
        "target triple = \"air64_v28-apple-macosx26.0.0\"\n");

    struct air_intr_uses intr;
    memset(&intr, 0, sizeof(intr));

    for (uint32_t ki = 0; ki < mod->kernel_count; ++ki) {
        int rc = emit_kernel_air(mod->kernels[ki], &sb, &intr, diag);
        if (rc != 0) {
            ir_sb_free(&sb);
            return rc;
        }
    }

    /* Emit only referenced AIR intrinsic declarations */
    ir_sb_append(&sb, "\n");
    if (intr.fma_f32)
        ir_sb_append(&sb, "declare float @air.fma.f32(float, float, float) local_unnamed_addr #1\n");
    if (intr.fabs_f32)
        ir_sb_append(&sb, "declare float @air.fabs.f32(float) local_unnamed_addr #1\n");
    if (intr.sqrt_f32)
        ir_sb_append(&sb, "declare float @air.fast_sqrt.f32(float) local_unnamed_addr #1\n");
    if (intr.rsq_f32)
        ir_sb_append(&sb, "declare float @air.fast_rsqrt.f32(float) local_unnamed_addr #1\n");
    if (intr.exp2_f32)
        ir_sb_append(&sb, "declare float @air.fast_exp2.f32(float) local_unnamed_addr #1\n");
    if (intr.log2_f32)
        ir_sb_append(&sb, "declare float @air.fast_log2.f32(float) local_unnamed_addr #1\n");
    if (intr.barrier)
        ir_sb_append(&sb, "declare void @air.wg.barrier(i32, i32) local_unnamed_addr #2\n");
    if (intr.simd_sum_f32)
        ir_sb_append(&sb, "declare float @air.simd_sum.f32(float) local_unnamed_addr #2\n");
    if (intr.simd_max_f32)
        ir_sb_append(&sb, "declare float @air.simd_max.f32(float) local_unnamed_addr #2\n");
    if (intr.simd_shuffle_f32)
        ir_sb_append(&sb, "declare float @air.simd_shuffle.f32(float, i16) local_unnamed_addr #2\n");
    if (intr.simd_shuffle_i32)
        ir_sb_append(&sb, "declare i32 @air.simd_shuffle.i32(i32, i16) local_unnamed_addr #2\n");

    /* Standard AIR function attribute groups */
    ir_sb_append(&sb,
        "\nattributes #0 = { convergent mustprogress nounwind willreturn \"approx-func-fp-math\"=\"true\" "
        "\"frame-pointer\"=\"all\" \"no-builtins\" \"no-infs-fp-math\"=\"true\" \"no-nans-fp-math\"=\"true\" "
        "\"no-signed-zeros-fp-math\"=\"true\" \"no-trapping-math\"=\"true\" \"unsafe-fp-math\"=\"true\" }\n"
        "attributes #1 = { mustprogress nofree nosync nounwind readnone willreturn }\n"
        "attributes #2 = { convergent mustprogress nounwind willreturn }\n"
        "attributes #3 = { nounwind readnone willreturn }\n"
        "attributes #4 = { convergent nounwind willreturn }\n");

    /* Emit AIR module metadata: !llvm.module.flags, !air.kernel, !air.version, !air.language_version */
    uint32_t md = 0;
    ir_sb_append(&sb, "\n!llvm.module.flags = !{!0, !1, !2, !3, !4, !5, !6, !7, !8}\n");
    md = 9;

    /* Reserve kernel metadata node IDs */
    uint32_t *k_md_ids = calloc(mod->kernel_count ? mod->kernel_count : 1u, sizeof(uint32_t));
    if (!k_md_ids) { ir_sb_free(&sb); return -ENOMEM; }

    /* Compute metadata layout: for each kernel:
     *   k_node = md
     *   empty_node = md + 1
     *   args_list = md + 2
     *   arg[0..P+2] = md + 3 .. md + 3 + P + 2
     */
    for (uint32_t ki = 0; ki < mod->kernel_count; ++ki) {
        k_md_ids[ki] = md;
        md += 3u + mod->kernels[ki]->param_count + 3u;
    }
    uint32_t md_opt0 = md++;
    uint32_t md_opt1 = md++;
    uint32_t md_ident = md++;
    uint32_t md_airver = md++;
    uint32_t md_langver = md++;

    ir_sb_append(&sb, "!air.kernel = !{");
    for (uint32_t ki = 0; ki < mod->kernel_count; ++ki) {
        if (ki > 0u) ir_sb_append(&sb, ", ");
        ir_sb_printf(&sb, "!%u", k_md_ids[ki]);
    }
    ir_sb_append(&sb, "}\n");
    ir_sb_printf(&sb, "!air.compile_options = !{!%u, !%u}\n", md_opt0, md_opt1);
    ir_sb_printf(&sb, "!llvm.ident = !{!%u}\n", md_ident);
    ir_sb_printf(&sb, "!air.version = !{!%u}\n", md_airver);
    ir_sb_printf(&sb, "!air.language_version = !{!%u}\n\n", md_langver);

    ir_sb_append(&sb,
        "!0 = !{i32 2, !\"SDK Version\", [2 x i32] [i32 26, i32 5]}\n"
        "!1 = !{i32 1, !\"wchar_size\", i32 4}\n"
        "!2 = !{i32 7, !\"frame-pointer\", i32 2}\n"
        "!3 = !{i32 7, !\"air.max_device_buffers\", i32 31}\n"
        "!4 = !{i32 7, !\"air.max_constant_buffers\", i32 31}\n"
        "!5 = !{i32 7, !\"air.max_threadgroup_buffers\", i32 31}\n"
        "!6 = !{i32 7, !\"air.max_textures\", i32 128}\n"
        "!7 = !{i32 7, !\"air.max_read_write_textures\", i32 8}\n"
        "!8 = !{i32 7, !\"air.max_samplers\", i32 16}\n");

    for (uint32_t ki = 0; ki < mod->kernel_count; ++ki) {
        const kiln_ir_kernel *k = mod->kernels[ki];
        uint32_t kn = k_md_ids[ki];
        uint32_t en = kn + 1u;
        uint32_t an = kn + 2u;
        uint32_t first_arg = kn + 3u;
        uint32_t total_args = k->param_count + 3u;

        /* !kn = !{void (<param types>)* @kname, !en, !an} */
        ir_sb_printf(&sb, "!%u = !{void (", kn);
        for (uint32_t i = 0; i < k->param_count; ++i) {
            const struct ir_param *p = &k->params[i];
            if (i > 0u) ir_sb_append(&sb, ", ");
            if (p->type == KILN_IR_PTR_GLOBAL)
                ir_sb_printf(&sb, "%s addrspace(1)*", air_ll_type(p->elem_type));
            else
                ir_sb_printf(&sb, "%s addrspace(2)*", air_ll_type(p->type));
        }
        if (k->param_count > 0u) ir_sb_append(&sb, ", ");
        ir_sb_printf(&sb, "<3 x i32>, <3 x i32>, <3 x i32>)* @%s, !%u, !%u}\n", k->name, en, an);
        ir_sb_printf(&sb, "!%u = !{}\n", en);
        ir_sb_printf(&sb, "!%u = !{", an);
        for (uint32_t i = 0; i < total_args; ++i) {
            if (i > 0u) ir_sb_append(&sb, ", ");
            ir_sb_printf(&sb, "!%u", first_arg + i);
        }
        ir_sb_append(&sb, "}\n");

        for (uint32_t i = 0; i < k->param_count; ++i) {
            const struct ir_param *p = &k->params[i];
            if (p->type == KILN_IR_PTR_GLOBAL) {
                uint32_t esz = air_type_align(p->elem_type);
                ir_sb_printf(&sb,
                    "!%u = !{i32 %u, !\"air.buffer\", !\"air.location_index\", i32 %u, i32 1, "
                    "!\"%s\", !\"air.address_space\", i32 1, !\"air.arg_type_size\", i32 %u, "
                    "!\"air.arg_type_align_size\", i32 %u, !\"air.arg_type_name\", !\"%s\", "
                    "!\"air.arg_name\", !\"%s\"}\n",
                    first_arg + i, i, i,
                    p->is_const ? "air.read" : "air.read_write",
                    esz, esz, air_msl_type_name(p->elem_type), p->name);
            } else {
                uint32_t sz = air_type_align(p->type);
                ir_sb_printf(&sb,
                    "!%u = !{i32 %u, !\"air.buffer\", !\"air.buffer_size\", i32 %u, "
                    "!\"air.location_index\", i32 %u, i32 1, !\"air.read\", "
                    "!\"air.address_space\", i32 2, !\"air.arg_type_size\", i32 %u, "
                    "!\"air.arg_type_align_size\", i32 %u, !\"air.arg_type_name\", !\"%s\", "
                    "!\"air.arg_name\", !\"%s\"}\n",
                    first_arg + i, i, sz, i, sz, sz, air_msl_type_name(p->type), p->name);
            }
        }
        ir_sb_printf(&sb, "!%u = !{i32 %u, !\"air.threadgroup_position_in_grid\", !\"air.arg_type_name\", !\"uint3\", !\"air.arg_name\", !\"tgid\"}\n",
                     first_arg + k->param_count + 0u, k->param_count + 0u);
        ir_sb_printf(&sb, "!%u = !{i32 %u, !\"air.thread_position_in_threadgroup\", !\"air.arg_type_name\", !\"uint3\", !\"air.arg_name\", !\"tid\"}\n",
                     first_arg + k->param_count + 1u, k->param_count + 1u);
        ir_sb_printf(&sb, "!%u = !{i32 %u, !\"air.threads_per_threadgroup\", !\"air.arg_type_name\", !\"uint3\", !\"air.arg_name\", !\"tgsz\"}\n",
                     first_arg + k->param_count + 2u, k->param_count + 2u);
    }

    ir_sb_printf(&sb, "!%u = !{!\"air.compile.denorms_disable\"}\n", md_opt0);
    ir_sb_printf(&sb, "!%u = !{!\"air.compile.fast_math_enable\"}\n", md_opt1);
    ir_sb_printf(&sb, "!%u = !{!\"kiln_ir Apple LLVM-AIR 2.8 Emitter\"}\n", md_ident);
    ir_sb_printf(&sb, "!%u = !{i32 2, i32 8, i32 0}\n", md_airver);
    ir_sb_printf(&sb, "!%u = !{!\"Metal\", i32 4, i32 0, i32 0}\n", md_langver);

    free(k_md_ids);
    *out_air_ll = ir_sb_take(&sb);
    return *out_air_ll ? 0 : -ENOMEM;
}

int kiln_ir_compile_air(const kiln_ir_module *mod, const char *target,
                        unsigned char **out_metallib, size_t *out_size,
                        char **out_air_ll, struct kiln_ir_diag *diag) {
    if (!mod || !out_metallib || !out_size) return -EINVAL;
    *out_metallib = NULL;
    *out_size = 0;
    if (out_air_ll) *out_air_ll = NULL;

    char *air_ll = NULL;
    int rc = kiln_ir_emit_air(mod, target ? target : "air64", &air_ll, diag);
    if (rc != 0) return rc;

    const char **knames = calloc(mod->kernel_count ? mod->kernel_count : 1u, sizeof(char *));
    if (!knames) { free(air_ll); return -ENOMEM; }
    for (uint32_t i = 0; i < mod->kernel_count; ++i) knames[i] = mod->kernels[i]->name;

    char err_log[512];
    err_log[0] = '\0';
    uint8_t *mlib = NULL;
    size_t mlib_sz = 0;
    rc = kiln_apple_air_ll_to_metallib(air_ll, strlen(air_ll), knames, mod->kernel_count,
                                       &mlib, &mlib_sz, err_log, sizeof(err_log));
    free(knames);
    if (rc != 0) {
        ir_diag_set(diag, 0, 0, "AIR->metallib failed: %.120s",
                    err_log[0] ? err_log : "air-as unavailable");
        free(air_ll);
        return rc;
    }

    *out_metallib = mlib;
    *out_size = mlib_sz;
    if (out_air_ll) *out_air_ll = air_ll;
    else free(air_ll);
    return 0;
}

int kiln_ir_compile_source_air(const char *source, const char *target,
                               unsigned char **out_metallib, size_t *out_size,
                               char **out_air_ll, struct kiln_ir_diag *diag) {
    if (!source || !out_metallib || !out_size) return -EINVAL;
    kiln_ir_module *mod = NULL;
    int rc = kiln_ir_parse_source(source, &mod, diag);
    if (rc != 0) return rc;
    rc = kiln_ir_optimize(mod);
    if (rc == 0) {
        rc = kiln_ir_compile_air(mod, target, out_metallib, out_size, out_air_ll, diag);
    }
    kiln_ir_module_destroy(mod);
    return rc;
}
