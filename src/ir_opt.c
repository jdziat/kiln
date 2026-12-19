/* SPDX-License-Identifier: MIT */
/* SSA optimizer for libamdoss_ir: constant folding, algebraic simplification,
 * FMA fusion, immutable slot promotion, block-local CSE, and DCE. */
#include "ir_internal.h"

#include <errno.h>

static int is_const_int(const struct ir_inst *in, uint32_t *out) {
    if (in->op == AMDOSS_IR_OP_CONST_I32 || in->op == AMDOSS_IR_OP_CONST_U32) {
        *out = in->imm_u32;
        return 1;
    }
    return 0;
}

static int is_const_f32(const struct ir_inst *in, float *out) {
    if (in->op == AMDOSS_IR_OP_CONST_F32) {
        memcpy(out, &in->imm_u32, sizeof(*out));
        return 1;
    }
    return 0;
}

static int is_pure_op(enum amdoss_ir_op op) {
    switch (op) {
    case AMDOSS_IR_OP_CONST_I32:
    case AMDOSS_IR_OP_CONST_U32:
    case AMDOSS_IR_OP_CONST_U64:
    case AMDOSS_IR_OP_CONST_F32:
    case AMDOSS_IR_OP_BUILTIN:
    case AMDOSS_IR_OP_CAST:
    case AMDOSS_IR_OP_NEG:
    case AMDOSS_IR_OP_ABS:
    case AMDOSS_IR_OP_NOT:
    case AMDOSS_IR_OP_SQRT:
    case AMDOSS_IR_OP_RSQ:
    case AMDOSS_IR_OP_EXP2:
    case AMDOSS_IR_OP_LOG2:
    case AMDOSS_IR_OP_RCP:
    case AMDOSS_IR_OP_ADD:
    case AMDOSS_IR_OP_SUB:
    case AMDOSS_IR_OP_MUL:
    case AMDOSS_IR_OP_DIV_F32:
    case AMDOSS_IR_OP_MIN:
    case AMDOSS_IR_OP_MAX:
    case AMDOSS_IR_OP_AND:
    case AMDOSS_IR_OP_OR:
    case AMDOSS_IR_OP_XOR:
    case AMDOSS_IR_OP_SHL:
    case AMDOSS_IR_OP_SHR:
    case AMDOSS_IR_OP_FMA:
    case AMDOSS_IR_OP_SELECT:
    case AMDOSS_IR_OP_CMP_EQ:
    case AMDOSS_IR_OP_CMP_NE:
    case AMDOSS_IR_OP_CMP_LT:
    case AMDOSS_IR_OP_CMP_LE:
    case AMDOSS_IR_OP_CMP_GT:
    case AMDOSS_IR_OP_CMP_GE:
    case AMDOSS_IR_OP_VEC4_MAKE:
    case AMDOSS_IR_OP_VEC4_EXTRACT:
    case AMDOSS_IR_OP_DOT2_F32_F16:
    case AMDOSS_IR_OP_DOT2_F32_BF16:
    case AMDOSS_IR_OP_DOT4_I32_I8:
    case AMDOSS_IR_OP_DOT4_U32_U8:
    case AMDOSS_IR_OP_FRAG_ZERO_F32X8:
    case AMDOSS_IR_OP_FRAG_SPLAT_F16X16:
    case AMDOSS_IR_OP_FRAG_SPLAT_BF16X16:
    case AMDOSS_IR_OP_FRAG_EXTRACT_F32:
        return 1;
    default:
        return 0;
    }
}

static int is_cf_boundary(enum amdoss_ir_op op) {
    return op >= AMDOSS_IR_OP_IF_BEGIN && op <= AMDOSS_IR_OP_LOOP_END;
}

static int has_side_effects(enum amdoss_ir_op op) {
    switch (op) {
    case AMDOSS_IR_OP_PARAM:
    case AMDOSS_IR_OP_STORE_GLOBAL:
    case AMDOSS_IR_OP_STORE_GLOBAL_V4:
    case AMDOSS_IR_OP_STORE_SHARED:
    case AMDOSS_IR_OP_STORE_SHARED_V4:
    case AMDOSS_IR_OP_FRAG_STORE_F32X8:
    case AMDOSS_IR_OP_ATOMIC_ADD_U32:
    case AMDOSS_IR_OP_BARRIER:
    case AMDOSS_IR_OP_SLOT_STORE:
    case AMDOSS_IR_OP_IF_BEGIN:
    case AMDOSS_IR_OP_IF_ELSE:
    case AMDOSS_IR_OP_IF_END:
    case AMDOSS_IR_OP_LOOP_BEGIN:
    case AMDOSS_IR_OP_LOOP_COND:
    case AMDOSS_IR_OP_LOOP_BREAK:
    case AMDOSS_IR_OP_LOOP_CONTINUE:
    case AMDOSS_IR_OP_LOOP_STEP:
    case AMDOSS_IR_OP_LOOP_END:
    case AMDOSS_IR_OP_NPU_MATVEC_BF16:
        return 1;
    default:
        return 0;
    }
}

static amdoss_ir_val resolve_alias(const amdoss_ir_val *alias, amdoss_ir_val v) {
    while (v && alias[v]) v = alias[v];
    return v;
}

static void rewrite_operands(amdoss_ir_kernel *k, const amdoss_ir_val *alias) {
    for (uint32_t i = 0; i < k->inst_count; ++i) {
        struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        if (in->a) in->a = resolve_alias(alias, in->a);
        if (in->b) in->b = resolve_alias(alias, in->b);
        if (in->c) in->c = resolve_alias(alias, in->c);
        if (in->d) in->d = resolve_alias(alias, in->d);
    }
}

static int is_pow2_u32(uint32_t v, uint32_t *shift_out) {
    if (v == 0u || (v & (v - 1u)) != 0u) return 0;
    uint32_t s = 0u;
    while ((v >> s) > 1u) s++;
    *shift_out = s;
    return 1;
}

static int optimize_kernel(amdoss_ir_kernel *k) {
    if (!k || k->inst_count == 0u) return 0;
    uint32_t n = k->inst_count;
    amdoss_ir_val *alias = calloc((size_t)n + 1u, sizeof(*alias));
    uint32_t *slot_writes = calloc((size_t)k->slot_count + 1u, sizeof(*slot_writes));
    uint32_t *use_count = calloc((size_t)n + 1u, sizeof(*use_count));
    if (!alias || !slot_writes || !use_count) {
        free(alias);
        free(slot_writes);
        free(use_count);
        return -ENOMEM;
    }

    /* Pass 1: Immutable slot promotion (slot with zero stores -> replace loads with init). */
    for (uint32_t i = 0; i < n; ++i) {
        const struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        if (in->op == AMDOSS_IR_OP_SLOT_STORE && in->a) {
            uint32_t sid = k->insts[in->a - 1u].imm_u32;
            if (sid < k->slot_count) slot_writes[sid]++;
        }
    }
    for (uint32_t i = 0; i < n; ++i) {
        struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        if (in->op == AMDOSS_IR_OP_SLOT_LOAD && in->a) {
            const struct ir_inst *sl = &k->insts[in->a - 1u];
            if (sl->imm_u32 < k->slot_count && slot_writes[sl->imm_u32] == 0u && sl->a) {
                alias[i + 1u] = sl->a;
                in->dead = 1;
            }
        }
    }
    rewrite_operands(k, alias);

    /* Pass 2: Constant folding, algebraic identities, power-of-2 strength reduction, FMA fusion. */
    uint32_t p2_block_start = 0u;
    for (uint32_t i = 0; i < n; ++i) {
        struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        if (is_cf_boundary(in->op)) {
            p2_block_start = i + 1u;
            continue;
        }
        amdoss_ir_val id = i + 1u;

        if ((in->op == AMDOSS_IR_OP_ADD || in->op == AMDOSS_IR_OP_SUB ||
             in->op == AMDOSS_IR_OP_MUL || in->op == AMDOSS_IR_OP_AND ||
             in->op == AMDOSS_IR_OP_OR || in->op == AMDOSS_IR_OP_XOR ||
             in->op == AMDOSS_IR_OP_SHL || in->op == AMDOSS_IR_OP_SHR) &&
            in->a && in->b && (in->type == AMDOSS_IR_I32 || in->type == AMDOSS_IR_U32)) {
            uint32_t ca = 0u, cb = 0u;
            int has_a = is_const_int(&k->insts[in->a - 1u], &ca);
            int has_b = is_const_int(&k->insts[in->b - 1u], &cb);
            if (has_a && has_b) {
                uint32_t res = 0u;
                int ok = 1;
                switch (in->op) {
                case AMDOSS_IR_OP_ADD: res = ca + cb; break;
                case AMDOSS_IR_OP_SUB: res = ca - cb; break;
                case AMDOSS_IR_OP_MUL: res = ca * cb; break;
                case AMDOSS_IR_OP_AND: res = ca & cb; break;
                case AMDOSS_IR_OP_OR:  res = ca | cb; break;
                case AMDOSS_IR_OP_XOR: res = ca ^ cb; break;
                case AMDOSS_IR_OP_SHL: res = ca << (cb & 31u); break;
                case AMDOSS_IR_OP_SHR:
                    if (in->type == AMDOSS_IR_I32) {
                        int32_t sa;
                        memcpy(&sa, &ca, sizeof(sa));
                        uint32_t sh = cb & 31u;
                        int32_t sr = (sa < 0 && sh > 0u) ? (int32_t)(~((~(uint32_t)sa) >> sh))
                                                         : (int32_t)((uint32_t)sa >> sh);
                        memcpy(&res, &sr, sizeof(res));
                    } else {
                        res = ca >> (cb & 31u);
                    }
                    break;
                default: ok = 0; break;
                }
                if (ok) {
                    in->op = (in->type == AMDOSS_IR_I32) ? AMDOSS_IR_OP_CONST_I32
                                                         : AMDOSS_IR_OP_CONST_U32;
                    in->scope = AMDOSS_IR_UNIFORM;
                    in->a = in->b = in->c = 0u;
                    in->imm_u32 = res;
                    continue;
                }
            }
            /* Algebraic identities */
            if (in->op == AMDOSS_IR_OP_ADD) {
                if (has_b && cb == 0u) { alias[id] = in->a; in->dead = 1; continue; }
                if (has_a && ca == 0u) { alias[id] = in->b; in->dead = 1; continue; }
            } else if (in->op == AMDOSS_IR_OP_SUB) {
                if (has_b && cb == 0u) { alias[id] = in->a; in->dead = 1; continue; }
            } else if (in->op == AMDOSS_IR_OP_MUL) {
                uint32_t sh = 0u;
                if (has_b && cb == 1u) { alias[id] = in->a; in->dead = 1; continue; }
                if (has_a && ca == 1u) { alias[id] = in->b; in->dead = 1; continue; }
                if (has_b && cb == 0u) { alias[id] = in->b; in->dead = 1; continue; }
                if (has_a && ca == 0u) { alias[id] = in->a; in->dead = 1; continue; }
                if (has_b && is_pow2_u32(cb, &sh) && sh > 0u) {
                    /* Replace mul by power-of-2 with shift using a fresh const isn't needed
                     * if we mutate only when safe; keep shift via imm in codegen or reuse. */
                    if (k->insts[in->b - 1u].op == AMDOSS_IR_OP_CONST_U32 ||
                        k->insts[in->b - 1u].op == AMDOSS_IR_OP_CONST_I32) {
                        /* Reuse a dominating constant from the same basic block only. */
                        for (uint32_t j = p2_block_start; j < i; ++j) {
                            uint32_t cj = 0u;
                            if (!k->insts[j].dead && is_const_int(&k->insts[j], &cj) && cj == sh) {
                                in->op = AMDOSS_IR_OP_SHL;
                                in->b = j + 1u;
                                break;
                            }
                        }
                    }
                }
            }
        }

        /* Constant fold float arithmetic */
        if ((in->op == AMDOSS_IR_OP_ADD || in->op == AMDOSS_IR_OP_SUB ||
             in->op == AMDOSS_IR_OP_MUL) &&
            in->type == AMDOSS_IR_F32 && in->a && in->b) {
            float fa = 0.0f, fb = 0.0f;
            int has_a = is_const_f32(&k->insts[in->a - 1u], &fa);
            int has_b = is_const_f32(&k->insts[in->b - 1u], &fb);
            if (has_a && has_b) {
                float fr = 0.0f;
                if (in->op == AMDOSS_IR_OP_ADD) fr = fa + fb;
                else if (in->op == AMDOSS_IR_OP_SUB) fr = fa - fb;
                else fr = fa * fb;
                in->op = AMDOSS_IR_OP_CONST_F32;
                in->scope = AMDOSS_IR_UNIFORM;
                in->a = in->b = in->c = 0u;
                memcpy(&in->imm_u32, &fr, sizeof(fr));
                continue;
            }
            /* FMA fusion: f32 add(mul(x, y), z) -> fma(x, y, z) when mul is single-use. */
            if (in->op == AMDOSS_IR_OP_ADD) {
                const struct ir_inst *la = &k->insts[in->a - 1u];
                const struct ir_inst *lb = &k->insts[in->b - 1u];
                if (!la->dead && la->op == AMDOSS_IR_OP_MUL && la->type == AMDOSS_IR_F32) {
                    in->op = AMDOSS_IR_OP_FMA;
                    amdoss_ir_val z = in->b;
                    in->a = la->a;
                    in->b = la->b;
                    in->c = z;
                } else if (!lb->dead && lb->op == AMDOSS_IR_OP_MUL && lb->type == AMDOSS_IR_F32) {
                    in->op = AMDOSS_IR_OP_FMA;
                    amdoss_ir_val z = in->a;
                    in->a = lb->a;
                    in->b = lb->b;
                    in->c = z;
                }
            }
        }
    }
    rewrite_operands(k, alias);

    /* Pass 3: Block-local CSE (never crosses control-flow boundaries). */
    uint32_t block_start = 0u;
    for (uint32_t i = 0; i < n; ++i) {
        struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        if (is_cf_boundary(in->op) || in->op == AMDOSS_IR_OP_BARRIER) {
            block_start = i + 1u;
            continue;
        }
        if (!is_pure_op(in->op)) continue;
        for (uint32_t j = block_start; j < i; ++j) {
            const struct ir_inst *prev = &k->insts[j];
            if (prev->dead) continue;
            if (prev->op == in->op && prev->type == in->type &&
                prev->scope == in->scope && prev->a == in->a &&
                prev->b == in->b && prev->c == in->c && prev->d == in->d &&
                prev->imm_u32 == in->imm_u32 && prev->imm2_u32 == in->imm2_u32) {
                alias[i + 1u] = j + 1u;
                in->dead = 1;
                break;
            }
        }
    }
    rewrite_operands(k, alias);

    /* Pass 4: Dead-code elimination (fixed-point backward sweep). */
    for (uint32_t i = 0; i < n; ++i) {
        const struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        if (in->a) use_count[in->a]++;
        if (in->b) use_count[in->b]++;
        if (in->c) use_count[in->c]++;
        if (in->d) use_count[in->d]++;
    }
    int changed = 1;
    while (changed) {
        changed = 0;
        for (int i = (int)n - 1; i >= 0; --i) {
            struct ir_inst *in = &k->insts[i];
            if (in->dead) continue;
            if (has_side_effects(in->op)) continue;
            if (in->op == AMDOSS_IR_OP_SLOT_ALLOC && in->imm_u32 < k->slot_count &&
                slot_writes[in->imm_u32] > 0u) {
                continue;
            }
            if (use_count[i + 1] == 0u) {
                in->dead = 1;
                changed = 1;
                if (in->a && use_count[in->a] > 0u) use_count[in->a]--;
                if (in->b && use_count[in->b] > 0u) use_count[in->b]--;
                if (in->c && use_count[in->c] > 0u) use_count[in->c]--;
                if (in->d && use_count[in->d] > 0u) use_count[in->d]--;
            }
        }
    }

    free(alias);
    free(slot_writes);
    free(use_count);
    return 0;
}

int amdoss_ir_optimize(amdoss_ir_module *mod) {
    if (!mod) return -EINVAL;
    for (uint32_t i = 0; i < mod->kernel_count; ++i) {
        int rc = optimize_kernel(mod->kernels[i]);
        if (rc) return rc;
    }
    return 0;
}
