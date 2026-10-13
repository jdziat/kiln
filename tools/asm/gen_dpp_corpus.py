#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Emit a C corpus of (asm, expected words) pairs for the GFX11 DPP forms.

llvm-mc is the reference: each probe is encoded for gfx1151 and the words are
written out for tests/asm_encode.c. The DPP encoding is undocumented in the
public ISA PDFs, so the probe list varies every field (control, masks, flags,
source modifiers, register numbers and all three encoding classes) and the
generated corpus is what the assembler is checked against."""
import itertools

import gfx11_mc as derive2


def quad(a, b, c, d):
    return "quad_perm:[%d,%d,%d,%d]" % (a, b, c, d)


def control_probes():
    """Every DPP control shape llvm-mc accepts on gfx1151."""
    out = []
    for perm in itertools.product(range(4), repeat=4):
        out.append(quad(*perm))
    for op, lo in (("row_shl", 1), ("row_shr", 1), ("row_ror", 1),
                   ("row_share", 0), ("row_xmask", 0)):
        for n in range(lo, 16):
            out.append("%s:%d" % (op, n))
    out += ["row_mirror", "row_half_mirror"]
    return out


def flags():
    return ["", " bound_ctrl:0", " bound_ctrl:1", " fi:0", " fi:1",
            " bound_ctrl:1 fi:1"]


def probes():
    out = []
    # One control of each shape, on each encoding class, with the all-ones
    # masks that most code uses.
    for c in control_probes():
        out.append("v_mov_b32_dpp v0, v1 %s row_mask:0xf bank_mask:0xf" % c)
    # Exhaustive control coverage is already above; now vary the fields that
    # share the second word with it.
    for c in (quad(1, 0, 0, 0), "row_shr:4", "row_mirror"):
        for rm in range(16):
            out.append("v_mov_b32_dpp v0, v1 %s row_mask:0x%x bank_mask:0xf" % (c, rm))
        for bm in range(16):
            out.append("v_mov_b32_dpp v0, v1 %s row_mask:0xf bank_mask:0x%x" % (c, bm))
        for f in flags():
            out.append("v_mov_b32_dpp v0, v1 %s row_mask:0x1 bank_mask:0x2%s" % (c, f))
    # Register numbers in each operand slot of each class.
    for v in (0, 1, 5, 16, 33, 127, 255):
        out.append("v_mov_b32_dpp v%d, v1 quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % v)
        out.append("v_mov_b32_dpp v0, v%d quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % v)
        out.append("v_add_f32_dpp v%d, v1, v2 quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % v)
        out.append("v_add_f32_dpp v0, v%d, v2 quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % v)
        out.append("v_add_f32_dpp v0, v1, v%d quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % v)
        out.append("v_cmp_gt_i32_dpp vcc_lo, v%d, v1 quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % v)
        out.append("v_cmp_gt_i32_dpp vcc_lo, v1, v%d quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % v)
        out.append("v_cmpx_gt_i32_dpp v%d, v1 quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % v)
        out.append("v_cmpx_gt_i32_dpp v1, v%d quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % v)
        out.append("v_add_f32_e64_dpp v0, v%d, v1 quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % v)
        out.append("v_add_f32_e64_dpp v0, v1, v%d quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % v)
        out.append("v_fma_f32_e64_dpp v0, v1, v2, v%d quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % v)
    # Source modifiers on the VOP2 class.
    for a in ("v1", "-v1", "|v1|", "-|v1|"):
        for b in ("v2", "-v2", "|v2|", "-|v2|"):
            out.append("v_add_f32_dpp v0, %s, %s quad_perm:[0,1,2,3] row_mask:0x1 bank_mask:0x2" % (a, b))
    # VOP3 modifiers and output modifiers, which share the control word.
    for a in ("v1", "-v1", "|v1|", "-|v1|"):
        out.append("v_add_f32_e64_dpp v0, %s, v2 quad_perm:[0,1,2,3] row_mask:0x1 bank_mask:0x2" % a)
    for b in ("v2", "-v2", "|v2|", "-|v2|"):
        out.append("v_add_f32_e64_dpp v0, v1, %s quad_perm:[0,1,2,3] row_mask:0x1 bank_mask:0x2" % b)
    out += [
        "v_add_f32_e64_dpp v0, v1, v2 clamp quad_perm:[0,1,2,3] row_mask:0x1 bank_mask:0x2",
        "v_add_f32_e64_dpp v0, v1, v2 mul:2 quad_perm:[0,1,2,3] row_mask:0x1 bank_mask:0x2",
        "v_add_f32_e64_dpp v0, v1, v2 mul:4 quad_perm:[0,1,2,3] row_mask:0x1 bank_mask:0x2",
        "v_add_f32_e64_dpp v0, v1, v2 div:2 quad_perm:[0,1,2,3] row_mask:0x1 bank_mask:0x2",
        "v_fma_f32_e64_dpp v0, v1, v2, v3 quad_perm:[0,1,2,3] row_mask:0x1 bank_mask:0x2",
        "v_fma_f32_e64_dpp v0, -v1, v2, v3 quad_perm:[0,1,2,3] row_mask:0x1 bank_mask:0x2",
        "v_mul_f32_e64_dpp v0, |v1|, v2 clamp div:2 quad_perm:[0,1,2,3] row_mask:0x1 bank_mask:0x2",
        "v_mul_f32_e64_dpp v0, |v1|, v2 clamp quad_perm:[0,1,2,3] row_mask:0x1 bank_mask:0x2",
        "v_cndmask_b32_dpp v0, v1, v2, vcc_lo quad_perm:[0,1,2,3] row_mask:0x1 bank_mask:0x2",
        "v_cndmask_b32_dpp v0, -v1, v2, vcc_lo quad_perm:[0,1,2,3] row_mask:0x1 bank_mask:0x2",
    ]
    # A spread of opcodes across the three 32-bit classes and VOP3.
    for op in ("v_rcp_f32", "v_cvt_f32_i32", "v_floor_f32", "v_not_b32",
               "v_sin_f32"):
        out.append("%s_dpp v0, v1 quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % op)
    for op in ("v_sub_f32", "v_mul_f32", "v_max_f32", "v_min_f32", "v_and_b32",
               "v_or_b32", "v_lshlrev_b32", "v_add_nc_u32", "v_add_f16"):
        out.append("%s_dpp v0, v1, v2 quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % op)
    for op in ("v_cmp_lt_i32", "v_cmp_eq_u32", "v_cmp_gt_f32", "v_cmp_ne_i32"):
        out.append("%s_dpp vcc_lo, v0, v1 quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % op)
    for op in ("v_cmpx_lt_i32", "v_cmpx_eq_u32", "v_cmpx_gt_f32"):
        out.append("%s_dpp v0, v1 quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % op)
    for op in ("v_add_f32", "v_sub_f32", "v_mul_f32", "v_max_f32"):
        out.append("%s_e64_dpp v0, v1, v2 quad_perm:[0,1,2,3] row_mask:0xf bank_mask:0xf" % op)
    return out


def main():
    cases = list(dict.fromkeys(probes()))
    encoded = derive2.enc_batch(cases)
    rejected = [t for t in cases if t not in encoded]
    if rejected:
        raise SystemExit("llvm-mc rejected %d DPP probes, first: %s" % (len(rejected), rejected[0]))
    print("/* SPDX-License-Identifier: MIT */")
    print("/* Generated by tools/asm/gen_dpp_corpus.py from llvm-mc for gfx1151. */")
    print("static const struct asm_case dpp_cases[] = {")
    for text in cases:
        w = encoded[text]
        ws = ", ".join("0x%08Xu" % x for x in w)
        pad = " " * max(0, 62 - len(text))
        print('    { "%s",%s %u, { %s } },' % (text, pad, len(w), ws))
    print("};")


if __name__ == "__main__":
    main()
