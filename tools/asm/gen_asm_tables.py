#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate src/asm_tables.h from llvm-mc for gfx1151."""
import sys
import asm_forms as gen_final
import gfx11_mc as derive2

def opof(form, w):
    return gen_final.opof(form, w)

def main():
    print("/* SPDX-License-Identifier: MIT */")
    print("/* Generated from llvm-mc for gfx1151 by tools/asm/gen_asm_tables.py. */")
    print("#ifndef AMDOSS_ASM_TABLES_H")
    print("#define AMDOSS_ASM_TABLES_H")
    for form, cases in gen_final.FORMS.items():
        seen = {}
        for c in cases:
            mn = c.split()[0]
            try:
                w = derive2.enc(c)[0]
            except Exception:
                continue
            op = opof(form, w)
            if mn in seen and seen[mn] != op:
                raise SystemExit("%s: cases disagree on the opcode (0x%X vs 0x%X)"
                                 % (mn, seen[mn], op))
            seen[mn] = op
        name = {"sop1": "sop1_defs", "sop2": "sop2_defs", "sopc": "sopc_defs",
                "vop1": "vop1_defs", "vop2": "vop2_defs", "vopc": "vopc_defs",
                "vop3": "vop3_defs", "vop3p": "vop3p_defs"}[form]
        print("static const struct name_op %s[] = {" % name)
        for mn in sorted(seen):
            print('    { "%s", 0x%X },' % (mn, seen[mn]))
        print("};")
        print()
    print("#endif")

if __name__ == "__main__":
    main()
