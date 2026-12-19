/* SPDX-License-Identifier: MIT */
/* Cleanroom AIE2P NPU backend for libamdoss_ir (Layer 3).
 *
 * Lowers statically shaped IR kernels to:
 *   1. Placed MLIR (aie.device(npu2_1col) + objectFIFOs + runtime_sequence)
 *   2. VLIW-bundled, hazard-free AIE2P core assembly (verified to 0 hazards
 *      via amdoss_aie2p_check())
 *   3. In-memory AIE2P ELF -> elfs/init/enable CDOs -> PDI + insts.bin
 *
 * Pure ISO C11 with zero external runtime dependencies. */
#include "ir_internal.h"

#include "amdoss/npu_asm.h"
#include "amdoss/npu_cdo.h"
#include "amdoss/npu_insts.h"
#include "amdoss/npu_irgen.h"
#include "amdoss/npu_pdi.h"
#include "amdoss/npu_runtime.h"

#include <errno.h>

enum {
    AIE2P_MAX_IN_FIFOS = 2,
    AIE2P_MAX_OUT_FIFOS = 2,
    AIE2P_MAX_TILE_RAM = 63u * 1024u, /* leave >= 1 KiB headroom in 64 KiB tile DM */
    AIE2P_MAX_BUNDLES = 512,
    AIE2P_MAX_SLOTS = 3
};

/* Verified AIE2P scalar scratch registers (CTO Condition 6: NEVER r8..r15!).
 * Reserved fixed roles:
 *   r0 = +1 (lock release delta)
 *   r1 = -1 (lock acquire delta)
 *   r2 = inner loop counter / bytes remaining
 *   r3 = 0x33c (bf16->fp32 mul/mac config) or scalar temp
 *   r4 = 0x3c  (fp32 vadd/vsub config) or outer pair counter
 * General scratch pool for expression lowering: r5, r6, r7, r16..r23. */
static const uint8_t AIE2P_SCALAR_SCRATCH[] = {
    5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23
};

/* ---- VLIW Bundle Builder ---- */

struct aie2p_line {
    int is_label;
    char text[160];
    uint32_t slot_count;
};

struct aie2p_prog {
    struct aie2p_line lines[AIE2P_MAX_BUNDLES];
    uint32_t count;
    uint32_t bundle_count;
    uint32_t packed_bundles;
    int overflow;
};

static void prog_init(struct aie2p_prog *p) {
    memset(p, 0, sizeof(*p));
}

static void prog_label(struct aie2p_prog *p, const char *lbl) {
    if (p->count >= AIE2P_MAX_BUNDLES) { p->overflow = 1; return; }
    struct aie2p_line *ln = &p->lines[p->count++];
    ln->is_label = 1;
    ln->slot_count = 0u;
    snprintf(ln->text, sizeof(ln->text), "%s:", lbl);
}

static void prog_emit(struct aie2p_prog *p, const char *fmt, ...) {
    if (p->count >= AIE2P_MAX_BUNDLES) { p->overflow = 1; return; }
    struct aie2p_line *ln = &p->lines[p->count++];
    ln->is_label = 0;
    ln->slot_count = 1u;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(ln->text, sizeof(ln->text), fmt, ap);
    va_end(ap);
    p->bundle_count++;
}

static void prog_nops(struct aie2p_prog *p, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) prog_emit(p, "nop");
}

/* Try to pack 2 or 3 independent slot instructions into a single VLIW bundle,
 * validating legality with amdoss_aie2p_encode() (replacing any #symbol with #0
 * during the encoding probe). Falls back cleanly to separate bundles if the
 * hardware VLIW format cannot encode them in one cycle. */
static void sanitize_syms_for_probe(const char *src, char *dst, size_t cap) {
    size_t j = 0u;
    for (size_t i = 0u; src[i] && j + 4u < cap; ) {
        if (src[i] == '#' &&
            ((src[i + 1u] >= 'a' && src[i + 1u] <= 'z') ||
             (src[i + 1u] >= 'A' && src[i + 1u] <= 'Z') ||
             src[i + 1u] == '_' || src[i + 1u] == '.')) {
            dst[j++] = '#';
            dst[j++] = '0';
            i++;
            while (src[i] &&
                   ((src[i] >= 'a' && src[i] <= 'z') ||
                    (src[i] >= 'A' && src[i] <= 'Z') ||
                    (src[i] >= '0' && src[i] <= '9') ||
                    src[i] == '_' || src[i] == '.')) {
                i++;
            }
        } else {
            dst[j++] = src[i++];
        }
    }
    dst[j] = '\0';
}

static int probe_bundle_ok(const char *bundle) {
    char clean[256];
    sanitize_syms_for_probe(bundle, clean, sizeof(clean));
    uint8_t enc[AMDOSS_AIE2P_MAX_BUNDLE];
    return amdoss_aie2p_encode(clean, enc) > 0;
}

static void prog_emit_bundle2(struct aie2p_prog *p, const char *s0, const char *s1) {
    char combined[160];
    int n = snprintf(combined, sizeof(combined), "%s; %s", s0, s1);
    if (n > 0 && (size_t)n < sizeof(combined) && probe_bundle_ok(combined)) {
        if (p->count >= AIE2P_MAX_BUNDLES) { p->overflow = 1; return; }
        struct aie2p_line *ln = &p->lines[p->count++];
        ln->is_label = 0;
        ln->slot_count = 2u;
        snprintf(ln->text, sizeof(ln->text), "%s", combined);
        p->bundle_count++;
        p->packed_bundles++;
        return;
    }
    prog_emit(p, "%s", s0);
    prog_emit(p, "%s", s1);
}

static void prog_emit_bundle3(struct aie2p_prog *p, const char *s0, const char *s1,
                              const char *s2) {
    char combined[160];
    int n = snprintf(combined, sizeof(combined), "%s; %s; %s", s0, s1, s2);
    if (n > 0 && (size_t)n < sizeof(combined) && probe_bundle_ok(combined)) {
        if (p->count >= AIE2P_MAX_BUNDLES) { p->overflow = 1; return; }
        struct aie2p_line *ln = &p->lines[p->count++];
        ln->is_label = 0;
        ln->slot_count = 3u;
        snprintf(ln->text, sizeof(ln->text), "%s", combined);
        p->bundle_count++;
        p->packed_bundles++;
        return;
    }
    /* Try packing (s0, s1) or (s1, s2) if all three conflict on one hardware slot. */
    char p01[160], p12[160];
    int n01 = snprintf(p01, sizeof(p01), "%s; %s", s0, s1);
    if (n01 > 0 && (size_t)n01 < sizeof(p01) && probe_bundle_ok(p01)) {
        prog_emit_bundle2(p, s0, s1);
        prog_emit(p, "%s", s2);
        return;
    }
    int n12 = snprintf(p12, sizeof(p12), "%s; %s", s1, s2);
    if (n12 > 0 && (size_t)n12 < sizeof(p12) && probe_bundle_ok(p12)) {
        prog_emit(p, "%s", s0);
        prog_emit_bundle2(p, s1, s2);
        return;
    }
    prog_emit(p, "%s", s0);
    prog_emit(p, "%s", s1);
    prog_emit(p, "%s", s2);
}

static char *prog_to_text(const struct aie2p_prog *p) {
    struct ir_strbuf sb;
    ir_sb_init(&sb);
    ir_sb_append(&sb, "// Generated by libamdoss_ir (cleanroom AIE2P backend)\n");
    for (uint32_t i = 0; i < p->count; ++i) {
        if (p->lines[i].is_label) {
            ir_sb_printf(&sb, "%s\n", p->lines[i].text);
        } else {
            ir_sb_printf(&sb, "\t%s\n", p->lines[i].text);
        }
    }
    return ir_sb_take(&sb);
}

/* ---- Placed MLIR Generator ---- */

static const char *mlir_elem_type(enum amdoss_ir_type t) {
    switch (t) {
    case AMDOSS_IR_I32:  return "i32";
    case AMDOSS_IR_U32:  return "i32";
    case AMDOSS_IR_BF16: return "bf16";
    case AMDOSS_IR_F32:  return "f32";
    default: return NULL;
    }
}

struct aie2p_fifo_info {
    uint32_t param_idx;
    const struct ir_param *param;
    int is_input;
    uint32_t depth;
    uint32_t tile_elems;
    uint32_t buf_elems;
    uint32_t elem_bytes;
};

static int collect_and_validate_fifos(const amdoss_ir_kernel *k,
                                      struct aie2p_fifo_info *fifos,
                                      uint32_t *fifo_count,
                                      uint32_t *in_count,
                                      uint32_t *out_count,
                                      struct amdoss_ir_diag *diag) {
    uint32_t n = 0u, nin = 0u, nout = 0u;
    uint64_t total_ram = 0u;

    for (uint32_t i = 0; i < k->param_count; ++i) {
        const struct ir_param *p = &k->params[i];
        if (p->type != AMDOSS_IR_PTR_GLOBAL) {
            ir_diag_set(diag, 0, 0,
                        "AIE2P kernel '%s': scalar parameter '%s' unsupported (use static shapes)",
                        k->name, p->name);
            return -ENOTSUP;
        }
        const char *mty = mlir_elem_type(p->elem_type);
        if (!mty) {
            ir_diag_set(diag, 0, 0, "AIE2P kernel '%s': unsupported element type on '%s'",
                        k->name, p->name);
            return -ENOTSUP;
        }
        if (p->buf_elems == 0u || p->tile_elems == 0u) {
            ir_diag_set(diag, 0, 0,
                        "AIE2P kernel '%s': parameter '%s' requires explicit [buf : tile] shape",
                        k->name, p->name);
            return -EINVAL;
        }
        if ((p->buf_elems % p->tile_elems) != 0u) {
            ir_diag_set(diag, 0, 0,
                        "AIE2P kernel '%s': param '%s' buf_elems (%u) not divisible by tile_elems (%u)",
                        k->name, p->name, p->buf_elems, p->tile_elems);
            return -EINVAL;
        }
        uint32_t depth = p->fifo_depth ? p->fifo_depth : 2u;
        if (depth != 1u && depth != 2u) {
            ir_diag_set(diag, 0, 0,
                        "AIE2P kernel '%s': param '%s' FIFO depth %u unsupported (use 1 or 2)",
                        k->name, p->name, depth);
            return -EINVAL;
        }
        uint32_t eb = ir_type_bytes(p->elem_type);
        if (p->elem_type == AMDOSS_IR_BF16 && ((p->tile_elems * eb) % 64u) != 0u) {
            ir_diag_set(diag, 0, 0,
                        "AIE2P kernel '%s': bf16 param '%s' tile bytes (%u) must be 64-byte aligned",
                        k->name, p->name, p->tile_elems * eb);
            return -EINVAL;
        }
        total_ram += (uint64_t)p->tile_elems * (uint64_t)eb * (uint64_t)depth;
        if (p->is_const) nin++;
        else nout++;

        if (n >= (uint32_t)(AIE2P_MAX_IN_FIFOS + AIE2P_MAX_OUT_FIFOS)) {
            ir_diag_set(diag, 0, 0,
                        "AIE2P kernel '%s': exceeds single-tile DMA limit (max 2 in, 2 out FIFOs)",
                        k->name);
            return -EINVAL;
        }
        fifos[n].param_idx = i;
        fifos[n].param = p;
        fifos[n].is_input = p->is_const ? 1 : 0;
        fifos[n].depth = depth;
        fifos[n].tile_elems = p->tile_elems;
        fifos[n].buf_elems = p->buf_elems;
        fifos[n].elem_bytes = eb;
        n++;
    }

    if (nin == 0u || nin > (uint32_t)AIE2P_MAX_IN_FIFOS ||
        nout == 0u || nout > (uint32_t)AIE2P_MAX_OUT_FIFOS) {
        ir_diag_set(diag, 0, 0,
                    "AIE2P kernel '%s': requires 1..%d input FIFOs and 1..%d output FIFOs (got %u in, %u out)",
                    k->name, AIE2P_MAX_IN_FIFOS, AIE2P_MAX_OUT_FIFOS, nin, nout);
        return -EINVAL;
    }
    if (total_ram > (uint64_t)AIE2P_MAX_TILE_RAM) {
        ir_diag_set(diag, 0, 0,
                    "AIE2P kernel '%s': FIFO buffers require %llu B, exceeding %u B tile RAM limit",
                    k->name, (unsigned long long)total_ram, (unsigned)AIE2P_MAX_TILE_RAM);
        return -EINVAL;
    }
    *fifo_count = n;
    *in_count = nin;
    *out_count = nout;
    return 0;
}

static char *generate_placed_mlir(const struct aie2p_fifo_info *fifos, uint32_t n) {
    struct ir_strbuf sb;
    ir_sb_init(&sb);

    ir_sb_append(&sb,
        "module {\n"
        "  aie.device(npu2_1col) {\n"
        "    %tile_0_2 = aie.tile(0, 2)\n"
        "    %shim_noc_tile_0_0 = aie.tile(0, 0)\n");

    for (uint32_t i = 0; i < n; ++i) {
        const char *mty = mlir_elem_type(fifos[i].param->elem_type);
        if (fifos[i].is_input) {
            ir_sb_printf(&sb,
                "    aie.objectfifo @%s(%%shim_noc_tile_0_0, {%%tile_0_2}, %u : i32)"
                " : !aie.objectfifo<memref<%ux%s>>\n",
                fifos[i].param->name, fifos[i].depth, fifos[i].tile_elems, mty);
        } else {
            ir_sb_printf(&sb,
                "    aie.objectfifo @%s(%%tile_0_2, {%%shim_noc_tile_0_0}, %u : i32)"
                " : !aie.objectfifo<memref<%ux%s>>\n",
                fifos[i].param->name, fifos[i].depth, fifos[i].tile_elems, mty);
        }
    }

    ir_sb_append(&sb,
        "    %core_0_2 = aie.core(%tile_0_2) {\n"
        "      aie.end\n"
        "    }\n"
        "    aie.runtime_sequence(");
    for (uint32_t i = 0; i < n; ++i) {
        const char *mty = mlir_elem_type(fifos[i].param->elem_type);
        ir_sb_printf(&sb, "%s%%arg%u: memref<%ux%s>",
                     i ? ", " : "", i, fifos[i].buf_elems, mty);
    }
    ir_sb_append(&sb, ") {\n");

    for (uint32_t i = 0; i < n; ++i) {
        const char *mty = mlir_elem_type(fifos[i].param->elem_type);
        if (fifos[i].is_input) {
            ir_sb_printf(&sb,
                "      %%%u = aiex.dma_configure_task_for @%s {\n"
                "        aie.dma_bd(%%arg%u : memref<%ux%s>, 0, %u,"
                " [<size = 1, stride = 0>, <size = 1, stride = 0>,"
                " <size = 1, stride = 0>, <size = %u, stride = 1>]) {burst_length = 0 : i32}\n"
                "        aie.end\n"
                "      }\n"
                "      aiex.dma_start_task(%%%u)\n",
                i, fifos[i].param->name, i, fifos[i].buf_elems, mty,
                fifos[i].buf_elems, fifos[i].buf_elems, i);
        } else {
            ir_sb_printf(&sb,
                "      %%%u = aiex.dma_configure_task_for @%s {\n"
                "        aie.dma_bd(%%arg%u : memref<%ux%s>, 0, %u,"
                " [<size = 1, stride = 0>, <size = 1, stride = 0>,"
                " <size = 1, stride = 0>, <size = %u, stride = 1>]) {burst_length = 0 : i32}\n"
                "        aie.end\n"
                "      } {issue_token = true}\n"
                "      aiex.dma_start_task(%%%u)\n",
                i, fifos[i].param->name, i, fifos[i].buf_elems, mty,
                fifos[i].buf_elems, fifos[i].buf_elems, i);
        }
    }
    for (uint32_t i = 0; i < n; ++i) {
        if (!fifos[i].is_input) {
            ir_sb_printf(&sb, "      aiex.dma_await_task(%%%u)\n", i);
        }
    }
    for (uint32_t i = 0; i < n; ++i) {
        if (fifos[i].is_input) {
            ir_sb_printf(&sb, "      aiex.dma_free_task(%%%u)\n", i);
        }
    }
    ir_sb_append(&sb,
        "    }\n"
        "  }\n"
        "}\n");
    return ir_sb_take(&sb);
}

/* ---- Mode A: AIE2P bf16 Matvec Codegen (VLIW-Bundled) ---- */

static int emit_aie2p_matvec_bf16(const amdoss_ir_kernel *k,
                                  const struct ir_inst *mv,
                                  struct aie2p_prog *prog,
                                  struct amdoss_ir_diag *diag) {
    uint32_t rows = mv->imm_u32;
    uint32_t cols = mv->imm2_u32;
    if (rows < 32u || (rows % 32u) != 0u || cols < 2u || (cols % 32u) != 0u) {
        ir_diag_set(diag, mv->line, 0,
                    "AIE2P matvec_bf16 requires rows%%32==0 and cols%%32==0 (got %ux%u)",
                    rows, cols);
        return -EINVAL;
    }

    const struct ir_param *pw = NULL, *px = NULL, *py = NULL;
    for (uint32_t i = 0; i < k->param_count; ++i) {
        if (k->params[i].val_id == mv->a) pw = &k->params[i];
        else if (k->params[i].val_id == mv->b) px = &k->params[i];
        else if (k->params[i].val_id == mv->c) py = &k->params[i];
    }
    if (!pw || !px || !py) {
        ir_diag_set(diag, mv->line, 0, "AIE2P matvec_bf16 operands must be kernel pointer params");
        return -EINVAL;
    }
    if (pw->elem_type != AMDOSS_IR_BF16 || px->elem_type != AMDOSS_IR_BF16 ||
        py->elem_type != AMDOSS_IR_BF16) {
        ir_diag_set(diag, mv->line, 0, "AIE2P matvec_bf16 requires bf16 pointer params");
        return -EINVAL;
    }
    uint64_t expected_w_elems = (uint64_t)rows * (uint64_t)cols;
    uint64_t expected_w_tile = 32ull * (uint64_t)cols;
    if (px->buf_elems != cols || px->tile_elems != cols ||
        (uint64_t)pw->buf_elems != expected_w_elems ||
        (uint64_t)pw->tile_elems != expected_w_tile ||
        py->buf_elems != rows || py->tile_elems != 32u) {
        ir_diag_set(diag, mv->line, 0,
                    "AIE2P matvec_bf16 shape mismatch: expect x[%u:%u], w[%llu:%llu], y[%u:%u]",
                    cols, cols, (unsigned long long)expected_w_elems,
                    (unsigned long long)expected_w_tile, rows, 32u);
        return -EINVAL;
    }
    uint32_t x_depth = px->fifo_depth ? px->fifo_depth : 2u;
    if (x_depth != 1u) {
        ir_diag_set(diag, mv->line, 0, "AIE2P matvec_bf16 requires x FIFO depth 1 (got %u)", x_depth);
        return -EINVAL;
    }
    uint32_t w_depth = pw->fifo_depth ? pw->fifo_depth : 2u;
    uint32_t y_depth = py->fifo_depth ? py->fifo_depth : 2u;
    if (w_depth != y_depth) {
        ir_diag_set(diag, mv->line, 0, "AIE2P matvec_bf16 requires matching w and y FIFO depths");
        return -EINVAL;
    }
    uint32_t chunks_per_iter = w_depth;
    if ((rows / 32u) % chunks_per_iter != 0u) {
        ir_diag_set(diag, mv->line, 0,
                    "AIE2P matvec_bf16 rows/32 (%u) must be divisible by FIFO depth (%u)",
                    rows / 32u, chunks_per_iter);
        return -EINVAL;
    }
    uint32_t outer_iters = (rows / 32u) / chunks_per_iter;

    char s0[96], s1[96], s2[96];

    prog_label(prog, "__start");
    /* Round fp32 -> bf16 to nearest-even (crrnd = 12). */
    prog_emit(prog, "mov crrnd, #0xc");
    prog_emit_bundle2(prog, "mova r0, #0x1", "mova r1, #-0x1");
    prog_emit(prog, "mova r3, #0x33c");
    prog_nops(prog, 4);

    prog_label(prog, ".Lvector");
    prog_emit(prog, "acq #%s_cons_lock, r1", px->name);
    if (outer_iters <= 1023u) prog_emit(prog, "mova r4, #0x%x", outer_iters);
    else prog_emit(prog, "movxm r4, #0x%x", outer_iters);
    prog_nops(prog, 4);

    prog_label(prog, ".Lpair");
    snprintf(s0, sizeof(s0), "movxm p2, #%s_buff_0", pw->name);
    snprintf(s1, sizeof(s1), "movxm p3, #%s_buff_0", py->name);
    prog_emit_bundle2(prog, s0, s1);
    prog_emit(prog, "jl #chunk");
    prog_nops(prog, 5);

    if (w_depth == 2u) {
        snprintf(s0, sizeof(s0), "movxm p2, #%s_buff_1", pw->name);
        snprintf(s1, sizeof(s1), "movxm p3, #%s_buff_1", py->name);
        prog_emit_bundle2(prog, s0, s1);
        prog_emit(prog, "jl #chunk");
        prog_nops(prog, 5);
    }

    prog_emit(prog, "add r4, r4, #-0x1");
    prog_nops(prog, 7);
    prog_emit(prog, "jnz r4, #.Lpair");
    prog_nops(prog, 5);

    prog_emit(prog, "rel #%s_prod_lock, r0", px->name);
    prog_emit(prog, "j #.Lvector");
    prog_nops(prog, 5);

    prog_label(prog, "chunk");
    prog_emit(prog, "acq #%s_cons_lock, r1", pw->name);
    prog_nops(prog, 3);
    prog_emit(prog, "acq #%s_prod_lock, r1", py->name);
    snprintf(s0, sizeof(s0), "movxm p1, #%s_buff_0", px->name);
    if (cols - 1u <= 1023u) snprintf(s1, sizeof(s1), "mova r6, #0x%x", cols - 1u);
    else snprintf(s1, sizeof(s1), "movxm r6, #0x%x", cols - 1u);
    prog_emit_bundle2(prog, s0, s1);
    prog_nops(prog, 3);

    /* k = 0 starts the fp32 accumulator with vmul.f; pack scalar + vector load! */
    prog_emit_bundle2(prog, "lda.s16 r5, [p1], #0x2", "vlda x0, [p2], #0x40");
    prog_nops(prog, 7);
    prog_emit(prog, "vbcst.16 x2, r5");
    prog_nops(prog, 7);
    prog_emit(prog, "vmul.f dm0, x0, x2, r3");
    prog_nops(prog, 7);

    /* Inner column accumulation loop: pack scalar load + vector load + counter dec! */
    prog_label(prog, ".Lcolumn");
    snprintf(s0, sizeof(s0), "lda.s16 r5, [p1], #0x2");
    snprintf(s1, sizeof(s1), "vlda x0, [p2], #0x40");
    snprintf(s2, sizeof(s2), "add r6, r6, #-0x1");
    prog_emit_bundle3(prog, s0, s1, s2);
    prog_nops(prog, 7);
    prog_emit(prog, "vbcst.16 x2, r5");
    prog_nops(prog, 7);
    prog_emit(prog, "vmac.f dm0, dm0, x0, x2, r3");
    prog_emit(prog, "jnz r6, #.Lcolumn");
    /* 12 NOP cycles cover both the 5-cycle branch delay and vmac->vst latency! */
    prog_nops(prog, 12);

    prog_emit(prog, "vst.conv.bf16.fp32 cml0, [p3, #0x0]");
    prog_nops(prog, 7);
    prog_emit(prog, "rel #%s_prod_lock, r0", pw->name);
    prog_emit(prog, "rel #%s_cons_lock, r0", py->name);
    prog_emit(prog, "ret lr");
    prog_nops(prog, 5);
    return prog->overflow ? -ENOMEM : 0;
}

/* ---- Mode B: Scalar i32 Elementwise Lowering ---- */

static int same_elem_index(const amdoss_ir_kernel *k, amdoss_ir_val a, amdoss_ir_val b) {
    if (a == b) return 1;
    if (!a || !b || a > k->inst_count || b > k->inst_count) return 0;
    const struct ir_inst *ia = &k->insts[a - 1u];
    const struct ir_inst *ib = &k->insts[b - 1u];
    return ia->op == AMDOSS_IR_OP_BUILTIN && ib->op == AMDOSS_IR_OP_BUILTIN &&
           ia->imm_u32 == ib->imm_u32;
}

struct scalar_dag_ctx {
    const amdoss_ir_kernel *k;
    const struct aie2p_fifo_info *in_fifos[AIE2P_MAX_IN_FIFOS];
    uint32_t in_count;
    amdoss_ir_val elem_idx;
    struct aie2p_prog *prog;
    uint8_t next_scratch;
    int err;
    struct amdoss_ir_diag *diag;
};

static uint8_t alloc_scalar_scratch(struct scalar_dag_ctx *c) {
    if (c->next_scratch >= (uint8_t)(sizeof(AIE2P_SCALAR_SCRATCH) / sizeof(AIE2P_SCALAR_SCRATCH[0]))) {
        c->err = -ENOMEM;
        ir_diag_set(c->diag, 0, 0, "AIE2P scalar expression exceeded available scratch registers");
        return 5;
    }
    return AIE2P_SCALAR_SCRATCH[c->next_scratch++];
}

static void emit_load_imm_i32(struct aie2p_prog *prog, uint8_t reg, uint32_t uval) {
    int32_t sval;
    memcpy(&sval, &uval, sizeof(sval));
    if (sval >= -1024 && sval <= 1023) {
        if (sval < 0) prog_emit(prog, "mova r%u, #-0x%x", reg, (unsigned)(-sval));
        else prog_emit(prog, "mova r%u, #0x%x", reg, (unsigned)sval);
    } else {
        prog_emit(prog, "movxm r%u, #0x%x", reg, uval);
    }
    prog_nops(prog, 2);
}

/* Recursively lower a pure i32/u32 elementwise SSA DAG into AIE2P scalar ops.
 * in_regs[0..in_count-1] hold the already-loaded input elements (after 7-cycle load wait). */
static uint8_t lower_scalar_expr(struct scalar_dag_ctx *c, amdoss_ir_val v,
                                 const uint8_t *in_regs) {
    if (c->err || !v || v > c->k->inst_count) { c->err = -EINVAL; return 5; }
    const struct ir_inst *in = &c->k->insts[v - 1u];

    if (in->op == AMDOSS_IR_OP_LOAD_GLOBAL) {
        if (!same_elem_index(c->k, in->b, c->elem_idx)) {
            c->err = -ENOTSUP;
            ir_diag_set(c->diag, in->line, 0,
                        "AIE2P elementwise load index must match store index");
            return 5;
        }
        for (uint32_t i = 0; i < c->in_count; ++i) {
            if (c->in_fifos[i]->param->val_id == in->a) return in_regs[i];
        }
        c->err = -EINVAL;
        ir_diag_set(c->diag, in->line, 0, "AIE2P scalar load references unknown input FIFO");
        return 5;
    }
    if (in->op == AMDOSS_IR_OP_CAST &&
        (in->type == AMDOSS_IR_I32 || in->type == AMDOSS_IR_U32)) {
        return lower_scalar_expr(c, in->a, in_regs);
    }
    if (in->op == AMDOSS_IR_OP_CONST_I32 || in->op == AMDOSS_IR_OP_CONST_U32) {
        uint8_t d = alloc_scalar_scratch(c);
        emit_load_imm_i32(c->prog, d, in->imm_u32);
        return d;
    }
    if (in->op == AMDOSS_IR_OP_NEG) {
        uint8_t ra = lower_scalar_expr(c, in->a, in_regs);
        uint8_t rz = alloc_scalar_scratch(c);
        uint8_t d = alloc_scalar_scratch(c);
        prog_emit(c->prog, "mova r%u, #0x0", rz);
        prog_nops(c->prog, 2);
        prog_emit(c->prog, "sub r%u, r%u, r%u", d, rz, ra);
        prog_nops(c->prog, 2);
        return d;
    }

    if (in->op == AMDOSS_IR_OP_ADD || in->op == AMDOSS_IR_OP_SUB ||
        in->op == AMDOSS_IR_OP_MUL || in->op == AMDOSS_IR_OP_AND ||
        in->op == AMDOSS_IR_OP_OR  || in->op == AMDOSS_IR_OP_XOR ||
        in->op == AMDOSS_IR_OP_SHL) {
        const struct ir_inst *ib = &c->k->insts[in->b - 1u];
        /* Fast-path small immediate addition: add rD, rA, #imm (-64..63). */
        if (in->op == AMDOSS_IR_OP_ADD &&
            (ib->op == AMDOSS_IR_OP_CONST_I32 || ib->op == AMDOSS_IR_OP_CONST_U32)) {
            int32_t sv;
            memcpy(&sv, &ib->imm_u32, sizeof(sv));
            if (sv >= -64 && sv <= 63) {
                uint8_t ra = lower_scalar_expr(c, in->a, in_regs);
                uint8_t d = alloc_scalar_scratch(c);
                if (sv < 0) prog_emit(c->prog, "add r%u, r%u, #-0x%x", d, ra, (unsigned)(-sv));
                else prog_emit(c->prog, "add r%u, r%u, #0x%x", d, ra, (unsigned)sv);
                prog_nops(c->prog, 2);
                return d;
            }
        }
        uint8_t ra = lower_scalar_expr(c, in->a, in_regs);
        uint8_t rb = lower_scalar_expr(c, in->b, in_regs);
        uint8_t d = alloc_scalar_scratch(c);
        switch (in->op) {
        case AMDOSS_IR_OP_ADD: prog_emit(c->prog, "add r%u, r%u, r%u", d, ra, rb); prog_nops(c->prog, 2); break;
        case AMDOSS_IR_OP_SUB: prog_emit(c->prog, "sub r%u, r%u, r%u", d, ra, rb); prog_nops(c->prog, 2); break;
        case AMDOSS_IR_OP_MUL: prog_emit(c->prog, "mul r%u, r%u, r%u", d, ra, rb); prog_nops(c->prog, 5); break;
        case AMDOSS_IR_OP_AND: prog_emit(c->prog, "and r%u, r%u, r%u", d, ra, rb); prog_nops(c->prog, 2); break;
        case AMDOSS_IR_OP_OR:  prog_emit(c->prog, "or r%u, r%u, r%u", d, ra, rb);  prog_nops(c->prog, 2); break;
        case AMDOSS_IR_OP_XOR: prog_emit(c->prog, "xor r%u, r%u, r%u", d, ra, rb); prog_nops(c->prog, 2); break;
        case AMDOSS_IR_OP_SHL: prog_emit(c->prog, "lshl r%u, r%u, r%u", d, ra, rb); prog_nops(c->prog, 2); break;
        default: break;
        }
        return d;
    }

    c->err = -ENOTSUP;
    ir_diag_set(c->diag, in->line, 0,
                "AIE2P scalar backend does not support IR op %d in elementwise body", (int)in->op);
    return 5;
}

static int emit_aie2p_scalar_i32(const amdoss_ir_kernel *k,
                                 const struct aie2p_fifo_info *fifos,
                                 uint32_t fifo_count,
                                 const struct ir_inst *store,
                                 struct aie2p_prog *prog,
                                 struct amdoss_ir_diag *diag) {
    const struct aie2p_fifo_info *ins[AIE2P_MAX_IN_FIFOS] = { NULL, NULL };
    const struct aie2p_fifo_info *out = NULL;
    uint32_t nin = 0u, nout = 0u;
    for (uint32_t i = 0; i < fifo_count; ++i) {
        if (fifos[i].is_input) ins[nin++] = &fifos[i];
        else { out = &fifos[i]; nout++; }
    }
    if (!out || nin == 0u || nin > 2u || nout != 1u) {
        ir_diag_set(diag, 0, 0, "AIE2P scalar kernel requires 1..2 inputs and exactly 1 output");
        return -EINVAL;
    }
    if (store->a != out->param->val_id) {
        ir_diag_set(diag, store->line, 0, "AIE2P elementwise store must target the output FIFO");
        return -EINVAL;
    }
    uint32_t depth = out->depth;
    for (uint32_t i = 0; i < nin; ++i) {
        if (ins[i]->tile_elems != out->tile_elems || ins[i]->depth != depth) {
            ir_diag_set(diag, 0, 0,
                        "AIE2P elementwise kernel requires matching tile sizes and FIFO depths");
            return -EINVAL;
        }
    }

    char s0[96], s1[96], s2[96];
    prog_label(prog, "__start");
    prog_emit_bundle2(prog, "mova r0, #0x1", "mova r1, #-0x1");
    prog_nops(prog, 4);

    prog_label(prog, ".Lchunk");
    for (uint32_t b = 0; b < depth; ++b) {
        snprintf(s0, sizeof(s0), "movxm p2, #%s_buff_%u", ins[0]->param->name, b);
        snprintf(s1, sizeof(s1), "movxm p3, #%s_buff_%u", out->param->name, b);
        if (nin == 2u) {
            snprintf(s2, sizeof(s2), "movxm p4, #%s_buff_%u", ins[1]->param->name, b);
            prog_emit_bundle3(prog, s0, s1, s2);
        } else {
            prog_emit_bundle2(prog, s0, s1);
        }
        prog_emit(prog, "jl #process");
        prog_nops(prog, 5);
    }
    prog_emit(prog, "j #.Lchunk");
    prog_nops(prog, 5);

    prog_label(prog, "process");
    for (uint32_t i = 0; i < nin; ++i) {
        prog_emit(prog, "acq #%s_cons_lock, r1", ins[i]->param->name);
        prog_nops(prog, 3);
    }
    prog_emit(prog, "acq #%s_prod_lock, r1", out->param->name);
    prog_nops(prog, 3);

    uint32_t tile_bytes = out->tile_elems * 4u;
    if (tile_bytes <= 1023u) prog_emit(prog, "mova r2, #%s_bytes", out->param->name);
    else prog_emit(prog, "movxm r2, #%s_bytes", out->param->name);
    prog_nops(prog, 5);

    prog_label(prog, ".Lword");
    /* Pack loads + loop counter decrement into VLIW bundle! */
    uint8_t in_regs[2] = { 3, 4 };
    if (nin == 1u) {
        prog_emit_bundle2(prog, "lda r3, [p2], #4", "add r2, r2, #-0x4");
    } else {
        prog_emit_bundle2(prog, "lda r3, [p2], #4", "add r2, r2, #-0x4");
        prog_emit(prog, "lda r4, [p4], #4");
    }
    prog_nops(prog, 7);

    struct scalar_dag_ctx dctx;
    memset(&dctx, 0, sizeof(dctx));
    dctx.k = k;
    dctx.in_fifos[0] = ins[0];
    dctx.in_fifos[1] = ins[1];
    dctx.in_count = nin;
    dctx.elem_idx = store->b;
    dctx.prog = prog;
    dctx.diag = diag;

    uint8_t res_reg = lower_scalar_expr(&dctx, store->c, in_regs);
    if (dctx.err) return dctx.err;

    prog_emit(prog, "st r%u, [p3], #4", res_reg);
    prog_emit(prog, "jnz r2, #.Lword");
    prog_nops(prog, 5);

    for (uint32_t i = 0; i < nin; ++i) {
        prog_emit(prog, "rel #%s_prod_lock, r0", ins[i]->param->name);
    }
    prog_emit(prog, "rel #%s_cons_lock, r0", out->param->name);
    prog_emit(prog, "ret lr");
    prog_nops(prog, 5);
    return prog->overflow ? -ENOMEM : 0;
}

/* ---- Mode C: 32-Lane bf16 Vector Elementwise Lowering ---- */

static uint16_t host_f32_to_bf16_rne(float f) {
    uint32_t bits;
    memcpy(&bits, &f, sizeof(bits));
    if ((bits & 0x7fffffffu) > 0x7f800000u) return (uint16_t)((bits >> 16) | 0x0040u);
    uint32_t lsb = (bits >> 16) & 1u;
    bits += 0x7fffu + lsb;
    return (uint16_t)(bits >> 16);
}

struct bf16_dag_ctx {
    const amdoss_ir_kernel *k;
    const struct aie2p_fifo_info *in_fifos[AIE2P_MAX_IN_FIFOS];
    uint32_t in_count;
    amdoss_ir_val elem_idx;
    struct aie2p_prog *prog;
    uint8_t next_x;   /* x0, x1 reserved for inputs; scratch x2..x7 */
    uint8_t next_dm;  /* dm0..dm3 */
    int err;
    struct amdoss_ir_diag *diag;
};

/* Check if SSA value is a bf16 leaf (load or const) and return its x register. */
static int try_bf16_xreg(struct bf16_dag_ctx *c, amdoss_ir_val v, uint8_t *out_x) {
    if (!v || v > c->k->inst_count) return 0;
    const struct ir_inst *in = &c->k->insts[v - 1u];
    /* Strip f32(bf16) or bf16(f32) casts transparently on leaves. */
    if (in->op == AMDOSS_IR_OP_CAST &&
        (in->type == AMDOSS_IR_F32 || in->type == AMDOSS_IR_BF16)) {
        return try_bf16_xreg(c, in->a, out_x);
    }
    if (in->op == AMDOSS_IR_OP_LOAD_GLOBAL) {
        if (!same_elem_index(c->k, in->b, c->elem_idx)) {
            c->err = -ENOTSUP;
            ir_diag_set(c->diag, in->line, 0,
                        "AIE2P bf16 elementwise load index must match store index");
            return 0;
        }
        for (uint32_t i = 0; i < c->in_count; ++i) {
            if (c->in_fifos[i]->param->val_id == in->a) {
                *out_x = (uint8_t)i; /* x0 for input 0, x1 for input 1 */
                return 1;
            }
        }
    }
    if (in->op == AMDOSS_IR_OP_CONST_F32) {
        if (c->next_x >= 8u) {
            c->err = -ENOMEM;
            ir_diag_set(c->diag, in->line, 0, "AIE2P bf16 expression exhausted vector x registers");
            return 0;
        }
        float fv;
        memcpy(&fv, &in->imm_u32, sizeof(fv));
        uint16_t bf = host_f32_to_bf16_rne(fv);
        uint8_t xr = c->next_x++;
        prog_emit(c->prog, "movxm r5, #0x%x", (unsigned)bf);
        prog_nops(c->prog, 2);
        prog_emit(c->prog, "vbcst.16 x%u, r5", xr);
        prog_nops(c->prog, 7);
        *out_x = xr;
        return 1;
    }
    return 0;
}

/* Lower bf16/f32 expression into an fp32 accumulator register dm0..dm3. */
static uint8_t lower_bf16_to_dm(struct bf16_dag_ctx *c, amdoss_ir_val v) {
    if (c->err || !v || v > c->k->inst_count) { c->err = -EINVAL; return 0; }
    const struct ir_inst *in = &c->k->insts[v - 1u];

    if (in->op == AMDOSS_IR_OP_CAST &&
        (in->type == AMDOSS_IR_F32 || in->type == AMDOSS_IR_BF16)) {
        return lower_bf16_to_dm(c, in->a);
    }

    uint8_t xr = 0;
    if (try_bf16_xreg(c, v, &xr)) {
        if (c->next_dm >= 4u) {
            c->err = -ENOMEM;
            ir_diag_set(c->diag, in->line, 0, "AIE2P bf16 expression exhausted dm accumulators");
            return 0;
        }
        uint8_t d = c->next_dm++;
        prog_emit(c->prog, "vconv.fp32.bf16 cml%u, x%u", d, xr);
        prog_nops(c->prog, 7);
        return d;
    }

    if (in->op == AMDOSS_IR_OP_MUL) {
        uint8_t xa = 0, xb = 0;
        if (try_bf16_xreg(c, in->a, &xa) && try_bf16_xreg(c, in->b, &xb)) {
            if (c->next_dm >= 4u) {
                c->err = -ENOMEM;
                ir_diag_set(c->diag, in->line, 0, "AIE2P bf16 expression exhausted dm accumulators");
                return 0;
            }
            uint8_t d = c->next_dm++;
            prog_emit(c->prog, "vmul.f dm%u, x%u, x%u, r3", d, xa, xb);
            prog_nops(c->prog, 7);
            return d;
        }
        c->err = -ENOTSUP;
        ir_diag_set(c->diag, in->line, 0,
                    "AIE2P bf16 mul requires bf16 leaf operands (loads or constants)");
        return 0;
    }

    if (in->op == AMDOSS_IR_OP_FMA) {
        uint8_t xa = 0, xb = 0;
        if (try_bf16_xreg(c, in->a, &xa) && try_bf16_xreg(c, in->b, &xb)) {
            uint8_t d_acc = lower_bf16_to_dm(c, in->c);
            if (c->err) return 0;
            prog_emit(c->prog, "vmac.f dm%u, dm%u, x%u, x%u, r3", d_acc, d_acc, xa, xb);
            prog_nops(c->prog, 7);
            return d_acc;
        }
        c->err = -ENOTSUP;
        ir_diag_set(c->diag, in->line, 0,
                    "AIE2P bf16 fma requires bf16 leaf multiplicands");
        return 0;
    }

    if (in->op == AMDOSS_IR_OP_ADD || in->op == AMDOSS_IR_OP_SUB) {
        /* Optimize vmul.f + vconv.fp32.bf16 when one side is MUL and other is leaf! */
        uint8_t da = lower_bf16_to_dm(c, in->a);
        uint8_t db = lower_bf16_to_dm(c, in->b);
        if (c->err) return 0;
        if (in->op == AMDOSS_IR_OP_ADD) {
            prog_emit(c->prog, "vadd.f dm%u, dm%u, dm%u, r4", da, da, db);
        } else {
            prog_emit(c->prog, "vsub.f dm%u, dm%u, dm%u, r4", da, da, db);
        }
        prog_nops(c->prog, 7);
        return da;
    }

    c->err = -ENOTSUP;
    ir_diag_set(c->diag, in->line, 0,
                "AIE2P bf16 backend does not support IR op %d in vector expression", (int)in->op);
    return 0;
}

static int emit_aie2p_vec_bf16(const amdoss_ir_kernel *k,
                               const struct aie2p_fifo_info *fifos,
                               uint32_t fifo_count,
                               const struct ir_inst *store,
                               struct aie2p_prog *prog,
                               struct amdoss_ir_diag *diag) {
    const struct aie2p_fifo_info *ins[AIE2P_MAX_IN_FIFOS] = { NULL, NULL };
    const struct aie2p_fifo_info *out = NULL;
    uint32_t nin = 0u, nout = 0u;
    for (uint32_t i = 0; i < fifo_count; ++i) {
        if (fifos[i].is_input) ins[nin++] = &fifos[i];
        else { out = &fifos[i]; nout++; }
    }
    if (!out || nin == 0u || nin > 2u || nout != 1u) {
        ir_diag_set(diag, 0, 0, "AIE2P bf16 kernel requires 1..2 inputs and exactly 1 output");
        return -EINVAL;
    }
    if (store->a != out->param->val_id) {
        ir_diag_set(diag, store->line, 0, "AIE2P bf16 elementwise store must target the output FIFO");
        return -EINVAL;
    }
    uint32_t depth = out->depth;
    for (uint32_t i = 0; i < nin; ++i) {
        if (ins[i]->tile_elems != out->tile_elems || ins[i]->depth != depth) {
            ir_diag_set(diag, 0, 0,
                        "AIE2P bf16 elementwise kernel requires matching tile sizes and FIFO depths");
            return -EINVAL;
        }
    }

    char s0[96], s1[96], s2[96];
    prog_label(prog, "__start");
    prog_emit(prog, "mov crrnd, #0xc");
    prog_emit_bundle2(prog, "mova r0, #0x1", "mova r1, #-0x1");
    prog_nops(prog, 4);

    prog_label(prog, ".Lchunk");
    for (uint32_t b = 0; b < depth; ++b) {
        snprintf(s0, sizeof(s0), "movxm p2, #%s_buff_%u", ins[0]->param->name, b);
        snprintf(s1, sizeof(s1), "movxm p3, #%s_buff_%u", out->param->name, b);
        if (nin == 2u) {
            snprintf(s2, sizeof(s2), "movxm p4, #%s_buff_%u", ins[1]->param->name, b);
            prog_emit_bundle3(prog, s0, s1, s2);
        } else {
            prog_emit_bundle2(prog, s0, s1);
        }
        prog_emit(prog, "jl #process");
        prog_nops(prog, 5);
    }
    prog_emit(prog, "j #.Lchunk");
    prog_nops(prog, 5);

    prog_label(prog, "process");
    for (uint32_t i = 0; i < nin; ++i) {
        prog_emit(prog, "acq #%s_cons_lock, r1", ins[i]->param->name);
        prog_nops(prog, 3);
    }
    prog_emit(prog, "acq #%s_prod_lock, r1", out->param->name);
    prog_nops(prog, 3);

    uint32_t tile_bytes = out->tile_elems * 2u;
    if (tile_bytes <= 1023u) prog_emit(prog, "mova r2, #%s_bytes", out->param->name);
    else prog_emit(prog, "movxm r2, #%s_bytes", out->param->name);
    prog_emit_bundle2(prog, "mova r3, #0x33c", "mova r4, #0x3c");
    prog_nops(prog, 3);

    prog_label(prog, ".Lvector");
    /* Pack 64-byte vector load + counter decrement! */
    prog_emit_bundle2(prog, "vlda x0, [p2], #0x40", "add r2, r2, #-0x40");
    if (nin == 2u) {
        prog_emit(prog, "vlda x1, [p4], #0x40");
    }
    prog_nops(prog, 7);

    struct bf16_dag_ctx dctx;
    memset(&dctx, 0, sizeof(dctx));
    dctx.k = k;
    dctx.in_fifos[0] = ins[0];
    dctx.in_fifos[1] = ins[1];
    dctx.in_count = nin;
    dctx.elem_idx = store->b;
    dctx.prog = prog;
    dctx.next_x = (uint8_t)nin;
    dctx.next_dm = 0;
    dctx.diag = diag;

    uint8_t res_dm = lower_bf16_to_dm(&dctx, store->c);
    if (dctx.err) return dctx.err;

    prog_emit(prog, "vst.conv.bf16.fp32 cml%u, [p3], #0x40", res_dm);
    prog_emit(prog, "jnz r2, #.Lvector");
    prog_nops(prog, 7);

    for (uint32_t i = 0; i < nin; ++i) {
        prog_emit(prog, "rel #%s_prod_lock, r0", ins[i]->param->name);
    }
    prog_emit(prog, "rel #%s_cons_lock, r0", out->param->name);
    prog_emit(prog, "ret lr");
    prog_nops(prog, 5);
    return prog->overflow ? -ENOMEM : 0;
}

/* ---- Top-Level AIE2P Compiler Pipeline ---- */

int amdoss_ir_compile_aie2p(const amdoss_ir_module *mod,
                            struct amdoss_ir_aie2p_output *out,
                            struct amdoss_ir_diag *diag) {
    if (!mod || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));

    int rc = amdoss_ir_verify(mod, diag);
    if (rc) return rc;
    if (mod->kernel_count != 1u) {
        ir_diag_set(diag, 0, 0, "AIE2P compilation currently supports 1 kernel per module");
        return -ENOTSUP;
    }

    const amdoss_ir_kernel *k = mod->kernels[0];
    struct aie2p_fifo_info fifos[AIE2P_MAX_IN_FIFOS + AIE2P_MAX_OUT_FIFOS];
    uint32_t fifo_count = 0u, in_count = 0u, out_count = 0u;
    rc = collect_and_validate_fifos(k, fifos, &fifo_count, &in_count, &out_count, diag);
    if (rc) return rc;

    /* Classify kernel body and reject unsupported CF/memory ops rather than silently ignoring them. */
    const struct ir_inst *mv_inst = NULL;
    const struct ir_inst *store_inst = NULL;
    uint32_t store_count = 0u;
    for (uint32_t i = 0; i < k->inst_count; ++i) {
        const struct ir_inst *in = &k->insts[i];
        if (in->dead) continue;
        if ((in->op >= AMDOSS_IR_OP_IF_BEGIN && in->op <= AMDOSS_IR_OP_LOOP_END) ||
            in->op == AMDOSS_IR_OP_BARRIER ||
            in->op == AMDOSS_IR_OP_LOAD_SHARED ||
            in->op == AMDOSS_IR_OP_STORE_SHARED ||
            in->op == AMDOSS_IR_OP_ATOMIC_ADD_U32 ||
            in->op == AMDOSS_IR_OP_WAVE_SHUFFLE ||
            in->op == AMDOSS_IR_OP_WAVE_REDUCE_SUM ||
            in->op == AMDOSS_IR_OP_WAVE_REDUCE_MAX ||
            in->op == AMDOSS_IR_OP_WMMA_F32_16X16X16) {
            ir_diag_set(diag, in->line, 0,
                        "AIE2P backend does not support control-flow or GPU-only op %d",
                        (int)in->op);
            return -ENOTSUP;
        }
        if (in->op == AMDOSS_IR_OP_NPU_MATVEC_BF16) mv_inst = in;
        if (in->op == AMDOSS_IR_OP_STORE_GLOBAL) {
            store_inst = in;
            store_count++;
        }
    }

    struct aie2p_prog prog;
    prog_init(&prog);

    if (mv_inst) {
        rc = emit_aie2p_matvec_bf16(k, mv_inst, &prog, diag);
    } else if (store_count == 1u && store_inst) {
        /* Determine element type from output FIFO. */
        enum amdoss_ir_type out_ety = AMDOSS_IR_VOID;
        for (uint32_t i = 0; i < fifo_count; ++i) {
            if (!fifos[i].is_input) out_ety = fifos[i].param->elem_type;
        }
        if (out_ety == AMDOSS_IR_I32 || out_ety == AMDOSS_IR_U32) {
            rc = emit_aie2p_scalar_i32(k, fifos, fifo_count, store_inst, &prog, diag);
        } else if (out_ety == AMDOSS_IR_BF16) {
            rc = emit_aie2p_vec_bf16(k, fifos, fifo_count, store_inst, &prog, diag);
        } else {
            ir_diag_set(diag, 0, 0, "AIE2P elementwise supports i32 and bf16 output types");
            rc = -ENOTSUP;
        }
    } else {
        ir_diag_set(diag, 0, 0,
                    "AIE2P backend requires either npu_matvec_bf16() or a single elementwise store");
        rc = -ENOTSUP;
    }
    if (rc) return rc;

    char *placed_mlir = generate_placed_mlir(fifos, fifo_count);
    char *core_asm = prog_to_text(&prog);
    if (!placed_mlir || !core_asm) {
        free(placed_mlir);
        free(core_asm);
        return -ENOMEM;
    }

    char *phys_mlir = NULL;
    size_t phys_mlir_sz = 0u;
    char *sym_equs = NULL;
    size_t sym_equs_sz = 0u;
    char *full_asm = NULL;
    uint8_t *code = NULL;
    size_t code_sz = 0u;
    uint8_t *elf = NULL;
    size_t elf_sz = 0u;
    void *elfs_cdo = NULL;
    size_t elfs_cdo_sz = 0u;
    void *init_cdo = NULL;
    size_t init_cdo_sz = 0u;
    void *enable_cdo = NULL;
    size_t enable_cdo_sz = 0u;
    void *pdi = NULL;
    size_t pdi_sz = 0u;
    char *rt_mlir = NULL;
    size_t rt_mlir_sz = 0u;
    void *insts = NULL;
    size_t insts_sz = 0u;
    char nbuf[256];

    /* Step 1: Lower placed MLIR -> physical MLIR + .equ FIFO symbols. */
    nbuf[0] = '\0';
    rc = amdoss_npu_irgen(placed_mlir, strlen(placed_mlir), &phys_mlir, &phys_mlir_sz,
                          nbuf, sizeof(nbuf));
    if (rc) {
        ir_diag_set(diag, 0, 0, "amdoss_npu_irgen failed: %s", nbuf);
        goto fail;
    }
    nbuf[0] = '\0';
    rc = amdoss_npu_irgen_symbols(placed_mlir, strlen(placed_mlir), &sym_equs, &sym_equs_sz,
                                  nbuf, sizeof(nbuf));
    if (rc) {
        ir_diag_set(diag, 0, 0, "amdoss_npu_irgen_symbols failed: %s", nbuf);
        goto fail;
    }

    /* Step 2: Prepend .equ symbol definitions and assemble AIE2P core program. */
    struct ir_strbuf full_sb;
    ir_sb_init(&full_sb);
    ir_sb_append(&full_sb, sym_equs);
    ir_sb_append(&full_sb, "\n");
    ir_sb_append(&full_sb, core_asm);
    full_asm = ir_sb_take(&full_sb);
    if (!full_asm) { rc = -ENOMEM; goto fail; }

    unsigned err_line = 0u;
    rc = amdoss_aie2p_assemble(full_asm, &code, &code_sz, &err_line);
    if (rc) {
        ir_diag_set(diag, err_line, 0, "AIE2P assembler failed: %s", amdoss_aie2p_last_error());
        goto fail;
    }

    /* Step 3: Mandatory zero-hazard verification (CTO Condition 6). */
    struct amdoss_aie2p_hazard hz[4];
    size_t hz_count = 0u, hz_err_off = 0u;
    rc = amdoss_aie2p_check(code, code_sz, hz, 4u, &hz_count, &hz_err_off);
    if (rc) {
        ir_diag_set(diag, 0, 0, "AIE2P hazard checker decode error at offset %zu", hz_err_off);
        goto fail;
    }
    if (hz_count > 0u) {
        ir_diag_set(diag, 0, 0,
                    "AIE2P internal pipeline hazard (%zu total): reg %s need %u got %u",
                    hz_count, hz[0].reg, hz[0].need, hz[0].distance);
        rc = -EFAULT;
        goto fail;
    }

    /* Step 4: Wrap core code in ELF32, emit elfs/init/enable CDOs, build PDI. */
    rc = amdoss_aie2p_write_elf(code, code_sz, &elf, &elf_sz);
    if (rc) { ir_diag_set(diag, 0, 0, "amdoss_aie2p_write_elf failed"); goto fail; }

    struct amdoss_aie2p_elf core_elf = { 0u, 2u, elf, elf_sz };
    rc = amdoss_aie2p_elfs_cdo(&core_elf, 1u, &elfs_cdo, &elfs_cdo_sz);
    if (rc) { ir_diag_set(diag, 0, 0, "amdoss_aie2p_elfs_cdo failed"); goto fail; }

    rc = amdoss_npu_cdo_generate(AMDOSS_NPU_CDO_INIT, phys_mlir, phys_mlir_sz,
                                 &init_cdo, &init_cdo_sz);
    if (rc) {
        ir_diag_set(diag, 0, 0, "amdoss_npu_cdo_generate(INIT): %s", amdoss_npu_cdo_last_error());
        goto fail;
    }
    rc = amdoss_npu_cdo_generate(AMDOSS_NPU_CDO_ENABLE, phys_mlir, phys_mlir_sz,
                                 &enable_cdo, &enable_cdo_sz);
    if (rc) {
        ir_diag_set(diag, 0, 0, "amdoss_npu_cdo_generate(ENABLE): %s", amdoss_npu_cdo_last_error());
        goto fail;
    }

    struct amdoss_npu_cdo cdos[3] = {
        { elfs_cdo, elfs_cdo_sz },
        { init_cdo, init_cdo_sz },
        { enable_cdo, enable_cdo_sz }
    };
    rc = amdoss_npu_pdi_build(cdos, 3u, 0x14ca8093u, 1u, 0u, &pdi, &pdi_sz);
    if (rc) { ir_diag_set(diag, 0, 0, "amdoss_npu_pdi_build failed"); goto fail; }

    /* Step 5: Lower runtime_sequence -> insts.bin. */
    nbuf[0] = '\0';
    rc = amdoss_npu_runtime(phys_mlir, phys_mlir_sz, &rt_mlir, &rt_mlir_sz, nbuf, sizeof(nbuf));
    if (rc) {
        ir_diag_set(diag, 0, 0, "amdoss_npu_runtime failed: %s", nbuf);
        goto fail;
    }
    rc = amdoss_npu_insts_generate(rt_mlir, rt_mlir_sz, NULL, &insts, &insts_sz);
    if (rc) {
        ir_diag_set(diag, 0, 0, "amdoss_npu_insts_generate: %s", amdoss_npu_insts_last_error());
        goto fail;
    }

    out->pdi = (uint8_t *)pdi;
    out->pdi_size = pdi_sz;
    out->insts = (uint8_t *)insts;
    out->insts_size = insts_sz;
    out->placed_mlir = placed_mlir;
    out->core_asm = full_asm;
    out->bundle_count = prog.bundle_count;
    out->packed_bundles = prog.packed_bundles;

    free(core_asm);
    free(phys_mlir);
    free(sym_equs);
    free(code);
    free(elf);
    free(elfs_cdo);
    free(init_cdo);
    free(enable_cdo);
    free(rt_mlir);
    return 0;

fail:
    free(placed_mlir);
    free(core_asm);
    free(full_asm);
    free(phys_mlir);
    free(sym_equs);
    free(code);
    free(elf);
    free(elfs_cdo);
    free(init_cdo);
    free(enable_cdo);
    free(pdi);
    free(rt_mlir);
    free(insts);
    return rc ? rc : -EINVAL;
}

int amdoss_ir_compile_source_aie2p(const char *source,
                                   struct amdoss_ir_aie2p_output *out,
                                   struct amdoss_ir_diag *diag) {
    amdoss_ir_module *mod = NULL;
    int rc = amdoss_ir_parse_source(source, &mod, diag);
    if (rc) return rc;
    rc = amdoss_ir_optimize(mod);
    if (rc) {
        amdoss_ir_module_destroy(mod);
        return rc;
    }
    rc = amdoss_ir_compile_aie2p(mod, out, diag);
    amdoss_ir_module_destroy(mod);
    return rc;
}
