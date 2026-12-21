/* SPDX-License-Identifier: MIT */
/* Static GFX11 hazard checker for .kiln.s assembly.
 * Verifies:
 *  - vmcnt hazards (reading VGPR loaded by global_load/scratch_load before waitcnt)
 *  - lgkmcnt hazards (reading SGPR/VGPR loaded by s_load/ds_load/ds_bpermute before waitcnt)
 *  - vscnt hazards (s_barrier while global/scratch stores are outstanding)
 *  - depctr hazards (VALU writing SGPR read by SMEM/VMEM saddr without depctr_va_sdst(0))
 *  - WMMA operand aliasing (vdst overlapping src0/src1 or partially overlapping src2)
 *  - VGPR/SGPR bounds against declared .vgprs/.sgprs directives */
#include "ir_internal.h"

#include <ctype.h>
#include <errno.h>

struct reg_range {
    char bank; /* 'v' or 's' or 0 */
    unsigned lo;
    unsigned hi; /* inclusive */
};

static void record_hazard(struct kiln_gfx11_hazard *out, size_t max, size_t *count,
                          enum kiln_gfx11_hazard_kind kind, unsigned line,
                          const char *reg, const char *fmt, ...) {
    size_t idx = (*count)++;
    if (!out || idx >= max) return;
    struct kiln_gfx11_hazard *h = &out[idx];
    memset(h, 0, sizeof(*h));
    h->kind = kind;
    h->line = line;
    if (reg) snprintf(h->reg, sizeof(h->reg), "%s", reg);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(h->message, sizeof(h->message), fmt, ap);
    va_end(ap);
}

static int parse_reg_token(const char *tok, struct reg_range *out) {
    while (*tok == ' ' || *tok == '\t' || *tok == '-' || *tok == '|') tok++;
    if ((tok[0] != 'v' && tok[0] != 's') || !tok[1]) return 0;
    char bank = tok[0];
    if (isdigit((unsigned char)tok[1])) {
        char *end = NULL;
        unsigned long n = strtoul(tok + 1, &end, 10);
        if (end && (*end == '\0' || *end == '.' || *end == '|' || isspace((unsigned char)*end))) {
            if (n > 255ul) return 0;
            out->bank = bank;
            out->lo = (unsigned)n;
            out->hi = (unsigned)n;
            return 1;
        }
    } else if (tok[1] == '[') {
        char *end1 = NULL;
        unsigned long lo = strtoul(tok + 2, &end1, 10);
        if (end1 && *end1 == ':') {
            char *end2 = NULL;
            unsigned long hi = strtoul(end1 + 1, &end2, 10);
            if (end2 && *end2 == ']' && lo <= hi && hi <= 255ul) {
                out->bank = bank;
                out->lo = (unsigned)lo;
                out->hi = (unsigned)hi;
                return 1;
            }
        }
    }
    return 0;
}

static int ranges_overlap(const struct reg_range *a, const struct reg_range *b) {
    if (a->bank != b->bank || !a->bank) return 0;
    return a->lo <= b->hi && b->lo <= a->hi;
}

static int ranges_equal(const struct reg_range *a, const struct reg_range *b) {
    return a->bank == b->bank && a->lo == b->lo && a->hi == b->hi;
}

static int starts_with(const char *s, const char *pfx) {
    return strncmp(s, pfx, strlen(pfx)) == 0;
}

struct vmcnt_entry {
    unsigned lo;
    unsigned hi;
    uint64_t raw_reported[4];
    uint64_t waw_reported[4];
};

static int reg_bit_test_and_set(uint64_t mask[4], unsigned reg) {
    if (reg >= 256u) return 0;
    uint64_t bit = 1ull << (reg & 63u);
    if (mask[reg >> 6] & bit) return 1;
    mask[reg >> 6] |= bit;
    return 0;
}

static void vmcnt_fifo_trim(struct vmcnt_entry *q, size_t *qlen, unsigned keep) {
    /* On GFX11, s_waitcnt vmcnt(63) is a hardware no-op (max waitable count is 62). */
    if (keep >= 63u) return;
    if (*qlen > (size_t)keep) {
        size_t drop = *qlen - (size_t)keep;
        if (keep > 0u) {
            memmove(q, q + drop, (size_t)keep * sizeof(*q));
        }
        *qlen = (size_t)keep;
    }
}

int kiln_gfx11_check_hazards(const char *asm_source,
                               struct kiln_gfx11_hazard *out_hazards,
                               size_t max_hazards, size_t *out_count) {
    if (!asm_source || !out_count) return -EINVAL;
    *out_count = 0u;

    struct vmcnt_entry vmcnt_q[64];
    size_t vmcnt_q_len = 0u;
    uint8_t lgkm_v_pending[256];
    uint8_t lgkm_s_pending[128];
    uint8_t valu_s_pending[128];
    int vscnt_pending = 0;

    unsigned max_vgprs = 256u;
    unsigned max_sgprs = 128u;
    int in_kernel = 0;

    memset(vmcnt_q, 0, sizeof(vmcnt_q));
    memset(lgkm_v_pending, 0, sizeof(lgkm_v_pending));
    memset(lgkm_s_pending, 0, sizeof(lgkm_s_pending));
    memset(valu_s_pending, 0, sizeof(valu_s_pending));

    const char *p = asm_source;
    unsigned line_no = 0u;
    while (*p) {
        line_no++;
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[256];
        if (len >= sizeof(line)) len = sizeof(line) - 1u;
        memcpy(line, p, len);
        line[len] = '\0';
        p = eol ? eol + 1 : p + strlen(p);

        /* Strip comments (; or //). */
        for (size_t i = 0; line[i]; ++i) {
            if (line[i] == ';' || (line[i] == '/' && line[i + 1] == '/')) {
                line[i] = '\0';
                break;
            }
        }
        char *s = line;
        while (*s && isspace((unsigned char)*s)) s++;
        size_t slen = strlen(s);
        while (slen > 0u && isspace((unsigned char)s[slen - 1u])) s[--slen] = '\0';
        if (!*s) continue;

        /* Skip labels. */
        if (s[slen - 1u] == ':') continue;

        /* Directives. */
        if (s[0] == '.') {
            if (starts_with(s, ".kernel ")) {
                in_kernel = 1;
                max_vgprs = 256u;
                max_sgprs = 128u;
                vmcnt_q_len = 0u;
                memset(lgkm_v_pending, 0, sizeof(lgkm_v_pending));
                memset(lgkm_s_pending, 0, sizeof(lgkm_s_pending));
                memset(valu_s_pending, 0, sizeof(valu_s_pending));
                vscnt_pending = 0;
            } else if (starts_with(s, ".end_kernel")) {
                in_kernel = 0;
            } else if (starts_with(s, ".vgprs ")) {
                max_vgprs = (unsigned)strtoul(s + 7, NULL, 10);
            } else if (starts_with(s, ".sgprs ")) {
                max_sgprs = (unsigned)strtoul(s + 7, NULL, 10);
            }
            continue;
        }
        if (!in_kernel) continue;

        /* Split mnemonic and comma-separated operands. */
        char mnem[64];
        size_t mi = 0u;
        while (s[mi] && !isspace((unsigned char)s[mi]) && mi + 1u < sizeof(mnem)) {
            mnem[mi] = s[mi];
            mi++;
        }
        mnem[mi] = '\0';
        char *rest = s + mi;
        while (*rest && isspace((unsigned char)*rest)) rest++;

        /* Wait instructions clear pending trackers. */
        if (strcmp(mnem, "s_waitcnt") == 0) {
            const char *vm = strstr(rest, "vmcnt(");
            if (vm) {
                char *endp = NULL;
                unsigned long keep = strtoul(vm + 6, &endp, 10);
                if (endp && *endp == ')') {
                    vmcnt_fifo_trim(vmcnt_q, &vmcnt_q_len, (unsigned)keep);
                }
            }
            if (strstr(rest, "lgkmcnt(0)")) {
                memset(lgkm_v_pending, 0, sizeof(lgkm_v_pending));
                memset(lgkm_s_pending, 0, sizeof(lgkm_s_pending));
            }
            continue;
        }
        if (strcmp(mnem, "s_waitcnt_vmcnt") == 0) {
            const char *comma = strchr(rest, ',');
            if (comma) {
                const char *val = comma + 1;
                while (*val && isspace((unsigned char)*val)) val++;
                if (isdigit((unsigned char)*val)) {
                    unsigned keep = (unsigned)strtoul(val, NULL, 0);
                    vmcnt_fifo_trim(vmcnt_q, &vmcnt_q_len, keep);
                }
            }
            continue;
        }
        if (strcmp(mnem, "s_waitcnt_vscnt") == 0) {
            const char *comma = strchr(rest, ',');
            if (comma) {
                const char *val = comma + 1;
                while (*val && isspace((unsigned char)*val)) val++;
                if (val[0] == '0' && (val[1] == '\0' || isspace((unsigned char)val[1]))) {
                    vscnt_pending = 0;
                }
            }
            continue;
        }
        if (strcmp(mnem, "s_waitcnt_depctr") == 0 || strcmp(mnem, "s_wait_alu") == 0) {
            if (strstr(rest, "depctr_va_sdst(0)") || strstr(rest, "0x0")) {
                memset(valu_s_pending, 0, sizeof(valu_s_pending));
            }
            continue;
        }
        /* GFX12 split wait counters & s_wait_idle. */
        if (strcmp(mnem, "s_wait_loadcnt") == 0) {
            unsigned keep = (unsigned)strtoul(rest, NULL, 0);
            vmcnt_fifo_trim(vmcnt_q, &vmcnt_q_len, keep);
            continue;
        }
        if (strcmp(mnem, "s_wait_storecnt") == 0) {
            if (strtoul(rest, NULL, 0) == 0ul) vscnt_pending = 0;
            continue;
        }
        if (strcmp(mnem, "s_wait_dscnt") == 0) {
            if (strtoul(rest, NULL, 0) == 0ul)
                memset(lgkm_v_pending, 0, sizeof(lgkm_v_pending));
            continue;
        }
        if (strcmp(mnem, "s_wait_kmcnt") == 0) {
            if (strtoul(rest, NULL, 0) == 0ul)
                memset(lgkm_s_pending, 0, sizeof(lgkm_s_pending));
            continue;
        }
        if (strcmp(mnem, "s_wait_loadcnt_dscnt") == 0) {
            unsigned v = (unsigned)strtoul(rest, NULL, 0);
            vmcnt_fifo_trim(vmcnt_q, &vmcnt_q_len, (v >> 4) & 0x3Fu);
            if ((v & 0xFu) == 0u) memset(lgkm_v_pending, 0, sizeof(lgkm_v_pending));
            continue;
        }
        if (strcmp(mnem, "s_wait_storecnt_dscnt") == 0) {
            unsigned v = (unsigned)strtoul(rest, NULL, 0);
            if (((v >> 4) & 0x3Fu) == 0u) vscnt_pending = 0;
            if ((v & 0xFu) == 0u) memset(lgkm_v_pending, 0, sizeof(lgkm_v_pending));
            continue;
        }
        if (strcmp(mnem, "s_wait_idle") == 0) {
            vmcnt_q_len = 0u;
            vscnt_pending = 0;
            memset(lgkm_v_pending, 0, sizeof(lgkm_v_pending));
            memset(lgkm_s_pending, 0, sizeof(lgkm_s_pending));
            memset(valu_s_pending, 0, sizeof(valu_s_pending));
            continue;
        }
        if (strcmp(mnem, "s_barrier") == 0 || strcmp(mnem, "s_barrier_signal") == 0) {
            if (vscnt_pending) {
                record_hazard(out_hazards, max_hazards, out_count,
                              KILN_GFX11_HAZARD_VSCNT, line_no, "vscnt",
                              "%s executed with outstanding global/scratch stores (missing storecnt/vscnt wait)",
                              mnem);
            }
            continue;
        }
        if (strcmp(mnem, "s_barrier_wait") == 0 || strcmp(mnem, "s_barrier_leave") == 0) {
            continue;
        }

        /* Tokenize comma-separated operands (bracket-aware for neg_lo:[1,1,0], etc.). */
        char *ops[8];
        int nops = 0;
        char *cur = rest;
        while (*cur && nops < 8) {
            while (*cur && isspace((unsigned char)*cur)) cur++;
            if (!*cur) break;
            ops[nops++] = cur;
            int brk = 0;
            char *comma = NULL;
            for (char *scan = cur; *scan; ++scan) {
                if (*scan == '[') brk++;
                else if (*scan == ']' && brk > 0) brk--;
                else if (*scan == ',' && brk == 0) { comma = scan; break; }
            }
            if (!comma) break;
            *comma = '\0';
            cur = comma + 1;
        }

        struct reg_range r[8];
        int has_r[8];
        for (int i = 0; i < nops; ++i) {
            /* Strip trailing whitespace / modifiers like glc/offset: */
            char *tok = ops[i];
            while (*tok && isspace((unsigned char)*tok)) tok++;
            char *sp = tok;
            while (*sp && !isspace((unsigned char)*sp)) sp++;
            *sp = '\0';
            has_r[i] = parse_reg_token(tok, &r[i]);
        }

        /* Bounds check all register operands against .vgprs / .sgprs. */
        for (int i = 0; i < nops; ++i) {
            if (!has_r[i]) continue;
            if (r[i].bank == 'v' && r[i].hi >= max_vgprs) {
                char rname[24];
                snprintf(rname, sizeof(rname), "v%u", r[i].hi);
                record_hazard(out_hazards, max_hazards, out_count,
                              KILN_GFX11_HAZARD_REG_BOUNDS, line_no, rname,
                              "%s uses v%u >= declared .vgprs %u", mnem, r[i].hi, max_vgprs);
            }
            if (r[i].bank == 's' && r[i].hi >= max_sgprs) {
                char rname[24];
                snprintf(rname, sizeof(rname), "s%u", r[i].hi);
                record_hazard(out_hazards, max_hazards, out_count,
                              KILN_GFX11_HAZARD_REG_BOUNDS, line_no, rname,
                              "%s uses s%u >= declared .sgprs %u", mnem, r[i].hi, max_sgprs);
            }
        }

        /* WMMA operand aliasing check (CTO Condition 1: allow exact vdst == src2,
         * forbid any overlap with src0/src1 or partial overlap with src2). */
        if (starts_with(mnem, "v_wmma_") && nops >= 4 &&
            has_r[0] && has_r[1] && has_r[2] && has_r[3]) {
            if (ranges_overlap(&r[0], &r[1]) || ranges_overlap(&r[0], &r[2])) {
                record_hazard(out_hazards, max_hazards, out_count,
                              KILN_GFX11_HAZARD_WMMA_OVERLAP, line_no, ops[0],
                              "%s destination %s overlaps A/B matrix operand", mnem, ops[0]);
            }
            if (ranges_overlap(&r[0], &r[3]) && !ranges_equal(&r[0], &r[3])) {
                record_hazard(out_hazards, max_hazards, out_count,
                              KILN_GFX11_HAZARD_WMMA_OVERLAP, line_no, ops[0],
                              "%s destination %s partially overlaps accumulator %s",
                              mnem, ops[0], ops[3]);
            }
        }

        /* Classify reads vs writes. */
        int is_atomic = starts_with(mnem, "global_atomic_");
        int is_store = starts_with(mnem, "global_store_") ||
                       starts_with(mnem, "scratch_store_") ||
                       starts_with(mnem, "ds_store_");
        int is_global_load = starts_with(mnem, "global_load_") ||
                             starts_with(mnem, "scratch_load_") ||
                             is_atomic;
        int is_s_load = starts_with(mnem, "s_load_");
        int is_ds_load = starts_with(mnem, "ds_load_") ||
                         strcmp(mnem, "ds_bpermute_b32") == 0;
        int is_cmp = starts_with(mnem, "s_cmp_") || starts_with(mnem, "v_cmp_");
        int is_fmac = starts_with(mnem, "v_fmac_");
        int is_carry_2dst = starts_with(mnem, "v_add_co_") ||
                            starts_with(mnem, "v_sub_co_") ||
                            starts_with(mnem, "v_subrev_co_");

        /* Check source reads against pending trackers.
         * Carry ops write two destinations: v_add_co_ci_u32_e64 vdst(0), sdst(1), src0(2), src1(3), carry_in(4),
         * so first_src=2 skips vdst and sdst while checking src0, src1, and carry_in. */
        int first_src = (is_store || starts_with(mnem, "s_cmp_")) ? 0 : (is_carry_2dst ? 2 : 1);
        for (int i = 0; i < nops; ++i) {
            if (!has_r[i]) continue;
            int is_read = (i >= first_src) || (is_fmac && i == 0);
            if (!is_read) continue;
            if (r[i].bank == 'v') {
                for (unsigned reg = r[i].lo; reg <= r[i].hi; ++reg) {
                    int hit = -1;
                    for (int qi = (int)vmcnt_q_len - 1; qi >= 0; --qi) {
                        if (reg >= vmcnt_q[qi].lo && reg <= vmcnt_q[qi].hi) {
                            hit = qi;
                            break;
                        }
                    }
                    if (hit >= 0) {
                        if (!reg_bit_test_and_set(vmcnt_q[hit].raw_reported, reg)) {
                            char rname[24];
                            snprintf(rname, sizeof(rname), "v%u", reg);
                            record_hazard(out_hazards, max_hazards, out_count,
                                          KILN_GFX11_HAZARD_VMCNT, line_no, rname,
                                          "%s reads v%u with pending VMEM load (missing s_waitcnt vmcnt(%zu))",
                                          mnem, reg, vmcnt_q_len - 1u - (size_t)hit);
                        }
                    }
                    if (lgkm_v_pending[reg]) {
                        char rname[24];
                        snprintf(rname, sizeof(rname), "v%u", reg);
                        record_hazard(out_hazards, max_hazards, out_count,
                                      KILN_GFX11_HAZARD_LGKMCNT, line_no, rname,
                                      "%s reads v%u with pending LDS/bpermute op (missing s_waitcnt lgkmcnt(0))",
                                      mnem, reg);
                        lgkm_v_pending[reg] = 0;
                    }
                }
            } else if (r[i].bank == 's') {
                for (unsigned reg = r[i].lo; reg <= r[i].hi && reg < 128u; ++reg) {
                    if (lgkm_s_pending[reg]) {
                        char rname[24];
                        snprintf(rname, sizeof(rname), "s%u", reg);
                        record_hazard(out_hazards, max_hazards, out_count,
                                      KILN_GFX11_HAZARD_LGKMCNT, line_no, rname,
                                      "%s reads s%u with pending SMEM load (missing s_waitcnt lgkmcnt(0))",
                                      mnem, reg);
                        lgkm_s_pending[reg] = 0;
                    }
                    if ((is_s_load || is_global_load || is_store || starts_with(mnem, "s_")) &&
                        valu_s_pending[reg]) {
                        char rname[24];
                        snprintf(rname, sizeof(rname), "s%u", reg);
                        record_hazard(out_hazards, max_hazards, out_count,
                                      KILN_GFX11_HAZARD_DEPCTR, line_no, rname,
                                      "%s uses s%u written by VALU without s_waitcnt_depctr depctr_va_sdst(0)",
                                      mnem, reg);
                        valu_s_pending[reg] = 0;
                    }
                }
            }
        }

        /* Update pending write trackers. */
        if (starts_with(mnem, "global_store_") || starts_with(mnem, "scratch_store_") ||
            is_atomic) {
            vscnt_pending = 1;
        }
        if (!is_store && !starts_with(mnem, "s_cmp_") && nops > 0 && has_r[0]) {
            if (r[0].bank == 'v') {
                /* WAW check: writing a VGPR with an outstanding unwaited VMEM/LDS load. */
                if (!is_fmac) {
                    for (unsigned reg = r[0].lo; reg <= r[0].hi; ++reg) {
                        int hit = -1;
                        for (int qi = (int)vmcnt_q_len - 1; qi >= 0; --qi) {
                            if (reg >= vmcnt_q[qi].lo && reg <= vmcnt_q[qi].hi) {
                                hit = qi;
                                break;
                            }
                        }
                        if (hit >= 0) {
                            if (!reg_bit_test_and_set(vmcnt_q[hit].waw_reported, reg)) {
                                char rname[24];
                                snprintf(rname, sizeof(rname), "v%u", reg);
                                record_hazard(out_hazards, max_hazards, out_count,
                                              KILN_GFX11_HAZARD_VMCNT, line_no, rname,
                                              "%s writes v%u with pending VMEM load (WAW hazard)",
                                              mnem, reg);
                            }
                        }
                        if (lgkm_v_pending[reg]) {
                            char rname[24];
                            snprintf(rname, sizeof(rname), "v%u", reg);
                            record_hazard(out_hazards, max_hazards, out_count,
                                          KILN_GFX11_HAZARD_LGKMCNT, line_no, rname,
                                          "%s writes v%u with pending LDS/bpermute op (WAW hazard)",
                                          mnem, reg);
                        }
                    }
                }
                if (is_global_load) {
                    if (vmcnt_q_len == 64u) {
                        char rname[24];
                        snprintf(rname, sizeof(rname), "v%u", r[0].lo);
                        record_hazard(out_hazards, max_hazards, out_count,
                                      KILN_GFX11_HAZARD_VMCNT, line_no, rname,
                                      "%s exceeds 64-entry VMEM FIFO without s_waitcnt",
                                      mnem);
                        memmove(vmcnt_q, vmcnt_q + 1, 63u * sizeof(*vmcnt_q));
                        vmcnt_q_len = 63u;
                    }
                    memset(&vmcnt_q[vmcnt_q_len], 0, sizeof(vmcnt_q[vmcnt_q_len]));
                    vmcnt_q[vmcnt_q_len].lo = r[0].lo;
                    vmcnt_q[vmcnt_q_len].hi = r[0].hi;
                    vmcnt_q_len++;
                }
                for (unsigned reg = r[0].lo; reg <= r[0].hi; ++reg) {
                    lgkm_v_pending[reg] = is_ds_load ? 1u : 0u;
                }
            } else if (r[0].bank == 's') {
                for (unsigned reg = r[0].lo; reg <= r[0].hi && reg < 128u; ++reg) {
                    lgkm_s_pending[reg] = is_s_load ? 1u : 0u;
                    if (starts_with(mnem, "v_") || is_cmp) {
                        valu_s_pending[reg] = 1u;
                    } else if (starts_with(mnem, "s_")) {
                        valu_s_pending[reg] = 0u;
                    }
                }
            }
        }
        /* Secondary carry SGPR destination on v_add_co_* / v_sub_co_* (CTO Condition 2). */
        if (is_carry_2dst && nops > 1 && has_r[1] && r[1].bank == 's') {
            for (unsigned reg = r[1].lo; reg <= r[1].hi && reg < 128u; ++reg) {
                lgkm_s_pending[reg] = 0u;
                valu_s_pending[reg] = 1u;
            }
        }
    }
    return 0;
}
