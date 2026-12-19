/* SPDX-License-Identifier: MIT */
/* Cleanroom GFX942 (CDNA3 — AMD Instinct MI300X / MI325X) wave64 IR backend:
 * - 64-bit EXEC / VCC structured control flow (if/else/for/while/break/continue)
 * - Unified ArchVGPR + AccVGPR + SGPR linear-scan allocators
 * - Native 128-bit vec4 loads/stores, 64-bit VADDR, dot2_f32_f16, dot4_i32_i8
 * - CDNA3 Matrix Core MFMA (v_mfma_f32_16x16x16_f16 & v_mfma_f32_16x16x16bf16_1k)
 *   with dedicated AccVGPR accumulators and direct AccVGPR global stores
 * - 6-stage wave64 partial-EXEC-safe reductions via ds_bpermute_b32
 * - Self-verifying via amdoss_gfx9_check_hazards() + amdoss_co_assemble_source() */
#include "ir_internal.h"
#include "amdoss/codeobj.h"

#include <errno.h>

enum {
    GFX9_MAX_VGPR = 256,
    GFX9_MAX_AGPR = 256,
    GFX9_MAX_SGPR = 96
};

struct g9_loc {
    char bank;     /* 'v', 'a', 's', or 0 */
    uint16_t reg;
    uint8_t width; /* 1, 2, or 4 */
};

struct g9_vmcnt_slot {
    char bank;
    uint16_t lo;
    uint16_t hi;
};

struct g9_cf {
    int is_loop;
    int divergent;
    int has_else;
    uint32_t label_id;
    uint16_t s_save; /* 2-aligned SGPR pair for 64-bit exec */
    uint16_t s_then; /* 2-aligned SGPR pair */
    uint16_t s_brk;  /* 2-aligned SGPR pair */
    uint16_t s_cont; /* 2-aligned SGPR pair */
};

struct g9_ctx {
    const amdoss_ir_kernel *k;
    struct ir_strbuf *sb;
    struct g9_loc *locs;
    uint32_t n;

    uint16_t s_wg_x, s_wg_y, s_wg_z;
    int use_wg_x, use_wg_y, use_wg_z;
    uint32_t workitem_id_dims;
    int packed_wid;
    uint16_t s_tmp0; /* 2-aligned pair s_tmp0:s_tmp0+1 */
    uint16_t v_lane_x, v_lane_y, v_lane_z;
    uint16_t v_tmp0, v_tmp1, v_tmp2, v_tmp3;

    uint16_t next_free_sgpr; /* always kept even for 64-bit CF masks */
    uint16_t max_vgpr_used;
    uint16_t max_agpr_used;
    uint16_t max_sgpr_used;

    struct g9_vmcnt_slot vmcnt_q[64];
    uint32_t vmcnt_q_len;
    uint8_t lgkm_v_dirty[GFX9_MAX_VGPR];
    uint8_t lgkm_s_dirty[GFX9_MAX_SGPR];
    uint8_t valu_s_dirty[GFX9_MAX_SGPR];
    int vmem_store_dirty;

    struct g9_cf cf[IR_MAX_CF_DEPTH];
    uint32_t cf_sp;
    uint32_t next_label;
    int error;
};

static uint8_t g9_width_for(enum amdoss_ir_type t, enum amdoss_ir_scope sc) {
    if (t == AMDOSS_IR_BOOL && sc == AMDOSS_IR_LANE) return 2u; /* 64-bit wave64 mask */
    if (t == AMDOSS_IR_PTR_GLOBAL || t == AMDOSS_IR_I64 || t == AMDOSS_IR_U64) return 2u;
    if (t == AMDOSS_IR_F16X16) return 2u; /* 4 f16/bf16 per lane in wave64 MFMA */
    if (t == AMDOSS_IR_F32X8) return 4u;  /* 4 f32 AccVGPRs per lane in wave64 MFMA */
    if (t == AMDOSS_IR_F32X4 || t == AMDOSS_IR_U32X4) return 4u;
    return 1u;
}

static void g9_mark_v(struct g9_ctx *c, uint16_t base, uint8_t w) {
    if ((uint32_t)base + w > c->max_vgpr_used) c->max_vgpr_used = (uint16_t)(base + w);
}
static void g9_mark_a(struct g9_ctx *c, uint16_t base, uint8_t w) {
    if ((uint32_t)base + w > c->max_agpr_used) c->max_agpr_used = (uint16_t)(base + w);
}
static void g9_mark_s(struct g9_ctx *c, uint16_t base, uint8_t w) {
    if ((uint32_t)base + w > c->max_sgpr_used) c->max_sgpr_used = (uint16_t)(base + w);
}

static int g9_vmcnt_find(const struct g9_ctx *c, char bank, uint16_t base, uint8_t w) {
    if (!w || !c->vmcnt_q_len) return -1;
    uint16_t hi = (uint16_t)(base + w - 1u);
    for (int i = (int)c->vmcnt_q_len - 1; i >= 0; --i) {
        if (c->vmcnt_q[i].bank == bank && c->vmcnt_q[i].lo <= hi && base <= c->vmcnt_q[i].hi)
            return i;
    }
    return -1;
}

static void g9_vmcnt_pop(struct g9_ctx *c, uint32_t keep) {
    if (c->vmcnt_q_len > keep) {
        uint32_t drop = c->vmcnt_q_len - keep;
        if (keep > 0u) memmove(c->vmcnt_q, c->vmcnt_q + drop, (size_t)keep * sizeof(c->vmcnt_q[0]));
        c->vmcnt_q_len = keep;
    }
    if (keep == 0u) c->vmem_store_dirty = 0;
}

static void g9_wait_v(struct g9_ctx *c, char bank, uint16_t base, uint8_t w) {
    int vm = g9_vmcnt_find(c, bank, base, w);
    int lgkm = 0;
    if (bank == 'v') {
        for (uint8_t i = 0; i < w && (uint32_t)base + i < GFX9_MAX_VGPR; ++i)
            if (c->lgkm_v_dirty[base + i]) lgkm = 1;
    }
    if (vm >= 0) {
        uint32_t wait_n = (c->vmcnt_q_len - 1u) - (uint32_t)vm;
        if (wait_n > 62u) wait_n = 62u;
        if (lgkm) {
            ir_sb_printf(c->sb, "  s_waitcnt vmcnt(%u) lgkmcnt(0)\n", wait_n);
            memset(c->lgkm_v_dirty, 0, sizeof(c->lgkm_v_dirty));
            memset(c->lgkm_s_dirty, 0, sizeof(c->lgkm_s_dirty));
        } else {
            ir_sb_printf(c->sb, "  s_waitcnt vmcnt(%u)\n", wait_n);
        }
        g9_vmcnt_pop(c, wait_n);
    } else if (lgkm) {
        ir_sb_append(c->sb, "  s_waitcnt lgkmcnt(0)\n");
        memset(c->lgkm_v_dirty, 0, sizeof(c->lgkm_v_dirty));
        memset(c->lgkm_s_dirty, 0, sizeof(c->lgkm_s_dirty));
    }
}

static void g9_push_vmcnt(struct g9_ctx *c, char bank, uint16_t lo, uint16_t hi) {
    g9_wait_v(c, bank, lo, (uint8_t)(hi - lo + 1u));
    if (c->vmcnt_q_len >= 62u) {
        ir_sb_append(c->sb, "  s_waitcnt vmcnt(31)\n");
        g9_vmcnt_pop(c, 31u);
    }
    c->vmcnt_q[c->vmcnt_q_len].bank = bank;
    c->vmcnt_q[c->vmcnt_q_len].lo = lo;
    c->vmcnt_q[c->vmcnt_q_len].hi = hi;
    c->vmcnt_q_len++;
    if (bank == 'v') {
        for (uint16_t r = lo; r <= hi && r < GFX9_MAX_VGPR; ++r) c->lgkm_v_dirty[r] = 0;
    }
}

static void g9_wait_s(struct g9_ctx *c, uint16_t base, uint8_t w, int for_mem) {
    int lgkm = 0, valu = 0;
    for (uint8_t i = 0; i < w && (uint32_t)base + i < GFX9_MAX_SGPR; ++i) {
        if (c->lgkm_s_dirty[base + i]) lgkm = 1;
        if (for_mem && c->valu_s_dirty[base + i]) valu = 1;
    }
    if (lgkm) {
        ir_sb_append(c->sb, "  s_waitcnt lgkmcnt(0)\n");
        memset(c->lgkm_v_dirty, 0, sizeof(c->lgkm_v_dirty));
        memset(c->lgkm_s_dirty, 0, sizeof(c->lgkm_s_dirty));
    }
    if (valu) {
        ir_sb_append(c->sb, "  s_nop 4\n");
        memset(c->valu_s_dirty, 0, sizeof(c->valu_s_dirty));
    }
}

static void g9_wait_val(struct g9_ctx *c, amdoss_ir_val v, int for_mem) {
    if (!v || v > c->n) return;
    struct g9_loc loc = c->locs[v];
    if (loc.bank == 'v' || loc.bank == 'a') g9_wait_v(c, loc.bank, loc.reg, loc.width);
    else if (loc.bank == 's') g9_wait_s(c, loc.reg, loc.width, for_mem);
}

static void g9_flush_all(struct g9_ctx *c, int for_barrier) {
    int need_vm = (c->vmcnt_q_len > 0u) || (for_barrier && c->vmem_store_dirty);
    int need_lgkm = 0;
    for (uint32_t i = 0; i < GFX9_MAX_VGPR; ++i) if (c->lgkm_v_dirty[i]) { need_lgkm = 1; break; }
    for (uint32_t i = 0; !need_lgkm && i < GFX9_MAX_SGPR; ++i) if (c->lgkm_s_dirty[i]) { need_lgkm = 1; break; }
    if (need_vm && need_lgkm) {
        ir_sb_append(c->sb, "  s_waitcnt vmcnt(0) lgkmcnt(0)\n");
    } else if (need_vm) {
        ir_sb_append(c->sb, "  s_waitcnt vmcnt(0)\n");
    } else if (need_lgkm) {
        ir_sb_append(c->sb, "  s_waitcnt lgkmcnt(0)\n");
    }
    c->vmcnt_q_len = 0u;
    c->vmem_store_dirty = 0;
    memset(c->lgkm_v_dirty, 0, sizeof(c->lgkm_v_dirty));
    memset(c->lgkm_s_dirty, 0, sizeof(c->lgkm_s_dirty));
    if (for_barrier) {
        memset(c->valu_s_dirty, 0, sizeof(c->valu_s_dirty));
    }
}

static void g9_clear_v(struct g9_ctx *c, uint16_t base, uint8_t w) {
    for (uint8_t i = 0; i < w && (uint32_t)base + i < GFX9_MAX_VGPR; ++i)
        c->lgkm_v_dirty[base + i] = 0;
}

static void g9_clear_s(struct g9_ctx *c, uint16_t base, uint8_t w) {
    for (uint8_t i = 0; i < w && (uint32_t)base + i < GFX9_MAX_SGPR; ++i) {
        c->lgkm_s_dirty[base + i] = 0;
        c->valu_s_dirty[base + i] = 0;
    }
}

/* ---- Register Allocation (SGPR + ArchVGPR + AccVGPR) ---- */

struct g9_pool {
    uint32_t *free_at;
    uint32_t limit;
    uint32_t high_water;
};

static int g9_pool_alloc(struct g9_pool *p, uint32_t start_pos, uint32_t end_pos,
                         uint8_t width, uint8_t align, uint16_t *out_reg) {
    for (uint32_t r = 0; r + width <= p->limit; r += align) {
        int ok = 1;
        for (uint8_t k = 0; k < width; ++k) {
            if (p->free_at[r + k] > start_pos) { ok = 0; break; }
        }
        if (ok) {
            for (uint8_t k = 0; k < width; ++k) p->free_at[r + k] = end_pos;
            if (r + width > p->high_water) p->high_water = r + width;
            *out_reg = (uint16_t)r;
            return 0;
        }
    }
    return -ENOSPC;
}

static int g9_allocate_regs(struct g9_ctx *c, struct amdoss_ir_diag *diag) {
    const amdoss_ir_kernel *k = c->k;
    uint32_t n = k->inst_count;

    c->workitem_id_dims = 0u;
    if (k->wg_z > 1u) c->workitem_id_dims = 2u;
    else if (k->wg_y > 1u) c->workitem_id_dims = 1u;

    for (uint32_t i = 0; i < n; ++i) {
        const struct ir_inst *in = &k->insts[i];
        if (in->dead || in->op != AMDOSS_IR_OP_BUILTIN) continue;
        if (in->imm_u32 == AMDOSS_IR_BUILTIN_WORKGROUP_ID_X) c->use_wg_x = 1;
        else if (in->imm_u32 == AMDOSS_IR_BUILTIN_WORKGROUP_ID_Y) c->use_wg_y = 1;
        else if (in->imm_u32 == AMDOSS_IR_BUILTIN_WORKGROUP_ID_Z) c->use_wg_z = 1;
        else if (in->imm_u32 == AMDOSS_IR_BUILTIN_LANE_ID_Y && c->workitem_id_dims < 1u) c->workitem_id_dims = 1u;
        else if (in->imm_u32 == AMDOSS_IR_BUILTIN_LANE_ID_Z && c->workitem_id_dims < 2u) c->workitem_id_dims = 2u;
    }

    uint32_t *last_use = calloc((size_t)n + 1u, sizeof(uint32_t));
    uint32_t loop_start[IR_MAX_CF_DEPTH];
    uint32_t loop_depth = 0u;
    if (!last_use) return -ENOMEM;

    for (uint32_t i = 0; i < n; ++i) {
        const struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        uint32_t pos = i + 1u;
        last_use[pos] = pos;
        if (in->a && in->a <= n && pos > last_use[in->a]) last_use[in->a] = pos;
        if (in->b && in->b <= n && pos > last_use[in->b]) last_use[in->b] = pos;
        if (in->c && in->c <= n && pos > last_use[in->c]) last_use[in->c] = pos;
        if (in->d && in->d <= n && pos > last_use[in->d]) last_use[in->d] = pos;
        if (in->op == AMDOSS_IR_OP_LOOP_BEGIN && loop_depth < IR_MAX_CF_DEPTH)
            loop_start[loop_depth++] = pos;
        else if (in->op == AMDOSS_IR_OP_LOOP_END && loop_depth > 0u) {
            uint32_t ls = loop_start[--loop_depth];
            for (uint32_t v = 1u; v <= n; ++v) {
                if (v < ls && last_use[v] >= ls && last_use[v] < pos) last_use[v] = pos;
                if (k->insts[v - 1u].op == AMDOSS_IR_OP_SLOT_ALLOC && last_use[v] < pos && v < pos)
                    last_use[v] = pos;
            }
        }
    }
    for (uint32_t i = 0; i < n; ++i) {
        if (k->insts[i].op == AMDOSS_IR_OP_PARAM) last_use[i + 1u] = n + 1u;
    }

    uint32_t s_free[GFX9_MAX_SGPR];
    uint32_t v_free[GFX9_MAX_VGPR];
    uint32_t a_free[GFX9_MAX_AGPR];
    memset(s_free, 0, sizeof(s_free));
    memset(v_free, 0, sizeof(v_free));
    memset(a_free, 0, sizeof(a_free));

    struct g9_pool sp = { s_free, GFX9_MAX_SGPR, 0u };
    struct g9_pool vp = { v_free, GFX9_MAX_VGPR, 0u };
    struct g9_pool ap = { a_free, GFX9_MAX_AGPR, 0u };

    /* s[0:1] = kernarg ptr. */
    s_free[0] = n + 2u; s_free[1] = n + 2u;
    uint16_t next_s = 2u;
    if (c->use_wg_x) { c->s_wg_x = next_s; s_free[next_s++] = n + 2u; }
    if (c->use_wg_y) { c->s_wg_y = next_s; s_free[next_s++] = n + 2u; }
    if (c->use_wg_z) { c->s_wg_z = next_s; s_free[next_s++] = n + 2u; }
    if (next_s & 1u) next_s++; /* align s_tmp0 pair */
    c->s_tmp0 = next_s;
    s_free[next_s++] = n + 2u;
    s_free[next_s++] = n + 2u;
    sp.high_water = next_s;

    /* GFX9 workitem IDs: v0=x, v1=y (if dims>=1), v2=z (if dims>=2). */
    uint16_t next_v = 0u;
    c->v_lane_x = next_v; v_free[next_v++] = n + 2u;
    if (c->workitem_id_dims >= 1u) { c->v_lane_y = next_v; v_free[next_v++] = n + 2u; }
    if (c->workitem_id_dims >= 2u) { c->v_lane_z = next_v; v_free[next_v++] = n + 2u; }
    /* Reserve 4 scratch VGPRs (2-aligned v_tmp0:v_tmp1 for 64-bit VADDR). */
    if (next_v & 1u) next_v++;
    c->v_tmp0 = next_v; v_free[next_v++] = n + 2u;
    c->v_tmp1 = next_v; v_free[next_v++] = n + 2u;
    c->v_tmp2 = next_v; v_free[next_v++] = n + 2u;
    c->v_tmp3 = next_v; v_free[next_v++] = n + 2u;
    vp.high_water = next_v;

    for (uint32_t i = 0; i < n; ++i) {
        const struct ir_inst *in = &k->insts[i];
        uint32_t pos = i + 1u;
        if (in->dead || in->type == AMDOSS_IR_VOID) continue;

        if (in->op == AMDOSS_IR_OP_BUILTIN) {
            if (in->imm_u32 == AMDOSS_IR_BUILTIN_WORKGROUP_ID_X) {
                c->locs[pos] = (struct g9_loc){ 's', c->s_wg_x, 1u }; continue;
            } else if (in->imm_u32 == AMDOSS_IR_BUILTIN_WORKGROUP_ID_Y) {
                c->locs[pos] = (struct g9_loc){ 's', c->s_wg_y, 1u }; continue;
            } else if (in->imm_u32 == AMDOSS_IR_BUILTIN_WORKGROUP_ID_Z) {
                c->locs[pos] = (struct g9_loc){ 's', c->s_wg_z, 1u }; continue;
            } else if (in->imm_u32 == AMDOSS_IR_BUILTIN_LANE_ID_X) {
                c->locs[pos] = (struct g9_loc){ 'v', c->v_lane_x, 1u }; continue;
            } else if (in->imm_u32 == AMDOSS_IR_BUILTIN_LANE_ID_Y) {
                c->locs[pos] = (struct g9_loc){ 'v', c->v_lane_y, 1u }; continue;
            } else if (in->imm_u32 == AMDOSS_IR_BUILTIN_LANE_ID_Z) {
                c->locs[pos] = (struct g9_loc){ 'v', c->v_lane_z, 1u }; continue;
            }
        }

        uint8_t w = g9_width_for(in->type, in->scope);
        uint32_t end = last_use[pos] + 1u;
        if (in->op == AMDOSS_IR_OP_SLOT_ALLOC) end = n + 2u;

        /* CDNA3 MFMA accumulator fragments live in AccVGPRs ('a'), 4-aligned. */
        if (in->type == AMDOSS_IR_F32X8) {
            uint16_t reg = 0u;
            if (g9_pool_alloc(&ap, pos, end, 4u, 4u, &reg) != 0) {
                free(last_use);
                ir_diag_set(diag, in->line, 0, "GFX942 AccVGPR register file exhausted");
                return -ENOSPC;
            }
            c->locs[pos] = (struct g9_loc){ 'a', reg, 4u };
            g9_mark_a(c, reg, 4u);
            continue;
        }

        int use_sgpr = (in->scope == AMDOSS_IR_UNIFORM &&
                        in->type != AMDOSS_IR_F32 && in->type != AMDOSS_IR_F16 &&
                        in->type != AMDOSS_IR_BF16 && in->type != AMDOSS_IR_F16X16 &&
                        in->type != AMDOSS_IR_F32X4 && in->type != AMDOSS_IR_U32X4 &&
                        in->op != AMDOSS_IR_OP_LOAD_GLOBAL && in->op != AMDOSS_IR_OP_LOAD_SHARED &&
                        in->op != AMDOSS_IR_OP_LOAD_GLOBAL_V4 && in->op != AMDOSS_IR_OP_LOAD_SHARED_V4 &&
                        in->op != AMDOSS_IR_OP_ATOMIC_ADD_U32 &&
                        in->op != AMDOSS_IR_OP_DOT2_F32_F16 && in->op != AMDOSS_IR_OP_DOT2_F32_BF16 &&
                        in->op != AMDOSS_IR_OP_DOT4_I32_I8 && in->op != AMDOSS_IR_OP_DOT4_U32_U8 &&
                        in->op != AMDOSS_IR_OP_WAVE_SHUFFLE &&
                        in->op != AMDOSS_IR_OP_WAVE_REDUCE_SUM && in->op != AMDOSS_IR_OP_WAVE_REDUCE_MAX) ||
                       (in->type == AMDOSS_IR_BOOL);

        if (in->op == AMDOSS_IR_OP_PARAM) use_sgpr = 1;

        uint16_t reg = 0u;
        if (use_sgpr) {
            uint8_t align = (w >= 4u) ? 4u : (w >= 2u ? 2u : 1u);
            if (g9_pool_alloc(&sp, pos, end, w, align, &reg) != 0) {
                free(last_use);
                ir_diag_set(diag, in->line, 0, "GFX942 SGPR register file exhausted");
                return -ENOSPC;
            }
            c->locs[pos] = (struct g9_loc){ 's', reg, w };
            g9_mark_s(c, reg, w);
        } else {
            uint8_t align = (w >= 4u) ? 4u : (w >= 2u ? 2u : 1u);
            if (g9_pool_alloc(&vp, pos, end, w, align, &reg) != 0) {
                free(last_use);
                ir_diag_set(diag, in->line, 0, "GFX942 VGPR register file exhausted");
                return -ENOSPC;
            }
            c->locs[pos] = (struct g9_loc){ 'v', reg, w };
            g9_mark_v(c, reg, w);
        }
    }

    c->max_vgpr_used = (uint16_t)(vp.high_water > c->max_vgpr_used ? vp.high_water : c->max_vgpr_used);
    c->max_agpr_used = (uint16_t)(ap.high_water > c->max_agpr_used ? ap.high_water : c->max_agpr_used);
    c->max_sgpr_used = (uint16_t)(sp.high_water > c->max_sgpr_used ? sp.high_water : c->max_sgpr_used);
    c->next_free_sgpr = (uint16_t)((c->max_sgpr_used + 1u) & ~1u);
    free(last_use);
    return 0;
}

static uint16_t g9_ensure_vgpr(struct g9_ctx *c, amdoss_ir_val v, uint16_t tmp) {
    struct g9_loc loc = c->locs[v];
    if (loc.bank == 'v') return loc.reg;
    g9_wait_v(c, 'v', tmp, 1);
    ir_sb_printf(c->sb, "  v_mov_b32_e32 v%u, s%u\n", tmp, loc.reg);
    g9_clear_v(c, tmp, 1);
    return tmp;
}

static void g9_fmt_op(struct g9_ctx *c, amdoss_ir_val v, char out[32]) {
    struct g9_loc loc = c->locs[v];
    snprintf(out, 32, "%c%u", loc.bank, loc.reg);
}

static int g9_is_idx64(const amdoss_ir_kernel *k, amdoss_ir_val v) {
    if (!v || v > k->inst_count) return 0;
    enum amdoss_ir_type t = k->insts[v - 1u].type;
    return t == AMDOSS_IR_U64 || t == AMDOSS_IR_I64;
}

static void g9_emit_wave_lane(struct g9_ctx *c, uint16_t vdst) {
    /* Wave64 hardware lane ID 0..63 (independent of 1D/2D/3D workgroup dims). */
    ir_sb_printf(c->sb, "  v_mbcnt_lo_u32_b32 v%u, -1, 0\n", vdst);
    ir_sb_printf(c->sb, "  v_mbcnt_hi_u32_b32 v%u, -1, v%u\n", vdst, vdst);
}

static void g9_emit_vaddr64(struct g9_ctx *c, amdoss_ir_val ptr, amdoss_ir_val idx, uint32_t elem_bytes) {
    struct ir_strbuf *sb = c->sb;
    struct g9_loc ploc = c->locs[ptr];
    struct g9_loc iloc = c->locs[idx];
    enum amdoss_ir_type it = c->k->insts[idx - 1u].type;
    g9_wait_v(c, 'v', c->v_tmp0, 3);
    if (iloc.bank == 's') {
        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp0, iloc.reg);
        if (it == AMDOSS_IR_U64 || it == AMDOSS_IR_I64)
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp1, (unsigned)(iloc.reg + 1u));
        else if (it == AMDOSS_IR_I32)
            ir_sb_printf(sb, "  v_ashrrev_i32_e32 v%u, 31, v%u\n", c->v_tmp1, c->v_tmp0);
        else
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0\n", c->v_tmp1);
    } else {
        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", c->v_tmp0, iloc.reg);
        if (it == AMDOSS_IR_U64 || it == AMDOSS_IR_I64)
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", c->v_tmp1, (unsigned)(iloc.reg + 1u));
        else if (it == AMDOSS_IR_I32)
            ir_sb_printf(sb, "  v_ashrrev_i32_e32 v%u, 31, v%u\n", c->v_tmp1, c->v_tmp0);
        else
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0\n", c->v_tmp1);
    }
    uint32_t sh = 0u;
    if (elem_bytes == 2u) sh = 1u;
    else if (elem_bytes == 4u) sh = 2u;
    else if (elem_bytes == 8u) sh = 3u;
    else if (elem_bytes == 16u) sh = 4u;
    if (sh > 0u) {
        ir_sb_printf(sb, "  v_lshlrev_b64 v[%u:%u], %u, v[%u:%u]\n",
                     c->v_tmp0, c->v_tmp1, sh, c->v_tmp0, c->v_tmp1);
    }
    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp2, (unsigned)(ploc.reg + 1u));
    ir_sb_printf(sb, "  v_add_co_u32_e64 v%u, s[%u:%u], s%u, v%u\n",
                 c->v_tmp0, c->s_tmp0, (unsigned)(c->s_tmp0 + 1u), ploc.reg, c->v_tmp0);
    ir_sb_printf(sb, "  v_addc_co_u32_e64 v%u, s[%u:%u], v%u, v%u, s[%u:%u]\n",
                 c->v_tmp1, c->s_tmp0, (unsigned)(c->s_tmp0 + 1u),
                 c->v_tmp2, c->v_tmp1, c->s_tmp0, (unsigned)(c->s_tmp0 + 1u));
    c->valu_s_dirty[c->s_tmp0] = 1;
    c->valu_s_dirty[c->s_tmp0 + 1u] = 1;
    g9_clear_v(c, c->v_tmp0, 3);
}

static int g9_find_loop(const struct g9_ctx *c) {
    for (int i = (int)c->cf_sp - 1; i >= 0; --i)
        if (c->cf[i].is_loop) return i;
    return -1;
}

static uint16_t g9_alloc_cf_pair(struct g9_ctx *c) {
    if (c->next_free_sgpr & 1u) c->next_free_sgpr++;
    if (c->next_free_sgpr + 2u > 102u) {
        c->error = -ENOSPC;
        return 0u;
    }
    uint16_t r = c->next_free_sgpr;
    c->next_free_sgpr = (uint16_t)(c->next_free_sgpr + 2u);
    g9_mark_s(c, r, 2u);
    return r;
}

static void g9_emit_body(struct g9_ctx *c) {
    const amdoss_ir_kernel *k = c->k;
    struct ir_strbuf *sb = c->sb;

    /* Load kernargs via GFX9 SMEM (s_load_dword / s_load_dwordx2). */
    for (uint32_t i = 0; i < k->param_count; ++i) {
        const struct ir_param *p = &k->params[i];
        struct g9_loc loc = c->locs[p->val_id];
        if (p->size == 8u) {
            ir_sb_printf(sb, "  s_load_dwordx2 s[%u:%u], s[0:1], 0x%x\n",
                         loc.reg, (unsigned)(loc.reg + 1u), p->offset);
            c->lgkm_s_dirty[loc.reg] = 1;
            c->lgkm_s_dirty[loc.reg + 1u] = 1;
        } else {
            ir_sb_printf(sb, "  s_load_dword s%u, s[0:1], 0x%x\n", loc.reg, p->offset);
            c->lgkm_s_dirty[loc.reg] = 1;
        }
    }

    /* CDNA3 (gfx942/gfx950) packs 2D/3D workitem IDs into v0 ([9:0]=x, [19:10]=y, [29:20]=z). */
    if (c->packed_wid && c->workitem_id_dims >= 1u) {
        if (c->workitem_id_dims >= 2u) {
            ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 20, v0\n", c->v_lane_z);
            ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0x3ff, v%u\n", c->v_lane_z, c->v_lane_z);
        }
        ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 10, v0\n", c->v_lane_y);
        ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0x3ff, v%u\n", c->v_lane_y, c->v_lane_y);
        ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0x3ff, v0\n", c->v_lane_x);
    }

    for (uint32_t i = 0; i < k->inst_count; ++i) {
        const struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        amdoss_ir_val id = i + 1u;
        struct g9_loc dst = c->locs[id];
        char oa[32], ob[32];

        switch (in->op) {
        case AMDOSS_IR_OP_NOP:
        case AMDOSS_IR_OP_PARAM:
            break;

        case AMDOSS_IR_OP_BUILTIN:
            if (in->imm_u32 >= AMDOSS_IR_BUILTIN_WORKGROUP_SIZE_X &&
                in->imm_u32 <= AMDOSS_IR_BUILTIN_WORKGROUP_SIZE_Z) {
                uint32_t wv = (in->imm_u32 == AMDOSS_IR_BUILTIN_WORKGROUP_SIZE_X) ? k->wg_x
                              : (in->imm_u32 == AMDOSS_IR_BUILTIN_WORKGROUP_SIZE_Y ? k->wg_y : k->wg_z);
                if (dst.bank == 's') {
                    ir_sb_printf(sb, "  s_mov_b32 s%u, 0x%x\n", dst.reg, wv);
                    g9_clear_s(c, dst.reg, 1);
                } else {
                    g9_wait_v(c, 'v', dst.reg, 1);
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0x%x\n", dst.reg, wv);
                    g9_clear_v(c, dst.reg, 1);
                }
            }
            break;

        case AMDOSS_IR_OP_CONST_I32:
        case AMDOSS_IR_OP_CONST_U32:
        case AMDOSS_IR_OP_CONST_F32:
            if (dst.bank == 's') {
                ir_sb_printf(sb, "  s_mov_b32 s%u, 0x%x\n", dst.reg, in->imm_u32);
                g9_clear_s(c, dst.reg, 1);
            } else {
                g9_wait_v(c, 'v', dst.reg, 1);
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0x%x\n", dst.reg, in->imm_u32);
                g9_clear_v(c, dst.reg, 1);
            }
            break;

        case AMDOSS_IR_OP_CONST_U64:
            if (dst.bank == 's') {
                ir_sb_printf(sb, "  s_mov_b32 s%u, 0x%x\n", dst.reg, in->imm_u32);
                ir_sb_printf(sb, "  s_mov_b32 s%u, 0x%x\n", (unsigned)(dst.reg + 1u), in->imm2_u32);
                g9_clear_s(c, dst.reg, 2);
            } else {
                g9_wait_v(c, 'v', dst.reg, 2);
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0x%x\n", dst.reg, in->imm_u32);
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0x%x\n", (unsigned)(dst.reg + 1u), in->imm2_u32);
                g9_clear_v(c, dst.reg, 2);
            }
            break;

        case AMDOSS_IR_OP_CAST: {
            enum amdoss_ir_type st = k->insts[in->a - 1u].type;
            g9_wait_val(c, in->a, 0);
            struct g9_loc sl = c->locs[in->a];
            if (in->type == AMDOSS_IR_U64 || in->type == AMDOSS_IR_I64) {
                int sext = (st == AMDOSS_IR_I32 || st == AMDOSS_IR_I8);
                if (dst.bank == 's') {
                    ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n", dst.reg, sl.reg);
                    if (st == AMDOSS_IR_U64 || st == AMDOSS_IR_I64)
                        ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n", (unsigned)(dst.reg + 1u), (unsigned)(sl.reg + 1u));
                    else if (sext)
                        ir_sb_printf(sb, "  s_ashr_i32 s%u, s%u, 31\n", (unsigned)(dst.reg + 1u), sl.reg);
                    else
                        ir_sb_printf(sb, "  s_mov_b32 s%u, 0\n", (unsigned)(dst.reg + 1u));
                    g9_clear_s(c, dst.reg, 2);
                } else {
                    g9_wait_v(c, 'v', dst.reg, 2);
                    if (st == AMDOSS_IR_U64 || st == AMDOSS_IR_I64) {
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n", dst.reg, sl.bank, sl.reg);
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n",
                                     (unsigned)(dst.reg + 1u), sl.bank, (unsigned)(sl.reg + 1u));
                    } else {
                        uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", dst.reg, va);
                        if (sext)
                            ir_sb_printf(sb, "  v_ashrrev_i32_e32 v%u, 31, v%u\n", (unsigned)(dst.reg + 1u), va);
                        else
                            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0\n", (unsigned)(dst.reg + 1u));
                    }
                    g9_clear_v(c, dst.reg, 2);
                }
            } else if ((st == AMDOSS_IR_U64 || st == AMDOSS_IR_I64) &&
                       (in->type == AMDOSS_IR_U32 || in->type == AMDOSS_IR_I32)) {
                if (dst.bank == 's') {
                    ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n", dst.reg, sl.reg);
                    g9_clear_s(c, dst.reg, 1);
                } else {
                    g9_wait_v(c, 'v', dst.reg, 1);
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n", dst.reg, sl.bank, sl.reg);
                    g9_clear_v(c, dst.reg, 1);
                }
            } else if (st == AMDOSS_IR_BF16 && in->type == AMDOSS_IR_F32) {
                g9_wait_v(c, 'v', dst.reg, 1);
                uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 16, v%u\n", dst.reg, va);
                g9_clear_v(c, dst.reg, 1);
            } else if (st == AMDOSS_IR_F32 && in->type == AMDOSS_IR_BF16) {
                /* Bitwise RNE f32 -> bf16. */
                g9_wait_v(c, 'v', dst.reg, 1);
                uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 16, v%u\n", c->v_tmp1, va);
                ir_sb_printf(sb, "  v_and_b32_e32 v%u, 1, v%u\n", c->v_tmp1, c->v_tmp1);
                ir_sb_printf(sb, "  v_add_u32_e32 v%u, 0x7fff, v%u\n", c->v_tmp1, c->v_tmp1);
                ir_sb_printf(sb, "  v_add_u32_e32 v%u, v%u, v%u\n", c->v_tmp1, va, c->v_tmp1);
                ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 16, v%u\n", dst.reg, c->v_tmp1);
                g9_clear_v(c, dst.reg, 1);
            } else if (st == AMDOSS_IR_F16 && in->type == AMDOSS_IR_F32) {
                g9_wait_v(c, 'v', dst.reg, 1);
                uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                ir_sb_printf(sb, "  v_cvt_f32_f16_e32 v%u, v%u\n", dst.reg, va);
                g9_clear_v(c, dst.reg, 1);
            } else if (st == AMDOSS_IR_F32 && in->type == AMDOSS_IR_F16) {
                g9_wait_v(c, 'v', dst.reg, 1);
                uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                ir_sb_printf(sb, "  v_cvt_f16_f32_e32 v%u, v%u\n", dst.reg, va);
                g9_clear_v(c, dst.reg, 1);
            } else if ((st == AMDOSS_IR_I32 || st == AMDOSS_IR_I8) && in->type == AMDOSS_IR_F32) {
                g9_wait_v(c, 'v', dst.reg, 1);
                uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                ir_sb_printf(sb, "  v_cvt_f32_i32_e32 v%u, v%u\n", dst.reg, va);
                g9_clear_v(c, dst.reg, 1);
            } else if ((st == AMDOSS_IR_U32 || st == AMDOSS_IR_U8) && in->type == AMDOSS_IR_F32) {
                g9_wait_v(c, 'v', dst.reg, 1);
                uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                ir_sb_printf(sb, "  v_cvt_f32_u32_e32 v%u, v%u\n", dst.reg, va);
                g9_clear_v(c, dst.reg, 1);
            } else if (st == AMDOSS_IR_F32 && in->type == AMDOSS_IR_I32) {
                g9_wait_v(c, 'v', dst.reg, 1);
                uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                ir_sb_printf(sb, "  v_cvt_i32_f32_e32 v%u, v%u\n", dst.reg, va);
                g9_clear_v(c, dst.reg, 1);
            } else if (st == AMDOSS_IR_F32 && in->type == AMDOSS_IR_U32) {
                g9_wait_v(c, 'v', dst.reg, 1);
                uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                ir_sb_printf(sb, "  v_cvt_u32_f32_e32 v%u, v%u\n", dst.reg, va);
                g9_clear_v(c, dst.reg, 1);
            } else if (in->type == AMDOSS_IR_U8) {
                if (dst.bank == 's') {
                    ir_sb_printf(sb, "  s_and_b32 s%u, s%u, 0xff\n", dst.reg, sl.reg);
                    g9_clear_s(c, dst.reg, 1);
                } else {
                    g9_wait_v(c, 'v', dst.reg, 1);
                    uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                    ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0xff, v%u\n", dst.reg, va);
                    g9_clear_v(c, dst.reg, 1);
                }
            } else if (in->type == AMDOSS_IR_I8) {
                if (dst.bank == 's') {
                    ir_sb_printf(sb, "  s_sext_i32_i8 s%u, s%u\n", dst.reg, sl.reg);
                    g9_clear_s(c, dst.reg, 1);
                } else {
                    g9_wait_v(c, 'v', dst.reg, 1);
                    uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                    ir_sb_printf(sb, "  v_bfe_i32 v%u, v%u, 0, 8\n", dst.reg, va);
                    g9_clear_v(c, dst.reg, 1);
                }
            } else {
                if (dst.bank == 's') {
                    ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n", dst.reg, sl.reg);
                    g9_clear_s(c, dst.reg, 1);
                } else {
                    g9_wait_v(c, 'v', dst.reg, 1);
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n", dst.reg, sl.bank, sl.reg);
                    g9_clear_v(c, dst.reg, 1);
                }
            }
            break;
        }

        case AMDOSS_IR_OP_NEG:
        case AMDOSS_IR_OP_ABS:
        case AMDOSS_IR_OP_NOT:
        case AMDOSS_IR_OP_SQRT:
        case AMDOSS_IR_OP_RSQ:
        case AMDOSS_IR_OP_EXP2:
        case AMDOSS_IR_OP_LOG2:
        case AMDOSS_IR_OP_RCP: {
            g9_wait_val(c, in->a, 0);
            if (dst.bank == 's') {
                g9_fmt_op(c, in->a, oa);
                if (in->op == AMDOSS_IR_OP_NEG) ir_sb_printf(sb, "  s_sub_i32 s%u, 0, %s\n", dst.reg, oa);
                else if (in->op == AMDOSS_IR_OP_ABS) ir_sb_printf(sb, "  s_abs_i32 s%u, %s\n", dst.reg, oa);
                else ir_sb_printf(sb, "  s_not_b32 s%u, %s\n", dst.reg, oa);
                g9_clear_s(c, dst.reg, 1);
            } else {
                g9_wait_v(c, 'v', dst.reg, 1);
                uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                if (in->op == AMDOSS_IR_OP_NEG) {
                    if (in->type == AMDOSS_IR_F32) ir_sb_printf(sb, "  v_xor_b32_e32 v%u, 0x80000000, v%u\n", dst.reg, va);
                    else ir_sb_printf(sb, "  v_sub_u32_e32 v%u, 0, v%u\n", dst.reg, va);
                } else if (in->op == AMDOSS_IR_OP_ABS) {
                    if (in->type == AMDOSS_IR_F32) ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0x7fffffff, v%u\n", dst.reg, va);
                    else {
                        ir_sb_printf(sb, "  v_sub_u32_e32 v%u, 0, v%u\n", c->v_tmp1, va);
                        ir_sb_printf(sb, "  v_max_i32_e32 v%u, v%u, v%u\n", dst.reg, va, c->v_tmp1);
                    }
                } else if (in->op == AMDOSS_IR_OP_NOT) {
                    ir_sb_printf(sb, "  v_not_b32_e32 v%u, v%u\n", dst.reg, va);
                } else if (in->op == AMDOSS_IR_OP_SQRT) {
                    ir_sb_printf(sb, "  v_sqrt_f32_e32 v%u, v%u\n  s_nop 0\n", dst.reg, va);
                } else if (in->op == AMDOSS_IR_OP_RSQ) {
                    ir_sb_printf(sb, "  v_rsq_f32_e32 v%u, v%u\n  s_nop 0\n", dst.reg, va);
                } else if (in->op == AMDOSS_IR_OP_EXP2) {
                    ir_sb_printf(sb, "  v_exp_f32_e32 v%u, v%u\n  s_nop 0\n", dst.reg, va);
                } else if (in->op == AMDOSS_IR_OP_LOG2) {
                    ir_sb_printf(sb, "  v_log_f32_e32 v%u, v%u\n  s_nop 0\n", dst.reg, va);
                } else {
                    ir_sb_printf(sb, "  v_rcp_f32_e32 v%u, v%u\n  s_nop 0\n", dst.reg, va);
                }
                g9_clear_v(c, dst.reg, 1);
            }
            break;
        }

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
        case AMDOSS_IR_OP_SHR: {
            g9_wait_val(c, in->a, 0);
            g9_wait_val(c, in->b, 0);
            if (in->type == AMDOSS_IR_U64 || in->type == AMDOSS_IR_I64) {
                struct g9_loc la = c->locs[in->a], lb = c->locs[in->b];
                if (dst.bank == 's') {
                    if (in->op == AMDOSS_IR_OP_ADD) {
                        ir_sb_printf(sb, "  s_add_u32 s%u, s%u, s%u\n", dst.reg, la.reg, lb.reg);
                        ir_sb_printf(sb, "  s_addc_u32 s%u, s%u, s%u\n",
                                     (unsigned)(dst.reg + 1u), (unsigned)(la.reg + 1u), (unsigned)(lb.reg + 1u));
                    } else if (in->op == AMDOSS_IR_OP_SUB) {
                        ir_sb_printf(sb, "  s_sub_u32 s%u, s%u, s%u\n", dst.reg, la.reg, lb.reg);
                        ir_sb_printf(sb, "  s_subb_u32 s%u, s%u, s%u\n",
                                     (unsigned)(dst.reg + 1u), (unsigned)(la.reg + 1u), (unsigned)(lb.reg + 1u));
                    } else if (in->op == AMDOSS_IR_OP_SHL) {
                        ir_sb_printf(sb, "  s_lshl_b64 s[%u:%u], s[%u:%u], s%u\n",
                                     dst.reg, (unsigned)(dst.reg + 1u), la.reg, (unsigned)(la.reg + 1u), lb.reg);
                    } else if (in->op == AMDOSS_IR_OP_SHR) {
                        ir_sb_printf(sb, "  %s s[%u:%u], s[%u:%u], s%u\n",
                                     in->type == AMDOSS_IR_I64 ? "s_ashr_i64" : "s_lshr_b64",
                                     dst.reg, (unsigned)(dst.reg + 1u), la.reg, (unsigned)(la.reg + 1u), lb.reg);
                    } else if (in->op == AMDOSS_IR_OP_MUL) {
                        ir_sb_printf(sb, "  s_mul_i32 s%u, s%u, s%u\n", c->s_tmp0, la.reg, (unsigned)(lb.reg + 1u));
                        ir_sb_printf(sb, "  s_mul_i32 s%u, s%u, s%u\n", (unsigned)(c->s_tmp0 + 1u), (unsigned)(la.reg + 1u), lb.reg);
                        ir_sb_printf(sb, "  s_add_u32 s%u, s%u, s%u\n", c->s_tmp0, c->s_tmp0, (unsigned)(c->s_tmp0 + 1u));
                        ir_sb_printf(sb, "  s_mul_hi_u32 s%u, s%u, s%u\n", (unsigned)(dst.reg + 1u), la.reg, lb.reg);
                        ir_sb_printf(sb, "  s_mul_i32 s%u, s%u, s%u\n", dst.reg, la.reg, lb.reg);
                        ir_sb_printf(sb, "  s_add_u32 s%u, s%u, s%u\n", (unsigned)(dst.reg + 1u), (unsigned)(dst.reg + 1u), c->s_tmp0);
                    } else {
                        const char *mn = (in->op == AMDOSS_IR_OP_AND) ? "s_and_b64"
                                         : (in->op == AMDOSS_IR_OP_OR ? "s_or_b64" : "s_xor_b64");
                        ir_sb_printf(sb, "  %s s[%u:%u], s[%u:%u], s[%u:%u]\n", mn,
                                     dst.reg, (unsigned)(dst.reg + 1u),
                                     la.reg, (unsigned)(la.reg + 1u), lb.reg, (unsigned)(lb.reg + 1u));
                    }
                    g9_clear_s(c, dst.reg, 2);
                } else {
                    g9_wait_v(c, 'v', dst.reg, 2);
                    g9_wait_v(c, 'v', c->v_tmp0, 4);
                    uint16_t alo = c->v_tmp0, ahi = c->v_tmp1, blo = c->v_tmp2, bhi = c->v_tmp3;
                    if (la.bank == 'v') { alo = la.reg; ahi = (uint16_t)(la.reg + 1u); }
                    else {
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", alo, la.reg);
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", ahi, (unsigned)(la.reg + 1u));
                    }
                    if (lb.bank == 'v') { blo = lb.reg; bhi = (uint16_t)(lb.reg + 1u); }
                    else {
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", blo, lb.reg);
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", bhi, (unsigned)(lb.reg + 1u));
                    }
                    if (in->op == AMDOSS_IR_OP_ADD) {
                        ir_sb_printf(sb, "  v_add_co_u32_e64 v%u, s[%u:%u], v%u, v%u\n",
                                     dst.reg, c->s_tmp0, (unsigned)(c->s_tmp0 + 1u), alo, blo);
                        ir_sb_printf(sb, "  v_addc_co_u32_e64 v%u, s[%u:%u], v%u, v%u, s[%u:%u]\n",
                                     (unsigned)(dst.reg + 1u), c->s_tmp0, (unsigned)(c->s_tmp0 + 1u),
                                     ahi, bhi, c->s_tmp0, (unsigned)(c->s_tmp0 + 1u));
                        c->valu_s_dirty[c->s_tmp0] = 1; c->valu_s_dirty[c->s_tmp0 + 1u] = 1;
                    } else if (in->op == AMDOSS_IR_OP_SUB) {
                        ir_sb_printf(sb, "  v_sub_co_u32_e64 v%u, s[%u:%u], v%u, v%u\n",
                                     dst.reg, c->s_tmp0, (unsigned)(c->s_tmp0 + 1u), alo, blo);
                        ir_sb_printf(sb, "  v_subb_co_u32_e64 v%u, s[%u:%u], v%u, v%u, s[%u:%u]\n",
                                     (unsigned)(dst.reg + 1u), c->s_tmp0, (unsigned)(c->s_tmp0 + 1u),
                                     ahi, bhi, c->s_tmp0, (unsigned)(c->s_tmp0 + 1u));
                        c->valu_s_dirty[c->s_tmp0] = 1; c->valu_s_dirty[c->s_tmp0 + 1u] = 1;
                    } else if (in->op == AMDOSS_IR_OP_MUL) {
                        /* Copy both operands to v_tmp0..v_tmp3 so cross-terms never
                         * clobber alo/blo and dst may safely alias either source. */
                        if (alo != c->v_tmp0) {
                            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", c->v_tmp0, alo);
                            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", c->v_tmp1, ahi);
                        }
                        if (blo != c->v_tmp2) {
                            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", c->v_tmp2, blo);
                            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", c->v_tmp3, bhi);
                        }
                        ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n", c->v_tmp3, c->v_tmp0, c->v_tmp3);
                        ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n", c->v_tmp1, c->v_tmp1, c->v_tmp2);
                        ir_sb_printf(sb, "  v_add_u32_e32 v%u, v%u, v%u\n", c->v_tmp1, c->v_tmp1, c->v_tmp3);
                        ir_sb_printf(sb, "  v_mul_hi_u32 v%u, v%u, v%u\n", c->v_tmp3, c->v_tmp0, c->v_tmp2);
                        ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n", dst.reg, c->v_tmp0, c->v_tmp2);
                        ir_sb_printf(sb, "  v_add_u32_e32 v%u, v%u, v%u\n",
                                     (unsigned)(dst.reg + 1u), c->v_tmp3, c->v_tmp1);
                    } else if (in->op == AMDOSS_IR_OP_SHL) {
                        ir_sb_printf(sb, "  v_lshlrev_b64 v[%u:%u], v%u, v[%u:%u]\n",
                                     dst.reg, (unsigned)(dst.reg + 1u), blo, alo, ahi);
                    } else if (in->op == AMDOSS_IR_OP_SHR) {
                        ir_sb_printf(sb, "  %s v[%u:%u], v%u, v[%u:%u]\n",
                                     in->type == AMDOSS_IR_I64 ? "v_ashrrev_i64" : "v_lshrrev_b64",
                                     dst.reg, (unsigned)(dst.reg + 1u), blo, alo, ahi);
                    } else {
                        const char *mn = (in->op == AMDOSS_IR_OP_AND) ? "v_and_b32_e32"
                                         : (in->op == AMDOSS_IR_OP_OR ? "v_or_b32_e32" : "v_xor_b32_e32");
                        ir_sb_printf(sb, "  %s v%u, v%u, v%u\n", mn, dst.reg, alo, blo);
                        ir_sb_printf(sb, "  %s v%u, v%u, v%u\n", mn, (unsigned)(dst.reg + 1u), ahi, bhi);
                    }
                    g9_clear_v(c, dst.reg, 2);
                }
                break;
            }
            if (dst.bank == 's') {
                g9_fmt_op(c, in->a, oa); g9_fmt_op(c, in->b, ob);
                const char *mn = "s_add_u32";
                int is_signed = (in->type == AMDOSS_IR_I32 || in->type == AMDOSS_IR_I8);
                switch (in->op) {
                case AMDOSS_IR_OP_ADD: mn = is_signed ? "s_add_i32" : "s_add_u32"; break;
                case AMDOSS_IR_OP_SUB: mn = is_signed ? "s_sub_i32" : "s_sub_u32"; break;
                case AMDOSS_IR_OP_MUL: mn = "s_mul_i32"; break;
                case AMDOSS_IR_OP_MIN: mn = is_signed ? "s_min_i32" : "s_min_u32"; break;
                case AMDOSS_IR_OP_MAX: mn = is_signed ? "s_max_i32" : "s_max_u32"; break;
                case AMDOSS_IR_OP_AND: mn = "s_and_b32"; break;
                case AMDOSS_IR_OP_OR:  mn = "s_or_b32"; break;
                case AMDOSS_IR_OP_XOR: mn = "s_xor_b32"; break;
                case AMDOSS_IR_OP_SHL: mn = "s_lshl_b32"; break;
                case AMDOSS_IR_OP_SHR: mn = is_signed ? "s_ashr_i32" : "s_lshr_b32"; break;
                default: break;
                }
                ir_sb_printf(sb, "  %s s%u, %s, %s\n", mn, dst.reg, oa, ob);
                g9_clear_s(c, dst.reg, 1);
            } else {
                g9_wait_v(c, 'v', dst.reg, 1);
                uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                uint16_t vb = g9_ensure_vgpr(c, in->b, c->v_tmp1);
                int is_f = (in->type == AMDOSS_IR_F32);
                int is_s = (in->type == AMDOSS_IR_I32 || in->type == AMDOSS_IR_I8);
                if (in->op == AMDOSS_IR_OP_DIV_F32) {
                    ir_sb_printf(sb, "  v_rcp_f32_e32 v%u, v%u\n  s_nop 0\n", c->v_tmp2, vb);
                    ir_sb_printf(sb, "  v_mul_f32_e32 v%u, v%u, v%u\n", dst.reg, va, c->v_tmp2);
                } else if (in->op == AMDOSS_IR_OP_MUL && !is_f) {
                    ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n", dst.reg, va, vb);
                } else if (in->op == AMDOSS_IR_OP_SHL) {
                    ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, v%u, v%u\n", dst.reg, vb, va);
                } else if (in->op == AMDOSS_IR_OP_SHR) {
                    ir_sb_printf(sb, "  %s v%u, v%u, v%u\n",
                                 is_s ? "v_ashrrev_i32_e32" : "v_lshrrev_b32_e32", dst.reg, vb, va);
                } else {
                    const char *mn = "v_add_u32_e32";
                    switch (in->op) {
                    case AMDOSS_IR_OP_ADD: mn = is_f ? "v_add_f32_e32" : "v_add_u32_e32"; break;
                    case AMDOSS_IR_OP_SUB: mn = is_f ? "v_sub_f32_e32" : "v_sub_u32_e32"; break;
                    case AMDOSS_IR_OP_MUL: mn = "v_mul_f32_e32"; break;
                    case AMDOSS_IR_OP_MIN: mn = is_f ? "v_min_f32_e32" : (is_s ? "v_min_i32_e32" : "v_min_u32_e32"); break;
                    case AMDOSS_IR_OP_MAX: mn = is_f ? "v_max_f32_e32" : (is_s ? "v_max_i32_e32" : "v_max_u32_e32"); break;
                    case AMDOSS_IR_OP_AND: mn = "v_and_b32_e32"; break;
                    case AMDOSS_IR_OP_OR:  mn = "v_or_b32_e32"; break;
                    case AMDOSS_IR_OP_XOR: mn = "v_xor_b32_e32"; break;
                    default: break;
                    }
                    ir_sb_printf(sb, "  %s v%u, v%u, v%u\n", mn, dst.reg, va, vb);
                }
                g9_clear_v(c, dst.reg, 1);
            }
            break;
        }

        case AMDOSS_IR_OP_FMA: {
            g9_wait_val(c, in->a, 0);
            g9_wait_val(c, in->b, 0);
            g9_wait_val(c, in->c, 0);
            g9_wait_v(c, 'v', dst.reg, 1);
            uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
            uint16_t vb = g9_ensure_vgpr(c, in->b, c->v_tmp1);
            uint16_t vc = g9_ensure_vgpr(c, in->c, c->v_tmp2);
            ir_sb_printf(sb, "  v_fma_f32 v%u, v%u, v%u, v%u\n", dst.reg, va, vb, vc);
            g9_clear_v(c, dst.reg, 1);
            break;
        }

        case AMDOSS_IR_OP_SELECT: {
            g9_wait_val(c, in->a, 0);
            g9_wait_val(c, in->b, 0);
            g9_wait_val(c, in->c, 0);
            struct g9_loc cloc = c->locs[in->a];
            if (dst.bank == 's') {
                g9_fmt_op(c, in->b, oa); g9_fmt_op(c, in->c, ob);
                ir_sb_printf(sb, "  s_cmp_lg_u32 s%u, 0\n", cloc.reg);
                ir_sb_printf(sb, "  s_cselect_b32 s%u, %s, %s\n", dst.reg, oa, ob);
                g9_clear_s(c, dst.reg, 1);
            } else {
                g9_wait_v(c, 'v', dst.reg, 1);
                uint16_t vb = g9_ensure_vgpr(c, in->b, c->v_tmp0);
                uint16_t vc = g9_ensure_vgpr(c, in->c, c->v_tmp1);
                if (cloc.width == 1u) {
                    /* Uniform bool (0/1) -> expand to 64-bit mask in s_tmp0:s_tmp0+1. */
                    ir_sb_printf(sb, "  s_cmp_lg_u32 s%u, 0\n", cloc.reg);
                    ir_sb_printf(sb, "  s_cselect_b64 s[%u:%u], -1, 0\n",
                                 c->s_tmp0, (unsigned)(c->s_tmp0 + 1u));
                    ir_sb_printf(sb, "  v_cndmask_b32_e64 v%u, v%u, v%u, s[%u:%u]\n",
                                 dst.reg, vc, vb, c->s_tmp0, (unsigned)(c->s_tmp0 + 1u));
                } else {
                    ir_sb_printf(sb, "  v_cndmask_b32_e64 v%u, v%u, v%u, s[%u:%u]\n",
                                 dst.reg, vc, vb, cloc.reg, (unsigned)(cloc.reg + 1u));
                }
                g9_clear_v(c, dst.reg, 1);
            }
            break;
        }

        case AMDOSS_IR_OP_CMP_EQ:
        case AMDOSS_IR_OP_CMP_NE:
        case AMDOSS_IR_OP_CMP_LT:
        case AMDOSS_IR_OP_CMP_LE:
        case AMDOSS_IR_OP_CMP_GT:
        case AMDOSS_IR_OP_CMP_GE: {
            g9_wait_val(c, in->a, 0);
            g9_wait_val(c, in->b, 0);
            enum amdoss_ir_type ot = k->insts[in->a - 1u].type;
            if (in->scope == AMDOSS_IR_UNIFORM && ot != AMDOSS_IR_F32 &&
                ot != AMDOSS_IR_U64 && ot != AMDOSS_IR_I64) {
                g9_fmt_op(c, in->a, oa); g9_fmt_op(c, in->b, ob);
                int is_s = (ot == AMDOSS_IR_I32 || ot == AMDOSS_IR_I8);
                const char *mn = "s_cmp_eq_u32";
                switch (in->op) {
                case AMDOSS_IR_OP_CMP_EQ: mn = is_s ? "s_cmp_eq_i32" : "s_cmp_eq_u32"; break;
                case AMDOSS_IR_OP_CMP_NE: mn = is_s ? "s_cmp_lg_i32" : "s_cmp_lg_u32"; break;
                case AMDOSS_IR_OP_CMP_LT: mn = is_s ? "s_cmp_lt_i32" : "s_cmp_lt_u32"; break;
                case AMDOSS_IR_OP_CMP_LE: mn = is_s ? "s_cmp_le_i32" : "s_cmp_le_u32"; break;
                case AMDOSS_IR_OP_CMP_GT: mn = is_s ? "s_cmp_gt_i32" : "s_cmp_gt_u32"; break;
                case AMDOSS_IR_OP_CMP_GE: mn = is_s ? "s_cmp_ge_i32" : "s_cmp_ge_u32"; break;
                default: break;
                }
                ir_sb_printf(sb, "  %s %s, %s\n", mn, oa, ob);
                ir_sb_printf(sb, "  s_cselect_b32 s%u, 1, 0\n", dst.reg);
                g9_clear_s(c, dst.reg, 1);
            } else if (ot == AMDOSS_IR_U64 || ot == AMDOSS_IR_I64) {
                struct g9_loc la = c->locs[in->a], lb = c->locs[in->b];
                uint16_t alo = c->v_tmp0, blo = c->v_tmp2;
                if (la.bank == 'v') alo = la.reg;
                else {
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp0, la.reg);
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp1, (unsigned)(la.reg + 1u));
                }
                if (lb.bank == 'v') blo = lb.reg;
                else {
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp2, lb.reg);
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp3, (unsigned)(lb.reg + 1u));
                }
                int is_s = (ot == AMDOSS_IR_I64);
                const char *mn = "v_cmp_eq_u64_e64";
                switch (in->op) {
                case AMDOSS_IR_OP_CMP_EQ: mn = is_s ? "v_cmp_eq_i64_e64" : "v_cmp_eq_u64_e64"; break;
                case AMDOSS_IR_OP_CMP_NE: mn = is_s ? "v_cmp_ne_i64_e64" : "v_cmp_ne_u64_e64"; break;
                case AMDOSS_IR_OP_CMP_LT: mn = is_s ? "v_cmp_lt_i64_e64" : "v_cmp_lt_u64_e64"; break;
                case AMDOSS_IR_OP_CMP_LE: mn = is_s ? "v_cmp_le_i64_e64" : "v_cmp_le_u64_e64"; break;
                case AMDOSS_IR_OP_CMP_GT: mn = is_s ? "v_cmp_gt_i64_e64" : "v_cmp_gt_u64_e64"; break;
                case AMDOSS_IR_OP_CMP_GE: mn = is_s ? "v_cmp_ge_i64_e64" : "v_cmp_ge_u64_e64"; break;
                default: break;
                }
                if (dst.width == 1u) {
                    ir_sb_printf(sb, "  %s s[%u:%u], v[%u:%u], v[%u:%u]\n", mn,
                                 c->s_tmp0, (unsigned)(c->s_tmp0 + 1u),
                                 alo, (unsigned)(alo + 1u), blo, (unsigned)(blo + 1u));
                    ir_sb_printf(sb, "  s_and_b64 s[%u:%u], s[%u:%u], exec\n",
                                 c->s_tmp0, (unsigned)(c->s_tmp0 + 1u),
                                 c->s_tmp0, (unsigned)(c->s_tmp0 + 1u));
                    ir_sb_printf(sb, "  s_cselect_b32 s%u, 1, 0\n", dst.reg);
                    g9_clear_s(c, dst.reg, 1);
                } else {
                    ir_sb_printf(sb, "  %s s[%u:%u], v[%u:%u], v[%u:%u]\n", mn,
                                 dst.reg, (unsigned)(dst.reg + 1u),
                                 alo, (unsigned)(alo + 1u), blo, (unsigned)(blo + 1u));
                    c->valu_s_dirty[dst.reg] = 1; c->valu_s_dirty[dst.reg + 1u] = 1;
                }
            } else {
                uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
                uint16_t vb = g9_ensure_vgpr(c, in->b, c->v_tmp1);
                int is_f = (ot == AMDOSS_IR_F32);
                int is_s = (ot == AMDOSS_IR_I32 || ot == AMDOSS_IR_I8);
                const char *mn = "v_cmp_eq_u32_e64";
                switch (in->op) {
                case AMDOSS_IR_OP_CMP_EQ: mn = is_f ? "v_cmp_eq_f32_e64" : (is_s ? "v_cmp_eq_i32_e64" : "v_cmp_eq_u32_e64"); break;
                case AMDOSS_IR_OP_CMP_NE: mn = is_f ? "v_cmp_neq_f32_e64" : (is_s ? "v_cmp_ne_i32_e64" : "v_cmp_ne_u32_e64"); break;
                case AMDOSS_IR_OP_CMP_LT: mn = is_f ? "v_cmp_lt_f32_e64" : (is_s ? "v_cmp_lt_i32_e64" : "v_cmp_lt_u32_e64"); break;
                case AMDOSS_IR_OP_CMP_LE: mn = is_f ? "v_cmp_le_f32_e64" : (is_s ? "v_cmp_le_i32_e64" : "v_cmp_le_u32_e64"); break;
                case AMDOSS_IR_OP_CMP_GT: mn = is_f ? "v_cmp_gt_f32_e64" : (is_s ? "v_cmp_gt_i32_e64" : "v_cmp_gt_u32_e64"); break;
                case AMDOSS_IR_OP_CMP_GE: mn = is_f ? "v_cmp_ge_f32_e64" : (is_s ? "v_cmp_ge_i32_e64" : "v_cmp_ge_u32_e64"); break;
                default: break;
                }
                if (dst.width == 1u) {
                    ir_sb_printf(sb, "  %s s[%u:%u], v%u, v%u\n", mn,
                                 c->s_tmp0, (unsigned)(c->s_tmp0 + 1u), va, vb);
                    ir_sb_printf(sb, "  s_and_b64 s[%u:%u], s[%u:%u], exec\n",
                                 c->s_tmp0, (unsigned)(c->s_tmp0 + 1u),
                                 c->s_tmp0, (unsigned)(c->s_tmp0 + 1u));
                    ir_sb_printf(sb, "  s_cselect_b32 s%u, 1, 0\n", dst.reg);
                    g9_clear_s(c, dst.reg, 1);
                } else {
                    ir_sb_printf(sb, "  %s s[%u:%u], v%u, v%u\n", mn,
                                 dst.reg, (unsigned)(dst.reg + 1u), va, vb);
                    c->valu_s_dirty[dst.reg] = 1; c->valu_s_dirty[dst.reg + 1u] = 1;
                }
            }
            break;
        }

        case AMDOSS_IR_OP_LOAD_GLOBAL: {
            g9_wait_val(c, in->a, 1);
            g9_wait_val(c, in->b, 0);
            struct g9_loc ploc = c->locs[in->a];
            uint32_t eb = ir_type_bytes(in->type);
            const char *mn = "global_load_dword";
            if (in->type == AMDOSS_IR_U8) mn = "global_load_ubyte";
            else if (in->type == AMDOSS_IR_I8) mn = "global_load_sbyte";
            else if (eb == 2u) mn = "global_load_ushort";
            else if (eb == 8u) mn = "global_load_dwordx2";
            g9_push_vmcnt(c, 'v', dst.reg, (uint16_t)(dst.reg + dst.width - 1u));
            if (g9_is_idx64(k, in->b)) {
                g9_emit_vaddr64(c, in->a, in->b, eb);
                if (dst.width == 2u)
                    ir_sb_printf(sb, "  %s v[%u:%u], v[%u:%u], off\n", mn,
                                 dst.reg, (unsigned)(dst.reg + 1u), c->v_tmp0, c->v_tmp1);
                else
                    ir_sb_printf(sb, "  %s v%u, v[%u:%u], off\n", mn, dst.reg, c->v_tmp0, c->v_tmp1);
            } else {
                uint16_t vi = g9_ensure_vgpr(c, in->b, c->v_tmp0);
                uint16_t voff = vi;
                if (eb == 2u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 1, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
                else if (eb == 4u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
                else if (eb == 8u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 3, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
                if (dst.width == 2u)
                    ir_sb_printf(sb, "  %s v[%u:%u], v%u, s[%u:%u]\n", mn,
                                 dst.reg, (unsigned)(dst.reg + 1u), voff, ploc.reg, (unsigned)(ploc.reg + 1u));
                else
                    ir_sb_printf(sb, "  %s v%u, v%u, s[%u:%u]\n", mn,
                                 dst.reg, voff, ploc.reg, (unsigned)(ploc.reg + 1u));
            }
            break;
        }

        case AMDOSS_IR_OP_STORE_GLOBAL: {
            g9_wait_val(c, in->a, 1);
            g9_wait_val(c, in->b, 0);
            g9_wait_val(c, in->c, 0);
            struct g9_loc ploc = c->locs[in->a];
            enum amdoss_ir_type vt = k->insts[in->c - 1u].type;
            uint32_t eb = ir_type_bytes(vt);
            const char *mn = "global_store_dword";
            if (eb == 1u) mn = "global_store_byte";
            else if (eb == 2u) mn = "global_store_short";
            else if (eb == 8u) mn = "global_store_dwordx2";
            struct g9_loc vloc = c->locs[in->c];
            if (g9_is_idx64(k, in->b)) {
                g9_emit_vaddr64(c, in->a, in->b, eb);
                if (eb == 8u) {
                    if (vloc.bank == 's') {
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp2, vloc.reg);
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp3, (unsigned)(vloc.reg + 1u));
                        ir_sb_printf(sb, "  %s v[%u:%u], v[%u:%u], off\n", mn, c->v_tmp0, c->v_tmp1, c->v_tmp2, c->v_tmp3);
                    } else {
                        ir_sb_printf(sb, "  %s v[%u:%u], v[%u:%u], off\n", mn,
                                     c->v_tmp0, c->v_tmp1, vloc.reg, (unsigned)(vloc.reg + 1u));
                    }
                } else {
                    uint16_t vv = g9_ensure_vgpr(c, in->c, c->v_tmp2);
                    ir_sb_printf(sb, "  %s v[%u:%u], v%u, off\n", mn, c->v_tmp0, c->v_tmp1, vv);
                }
            } else {
                uint16_t vi = g9_ensure_vgpr(c, in->b, c->v_tmp0);
                uint16_t voff = vi;
                if (eb == 2u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 1, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
                else if (eb == 4u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
                else if (eb == 8u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 3, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
                if (eb == 8u) {
                    if (vloc.bank == 's') {
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp2, vloc.reg);
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp3, (unsigned)(vloc.reg + 1u));
                        ir_sb_printf(sb, "  %s v%u, v[%u:%u], s[%u:%u]\n", mn, voff, c->v_tmp2, c->v_tmp3,
                                     ploc.reg, (unsigned)(ploc.reg + 1u));
                    } else {
                        ir_sb_printf(sb, "  %s v%u, v[%u:%u], s[%u:%u]\n", mn, voff,
                                     vloc.reg, (unsigned)(vloc.reg + 1u), ploc.reg, (unsigned)(ploc.reg + 1u));
                    }
                } else {
                    uint16_t vv = g9_ensure_vgpr(c, in->c, c->v_tmp1);
                    ir_sb_printf(sb, "  %s v%u, v%u, s[%u:%u]\n", mn, voff, vv,
                                 ploc.reg, (unsigned)(ploc.reg + 1u));
                }
            }
            c->vmem_store_dirty = 1;
            break;
        }

        case AMDOSS_IR_OP_LOAD_GLOBAL_V4: {
            g9_wait_val(c, in->a, 1);
            g9_wait_val(c, in->b, 0);
            struct g9_loc ploc = c->locs[in->a];
            uint32_t eb = ir_type_bytes(k->params[k->insts[in->a - 1u].imm_u32].elem_type);
            g9_push_vmcnt(c, 'v', dst.reg, (uint16_t)(dst.reg + 3u));
            if (g9_is_idx64(k, in->b)) {
                g9_emit_vaddr64(c, in->a, in->b, eb);
                ir_sb_printf(sb, "  global_load_dwordx4 v[%u:%u], v[%u:%u], off\n",
                             dst.reg, (unsigned)(dst.reg + 3u), c->v_tmp0, c->v_tmp1);
            } else {
                uint16_t vi = g9_ensure_vgpr(c, in->b, c->v_tmp0);
                uint16_t voff = vi;
                if (eb == 2u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 1, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
                else if (eb == 4u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
                else if (eb == 8u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 3, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
                ir_sb_printf(sb, "  global_load_dwordx4 v[%u:%u], v%u, s[%u:%u]\n",
                             dst.reg, (unsigned)(dst.reg + 3u), voff, ploc.reg, (unsigned)(ploc.reg + 1u));
            }
            break;
        }

        case AMDOSS_IR_OP_STORE_GLOBAL_V4: {
            g9_wait_val(c, in->a, 1);
            g9_wait_val(c, in->b, 0);
            g9_wait_val(c, in->c, 0);
            struct g9_loc ploc = c->locs[in->a];
            struct g9_loc vloc = c->locs[in->c];
            uint32_t eb = ir_type_bytes(k->params[k->insts[in->a - 1u].imm_u32].elem_type);
            if (g9_is_idx64(k, in->b)) {
                g9_emit_vaddr64(c, in->a, in->b, eb);
                ir_sb_printf(sb, "  global_store_dwordx4 v[%u:%u], v[%u:%u], off\n",
                             c->v_tmp0, c->v_tmp1, vloc.reg, (unsigned)(vloc.reg + 3u));
            } else {
                uint16_t vi = g9_ensure_vgpr(c, in->b, c->v_tmp0);
                uint16_t voff = vi;
                if (eb == 2u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 1, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
                else if (eb == 4u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
                else if (eb == 8u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 3, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
                ir_sb_printf(sb, "  global_store_dwordx4 v%u, v[%u:%u], s[%u:%u]\n",
                             voff, vloc.reg, (unsigned)(vloc.reg + 3u), ploc.reg, (unsigned)(ploc.reg + 1u));
            }
            c->vmem_store_dirty = 1;
            break;
        }

        case AMDOSS_IR_OP_LOAD_SHARED: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            g9_wait_val(c, in->a, 0);
            g9_wait_v(c, 'v', dst.reg, dst.width);
            uint32_t eb = ir_type_bytes(sh->elem_type);
            uint16_t vi = g9_ensure_vgpr(c, in->a, c->v_tmp0);
            uint16_t voff = vi;
            if (eb == 2u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 1, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
            else if (eb == 4u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
            else if (eb == 8u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 3, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
            if (sh->byte_offset) {
                ir_sb_printf(sb, "  v_add_u32_e32 v%u, %u, v%u\n", c->v_tmp0, sh->byte_offset, voff);
                voff = c->v_tmp0;
            }
            const char *mn = "ds_read_b32";
            if (sh->elem_type == AMDOSS_IR_U8) mn = "ds_read_u8";
            else if (sh->elem_type == AMDOSS_IR_I8) mn = "ds_read_i8";
            else if (eb == 2u) mn = "ds_read_u16";
            else if (eb == 8u) mn = "ds_read_b64";
            if (dst.width == 2u)
                ir_sb_printf(sb, "  %s v[%u:%u], v%u\n", mn, dst.reg, (unsigned)(dst.reg + 1u), voff);
            else
                ir_sb_printf(sb, "  %s v%u, v%u\n", mn, dst.reg, voff);
            for (uint8_t r = 0; r < dst.width; ++r) c->lgkm_v_dirty[dst.reg + r] = 1;
            break;
        }

        case AMDOSS_IR_OP_STORE_SHARED: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            g9_wait_val(c, in->a, 0);
            g9_wait_val(c, in->b, 0);
            uint32_t eb = ir_type_bytes(sh->elem_type);
            uint16_t vi = g9_ensure_vgpr(c, in->a, c->v_tmp0);
            uint16_t voff = vi;
            if (eb == 2u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 1, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
            else if (eb == 4u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
            else if (eb == 8u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 3, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
            if (sh->byte_offset) {
                ir_sb_printf(sb, "  v_add_u32_e32 v%u, %u, v%u\n", c->v_tmp0, sh->byte_offset, voff);
                voff = c->v_tmp0;
            }
            const char *mn = "ds_write_b32";
            if (eb == 1u) mn = "ds_write_b8";
            else if (eb == 2u) mn = "ds_write_b16";
            else if (eb == 8u) mn = "ds_write_b64";
            if (eb == 8u) {
                struct g9_loc vl = c->locs[in->b];
                if (vl.bank == 's') {
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp2, vl.reg);
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp3, (unsigned)(vl.reg + 1u));
                    ir_sb_printf(sb, "  %s v%u, v[%u:%u]\n", mn, voff, c->v_tmp2, c->v_tmp3);
                } else {
                    ir_sb_printf(sb, "  %s v%u, v[%u:%u]\n", mn, voff, vl.reg, (unsigned)(vl.reg + 1u));
                }
            } else {
                uint16_t vv = g9_ensure_vgpr(c, in->b, c->v_tmp1);
                ir_sb_printf(sb, "  %s v%u, v%u\n", mn, voff, vv);
            }
            break;
        }

        case AMDOSS_IR_OP_LOAD_SHARED_V4: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            g9_wait_val(c, in->a, 0);
            g9_wait_v(c, 'v', dst.reg, 4);
            uint32_t eb = ir_type_bytes(sh->elem_type);
            uint16_t vi = g9_ensure_vgpr(c, in->a, c->v_tmp0);
            uint16_t voff = vi;
            if (eb == 2u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 1, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
            else if (eb == 4u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
            if (sh->byte_offset) {
                ir_sb_printf(sb, "  v_add_u32_e32 v%u, %u, v%u\n", c->v_tmp0, sh->byte_offset, voff);
                voff = c->v_tmp0;
            }
            ir_sb_printf(sb, "  ds_read_b128 v[%u:%u], v%u\n", dst.reg, (unsigned)(dst.reg + 3u), voff);
            for (uint8_t r = 0; r < 4u; ++r) c->lgkm_v_dirty[dst.reg + r] = 1;
            break;
        }

        case AMDOSS_IR_OP_STORE_SHARED_V4: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            g9_wait_val(c, in->a, 0);
            g9_wait_val(c, in->b, 0);
            struct g9_loc vl = c->locs[in->b];
            uint32_t eb = ir_type_bytes(sh->elem_type);
            uint16_t vi = g9_ensure_vgpr(c, in->a, c->v_tmp0);
            uint16_t voff = vi;
            if (eb == 2u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 1, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
            else if (eb == 4u) { ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp0, vi); voff = c->v_tmp0; }
            if (sh->byte_offset) {
                ir_sb_printf(sb, "  v_add_u32_e32 v%u, %u, v%u\n", c->v_tmp0, sh->byte_offset, voff);
                voff = c->v_tmp0;
            }
            ir_sb_printf(sb, "  ds_write_b128 v%u, v[%u:%u]\n", voff, vl.reg, (unsigned)(vl.reg + 3u));
            break;
        }

        case AMDOSS_IR_OP_VEC4_MAKE: {
            amdoss_ir_val vs[4] = { in->a, in->b, in->c, in->d };
            for (int r = 0; r < 4; ++r) g9_wait_val(c, vs[r], 0);
            g9_wait_v(c, 'v', dst.reg, 4);
            for (int r = 0; r < 4; ++r) {
                struct g9_loc l = c->locs[vs[r]];
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n", (unsigned)(dst.reg + r), l.bank, l.reg);
            }
            g9_clear_v(c, dst.reg, 4);
            break;
        }

        case AMDOSS_IR_OP_VEC4_EXTRACT: {
            g9_wait_val(c, in->a, 0);
            g9_wait_v(c, 'v', dst.reg, 1);
            struct g9_loc vl = c->locs[in->a];
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", dst.reg, (unsigned)(vl.reg + (in->imm_u32 & 3u)));
            g9_clear_v(c, dst.reg, 1);
            break;
        }

        case AMDOSS_IR_OP_ATOMIC_ADD_U32: {
            g9_wait_val(c, in->a, 1);
            g9_wait_val(c, in->b, 0);
            g9_wait_val(c, in->c, 0);
            struct g9_loc ploc = c->locs[in->a];
            uint16_t vi = g9_ensure_vgpr(c, in->b, c->v_tmp0);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp0, vi);
            uint16_t vv = g9_ensure_vgpr(c, in->c, c->v_tmp1);
            g9_push_vmcnt(c, 'v', dst.reg, dst.reg);
            ir_sb_printf(sb, "  global_atomic_add v%u, v%u, v%u, s[%u:%u] sc0\n",
                         dst.reg, c->v_tmp0, vv, ploc.reg, (unsigned)(ploc.reg + 1u));
            c->vmem_store_dirty = 1;
            break;
        }

        case AMDOSS_IR_OP_BARRIER:
            g9_flush_all(c, 1);
            ir_sb_append(sb, "  s_barrier\n");
            break;

        case AMDOSS_IR_OP_WAVE_SHUFFLE: {
            g9_wait_val(c, in->a, 0);
            g9_wait_val(c, in->b, 0);
            g9_wait_v(c, 'v', dst.reg, 1);
            uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
            uint16_t vl = g9_ensure_vgpr(c, in->b, c->v_tmp1);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp2, vl);
            ir_sb_printf(sb, "  ds_bpermute_b32 v%u, v%u, v%u\n", dst.reg, c->v_tmp2, va);
            c->lgkm_v_dirty[dst.reg] = 1;
            break;
        }

        case AMDOSS_IR_OP_WAVE_REDUCE_SUM:
        case AMDOSS_IR_OP_WAVE_REDUCE_MAX: {
            /* Safe partial-EXEC 6-stage wave64 butterfly reduction via ds_bpermute_b32. */
            g9_wait_val(c, in->a, 0);
            g9_wait_v(c, 'v', dst.reg, 1);
            uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
            uint32_t ident = (in->op == AMDOSS_IR_OP_WAVE_REDUCE_MAX) ? 0xff800000u : 0u;
            const char *op_mn = (in->op == AMDOSS_IR_OP_WAVE_REDUCE_MAX) ? "v_max_f32_e32" : "v_add_f32_e32";
            ir_sb_printf(sb, "  s_mov_b64 s[%u:%u], exec\n", c->s_tmp0, (unsigned)(c->s_tmp0 + 1u));
            ir_sb_append(sb, "  s_mov_b64 exec, -1\n");
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0x%x\n", c->v_tmp3, ident);
            ir_sb_printf(sb, "  v_cndmask_b32_e64 v%u, v%u, v%u, s[%u:%u]\n",
                         dst.reg, c->v_tmp3, va, c->s_tmp0, (unsigned)(c->s_tmp0 + 1u));
            g9_emit_wave_lane(c, c->v_tmp1);
            static const uint32_t masks[6] = { 1u, 2u, 4u, 8u, 16u, 32u };
            for (int s = 0; s < 6; ++s) {
                ir_sb_printf(sb, "  v_xor_b32_e32 v%u, %u, v%u\n", c->v_tmp2, masks[s], c->v_tmp1);
                ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp2, c->v_tmp2);
                ir_sb_printf(sb, "  ds_bpermute_b32 v%u, v%u, v%u\n", c->v_tmp3, c->v_tmp2, dst.reg);
                ir_sb_append(sb, "  s_waitcnt lgkmcnt(0)\n");
                ir_sb_printf(sb, "  %s v%u, v%u, v%u\n", op_mn, dst.reg, dst.reg, c->v_tmp3);
            }
            ir_sb_printf(sb, "  s_mov_b64 exec, s[%u:%u]\n", c->s_tmp0, (unsigned)(c->s_tmp0 + 1u));
            memset(c->lgkm_v_dirty, 0, sizeof(c->lgkm_v_dirty));
            memset(c->lgkm_s_dirty, 0, sizeof(c->lgkm_s_dirty));
            g9_clear_v(c, dst.reg, 1);
            break;
        }

        case AMDOSS_IR_OP_DOT2_F32_F16:
        case AMDOSS_IR_OP_DOT2_F32_BF16:
        case AMDOSS_IR_OP_DOT4_I32_I8:
        case AMDOSS_IR_OP_DOT4_U32_U8: {
            g9_wait_val(c, in->a, 0);
            g9_wait_val(c, in->b, 0);
            g9_wait_val(c, in->c, 0);
            g9_wait_v(c, 'v', dst.reg, 1);
            uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
            uint16_t vb = g9_ensure_vgpr(c, in->b, c->v_tmp1);
            uint16_t vc = g9_ensure_vgpr(c, in->c, c->v_tmp2);
            if (in->op == AMDOSS_IR_OP_DOT2_F32_F16) {
                ir_sb_printf(sb, "  v_dot2_f32_f16 v%u, v%u, v%u, v%u\n", dst.reg, va, vb, vc);
                ir_sb_append(sb, "  s_nop 2\n");
            } else if (in->op == AMDOSS_IR_OP_DOT2_F32_BF16) {
                /* Lower packed bf16x2 dot2 on CDNA3 (which lacks v_dot2_f32_bf16). */
                ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 16, v%u\n", c->v_tmp2, va);
                ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 16, v%u\n", c->v_tmp3, vb);
                ir_sb_printf(sb, "  v_fma_f32 v%u, v%u, v%u, v%u\n", dst.reg, c->v_tmp2, c->v_tmp3, vc);
                ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0xffff0000, v%u\n", c->v_tmp2, va);
                ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0xffff0000, v%u\n", c->v_tmp3, vb);
                ir_sb_printf(sb, "  v_fma_f32 v%u, v%u, v%u, v%u\n", dst.reg, c->v_tmp2, c->v_tmp3, dst.reg);
            } else if (in->op == AMDOSS_IR_OP_DOT4_I32_I8) {
                ir_sb_printf(sb, "  v_dot4_i32_i8 v%u, v%u, v%u, v%u\n", dst.reg, va, vb, vc);
                ir_sb_append(sb, "  s_nop 2\n");
            } else {
                ir_sb_printf(sb, "  v_dot4_u32_u8 v%u, v%u, v%u, v%u\n", dst.reg, va, vb, vc);
                ir_sb_append(sb, "  s_nop 2\n");
            }
            g9_clear_v(c, dst.reg, 1);
            break;
        }

        /* ---- CDNA3 Wave64 Matrix Core MFMA (AccVGPR accumulators!) ---- */
        case AMDOSS_IR_OP_FRAG_ZERO_F32X8:
            for (uint8_t r = 0; r < 4u; ++r)
                ir_sb_printf(sb, "  v_accvgpr_write_b32 a%u, 0\n", (unsigned)(dst.reg + r));
            break;

        case AMDOSS_IR_OP_FRAG_SPLAT_F16X16: {
            g9_wait_val(c, in->a, 0);
            g9_wait_v(c, 'v', dst.reg, 2);
            uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
            ir_sb_printf(sb, "  v_cvt_pkrtz_f16_f32 v%u, v%u, v%u\n", c->v_tmp1, va, va);
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", dst.reg, c->v_tmp1);
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", (unsigned)(dst.reg + 1u), c->v_tmp1);
            g9_clear_v(c, dst.reg, 2);
            break;
        }

        case AMDOSS_IR_OP_FRAG_SPLAT_BF16X16: {
            g9_wait_val(c, in->a, 0);
            g9_wait_v(c, 'v', dst.reg, 2);
            uint16_t va = g9_ensure_vgpr(c, in->a, c->v_tmp0);
            ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 16, v%u\n", c->v_tmp1, va);
            ir_sb_printf(sb, "  v_and_b32_e32 v%u, 1, v%u\n", c->v_tmp1, c->v_tmp1);
            ir_sb_printf(sb, "  v_add_u32_e32 v%u, 0x7fff, v%u\n", c->v_tmp1, c->v_tmp1);
            ir_sb_printf(sb, "  v_add_u32_e32 v%u, v%u, v%u\n", c->v_tmp1, va, c->v_tmp1);
            ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0xffff0000, v%u\n", c->v_tmp2, c->v_tmp1);
            ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 16, v%u\n", c->v_tmp1, c->v_tmp1);
            ir_sb_printf(sb, "  v_or_b32_e32 v%u, v%u, v%u\n", c->v_tmp1, c->v_tmp1, c->v_tmp2);
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", dst.reg, c->v_tmp1);
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", (unsigned)(dst.reg + 1u), c->v_tmp1);
            g9_clear_v(c, dst.reg, 2);
            break;
        }

        case AMDOSS_IR_OP_FRAG_LOAD_F16X16: {
            /* CDNA3 wave64 MFMA 16x16x16 A/B layout:
             *   row = lane & 15, k_group = (lane >> 4) & 3 (4 contiguous f16/bf16 = 8 bytes!). */
            g9_wait_val(c, in->a, 1);
            g9_wait_val(c, in->b, 0);
            g9_wait_val(c, in->c, 0);
            struct g9_loc ploc = c->locs[in->a];
            uint16_t vbase = g9_ensure_vgpr(c, in->b, c->v_tmp0);
            uint16_t vstride = g9_ensure_vgpr(c, in->c, c->v_tmp1);
            g9_emit_wave_lane(c, c->v_tmp2);
            ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 4, v%u\n", c->v_tmp3, c->v_tmp2);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp3, c->v_tmp3);
            ir_sb_printf(sb, "  v_and_b32_e32 v%u, 15, v%u\n", c->v_tmp2, c->v_tmp2);
            ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n", c->v_tmp2, c->v_tmp2, vstride);
            ir_sb_printf(sb, "  v_add_u32_e32 v%u, v%u, v%u\n", c->v_tmp2, c->v_tmp2, c->v_tmp3);
            ir_sb_printf(sb, "  v_add_u32_e32 v%u, v%u, v%u\n", c->v_tmp0, vbase, c->v_tmp2);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 1, v%u\n", c->v_tmp0, c->v_tmp0);
            g9_push_vmcnt(c, 'v', dst.reg, (uint16_t)(dst.reg + 1u));
            ir_sb_printf(sb, "  global_load_dwordx2 v[%u:%u], v%u, s[%u:%u]\n",
                         dst.reg, (unsigned)(dst.reg + 1u), c->v_tmp0,
                         ploc.reg, (unsigned)(ploc.reg + 1u));
            break;
        }

        case AMDOSS_IR_OP_FRAG_LOAD_SHARED_F16X16: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            g9_wait_val(c, in->a, 0);
            g9_wait_val(c, in->b, 0);
            g9_wait_v(c, 'v', dst.reg, 2);
            uint16_t vbase = g9_ensure_vgpr(c, in->a, c->v_tmp0);
            uint16_t vstride = g9_ensure_vgpr(c, in->b, c->v_tmp1);
            g9_emit_wave_lane(c, c->v_tmp2);
            ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 4, v%u\n", c->v_tmp3, c->v_tmp2);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp3, c->v_tmp3);
            ir_sb_printf(sb, "  v_and_b32_e32 v%u, 15, v%u\n", c->v_tmp2, c->v_tmp2);
            ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n", c->v_tmp2, c->v_tmp2, vstride);
            ir_sb_printf(sb, "  v_add_u32_e32 v%u, v%u, v%u\n", c->v_tmp2, c->v_tmp2, c->v_tmp3);
            ir_sb_printf(sb, "  v_add_u32_e32 v%u, v%u, v%u\n", c->v_tmp0, vbase, c->v_tmp2);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 1, v%u\n", c->v_tmp0, c->v_tmp0);
            if (sh->byte_offset)
                ir_sb_printf(sb, "  v_add_u32_e32 v%u, %u, v%u\n", c->v_tmp0, sh->byte_offset, c->v_tmp0);
            ir_sb_printf(sb, "  ds_read_b64 v[%u:%u], v%u\n",
                         dst.reg, (unsigned)(dst.reg + 1u), c->v_tmp0);
            c->lgkm_v_dirty[dst.reg] = 1;
            c->lgkm_v_dirty[dst.reg + 1u] = 1;
            break;
        }

        case AMDOSS_IR_OP_FRAG_STORE_F32X8: {
            /* CDNA3 wave64 MFMA 16x16x16 C/D layout:
             *   col = lane & 15, row(r) = ((lane >> 4) * 4) + r for r = 0..3.
             * Direct AccVGPR global stores (global_store_dword v_off, aN, s[p:p+1])! */
            g9_wait_val(c, in->a, 1);
            g9_wait_val(c, in->b, 0);
            g9_wait_val(c, in->c, 0);
            g9_wait_val(c, in->d, 0);
            struct g9_loc ploc = c->locs[in->a];
            struct g9_loc floc = c->locs[in->d];
            uint16_t vbase = g9_ensure_vgpr(c, in->b, c->v_tmp0);
            uint16_t vstride = g9_ensure_vgpr(c, in->c, c->v_tmp1);
            g9_emit_wave_lane(c, c->v_tmp2);
            ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 4, v%u\n", c->v_tmp3, c->v_tmp2);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp3, c->v_tmp3);
            ir_sb_printf(sb, "  v_and_b32_e32 v%u, 15, v%u\n", c->v_tmp2, c->v_tmp2);
            ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n", c->v_tmp3, c->v_tmp3, vstride);
            ir_sb_printf(sb, "  v_add_u32_e32 v%u, v%u, v%u\n", c->v_tmp2, c->v_tmp2, c->v_tmp3);
            ir_sb_printf(sb, "  v_add_u32_e32 v%u, v%u, v%u\n", c->v_tmp0, vbase, c->v_tmp2);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp0, c->v_tmp0);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp1, vstride);
            for (uint8_t r = 0; r < 4u; ++r) {
                ir_sb_printf(sb, "  global_store_dword v%u, a%u, s[%u:%u]\n",
                             c->v_tmp0, (unsigned)(floc.reg + r),
                             ploc.reg, (unsigned)(ploc.reg + 1u));
                if (r < 3u)
                    ir_sb_printf(sb, "  v_add_u32_e32 v%u, v%u, v%u\n", c->v_tmp0, c->v_tmp0, c->v_tmp1);
            }
            c->vmem_store_dirty = 1;
            break;
        }

        case AMDOSS_IR_OP_FRAG_EXTRACT_F32: {
            g9_wait_val(c, in->a, 0);
            g9_wait_v(c, 'v', dst.reg, 1);
            struct g9_loc floc = c->locs[in->a];
            ir_sb_printf(sb, "  v_accvgpr_read_b32 v%u, a%u\n",
                         dst.reg, (unsigned)(floc.reg + (in->imm_u32 & 3u)));
            g9_clear_v(c, dst.reg, 1);
            break;
        }

        case AMDOSS_IR_OP_WMMA_F32_16X16X16:
        case AMDOSS_IR_OP_WMMA_F32_16X16X16_BF16: {
            /* CDNA3 Matrix Core MFMA:
             *   v_mfma_f32_16x16x16_f16     a[dst:dst+3], v[a:a+1], v[b:b+1], a[c:c+3]
             *   v_mfma_f32_16x16x16bf16_1k  a[dst:dst+3], v[a:a+1], v[b:b+1], a[c:c+3]
             * Followed by s_nop 7 to satisfy CDNA3 MFMA -> AccVGPR read/store wait states. */
            g9_wait_val(c, in->a, 0);
            g9_wait_val(c, in->b, 0);
            g9_wait_val(c, in->c, 0);
            struct g9_loc la = c->locs[in->a];
            struct g9_loc lb = c->locs[in->b];
            struct g9_loc lc = c->locs[in->c];
            const char *mn = (in->op == AMDOSS_IR_OP_WMMA_F32_16X16X16_BF16)
                                 ? "v_mfma_f32_16x16x16bf16_1k"
                                 : "v_mfma_f32_16x16x16_f16";
            ir_sb_printf(sb, "  %s a[%u:%u], v[%u:%u], v[%u:%u], a[%u:%u]\n", mn,
                         dst.reg, (unsigned)(dst.reg + 3u),
                         la.reg, (unsigned)(la.reg + 1u),
                         lb.reg, (unsigned)(lb.reg + 1u),
                         lc.reg, (unsigned)(lc.reg + 3u));
            ir_sb_append(sb, "  s_nop 7\n");
            break;
        }

        case AMDOSS_IR_OP_SLOT_ALLOC:
            if (in->a) {
                g9_wait_val(c, in->a, 0);
                struct g9_loc sl = c->locs[in->a];
                if (dst.bank == 'a') {
                    for (uint8_t r = 0; r < dst.width; ++r)
                        ir_sb_printf(sb, "  v_accvgpr_mov_b32 a%u, a%u\n",
                                     (unsigned)(dst.reg + r), (unsigned)(sl.reg + r));
                } else if (dst.bank == 's') {
                    for (uint8_t r = 0; r < dst.width; ++r)
                        ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n",
                                     (unsigned)(dst.reg + r), (unsigned)(sl.reg + r));
                    g9_clear_s(c, dst.reg, dst.width);
                } else {
                    g9_wait_v(c, 'v', dst.reg, dst.width);
                    for (uint8_t r = 0; r < dst.width; ++r)
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n",
                                     (unsigned)(dst.reg + r), sl.bank, (unsigned)(sl.reg + r));
                    g9_clear_v(c, dst.reg, dst.width);
                }
            }
            break;

        case AMDOSS_IR_OP_SLOT_LOAD: {
            g9_wait_val(c, in->a, 0);
            struct g9_loc sl = c->locs[in->a];
            if (dst.bank == 'a') {
                for (uint8_t r = 0; r < dst.width; ++r)
                    ir_sb_printf(sb, "  v_accvgpr_mov_b32 a%u, a%u\n",
                                 (unsigned)(dst.reg + r), (unsigned)(sl.reg + r));
            } else if (dst.bank == 's') {
                for (uint8_t r = 0; r < dst.width; ++r)
                    ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n",
                                 (unsigned)(dst.reg + r), (unsigned)(sl.reg + r));
                g9_clear_s(c, dst.reg, dst.width);
            } else {
                g9_wait_v(c, 'v', dst.reg, dst.width);
                for (uint8_t r = 0; r < dst.width; ++r)
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n",
                                 (unsigned)(dst.reg + r), sl.bank, (unsigned)(sl.reg + r));
                g9_clear_v(c, dst.reg, dst.width);
            }
            break;
        }

        case AMDOSS_IR_OP_SLOT_STORE: {
            g9_wait_val(c, in->b, 0);
            struct g9_loc sl = c->locs[in->a];
            struct g9_loc vl = c->locs[in->b];
            if (sl.bank == 'a') {
                if (sl.reg != vl.reg) {
                    for (uint8_t r = 0; r < sl.width; ++r)
                        ir_sb_printf(sb, "  v_accvgpr_mov_b32 a%u, a%u\n",
                                     (unsigned)(sl.reg + r), (unsigned)(vl.reg + r));
                }
            } else if (sl.bank == 's') {
                if (sl.reg != vl.reg) {
                    for (uint8_t r = 0; r < sl.width; ++r)
                        ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n",
                                     (unsigned)(sl.reg + r), (unsigned)(vl.reg + r));
                }
                g9_clear_s(c, sl.reg, sl.width);
            } else {
                g9_wait_v(c, 'v', sl.reg, sl.width);
                if (sl.bank != vl.bank || sl.reg != vl.reg) {
                    for (uint8_t r = 0; r < sl.width; ++r)
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n",
                                     (unsigned)(sl.reg + r), vl.bank, (unsigned)(vl.reg + r));
                }
                g9_clear_v(c, sl.reg, sl.width);
            }
            break;
        }

        /* ---- Structured Wave64 Control Flow (64-bit exec) ---- */
        case AMDOSS_IR_OP_IF_BEGIN: {
            g9_flush_all(c, 0);
            g9_wait_val(c, in->a, 0);
            struct g9_cf *f = &c->cf[c->cf_sp++];
            memset(f, 0, sizeof(*f));
            f->is_loop = 0;
            f->divergent = (in->scope == AMDOSS_IR_LANE);
            f->label_id = c->next_label++;
            struct g9_loc cl = c->locs[in->a];
            if (!f->divergent) {
                ir_sb_printf(sb, "  s_cmp_eq_u32 s%u, 0\n", cl.reg);
                ir_sb_printf(sb, "  s_cbranch_scc1 .Lelse_%u\n", f->label_id);
            } else {
                f->s_save = g9_alloc_cf_pair(c);
                f->s_then = g9_alloc_cf_pair(c);
                ir_sb_printf(sb, "  s_and_saveexec_b64 s[%u:%u], s[%u:%u]\n",
                             f->s_save, (unsigned)(f->s_save + 1u), cl.reg, (unsigned)(cl.reg + 1u));
                ir_sb_printf(sb, "  s_mov_b64 s[%u:%u], exec\n", f->s_then, (unsigned)(f->s_then + 1u));
                ir_sb_printf(sb, "  s_cbranch_execz .Lelse_%u\n", f->label_id);
            }
            break;
        }

        case AMDOSS_IR_OP_IF_ELSE: {
            struct g9_cf *f = &c->cf[c->cf_sp - 1u];
            f->has_else = 1;
            g9_flush_all(c, 0);
            if (!f->divergent) {
                ir_sb_printf(sb, "  s_branch .Lendif_%u\n", f->label_id);
                ir_sb_printf(sb, ".Lelse_%u:\n", f->label_id);
            } else {
                ir_sb_printf(sb, ".Lelse_%u:\n", f->label_id);
                ir_sb_printf(sb, "  s_andn2_b64 exec, s[%u:%u], s[%u:%u]\n",
                             f->s_save, (unsigned)(f->s_save + 1u),
                             f->s_then, (unsigned)(f->s_then + 1u));
                ir_sb_printf(sb, "  s_cbranch_execz .Lendif_%u\n", f->label_id);
            }
            break;
        }

        case AMDOSS_IR_OP_IF_END: {
            struct g9_cf *f = &c->cf[--c->cf_sp];
            g9_flush_all(c, 0);
            if (!f->has_else) ir_sb_printf(sb, ".Lelse_%u:\n", f->label_id);
            ir_sb_printf(sb, ".Lendif_%u:\n", f->label_id);
            if (f->divergent) {
                int li = g9_find_loop(c);
                if (li >= 0) {
                    ir_sb_printf(sb, "  s_or_b64 s[%u:%u], s[%u:%u], s[%u:%u]\n",
                                 c->s_tmp0, (unsigned)(c->s_tmp0 + 1u),
                                 c->cf[li].s_brk, (unsigned)(c->cf[li].s_brk + 1u),
                                 c->cf[li].s_cont, (unsigned)(c->cf[li].s_cont + 1u));
                    ir_sb_printf(sb, "  s_andn2_b64 exec, s[%u:%u], s[%u:%u]\n",
                                 f->s_save, (unsigned)(f->s_save + 1u),
                                 c->s_tmp0, (unsigned)(c->s_tmp0 + 1u));
                } else {
                    ir_sb_printf(sb, "  s_mov_b64 exec, s[%u:%u]\n", f->s_save, (unsigned)(f->s_save + 1u));
                }
                c->next_free_sgpr = (uint16_t)(c->next_free_sgpr - 4u);
            }
            break;
        }

        case AMDOSS_IR_OP_LOOP_BEGIN: {
            g9_flush_all(c, 0);
            struct g9_cf *f = &c->cf[c->cf_sp++];
            memset(f, 0, sizeof(*f));
            f->is_loop = 1;
            f->label_id = c->next_label++;
            f->s_save = g9_alloc_cf_pair(c);
            f->s_brk = g9_alloc_cf_pair(c);
            f->s_cont = g9_alloc_cf_pair(c);
            ir_sb_printf(sb, "  s_mov_b64 s[%u:%u], exec\n", f->s_save, (unsigned)(f->s_save + 1u));
            ir_sb_printf(sb, "  s_mov_b64 s[%u:%u], 0\n", f->s_brk, (unsigned)(f->s_brk + 1u));
            ir_sb_printf(sb, ".Lloop_%u:\n", f->label_id);
            ir_sb_printf(sb, "  s_mov_b64 s[%u:%u], 0\n", f->s_cont, (unsigned)(f->s_cont + 1u));
            ir_sb_printf(sb, "  s_andn2_b64 exec, s[%u:%u], s[%u:%u]\n",
                         f->s_save, (unsigned)(f->s_save + 1u),
                         f->s_brk, (unsigned)(f->s_brk + 1u));
            ir_sb_printf(sb, "  s_cbranch_execz .Lloop_end_%u\n", f->label_id);
            break;
        }

        case AMDOSS_IR_OP_LOOP_COND: {
            g9_wait_val(c, in->a, 0);
            int li = g9_find_loop(c);
            struct g9_cf *lf = &c->cf[li];
            struct g9_loc cl = c->locs[in->a];
            if (in->scope == AMDOSS_IR_UNIFORM) {
                ir_sb_printf(sb, "  s_cmp_eq_u32 s%u, 0\n", cl.reg);
                ir_sb_printf(sb, "  s_cbranch_scc1 .Lloop_end_%u\n", lf->label_id);
            } else {
                lf->divergent = 1;
                ir_sb_printf(sb, "  s_andn2_b64 s[%u:%u], exec, s[%u:%u]\n",
                             c->s_tmp0, (unsigned)(c->s_tmp0 + 1u), cl.reg, (unsigned)(cl.reg + 1u));
                ir_sb_printf(sb, "  s_or_b64 s[%u:%u], s[%u:%u], s[%u:%u]\n",
                             lf->s_brk, (unsigned)(lf->s_brk + 1u),
                             lf->s_brk, (unsigned)(lf->s_brk + 1u),
                             c->s_tmp0, (unsigned)(c->s_tmp0 + 1u));
                ir_sb_printf(sb, "  s_and_b64 exec, exec, s[%u:%u]\n", cl.reg, (unsigned)(cl.reg + 1u));
                ir_sb_printf(sb, "  s_cbranch_execz .Lloop_end_%u\n", lf->label_id);
            }
            break;
        }

        case AMDOSS_IR_OP_LOOP_BREAK: {
            int li = g9_find_loop(c);
            struct g9_cf *lf = &c->cf[li];
            ir_sb_printf(sb, "  s_or_b64 s[%u:%u], s[%u:%u], exec\n",
                         lf->s_brk, (unsigned)(lf->s_brk + 1u), lf->s_brk, (unsigned)(lf->s_brk + 1u));
            ir_sb_append(sb, "  s_mov_b64 exec, 0\n");
            break;
        }

        case AMDOSS_IR_OP_LOOP_CONTINUE: {
            int li = g9_find_loop(c);
            struct g9_cf *lf = &c->cf[li];
            ir_sb_printf(sb, "  s_or_b64 s[%u:%u], s[%u:%u], exec\n",
                         lf->s_cont, (unsigned)(lf->s_cont + 1u), lf->s_cont, (unsigned)(lf->s_cont + 1u));
            ir_sb_append(sb, "  s_mov_b64 exec, 0\n");
            break;
        }

        case AMDOSS_IR_OP_LOOP_STEP: {
            g9_flush_all(c, 0);
            int li = g9_find_loop(c);
            struct g9_cf *lf = &c->cf[li];
            ir_sb_printf(sb, "  s_or_b64 exec, exec, s[%u:%u]\n", lf->s_cont, (unsigned)(lf->s_cont + 1u));
            ir_sb_printf(sb, "  s_mov_b64 s[%u:%u], 0\n", lf->s_cont, (unsigned)(lf->s_cont + 1u));
            break;
        }

        case AMDOSS_IR_OP_LOOP_END: {
            g9_flush_all(c, 0);
            struct g9_cf *f = &c->cf[--c->cf_sp];
            ir_sb_printf(sb, "  s_branch .Lloop_%u\n", f->label_id);
            ir_sb_printf(sb, ".Lloop_end_%u:\n", f->label_id);
            ir_sb_printf(sb, "  s_mov_b64 exec, s[%u:%u]\n", f->s_save, (unsigned)(f->s_save + 1u));
            c->next_free_sgpr = (uint16_t)(c->next_free_sgpr - 6u);
            break;
        }

        default:
            break;
        }
    }

    g9_flush_all(c, 1);
    ir_sb_append(sb, "  s_endpgm\n");
}

int amdoss_ir_emit_gfx9_asm(const amdoss_ir_module *mod, const char *target,
                            char **out_asm, struct amdoss_ir_diag *diag) {
    if (!mod || !out_asm) return -EINVAL;
    *out_asm = NULL;
    if (!target || !target[0]) target = "gfx942";
    int mach = amdoss_co_target_mach(target);
    if (mach < 0 || strncmp(target, "gfx9", 4) != 0) {
        ir_diag_set(diag, 0, 0, "unsupported GFX9 target '%s'", target);
        return -ENOTSUP;
    }
    int rc = amdoss_ir_verify(mod, diag);
    if (rc) return rc;

    struct ir_strbuf full;
    ir_sb_init(&full);
    ir_sb_printf(&full, "; Generated by libamdoss_ir (cleanroom GFX942 CDNA3 wave64 backend)\n.target %s\n\n",
                 target);

    for (uint32_t ki = 0; ki < mod->kernel_count; ++ki) {
        const amdoss_ir_kernel *k = mod->kernels[ki];
        struct ir_strbuf body;
        ir_sb_init(&body);

        struct g9_ctx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.k = k;
        ctx.sb = &body;
        ctx.n = k->inst_count;
        ctx.packed_wid = (strcmp(target, "gfx942") == 0 || strcmp(target, "gfx950") == 0);
        ctx.locs = calloc((size_t)k->inst_count + 1u, sizeof(*ctx.locs));
        if (!ctx.locs) {
            ir_sb_free(&body); ir_sb_free(&full);
            return -ENOMEM;
        }

        rc = g9_allocate_regs(&ctx, diag);
        if (rc) {
            free(ctx.locs); ir_sb_free(&body); ir_sb_free(&full);
            return rc;
        }

        g9_emit_body(&ctx);
        if (ctx.error != 0) {
            ir_diag_set(diag, 0, 0, "GFX942 SGPR register budget exceeded (max 102)");
            free(ctx.locs); ir_sb_free(&body); ir_sb_free(&full);
            return ctx.error;
        }
        char *body_str = ir_sb_take(&body);
        free(ctx.locs);
        if (!body_str) { ir_sb_free(&full); return -ENOMEM; }

        uint32_t vgprs = ctx.max_vgpr_used ? ctx.max_vgpr_used : 4u;
        uint32_t agprs = ctx.max_agpr_used;
        uint32_t sgprs = ctx.max_sgpr_used + 4u;
        if (sgprs < 8u) sgprs = 8u;
        if (sgprs > 102u) sgprs = 102u;

        ir_sb_printf(&full, ".kernel %s\n", k->name);
        ir_sb_append(&full, "  .wave64\n");
        if (ctx.use_wg_x || ctx.use_wg_y || ctx.use_wg_z) {
            ir_sb_append(&full, "  .workgroup_id");
            if (ctx.use_wg_x) ir_sb_append(&full, " x");
            if (ctx.use_wg_y) ir_sb_append(&full, " y");
            if (ctx.use_wg_z) ir_sb_append(&full, " z");
            ir_sb_append(&full, "\n");
        }
        if (ctx.workitem_id_dims > 0u)
            ir_sb_printf(&full, "  .workitem_id_dims %u\n", ctx.workitem_id_dims);
        ir_sb_printf(&full, "  .vgprs %u\n", vgprs);
        if (agprs > 0u) ir_sb_printf(&full, "  .accvgprs %u\n", agprs);
        ir_sb_printf(&full, "  .sgprs %u\n", sgprs);
        if (k->lds_bytes > 0u) ir_sb_printf(&full, "  .lds %u\n", k->lds_bytes);
        ir_sb_printf(&full, "  .kernarg_size %u\n", k->kernarg_size);
        ir_sb_printf(&full, "  .max_workgroup_size %u\n", k->wg_x * k->wg_y * k->wg_z);

        for (uint32_t pi = 0; pi < k->param_count; ++pi) {
            const struct ir_param *p = &k->params[pi];
            if (p->type == AMDOSS_IR_PTR_GLOBAL)
                ir_sb_printf(&full, "  .arg global_buffer %u %u%s\n",
                             p->offset, p->size, p->is_const ? " const" : "");
            else
                ir_sb_printf(&full, "  .arg by_value %u %u\n", p->offset, p->size);
        }
        ir_sb_append(&full, "\n");
        ir_sb_append(&full, body_str);
        ir_sb_append(&full, ".end_kernel\n\n");
        free(body_str);
    }

    char *asm_text = ir_sb_take(&full);
    if (!asm_text) return -ENOMEM;

    /* Self-verify emitted CDNA3 assembly with static hazard checker. */
    struct amdoss_gfx9_hazard hz[4];
    size_t hz_count = 0u;
    rc = amdoss_gfx9_check_hazards(asm_text, hz, 4u, &hz_count);
    if (rc) { free(asm_text); return rc; }
    if (hz_count > 0u) {
        ir_diag_set(diag, hz[0].line, 0, "GFX942 hazard check failed (%zu): %s",
                    hz_count, hz[0].message);
        free(asm_text);
        return -EIO;
    }

    *out_asm = asm_text;
    return 0;
}

int amdoss_ir_compile_gfx9(const amdoss_ir_module *mod, const char *target,
                           unsigned char **out_co, size_t *out_co_size,
                           char **out_asm, struct amdoss_ir_diag *diag) {
    if (!mod || !out_co || !out_co_size) return -EINVAL;
    *out_co = NULL;
    *out_co_size = 0u;
    if (out_asm) *out_asm = NULL;

    char *asm_text = NULL;
    int rc = amdoss_ir_emit_gfx9_asm(mod, target, &asm_text, diag);
    if (rc) return rc;

    struct amdoss_co_diag co_diag;
    memset(&co_diag, 0, sizeof(co_diag));
    rc = amdoss_co_assemble_source(asm_text, out_co, out_co_size, &co_diag);
    if (rc) {
        ir_diag_set(diag, co_diag.line, 0, "GFX942 assemble failed: %s (%s)",
                    co_diag.message, co_diag.text);
        free(asm_text);
        return rc;
    }

    if (out_asm) *out_asm = asm_text;
    else free(asm_text);
    return 0;
}
