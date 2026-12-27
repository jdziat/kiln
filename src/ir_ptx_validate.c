/* SPDX-License-Identifier: MIT */
/* Cleanroom static PTX 8.8+ validator for NVIDIA Blackwell / DGX Spark (sm_121).
 * Checks PTX headers, balanced blocks, entry signatures, register declarations,
 * static barrier divergence, and sm_121a arch-accelerated feature gating.
 * Pure ISO C11, zero external tools. */
#include "ir_internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void add_finding(struct kiln_ptx_finding *out, size_t max_out, size_t *count,
                        enum kiln_ptx_finding_kind kind, unsigned line,
                        const char *tok, const char *fmt, ...) {
    size_t idx = *count;
    (*count)++;
    if (!out || idx >= max_out) return;
    struct kiln_ptx_finding *f = &out[idx];
    memset(f, 0, sizeof(*f));
    f->kind = kind;
    f->line = line;
    if (tok) snprintf(f->token, sizeof(f->token), "%s", tok);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(f->message, sizeof(f->message), fmt, ap);
    va_end(ap);
}

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r') ++p;
    return p;
}

static int parse_target_sm(const char *t, int *out_sm, int *out_accel) {
    if (!t) return 0;
    if (strncmp(t, "sm_", 3) != 0) return 0;
    const char *p = t + 3;
    if (!isdigit((unsigned char)*p)) return 0;
    int v = 0;
    while (isdigit((unsigned char)*p)) {
        v = v * 10 + (*p - '0');
        ++p;
    }
    int accel = 0;
    if (*p == 'a' || *p == 'f') { accel = (*p == 'a'); ++p; }
    if (*p != '\0' && !isspace((unsigned char)*p) && *p != ',' && *p != ';') return 0;
    if (out_sm) *out_sm = v;
    if (out_accel) *out_accel = accel;
    return 1;
}

int kiln_ptx_validate(const char *ptx_source, const char *target,
                      struct kiln_ptx_finding *out_findings,
                      size_t max_findings, size_t *out_count) {
    if (!ptx_source || !out_count) return -EINVAL;
    *out_count = 0u;

    int seen_version = 0;
    int seen_target = 0;
    int seen_addr64 = 0;
    int seen_entry = 0;
    int ptx_sm = 0;
    int ptx_accel = 0;
    int req_sm = 0;
    int req_accel = 0;
    if (target && target[0] != '\0') {
        (void)parse_target_sm(target, &req_sm, &req_accel);
    }

    int brace_depth = 0;
    int in_entry = 0;
    int in_block_comment = 0;
    int divergent_branch_active = 0;
    unsigned line_no = 0u;

    const char *p = ptx_source;
    while (*p) {
        ++line_no;
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[512];
        if (len >= sizeof(line)) len = sizeof(line) - 1u;
        memcpy(line, p, len);
        line[len] = '\0';
        p = eol ? (eol + 1) : (p + strlen(p));

        /* Strip // and block comments */
        char clean[512];
        size_t ci = 0;
        for (size_t i = 0; i < len && ci + 1u < sizeof(clean); ) {
            if (in_block_comment) {
                if (i + 1u < len && line[i] == '*' && line[i + 1u] == '/') {
                    in_block_comment = 0;
                    i += 2u;
                } else {
                    ++i;
                }
            } else if (i + 1u < len && line[i] == '/' && line[i + 1u] == '/') {
                break;
            } else if (i + 1u < len && line[i] == '/' && line[i + 1u] == '*') {
                in_block_comment = 1;
                i += 2u;
            } else {
                clean[ci++] = line[i++];
            }
        }
        clean[ci] = '\0';

        const char *s = skip_ws(clean);
        if (*s == '\0') continue;

        /* Track braces */
        for (const char *c = s; *c; ++c) {
            if (*c == '{') {
                ++brace_depth;
            } else if (*c == '}') {
                --brace_depth;
                if (brace_depth < 0) {
                    add_finding(out_findings, max_findings, out_count,
                                KILN_PTX_ERR_SYNTAX, line_no, "}",
                                "unmatched closing brace");
                    brace_depth = 0;
                }
                if (brace_depth == 0) {
                    in_entry = 0;
                    divergent_branch_active = 0;
                }
            }
        }

        /* Header directives */
        if (strncmp(s, ".version", 8) == 0 && isspace((unsigned char)s[8])) {
            seen_version = 1;
            continue;
        }
        if (strncmp(s, ".target", 7) == 0 && isspace((unsigned char)s[7])) {
            const char *ts = skip_ws(s + 7);
            if (!parse_target_sm(ts, &ptx_sm, &ptx_accel)) {
                add_finding(out_findings, max_findings, out_count,
                            KILN_PTX_ERR_HEADER, line_no, ts,
                            "invalid .target architecture");
            }
            seen_target = 1;
            continue;
        }
        if (strncmp(s, ".address_size", 13) == 0 && isspace((unsigned char)s[13])) {
            const char *as = skip_ws(s + 13);
            if (atoi(as) == 64) seen_addr64 = 1;
            else add_finding(out_findings, max_findings, out_count,
                             KILN_PTX_ERR_HEADER, line_no, as,
                             "expected .address_size 64");
            continue;
        }

        /* Entry signature */
        if (strstr(s, ".entry ") != NULL) {
            seen_entry = 1;
            in_entry = 1;
            divergent_branch_active = 0;
            continue;
        }

        if (!in_entry) continue;

        /* Label resets simple branch-divergence tracking */
        const char *colon = strchr(s, ':');
        if (colon && colon > s && (colon[1] == '\0' || isspace((unsigned char)colon[1]))) {
            int is_label = 1;
            for (const char *c = s; c < colon; ++c) {
                if (!isalnum((unsigned char)*c) && *c != '_' && *c != '$' && *c != '.') {
                    is_label = 0;
                    break;
                }
            }
            if (is_label) {
                divergent_branch_active = 0;
                continue;
            }
        }

        /* Predicated branch marks potential divergent region until reconvergence label */
        if (s[0] == '@' && strstr(s, " bra ") != NULL) {
            if (strstr(s, ".uni") == NULL) {
                divergent_branch_active = 1;
            }
        }

        /* Static barrier divergence check */
        if (strncmp(s, "bar.sync", 8) == 0 || strstr(s, " bar.sync") != NULL) {
            if (s[0] == '@') {
                add_finding(out_findings, max_findings, out_count,
                            KILN_PTX_ERR_BARRIER_DIVERGENCE, line_no, "bar.sync",
                            "predicated bar.sync can deadlock divergent warps");
            } else if (divergent_branch_active) {
                add_finding(out_findings, max_findings, out_count,
                            KILN_PTX_ERR_BARRIER_DIVERGENCE, line_no, "bar.sync",
                            "bar.sync inside non-uniform divergent branch");
            }
        }

        /* Register declaration syntax sanity */
        if (strncmp(s, ".reg", 4) == 0 && isspace((unsigned char)s[4])) {
            if (strchr(s, ';') == NULL) {
                add_finding(out_findings, max_findings, out_count,
                            KILN_PTX_ERR_REG, line_no, ".reg",
                            "missing semicolon in .reg declaration");
            }
        }

        /* Arch-accelerated feature gating for Blackwell sm_120a / sm_121a */
        int eff_sm = ptx_sm ? ptx_sm : req_sm;
        int eff_accel = ptx_sm ? ptx_accel : req_accel;
        if (strstr(s, "kind::mxf4nvf4") != NULL || strstr(s, "kind::mxf8f6f4") != NULL ||
            strstr(s, ".e2m1") != NULL) {
            if (eff_sm < 120 || !eff_accel) {
                add_finding(out_findings, max_findings, out_count,
                            KILN_PTX_ERR_TARGET_FEATURE, line_no, "mxf4nvf4",
                            "Blackwell FP4 block-scaled mma requires sm_120a or sm_121a");
            }
        }
        if (strstr(s, "mma.sync.aligned.m16n8k32") != NULL &&
            (strstr(s, ".e4m3") != NULL || strstr(s, ".e5m2") != NULL)) {
            if (eff_sm > 0 && eff_sm < 89) {
                add_finding(out_findings, max_findings, out_count,
                            KILN_PTX_ERR_TARGET_FEATURE, line_no, "mma.fp8",
                            "FP8 mma.sync requires sm_89 or newer");
            }
        }
    }

    if (!seen_version) {
        add_finding(out_findings, max_findings, out_count,
                    KILN_PTX_ERR_HEADER, 1u, ".version",
                    "missing required .version directive");
    }
    if (!seen_target) {
        add_finding(out_findings, max_findings, out_count,
                    KILN_PTX_ERR_HEADER, 1u, ".target",
                    "missing required .target directive");
    }
    if (!seen_addr64) {
        add_finding(out_findings, max_findings, out_count,
                    KILN_PTX_ERR_HEADER, 1u, ".address_size",
                    "missing required .address_size 64 directive");
    }
    if (!seen_entry) {
        add_finding(out_findings, max_findings, out_count,
                    KILN_PTX_ERR_ENTRY, 1u, ".entry",
                    "PTX module contains no .entry kernel");
    }
    if (brace_depth != 0) {
        add_finding(out_findings, max_findings, out_count,
                    KILN_PTX_ERR_SYNTAX, line_no, "{",
                    "unclosed brace block at end of PTX module");
    }

    return 0;
}
