/* SPDX-License-Identifier: MIT */
/* Static GFX942 (CDNA3) hazard checker for .amdoss.s assembly.
 * Verifies:
 *  - vmcnt FIFO RAW/WAW hazards (global_load/scratch_load on VGPRs & AccVGPRs)
 *  - lgkmcnt RAW/WAW hazards (s_load/ds_read/ds_bpermute)
 *  - global/scratch store -> s_barrier (missing s_waitcnt vmcnt(0))
 *  - CDNA3 VALU->SGPR->SMEM/VMEM saddr wait states (requires >= 4 wait states / s_nop)
 *  - CDNA3 MFMA -> AccVGPR/VGPR consumer wait states (requires >= 7 wait states before VALU/VMEM)
 *  - VGPR, AccVGPR, and SGPR bounds against declared .vgprs/.accvgprs/.sgprs directives */
#include "ir_internal.h"

#include <ctype.h>
#include <errno.h>

struct g9_reg_range {
    char bank; /* 'v', 'a', 's', or 0 */
    unsigned lo;
    unsigned hi;
};

struct g9_vmcnt_entry {
    char bank;
    unsigned lo;
    unsigned hi;
};

static void g9_record(struct amdoss_gfx9_hazard *out, size_t max, size_t *count,
                      enum amdoss_gfx9_hazard_kind kind, unsigned line,
                      const char *reg, const char *fmt, ...) {
    size_t idx = (*count)++;
    if (!out || idx >= max) return;
    struct amdoss_gfx9_hazard *h = &out[idx];
    memset(h, 0, sizeof(*h));
    h->kind = kind;
    h->line = line;
    if (reg) snprintf(h->reg, sizeof(h->reg), "%s", reg);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(h->message, sizeof(h->message), fmt, ap);
    va_end(ap);
}

static int g9_parse_reg(const char *tok, struct g9_reg_range *out) {
    while (*tok == ' ' || *tok == '\t' || *tok == '-' || *tok == '|') tok++;
    if ((tok[0] != 'v' && tok[0] != 'a' && tok[0] != 's') || !tok[1]) return 0;
    char bank = tok[0];
    if (isdigit((unsigned char)tok[1])) {
        char *end = NULL;
        unsigned long n = strtoul(tok + 1, &end, 10);
        if (end && (*end == '\0' || *end == '|' || isspace((unsigned char)*end))) {
            if (n > 255ul) return 0;
            out->bank = bank; out->lo = (unsigned)n; out->hi = (unsigned)n;
            return 1;
        }
    } else if (tok[1] == '[') {
        char *e1 = NULL, *e2 = NULL;
        unsigned long lo = strtoul(tok + 2, &e1, 10);
        if (e1 && *e1 == ':') {
            unsigned long hi = strtoul(e1 + 1, &e2, 10);
            if (e2 && *e2 == ']' && lo <= hi && hi <= 255ul) {
                out->bank = bank; out->lo = (unsigned)lo; out->hi = (unsigned)hi;
                return 1;
            }
        }
    }
    return 0;
}

static int g9_starts(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }

static void g9_vmcnt_trim(struct g9_vmcnt_entry *q, size_t *qlen, unsigned keep) {
    if (keep >= 63u) return;
    if (*qlen > (size_t)keep) {
        size_t drop = *qlen - (size_t)keep;
        if (keep > 0u) memmove(q, q + drop, (size_t)keep * sizeof(*q));
        *qlen = (size_t)keep;
    }
}

int amdoss_gfx9_check_hazards(const char *asm_source,
                              struct amdoss_gfx9_hazard *out_hazards,
                              size_t max_hazards, size_t *out_count) {
    if (!asm_source || !out_count) return -EINVAL;
    *out_count = 0u;

    struct g9_vmcnt_entry vmcnt_q[64];
    size_t vmcnt_q_len = 0u;
    int vmem_store_pending = 0;
    uint8_t lgkm_v_pending[256];
    uint8_t lgkm_s_pending[128];
    /* Remaining wait states required before reading an SGPR written by VALU in SMEM/VMEM saddr. */
    uint8_t valu_s_wait[128];
    /* Remaining wait states required before VALU/VMEM reads an AccVGPR/VGPR written by MFMA/DLOP/TRANS. */
    uint8_t mfma_a_wait[256];
    uint8_t mfma_v_wait[256];
    uint8_t dlop_v_wait[256];
    uint8_t trans_v_wait[256];

    unsigned max_vgprs = 256u, max_agprs = 0u, max_sgprs = 102u;
    int in_kernel = 0;

    memset(vmcnt_q, 0, sizeof(vmcnt_q));
    memset(lgkm_v_pending, 0, sizeof(lgkm_v_pending));
    memset(lgkm_s_pending, 0, sizeof(lgkm_s_pending));
    memset(valu_s_wait, 0, sizeof(valu_s_wait));
    memset(mfma_a_wait, 0, sizeof(mfma_a_wait));
    memset(mfma_v_wait, 0, sizeof(mfma_v_wait));
    memset(dlop_v_wait, 0, sizeof(dlop_v_wait));
    memset(trans_v_wait, 0, sizeof(trans_v_wait));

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

        for (size_t i = 0; line[i]; ++i) {
            if (line[i] == ';' || (line[i] == '/' && line[i + 1] == '/')) {
                line[i] = '\0'; break;
            }
        }
        char *s = line;
        while (*s && isspace((unsigned char)*s)) s++;
        size_t slen = strlen(s);
        while (slen > 0u && isspace((unsigned char)s[slen - 1u])) s[--slen] = '\0';
        if (!*s || s[slen - 1u] == ':') continue;

        if (s[0] == '.') {
            if (g9_starts(s, ".kernel ")) {
                in_kernel = 1;
                max_vgprs = 256u; max_agprs = 0u; max_sgprs = 102u;
                vmcnt_q_len = 0u; vmem_store_pending = 0;
                memset(lgkm_v_pending, 0, sizeof(lgkm_v_pending));
                memset(lgkm_s_pending, 0, sizeof(lgkm_s_pending));
                memset(valu_s_wait, 0, sizeof(valu_s_wait));
                memset(mfma_a_wait, 0, sizeof(mfma_a_wait));
                memset(mfma_v_wait, 0, sizeof(mfma_v_wait));
                memset(dlop_v_wait, 0, sizeof(dlop_v_wait));
                memset(trans_v_wait, 0, sizeof(trans_v_wait));
            } else if (g9_starts(s, ".end_kernel")) {
                in_kernel = 0;
            } else if (g9_starts(s, ".vgprs ")) {
                max_vgprs = (unsigned)strtoul(s + 7, NULL, 10);
            } else if (g9_starts(s, ".accvgprs ")) {
                max_agprs = (unsigned)strtoul(s + 10, NULL, 10);
            } else if (g9_starts(s, ".sgprs ")) {
                max_sgprs = (unsigned)strtoul(s + 7, NULL, 10);
            }
            continue;
        }
        if (!in_kernel) continue;

        char mnem[64];
        size_t mi = 0u;
        while (s[mi] && !isspace((unsigned char)s[mi]) && mi + 1u < sizeof(mnem)) {
            mnem[mi] = s[mi]; mi++;
        }
        mnem[mi] = '\0';
        char *rest = s + mi;
        while (*rest && isspace((unsigned char)*rest)) rest++;

        /* s_nop N advances CDNA3 wait states by N + 1 cycles. */
        if (strcmp(mnem, "s_nop") == 0) {
            unsigned adv = (unsigned)strtoul(rest, NULL, 0) + 1u;
            for (unsigned r = 0; r < 128u; ++r)
                valu_s_wait[r] = (valu_s_wait[r] > adv) ? (uint8_t)(valu_s_wait[r] - adv) : 0u;
            for (unsigned r = 0; r < 256u; ++r) {
                mfma_a_wait[r] = (mfma_a_wait[r] > adv) ? (uint8_t)(mfma_a_wait[r] - adv) : 0u;
                mfma_v_wait[r] = (mfma_v_wait[r] > adv) ? (uint8_t)(mfma_v_wait[r] - adv) : 0u;
                dlop_v_wait[r] = (dlop_v_wait[r] > adv) ? (uint8_t)(dlop_v_wait[r] - adv) : 0u;
                trans_v_wait[r] = (trans_v_wait[r] > adv) ? (uint8_t)(trans_v_wait[r] - adv) : 0u;
            }
            continue;
        }

        if (strcmp(mnem, "s_waitcnt") == 0) {
            const char *vm = strstr(rest, "vmcnt(");
            if (vm) {
                char *endp = NULL;
                unsigned long keep = strtoul(vm + 6, &endp, 0);
                if (endp && *endp == ')') {
                    g9_vmcnt_trim(vmcnt_q, &vmcnt_q_len, (unsigned)keep);
                    if (keep == 0ul) vmem_store_pending = 0;
                }
            }
            if (strstr(rest, "lgkmcnt(0)")) {
                memset(lgkm_v_pending, 0, sizeof(lgkm_v_pending));
                memset(lgkm_s_pending, 0, sizeof(lgkm_s_pending));
            }
            if (strcmp(rest, "0") == 0) {
                vmcnt_q_len = 0u; vmem_store_pending = 0;
                memset(lgkm_v_pending, 0, sizeof(lgkm_v_pending));
                memset(lgkm_s_pending, 0, sizeof(lgkm_s_pending));
            }
            continue;
        }

        if (strcmp(mnem, "s_barrier") == 0) {
            if (vmem_store_pending) {
                g9_record(out_hazards, max_hazards, out_count,
                          AMDOSS_GFX9_HAZARD_STORE_BARRIER, line_no, "vmcnt",
                          "s_barrier with outstanding global/scratch stores (missing s_waitcnt vmcnt(0))");
            }
            continue;
        }

        /* Tokenize operands. */
        char *ops[8];
        int nops = 0;
        char *cur = rest;
        while (*cur && nops < 8) {
            while (*cur && isspace((unsigned char)*cur)) cur++;
            if (!*cur) break;
            ops[nops++] = cur;
            int depth = 0;
            while (*cur && (*cur != ',' || depth > 0)) {
                if (*cur == '[' || *cur == '(') depth++;
                else if ((*cur == ']' || *cur == ')') && depth > 0) depth--;
                cur++;
            }
            if (*cur == ',') { *cur = '\0'; cur++; }
        }
        struct g9_reg_range regs[8];
        int is_reg[8];
        for (int i = 0; i < nops; ++i) {
            char *t = ops[i];
            while (*t && isspace((unsigned char)*t)) t++;
            char *sp = t;
            int depth = 0;
            while (*sp && (!isspace((unsigned char)*sp) || depth > 0)) {
                if (*sp == '[') depth++;
                else if (*sp == ']' && depth > 0) depth--;
                sp++;
            }
            char saved = *sp;
            *sp = '\0';
            is_reg[i] = g9_parse_reg(t, &regs[i]);
            *sp = saved;
        }

        /* Bounds check all register operands. */
        for (int i = 0; i < nops; ++i) {
            if (!is_reg[i]) continue;
            if (regs[i].bank == 'v' && regs[i].hi >= max_vgprs) {
                char rname[24]; snprintf(rname, sizeof(rname), "v%u", regs[i].hi);
                g9_record(out_hazards, max_hazards, out_count,
                          AMDOSS_GFX9_HAZARD_REG_BOUNDS, line_no, rname,
                          "VGPR v%u exceeds declared .vgprs %u", regs[i].hi, max_vgprs);
            } else if (regs[i].bank == 'a' && regs[i].hi >= max_agprs) {
                char rname[24]; snprintf(rname, sizeof(rname), "a%u", regs[i].hi);
                g9_record(out_hazards, max_hazards, out_count,
                          AMDOSS_GFX9_HAZARD_REG_BOUNDS, line_no, rname,
                          "AccVGPR a%u exceeds declared .accvgprs %u", regs[i].hi, max_agprs);
            } else if (regs[i].bank == 's' && (regs[i].hi >= max_sgprs || regs[i].hi >= 102u)) {
                char rname[24]; snprintf(rname, sizeof(rname), "s%u", regs[i].hi);
                g9_record(out_hazards, max_hazards, out_count,
                          AMDOSS_GFX9_HAZARD_REG_BOUNDS, line_no, rname,
                          "SGPR s%u exceeds declared .sgprs %u (max 102)", regs[i].hi, max_sgprs);
            }
        }

        int is_vmem_load = g9_starts(mnem, "global_load_") || g9_starts(mnem, "scratch_load_") ||
                           g9_starts(mnem, "flat_load_");
        int is_vmem_store = g9_starts(mnem, "global_store_") || g9_starts(mnem, "scratch_store_") ||
                            g9_starts(mnem, "flat_store_");
        int is_atomic = g9_starts(mnem, "global_atomic_");
        int is_smem = g9_starts(mnem, "s_load_") || g9_starts(mnem, "s_buffer_load_");
        int is_ds_load = g9_starts(mnem, "ds_read_") || g9_starts(mnem, "ds_bpermute_") ||
                         g9_starts(mnem, "ds_permute_");
        int is_ds_store = g9_starts(mnem, "ds_write_") || g9_starts(mnem, "ds_add_");
        int is_mfma = g9_starts(mnem, "v_mfma_") || g9_starts(mnem, "v_smfmac_");
        int is_dot = g9_starts(mnem, "v_dot");
        int is_trans = g9_starts(mnem, "v_rcp_") || g9_starts(mnem, "v_rsq_") ||
                       g9_starts(mnem, "v_exp_") || g9_starts(mnem, "v_log_") ||
                       g9_starts(mnem, "v_sqrt_") || g9_starts(mnem, "v_sin_") ||
                       g9_starts(mnem, "v_cos_");
        int is_valu = g9_starts(mnem, "v_");
        int no_dst = is_vmem_store || is_ds_store || g9_starts(mnem, "s_cmp_") ||
                     g9_starts(mnem, "s_branch") || g9_starts(mnem, "s_cbranch");
        int src_start = no_dst ? 0 : 1;

        /* Check source operands for vmcnt, lgkmcnt, VALU->SGPR->MEM, and MFMA hazards. */
        for (int i = src_start; i < nops; ++i) {
            if (!is_reg[i]) continue;
            for (unsigned r = regs[i].lo; r <= regs[i].hi; ++r) {
                if (regs[i].bank == 'v' || regs[i].bank == 'a') {
                    for (size_t q = 0; q < vmcnt_q_len; ++q) {
                        if (vmcnt_q[q].bank == regs[i].bank && r >= vmcnt_q[q].lo && r <= vmcnt_q[q].hi) {
                            char rname[24]; snprintf(rname, sizeof(rname), "%c%u", regs[i].bank, r);
                            g9_record(out_hazards, max_hazards, out_count,
                                      AMDOSS_GFX9_HAZARD_VMCNT, line_no, rname,
                                      "read of %s before s_waitcnt vmcnt after global/scratch load", rname);
                            break;
                        }
                    }
                    if (regs[i].bank == 'v' && lgkm_v_pending[r]) {
                        char rname[24]; snprintf(rname, sizeof(rname), "v%u", r);
                        g9_record(out_hazards, max_hazards, out_count,
                                  AMDOSS_GFX9_HAZARD_LGKMCNT, line_no, rname,
                                  "read of v%u before s_waitcnt lgkmcnt(0) after LDS load", r);
                    }
                    /* MFMA, DLOP (v_dot*), and VALUTransUseHazard wait-state checks. */
                    if (!is_mfma) {
                        uint8_t w = (regs[i].bank == 'a') ? mfma_a_wait[r] : mfma_v_wait[r];
                        if (w > 0u) {
                            char rname[24]; snprintf(rname, sizeof(rname), "%c%u", regs[i].bank, r);
                            g9_record(out_hazards, max_hazards, out_count,
                                      AMDOSS_GFX9_HAZARD_MFMA_WAIT, line_no, rname,
                                      "read of %s within %u wait states of MFMA (insert s_nop)", rname, w);
                        }
                    }
                    if (regs[i].bank == 'v' && is_valu && !is_dot && dlop_v_wait[r] > 0u) {
                        char rname[24]; snprintf(rname, sizeof(rname), "v%u", r);
                        g9_record(out_hazards, max_hazards, out_count,
                                  AMDOSS_GFX9_HAZARD_DLOP_WAIT, line_no, rname,
                                  "read of v%u within %u wait states of v_dot* DLOP (insert s_nop)", r, dlop_v_wait[r]);
                    }
                    if (regs[i].bank == 'v' && is_valu && !is_trans && trans_v_wait[r] > 0u) {
                        char rname[24]; snprintf(rname, sizeof(rname), "v%u", r);
                        g9_record(out_hazards, max_hazards, out_count,
                                  AMDOSS_GFX9_HAZARD_TRANS_WAIT, line_no, rname,
                                  "VALU read of v%u within %u wait state of transcendental op (insert s_nop 0)",
                                  r, trans_v_wait[r]);
                    }
                } else if (regs[i].bank == 's' && r < 128u) {
                    if (lgkm_s_pending[r]) {
                        char rname[24]; snprintf(rname, sizeof(rname), "s%u", r);
                        g9_record(out_hazards, max_hazards, out_count,
                                  AMDOSS_GFX9_HAZARD_LGKMCNT, line_no, rname,
                                  "read of s%u before s_waitcnt lgkmcnt(0) after SMEM load", r);
                    }
                    if ((is_smem || is_vmem_load || is_vmem_store || is_atomic) && valu_s_wait[r] > 0u) {
                        char rname[24]; snprintf(rname, sizeof(rname), "s%u", r);
                        g9_record(out_hazards, max_hazards, out_count,
                                  AMDOSS_GFX9_HAZARD_VALU_SGPR_WAIT, line_no, rname,
                                  "SMEM/VMEM reads s%u written by VALU without s_nop wait states", r);
                    }
                }
            }
        }

        /* Advance wait-state counters by 1 instruction issue cycle. */
        for (unsigned r = 0; r < 128u; ++r)
            if (valu_s_wait[r] > 0u) valu_s_wait[r]--;
        for (unsigned r = 0; r < 256u; ++r) {
            if (mfma_a_wait[r] > 0u) mfma_a_wait[r]--;
            if (mfma_v_wait[r] > 0u) mfma_v_wait[r]--;
            if (dlop_v_wait[r] > 0u) dlop_v_wait[r]--;
            if (trans_v_wait[r] > 0u) trans_v_wait[r]--;
        }

        /* Record newly issued asynchronous/hazard-creating writes. */
        if (is_vmem_load && nops >= 1 && is_reg[0] && (regs[0].bank == 'v' || regs[0].bank == 'a')) {
            if (vmcnt_q_len < 64u) {
                vmcnt_q[vmcnt_q_len].bank = regs[0].bank;
                vmcnt_q[vmcnt_q_len].lo = regs[0].lo;
                vmcnt_q[vmcnt_q_len].hi = regs[0].hi;
                vmcnt_q_len++;
            }
        } else if (is_vmem_store || is_atomic) {
            vmem_store_pending = 1;
            if (is_atomic && nops >= 4 && is_reg[0] && regs[0].bank == 'v' && vmcnt_q_len < 64u) {
                vmcnt_q[vmcnt_q_len].bank = 'v';
                vmcnt_q[vmcnt_q_len].lo = regs[0].lo;
                vmcnt_q[vmcnt_q_len].hi = regs[0].hi;
                vmcnt_q_len++;
            }
        } else if (is_smem && nops >= 1 && is_reg[0] && regs[0].bank == 's') {
            for (unsigned r = regs[0].lo; r <= regs[0].hi && r < 128u; ++r) lgkm_s_pending[r] = 1;
        } else if (is_ds_load && nops >= 1 && is_reg[0] && regs[0].bank == 'v') {
            for (unsigned r = regs[0].lo; r <= regs[0].hi && r < 256u; ++r) lgkm_v_pending[r] = 1;
        } else if (is_mfma && nops >= 1 && is_reg[0]) {
            for (unsigned r = regs[0].lo; r <= regs[0].hi && r < 256u; ++r) {
                if (regs[0].bank == 'a') mfma_a_wait[r] = 7u;
                else if (regs[0].bank == 'v') mfma_v_wait[r] = 7u;
            }
        } else if (is_dot && nops >= 1 && is_reg[0] && regs[0].bank == 'v') {
            /* CDNA3 DLOPs (v_dot4_i32_i8, v_dot2_f32_f16) need 3 wait states (s_nop 2) before VALU reads. */
            for (unsigned r = regs[0].lo; r <= regs[0].hi && r < 256u; ++r)
                dlop_v_wait[r] = 3u;
        } else if (is_trans && nops >= 1 && is_reg[0] && regs[0].bank == 'v') {
            /* CDNA3 VALUTransUseHazard: 1 wait state (s_nop 0) before non-trans VALU reads vdst. */
            for (unsigned r = regs[0].lo; r <= regs[0].hi && r < 256u; ++r)
                trans_v_wait[r] = 1u;
        } else if (is_valu && !no_dst && nops >= 1 && is_reg[0] && regs[0].bank == 's') {
            for (unsigned r = regs[0].lo; r <= regs[0].hi && r < 128u; ++r) valu_s_wait[r] = 4u;
        }
    }
    return 0;
}
