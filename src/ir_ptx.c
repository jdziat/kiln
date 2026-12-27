/* SPDX-License-Identifier: MIT */
/* Cleanroom libkiln_ir -> NVIDIA PTX 8.8 backend targeting DGX Spark
 * (GB10, sm_121 / sm_121a) and Ampere/Ada/Hopper/Blackwell GPUs.
 * Pure ISO C11, zero LLVM / nvcc / CUDA Toolkit dependencies. */
#include "ir_internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int ptx_target_supported(const char *target, const char **out_ver) {
    if (!target || strncmp(target, "sm_", 3) != 0) return 0;
    const char *p = target + 3;
    if (!isdigit((unsigned char)*p)) return 0;
    int sm = 0;
    while (isdigit((unsigned char)*p)) { sm = sm * 10 + (*p - '0'); ++p; }
    if (*p == 'a' || *p == 'f') ++p;
    if (*p != '\0') return 0;
    if (sm < 80) return 0;
    if (out_ver) *out_ver = (sm >= 120) ? "8.8" : ((sm >= 90) ? "8.4" : "8.0");
    return 1;
}

static const char *ptx_val_reg(const kiln_ir_kernel *k, kiln_ir_val v, char buf[32]) {
    if (!v || v > k->inst_count) { snprintf(buf, 32, "%%r0"); return buf; }
    enum kiln_ir_type t = k->insts[v - 1u].type;
    switch (t) {
    case KILN_IR_BOOL:       snprintf(buf, 32, "%%p%u", v); break;
    case KILN_IR_F32:        snprintf(buf, 32, "%%f%u", v); break;
    case KILN_IR_I64:
    case KILN_IR_U64:
    case KILN_IR_PTR_GLOBAL: snprintf(buf, 32, "%%rd%u", v); break;
    default:                 snprintf(buf, 32, "%%r%u", v); break;
    }
    return buf;
}

static const char *ptx_slot_reg(enum kiln_ir_type t, uint32_t slot_id, char buf[32]) {
    switch (t) {
    case KILN_IR_BOOL:       snprintf(buf, 32, "%%ps_%u", slot_id); break;
    case KILN_IR_F32:        snprintf(buf, 32, "%%fs_%u", slot_id); break;
    case KILN_IR_I64:
    case KILN_IR_U64:
    case KILN_IR_PTR_GLOBAL: snprintf(buf, 32, "%%rds_%u", slot_id); break;
    default:                 snprintf(buf, 32, "%%rs_%u", slot_id); break;
    }
    return buf;
}

static const char *ptx_reg_type_decl(enum kiln_ir_type t) {
    switch (t) {
    case KILN_IR_BOOL:       return ".pred";
    case KILN_IR_F32:        return ".f32";
    case KILN_IR_I64:        return ".s64";
    case KILN_IR_U64:
    case KILN_IR_PTR_GLOBAL: return ".u64";
    case KILN_IR_I32:
    case KILN_IR_I8:         return ".s32";
    default:                 return ".u32";
    }
}

static const char *ptx_cmp_type(enum kiln_ir_type t) {
    switch (t) {
    case KILN_IR_F32:        return "f32";
    case KILN_IR_I32:
    case KILN_IR_I8:         return "s32";
    case KILN_IR_I64:        return "s64";
    case KILN_IR_U64:
    case KILN_IR_PTR_GLOBAL: return "u64";
    default:                 return "u32";
    }
}

static const char *ptx_cmp_op(enum kiln_ir_op op) {
    switch (op) {
    case KILN_IR_OP_CMP_EQ: return "eq";
    case KILN_IR_OP_CMP_NE: return "ne";
    case KILN_IR_OP_CMP_LT: return "lt";
    case KILN_IR_OP_CMP_LE: return "le";
    case KILN_IR_OP_CMP_GT: return "gt";
    case KILN_IR_OP_CMP_GE: return "ge";
    default:                return "eq";
    }
}

/* Emit address calculation into %rd_t0 = base_ptr + (uint64_t)elem_idx * elem_bytes */
static void emit_addr_calc(struct ir_strbuf *sb, const kiln_ir_kernel *k,
                           const char *base_reg, kiln_ir_val idx_val, uint32_t elem_bytes) {
    char ir[32];
    ptx_val_reg(k, idx_val, ir);
    enum kiln_ir_type it = k->insts[idx_val - 1u].type;
    if (it == KILN_IR_U64 || it == KILN_IR_I64) {
        if (elem_bytes == 1u) {
            ir_sb_printf(sb, "    add.u64 %%rd_t0, %s, %s;\n", base_reg, ir);
        } else {
            ir_sb_printf(sb, "    mul.lo.u64 %%rd_t1, %s, %u;\n", ir, elem_bytes);
            ir_sb_printf(sb, "    add.u64 %%rd_t0, %s, %%rd_t1;\n", base_reg);
        }
    } else if (it == KILN_IR_I32) {
        ir_sb_printf(sb, "    cvt.s64.s32 %%rd_t1, %s;\n", ir);
        if (elem_bytes > 1u)
            ir_sb_printf(sb, "    mul.lo.u64 %%rd_t1, %%rd_t1, %u;\n", elem_bytes);
        ir_sb_printf(sb, "    add.u64 %%rd_t0, %s, %%rd_t1;\n", base_reg);
    } else {
        ir_sb_printf(sb, "    mad.wide.u32 %%rd_t0, %s, %u, %s;\n", ir, elem_bytes, base_reg);
    }
}

struct ptx_cf_frame {
    int is_loop;
    int has_else;
    int is_uniform;
    uint32_t id;
};

static int emit_kernel_ptx(const kiln_ir_kernel *k, struct ir_strbuf *sb,
                           struct kiln_ir_diag *diag) {
    /* Kernel entry signature */
    ir_sb_printf(sb, ".visible .entry %s(\n", k->name);
    for (uint32_t i = 0; i < k->param_count; ++i) {
        const struct ir_param *p = &k->params[i];
        const char *pt = (p->size == 8u) ? ".u64" : ((p->type == KILN_IR_F32) ? ".f32" : ".u32");
        ir_sb_printf(sb, "    .param %s p_%s%s\n", pt, p->name,
                     (i + 1u < k->param_count) ? "," : "");
    }
    ir_sb_append(sb, ")\n");
    uint32_t maxntid = k->wg_x * k->wg_y * k->wg_z;
    if (maxntid > 0u && maxntid <= 1024u) {
        ir_sb_printf(sb, ".maxntid %u, %u, %u\n", k->wg_x, k->wg_y, k->wg_z);
    }
    ir_sb_append(sb, "{\n");

    /* Shared memory declarations */
    for (uint32_t i = 0; i < k->shared_count; ++i) {
        const struct ir_shared *sh = &k->shared[i];
        ir_sb_printf(sb, "    .shared .align 16 .b8 sh_%s[%u];\n", sh->name, sh->byte_size);
    }

    /* Scratch registers */
    ir_sb_append(sb,
        "    .reg .pred %p_t0, %p_t1;\n"
        "    .reg .b16  %h_t0, %h_t1;\n"
        "    .reg .u32  %r_t0, %r_t1, %r_t2, %r_t3, %r_t4, %r_t5, %r_t6, %r_t7;\n"
        "    .reg .s32  %rs_t0, %rs_t1;\n"
        "    .reg .u64  %rd_t0, %rd_t1, %rd_t2, %rd_t3;\n"
        "    .reg .f32  %f_t0, %f_t1, %f_t2, %f_t3;\n");

    /* Track slot types */
    enum kiln_ir_type *slot_types = NULL;
    if (k->slot_count > 0u) {
        slot_types = calloc(k->slot_count, sizeof(*slot_types));
        if (!slot_types) return -ENOMEM;
    }

    /* Declare SSA value registers */
    for (uint32_t i = 0; i < k->inst_count; ++i) {
        const struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        kiln_ir_val v = i + 1u;
        if (in->op == KILN_IR_OP_SLOT_ALLOC) {
            if (in->imm_u32 < k->slot_count) slot_types[in->imm_u32] = in->type;
            if (in->type == KILN_IR_F32X8) {
                for (unsigned j = 0; j < 8u; ++j)
                    ir_sb_printf(sb, "    .reg .f32 %%fs_%u_%u;\n", in->imm_u32, j);
            } else if (in->type == KILN_IR_F16X16) {
                for (unsigned j = 0; j < 4u; ++j)
                    ir_sb_printf(sb, "    .reg .b32 %%rs_%u_%u;\n", in->imm_u32, j);
            } else if (in->type == KILN_IR_F32X4) {
                for (unsigned j = 0; j < 4u; ++j)
                    ir_sb_printf(sb, "    .reg .f32 %%fs_%u_%u;\n", in->imm_u32, j);
            } else if (in->type == KILN_IR_U32X4) {
                for (unsigned j = 0; j < 4u; ++j)
                    ir_sb_printf(sb, "    .reg .u32 %%rs_%u_%u;\n", in->imm_u32, j);
            } else {
                char sr[32];
                ptx_slot_reg(in->type, in->imm_u32, sr);
                ir_sb_printf(sb, "    .reg %s %s;\n", ptx_reg_type_decl(in->type), sr);
            }
            continue;
        }
        if (in->type == KILN_IR_VOID) continue;
        if (in->type == KILN_IR_F32X8) {
            for (unsigned j = 0; j < 8u; ++j)
                ir_sb_printf(sb, "    .reg .f32 %%f%u_%u;\n", v, j);
        } else if (in->type == KILN_IR_F16X16) {
            for (unsigned j = 0; j < 4u; ++j)
                ir_sb_printf(sb, "    .reg .b32 %%r%u_%u;\n", v, j);
        } else if (in->type == KILN_IR_F32X4) {
            for (unsigned j = 0; j < 4u; ++j)
                ir_sb_printf(sb, "    .reg .f32 %%f%u_%u;\n", v, j);
        } else if (in->type == KILN_IR_U32X4) {
            for (unsigned j = 0; j < 4u; ++j)
                ir_sb_printf(sb, "    .reg .u32 %%r%u_%u;\n", v, j);
        } else {
            char vr[32];
            ptx_val_reg(k, v, vr);
            ir_sb_printf(sb, "    .reg %s %s;\n", ptx_reg_type_decl(in->type), vr);
        }
    }

    /* Emit body instructions */
    struct ptx_cf_frame cf[IR_MAX_CF_DEPTH];
    uint32_t cf_sp = 0u;
    uint32_t label_seq = 0u;

    for (uint32_t i = 0; i < k->inst_count; ++i) {
        const struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        kiln_ir_val v = i + 1u;
        char dr[32], ar[32], br[32], cr[32];
        ptx_val_reg(k, v, dr);
        ptx_val_reg(k, in->a, ar);
        ptx_val_reg(k, in->b, br);
        ptx_val_reg(k, in->c, cr);

        switch (in->op) {
        case KILN_IR_OP_NOP:
            break;

        case KILN_IR_OP_PARAM: {
            const struct ir_param *p = &k->params[in->imm_u32];
            const char *pt = (p->size == 8u) ? "u64" : ((p->type == KILN_IR_F32) ? "f32" : "u32");
            ir_sb_printf(sb, "    ld.param.%s %s, [p_%s];\n", pt, dr, p->name);
            break;
        }

        case KILN_IR_OP_CONST_I32: {
            int32_t sv;
            memcpy(&sv, &in->imm_u32, sizeof(sv));
            ir_sb_printf(sb, "    mov.s32 %s, %d;\n", dr, sv);
            break;
        }
        case KILN_IR_OP_CONST_U32:
            ir_sb_printf(sb, "    mov.u32 %s, %uU;\n", dr, in->imm_u32);
            break;
        case KILN_IR_OP_CONST_U64: {
            uint64_t uv = ((uint64_t)in->imm2_u32 << 32) | (uint64_t)in->imm_u32;
            ir_sb_printf(sb, "    mov.u64 %s, %lluU;\n", dr, (unsigned long long)uv);
            break;
        }
        case KILN_IR_OP_CONST_F32:
            ir_sb_printf(sb, "    mov.f32 %s, 0F%08x;\n", dr, in->imm_u32);
            break;

        case KILN_IR_OP_BUILTIN: {
            const char *sreg = "%tid.x";
            switch (in->imm_u32) {
            case KILN_IR_BUILTIN_WORKGROUP_ID_X:   sreg = "%ctaid.x"; break;
            case KILN_IR_BUILTIN_WORKGROUP_ID_Y:   sreg = "%ctaid.y"; break;
            case KILN_IR_BUILTIN_WORKGROUP_ID_Z:   sreg = "%ctaid.z"; break;
            case KILN_IR_BUILTIN_LANE_ID_X:        sreg = "%tid.x"; break;
            case KILN_IR_BUILTIN_LANE_ID_Y:        sreg = "%tid.y"; break;
            case KILN_IR_BUILTIN_LANE_ID_Z:        sreg = "%tid.z"; break;
            case KILN_IR_BUILTIN_WORKGROUP_SIZE_X: sreg = "%ntid.x"; break;
            case KILN_IR_BUILTIN_WORKGROUP_SIZE_Y: sreg = "%ntid.y"; break;
            case KILN_IR_BUILTIN_WORKGROUP_SIZE_Z: sreg = "%ntid.z"; break;
            default: break;
            }
            ir_sb_printf(sb, "    mov.u32 %s, %s;\n", dr, sreg);
            break;
        }

        case KILN_IR_OP_CAST: {
            enum kiln_ir_type st = k->insts[in->a - 1u].type;
            enum kiln_ir_type dt = in->type;
            if (st == dt) {
                ir_sb_printf(sb, "    mov.%s %s, %s;\n", ptx_cmp_type(dt), dr, ar);
            } else if (dt == KILN_IR_F32) {
                if (st == KILN_IR_I32 || st == KILN_IR_I8)
                    ir_sb_printf(sb, "    cvt.rn.f32.s32 %s, %s;\n", dr, ar);
                else if (st == KILN_IR_U32 || st == KILN_IR_U8)
                    ir_sb_printf(sb, "    cvt.rn.f32.u32 %s, %s;\n", dr, ar);
                else if (st == KILN_IR_I64)
                    ir_sb_printf(sb, "    cvt.rn.f32.s64 %s, %s;\n", dr, ar);
                else if (st == KILN_IR_U64)
                    ir_sb_printf(sb, "    cvt.rn.f32.u64 %s, %s;\n", dr, ar);
                else if (st == KILN_IR_F16) {
                    ir_sb_printf(sb, "    cvt.u16.u32 %%h_t0, %s;\n", ar);
                    ir_sb_printf(sb, "    cvt.f32.f16 %s, %%h_t0;\n", dr);
                } else if (st == KILN_IR_BF16) {
                    ir_sb_printf(sb, "    shl.b32 %%r_t0, %s, 16;\n", ar);
                    ir_sb_printf(sb, "    mov.b32 %s, %%r_t0;\n", dr);
                } else {
                    ir_sb_printf(sb, "    mov.b32 %s, %s;\n", dr, ar);
                }
            } else if (st == KILN_IR_F32) {
                if (dt == KILN_IR_I32 || dt == KILN_IR_I8)
                    ir_sb_printf(sb, "    cvt.rzi.s32.f32 %s, %s;\n", dr, ar);
                else if (dt == KILN_IR_U32 || dt == KILN_IR_U8)
                    ir_sb_printf(sb, "    cvt.rzi.u32.f32 %s, %s;\n", dr, ar);
                else if (dt == KILN_IR_I64)
                    ir_sb_printf(sb, "    cvt.rzi.s64.f32 %s, %s;\n", dr, ar);
                else if (dt == KILN_IR_U64)
                    ir_sb_printf(sb, "    cvt.rzi.u64.f32 %s, %s;\n", dr, ar);
                else if (dt == KILN_IR_F16) {
                    ir_sb_printf(sb, "    cvt.rn.f16.f32 %%h_t0, %s;\n", ar);
                    ir_sb_printf(sb, "    cvt.u32.u16 %s, %%h_t0;\n", dr);
                } else if (dt == KILN_IR_BF16) {
                    ir_sb_printf(sb, "    cvt.rn.bf16.f32 %%h_t0, %s;\n", ar);
                    ir_sb_printf(sb, "    cvt.u32.u16 %s, %%h_t0;\n", dr);
                }
            } else if (dt == KILN_IR_U64 || dt == KILN_IR_I64) {
                const char *dc = (dt == KILN_IR_I64) ? "s64" : "u64";
                if (st == KILN_IR_U64 || st == KILN_IR_I64)
                    ir_sb_printf(sb, "    mov.b64 %s, %s;\n", dr, ar);
                else
                    ir_sb_printf(sb, "    cvt.%s.%s %s, %s;\n", dc, ptx_cmp_type(st), dr, ar);
            } else if (st == KILN_IR_U64 || st == KILN_IR_I64) {
                ir_sb_printf(sb, "    cvt.%s.%s %s, %s;\n", ptx_cmp_type(dt), ptx_cmp_type(st), dr, ar);
            } else if (dt == KILN_IR_U8) {
                ir_sb_printf(sb, "    and.b32 %s, %s, 255;\n", dr, ar);
            } else if (dt == KILN_IR_I8) {
                ir_sb_printf(sb, "    shl.b32 %%r_t0, %s, 24;\n    shr.s32 %s, %%r_t0, 24;\n", ar, dr);
            } else {
                ir_sb_printf(sb, "    mov.b32 %s, %s;\n", dr, ar);
            }
            break;
        }

        case KILN_IR_OP_NEG:
            ir_sb_printf(sb, "    neg.%s %s, %s;\n",
                         in->type == KILN_IR_F32 ? "f32" : (in->type == KILN_IR_I64 ? "s64" : "s32"),
                         dr, ar);
            break;
        case KILN_IR_OP_ABS:
            ir_sb_printf(sb, "    abs.%s %s, %s;\n",
                         in->type == KILN_IR_F32 ? "f32" : (in->type == KILN_IR_I64 ? "s64" : "s32"),
                         dr, ar);
            break;
        case KILN_IR_OP_NOT:
            if (in->type == KILN_IR_BOOL)
                ir_sb_printf(sb, "    not.pred %s, %s;\n", dr, ar);
            else if (in->type == KILN_IR_U64 || in->type == KILN_IR_I64)
                ir_sb_printf(sb, "    not.b64 %s, %s;\n", dr, ar);
            else
                ir_sb_printf(sb, "    not.b32 %s, %s;\n", dr, ar);
            break;
        case KILN_IR_OP_SQRT: ir_sb_printf(sb, "    sqrt.approx.f32 %s, %s;\n", dr, ar); break;
        case KILN_IR_OP_RSQ:  ir_sb_printf(sb, "    rsqrt.approx.f32 %s, %s;\n", dr, ar); break;
        case KILN_IR_OP_EXP2: ir_sb_printf(sb, "    ex2.approx.f32 %s, %s;\n", dr, ar); break;
        case KILN_IR_OP_LOG2: ir_sb_printf(sb, "    lg2.approx.f32 %s, %s;\n", dr, ar); break;
        case KILN_IR_OP_RCP:  ir_sb_printf(sb, "    rcp.approx.f32 %s, %s;\n", dr, ar); break;

        case KILN_IR_OP_ADD:
            ir_sb_printf(sb, "    add.%s %s, %s, %s;\n", ptx_cmp_type(in->type), dr, ar, br);
            break;
        case KILN_IR_OP_SUB:
            ir_sb_printf(sb, "    sub.%s %s, %s, %s;\n", ptx_cmp_type(in->type), dr, ar, br);
            break;
        case KILN_IR_OP_MUL:
            if (in->type == KILN_IR_F32)
                ir_sb_printf(sb, "    mul.f32 %s, %s, %s;\n", dr, ar, br);
            else
                ir_sb_printf(sb, "    mul.lo.%s %s, %s, %s;\n", ptx_cmp_type(in->type), dr, ar, br);
            break;
        case KILN_IR_OP_DIV_F32:
            ir_sb_printf(sb, "    div.approx.f32 %s, %s, %s;\n", dr, ar, br);
            break;
        case KILN_IR_OP_MIN:
            ir_sb_printf(sb, "    min.%s %s, %s, %s;\n", ptx_cmp_type(in->type), dr, ar, br);
            break;
        case KILN_IR_OP_MAX:
            ir_sb_printf(sb, "    max.%s %s, %s, %s;\n", ptx_cmp_type(in->type), dr, ar, br);
            break;
        case KILN_IR_OP_AND:
            ir_sb_printf(sb, "    and.%s %s, %s, %s;\n",
                         in->type == KILN_IR_BOOL ? "pred" : ((in->type == KILN_IR_U64 || in->type == KILN_IR_I64) ? "b64" : "b32"),
                         dr, ar, br);
            break;
        case KILN_IR_OP_OR:
            ir_sb_printf(sb, "    or.%s %s, %s, %s;\n",
                         in->type == KILN_IR_BOOL ? "pred" : ((in->type == KILN_IR_U64 || in->type == KILN_IR_I64) ? "b64" : "b32"),
                         dr, ar, br);
            break;
        case KILN_IR_OP_XOR:
            ir_sb_printf(sb, "    xor.%s %s, %s, %s;\n",
                         in->type == KILN_IR_BOOL ? "pred" : ((in->type == KILN_IR_U64 || in->type == KILN_IR_I64) ? "b64" : "b32"),
                         dr, ar, br);
            break;
        case KILN_IR_OP_SHL:
            if (in->type == KILN_IR_U64 || in->type == KILN_IR_I64) {
                if (k->insts[in->b - 1u].type == KILN_IR_U64 || k->insts[in->b - 1u].type == KILN_IR_I64) {
                    ir_sb_printf(sb, "    cvt.u32.u64 %%r_t0, %s;\n    shl.b64 %s, %s, %%r_t0;\n", br, dr, ar);
                } else {
                    ir_sb_printf(sb, "    shl.b64 %s, %s, %s;\n", dr, ar, br);
                }
            } else {
                ir_sb_printf(sb, "    shl.b32 %s, %s, %s;\n", dr, ar, br);
            }
            break;
        case KILN_IR_OP_SHR: {
            const char *st = (in->type == KILN_IR_I32) ? "s32" :
                             (in->type == KILN_IR_I64) ? "s64" :
                             (in->type == KILN_IR_U64) ? "u64" : "u32";
            if ((in->type == KILN_IR_U64 || in->type == KILN_IR_I64) &&
                (k->insts[in->b - 1u].type == KILN_IR_U64 || k->insts[in->b - 1u].type == KILN_IR_I64)) {
                ir_sb_printf(sb, "    cvt.u32.u64 %%r_t0, %s;\n    shr.%s %s, %s, %%r_t0;\n", br, st, dr, ar);
            } else {
                ir_sb_printf(sb, "    shr.%s %s, %s, %s;\n", st, dr, ar, br);
            }
            break;
        }
        case KILN_IR_OP_FMA:
            ir_sb_printf(sb, "    fma.rn.f32 %s, %s, %s, %s;\n", dr, ar, br, cr);
            break;
        case KILN_IR_OP_SELECT:
            ir_sb_printf(sb, "    selp.%s %s, %s, %s, %s;\n", ptx_cmp_type(in->type), dr, br, cr, ar);
            break;

        case KILN_IR_OP_CMP_EQ:
        case KILN_IR_OP_CMP_NE:
        case KILN_IR_OP_CMP_LT:
        case KILN_IR_OP_CMP_LE:
        case KILN_IR_OP_CMP_GT:
        case KILN_IR_OP_CMP_GE: {
            enum kiln_ir_type ot = k->insts[in->a - 1u].type;
            ir_sb_printf(sb, "    setp.%s.%s %s, %s, %s;\n",
                         ptx_cmp_op(in->op), ptx_cmp_type(ot), dr, ar, br);
            break;
        }

        case KILN_IR_OP_LOAD_GLOBAL: {
            const struct ir_param *p = &k->params[k->insts[in->a - 1u].imm_u32];
            uint32_t eb = ir_type_bytes(p->elem_type);
            emit_addr_calc(sb, k, ar, in->b, eb);
            if (p->elem_type == KILN_IR_F32) {
                ir_sb_printf(sb, "    ld.global.f32 %s, [%%rd_t0];\n", dr);
            } else if (p->elem_type == KILN_IR_F16) {
                ir_sb_printf(sb, "    ld.global.u16 %%h_t0, [%%rd_t0];\n    cvt.f32.f16 %s, %%h_t0;\n", dr);
            } else if (p->elem_type == KILN_IR_BF16) {
                ir_sb_printf(sb, "    ld.global.u16 %%h_t0, [%%rd_t0];\n"
                                 "    cvt.u32.u16 %%r_t0, %%h_t0;\n"
                                 "    shl.b32 %%r_t0, %%r_t0, 16;\n"
                                 "    mov.b32 %s, %%r_t0;\n", dr);
            } else if (p->elem_type == KILN_IR_U8) {
                ir_sb_printf(sb, "    ld.global.u8 %s, [%%rd_t0];\n", dr);
            } else if (p->elem_type == KILN_IR_I8) {
                ir_sb_printf(sb, "    ld.global.s8 %s, [%%rd_t0];\n", dr);
            } else if (p->elem_type == KILN_IR_U64 || p->elem_type == KILN_IR_I64) {
                ir_sb_printf(sb, "    ld.global.%s %s, [%%rd_t0];\n", ptx_cmp_type(p->elem_type), dr);
            } else {
                ir_sb_printf(sb, "    ld.global.%s %s, [%%rd_t0];\n", ptx_cmp_type(p->elem_type), dr);
            }
            break;
        }

        case KILN_IR_OP_STORE_GLOBAL: {
            const struct ir_param *p = &k->params[k->insts[in->a - 1u].imm_u32];
            uint32_t eb = ir_type_bytes(p->elem_type);
            emit_addr_calc(sb, k, ar, in->b, eb);
            if (p->elem_type == KILN_IR_F32) {
                ir_sb_printf(sb, "    st.global.f32 [%%rd_t0], %s;\n", cr);
            } else if (p->elem_type == KILN_IR_F16) {
                ir_sb_printf(sb, "    cvt.rn.f16.f32 %%h_t0, %s;\n    st.global.u16 [%%rd_t0], %%h_t0;\n", cr);
            } else if (p->elem_type == KILN_IR_BF16) {
                ir_sb_printf(sb, "    cvt.rn.bf16.f32 %%h_t0, %s;\n    st.global.u16 [%%rd_t0], %%h_t0;\n", cr);
            } else if (p->elem_type == KILN_IR_U8 || p->elem_type == KILN_IR_I8) {
                ir_sb_printf(sb, "    st.global.u8 [%%rd_t0], %s;\n", cr);
            } else if (p->elem_type == KILN_IR_U64 || p->elem_type == KILN_IR_I64) {
                ir_sb_printf(sb, "    st.global.u64 [%%rd_t0], %s;\n", cr);
            } else {
                ir_sb_printf(sb, "    st.global.u32 [%%rd_t0], %s;\n", cr);
            }
            break;
        }

        case KILN_IR_OP_LOAD_GLOBAL_V4: {
            const struct ir_param *p = &k->params[k->insts[in->a - 1u].imm_u32];
            uint32_t eb = ir_type_bytes(p->elem_type);
            emit_addr_calc(sb, k, ar, in->b, eb);
            if (in->type == KILN_IR_F32X4) {
                ir_sb_printf(sb, "    ld.global.v4.f32 {%%f%u_0, %%f%u_1, %%f%u_2, %%f%u_3}, [%%rd_t0];\n",
                             v, v, v, v);
            } else {
                ir_sb_printf(sb, "    ld.global.v4.u32 {%%r%u_0, %%r%u_1, %%r%u_2, %%r%u_3}, [%%rd_t0];\n",
                             v, v, v, v);
            }
            break;
        }

        case KILN_IR_OP_STORE_GLOBAL_V4: {
            const struct ir_param *p = &k->params[k->insts[in->a - 1u].imm_u32];
            uint32_t eb = ir_type_bytes(p->elem_type);
            emit_addr_calc(sb, k, ar, in->b, eb);
            enum kiln_ir_type vt = k->insts[in->c - 1u].type;
            if (vt == KILN_IR_F32X4) {
                ir_sb_printf(sb, "    st.global.v4.f32 [%%rd_t0], {%%f%u_0, %%f%u_1, %%f%u_2, %%f%u_3};\n",
                             in->c, in->c, in->c, in->c);
            } else {
                ir_sb_printf(sb, "    st.global.v4.u32 [%%rd_t0], {%%r%u_0, %%r%u_1, %%r%u_2, %%r%u_3};\n",
                             in->c, in->c, in->c, in->c);
            }
            break;
        }

        case KILN_IR_OP_LOAD_SHARED: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            uint32_t eb = ir_type_bytes(sh->elem_type);
            ir_sb_printf(sb, "    mov.u64 %%rd_t2, sh_%s;\n", sh->name);
            emit_addr_calc(sb, k, "%rd_t2", in->a, eb);
            if (sh->elem_type == KILN_IR_F32) {
                ir_sb_printf(sb, "    ld.shared.f32 %s, [%%rd_t0];\n", dr);
            } else if (sh->elem_type == KILN_IR_F16) {
                ir_sb_printf(sb, "    ld.shared.u16 %%h_t0, [%%rd_t0];\n    cvt.f32.f16 %s, %%h_t0;\n", dr);
            } else if (sh->elem_type == KILN_IR_BF16) {
                ir_sb_printf(sb, "    ld.shared.u16 %%h_t0, [%%rd_t0];\n"
                                 "    cvt.u32.u16 %%r_t0, %%h_t0;\n"
                                 "    shl.b32 %%r_t0, %%r_t0, 16;\n"
                                 "    mov.b32 %s, %%r_t0;\n", dr);
            } else if (sh->elem_type == KILN_IR_U8) {
                ir_sb_printf(sb, "    ld.shared.u8 %s, [%%rd_t0];\n", dr);
            } else if (sh->elem_type == KILN_IR_I8) {
                ir_sb_printf(sb, "    ld.shared.s8 %s, [%%rd_t0];\n", dr);
            } else {
                ir_sb_printf(sb, "    ld.shared.%s %s, [%%rd_t0];\n", ptx_cmp_type(sh->elem_type), dr);
            }
            break;
        }

        case KILN_IR_OP_STORE_SHARED: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            uint32_t eb = ir_type_bytes(sh->elem_type);
            ir_sb_printf(sb, "    mov.u64 %%rd_t2, sh_%s;\n", sh->name);
            emit_addr_calc(sb, k, "%rd_t2", in->a, eb);
            if (sh->elem_type == KILN_IR_F32) {
                ir_sb_printf(sb, "    st.shared.f32 [%%rd_t0], %s;\n", br);
            } else if (sh->elem_type == KILN_IR_F16) {
                ir_sb_printf(sb, "    cvt.rn.f16.f32 %%h_t0, %s;\n    st.shared.u16 [%%rd_t0], %%h_t0;\n", br);
            } else if (sh->elem_type == KILN_IR_BF16) {
                ir_sb_printf(sb, "    cvt.rn.bf16.f32 %%h_t0, %s;\n    st.shared.u16 [%%rd_t0], %%h_t0;\n", br);
            } else if (sh->elem_type == KILN_IR_U8 || sh->elem_type == KILN_IR_I8) {
                ir_sb_printf(sb, "    st.shared.u8 [%%rd_t0], %s;\n", br);
            } else {
                ir_sb_printf(sb, "    st.shared.u32 [%%rd_t0], %s;\n", br);
            }
            break;
        }

        case KILN_IR_OP_LOAD_SHARED_V4: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            uint32_t eb = ir_type_bytes(sh->elem_type);
            ir_sb_printf(sb, "    mov.u64 %%rd_t2, sh_%s;\n", sh->name);
            emit_addr_calc(sb, k, "%rd_t2", in->a, eb);
            if (in->type == KILN_IR_F32X4) {
                ir_sb_printf(sb, "    ld.shared.v4.f32 {%%f%u_0, %%f%u_1, %%f%u_2, %%f%u_3}, [%%rd_t0];\n",
                             v, v, v, v);
            } else {
                ir_sb_printf(sb, "    ld.shared.v4.u32 {%%r%u_0, %%r%u_1, %%r%u_2, %%r%u_3}, [%%rd_t0];\n",
                             v, v, v, v);
            }
            break;
        }

        case KILN_IR_OP_STORE_SHARED_V4: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            uint32_t eb = ir_type_bytes(sh->elem_type);
            ir_sb_printf(sb, "    mov.u64 %%rd_t2, sh_%s;\n", sh->name);
            emit_addr_calc(sb, k, "%rd_t2", in->a, eb);
            enum kiln_ir_type vt = k->insts[in->b - 1u].type;
            if (vt == KILN_IR_F32X4) {
                ir_sb_printf(sb, "    st.shared.v4.f32 [%%rd_t0], {%%f%u_0, %%f%u_1, %%f%u_2, %%f%u_3};\n",
                             in->b, in->b, in->b, in->b);
            } else {
                ir_sb_printf(sb, "    st.shared.v4.u32 [%%rd_t0], {%%r%u_0, %%r%u_1, %%r%u_2, %%r%u_3};\n",
                             in->b, in->b, in->b, in->b);
            }
            break;
        }

        case KILN_IR_OP_VEC4_MAKE: {
            char dr_d[32];
            ptx_val_reg(k, in->d, dr_d);
            if (in->type == KILN_IR_F32X4) {
                ir_sb_printf(sb, "    mov.f32 %%f%u_0, %s;\n    mov.f32 %%f%u_1, %s;\n"
                                 "    mov.f32 %%f%u_2, %s;\n    mov.f32 %%f%u_3, %s;\n",
                             v, ar, v, br, v, cr, v, dr_d);
            } else {
                ir_sb_printf(sb, "    mov.b32 %%r%u_0, %s;\n    mov.b32 %%r%u_1, %s;\n"
                                 "    mov.b32 %%r%u_2, %s;\n    mov.b32 %%r%u_3, %s;\n",
                             v, ar, v, br, v, cr, v, dr_d);
            }
            break;
        }

        case KILN_IR_OP_VEC4_EXTRACT:
            if (in->type == KILN_IR_F32)
                ir_sb_printf(sb, "    mov.f32 %s, %%f%u_%u;\n", dr, in->a, in->imm_u32);
            else
                ir_sb_printf(sb, "    mov.u32 %s, %%r%u_%u;\n", dr, in->a, in->imm_u32);
            break;

        case KILN_IR_OP_ATOMIC_ADD_U32:
            emit_addr_calc(sb, k, ar, in->b, 4u);
            ir_sb_printf(sb, "    atom.global.add.u32 %s, [%%rd_t0], %s;\n", dr, cr);
            break;

        case KILN_IR_OP_BARRIER:
            ir_sb_append(sb, "    bar.sync 0;\n");
            break;

        case KILN_IR_OP_WAVE_SHUFFLE:
            if (in->type == KILN_IR_F32) {
                ir_sb_printf(sb, "    mov.b32 %%r_t0, %s;\n"
                                 "    shfl.sync.idx.b32 %%r_t1, %%r_t0, %s, 0x1f, 0xffffffff;\n"
                                 "    mov.b32 %s, %%r_t1;\n", ar, br, dr);
            } else {
                ir_sb_printf(sb, "    shfl.sync.idx.b32 %s, %s, %s, 0x1f, 0xffffffff;\n", dr, ar, br);
            }
            break;

        case KILN_IR_OP_WAVE_REDUCE_SUM:
        case KILN_IR_OP_WAVE_REDUCE_MAX: {
            const char *rop = (in->op == KILN_IR_OP_WAVE_REDUCE_SUM) ? "add.f32" : "max.f32";
            ir_sb_printf(sb, "    mov.f32 %s, %s;\n", dr, ar);
            static const unsigned deltas[5] = { 16u, 8u, 4u, 2u, 1u };
            for (int d = 0; d < 5; ++d) {
                ir_sb_printf(sb,
                    "    mov.b32 %%r_t0, %s;\n"
                    "    shfl.sync.bfly.b32 %%r_t1, %%r_t0, %u, 0x1f, 0xffffffff;\n"
                    "    mov.b32 %%f_t0, %%r_t1;\n"
                    "    %s %s, %s, %%f_t0;\n",
                    dr, deltas[d], rop, dr, dr);
            }
            break;
        }

        case KILN_IR_OP_DOT4_I32_I8:
            ir_sb_printf(sb, "    dp4a.s32.s32 %s, %s, %s, %s;\n", dr, ar, br, cr);
            break;
        case KILN_IR_OP_DOT4_U32_U8:
            ir_sb_printf(sb, "    dp4a.u32.u32 %s, %s, %s, %s;\n", dr, ar, br, cr);
            break;

        case KILN_IR_OP_DOT2_F32_F16:
            ir_sb_printf(sb,
                "    cvt.u16.u32 %%h_t0, %s;\n    cvt.f32.f16 %%f_t0, %%h_t0;\n"
                "    cvt.u16.u32 %%h_t1, %s;\n    cvt.f32.f16 %%f_t1, %%h_t1;\n"
                "    fma.rn.f32 %s, %%f_t0, %%f_t1, %s;\n"
                "    shr.u32 %%r_t0, %s, 16;\n    cvt.u16.u32 %%h_t0, %%r_t0;\n    cvt.f32.f16 %%f_t0, %%h_t0;\n"
                "    shr.u32 %%r_t1, %s, 16;\n    cvt.u16.u32 %%h_t1, %%r_t1;\n    cvt.f32.f16 %%f_t1, %%h_t1;\n"
                "    fma.rn.f32 %s, %%f_t0, %%f_t1, %s;\n",
                ar, br, dr, cr, ar, br, dr, dr);
            break;

        case KILN_IR_OP_DOT2_F32_BF16:
            ir_sb_printf(sb,
                "    shl.b32 %%r_t0, %s, 16;\n    mov.b32 %%f_t0, %%r_t0;\n"
                "    shl.b32 %%r_t1, %s, 16;\n    mov.b32 %%f_t1, %%r_t1;\n"
                "    fma.rn.f32 %s, %%f_t0, %%f_t1, %s;\n"
                "    and.b32 %%r_t0, %s, 0xffff0000;\n    mov.b32 %%f_t0, %%r_t0;\n"
                "    and.b32 %%r_t1, %s, 0xffff0000;\n    mov.b32 %%f_t1, %%r_t1;\n"
                "    fma.rn.f32 %s, %%f_t0, %%f_t1, %s;\n",
                ar, br, dr, cr, ar, br, dr, dr);
            break;

        /* ---- 16x16x16 Tensor Core WMMA (2x mma.sync.aligned.m16n8k16) ---- */
        case KILN_IR_OP_FRAG_ZERO_F32X8:
            for (unsigned j = 0; j < 8u; ++j)
                ir_sb_printf(sb, "    mov.f32 %%f%u_%u, 0F00000000;\n", v, j);
            break;

        case KILN_IR_OP_FRAG_SPLAT_F16X16:
            ir_sb_printf(sb,
                "    cvt.rn.f16.f32 %%h_t0, %s;\n"
                "    mov.b32 %%r_t0, {%%h_t0, %%h_t0};\n", ar);
            for (unsigned j = 0; j < 4u; ++j)
                ir_sb_printf(sb, "    mov.u32 %%r%u_%u, %%r_t0;\n", v, j);
            break;

        case KILN_IR_OP_FRAG_SPLAT_BF16X16:
            ir_sb_printf(sb,
                "    cvt.rn.bf16.f32 %%h_t0, %s;\n"
                "    mov.b32 %%r_t0, {%%h_t0, %%h_t0};\n", ar);
            for (unsigned j = 0; j < 4u; ++j)
                ir_sb_printf(sb, "    mov.u32 %%r%u_%u, %%r_t0;\n", v, j);
            break;

        case KILN_IR_OP_FRAG_LOAD_F16X16: {
            /* m16n8k16.row.col unified 16x16 fragment loader:
             *   r0 = (group,   tid*2..+1), r1 = (group+8, tid*2..+1)
             *   r2 = (group,   tid*2+8..), r3 = (group+8, tid*2+8..) */
            ir_sb_printf(sb,
                "    mov.u32 %%r_t0, %%laneid;\n"
                "    shr.u32 %%r_t1, %%r_t0, 2;\n"           /* group = lane >> 2 (0..7) */
                "    and.b32 %%r_t2, %%r_t0, 3;\n"           /* tid   = lane & 3 (0..3) */
                "    shl.b32 %%r_t2, %%r_t2, 1;\n"           /* col0  = tid * 2 */
                "    mad.lo.u32 %%r_t3, %%r_t1, %s, %s;\n"   /* base + group*stride */
                "    add.u32 %%r_t3, %%r_t3, %%r_t2;\n"
                "    mad.wide.u32 %%rd_t0, %%r_t3, 2, %s;\n"
                "    ld.global.u32 %%r%u_0, [%%rd_t0];\n"
                "    ld.global.u32 %%r%u_2, [%%rd_t0+16];\n"
                "    mad.wide.u32 %%rd_t1, %s, 16, %%rd_t0;\n" /* + 8*stride*2 */
                "    ld.global.u32 %%r%u_1, [%%rd_t1];\n"
                "    ld.global.u32 %%r%u_3, [%%rd_t1+16];\n",
                cr, br, ar, v, v, cr, v, v);
            break;
        }

        case KILN_IR_OP_FRAG_LOAD_SHARED_F16X16: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            ir_sb_printf(sb,
                "    mov.u64 %%rd_t2, sh_%s;\n"
                "    mov.u32 %%r_t0, %%laneid;\n"
                "    shr.u32 %%r_t1, %%r_t0, 2;\n"
                "    and.b32 %%r_t2, %%r_t0, 3;\n"
                "    shl.b32 %%r_t2, %%r_t2, 1;\n"
                "    mad.lo.u32 %%r_t3, %%r_t1, %s, %s;\n"
                "    add.u32 %%r_t3, %%r_t3, %%r_t2;\n"
                "    mad.wide.u32 %%rd_t0, %%r_t3, 2, %%rd_t2;\n"
                "    ld.shared.u32 %%r%u_0, [%%rd_t0];\n"
                "    ld.shared.u32 %%r%u_2, [%%rd_t0+16];\n"
                "    mad.wide.u32 %%rd_t1, %s, 16, %%rd_t0;\n"
                "    ld.shared.u32 %%r%u_1, [%%rd_t1];\n"
                "    ld.shared.u32 %%r%u_3, [%%rd_t1+16];\n",
                sh->name, br, ar, v, v, br, v, v);
            break;
        }

        case KILN_IR_OP_WMMA_F32_16X16X16:
        case KILN_IR_OP_WMMA_F32_16X16X16_BF16: {
            const char *dt = (in->op == KILN_IR_OP_WMMA_F32_16X16X16_BF16) ? "bf16" : "f16";
            /* Left 16x8 tile (n=0..7): B = {b0, b2}; Right 16x8 tile (n=8..15): B = {b1, b3} */
            ir_sb_printf(sb,
                "    mma.sync.aligned.m16n8k16.row.col.f32.%s.%s.f32\n"
                "        {%%f%u_0, %%f%u_1, %%f%u_2, %%f%u_3},\n"
                "        {%%r%u_0, %%r%u_1, %%r%u_2, %%r%u_3},\n"
                "        {%%r%u_0, %%r%u_2},\n"
                "        {%%f%u_0, %%f%u_1, %%f%u_2, %%f%u_3};\n"
                "    mma.sync.aligned.m16n8k16.row.col.f32.%s.%s.f32\n"
                "        {%%f%u_4, %%f%u_5, %%f%u_6, %%f%u_7},\n"
                "        {%%r%u_0, %%r%u_1, %%r%u_2, %%r%u_3},\n"
                "        {%%r%u_1, %%r%u_3},\n"
                "        {%%f%u_4, %%f%u_5, %%f%u_6, %%f%u_7};\n",
                dt, dt, v, v, v, v, in->a, in->a, in->a, in->a, in->b, in->b, in->c, in->c, in->c, in->c,
                dt, dt, v, v, v, v, in->a, in->a, in->a, in->a, in->b, in->b, in->c, in->c, in->c, in->c);
            break;
        }

        case KILN_IR_OP_FRAG_STORE_F32X8:
            ir_sb_printf(sb,
                "    mov.u32 %%r_t0, %%laneid;\n"
                "    shr.u32 %%r_t1, %%r_t0, 2;\n"
                "    and.b32 %%r_t2, %%r_t0, 3;\n"
                "    shl.b32 %%r_t2, %%r_t2, 1;\n"
                "    mad.lo.u32 %%r_t3, %%r_t1, %s, %s;\n"
                "    add.u32 %%r_t3, %%r_t3, %%r_t2;\n"
                "    mad.wide.u32 %%rd_t0, %%r_t3, 4, %s;\n"
                "    st.global.f32 [%%rd_t0], %%f%u_0;\n"
                "    st.global.f32 [%%rd_t0+4], %%f%u_1;\n"
                "    st.global.f32 [%%rd_t0+32], %%f%u_4;\n"
                "    st.global.f32 [%%rd_t0+36], %%f%u_5;\n"
                "    mad.wide.u32 %%rd_t1, %s, 32, %%rd_t0;\n"
                "    st.global.f32 [%%rd_t1], %%f%u_2;\n"
                "    st.global.f32 [%%rd_t1+4], %%f%u_3;\n"
                "    st.global.f32 [%%rd_t1+32], %%f%u_6;\n"
                "    st.global.f32 [%%rd_t1+36], %%f%u_7;\n",
                cr, br, ar, in->d, in->d, in->d, in->d, cr, in->d, in->d, in->d, in->d);
            break;

        case KILN_IR_OP_FRAG_EXTRACT_F32:
            ir_sb_printf(sb, "    mov.f32 %s, %%f%u_%u;\n", dr, in->a, in->imm_u32);
            break;

        /* ---- Mutable Register Slots ---- */
        case KILN_IR_OP_SLOT_ALLOC:
            if (in->a) {
                if (in->type == KILN_IR_F32X8) {
                    for (unsigned j = 0; j < 8u; ++j)
                        ir_sb_printf(sb, "    mov.f32 %%fs_%u_%u, %%f%u_%u;\n", in->imm_u32, j, in->a, j);
                } else if (in->type == KILN_IR_F16X16) {
                    for (unsigned j = 0; j < 4u; ++j)
                        ir_sb_printf(sb, "    mov.u32 %%rs_%u_%u, %%r%u_%u;\n", in->imm_u32, j, in->a, j);
                } else if (in->type == KILN_IR_F32X4) {
                    for (unsigned j = 0; j < 4u; ++j)
                        ir_sb_printf(sb, "    mov.f32 %%fs_%u_%u, %%f%u_%u;\n", in->imm_u32, j, in->a, j);
                } else if (in->type == KILN_IR_U32X4) {
                    for (unsigned j = 0; j < 4u; ++j)
                        ir_sb_printf(sb, "    mov.u32 %%rs_%u_%u, %%r%u_%u;\n", in->imm_u32, j, in->a, j);
                } else {
                    char sr[32];
                    ptx_slot_reg(in->type, in->imm_u32, sr);
                    ir_sb_printf(sb, "    mov.%s %s, %s;\n",
                                 in->type == KILN_IR_BOOL ? "pred" : ptx_cmp_type(in->type), sr, ar);
                }
            }
            break;

        case KILN_IR_OP_SLOT_LOAD: {
            uint32_t sid = k->insts[in->a - 1u].imm_u32;
            enum kiln_ir_type st = slot_types ? slot_types[sid] : in->type;
            if (st == KILN_IR_F32X8) {
                for (unsigned j = 0; j < 8u; ++j)
                    ir_sb_printf(sb, "    mov.f32 %%f%u_%u, %%fs_%u_%u;\n", v, j, sid, j);
            } else if (st == KILN_IR_F16X16) {
                for (unsigned j = 0; j < 4u; ++j)
                    ir_sb_printf(sb, "    mov.u32 %%r%u_%u, %%rs_%u_%u;\n", v, j, sid, j);
            } else if (st == KILN_IR_F32X4) {
                for (unsigned j = 0; j < 4u; ++j)
                    ir_sb_printf(sb, "    mov.f32 %%f%u_%u, %%fs_%u_%u;\n", v, j, sid, j);
            } else if (st == KILN_IR_U32X4) {
                for (unsigned j = 0; j < 4u; ++j)
                    ir_sb_printf(sb, "    mov.u32 %%r%u_%u, %%rs_%u_%u;\n", v, j, sid, j);
            } else {
                char sr[32];
                ptx_slot_reg(st, sid, sr);
                ir_sb_printf(sb, "    mov.%s %s, %s;\n",
                             st == KILN_IR_BOOL ? "pred" : ptx_cmp_type(st), dr, sr);
            }
            break;
        }

        case KILN_IR_OP_SLOT_STORE: {
            uint32_t sid = k->insts[in->a - 1u].imm_u32;
            enum kiln_ir_type st = slot_types ? slot_types[sid] : k->insts[in->b - 1u].type;
            if (st == KILN_IR_F32X8) {
                for (unsigned j = 0; j < 8u; ++j)
                    ir_sb_printf(sb, "    mov.f32 %%fs_%u_%u, %%f%u_%u;\n", sid, j, in->b, j);
            } else if (st == KILN_IR_F16X16) {
                for (unsigned j = 0; j < 4u; ++j)
                    ir_sb_printf(sb, "    mov.u32 %%rs_%u_%u, %%r%u_%u;\n", sid, j, in->b, j);
            } else if (st == KILN_IR_F32X4) {
                for (unsigned j = 0; j < 4u; ++j)
                    ir_sb_printf(sb, "    mov.f32 %%fs_%u_%u, %%f%u_%u;\n", sid, j, in->b, j);
            } else if (st == KILN_IR_U32X4) {
                for (unsigned j = 0; j < 4u; ++j)
                    ir_sb_printf(sb, "    mov.u32 %%rs_%u_%u, %%r%u_%u;\n", sid, j, in->b, j);
            } else {
                char sr[32];
                ptx_slot_reg(st, sid, sr);
                ir_sb_printf(sb, "    mov.%s %s, %s;\n",
                             st == KILN_IR_BOOL ? "pred" : ptx_cmp_type(st), sr, br);
            }
            break;
        }

        /* ---- Structured Control Flow ---- */
        case KILN_IR_OP_IF_BEGIN: {
            if (cf_sp >= IR_MAX_CF_DEPTH) {
                free(slot_types);
                ir_diag_set(diag, in->line, 0, "control flow nesting exceeds limit");
                return -EINVAL;
            }
            uint32_t lid = ++label_seq;
            int uni = (k->insts[in->a - 1u].scope == KILN_IR_UNIFORM);
            cf[cf_sp].is_loop = 0;
            cf[cf_sp].has_else = 0;
            cf[cf_sp].is_uniform = uni;
            cf[cf_sp].id = lid;
            ++cf_sp;
            ir_sb_printf(sb, "    @!%s bra%s L_else_%u;\n", ar, uni ? ".uni" : "", lid);
            break;
        }
        case KILN_IR_OP_IF_ELSE:
            if (cf_sp > 0u) {
                struct ptx_cf_frame *f = &cf[cf_sp - 1u];
                f->has_else = 1;
                ir_sb_printf(sb, "    bra%s L_endif_%u;\nL_else_%u:\n",
                             f->is_uniform ? ".uni" : "", f->id, f->id);
            }
            break;
        case KILN_IR_OP_IF_END:
            if (cf_sp > 0u) {
                struct ptx_cf_frame *f = &cf[--cf_sp];
                if (f->has_else) ir_sb_printf(sb, "L_endif_%u:\n", f->id);
                else ir_sb_printf(sb, "L_else_%u:\n", f->id);
            }
            break;
        case KILN_IR_OP_LOOP_BEGIN: {
            if (cf_sp >= IR_MAX_CF_DEPTH) {
                free(slot_types);
                ir_diag_set(diag, in->line, 0, "control flow nesting exceeds limit");
                return -EINVAL;
            }
            uint32_t lid = ++label_seq;
            cf[cf_sp].is_loop = 1;
            cf[cf_sp].has_else = 0;
            cf[cf_sp].is_uniform = 1;
            cf[cf_sp].id = lid;
            ++cf_sp;
            ir_sb_printf(sb, "L_loop_%u:\n", lid);
            break;
        }
        case KILN_IR_OP_LOOP_COND:
            for (int j = (int)cf_sp - 1; j >= 0; --j) {
                if (cf[j].is_loop) {
                    int uni = (k->insts[in->a - 1u].scope == KILN_IR_UNIFORM);
                    cf[j].is_uniform = uni;
                    ir_sb_printf(sb, "    @!%s bra%s L_endloop_%u;\n", ar, uni ? ".uni" : "", cf[j].id);
                    break;
                }
            }
            break;
        case KILN_IR_OP_LOOP_BREAK:
            for (int j = (int)cf_sp - 1; j >= 0; --j) {
                if (cf[j].is_loop) {
                    ir_sb_printf(sb, "    bra L_endloop_%u;\n", cf[j].id);
                    break;
                }
            }
            break;
        case KILN_IR_OP_LOOP_CONTINUE:
            for (int j = (int)cf_sp - 1; j >= 0; --j) {
                if (cf[j].is_loop) {
                    ir_sb_printf(sb, "    bra L_step_%u;\n", cf[j].id);
                    break;
                }
            }
            break;
        case KILN_IR_OP_LOOP_STEP:
            for (int j = (int)cf_sp - 1; j >= 0; --j) {
                if (cf[j].is_loop) {
                    ir_sb_printf(sb, "L_step_%u:\n", cf[j].id);
                    break;
                }
            }
            break;
        case KILN_IR_OP_LOOP_END:
            if (cf_sp > 0u) {
                struct ptx_cf_frame *f = &cf[--cf_sp];
                ir_sb_printf(sb, "    bra%s L_loop_%u;\nL_endloop_%u:\n",
                             f->is_uniform ? ".uni" : "", f->id, f->id);
            }
            break;

        case KILN_IR_OP_NPU_MATVEC_BF16:
            free(slot_types);
            ir_diag_set(diag, in->line, 0, "npu_matvec_bf16 is only supported on aie2p target");
            return -ENOTSUP;

        default:
            free(slot_types);
            ir_diag_set(diag, in->line, 0, "unsupported IR op %d for PTX target", (int)in->op);
            return -ENOTSUP;
        }
    }

    free(slot_types);
    ir_sb_append(sb, "    ret;\n}\n\n");
    return sb->oom ? -ENOMEM : 0;
}

int kiln_ir_emit_ptx(const kiln_ir_module *mod, const char *target,
                     char **out_ptx, struct kiln_ir_diag *diag) {
    if (!mod || !out_ptx) return -EINVAL;
    *out_ptx = NULL;
    const char *tgt = (target && target[0]) ? target : "sm_121";
    const char *ptx_ver = "8.8";
    if (!ptx_target_supported(tgt, &ptx_ver)) {
        ir_diag_set(diag, 0, 0, "unsupported NVIDIA PTX target '%s'", tgt);
        return -ENOTSUP;
    }

    int rc = kiln_ir_verify(mod, diag);
    if (rc) return rc;

    struct ir_strbuf sb;
    ir_sb_init(&sb);
    ir_sb_printf(&sb,
                 "// Generated by kiln cleanroom IR -> PTX compiler (%s)\n"
                 ".version %s\n"
                 ".target %s\n"
                 ".address_size 64\n\n",
                 tgt, ptx_ver, tgt);

    for (uint32_t ki = 0; ki < mod->kernel_count; ++ki) {
        rc = emit_kernel_ptx(mod->kernels[ki], &sb, diag);
        if (rc) {
            ir_sb_free(&sb);
            return rc;
        }
    }
    char *text = ir_sb_take(&sb);
    if (!text) return -ENOMEM;
    *out_ptx = text;
    return 0;
}

int kiln_ir_compile_ptx(const kiln_ir_module *mod, const char *target,
                        unsigned char **out_co, size_t *out_co_size,
                        char **out_asm, struct kiln_ir_diag *diag) {
    if (!mod || !out_co || !out_co_size) return -EINVAL;
    *out_co = NULL;
    *out_co_size = 0u;
    if (out_asm) *out_asm = NULL;

    char *ptx = NULL;
    int rc = kiln_ir_emit_ptx(mod, target, &ptx, diag);
    if (rc) return rc;

    struct kiln_ptx_finding findings[8];
    size_t nfind = 0u;
    rc = kiln_ptx_validate(ptx, target, findings, 8u, &nfind);
    if (rc || nfind > 0u) {
        if (nfind > 0u) {
            ir_diag_set(diag, findings[0].line, 0, "PTX validation error: %s (%s)",
                        findings[0].message, findings[0].token);
        }
        free(ptx);
        return -EINVAL;
    }

    size_t len = strlen(ptx);
    unsigned char *co = malloc(len + 1u);
    if (!co) { free(ptx); return -ENOMEM; }
    memcpy(co, ptx, len + 1u);
    *out_co = co;
    *out_co_size = len;
    if (out_asm) *out_asm = ptx;
    else free(ptx);
    return 0;
}

int kiln_ir_compile_source_ptx(const char *source, const char *target,
                               unsigned char **out_co, size_t *out_co_size,
                               char **out_asm, struct kiln_ir_diag *diag) {
    if (!source || !out_co || !out_co_size) return -EINVAL;
    kiln_ir_module *mod = NULL;
    int rc = kiln_ir_parse_source(source, &mod, diag);
    if (rc) return rc;
    rc = kiln_ir_optimize(mod);
    if (rc) { kiln_ir_module_destroy(mod); return rc; }
    rc = kiln_ir_compile_ptx(mod, target, out_co, out_co_size, out_asm, diag);
    kiln_ir_module_destroy(mod);
    return rc;
}
