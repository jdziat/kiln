#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Emit a C corpus of (asm, expected words) pairs from llvm-mc."""
import sys
import gfx11_mc as derive2
import asm_forms as gen_final

EXTRA = [
    "s_nop 0", "s_nop 1", "s_endpgm", "s_barrier", "s_waitcnt 0",
    "s_waitcnt vmcnt(0)", "s_waitcnt lgkmcnt(0)",
    "s_waitcnt vmcnt(0) & lgkmcnt(0)", "s_waitcnt vmcnt(1) & lgkmcnt(2)",
    "s_branch 4", "s_cbranch_scc0 4", "s_cbranch_scc1 4", "s_cbranch_vccz 4",
    "s_cbranch_vccnz 4", "s_cbranch_execz 4", "s_cbranch_execnz 4",
    "s_sendmsg sendmsg(MSG_DEALLOC_VGPRS)", "s_sethalt 1", "s_setkill 0",
    "s_trap 2",
    "s_sendmsg sendmsg(MSG_INTERRUPT)", "s_sendmsg sendmsg(MSG_RTN_GET_REALTIME)",
    "s_setprio 3", "s_clause 0x3f", "s_addk_i32 s0, -1", "s_code_end", "s_icache_inv",
    "s_waitcnt vmcnt(1) expcnt(2) lgkmcnt(3)", "s_waitcnt_vmcnt null, 3",
    "s_mov_b32 s0, -2147483648",
    "s_delay_alu instid0(VALU_DEP_1) | instskip(NEXT) | instid1(SALU_CYCLE_1)",
    "v_fma_f32 v0, 0x1234, v1, 0x1234", "v_fma_f32 v0, v1, v2, 0x1234",
    "v_fmamk_f32 v0, 0x1234, 0x1234, v1",
    "v_div_scale_f32 v0, vcc_lo, v1, v2, v3", "v_mad_i64_i32 v[0:1], s0, v1, v2, v[2:3]",
    "v_cmpx_eq_u32_e64 0x1234, v1", "v_subrev_co_ci_u32_e64 v0, s0, v1, v2, s1",
    "s_addk_i32 s0, 0x1234", "s_mulk_i32 s0, 0x10",
    "s_cmpk_eq_i32 s0, 5", "s_cmpk_lt_u32 s0, 5",
    "s_load_b32 s3, s[0:1], 0x18", "s_load_b64 s[0:1], s[0:1], 0x10",
    "s_load_b128 s[4:7], s[0:1], 0x0", "s_load_b256 s[0:7], s[0:1], 0x0",
    "s_buffer_load_b32 s3, s[0:3], 0x4", "s_buffer_load_b128 s[4:7], s[0:3], 0x10",
    "global_load_b32 v2, v[2:3], off", "global_load_b64 v[2:3], v[2:3], off",
    "global_load_b128 v[4:7], v[2:3], off", "global_store_b32 v[0:1], v2, off",
    "global_load_b32 v2, v[2:3], off offset:4",
    "scratch_load_b32 v0, v1, off", "scratch_load_b64 v[0:1], v1, off",
    "scratch_store_b32 v0, v1, off",
    "ds_load_b32 v0, v1", "ds_load_b64 v[0:1], v2", "ds_load_b128 v[0:3], v4",
    "ds_store_b32 v0, v1", "ds_add_u32 v0, v1",
    # literal forms
    "v_mov_b32_e32 v1, 0xdeadbeef", "v_mov_b32_e32 v1, -1",
    "v_mov_b32_e32 v1, 0.5", "v_mov_b32_e32 v1, 0", "v_mov_b32_e32 v1, 64",
    "v_mov_b32_e32 v1, exec_lo", "v_mov_b32_e32 v1, vcc_lo",
    "s_mov_b32 s0, 0", "s_mov_b32 s0, -1", "s_mov_b32 s0, exec_lo",
    "s_mov_b32 s2, exec_lo", "s_and_b32 s0, exec_lo, s0",
    "s_and_not1_b32 exec_lo, exec_lo, s0",
    "v_add_nc_u32_e32 v2, v3, v2", "v_lshlrev_b32_e32 v0, 2, v0",
    "v_cmp_gt_u32_e32 vcc_lo, s3, v0", "v_cmpx_gt_u32_e64 s3, v0",
    "v_cmpx_gt_i32_e32 v0, v1", "v_cmpx_gt_u32_e32 v0, v1",
    "v_cmpx_eq_u32_e32 v0, v1", "v_cmp_ne_u32_e32 vcc_lo, v0, v1",
    "v_cmpx_lt_f32_e32 v0, v1", "v_cmp_ge_f32_e32 vcc_lo, v0, v1",
    "v_mov_b32_e32 v0, -16", "v_mov_b32_e32 v0, -17", "v_mov_b32_e32 v0, -64",
    "s_mov_b32 s0, -16", "s_mov_b32 s0, -17", "v_add_nc_u32_e32 v0, -20, v1",
    "s_add_u32 s0, 0x12345, 0x12345",
    "global_atomic_add_u32 v0, v1, s[0:1]",
    "global_atomic_add_u32 v2, v0, v1, s[0:1] glc",
    "v_cmp_gt_u32_e64 vcc_lo, s3, v0", "v_add_co_u32 v2, vcc_lo, s4, v0",
    "v_add_co_ci_u32_e32 v3, vcc_lo, s5, v1, vcc_lo",
    "v_add_co_ci_u32_e64 v3, vcc_lo, s5, v1, vcc_lo",
    "v_lshl_add_u32 v0, s2, 6, v0", "v_lshlrev_b64 v[0:1], 2, v[0:1]",
    "v_mad_u64_u32 v[0:1], s2, v0, v1, v[0:1]",
    "v_readlane_b32 s0, v0, 1", "v_writelane_b32 v0, s0, 1",
    "v_readlane_b32 s5, v3, 7", "v_writelane_b32 v3, s5, 7",
    "v_and_b32_e64 v5, v6, v7", "v_or_b32_e64 v0, v0, v1",
    "v_cndmask_b32_e32 v0, v1, v2, vcc_lo",
    "v_cndmask_b32_e64 v0, v1, v2, s0",
    "v_cmp_lt_u32_e32 vcc_lo, s3, v0", "v_cmp_eq_u32_e32 vcc_lo, 0, v0",
    "v_cmp_gt_u32_e32 vcc_lo, v1, v0", "v_cmp_ge_u32_e32 vcc_lo, s3, v0",
    "v_cmp_le_u32_e32 vcc_lo, s3, v0", "v_cmp_ne_u32_e32 vcc_lo, s3, v0",
]

import re


def shifted(text, vshift, sshift):
    """Move every VGPR and SGPR number so operand fields cannot hide behind
    a register that happens to be zero. SGPR shifts are multiples of four to
    keep pairs and quads aligned; ttmp, vcc, exec and m0 are left alone."""
    def vr(m):
        return "v%d" % (int(m.group(1)) + vshift)
    def sr(m):
        return "s%d" % (int(m.group(1)) + sshift)
    def rng(m):
        return "%s[%d:%d]" % (m.group(1), int(m.group(2)) + (vshift if m.group(1) == "v" else sshift),
                              int(m.group(3)) + (vshift if m.group(1) == "v" else sshift))
    text = re.sub(r"\b([vs])\[(\d+):(\d+)\]", rng, text)
    text = re.sub(r"(?<![\w\[:])v(\d+)\b(?!:)", vr, text)
    text = re.sub(r"(?<![\w\[:])s(\d+)\b(?!:)", sr, text)
    return text


def c_string(text):
    return text.replace("\\", "\\\\").replace('"', '\\"')


def main():
    base = []
    for form, lst in gen_final.FORMS.items():
        base += lst
    base += EXTRA
    import gen_mem_tables
    base += gen_mem_tables.corpus_lines()
    cases = list(base)
    for c in base:
        if re.search(r"\b[vs]\d|\b[vs]\[", c):
            cases.append(shifted(c, 3, 4))
            cases.append(shifted(c, 11, 8))
    encoded = derive2.enc_batch(cases)
    # Every probe must encode: a line llvm-mc rejects is a mistake in the
    # probe list, and silently dropping it would shrink coverage unnoticed.
    rejected = [t for t in dict.fromkeys(cases) if t not in encoded]
    if rejected:
        raise SystemExit("llvm-mc rejected %d corpus lines, first: %s" % (len(rejected), rejected[0]))
    out = [(text, encoded[text]) for text in dict.fromkeys(cases)]
    print("/* SPDX-License-Identifier: MIT */")
    print("/* Generated by tools/asm/gen_asm_corpus.py from llvm-mc for gfx1151. */")
    print("static const struct asm_case asm_cases[] = {")
    for c, w in out:
        ws = ", ".join("0x%08Xu" % x for x in w)
        pad = " " * max(0, 58 - len(c))
        print('    { "%s",%s %u, { %s } },' % (c_string(c), pad, len(w), ws))
    print("};")

if __name__ == "__main__":
    main()
