#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Emit a C corpus of (asm, expected words) pairs from llvm-mc."""
import sys
import gfx11_mc as derive2
import asm_forms as gen_final

# VOP3/VOP3P source and output modifiers, true16 halves, and the named
# operand syntaxes of the scalar control instructions.
MODIFIERS = [
    "v_add_f32_e64 v0, -v1, |v2|", "v_add_f32_e64 v0, v1, v2 clamp",
    "v_add_f32_e64 v0, v1, v2 mul:2", "v_add_f32_e64 v0, v1, v2 mul:4",
    "v_add_f32_e64 v0, v1, v2 div:2", "v_fma_f32 v0, -|v1|, v2, -v3",
    "v_add_f32_e64 v0, abs(v1), neg(v2)", "v_add_f32_e64 v0, -s1, v2",
    "v_add_f32_e64 v0, -1.0, v2", "v_mul_f32_e64 v0, |v1|, 0.5 clamp div:2",
    "v_fma_f16 v0, v1, v2, v3 op_sel:[0,1,1,1]", "v_fma_f16 v0, v1, v2, v3 op_sel:[1,0,0,0]",
    "v_cmp_lt_f32_e64 s0, -v1, |v2|", "v_cmp_class_f32_e64 s0, -v1, v2",
    "v_max_f32_e64 v0, |v1|, |v2| clamp", "v_cvt_f32_f16_e64 v0, -|v1|",
    "v_exp_f32_e64 v0, -v1 mul:2", "v_fma_f64 v[0:1], -v[2:3], |v[4:5]|, v[6:7]",
    "v_pk_fma_f16 v0, v1, v2, v3 op_sel:[1,0,1] op_sel_hi:[0,1,0]",
    "v_pk_fma_f16 v0, v1, v2, v3 neg_lo:[1,0,1] neg_hi:[0,1,1]",
    "v_pk_add_f16 v0, v1, v2 clamp", "v_pk_mul_f16 v0, v1, v2 op_sel_hi:[0,1]",
    "v_pk_mul_f16 v0, v1, v2 op_sel:[1,1] op_sel_hi:[0,0]",
    "v_pk_add_u16 v0, v1, v2 neg_lo:[0,0] clamp",
    "v_dot2_f32_f16 v0, v1, v2, v3 neg_lo:[1,1,0]",
    "v_dot2_f32_f16 v0, v1, v2, v3 neg_hi:[1,0,0] clamp",
    "v_fma_mix_f32 v0, v1, v2, v3 op_sel_hi:[1,1,1]", "v_fma_mix_f32 v0, v1, v2, v3",
    "v_fma_mix_f32 v0, -|v1|, v2, |v3| op_sel:[1,0,0] op_sel_hi:[1,1,0]",
    "v_fma_mixlo_f16 v0, v1, v2, v3 op_sel_hi:[1,1,1] clamp",
    "v_wmma_f32_16x16x16_f16 v[0:7], v[8:15], v[16:23], v[0:7]",
    "v_wmma_f16_16x16x16_f16 v[0:7], v[8:15], v[16:23], v[0:7]",
    "v_wmma_i32_16x16x16_iu8 v[0:7], v[8:11], v[12:15], v[0:7]",
    "v_wmma_i32_16x16x16_iu4 v[0:7], v[8:9], v[10:11], v[0:7]",
    "v_wmma_f32_16x16x16_f16 v[0:7], v[8:15], v[16:23], v[0:7] neg_lo:[1,0,0]",
    "v_wmma_f32_16x16x16_f16 v[0:7], v[8:15], v[16:23], v[0:7] neg_lo:[0,1,0] neg_hi:[0,0,1]",
    "v_wmma_f16_16x16x16_f16 v[0:7], v[8:15], v[16:23], v[0:7] op_sel:[0,0,1]",
    "v_wmma_i32_16x16x16_iu8 v[0:7], v[8:11], v[12:15], v[0:7] neg_lo:[1,1,0] clamp",
    "v_mad_u16 v0, v1, v2, v3 op_sel:[1,0,0,0]", "v_add_nc_u16 v0, v1, v2 op_sel:[1,0,0]",
    "v_pack_b32_f16 v0, v1, v2 op_sel:[1,0,0]", "v_max3_f16 v0, v1, v2, v3 op_sel:[1,0,0,0]",
    "v_add_nc_u32_e64 v0, v1, v2 clamp", "v_mad_u32_u24 v0, v1, v2, v3 clamp",
    "v_cmp_lt_f32_e64 s0, v1, v2 clamp",
    "v_mov_b16_e32 v0.l, v1.l", "v_mov_b16_e32 v0.h, v1.h", "v_mov_b16_e32 v127.h, v3.l",
    "v_mov_b16_e32 v0.l, 0x3c00", "v_mov_b16_e32 v0.h, s1",
    "s_getreg_b32 s0, hwreg(HW_REG_MODE, 3, 5)", "s_getreg_b32 s0, hwreg(HW_REG_HW_ID1)",
    "s_setreg_b32 hwreg(HW_REG_MODE, 0, 4), s3", "s_getreg_b32 s0, hwreg(52, 8, 3)",
    "s_setreg_imm32_b32 hwreg(HW_REG_MODE, 0, 4), 0x5",
    "s_sendmsg sendmsg(MSG_GS_ALLOC_REQ)", "s_sendmsg sendmsg(2, 3, 1)",
    "s_sendmsg_rtn_b32 s0, sendmsg(MSG_RTN_GET_DOORBELL)",
    "s_sendmsg_rtn_b64 s[0:1], sendmsg(MSG_RTN_GET_REALTIME)",
    "s_waitcnt_depctr depctr_va_vdst(0)", "s_waitcnt_depctr depctr_va_sdst(0) depctr_vm_vsrc(0)",
    "s_waitcnt_depctr 0xfffe", "s_delay_alu 0", "s_movk_i32 s0, -1",
    "s_cmpk_lt_u32 s0, 0xffff", "s_version 0x1234",
    "s_waitcnt_vmcnt null, 0x4", "s_waitcnt_lgkmcnt null, 0x0",
    "s_waitcnt_vscnt null, 0x3f", "s_waitcnt_expcnt null, 0x7",
    "v_cndmask_b32_e64 v0, v1, v2, s4", "v_cndmask_b16 v0, v1, v2, s4",
    "v_add_co_ci_u32_e64 v0, s0, v1, v2, s3", "v_sub_co_ci_u32_e64 v0, s0, v1, v2, s3",
    "v_subrev_co_ci_u32_e64 v0, s0, v1, v2, s3", "v_permlane16_b32 v0, v1, s2, s3",
    "v_permlanex16_b32 v0, v1, s2, s3", "v_readlane_b32 s0, v1, s2",
    "v_writelane_b32 v0, s1, s2",
]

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
    # 32-bit literals in the e32 compare and carry-in forms
    "v_cmpx_eq_u32_e32 0x1234, v1", "v_cmp_eq_u32_e32 vcc_lo, 0x1234, v1",
    "v_cmp_lt_f32_e32 vcc_lo, 0x40490fdb, v3", "v_cmp_eq_u64_e32 vcc_lo, 0x1234, v[2:3]",
    "v_add_co_ci_u32_e32 v1, vcc_lo, 0x1234, v2, vcc_lo",
    "v_sub_co_ci_u32_e32 v1, vcc_lo, 0x1234, v2, vcc_lo",
]

import re


def unsuffixed(lines):
    """VALU lines with the _e32/_e64 suffix dropped, as compilers write them.

    llvm-mc then picks the encoding itself, so these check that the assembler
    makes the same choice (the 32-bit form whenever the operands fit it)."""
    out = []
    for text in lines:
        m = re.match(r"(v_\w+?)_(?:e32|e64)(\s.*|$)", text)
        if m:
            out.append(m.group(1) + m.group(2))
    return out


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
    base += MODIFIERS
    import gen_mem_tables
    base += gen_mem_tables.corpus_lines()
    # Every ALU opcode llvm-mc decodes, in the operand shape it prints. Some
    # probes print operands llvm-mc then refuses to assemble (VCC-class SGPR
    # operands given a VGPR, or a non-null s_waitcnt_* register); those are
    # dropped here and covered by hand-written lines in MODIFIERS and EXTRA.
    import sweep_gfx11
    swept = [text for _f, _m, _op, text, _w in sweep_gfx11.sweep()]
    assembled = derive2.enc_batch(swept)
    base += [text for text in swept if text in assembled]
    base += unsuffixed(base)
    cases = list(base)
    for c in base:
        # True16 halves only exist for v0..v127, so a shift could leave them
        # out of range; those lines are kept as written.
        if re.search(r"\b[vs]\d|\b[vs]\[", c) and not re.search(r"\bv\d+\.[lh]\b", c):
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
