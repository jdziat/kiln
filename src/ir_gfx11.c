/* SPDX-License-Identifier: MIT */
/* GFX11 GPU backend for libkiln_ir:
 * - Structured EXEC-mask lowering with per-loop break_mask & cont_mask SGPRs
 * - Separate SGPR + VGPR linear-scan register allocators with 1/2/4/8-reg tuples
 * - Dataflow s_waitcnt (vmcnt/lgkmcnt), s_waitcnt_vscnt, and s_waitcnt_depctr
 * - Safe partial-EXEC wave reductions via ds_bpermute_b32
 * - Bitwise RNE bf16 <-> f32 and wave32 v_wmma_f32_16x16x16_f16
 * - Direct verification via kiln_gfx11_check_hazards() + kiln_co_assemble_source() */
#include "ir_internal.h"
#include "kiln/codeobj.h"

#include <errno.h>

enum {
    GFX11_MAX_VGPR = 256,
    GFX11_MAX_SGPR = 96
};

/* Allocated physical location of an SSA value or SLOT. */
struct reg_loc {
    char bank;       /* 'v' or 's' or 'c' (bool in s mask / scc) or 0 */
    uint16_t reg;    /* starting register index */
    uint8_t width;   /* 1, 2, 4, or 8 */
};

struct vmcnt_slot {
    uint16_t lo;
    uint16_t hi;
};

struct gfx11_cf {
    int is_loop;
    int divergent;
    int has_else;
    uint32_t label_id;
    uint16_t s_save;  /* saved exec_lo (for divergent if or loop) */
    uint16_t s_then;  /* active then-lanes (for divergent if) */
    uint16_t s_brk;   /* per-loop break mask */
    uint16_t s_cont;  /* per-loop continue mask */
};

struct gfx11_emit_ctx {
    const kiln_ir_kernel *k;
    struct ir_strbuf *sb;
    struct reg_loc *locs;
    uint32_t n;
    int is_gfx12;

    /* Reserved registers */
    uint16_t s_wg_x, s_wg_y, s_wg_z;
    int use_wg_x, use_wg_y, use_wg_z;
    uint32_t workitem_id_dims;
    uint16_t s_tmp0, s_tmp1;
    uint16_t v_lane_x, v_lane_y, v_lane_z;
    uint16_t v_tmp0, v_tmp1, v_tmp2, v_tmp3;

    uint16_t next_free_sgpr; /* for dynamic CF masks */
    uint16_t max_vgpr_used;
    uint16_t max_sgpr_used;

    /* Dataflow waitcnt (FIFO vmcnt scoreboard) & depctr trackers */
    struct vmcnt_slot vmcnt_q[64];
    uint32_t vmcnt_q_len;
    uint8_t lgkm_v_dirty[GFX11_MAX_VGPR];
    uint8_t lgkm_s_dirty[GFX11_MAX_SGPR];
    uint8_t valu_s_dirty[GFX11_MAX_SGPR];
    int vscnt_dirty;

    /* Control-flow stack */
    struct gfx11_cf cf[IR_MAX_CF_DEPTH];
    uint32_t cf_sp;
    uint32_t next_label;
    int error;
};

static uint8_t reg_width_for_type(enum kiln_ir_type t, int is_gfx12) {
    if (t == KILN_IR_PTR_GLOBAL || t == KILN_IR_I64 || t == KILN_IR_U64) return 2u;
    if (t == KILN_IR_F32X4 || t == KILN_IR_U32X4) return 4u;
    if (t == KILN_IR_F16X16) return is_gfx12 ? 4u : 8u;
    if (t == KILN_IR_F32X8 || t == KILN_IR_I32X8) return 8u;
    return 1u;
}

static void mark_vgpr(struct gfx11_emit_ctx *c, uint16_t base, uint8_t width) {
    if ((uint32_t)base + width > c->max_vgpr_used) c->max_vgpr_used = (uint16_t)(base + width);
}

static void mark_sgpr(struct gfx11_emit_ctx *c, uint16_t base, uint8_t width) {
    if ((uint32_t)base + width > c->max_sgpr_used) c->max_sgpr_used = (uint16_t)(base + width);
}

static int vmcnt_find_newest_overlap(const struct gfx11_emit_ctx *c, uint16_t base, uint8_t width) {
    if (width == 0u || c->vmcnt_q_len == 0u) return -1;
    uint16_t hi = (uint16_t)(base + width - 1u);
    for (int idx = (int)c->vmcnt_q_len - 1; idx >= 0; --idx) {
        if (c->vmcnt_q[idx].lo <= hi && base <= c->vmcnt_q[idx].hi) return idx;
    }
    return -1;
}

static void vmcnt_pop_to_keep(struct gfx11_emit_ctx *c, uint32_t keep) {
    if (c->vmcnt_q_len > keep) {
        uint32_t drop = c->vmcnt_q_len - keep;
        if (keep > 0u) {
            memmove(c->vmcnt_q, c->vmcnt_q + drop, (size_t)keep * sizeof(c->vmcnt_q[0]));
        }
        c->vmcnt_q_len = keep;
    }
}

static void wait_vgpr(struct gfx11_emit_ctx *c, uint16_t base, uint8_t width) {
    int vm_idx = vmcnt_find_newest_overlap(c, base, width);
    int need_lgkm = 0;
    for (uint8_t i = 0; i < width && (uint32_t)base + i < GFX11_MAX_VGPR; ++i) {
        if (c->lgkm_v_dirty[base + i]) need_lgkm = 1;
    }
    if (c->is_gfx12) {
        if (vm_idx >= 0) {
            uint32_t wait_n = (c->vmcnt_q_len - 1u) - (uint32_t)vm_idx;
            if (wait_n > 62u) wait_n = 62u;
            ir_sb_printf(c->sb, "  s_wait_loadcnt %u\n", wait_n);
            vmcnt_pop_to_keep(c, wait_n);
        }
        if (need_lgkm) {
            ir_sb_append(c->sb, "  s_wait_dscnt 0\n");
            memset(c->lgkm_v_dirty, 0, sizeof(c->lgkm_v_dirty));
        }
        return;
    }
    if (vm_idx >= 0) {
        uint32_t wait_n = (c->vmcnt_q_len - 1u) - (uint32_t)vm_idx;
        if (wait_n > 62u) wait_n = 62u;
        if (need_lgkm) {
            ir_sb_printf(c->sb, "  s_waitcnt vmcnt(%u) lgkmcnt(0)\n", wait_n);
            memset(c->lgkm_v_dirty, 0, sizeof(c->lgkm_v_dirty));
            memset(c->lgkm_s_dirty, 0, sizeof(c->lgkm_s_dirty));
        } else {
            ir_sb_printf(c->sb, "  s_waitcnt vmcnt(%u)\n", wait_n);
        }
        vmcnt_pop_to_keep(c, wait_n);
    } else if (need_lgkm) {
        ir_sb_append(c->sb, "  s_waitcnt lgkmcnt(0)\n");
        memset(c->lgkm_v_dirty, 0, sizeof(c->lgkm_v_dirty));
        memset(c->lgkm_s_dirty, 0, sizeof(c->lgkm_s_dirty));
    }
}

static void wait_vgpr_waw(struct gfx11_emit_ctx *c, uint16_t base, uint8_t width) {
    int need_wait = (vmcnt_find_newest_overlap(c, base, width) >= 0);
    for (uint8_t i = 0; !need_wait && i < width && (uint32_t)base + i < GFX11_MAX_VGPR; ++i) {
        if (c->lgkm_v_dirty[base + i]) need_wait = 1;
    }
    if (need_wait) {
        wait_vgpr(c, base, width);
    }
}

static void push_vmcnt(struct gfx11_emit_ctx *c, uint16_t lo, uint16_t hi) {
    /* WAW safety: wait if any in-flight VMEM or LDS load targets an overlapping VGPR. */
    uint8_t w = (uint8_t)(hi - lo + 1u);
    wait_vgpr_waw(c, lo, w);
    if (c->vmcnt_q_len >= 62u) {
        ir_sb_append(c->sb, c->is_gfx12 ? "  s_wait_loadcnt 31\n" : "  s_waitcnt vmcnt(31)\n");
        vmcnt_pop_to_keep(c, 31u);
    }
    c->vmcnt_q[c->vmcnt_q_len].lo = lo;
    c->vmcnt_q[c->vmcnt_q_len].hi = hi;
    c->vmcnt_q_len++;
    for (uint16_t r = lo; r <= hi && r < GFX11_MAX_VGPR; ++r) {
        c->lgkm_v_dirty[r] = 0;
    }
}

static void wait_sgpr(struct gfx11_emit_ctx *c, uint16_t base, uint8_t width, int for_mem_saddr) {
    int need_lgkm = 0, need_dep = 0;
    for (uint8_t i = 0; i < width && (uint32_t)base + i < GFX11_MAX_SGPR; ++i) {
        if (c->lgkm_s_dirty[base + i]) need_lgkm = 1;
        if (for_mem_saddr && c->valu_s_dirty[base + i]) need_dep = 1;
    }
    if (need_lgkm) {
        if (c->is_gfx12) {
            ir_sb_append(c->sb, "  s_wait_kmcnt 0\n");
            memset(c->lgkm_s_dirty, 0, sizeof(c->lgkm_s_dirty));
        } else {
            ir_sb_append(c->sb, "  s_waitcnt lgkmcnt(0)\n");
            memset(c->lgkm_v_dirty, 0, sizeof(c->lgkm_v_dirty));
            memset(c->lgkm_s_dirty, 0, sizeof(c->lgkm_s_dirty));
        }
    }
    if (need_dep) {
        ir_sb_append(c->sb, c->is_gfx12 ? "  s_wait_alu depctr_va_sdst(0)\n"
                                        : "  s_waitcnt_depctr depctr_va_sdst(0)\n");
        memset(c->valu_s_dirty, 0, sizeof(c->valu_s_dirty));
    }
}

static void flush_all_waits(struct gfx11_emit_ctx *c, int flush_vscnt) {
    int need_vm = (c->vmcnt_q_len > 0u);
    int need_ds = 0, need_km = 0;
    for (int i = 0; i < GFX11_MAX_VGPR; ++i) {
        if (c->lgkm_v_dirty[i]) need_ds = 1;
    }
    for (int i = 0; i < GFX11_MAX_SGPR; ++i) {
        if (c->lgkm_s_dirty[i]) need_km = 1;
    }
    if (c->is_gfx12) {
        if (need_vm) ir_sb_append(c->sb, "  s_wait_loadcnt 0\n");
        if (need_ds) ir_sb_append(c->sb, "  s_wait_dscnt 0\n");
        if (need_km) ir_sb_append(c->sb, "  s_wait_kmcnt 0\n");
    } else {
        int need_lgkm = need_ds || need_km;
        if (need_vm && need_lgkm) {
            ir_sb_append(c->sb, "  s_waitcnt vmcnt(0) lgkmcnt(0)\n");
        } else if (need_vm) {
            ir_sb_append(c->sb, "  s_waitcnt vmcnt(0)\n");
        } else if (need_lgkm) {
            ir_sb_append(c->sb, "  s_waitcnt lgkmcnt(0)\n");
        }
    }
    c->vmcnt_q_len = 0u;
    memset(c->lgkm_v_dirty, 0, sizeof(c->lgkm_v_dirty));
    memset(c->lgkm_s_dirty, 0, sizeof(c->lgkm_s_dirty));
    if (flush_vscnt && c->vscnt_dirty) {
        ir_sb_append(c->sb, c->is_gfx12 ? "  s_wait_storecnt 0\n"
                                        : "  s_waitcnt_vscnt null, 0\n");
        c->vscnt_dirty = 0;
    }
}

static void wait_val(struct gfx11_emit_ctx *c, kiln_ir_val v, int for_mem_saddr) {
    if (!v || v > c->n) return;
    struct reg_loc loc = c->locs[v];
    if (loc.bank == 'v') wait_vgpr(c, loc.reg, loc.width);
    else if (loc.bank == 's') wait_sgpr(c, loc.reg, loc.width, for_mem_saddr);
}

static void clear_vgpr_dirty(struct gfx11_emit_ctx *c, uint16_t base, uint8_t width) {
    for (uint8_t i = 0; i < width && (uint32_t)base + i < GFX11_MAX_VGPR; ++i) {
        c->lgkm_v_dirty[base + i] = 0;
    }
}

static void clear_sgpr_dirty(struct gfx11_emit_ctx *c, uint16_t base, uint8_t width) {
    for (uint8_t i = 0; i < width && (uint32_t)base + i < GFX11_MAX_SGPR; ++i) {
        c->lgkm_s_dirty[base + i] = 0;
        c->valu_s_dirty[base + i] = 0;
    }
}

/* Move any SSA value into a VGPR (returns its VGPR if already in 'v', else copies into scratch). */
static uint16_t ensure_vgpr(struct gfx11_emit_ctx *c, kiln_ir_val v, uint16_t scratch) {
    wait_val(c, v, 0);
    struct reg_loc loc = c->locs[v];
    if (loc.bank == 'v') return loc.reg;
    ir_sb_printf(c->sb, "  v_mov_b32_e32 v%u, s%u\n", scratch, loc.reg);
    clear_vgpr_dirty(c, scratch, 1);
    return scratch;
}

/* Move any 64-bit SSA value into a contiguous VGPR pair (returns reg if already 'v', else scratch). */
static uint16_t ensure_vgpr64(struct gfx11_emit_ctx *c, kiln_ir_val v, uint16_t scratch_lo) {
    wait_val(c, v, 0);
    struct reg_loc loc = c->locs[v];
    if (loc.bank == 'v' && loc.width == 2u) return loc.reg;
    ir_sb_printf(c->sb, "  v_mov_b32_e32 v%u, %c%u\n", scratch_lo, loc.bank, loc.reg);
    if (loc.width == 2u) {
        ir_sb_printf(c->sb, "  v_mov_b32_e32 v%u, %c%u\n",
                     (unsigned)(scratch_lo + 1u), loc.bank, (unsigned)(loc.reg + 1u));
    } else {
        ir_sb_printf(c->sb, "  v_mov_b32_e32 v%u, 0\n", (unsigned)(scratch_lo + 1u));
    }
    clear_vgpr_dirty(c, scratch_lo, 2);
    return scratch_lo;
}

static void format_operand(const struct gfx11_emit_ctx *c, kiln_ir_val v,
                           char buf[32]) {
    struct reg_loc loc = c->locs[v];
    if (loc.width == 1u) {
        snprintf(buf, 32, "%c%u", loc.bank, loc.reg);
    } else {
        snprintf(buf, 32, "%c[%u:%u]", loc.bank, loc.reg, (unsigned)(loc.reg + loc.width - 1u));
    }
}

/* ---- Linear-Scan Tuple Register Allocator ---- */

static int find_free_tuple(const uint8_t *busy, uint32_t limit, uint32_t start,
                           uint8_t width, uint8_t align, uint16_t *out_reg) {
    uint32_t r = (start + align - 1u) & ~(uint32_t)(align - 1u);
    while (r + width <= limit) {
        int ok = 1;
        for (uint8_t k = 0; k < width; ++k) {
            if (busy[r + k]) { ok = 0; break; }
        }
        if (ok) {
            *out_reg = (uint16_t)r;
            return 0;
        }
        r += align;
    }
    return -ENOSPC;
}

static int allocate_registers(struct gfx11_emit_ctx *c, struct kiln_ir_diag *diag) {
    const kiln_ir_kernel *k = c->k;
    uint32_t n = k->inst_count;

    uint32_t *def_pos = calloc((size_t)n + 1u, sizeof(*def_pos));
    uint32_t *last_use = calloc((size_t)n + 1u, sizeof(*last_use));
    uint32_t *loop_end_of = calloc((size_t)n + 1u, sizeof(*loop_end_of));
    uint32_t *div_end_of = calloc((size_t)n + 1u, sizeof(*div_end_of));
    if (!def_pos || !last_use || !loop_end_of || !div_end_of) {
        free(def_pos); free(last_use); free(loop_end_of); free(div_end_of);
        return -ENOMEM;
    }

    /* Match LOOP_BEGIN..LOOP_END and divergent IF_BEGIN..IF_END spans. */
    uint32_t cf_stack[IR_MAX_CF_DEPTH];
    uint8_t cf_kind[IR_MAX_CF_DEPTH]; /* 1=loop, 2=div-if, 0=unif-if */
    uint32_t sp = 0u;
    uint32_t max_div_if = 0u, cur_div_if = 0u;
    uint32_t max_loops = 0u, cur_loops = 0u;

    for (uint32_t i = 0; i < n; ++i) {
        const struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        if (in->op == KILN_IR_OP_BUILTIN) {
            if (in->imm_u32 == KILN_IR_BUILTIN_WORKGROUP_ID_X) c->use_wg_x = 1;
            if (in->imm_u32 == KILN_IR_BUILTIN_WORKGROUP_ID_Y) c->use_wg_y = 1;
            if (in->imm_u32 == KILN_IR_BUILTIN_WORKGROUP_ID_Z) c->use_wg_z = 1;
        }
        if (in->op == KILN_IR_OP_LOOP_BEGIN) {
            cf_stack[sp] = i + 1u;
            cf_kind[sp++] = 1u;
            cur_loops++;
            if (cur_loops > max_loops) max_loops = cur_loops;
        } else if (in->op == KILN_IR_OP_LOOP_END && sp > 0u) {
            sp--;
            loop_end_of[cf_stack[sp]] = i + 1u;
            cur_loops--;
        } else if (in->op == KILN_IR_OP_IF_BEGIN) {
            cf_stack[sp] = i + 1u;
            cf_kind[sp++] = (in->scope == KILN_IR_LANE) ? 2u : 0u;
            if (in->scope == KILN_IR_LANE) {
                cur_div_if++;
                if (cur_div_if > max_div_if) max_div_if = cur_div_if;
            }
        } else if (in->op == KILN_IR_OP_IF_END && sp > 0u) {
            sp--;
            if (cf_kind[sp] == 2u) {
                div_end_of[cf_stack[sp]] = i + 1u;
                cur_div_if--;
            }
        }
    }

    /* Compute raw [def, last_use] intervals. */
    for (uint32_t i = 0; i < n; ++i) {
        const struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        kiln_ir_val id = i + 1u;
        if (in->type != KILN_IR_VOID || in->op == KILN_IR_OP_SLOT_ALLOC) {
            def_pos[id] = id;
            last_use[id] = id;
        }
        if (in->a && id > last_use[in->a]) last_use[in->a] = id;
        if (in->b && id > last_use[in->b]) last_use[in->b] = id;
        if (in->c && id > last_use[in->c]) last_use[in->c] = id;
        if (in->d && id > last_use[in->d]) last_use[in->d] = id;
    }

    /* Extend live ranges across enclosing loops and divergent ifs (CTO Condition 1). */
    for (uint32_t v = 1u; v <= n; ++v) {
        if (!def_pos[v]) continue;
        for (uint32_t b = 1u; b <= n; ++b) {
            if (loop_end_of[b] && def_pos[v] < b && last_use[v] >= b && last_use[v] < loop_end_of[b]) {
                last_use[v] = loop_end_of[b];
            }
            if (div_end_of[b] && def_pos[v] < b && last_use[v] >= b && last_use[v] < div_end_of[b]) {
                last_use[v] = div_end_of[b];
            }
        }
    }

    /* Reserve fixed ABI SGPRs: s[0:1] kernarg ptr, then workgroup_id x/y/z. */
    uint16_t s_cur = 2u;
    if (c->use_wg_x) { c->s_wg_x = s_cur++; }
    if (c->use_wg_y) { c->s_wg_y = s_cur++; }
    if (c->use_wg_z) { c->s_wg_z = s_cur++; }
    /* Reserve s_tmp0, s_tmp1 (even-aligned pair). */
    if (s_cur & 1u) s_cur++;
    c->s_tmp0 = s_cur++;
    c->s_tmp1 = s_cur++;

    /* Reserve VGPRs: v0 is packed lane_id; v1..v4 scratch; unpacked y/z if 2D/3D. */
    uint16_t v_cur = 1u;
    c->v_tmp0 = v_cur++;
    c->v_tmp1 = v_cur++;
    c->v_tmp2 = v_cur++;
    c->v_tmp3 = v_cur++;
    if (k->wg_z > 1u) {
        c->workitem_id_dims = 2u;
        c->v_lane_x = v_cur++;
        c->v_lane_y = v_cur++;
        c->v_lane_z = v_cur++;
    } else if (k->wg_y > 1u) {
        c->workitem_id_dims = 1u;
        c->v_lane_x = v_cur++;
        c->v_lane_y = v_cur++;
        c->v_lane_z = 0u;
    } else {
        c->workitem_id_dims = 0u;
        c->v_lane_x = 0u; /* directly v0 */
        c->v_lane_y = 0u;
        c->v_lane_z = 0u;
    }

    /* Reserve CF SGPR budget at the high end or sequentially after params. */
    uint32_t cf_sgpr_need = max_div_if * 2u + max_loops * 3u;
    uint16_t s_alloc_start = (uint16_t)(s_cur + cf_sgpr_need);
    c->next_free_sgpr = s_cur;

    uint8_t v_busy[GFX11_MAX_VGPR];
    uint8_t s_busy[GFX11_MAX_SGPR];
    memset(v_busy, 0, sizeof(v_busy));
    memset(s_busy, 0, sizeof(s_busy));
    for (uint16_t r = 0; r < v_cur; ++r) v_busy[r] = 1u;
    for (uint16_t r = 0; r < s_alloc_start && r < GFX11_MAX_SGPR; ++r) s_busy[r] = 1u;

    mark_vgpr(c, 0, (uint8_t)v_cur);
    mark_sgpr(c, 0, (uint8_t)s_alloc_start);

    /* Linear scan over SSA values 1..n. */
    for (uint32_t i = 0; i < n; ++i) {
        const struct ir_inst *in = &k->insts[i];
        kiln_ir_val id = i + 1u;
        if (in->dead) continue;

        /* Expire dead intervals before allocating id. Keep PARAMs and SLOT_ALLOCs live
         * through their full last_use. */
        for (uint32_t prev = 1u; prev < id; ++prev) {
            if (!c->locs[prev].bank) continue;
            if (k->insts[prev - 1u].op == KILN_IR_OP_PARAM) continue;
            if (last_use[prev] < id) {
                /* Already expired on an earlier step? Check exact boundary last_use == id - 1. */
                if (last_use[prev] == id - 1u) {
                    /* Don't free if WMMA in-place aliased it to a still-live value. */
                    int still_owned = 0;
                    for (uint32_t o = 1u; o < id; ++o) {
                        if (o != prev && last_use[o] >= id &&
                            c->locs[o].bank == c->locs[prev].bank &&
                            c->locs[o].reg == c->locs[prev].reg) {
                            still_owned = 1;
                            break;
                        }
                    }
                    if (!still_owned) {
                        uint8_t *busy = (c->locs[prev].bank == 'v') ? v_busy : s_busy;
                        for (uint8_t w = 0; w < c->locs[prev].width; ++w) {
                            busy[c->locs[prev].reg + w] = 0u;
                        }
                    }
                }
            }
        }

        if (in->type == KILN_IR_VOID && in->op != KILN_IR_OP_SLOT_ALLOC) continue;

        /* Zero-copy reuse for builtins already in fixed registers. */
        if (in->op == KILN_IR_OP_BUILTIN) {
            if (in->imm_u32 == KILN_IR_BUILTIN_WORKGROUP_ID_X) {
                c->locs[id] = (struct reg_loc){ 's', c->s_wg_x, 1u };
                last_use[id] = n + 1u;
                continue;
            }
            if (in->imm_u32 == KILN_IR_BUILTIN_WORKGROUP_ID_Y) {
                c->locs[id] = (struct reg_loc){ 's', c->s_wg_y, 1u };
                last_use[id] = n + 1u;
                continue;
            }
            if (in->imm_u32 == KILN_IR_BUILTIN_WORKGROUP_ID_Z) {
                c->locs[id] = (struct reg_loc){ 's', c->s_wg_z, 1u };
                last_use[id] = n + 1u;
                continue;
            }
            if (in->imm_u32 == KILN_IR_BUILTIN_LANE_ID_X) {
                c->locs[id] = (struct reg_loc){ 'v', c->v_lane_x, 1u };
                last_use[id] = n + 1u;
                continue;
            }
            if (in->imm_u32 == KILN_IR_BUILTIN_LANE_ID_Y) {
                c->locs[id] = (struct reg_loc){ 'v', c->v_lane_y, 1u };
                last_use[id] = n + 1u;
                continue;
            }
            if (in->imm_u32 == KILN_IR_BUILTIN_LANE_ID_Z) {
                c->locs[id] = (struct reg_loc){ 'v', c->v_lane_z, 1u };
                last_use[id] = n + 1u;
                continue;
            }
        }

        /* WMMA in-place accumulator reuse when src2 dies here (legal per GFX11 ABI). */
        if ((in->op == KILN_IR_OP_WMMA_F32_16X16X16 ||
             in->op == KILN_IR_OP_WMMA_F32_16X16X16_BF16 ||
             in->op == KILN_IR_OP_WMMA_I32_16X16X16_IU8) && in->c &&
            last_use[in->c] == id && c->locs[in->c].bank == 'v' &&
            c->locs[in->c].width == 8u &&
            c->locs[in->c].reg != c->locs[in->a].reg &&
            c->locs[in->c].reg != c->locs[in->b].reg) {
            c->locs[id] = c->locs[in->c];
            continue;
        }

        /* BOOL lives in SGPR (0/1 uniform or 32-bit lane mask). Float ALU, 8/16-bit
         * loads, 64-bit VADDR loads, LDS loads, atomics, dot/vec4, and 8-wide WMMA
         * fragments always live in VGPRs. */
        int is_load64 = (in->op == KILN_IR_OP_LOAD_GLOBAL && in->b &&
                         (k->insts[in->b - 1u].type == KILN_IR_U64 ||
                          k->insts[in->b - 1u].type == KILN_IR_I64));
        int has_vgpr_src = (in->a && c->locs[in->a].bank == 'v') ||
                           (in->b && c->locs[in->b].bank == 'v');
        int cast_from_float = (in->op == KILN_IR_OP_CAST && in->a &&
                               ir_type_is_float(k->insts[in->a - 1u].type));
        int must_vgpr = (in->type == KILN_IR_F32X4 || in->type == KILN_IR_U32X4 ||
                         in->type == KILN_IR_F32X8 || in->type == KILN_IR_I32X8 ||
                         in->type == KILN_IR_F16X16 ||
                         in->op == KILN_IR_OP_LOAD_GLOBAL_V4 ||
                         in->op == KILN_IR_OP_LOAD_SHARED ||
                         in->op == KILN_IR_OP_LOAD_SHARED_V4 ||
                         in->op == KILN_IR_OP_VEC4_MAKE ||
                         in->op == KILN_IR_OP_VEC4_EXTRACT ||
                         in->op == KILN_IR_OP_ATOMIC_ADD_U32 ||
                         in->op == KILN_IR_OP_DIV_F32 ||
                         in->op == KILN_IR_OP_FMA ||
                         in->op == KILN_IR_OP_DOT2_F32_F16 ||
                         in->op == KILN_IR_OP_DOT2_F32_BF16 ||
                         in->op == KILN_IR_OP_DOT4_I32_I8 ||
                         in->op == KILN_IR_OP_DOT4_U32_U8 ||
                         in->op == KILN_IR_OP_FRAG_SPLAT_BF16X16 ||
                         in->op == KILN_IR_OP_FRAG_LOAD_SHARED_F16X16 ||
                         in->op == KILN_IR_OP_WMMA_F32_16X16X16_BF16 ||
                         in->op == KILN_IR_OP_WMMA_I32_16X16X16_IU8 ||
                         is_load64 || has_vgpr_src || cast_from_float ||
                         (in->op == KILN_IR_OP_MUL &&
                          (in->type == KILN_IR_U64 || in->type == KILN_IR_I64)) ||
                         (in->op == KILN_IR_OP_LOAD_GLOBAL && ir_type_bytes(in->type) != 4u) ||
                         (ir_type_is_float(in->type) &&
                          in->op != KILN_IR_OP_PARAM &&
                          in->op != KILN_IR_OP_CONST_F32 &&
                          in->op != KILN_IR_OP_LOAD_GLOBAL));
        char bank = (in->type == KILN_IR_BOOL)
                        ? 's'
                        : ((!must_vgpr && in->scope == KILN_IR_UNIFORM) ? 's' : 'v');
        uint8_t width = reg_width_for_type(in->type, c->is_gfx12);
        uint8_t align = (bank == 's' && width == 2u) ? 2u : 1u;

        uint16_t chosen = 0u;
        int rc;
        if (bank == 'v') {
            /* For WMMA, ensure chosen never overlaps src0 or src1 (which are still live here). */
            rc = find_free_tuple(v_busy, GFX11_MAX_VGPR, v_cur, width, align, &chosen);
            if (rc == 0) {
                for (uint8_t w = 0; w < width; ++w) v_busy[chosen + w] = 1u;
                mark_vgpr(c, chosen, width);
            }
        } else {
            rc = find_free_tuple(s_busy, GFX11_MAX_SGPR, s_alloc_start, width, align, &chosen);
            if (rc == 0) {
                for (uint8_t w = 0; w < width; ++w) s_busy[chosen + w] = 1u;
                mark_sgpr(c, chosen, width);
            }
        }
        if (rc != 0) {
            ir_diag_set(diag, in->line, 0,
                        "kernel '%s': register pressure exceeded %s budget at %%%u",
                        k->name, bank == 'v' ? "VGPR (256)" : "SGPR (96)", id);
            free(def_pos); free(last_use); free(loop_end_of); free(div_end_of);
            return -ENOSPC;
        }
        c->locs[id] = (struct reg_loc){ bank, chosen, width };
    }

    free(def_pos);
    free(last_use);
    free(loop_end_of);
    free(div_end_of);
    return 0;
}

/* ---- Instruction Emission ---- */

static int find_enclosing_loop(const struct gfx11_emit_ctx *c) {
    for (int s = (int)c->cf_sp - 1; s >= 0; --s) {
        if (c->cf[s].is_loop) return s;
    }
    return -1;
}

static void emit_global_byte_offset(struct gfx11_emit_ctx *c, kiln_ir_val idx_val,
                                    uint32_t elem_bytes, uint16_t dst_v) {
    uint16_t vi = ensure_vgpr(c, idx_val, dst_v);
    if (elem_bytes == 16u) {
        ir_sb_printf(c->sb, "  v_lshlrev_b32_e32 v%u, 4, v%u\n", dst_v, vi);
    } else if (elem_bytes == 8u) {
        ir_sb_printf(c->sb, "  v_lshlrev_b32_e32 v%u, 3, v%u\n", dst_v, vi);
    } else if (elem_bytes == 4u) {
        ir_sb_printf(c->sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", dst_v, vi);
    } else if (elem_bytes == 2u) {
        ir_sb_printf(c->sb, "  v_lshlrev_b32_e32 v%u, 1, v%u\n", dst_v, vi);
    } else if (elem_bytes == 1u) {
        if (vi != dst_v) ir_sb_printf(c->sb, "  v_mov_b32_e32 v%u, v%u\n", dst_v, vi);
    } else {
        ir_sb_printf(c->sb, "  v_mul_lo_u32 v%u, v%u, %u\n", dst_v, vi, elem_bytes);
    }
    clear_vgpr_dirty(c, dst_v, 1);
}

/* Compute full 64-bit global byte address (base_ptr + u64(idx) * elem_bytes) into v[v_tmp0:v_tmp1].
 * Scales idx in 64 bits via v_lshlrev_b64 before adding base_ptr. */
static void emit_global_addr64(struct gfx11_emit_ctx *c, struct reg_loc ploc,
                               kiln_ir_val idx_val, uint32_t elem_bytes) {
    struct ir_strbuf *sb = c->sb;
    struct reg_loc iloc = c->locs[idx_val];
    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n", c->v_tmp0, iloc.bank, iloc.reg);
    if (iloc.width == 2u) {
        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n",
                     c->v_tmp1, iloc.bank, (unsigned)(iloc.reg + 1u));
    } else {
        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0\n", c->v_tmp1);
    }
    uint32_t shift = 0u;
    if (elem_bytes == 2u) shift = 1u;
    else if (elem_bytes == 4u) shift = 2u;
    else if (elem_bytes == 8u) shift = 3u;
    else if (elem_bytes == 16u) shift = 4u;
    if (shift > 0u) {
        ir_sb_printf(sb, "  v_lshlrev_b64 v[%u:%u], %u, v[%u:%u]\n",
                     c->v_tmp0, c->v_tmp1, shift, c->v_tmp0, c->v_tmp1);
    }
    /* Move high base SGPR to v_tmp2 so v_add_co_ci_u32_e64 reads only one SGPR (carry-in). */
    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, s%u\n", c->v_tmp2, (unsigned)(ploc.reg + 1u));
    ir_sb_printf(sb, "  v_add_co_u32 v%u, s%u, s%u, v%u\n",
                 c->v_tmp0, c->s_tmp0, ploc.reg, c->v_tmp0);
    ir_sb_printf(sb, "  v_add_co_ci_u32_e64 v%u, s%u, v%u, v%u, s%u\n",
                 c->v_tmp1, c->s_tmp0, c->v_tmp2, c->v_tmp1, c->s_tmp0);
    c->valu_s_dirty[c->s_tmp0] = 1;
    clear_vgpr_dirty(c, c->v_tmp0, 3);
}

static int is_idx64(const kiln_ir_kernel *k, kiln_ir_val v) {
    if (!v || v > k->inst_count) return 0;
    enum kiln_ir_type t = k->insts[v - 1u].type;
    return t == KILN_IR_U64 || t == KILN_IR_I64;
}

static void emit_kernel_body(struct gfx11_emit_ctx *c) {
    const kiln_ir_kernel *k = c->k;
    struct ir_strbuf *sb = c->sb;

    /* On GFX12 (RDNA4), workgroup_id.x/y/z arrive in architected SGPRs
     * ttmp9 (x) and ttmp7 (y in [15:0], z in [31:16]; full 32-bit y if !z). */
    if (c->is_gfx12) {
        if (c->use_wg_x) ir_sb_printf(sb, "  s_mov_b32 s%u, ttmp9\n", c->s_wg_x);
        if (c->use_wg_y) {
            if (c->use_wg_z) ir_sb_printf(sb, "  s_and_b32 s%u, ttmp7, 0xffff\n", c->s_wg_y);
            else ir_sb_printf(sb, "  s_mov_b32 s%u, ttmp7\n", c->s_wg_y);
        }
        if (c->use_wg_z) ir_sb_printf(sb, "  s_lshr_b32 s%u, ttmp7, 16\n", c->s_wg_z);
    }

    /* Prologue: load kernargs via SMEM. */
    for (uint32_t i = 0; i < k->param_count; ++i) {
        const struct ir_param *p = &k->params[i];
        struct reg_loc loc = c->locs[p->val_id];
        if (p->size == 8u) {
            ir_sb_printf(sb, "  s_load_b64 s[%u:%u], s[0:1], 0x%x\n",
                         loc.reg, (unsigned)(loc.reg + 1u), p->offset);
            c->lgkm_s_dirty[loc.reg] = 1;
            c->lgkm_s_dirty[loc.reg + 1u] = 1;
        } else {
            ir_sb_printf(sb, "  s_load_b32 s%u, s[0:1], 0x%x\n", loc.reg, p->offset);
            c->lgkm_s_dirty[loc.reg] = 1;
        }
    }

    /* Unpack 2D/3D lane_id from v0 (CTO Condition 2). */
    if (c->workitem_id_dims >= 1u) {
        ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0x3ff, v0\n", c->v_lane_x);
        ir_sb_printf(sb, "  v_bfe_u32 v%u, v0, 10, 10\n", c->v_lane_y);
    }
    if (c->workitem_id_dims >= 2u) {
        ir_sb_printf(sb, "  v_bfe_u32 v%u, v0, 20, 10\n", c->v_lane_z);
    }

    for (uint32_t i = 0; i < k->inst_count; ++i) {
        const struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        kiln_ir_val id = i + 1u;
        struct reg_loc dst = c->locs[id];
        char oa[32], ob[32], oc[32];

        switch (in->op) {
        case KILN_IR_OP_NOP:
        case KILN_IR_OP_PARAM:
            break;

        case KILN_IR_OP_BUILTIN:
            if (in->imm_u32 >= KILN_IR_BUILTIN_WORKGROUP_SIZE_X &&
                in->imm_u32 <= KILN_IR_BUILTIN_WORKGROUP_SIZE_Z) {
                uint32_t wv = (in->imm_u32 == KILN_IR_BUILTIN_WORKGROUP_SIZE_X) ? k->wg_x
                              : (in->imm_u32 == KILN_IR_BUILTIN_WORKGROUP_SIZE_Y ? k->wg_y : k->wg_z);
                if (dst.bank == 's') {
                    ir_sb_printf(sb, "  s_mov_b32 s%u, 0x%x\n", dst.reg, wv);
                    clear_sgpr_dirty(c, dst.reg, 1);
                } else {
                    wait_vgpr_waw(c, dst.reg, 1);
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0x%x\n", dst.reg, wv);
                    clear_vgpr_dirty(c, dst.reg, 1);
                }
            }
            break;

        case KILN_IR_OP_CONST_I32:
        case KILN_IR_OP_CONST_U32:
        case KILN_IR_OP_CONST_F32:
            if (dst.bank == 's') {
                ir_sb_printf(sb, "  s_mov_b32 s%u, 0x%x\n", dst.reg, in->imm_u32);
                clear_sgpr_dirty(c, dst.reg, 1);
            } else {
                wait_vgpr_waw(c, dst.reg, 1);
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0x%x\n", dst.reg, in->imm_u32);
                clear_vgpr_dirty(c, dst.reg, 1);
            }
            break;

        case KILN_IR_OP_CONST_U64:
            if (dst.bank == 's') {
                ir_sb_printf(sb, "  s_mov_b32 s%u, 0x%x\n", dst.reg, in->imm_u32);
                ir_sb_printf(sb, "  s_mov_b32 s%u, 0x%x\n", (unsigned)(dst.reg + 1u), in->imm2_u32);
                clear_sgpr_dirty(c, dst.reg, 2);
            } else {
                wait_vgpr_waw(c, dst.reg, 2);
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0x%x\n", dst.reg, in->imm_u32);
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0x%x\n", (unsigned)(dst.reg + 1u), in->imm2_u32);
                clear_vgpr_dirty(c, dst.reg, 2);
            }
            break;

        case KILN_IR_OP_CAST: {
            enum kiln_ir_type st = k->insts[in->a - 1u].type;
            wait_val(c, in->a, 0);
            struct reg_loc sloc = c->locs[in->a];
            if (in->type == KILN_IR_U64 || in->type == KILN_IR_I64) {
                /* Widen 32-bit/8-bit integer to 64-bit (zero-extend unsigned, sign-extend signed). */
                int sign_ext = (st == KILN_IR_I32 || st == KILN_IR_I8);
                if (dst.bank == 's') {
                    if (st == KILN_IR_U64 || st == KILN_IR_I64) {
                        ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n", dst.reg, sloc.reg);
                        ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n",
                                     (unsigned)(dst.reg + 1u), (unsigned)(sloc.reg + 1u));
                    } else {
                        ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n", dst.reg, sloc.reg);
                        if (sign_ext) {
                            ir_sb_printf(sb, "  s_ashr_i32 s%u, s%u, 31\n",
                                         (unsigned)(dst.reg + 1u), sloc.reg);
                        } else {
                            ir_sb_printf(sb, "  s_mov_b32 s%u, 0\n", (unsigned)(dst.reg + 1u));
                        }
                    }
                    clear_sgpr_dirty(c, dst.reg, 2);
                } else {
                    wait_vgpr_waw(c, dst.reg, 2);
                    if (st == KILN_IR_U64 || st == KILN_IR_I64) {
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n", dst.reg, sloc.bank, sloc.reg);
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n",
                                     (unsigned)(dst.reg + 1u), sloc.bank, (unsigned)(sloc.reg + 1u));
                    } else {
                        uint16_t va = ensure_vgpr(c, in->a, c->v_tmp0);
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", dst.reg, va);
                        if (sign_ext) {
                            ir_sb_printf(sb, "  v_ashrrev_i32_e32 v%u, 31, v%u\n",
                                         (unsigned)(dst.reg + 1u), va);
                        } else {
                            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0\n", (unsigned)(dst.reg + 1u));
                        }
                    }
                    clear_vgpr_dirty(c, dst.reg, 2);
                }
            } else if ((st == KILN_IR_U64 || st == KILN_IR_I64) &&
                       (in->type == KILN_IR_U32 || in->type == KILN_IR_I32)) {
                /* Truncate 64-bit integer to low 32 bits. */
                if (dst.bank == 's') {
                    ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n", dst.reg, sloc.reg);
                    clear_sgpr_dirty(c, dst.reg, 1);
                } else {
                    wait_vgpr_waw(c, dst.reg, 1);
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n", dst.reg, sloc.bank, sloc.reg);
                    clear_vgpr_dirty(c, dst.reg, 1);
                }
            } else if ((st == KILN_IR_I32 && in->type == KILN_IR_U32) ||
                       (st == KILN_IR_U32 && in->type == KILN_IR_I32)) {
                format_operand(c, in->a, oa);
                if (dst.bank == 's') {
                    ir_sb_printf(sb, "  s_mov_b32 s%u, %s\n", dst.reg, oa);
                    clear_sgpr_dirty(c, dst.reg, 1);
                } else {
                    wait_vgpr_waw(c, dst.reg, 1);
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %s\n", dst.reg, oa);
                    clear_vgpr_dirty(c, dst.reg, 1);
                }
            } else if (in->type == KILN_IR_U8 || in->type == KILN_IR_I8) {
                if (dst.bank == 'v') {
                    uint16_t va = ensure_vgpr(c, in->a, c->v_tmp0);
                    if (st == KILN_IR_F16) {
                        ir_sb_printf(sb, "  v_cvt_f32_f16_e32 v%u, v%u\n", c->v_tmp1, va);
                        va = c->v_tmp1;
                    } else if (st == KILN_IR_BF16) {
                        ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 16, v%u\n", c->v_tmp1, va);
                        va = c->v_tmp1;
                    }
                    if (ir_type_is_float(st)) {
                        ir_sb_printf(sb, "  %s v%u, v%u\n",
                                     in->type == KILN_IR_I8 ? "v_cvt_i32_f32_e32" : "v_cvt_u32_f32_e32",
                                     c->v_tmp1, va);
                        va = c->v_tmp1;
                    }
                    wait_vgpr_waw(c, dst.reg, 1);
                    if (in->type == KILN_IR_U8) {
                        ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0xff, v%u\n", dst.reg, va);
                    } else {
                        ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 24, v%u\n", dst.reg, va);
                        ir_sb_printf(sb, "  v_ashrrev_i32_e32 v%u, 24, v%u\n", dst.reg, dst.reg);
                    }
                    clear_vgpr_dirty(c, dst.reg, 1);
                } else {
                    /* Use low 32-bit SGPR sloc.reg directly so 64-bit SGPR sources never emit a pair. */
                    if (in->type == KILN_IR_U8) {
                        ir_sb_printf(sb, "  s_and_b32 s%u, s%u, 0xff\n", dst.reg, sloc.reg);
                    } else {
                        ir_sb_printf(sb, "  s_lshl_b32 s%u, s%u, 24\n", dst.reg, sloc.reg);
                        ir_sb_printf(sb, "  s_ashr_i32 s%u, s%u, 24\n", dst.reg, dst.reg);
                    }
                    clear_sgpr_dirty(c, dst.reg, 1);
                }
            } else if (st == KILN_IR_U8 || st == KILN_IR_I8) {
                if (dst.bank == 'v') {
                    uint16_t va = ensure_vgpr(c, in->a, c->v_tmp0);
                    wait_vgpr_waw(c, dst.reg, 1);
                    if (st == KILN_IR_U8) {
                        ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0xff, v%u\n", c->v_tmp1, va);
                    } else {
                        ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 24, v%u\n", c->v_tmp1, va);
                        ir_sb_printf(sb, "  v_ashrrev_i32_e32 v%u, 24, v%u\n", c->v_tmp1, c->v_tmp1);
                    }
                    if (in->type == KILN_IR_F32) {
                        ir_sb_printf(sb, "  %s v%u, v%u\n",
                                     st == KILN_IR_I8 ? "v_cvt_f32_i32_e32" : "v_cvt_f32_u32_e32",
                                     dst.reg, c->v_tmp1);
                    } else {
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", dst.reg, c->v_tmp1);
                    }
                    clear_vgpr_dirty(c, dst.reg, 1);
                } else {
                    if (st == KILN_IR_U8) {
                        ir_sb_printf(sb, "  s_and_b32 s%u, s%u, 0xff\n", dst.reg, sloc.reg);
                    } else {
                        ir_sb_printf(sb, "  s_lshl_b32 s%u, s%u, 24\n", dst.reg, sloc.reg);
                        ir_sb_printf(sb, "  s_ashr_i32 s%u, s%u, 24\n", dst.reg, dst.reg);
                    }
                    clear_sgpr_dirty(c, dst.reg, 1);
                }
            } else {
                uint16_t va = ensure_vgpr(c, in->a, c->v_tmp0);
                if (dst.bank == 'v') {
                    wait_vgpr_waw(c, dst.reg, 1);
                    if (st == KILN_IR_I32 && in->type == KILN_IR_F32) {
                        ir_sb_printf(sb, "  v_cvt_f32_i32_e32 v%u, v%u\n", dst.reg, va);
                    } else if (st == KILN_IR_U32 && in->type == KILN_IR_F32) {
                        ir_sb_printf(sb, "  v_cvt_f32_u32_e32 v%u, v%u\n", dst.reg, va);
                    } else if (st == KILN_IR_F32 && in->type == KILN_IR_I32) {
                        ir_sb_printf(sb, "  v_cvt_i32_f32_e32 v%u, v%u\n", dst.reg, va);
                    } else if (st == KILN_IR_F32 && in->type == KILN_IR_U32) {
                        ir_sb_printf(sb, "  v_cvt_u32_f32_e32 v%u, v%u\n", dst.reg, va);
                    } else if (st == KILN_IR_F16 && (in->type == KILN_IR_I32 || in->type == KILN_IR_U32)) {
                        ir_sb_printf(sb, "  v_cvt_f32_f16_e32 v%u, v%u\n", c->v_tmp1, va);
                        ir_sb_printf(sb, "  %s v%u, v%u\n",
                                     in->type == KILN_IR_I32 ? "v_cvt_i32_f32_e32" : "v_cvt_u32_f32_e32",
                                     dst.reg, c->v_tmp1);
                    } else if (st == KILN_IR_BF16 && (in->type == KILN_IR_I32 || in->type == KILN_IR_U32)) {
                        ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 16, v%u\n", c->v_tmp1, va);
                        ir_sb_printf(sb, "  %s v%u, v%u\n",
                                     in->type == KILN_IR_I32 ? "v_cvt_i32_f32_e32" : "v_cvt_u32_f32_e32",
                                     dst.reg, c->v_tmp1);
                    } else if (st == KILN_IR_F16 && in->type == KILN_IR_F32) {
                        ir_sb_printf(sb, "  v_cvt_f32_f16_e32 v%u, v%u\n", dst.reg, va);
                    } else if (st == KILN_IR_F32 && in->type == KILN_IR_F16) {
                        ir_sb_printf(sb, "  v_cvt_pk_rtz_f16_f32_e32 v%u, v%u, v%u\n",
                                     dst.reg, va, va);
                        ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0xffff, v%u\n", dst.reg, dst.reg);
                    } else if (st == KILN_IR_BF16 && in->type == KILN_IR_F32) {
                        /* Bitwise bf16 to f32 expansion. */
                        ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 16, v%u\n", dst.reg, va);
                    } else if (st == KILN_IR_F32 && in->type == KILN_IR_BF16) {
                        /* Bitwise f32 to bf16 truncation with round-to-nearest-even. */
                        ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 16, v%u\n", c->v_tmp1, va);
                        ir_sb_printf(sb, "  v_and_b32_e32 v%u, 1, v%u\n", c->v_tmp1, c->v_tmp1);
                        ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, 0x7fff, v%u\n", c->v_tmp1, c->v_tmp1);
                        ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, v%u, v%u\n", dst.reg, va, c->v_tmp1);
                        ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 16, v%u\n", dst.reg, dst.reg);
                    } else {
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", dst.reg, va);
                    }
                    clear_vgpr_dirty(c, dst.reg, 1);
                } else {
                    /* Uniform float/int cast via lane0 + readfirstlane */
                    if (st == KILN_IR_I32 && in->type == KILN_IR_F32) {
                        ir_sb_printf(sb, "  v_cvt_f32_i32_e32 v%u, v%u\n", c->v_tmp1, va);
                    } else if (st == KILN_IR_U32 && in->type == KILN_IR_F32) {
                        ir_sb_printf(sb, "  v_cvt_f32_u32_e32 v%u, v%u\n", c->v_tmp1, va);
                    } else if (st == KILN_IR_F32 && in->type == KILN_IR_I32) {
                        ir_sb_printf(sb, "  v_cvt_i32_f32_e32 v%u, v%u\n", c->v_tmp1, va);
                    } else if (st == KILN_IR_F32 && in->type == KILN_IR_U32) {
                        ir_sb_printf(sb, "  v_cvt_u32_f32_e32 v%u, v%u\n", c->v_tmp1, va);
                    } else {
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", c->v_tmp1, va);
                    }
                    ir_sb_printf(sb, "  v_readfirstlane_b32 s%u, v%u\n", dst.reg, c->v_tmp1);
                    clear_sgpr_dirty(c, dst.reg, 1);
                    c->valu_s_dirty[dst.reg] = 1;
                }
            }
            break;
        }

        case KILN_IR_OP_NEG:
        case KILN_IR_OP_ABS:
        case KILN_IR_OP_NOT:
        case KILN_IR_OP_SQRT:
        case KILN_IR_OP_RSQ:
        case KILN_IR_OP_EXP2:
        case KILN_IR_OP_LOG2:
        case KILN_IR_OP_RCP: {
            wait_val(c, in->a, 0);
            if (dst.bank == 's') {
                format_operand(c, in->a, oa);
                if (in->op == KILN_IR_OP_NEG) {
                    ir_sb_printf(sb, "  s_sub_u32 s%u, 0, %s\n", dst.reg, oa);
                } else if (in->op == KILN_IR_OP_ABS) {
                    ir_sb_printf(sb, "  s_abs_i32 s%u, %s\n", dst.reg, oa);
                } else if (in->op == KILN_IR_OP_NOT) {
                    ir_sb_printf(sb, "  s_xor_b32 s%u, %s, -1\n", dst.reg, oa);
                } else {
                    ir_sb_printf(sb, "  s_mov_b32 s%u, %s\n", dst.reg, oa);
                }
                clear_sgpr_dirty(c, dst.reg, 1);
            } else {
                wait_vgpr_waw(c, dst.reg, 1);
                uint16_t va = ensure_vgpr(c, in->a, c->v_tmp0);
                switch (in->op) {
                case KILN_IR_OP_NEG:
                    if (in->type == KILN_IR_F32)
                        ir_sb_printf(sb, "  v_xor_b32_e32 v%u, 0x80000000, v%u\n", dst.reg, va);
                    else
                        ir_sb_printf(sb, "  v_sub_nc_u32_e32 v%u, 0, v%u\n", dst.reg, va);
                    break;
                case KILN_IR_OP_ABS:
                    if (in->type == KILN_IR_F32)
                        ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0x7fffffff, v%u\n", dst.reg, va);
                    else {
                        ir_sb_printf(sb, "  v_sub_nc_u32_e32 v%u, 0, v%u\n", c->v_tmp1, va);
                        ir_sb_printf(sb, "  v_max_i32_e32 v%u, v%u, v%u\n", dst.reg, va, c->v_tmp1);
                    }
                    break;
                case KILN_IR_OP_NOT:
                    ir_sb_printf(sb, "  v_xor_b32_e32 v%u, -1, v%u\n", dst.reg, va);
                    break;
                case KILN_IR_OP_SQRT:
                    ir_sb_printf(sb, "  v_sqrt_f32_e32 v%u, v%u\n", dst.reg, va);
                    break;
                case KILN_IR_OP_RSQ:
                    ir_sb_printf(sb, "  v_rsq_f32_e32 v%u, v%u\n", dst.reg, va);
                    break;
                case KILN_IR_OP_EXP2:
                    ir_sb_printf(sb, "  v_exp_f32_e32 v%u, v%u\n", dst.reg, va);
                    break;
                case KILN_IR_OP_LOG2:
                    ir_sb_printf(sb, "  v_log_f32_e32 v%u, v%u\n", dst.reg, va);
                    break;
                case KILN_IR_OP_RCP:
                    ir_sb_printf(sb, "  v_rcp_f32_e32 v%u, v%u\n", dst.reg, va);
                    break;
                default:
                    break;
                }
                clear_vgpr_dirty(c, dst.reg, 1);
            }
            break;
        }

        case KILN_IR_OP_ADD:
        case KILN_IR_OP_SUB:
        case KILN_IR_OP_MUL:
        case KILN_IR_OP_DIV_F32:
        case KILN_IR_OP_MIN:
        case KILN_IR_OP_MAX:
        case KILN_IR_OP_AND:
        case KILN_IR_OP_OR:
        case KILN_IR_OP_XOR:
        case KILN_IR_OP_SHL:
        case KILN_IR_OP_SHR: {
            wait_val(c, in->a, 0);
            wait_val(c, in->b, 0);
            if (in->type == KILN_IR_U64 || in->type == KILN_IR_I64) {
                /* 64-bit integer arithmetic. */
                struct reg_loc la = c->locs[in->a];
                struct reg_loc lb = c->locs[in->b];
                if (dst.bank == 's') {
                    if (in->op == KILN_IR_OP_ADD) {
                        ir_sb_printf(sb, "  s_add_u32 s%u, s%u, s%u\n", dst.reg, la.reg, lb.reg);
                        ir_sb_printf(sb, "  s_addc_u32 s%u, s%u, s%u\n",
                                     (unsigned)(dst.reg + 1u), (unsigned)(la.reg + 1u),
                                     (unsigned)(lb.reg + 1u));
                    } else if (in->op == KILN_IR_OP_SUB) {
                        ir_sb_printf(sb, "  s_sub_u32 s%u, s%u, s%u\n", dst.reg, la.reg, lb.reg);
                        ir_sb_printf(sb, "  s_subb_u32 s%u, s%u, s%u\n",
                                     (unsigned)(dst.reg + 1u), (unsigned)(la.reg + 1u),
                                     (unsigned)(lb.reg + 1u));
                    } else if (in->op == KILN_IR_OP_SHL) {
                        ir_sb_printf(sb, "  s_lshl_b64 s[%u:%u], s[%u:%u], s%u\n",
                                     dst.reg, (unsigned)(dst.reg + 1u),
                                     la.reg, (unsigned)(la.reg + 1u), lb.reg);
                    } else if (in->op == KILN_IR_OP_SHR) {
                        ir_sb_printf(sb, "  %s s[%u:%u], s[%u:%u], s%u\n",
                                     in->type == KILN_IR_I64 ? "s_ashr_i64" : "s_lshr_b64",
                                     dst.reg, (unsigned)(dst.reg + 1u),
                                     la.reg, (unsigned)(la.reg + 1u), lb.reg);
                    } else if (in->op == KILN_IR_OP_AND || in->op == KILN_IR_OP_OR ||
                               in->op == KILN_IR_OP_XOR) {
                        const char *mn = (in->op == KILN_IR_OP_AND) ? "s_and_b64"
                                         : (in->op == KILN_IR_OP_OR ? "s_or_b64" : "s_xor_b64");
                        ir_sb_printf(sb, "  %s s[%u:%u], s[%u:%u], s[%u:%u]\n", mn,
                                     dst.reg, (unsigned)(dst.reg + 1u),
                                     la.reg, (unsigned)(la.reg + 1u),
                                     lb.reg, (unsigned)(lb.reg + 1u));
                    }
                    clear_sgpr_dirty(c, dst.reg, 2);
                } else {
                    wait_vgpr_waw(c, dst.reg, 2);
                    uint16_t va = ensure_vgpr64(c, in->a, c->v_tmp0);
                    if (in->op == KILN_IR_OP_SHL || in->op == KILN_IR_OP_SHR) {
                        uint16_t vb = ensure_vgpr(c, in->b, c->v_tmp2);
                        const char *sh_mn = (in->op == KILN_IR_OP_SHL)
                                                ? "v_lshlrev_b64"
                                                : (in->type == KILN_IR_I64 ? "v_ashrrev_i64" : "v_lshrrev_b64");
                        ir_sb_printf(sb, "  %s v[%u:%u], v%u, v[%u:%u]\n",
                                     sh_mn, dst.reg, (unsigned)(dst.reg + 1u), vb,
                                     va, (unsigned)(va + 1u));
                    } else {
                        uint16_t vb = ensure_vgpr64(c, in->b, c->v_tmp2);
                        if (in->op == KILN_IR_OP_ADD) {
                            ir_sb_printf(sb, "  v_add_co_u32 v%u, s%u, v%u, v%u\n",
                                         dst.reg, c->s_tmp0, va, vb);
                            ir_sb_printf(sb, "  v_add_co_ci_u32_e64 v%u, s%u, v%u, v%u, s%u\n",
                                         (unsigned)(dst.reg + 1u), c->s_tmp0,
                                         (unsigned)(va + 1u), (unsigned)(vb + 1u), c->s_tmp0);
                            c->valu_s_dirty[c->s_tmp0] = 1;
                        } else if (in->op == KILN_IR_OP_SUB) {
                            ir_sb_printf(sb, "  v_sub_co_u32 v%u, s%u, v%u, v%u\n",
                                         dst.reg, c->s_tmp0, va, vb);
                            ir_sb_printf(sb, "  v_sub_co_ci_u32_e64 v%u, s%u, v%u, v%u, s%u\n",
                                         (unsigned)(dst.reg + 1u), c->s_tmp0,
                                         (unsigned)(va + 1u), (unsigned)(vb + 1u), c->s_tmp0);
                            c->valu_s_dirty[c->s_tmp0] = 1;
                        } else if (in->op == KILN_IR_OP_MUL) {
                            /* Low 64 bits of a*b mod 2^64 are identical for signed i64 and unsigned u64:
                             * a0*b0 + 2^32*(a0*b1 + a1*b0) where a0, b0 are unsigned low 32-bit limbs. */
                            if (va == c->v_tmp0 && vb == c->v_tmp2) {
                                /* Both operands were staged into scratch v_tmp0:1 / v_tmp2:3,
                                 * so neither aliases dst and va can be overwritten in place. */
                                ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n", dst.reg, va, vb);
                                ir_sb_printf(sb, "  v_mul_hi_u32 v%u, v%u, v%u\n",
                                             (unsigned)(dst.reg + 1u), va, vb);
                                ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n",
                                             va, va, (unsigned)(vb + 1u));
                                ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, v%u, v%u\n",
                                             (unsigned)(dst.reg + 1u), (unsigned)(dst.reg + 1u), va);
                                ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n",
                                             (unsigned)(va + 1u), (unsigned)(va + 1u), vb);
                                ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, v%u, v%u\n",
                                             (unsigned)(dst.reg + 1u), (unsigned)(dst.reg + 1u),
                                             (unsigned)(va + 1u));
                            } else {
                                uint16_t t0 = (va == c->v_tmp0 || vb == c->v_tmp0) ? c->v_tmp2 : c->v_tmp0;
                                uint16_t t1 = (uint16_t)(t0 + 1u);
                                ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n",
                                             t0, va, (unsigned)(vb + 1u));
                                ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n",
                                             t1, (unsigned)(va + 1u), vb);
                                ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, v%u, v%u\n", t0, t0, t1);
                                ir_sb_printf(sb, "  v_mul_hi_u32 v%u, v%u, v%u\n", t1, va, vb);
                                ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, v%u, v%u\n", t1, t1, t0);
                                ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n", dst.reg, va, vb);
                                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n",
                                             (unsigned)(dst.reg + 1u), t1);
                            }
                        } else if (in->op == KILN_IR_OP_AND || in->op == KILN_IR_OP_OR ||
                                   in->op == KILN_IR_OP_XOR) {
                            const char *mn = (in->op == KILN_IR_OP_AND) ? "v_and_b32_e32"
                                             : (in->op == KILN_IR_OP_OR ? "v_or_b32_e32" : "v_xor_b32_e32");
                            ir_sb_printf(sb, "  %s v%u, v%u, v%u\n", mn, dst.reg, va, vb);
                            ir_sb_printf(sb, "  %s v%u, v%u, v%u\n", mn,
                                         (unsigned)(dst.reg + 1u),
                                         (unsigned)(va + 1u), (unsigned)(vb + 1u));
                        }
                    }
                    clear_vgpr_dirty(c, dst.reg, 2);
                }
                break;
            }
            if (dst.bank == 's') {
                format_operand(c, in->a, oa);
                format_operand(c, in->b, ob);
                const char *mn = "s_add_u32";
                switch (in->op) {
                case KILN_IR_OP_ADD: mn = "s_add_u32"; break;
                case KILN_IR_OP_SUB: mn = "s_sub_u32"; break;
                case KILN_IR_OP_MUL: mn = "s_mul_i32"; break;
                case KILN_IR_OP_AND: mn = "s_and_b32"; break;
                case KILN_IR_OP_OR:  mn = "s_or_b32"; break;
                case KILN_IR_OP_XOR: mn = "s_xor_b32"; break;
                case KILN_IR_OP_SHL: mn = "s_lshl_b32"; break;
                case KILN_IR_OP_SHR:
                    mn = (in->type == KILN_IR_I32) ? "s_ashr_i32" : "s_lshr_b32";
                    break;
                case KILN_IR_OP_MIN:
                    ir_sb_printf(sb, "  %s %s, %s\n",
                                 in->type == KILN_IR_I32 ? "s_cmp_lt_i32" : "s_cmp_lt_u32", oa, ob);
                    ir_sb_printf(sb, "  s_cselect_b32 s%u, %s, %s\n", dst.reg, oa, ob);
                    clear_sgpr_dirty(c, dst.reg, 1);
                    mn = NULL;
                    break;
                case KILN_IR_OP_MAX:
                    ir_sb_printf(sb, "  %s %s, %s\n",
                                 in->type == KILN_IR_I32 ? "s_cmp_gt_i32" : "s_cmp_gt_u32", oa, ob);
                    ir_sb_printf(sb, "  s_cselect_b32 s%u, %s, %s\n", dst.reg, oa, ob);
                    clear_sgpr_dirty(c, dst.reg, 1);
                    mn = NULL;
                    break;
                default: break;
                }
                if (mn) {
                    ir_sb_printf(sb, "  %s s%u, %s, %s\n", mn, dst.reg, oa, ob);
                    clear_sgpr_dirty(c, dst.reg, 1);
                }
            } else {
                wait_vgpr_waw(c, dst.reg, 1);
                uint16_t va = ensure_vgpr(c, in->a, c->v_tmp0);
                uint16_t vb = ensure_vgpr(c, in->b, c->v_tmp1);
                if (in->op == KILN_IR_OP_DIV_F32) {
                    ir_sb_printf(sb, "  v_rcp_f32_e32 v%u, v%u\n", c->v_tmp2, vb);
                    ir_sb_printf(sb, "  v_mul_f32_e32 v%u, v%u, v%u\n", dst.reg, va, c->v_tmp2);
                } else if (in->op == KILN_IR_OP_SHL) {
                    ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, v%u, v%u\n", dst.reg, vb, va);
                } else if (in->op == KILN_IR_OP_SHR) {
                    ir_sb_printf(sb, "  %s v%u, v%u, v%u\n",
                                 in->type == KILN_IR_I32 ? "v_ashrrev_i32_e32" : "v_lshrrev_b32_e32",
                                 dst.reg, vb, va);
                } else if (in->op == KILN_IR_OP_MUL && in->type != KILN_IR_F32) {
                    ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n", dst.reg, va, vb);
                } else {
                    const char *mn = "v_add_nc_u32_e32";
                    if (in->type == KILN_IR_F32) {
                        if (in->op == KILN_IR_OP_ADD) mn = "v_add_f32_e32";
                        else if (in->op == KILN_IR_OP_SUB) mn = "v_sub_f32_e32";
                        else if (in->op == KILN_IR_OP_MUL) mn = "v_mul_f32_e32";
                        else if (in->op == KILN_IR_OP_MIN) mn = "v_min_f32_e32";
                        else if (in->op == KILN_IR_OP_MAX) mn = "v_max_f32_e32";
                    } else {
                        if (in->op == KILN_IR_OP_ADD) mn = "v_add_nc_u32_e32";
                        else if (in->op == KILN_IR_OP_SUB) mn = "v_sub_nc_u32_e32";
                        else if (in->op == KILN_IR_OP_AND) mn = "v_and_b32_e32";
                        else if (in->op == KILN_IR_OP_OR)  mn = "v_or_b32_e32";
                        else if (in->op == KILN_IR_OP_XOR) mn = "v_xor_b32_e32";
                        else if (in->op == KILN_IR_OP_MIN)
                            mn = in->type == KILN_IR_I32 ? "v_min_i32_e32" : "v_min_u32_e32";
                        else if (in->op == KILN_IR_OP_MAX)
                            mn = in->type == KILN_IR_I32 ? "v_max_i32_e32" : "v_max_u32_e32";
                    }
                    ir_sb_printf(sb, "  %s v%u, v%u, v%u\n", mn, dst.reg, va, vb);
                }
                clear_vgpr_dirty(c, dst.reg, 1);
            }
            break;
        }

        case KILN_IR_OP_FMA: {
            wait_val(c, in->a, 0);
            wait_val(c, in->b, 0);
            wait_val(c, in->c, 0);
            wait_vgpr_waw(c, dst.reg, 1);
            uint16_t va = ensure_vgpr(c, in->a, c->v_tmp0);
            uint16_t vb = ensure_vgpr(c, in->b, c->v_tmp1);
            uint16_t vc = ensure_vgpr(c, in->c, c->v_tmp2);
            ir_sb_printf(sb, "  v_fma_f32 v%u, v%u, v%u, v%u\n", dst.reg, va, vb, vc);
            clear_vgpr_dirty(c, dst.reg, 1);
            break;
        }

        case KILN_IR_OP_SELECT: {
            wait_val(c, in->a, 0);
            wait_val(c, in->b, 0);
            wait_val(c, in->c, 0);
            if (dst.bank == 's') {
                format_operand(c, in->a, oa);
                format_operand(c, in->b, ob);
                format_operand(c, in->c, oc);
                ir_sb_printf(sb, "  s_cmp_lg_u32 %s, 0\n", oa);
                ir_sb_printf(sb, "  s_cselect_b32 s%u, %s, %s\n", dst.reg, ob, oc);
                clear_sgpr_dirty(c, dst.reg, 1);
            } else {
                wait_vgpr_waw(c, dst.reg, 1);
                uint16_t vb = ensure_vgpr(c, in->b, c->v_tmp0);
                uint16_t vc = ensure_vgpr(c, in->c, c->v_tmp1);
                struct reg_loc cloc = c->locs[in->a];
                if (k->insts[in->a - 1u].scope == KILN_IR_UNIFORM) {
                    /* Broadcast uniform 0/1 bool to 32-bit mask (-1 or 0). */
                    ir_sb_printf(sb, "  s_cmp_lg_u32 s%u, 0\n", cloc.reg);
                    ir_sb_printf(sb, "  s_cselect_b32 s%u, -1, 0\n", c->s_tmp0);
                    ir_sb_printf(sb, "  v_cndmask_b32_e64 v%u, v%u, v%u, s%u\n",
                                 dst.reg, vc, vb, c->s_tmp0);
                } else {
                    /* Lane BOOL is already a 32-bit lane mask SGPR. */
                    ir_sb_printf(sb, "  v_cndmask_b32_e64 v%u, v%u, v%u, s%u\n",
                                 dst.reg, vc, vb, cloc.reg);
                }
                clear_vgpr_dirty(c, dst.reg, 1);
            }
            break;
        }

        case KILN_IR_OP_CMP_EQ:
        case KILN_IR_OP_CMP_NE:
        case KILN_IR_OP_CMP_LT:
        case KILN_IR_OP_CMP_LE:
        case KILN_IR_OP_CMP_GT:
        case KILN_IR_OP_CMP_GE: {
            wait_val(c, in->a, 0);
            wait_val(c, in->b, 0);
            enum kiln_ir_type ot = k->insts[in->a - 1u].type;
            if (ot == KILN_IR_U64 || ot == KILN_IR_I64) {
                uint16_t va = ensure_vgpr64(c, in->a, c->v_tmp0);
                uint16_t vb = ensure_vgpr64(c, in->b, c->v_tmp2);
                const char *sfx = (ot == KILN_IR_I64) ? "i64" : "u64";
                const char *cc = "eq";
                if (in->op == KILN_IR_OP_CMP_NE) cc = "ne";
                else if (in->op == KILN_IR_OP_CMP_LT) cc = "lt";
                else if (in->op == KILN_IR_OP_CMP_LE) cc = "le";
                else if (in->op == KILN_IR_OP_CMP_GT) cc = "gt";
                else if (in->op == KILN_IR_OP_CMP_GE) cc = "ge";
                ir_sb_printf(sb, "  v_cmp_%s_%s_e64 s%u, v[%u:%u], v[%u:%u]\n",
                             cc, sfx, dst.reg, va, (unsigned)(va + 1u),
                             vb, (unsigned)(vb + 1u));
                if (in->scope == KILN_IR_UNIFORM) {
                    ir_sb_append(sb, c->is_gfx12 ? "  s_wait_alu depctr_va_sdst(0)\n"
                                                 : "  s_waitcnt_depctr depctr_va_sdst(0)\n");
                    memset(c->valu_s_dirty, 0, sizeof(c->valu_s_dirty));
                    ir_sb_printf(sb, "  s_cmp_lg_u32 s%u, 0\n", dst.reg);
                    ir_sb_printf(sb, "  s_cselect_b32 s%u, 1, 0\n", dst.reg);
                    clear_sgpr_dirty(c, dst.reg, 1);
                } else {
                    clear_sgpr_dirty(c, dst.reg, 1);
                    c->valu_s_dirty[dst.reg] = 1;
                }
            } else if (in->scope == KILN_IR_UNIFORM && ot != KILN_IR_F32) {
                format_operand(c, in->a, oa);
                format_operand(c, in->b, ob);
                const char *sfx = (ot == KILN_IR_I32) ? "i32" : "u32";
                const char *cc = "eq";
                if (in->op == KILN_IR_OP_CMP_NE) cc = "lg";
                else if (in->op == KILN_IR_OP_CMP_LT) cc = "lt";
                else if (in->op == KILN_IR_OP_CMP_LE) cc = "le";
                else if (in->op == KILN_IR_OP_CMP_GT) cc = "gt";
                else if (in->op == KILN_IR_OP_CMP_GE) cc = "ge";
                ir_sb_printf(sb, "  s_cmp_%s_%s %s, %s\n", cc, sfx, oa, ob);
                ir_sb_printf(sb, "  s_cselect_b32 s%u, 1, 0\n", dst.reg);
                clear_sgpr_dirty(c, dst.reg, 1);
            } else {
                uint16_t va = ensure_vgpr(c, in->a, c->v_tmp0);
                uint16_t vb = ensure_vgpr(c, in->b, c->v_tmp1);
                const char *sfx = (ot == KILN_IR_F32) ? "f32"
                                  : (ot == KILN_IR_I32 ? "i32" : "u32");
                const char *cc = "eq";
                if (in->op == KILN_IR_OP_CMP_NE) cc = (ot == KILN_IR_F32) ? "neq" : "ne";
                else if (in->op == KILN_IR_OP_CMP_LT) cc = "lt";
                else if (in->op == KILN_IR_OP_CMP_LE) cc = "le";
                else if (in->op == KILN_IR_OP_CMP_GT) cc = "gt";
                else if (in->op == KILN_IR_OP_CMP_GE) cc = "ge";
                ir_sb_printf(sb, "  v_cmp_%s_%s_e64 s%u, v%u, v%u\n", cc, sfx, dst.reg, va, vb);
                clear_sgpr_dirty(c, dst.reg, 1);
                c->valu_s_dirty[dst.reg] = 1;
            }
            break;
        }

        case KILN_IR_OP_LOAD_GLOBAL: {
            const struct ir_param *p = &k->params[k->insts[in->a - 1u].imm_u32];
            uint32_t eb = ir_type_bytes(p->elem_type);
            wait_val(c, in->a, 1);
            wait_val(c, in->b, 1);
            struct reg_loc ploc = c->locs[in->a];
            if (dst.bank == 's' && eb == 4u && !is_idx64(k, in->b)) {
                struct reg_loc iloc = c->locs[in->b];
                ir_sb_printf(sb, "  s_lshl_b32 s%u, s%u, 2\n", c->s_tmp0, iloc.reg);
                ir_sb_printf(sb, "  s_load_b32 s%u, s[%u:%u], s%u\n",
                             dst.reg, ploc.reg, (unsigned)(ploc.reg + 1u), c->s_tmp0);
                c->lgkm_s_dirty[dst.reg] = 1;
                c->valu_s_dirty[dst.reg] = 0;
            } else {
                const char *mn = "global_load_b32";
                if (eb == 1u) mn = (p->elem_type == KILN_IR_I8) ? "global_load_i8" : "global_load_u8";
                else if (eb == 2u) mn = "global_load_u16";
                else if (eb == 8u) mn = "global_load_b64";
                if (is_idx64(k, in->b)) {
                    emit_global_addr64(c, ploc, in->b, eb);
                    push_vmcnt(c, dst.reg, (uint16_t)(dst.reg + dst.width - 1u));
                    if (dst.width == 2u) {
                        ir_sb_printf(sb, "  %s v[%u:%u], v[%u:%u], off\n",
                                     mn, dst.reg, (unsigned)(dst.reg + 1u), c->v_tmp0, c->v_tmp1);
                    } else {
                        ir_sb_printf(sb, "  %s v%u, v[%u:%u], off\n",
                                     mn, dst.reg, c->v_tmp0, c->v_tmp1);
                    }
                } else {
                    emit_global_byte_offset(c, in->b, eb, c->v_tmp0);
                    push_vmcnt(c, dst.reg, (uint16_t)(dst.reg + dst.width - 1u));
                    if (dst.width == 2u) {
                        ir_sb_printf(sb, "  %s v[%u:%u], v%u, s[%u:%u]\n",
                                     mn, dst.reg, (unsigned)(dst.reg + 1u), c->v_tmp0,
                                     ploc.reg, (unsigned)(ploc.reg + 1u));
                    } else {
                        ir_sb_printf(sb, "  %s v%u, v%u, s[%u:%u]\n",
                                     mn, dst.reg, c->v_tmp0, ploc.reg, (unsigned)(ploc.reg + 1u));
                    }
                }
            }
            break;
        }

        case KILN_IR_OP_STORE_GLOBAL: {
            const struct ir_param *p = &k->params[k->insts[in->a - 1u].imm_u32];
            uint32_t eb = ir_type_bytes(p->elem_type);
            wait_val(c, in->a, 1);
            wait_val(c, in->b, 0);
            wait_val(c, in->c, 0);
            struct reg_loc ploc = c->locs[in->a];
            const char *mn = (eb == 1u) ? "global_store_b8"
                             : (eb == 2u ? "global_store_b16"
                                : (eb == 8u ? "global_store_b64" : "global_store_b32"));
            if (is_idx64(k, in->b)) {
                emit_global_addr64(c, ploc, in->b, eb);
                if (eb == 8u) {
                    uint16_t vv = ensure_vgpr64(c, in->c, c->v_tmp2);
                    ir_sb_printf(sb, "  %s v[%u:%u], v[%u:%u], off\n",
                                 mn, c->v_tmp0, c->v_tmp1, vv, (unsigned)(vv + 1u));
                } else {
                    uint16_t vv = ensure_vgpr(c, in->c, c->v_tmp2);
                    ir_sb_printf(sb, "  %s v[%u:%u], v%u, off\n",
                                 mn, c->v_tmp0, c->v_tmp1, vv);
                }
            } else {
                emit_global_byte_offset(c, in->b, eb, c->v_tmp0);
                if (eb == 8u) {
                    uint16_t vv = ensure_vgpr64(c, in->c, c->v_tmp2);
                    ir_sb_printf(sb, "  %s v%u, v[%u:%u], s[%u:%u]\n",
                                 mn, c->v_tmp0, vv, (unsigned)(vv + 1u),
                                 ploc.reg, (unsigned)(ploc.reg + 1u));
                } else {
                    uint16_t vv = ensure_vgpr(c, in->c, c->v_tmp1);
                    ir_sb_printf(sb, "  %s v%u, v%u, s[%u:%u]\n",
                                 mn, c->v_tmp0, vv, ploc.reg, (unsigned)(ploc.reg + 1u));
                }
            }
            c->vscnt_dirty = 1;
            break;
        }

        case KILN_IR_OP_LOAD_GLOBAL_V4: {
            const struct ir_param *p = &k->params[k->insts[in->a - 1u].imm_u32];
            uint32_t eb = ir_type_bytes(p->elem_type);
            wait_val(c, in->a, 1);
            wait_val(c, in->b, 0);
            struct reg_loc ploc = c->locs[in->a];
            if (is_idx64(k, in->b)) {
                emit_global_addr64(c, ploc, in->b, eb);
                push_vmcnt(c, dst.reg, (uint16_t)(dst.reg + 3u));
                ir_sb_printf(sb, "  global_load_b128 v[%u:%u], v[%u:%u], off\n",
                             dst.reg, (unsigned)(dst.reg + 3u), c->v_tmp0, c->v_tmp1);
            } else {
                emit_global_byte_offset(c, in->b, eb, c->v_tmp0);
                push_vmcnt(c, dst.reg, (uint16_t)(dst.reg + 3u));
                ir_sb_printf(sb, "  global_load_b128 v[%u:%u], v%u, s[%u:%u]\n",
                             dst.reg, (unsigned)(dst.reg + 3u), c->v_tmp0,
                             ploc.reg, (unsigned)(ploc.reg + 1u));
            }
            break;
        }

        case KILN_IR_OP_STORE_GLOBAL_V4: {
            const struct ir_param *p = &k->params[k->insts[in->a - 1u].imm_u32];
            uint32_t eb = ir_type_bytes(p->elem_type);
            wait_val(c, in->a, 1);
            wait_val(c, in->b, 0);
            wait_val(c, in->c, 0);
            struct reg_loc ploc = c->locs[in->a];
            struct reg_loc vloc = c->locs[in->c];
            if (is_idx64(k, in->b)) {
                emit_global_addr64(c, ploc, in->b, eb);
                ir_sb_printf(sb, "  global_store_b128 v[%u:%u], v[%u:%u], off\n",
                             c->v_tmp0, c->v_tmp1, vloc.reg, (unsigned)(vloc.reg + 3u));
            } else {
                emit_global_byte_offset(c, in->b, eb, c->v_tmp0);
                ir_sb_printf(sb, "  global_store_b128 v%u, v[%u:%u], s[%u:%u]\n",
                             c->v_tmp0, vloc.reg, (unsigned)(vloc.reg + 3u),
                             ploc.reg, (unsigned)(ploc.reg + 1u));
            }
            c->vscnt_dirty = 1;
            break;
        }

        case KILN_IR_OP_LOAD_SHARED: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            uint32_t eb = ir_type_bytes(sh->elem_type);
            wait_val(c, in->a, 0);
            wait_vgpr_waw(c, dst.reg, 1);
            emit_global_byte_offset(c, in->a, eb, c->v_tmp0);
            if (sh->byte_offset) {
                ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, %u, v%u\n",
                             c->v_tmp0, sh->byte_offset, c->v_tmp0);
            }
            const char *mn = (eb == 1u)
                                 ? (sh->elem_type == KILN_IR_I8 ? "ds_load_i8" : "ds_load_u8")
                                 : (eb == 2u ? "ds_load_u16" : "ds_load_b32");
            ir_sb_printf(sb, "  %s v%u, v%u\n", mn, dst.reg, c->v_tmp0);
            c->lgkm_v_dirty[dst.reg] = 1;
            break;
        }

        case KILN_IR_OP_STORE_SHARED: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            uint32_t eb = ir_type_bytes(sh->elem_type);
            wait_val(c, in->a, 0);
            wait_val(c, in->b, 0);
            emit_global_byte_offset(c, in->a, eb, c->v_tmp0);
            if (sh->byte_offset) {
                ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, %u, v%u\n",
                             c->v_tmp0, sh->byte_offset, c->v_tmp0);
            }
            uint16_t vv = ensure_vgpr(c, in->b, c->v_tmp1);
            const char *mn = (eb == 1u) ? "ds_store_b8"
                             : (eb == 2u ? "ds_store_b16" : "ds_store_b32");
            ir_sb_printf(sb, "  %s v%u, v%u\n", mn, c->v_tmp0, vv);
            break;
        }

        case KILN_IR_OP_LOAD_SHARED_V4: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            uint32_t eb = ir_type_bytes(sh->elem_type);
            wait_val(c, in->a, 0);
            wait_vgpr_waw(c, dst.reg, 4);
            emit_global_byte_offset(c, in->a, eb, c->v_tmp0);
            if (sh->byte_offset) {
                ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, %u, v%u\n",
                             c->v_tmp0, sh->byte_offset, c->v_tmp0);
            }
            ir_sb_printf(sb, "  ds_load_b128 v[%u:%u], v%u\n",
                         dst.reg, (unsigned)(dst.reg + 3u), c->v_tmp0);
            for (uint8_t r = 0; r < 4u; ++r) c->lgkm_v_dirty[dst.reg + r] = 1;
            break;
        }

        case KILN_IR_OP_STORE_SHARED_V4: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            uint32_t eb = ir_type_bytes(sh->elem_type);
            wait_val(c, in->a, 0);
            wait_val(c, in->b, 0);
            emit_global_byte_offset(c, in->a, eb, c->v_tmp0);
            if (sh->byte_offset) {
                ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, %u, v%u\n",
                             c->v_tmp0, sh->byte_offset, c->v_tmp0);
            }
            struct reg_loc vloc = c->locs[in->b];
            ir_sb_printf(sb, "  ds_store_b128 v%u, v[%u:%u]\n",
                         c->v_tmp0, vloc.reg, (unsigned)(vloc.reg + 3u));
            break;
        }

        case KILN_IR_OP_VEC4_MAKE: {
            kiln_ir_val lanes[4] = { in->a, in->b, in->c, in->d };
            for (int li = 0; li < 4; ++li) wait_val(c, lanes[li], 0);
            wait_vgpr_waw(c, dst.reg, 4);
            /* Stage through v_tmp0..v_tmp3 so source/destination overlap is always safe. */
            uint16_t tmps[4] = { c->v_tmp0, c->v_tmp1, c->v_tmp2, c->v_tmp3 };
            for (int li = 0; li < 4; ++li) {
                struct reg_loc ll = c->locs[lanes[li]];
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n", tmps[li], ll.bank, ll.reg);
            }
            for (int li = 0; li < 4; ++li) {
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n",
                             (unsigned)(dst.reg + (unsigned)li), tmps[li]);
            }
            clear_vgpr_dirty(c, dst.reg, 4);
            break;
        }

        case KILN_IR_OP_VEC4_EXTRACT: {
            wait_val(c, in->a, 0);
            wait_vgpr_waw(c, dst.reg, 1);
            struct reg_loc vloc = c->locs[in->a];
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n",
                         dst.reg, (unsigned)(vloc.reg + in->imm_u32));
            clear_vgpr_dirty(c, dst.reg, 1);
            break;
        }

        case KILN_IR_OP_ATOMIC_ADD_U32: {
            wait_val(c, in->a, 1);
            wait_val(c, in->b, 0);
            wait_val(c, in->c, 0);
            struct reg_loc ploc = c->locs[in->a];
            if (is_idx64(k, in->b)) {
                emit_global_addr64(c, ploc, in->b, 4u);
                uint16_t vv = ensure_vgpr(c, in->c, c->v_tmp2);
                push_vmcnt(c, dst.reg, dst.reg);
                ir_sb_printf(sb, "  global_atomic_add_u32 v%u, v[%u:%u], v%u, off %s\n",
                             dst.reg, c->v_tmp0, c->v_tmp1, vv,
                             c->is_gfx12 ? "th:TH_ATOMIC_RETURN scope:SCOPE_DEV" : "glc");
            } else {
                emit_global_byte_offset(c, in->b, 4u, c->v_tmp0);
                uint16_t vv = ensure_vgpr(c, in->c, c->v_tmp1);
                push_vmcnt(c, dst.reg, dst.reg);
                ir_sb_printf(sb, "  global_atomic_add_u32 v%u, v%u, v%u, s[%u:%u] %s\n",
                             dst.reg, c->v_tmp0, vv, ploc.reg, (unsigned)(ploc.reg + 1u),
                             c->is_gfx12 ? "th:TH_ATOMIC_RETURN scope:SCOPE_DEV" : "glc");
            }
            c->vscnt_dirty = 1;
            break;
        }

        case KILN_IR_OP_BARRIER:
            flush_all_waits(c, 1);
            if (c->is_gfx12) {
                ir_sb_append(sb, "  s_wait_dscnt 0\n");
                ir_sb_append(sb, "  s_barrier_signal -1\n");
                ir_sb_append(sb, "  s_barrier_wait -1\n");
            } else {
                ir_sb_append(sb, "  s_waitcnt lgkmcnt(0)\n");
                ir_sb_append(sb, "  s_barrier\n");
            }
            break;

        case KILN_IR_OP_WAVE_SHUFFLE: {
            /* ds_bpermute_b32 takes byte lane index (lane * 4) + lgkmcnt(0). */
            wait_val(c, in->a, 0);
            wait_val(c, in->b, 0);
            wait_vgpr_waw(c, dst.reg, 1);
            uint16_t vv = ensure_vgpr(c, in->a, c->v_tmp0);
            uint16_t vl = ensure_vgpr(c, in->b, c->v_tmp1);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp1, vl);
            ir_sb_printf(sb, "  ds_bpermute_b32 v%u, v%u, v%u\n", dst.reg, c->v_tmp1, vv);
            c->lgkm_v_dirty[dst.reg] = 1;
            break;
        }

        case KILN_IR_OP_WAVE_REDUCE_SUM:
        case KILN_IR_OP_WAVE_REDUCE_MAX: {
            /* Safe under partial EXEC and 2D/3D workgroups via v_mbcnt_lo_u32_b32. */
            wait_val(c, in->a, 0);
            wait_vgpr_waw(c, dst.reg, 1);
            uint16_t va = ensure_vgpr(c, in->a, c->v_tmp2);
            uint32_t ident = (in->op == KILN_IR_OP_WAVE_REDUCE_SUM) ? 0x00000000u : 0xff800000u;
            const char *rop = (in->op == KILN_IR_OP_WAVE_REDUCE_SUM)
                                  ? "v_add_f32_e32" : "v_max_f32_e32";
            ir_sb_printf(sb, "  s_mov_b32 s%u, exec_lo\n", c->s_tmp0);
            ir_sb_append(sb, "  s_mov_b32 exec_lo, -1\n");
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0x%x\n", c->v_tmp0, ident);
            ir_sb_printf(sb, "  v_mbcnt_lo_u32_b32 v%u, -1, 0\n", c->v_tmp3);
            ir_sb_printf(sb, "  s_mov_b32 exec_lo, s%u\n", c->s_tmp0);
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", c->v_tmp0, va);
            ir_sb_append(sb, "  s_mov_b32 exec_lo, -1\n");
            static const uint32_t steps[5] = { 16u, 8u, 4u, 2u, 1u };
            for (int st = 0; st < 5; ++st) {
                ir_sb_printf(sb, "  v_xor_b32_e32 v%u, %u, v%u\n", c->v_tmp1, steps[st], c->v_tmp3);
                ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp1, c->v_tmp1);
                ir_sb_printf(sb, "  ds_bpermute_b32 v%u, v%u, v%u\n", c->v_tmp2, c->v_tmp1, c->v_tmp0);
                ir_sb_append(sb, c->is_gfx12 ? "  s_wait_dscnt 0\n" : "  s_waitcnt lgkmcnt(0)\n");
                ir_sb_printf(sb, "  %s v%u, v%u, v%u\n", rop, c->v_tmp0, c->v_tmp0, c->v_tmp2);
            }
            ir_sb_printf(sb, "  s_mov_b32 exec_lo, s%u\n", c->s_tmp0);
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", dst.reg, c->v_tmp0);
            memset(c->lgkm_v_dirty, 0, sizeof(c->lgkm_v_dirty));
            memset(c->lgkm_s_dirty, 0, sizeof(c->lgkm_s_dirty));
            clear_vgpr_dirty(c, dst.reg, 1);
            break;
        }

        case KILN_IR_OP_DOT2_F32_F16:
        case KILN_IR_OP_DOT2_F32_BF16:
        case KILN_IR_OP_DOT4_I32_I8:
        case KILN_IR_OP_DOT4_U32_U8: {
            wait_val(c, in->a, 0);
            wait_val(c, in->b, 0);
            wait_val(c, in->c, 0);
            wait_vgpr_waw(c, dst.reg, 1);
            uint16_t va = ensure_vgpr(c, in->a, c->v_tmp0);
            uint16_t vb = ensure_vgpr(c, in->b, c->v_tmp1);
            uint16_t vc = ensure_vgpr(c, in->c, c->v_tmp2);
            if (in->op == KILN_IR_OP_DOT2_F32_F16) {
                ir_sb_printf(sb, "  v_dot2_f32_f16 v%u, v%u, v%u, v%u\n", dst.reg, va, vb, vc);
            } else if (in->op == KILN_IR_OP_DOT2_F32_BF16) {
                ir_sb_printf(sb, "  v_dot2_f32_bf16 v%u, v%u, v%u, v%u\n", dst.reg, va, vb, vc);
            } else if (in->op == KILN_IR_OP_DOT4_I32_I8) {
                /* CTO Condition 1: neg_lo:[1,1,0] sets S0=1,S1=1 for signed int8 dot product. */
                ir_sb_printf(sb, "  v_dot4_i32_iu8 v%u, v%u, v%u, v%u neg_lo:[1,1,0]\n",
                             dst.reg, va, vb, vc);
            } else {
                ir_sb_printf(sb, "  v_dot4_u32_u8 v%u, v%u, v%u, v%u\n", dst.reg, va, vb, vc);
            }
            clear_vgpr_dirty(c, dst.reg, 1);
            break;
        }

        case KILN_IR_OP_FRAG_ZERO_F32X8:
        case KILN_IR_OP_FRAG_ZERO_I32X8:
            wait_vgpr_waw(c, dst.reg, 8);
            for (uint8_t r = 0; r < 8u; ++r) {
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, 0\n", (unsigned)(dst.reg + r));
            }
            clear_vgpr_dirty(c, dst.reg, 8);
            break;

        case KILN_IR_OP_FRAG_SPLAT_F16X16: {
            uint8_t fw = c->is_gfx12 ? 4u : 8u;
            wait_val(c, in->a, 0);
            wait_vgpr_waw(c, dst.reg, fw);
            uint16_t va = ensure_vgpr(c, in->a, c->v_tmp0);
            ir_sb_printf(sb, "  v_cvt_pk_rtz_f16_f32_e32 v%u, v%u, v%u\n",
                         c->v_tmp1, va, va);
            for (uint8_t r = 0; r < fw; ++r) {
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", (unsigned)(dst.reg + r), c->v_tmp1);
            }
            clear_vgpr_dirty(c, dst.reg, fw);
            break;
        }

        case KILN_IR_OP_FRAG_SPLAT_BF16X16: {
            /* Pack two RNE bf16 halves into each dword (bf | (bf << 16)). */
            uint8_t fw = c->is_gfx12 ? 4u : 8u;
            wait_val(c, in->a, 0);
            wait_vgpr_waw(c, dst.reg, fw);
            uint16_t va = ensure_vgpr(c, in->a, c->v_tmp0);
            ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 16, v%u\n", c->v_tmp1, va);
            ir_sb_printf(sb, "  v_and_b32_e32 v%u, 1, v%u\n", c->v_tmp1, c->v_tmp1);
            ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, 0x7fff, v%u\n", c->v_tmp1, c->v_tmp1);
            ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, v%u, v%u\n", c->v_tmp1, va, c->v_tmp1);
            ir_sb_printf(sb, "  v_and_b32_e32 v%u, 0xffff0000, v%u\n", c->v_tmp2, c->v_tmp1);
            ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 16, v%u\n", c->v_tmp1, c->v_tmp1);
            ir_sb_printf(sb, "  v_or_b32_e32 v%u, v%u, v%u\n", c->v_tmp1, c->v_tmp1, c->v_tmp2);
            for (uint8_t r = 0; r < fw; ++r) {
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", (unsigned)(dst.reg + r), c->v_tmp1);
            }
            clear_vgpr_dirty(c, dst.reg, fw);
            break;
        }

        case KILN_IR_OP_FRAG_LOAD_F16X16: {
            /* GFX11: 16 f16/bf16 elems (2x global_load_b128) at base + (lane & 15) * stride.
             * GFX12:  8 f16/bf16 elems (1x global_load_b128) at base + (lane & 15) * stride + (lane >> 4) * 8. */
            wait_val(c, in->a, 1);
            wait_val(c, in->b, 0);
            wait_val(c, in->c, 0);
            struct reg_loc ploc = c->locs[in->a];
            uint16_t vbase = ensure_vgpr(c, in->b, c->v_tmp0);
            uint16_t vstride = ensure_vgpr(c, in->c, c->v_tmp1);
            ir_sb_printf(sb, "  v_mbcnt_lo_u32_b32 v%u, -1, 0\n", c->v_tmp2);
            if (c->is_gfx12) {
                ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 4, v%u\n", c->v_tmp3, c->v_tmp2);
                ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 3, v%u\n", c->v_tmp3, c->v_tmp3);
            }
            ir_sb_printf(sb, "  v_and_b32_e32 v%u, 15, v%u\n", c->v_tmp2, c->v_tmp2);
            ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n", c->v_tmp2, c->v_tmp2, vstride);
            if (c->is_gfx12) {
                ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, v%u, v%u\n", c->v_tmp2, c->v_tmp2, c->v_tmp3);
            }
            ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, v%u, v%u\n", c->v_tmp0, vbase, c->v_tmp2);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 1, v%u\n", c->v_tmp0, c->v_tmp0);
            push_vmcnt(c, dst.reg, (uint16_t)(dst.reg + 3u));
            ir_sb_printf(sb, "  global_load_b128 v[%u:%u], v%u, s[%u:%u]\n",
                         dst.reg, (unsigned)(dst.reg + 3u), c->v_tmp0,
                         ploc.reg, (unsigned)(ploc.reg + 1u));
            if (!c->is_gfx12) {
                push_vmcnt(c, (uint16_t)(dst.reg + 4u), (uint16_t)(dst.reg + 7u));
                ir_sb_printf(sb, "  global_load_b128 v[%u:%u], v%u, s[%u:%u] offset:16\n",
                             (unsigned)(dst.reg + 4u), (unsigned)(dst.reg + 7u), c->v_tmp0,
                             ploc.reg, (unsigned)(ploc.reg + 1u));
            }
            break;
        }

        case KILN_IR_OP_FRAG_LOAD_SHARED_F16X16: {
            const struct ir_shared *sh = &k->shared[in->imm_u32];
            uint8_t fw = c->is_gfx12 ? 4u : 8u;
            wait_val(c, in->a, 0);
            wait_val(c, in->b, 0);
            wait_vgpr_waw(c, dst.reg, fw);
            uint16_t vbase = ensure_vgpr(c, in->a, c->v_tmp0);
            uint16_t vstride = ensure_vgpr(c, in->b, c->v_tmp1);
            ir_sb_printf(sb, "  v_mbcnt_lo_u32_b32 v%u, -1, 0\n", c->v_tmp2);
            if (c->is_gfx12) {
                ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 4, v%u\n", c->v_tmp3, c->v_tmp2);
                ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 3, v%u\n", c->v_tmp3, c->v_tmp3);
            }
            ir_sb_printf(sb, "  v_and_b32_e32 v%u, 15, v%u\n", c->v_tmp2, c->v_tmp2);
            ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n", c->v_tmp2, c->v_tmp2, vstride);
            if (c->is_gfx12) {
                ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, v%u, v%u\n", c->v_tmp2, c->v_tmp2, c->v_tmp3);
            }
            ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, v%u, v%u\n", c->v_tmp0, vbase, c->v_tmp2);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 1, v%u\n", c->v_tmp0, c->v_tmp0);
            if (sh->byte_offset) {
                ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, %u, v%u\n",
                             c->v_tmp0, sh->byte_offset, c->v_tmp0);
            }
            ir_sb_printf(sb, "  ds_load_b128 v[%u:%u], v%u\n",
                         dst.reg, (unsigned)(dst.reg + 3u), c->v_tmp0);
            if (!c->is_gfx12) {
                ir_sb_printf(sb, "  ds_load_b128 v[%u:%u], v%u offset:16\n",
                             (unsigned)(dst.reg + 4u), (unsigned)(dst.reg + 7u), c->v_tmp0);
            }
            for (uint8_t r = 0; r < fw; ++r) c->lgkm_v_dirty[dst.reg + r] = 1;
            break;
        }

        case KILN_IR_OP_FRAG_STORE_F32X8: {
            /* GFX11 wave32 WMMA C/D layout:
             *   col = wave_lane & 15, row(r) = 2 * r + (wave_lane >> 4), r in 0..7.
             * GFX12 wave32 WMMA C/D layout:
             *   col = wave_lane & 15, row(r) = 8 * (wave_lane >> 4) + r, r in 0..7. */
            wait_val(c, in->a, 1);
            wait_val(c, in->b, 0);
            wait_val(c, in->c, 0);
            wait_val(c, in->d, 0);
            struct reg_loc ploc = c->locs[in->a];
            struct reg_loc floc = c->locs[in->d];
            uint16_t vbase = ensure_vgpr(c, in->b, c->v_tmp0);
            uint16_t vstride = ensure_vgpr(c, in->c, c->v_tmp1);
            ir_sb_printf(sb, "  v_mbcnt_lo_u32_b32 v%u, -1, 0\n", c->v_tmp2);
            ir_sb_printf(sb, "  v_lshrrev_b32_e32 v%u, 4, v%u\n", c->v_tmp3, c->v_tmp2);
            if (c->is_gfx12) {
                ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 3, v%u\n", c->v_tmp3, c->v_tmp3);
            }
            ir_sb_printf(sb, "  v_and_b32_e32 v%u, 15, v%u\n", c->v_tmp2, c->v_tmp2);
            ir_sb_printf(sb, "  v_mul_lo_u32 v%u, v%u, v%u\n", c->v_tmp3, c->v_tmp3, vstride);
            ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, v%u, v%u\n", c->v_tmp2, c->v_tmp2, c->v_tmp3);
            ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, v%u, v%u\n", c->v_tmp0, vbase, c->v_tmp2);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, 2, v%u\n", c->v_tmp0, c->v_tmp0);
            ir_sb_printf(sb, "  v_lshlrev_b32_e32 v%u, %u, v%u\n",
                         c->v_tmp1, c->is_gfx12 ? 2u : 3u, vstride);
            for (uint8_t r = 0; r < 8u; ++r) {
                ir_sb_printf(sb, "  global_store_b32 v%u, v%u, s[%u:%u]\n",
                             c->v_tmp0, (unsigned)(floc.reg + r),
                             ploc.reg, (unsigned)(ploc.reg + 1u));
                if (r < 7u) {
                    ir_sb_printf(sb, "  v_add_nc_u32_e32 v%u, v%u, v%u\n",
                                 c->v_tmp0, c->v_tmp0, c->v_tmp1);
                }
            }
            c->vscnt_dirty = 1;
            break;
        }

        case KILN_IR_OP_FRAG_EXTRACT_F32:
        case KILN_IR_OP_FRAG_EXTRACT_I32: {
            wait_val(c, in->a, 0);
            wait_vgpr_waw(c, dst.reg, 1);
            struct reg_loc floc = c->locs[in->a];
            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n",
                         dst.reg, (unsigned)(floc.reg + in->imm_u32));
            clear_vgpr_dirty(c, dst.reg, 1);
            break;
        }

        case KILN_IR_OP_WMMA_F32_16X16X16:
        case KILN_IR_OP_WMMA_F32_16X16X16_BF16: {
            uint8_t ab_last = c->is_gfx12 ? 3u : 7u;
            wait_val(c, in->a, 0);
            wait_val(c, in->b, 0);
            wait_val(c, in->c, 0);
            wait_vgpr_waw(c, dst.reg, 8);
            struct reg_loc la = c->locs[in->a];
            struct reg_loc lb = c->locs[in->b];
            struct reg_loc lc = c->locs[in->c];
            const char *mn = (in->op == KILN_IR_OP_WMMA_F32_16X16X16_BF16)
                                 ? "v_wmma_f32_16x16x16_bf16"
                                 : "v_wmma_f32_16x16x16_f16";
            ir_sb_printf(sb, "  %s v[%u:%u], v[%u:%u], v[%u:%u], v[%u:%u]\n", mn,
                         dst.reg, (unsigned)(dst.reg + 7u),
                         la.reg, (unsigned)(la.reg + ab_last),
                         lb.reg, (unsigned)(lb.reg + ab_last),
                         lc.reg, (unsigned)(lc.reg + 7u));
            clear_vgpr_dirty(c, dst.reg, 8);
            break;
        }

        case KILN_IR_OP_WMMA_I32_16X16X16_IU8: {
            uint8_t ab_last = c->is_gfx12 ? 1u : 3u;
            wait_val(c, in->a, 0);
            wait_val(c, in->b, 0);
            wait_val(c, in->c, 0);
            wait_vgpr_waw(c, dst.reg, 8);
            struct reg_loc la = c->locs[in->a];
            struct reg_loc lb = c->locs[in->b];
            struct reg_loc lc = c->locs[in->c];
            /* RDNA3/3.5 VOP3P WMMA iu8: neg_lo[0]=src0_signed, neg_lo[1]=src1_signed. */
            unsigned a_s = (in->imm_u32 & 1u) ? 1u : 0u;
            unsigned b_s = (in->imm_u32 & 2u) ? 1u : 0u;
            ir_sb_printf(sb, "  v_wmma_i32_16x16x16_iu8 v[%u:%u], v[%u:%u], v[%u:%u], v[%u:%u] neg_lo:[%u,%u,0]\n",
                         dst.reg, (unsigned)(dst.reg + 7u),
                         la.reg, (unsigned)(la.reg + ab_last),
                         lb.reg, (unsigned)(lb.reg + ab_last),
                         lc.reg, (unsigned)(lc.reg + 7u),
                         a_s, b_s);
            clear_vgpr_dirty(c, dst.reg, 8);
            break;
        }

        case KILN_IR_OP_SLOT_ALLOC:
            if (in->a) {
                wait_val(c, in->a, 0);
                struct reg_loc sloc = c->locs[in->a];
                if (dst.width > 1u) {
                    if (dst.bank == 's') {
                        for (uint8_t r = 0; r < dst.width; ++r) {
                            ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n",
                                         (unsigned)(dst.reg + r), (unsigned)(sloc.reg + r));
                        }
                        clear_sgpr_dirty(c, dst.reg, dst.width);
                    } else {
                        wait_vgpr_waw(c, dst.reg, dst.width);
                        for (uint8_t r = 0; r < dst.width; ++r) {
                            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n",
                                         (unsigned)(dst.reg + r), sloc.bank,
                                         (unsigned)(sloc.reg + r));
                        }
                        clear_vgpr_dirty(c, dst.reg, dst.width);
                    }
                } else if (dst.bank == 's') {
                    format_operand(c, in->a, oa);
                    ir_sb_printf(sb, "  s_mov_b32 s%u, %s\n", dst.reg, oa);
                    clear_sgpr_dirty(c, dst.reg, 1);
                } else {
                    wait_vgpr_waw(c, dst.reg, 1);
                    uint16_t va = ensure_vgpr(c, in->a, c->v_tmp0);
                    ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", dst.reg, va);
                    clear_vgpr_dirty(c, dst.reg, 1);
                }
            }
            break;

        case KILN_IR_OP_SLOT_LOAD: {
            wait_val(c, in->a, 0);
            struct reg_loc sloc = c->locs[in->a];
            if (dst.width > 1u) {
                if (dst.bank == 's') {
                    for (uint8_t r = 0; r < dst.width; ++r) {
                        ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n",
                                     (unsigned)(dst.reg + r), (unsigned)(sloc.reg + r));
                    }
                    clear_sgpr_dirty(c, dst.reg, dst.width);
                } else {
                    wait_vgpr_waw(c, dst.reg, dst.width);
                    for (uint8_t r = 0; r < dst.width; ++r) {
                        ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n",
                                     (unsigned)(dst.reg + r), sloc.bank, (unsigned)(sloc.reg + r));
                    }
                    clear_vgpr_dirty(c, dst.reg, dst.width);
                }
            } else if (dst.bank == 's') {
                ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n", dst.reg, sloc.reg);
                clear_sgpr_dirty(c, dst.reg, 1);
            } else {
                wait_vgpr_waw(c, dst.reg, 1);
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n", dst.reg, sloc.bank, sloc.reg);
                clear_vgpr_dirty(c, dst.reg, 1);
            }
            break;
        }

        case KILN_IR_OP_SLOT_STORE: {
            wait_val(c, in->b, 0);
            struct reg_loc sloc = c->locs[in->a];
            struct reg_loc vloc = c->locs[in->b];
            if (sloc.width > 1u) {
                if (sloc.bank == 's') {
                    if (sloc.bank != vloc.bank || sloc.reg != vloc.reg) {
                        for (uint8_t r = 0; r < sloc.width; ++r) {
                            ir_sb_printf(sb, "  s_mov_b32 s%u, s%u\n",
                                         (unsigned)(sloc.reg + r), (unsigned)(vloc.reg + r));
                        }
                    }
                    clear_sgpr_dirty(c, sloc.reg, sloc.width);
                } else {
                    wait_vgpr_waw(c, sloc.reg, sloc.width);
                    if (sloc.bank != vloc.bank || sloc.reg != vloc.reg) {
                        for (uint8_t r = 0; r < sloc.width; ++r) {
                            ir_sb_printf(sb, "  v_mov_b32_e32 v%u, %c%u\n",
                                         (unsigned)(sloc.reg + r), vloc.bank,
                                         (unsigned)(vloc.reg + r));
                        }
                    }
                    clear_vgpr_dirty(c, sloc.reg, sloc.width);
                }
            } else if (sloc.bank == 's') {
                format_operand(c, in->b, ob);
                ir_sb_printf(sb, "  s_mov_b32 s%u, %s\n", sloc.reg, ob);
                clear_sgpr_dirty(c, sloc.reg, 1);
            } else {
                wait_vgpr_waw(c, sloc.reg, 1);
                uint16_t vb = ensure_vgpr(c, in->b, c->v_tmp0);
                ir_sb_printf(sb, "  v_mov_b32_e32 v%u, v%u\n", sloc.reg, vb);
                clear_vgpr_dirty(c, sloc.reg, 1);
            }
            break;
        }

        /* ---- Structured Control Flow (CTO Condition 1: break_mask & cont_mask) ---- */
        case KILN_IR_OP_IF_BEGIN: {
            /* Drain outstanding loads before branching so the else path never skips
             * an s_waitcnt whose dirty bits get cleared at IF_ELSE. */
            flush_all_waits(c, 0);
            wait_val(c, in->a, 1);
            struct gfx11_cf *f = &c->cf[c->cf_sp++];
            memset(f, 0, sizeof(*f));
            f->is_loop = 0;
            f->divergent = (in->scope == KILN_IR_LANE);
            f->label_id = c->next_label++;
            struct reg_loc cloc = c->locs[in->a];
            if (!f->divergent) {
                ir_sb_printf(sb, "  s_cmp_eq_u32 s%u, 0\n", cloc.reg);
                ir_sb_printf(sb, "  s_cbranch_scc1 .Lelse_%u\n", f->label_id);
            } else {
                f->s_save = c->next_free_sgpr++;
                f->s_then = c->next_free_sgpr++;
                mark_sgpr(c, f->s_save, 2);
                ir_sb_printf(sb, "  s_and_saveexec_b32 s%u, s%u\n", f->s_save, cloc.reg);
                ir_sb_printf(sb, "  s_mov_b32 s%u, exec_lo\n", f->s_then);
                ir_sb_printf(sb, "  s_cbranch_execz .Lelse_%u\n", f->label_id);
            }
            break;
        }

        case KILN_IR_OP_IF_ELSE: {
            struct gfx11_cf *f = &c->cf[c->cf_sp - 1u];
            f->has_else = 1;
            flush_all_waits(c, 0);
            if (!f->divergent) {
                ir_sb_printf(sb, "  s_branch .Lendif_%u\n", f->label_id);
                ir_sb_printf(sb, ".Lelse_%u:\n", f->label_id);
            } else {
                ir_sb_printf(sb, ".Lelse_%u:\n", f->label_id);
                /* Active else lanes = E0 & ~then_lanes (never resurrects broken lanes!). */
                ir_sb_printf(sb, "  s_and_not1_b32 exec_lo, s%u, s%u\n", f->s_save, f->s_then);
                ir_sb_printf(sb, "  s_cbranch_execz .Lendif_%u\n", f->label_id);
            }
            break;
        }

        case KILN_IR_OP_IF_END: {
            struct gfx11_cf *f = &c->cf[--c->cf_sp];
            flush_all_waits(c, 0);
            if (!f->has_else) {
                ir_sb_printf(sb, ".Lelse_%u:\n", f->label_id);
            }
            ir_sb_printf(sb, ".Lendif_%u:\n", f->label_id);
            if (f->divergent) {
                int li = find_enclosing_loop(c);
                if (li >= 0) {
                    /* Restore outer exec_lo excluding any lanes that broke or continued. */
                    ir_sb_printf(sb, "  s_or_b32 s%u, s%u, s%u\n",
                                 c->s_tmp0, c->cf[li].s_brk, c->cf[li].s_cont);
                    ir_sb_printf(sb, "  s_and_not1_b32 exec_lo, s%u, s%u\n",
                                 f->s_save, c->s_tmp0);
                } else {
                    ir_sb_printf(sb, "  s_mov_b32 exec_lo, s%u\n", f->s_save);
                }
                c->next_free_sgpr -= 2u;
            }
            break;
        }

        case KILN_IR_OP_LOOP_BEGIN: {
            flush_all_waits(c, 0);
            struct gfx11_cf *f = &c->cf[c->cf_sp++];
            memset(f, 0, sizeof(*f));
            f->is_loop = 1;
            f->label_id = c->next_label++;
            f->s_save = c->next_free_sgpr++;
            f->s_brk = c->next_free_sgpr++;
            f->s_cont = c->next_free_sgpr++;
            mark_sgpr(c, f->s_save, 3);
            ir_sb_printf(sb, "  s_mov_b32 s%u, exec_lo\n", f->s_save);
            ir_sb_printf(sb, "  s_mov_b32 s%u, 0\n", f->s_brk);
            ir_sb_printf(sb, ".Lloop_%u:\n", f->label_id);
            ir_sb_printf(sb, "  s_mov_b32 s%u, 0\n", f->s_cont);
            ir_sb_printf(sb, "  s_and_not1_b32 exec_lo, s%u, s%u\n", f->s_save, f->s_brk);
            ir_sb_printf(sb, "  s_cbranch_execz .Lloop_end_%u\n", f->label_id);
            break;
        }

        case KILN_IR_OP_LOOP_COND: {
            wait_val(c, in->a, 1);
            int li = find_enclosing_loop(c);
            struct gfx11_cf *lf = &c->cf[li];
            struct reg_loc cloc = c->locs[in->a];
            if (in->scope == KILN_IR_UNIFORM) {
                ir_sb_printf(sb, "  s_cmp_eq_u32 s%u, 0\n", cloc.reg);
                ir_sb_printf(sb, "  s_cbranch_scc1 .Lloop_end_%u\n", lf->label_id);
            } else {
                lf->divergent = 1;
                /* Lanes where cond == 0 record break and turn off exec. */
                ir_sb_printf(sb, "  s_and_not1_b32 s%u, exec_lo, s%u\n", c->s_tmp0, cloc.reg);
                ir_sb_printf(sb, "  s_or_b32 s%u, s%u, s%u\n", lf->s_brk, lf->s_brk, c->s_tmp0);
                ir_sb_printf(sb, "  s_and_b32 exec_lo, exec_lo, s%u\n", cloc.reg);
                ir_sb_printf(sb, "  s_cbranch_execz .Lloop_end_%u\n", lf->label_id);
            }
            break;
        }

        case KILN_IR_OP_LOOP_BREAK: {
            int li = find_enclosing_loop(c);
            struct gfx11_cf *lf = &c->cf[li];
            ir_sb_printf(sb, "  s_or_b32 s%u, s%u, exec_lo\n", lf->s_brk, lf->s_brk);
            ir_sb_append(sb, "  s_mov_b32 exec_lo, 0\n");
            break;
        }

        case KILN_IR_OP_LOOP_CONTINUE: {
            int li = find_enclosing_loop(c);
            struct gfx11_cf *lf = &c->cf[li];
            ir_sb_printf(sb, "  s_or_b32 s%u, s%u, exec_lo\n", lf->s_cont, lf->s_cont);
            ir_sb_append(sb, "  s_mov_b32 exec_lo, 0\n");
            break;
        }

        case KILN_IR_OP_LOOP_STEP: {
            flush_all_waits(c, 0);
            int li = find_enclosing_loop(c);
            struct gfx11_cf *lf = &c->cf[li];
            ir_sb_printf(sb, "  s_or_b32 exec_lo, exec_lo, s%u\n", lf->s_cont);
            ir_sb_printf(sb, "  s_mov_b32 s%u, 0\n", lf->s_cont);
            break;
        }

        case KILN_IR_OP_LOOP_END: {
            flush_all_waits(c, 0);
            struct gfx11_cf *f = &c->cf[--c->cf_sp];
            ir_sb_printf(sb, "  s_branch .Lloop_%u\n", f->label_id);
            ir_sb_printf(sb, ".Lloop_end_%u:\n", f->label_id);
            ir_sb_printf(sb, "  s_mov_b32 exec_lo, s%u\n", f->s_save);
            c->next_free_sgpr -= 3u;
            break;
        }

        default:
            break;
        }
    }

    flush_all_waits(c, 0);
    ir_sb_append(sb, "  s_endpgm\n");
}

int kiln_ir_emit_gfx11_asm(const kiln_ir_module *mod, const char *target,
                             char **out_asm, struct kiln_ir_diag *diag) {
    if (!mod || !out_asm) return -EINVAL;
    *out_asm = NULL;
    if (!target || !target[0]) target = "gfx1151";
    if (kiln_co_target_mach(target) < 0) {
        ir_diag_set(diag, 0, 0, "unsupported GFX11 target '%s'", target);
        return -ENOTSUP;
    }
    int rc = kiln_ir_verify(mod, diag);
    if (rc) return rc;

    int is_gfx12 = (strncmp(target, "gfx12", 5) == 0);
    struct ir_strbuf full;
    ir_sb_init(&full);
    ir_sb_printf(&full, "; Generated by libkiln_ir (cleanroom %s backend)\n.target %s\n\n",
                 is_gfx12 ? "GFX12" : "GFX11", target);

    for (uint32_t ki = 0; ki < mod->kernel_count; ++ki) {
        const kiln_ir_kernel *k = mod->kernels[ki];
        struct ir_strbuf body;
        ir_sb_init(&body);

        struct gfx11_emit_ctx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.k = k;
        ctx.sb = &body;
        ctx.n = k->inst_count;
        ctx.is_gfx12 = is_gfx12;
        ctx.locs = calloc((size_t)k->inst_count + 1u, sizeof(*ctx.locs));
        if (!ctx.locs) {
            ir_sb_free(&body);
            ir_sb_free(&full);
            return -ENOMEM;
        }

        rc = allocate_registers(&ctx, diag);
        if (rc) {
            free(ctx.locs);
            ir_sb_free(&body);
            ir_sb_free(&full);
            return rc;
        }

        emit_kernel_body(&ctx);
        char *body_str = ir_sb_take(&body);
        free(ctx.locs);
        if (!body_str) {
            ir_sb_free(&full);
            return -ENOMEM;
        }

        uint32_t vgprs = ctx.max_vgpr_used ? ctx.max_vgpr_used : 1u;
        /* Round SGPR count up to a comfortable minimum including vcc/exec headroom. */
        uint32_t sgprs = ctx.max_sgpr_used + 4u;
        if (sgprs < 8u) sgprs = 8u;
        if (sgprs > 106u) sgprs = 106u;

        ir_sb_printf(&full, ".kernel %s\n", k->name);
        if (ctx.use_wg_x || ctx.use_wg_y || ctx.use_wg_z) {
            ir_sb_append(&full, "  .workgroup_id");
            if (ctx.use_wg_x) ir_sb_append(&full, " x");
            if (ctx.use_wg_y) ir_sb_append(&full, " y");
            if (ctx.use_wg_z) ir_sb_append(&full, " z");
            ir_sb_append(&full, "\n");
        }
        if (ctx.workitem_id_dims > 0u) {
            ir_sb_printf(&full, "  .workitem_id_dims %u\n", ctx.workitem_id_dims);
        }
        ir_sb_printf(&full, "  .vgprs %u\n", vgprs);
        ir_sb_printf(&full, "  .sgprs %u\n", sgprs);
        if (k->lds_bytes > 0u) {
            ir_sb_printf(&full, "  .lds %u\n", k->lds_bytes);
        }
        ir_sb_printf(&full, "  .kernarg_size %u\n", k->kernarg_size);
        ir_sb_printf(&full, "  .max_workgroup_size %u\n", k->wg_x * k->wg_y * k->wg_z);

        for (uint32_t pi = 0; pi < k->param_count; ++pi) {
            const struct ir_param *p = &k->params[pi];
            if (p->type == KILN_IR_PTR_GLOBAL) {
                ir_sb_printf(&full, "  .arg global_buffer %u %u%s\n",
                             p->offset, p->size, p->is_const ? " const" : "");
            } else {
                ir_sb_printf(&full, "  .arg by_value %u %u\n", p->offset, p->size);
            }
        }
        ir_sb_append(&full, "\n");
        ir_sb_append(&full, body_str);
        ir_sb_append(&full, ".end_kernel\n\n");
        free(body_str);
    }

    char *asm_text = ir_sb_take(&full);
    if (!asm_text) return -ENOMEM;

    /* Run static GFX11 hazard checker on emitted assembly (self-verifying compiler!). */
    struct kiln_gfx11_hazard hz[4];
    size_t hz_count = 0u;
    rc = kiln_gfx11_check_hazards(asm_text, hz, 4u, &hz_count);
    if (rc) {
        free(asm_text);
        return rc;
    }
    if (hz_count > 0u) {
        ir_diag_set(diag, hz[0].line, 0, "GFX11 hazard check failed (%zu): %s",
                    hz_count, hz[0].message);
        free(asm_text);
        return -EIO;
    }

    *out_asm = asm_text;
    return 0;
}

int kiln_ir_compile_gfx11(const kiln_ir_module *mod, const char *target,
                            unsigned char **out_co, size_t *out_co_size,
                            char **out_asm, struct kiln_ir_diag *diag) {
    if (!mod || !out_co || !out_co_size) return -EINVAL;
    *out_co = NULL;
    *out_co_size = 0u;
    if (out_asm) *out_asm = NULL;

    char *asm_text = NULL;
    int rc = kiln_ir_emit_gfx11_asm(mod, target, &asm_text, diag);
    if (rc) return rc;

    struct kiln_co_diag co_diag;
    memset(&co_diag, 0, sizeof(co_diag));
    rc = kiln_co_assemble_source(asm_text, out_co, out_co_size, &co_diag);
    if (rc) {
        ir_diag_set(diag, co_diag.line, 0, "GFX11 assemble failed: %s (%s)",
                    co_diag.message, co_diag.text);
        free(asm_text);
        return rc;
    }

    if (out_asm) *out_asm = asm_text;
    else free(asm_text);
    return 0;
}
