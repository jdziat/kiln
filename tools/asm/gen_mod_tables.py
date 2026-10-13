#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate src/asm_mod_tables.h: which VOP3 opcodes accept which modifiers
on gfx1151.

For each VALU instruction llvm-mc decodes (sweep_gfx11), the probe text is
assembled in its VOP3 spelling with one modifier added: clamp, an output
modifier (mul:2), op_sel on the first source, and -x and |x| on the first
VGPR source. llvm-mc's accept/reject verdict for each probe becomes one bit,
and the encoder refuses whatever llvm-mc refuses.
"""
import re
import subprocess

import gfx11_mc
import sweep_gfx11

MOD_CLAMP, MOD_OMOD, MOD_OPSEL, MOD_NEG, MOD_ABS = 1, 2, 4, 8, 16


def e64_text(mnem, text):
    """The VOP3 spelling of an instruction the sweep found."""
    if mnem.endswith("_e32"):
        name = mnem[:-4] + "_e64"
        text = text.replace(mnem, name, 1).replace("vcc_lo, ", "s0, ", 1)
        return text, name
    return text, mnem


def with_first_source(text, wrap):
    """Wrap the first VGPR source operand, or return None if there is none."""
    head, _, ops = text.partition(" ")
    parts = [p.strip() for p in ops.split(",")]
    for i in range(1, len(parts)):
        if re.fullmatch(r"v\d+|v\[\d+:\d+\]", parts[i]):
            parts[i] = wrap(parts[i])
            return head + " " + ", ".join(parts)
    return None


def accepted(lines):
    src = "".join("\t" + l + "\n" for l in lines)
    p = subprocess.run([gfx11_mc.llvm_mc(), "-triple=amdgcn-amd-amdhsa", "-mcpu=" + gfx11_mc.MCPU,
                        "-show-encoding"], input=src, capture_output=True, text=True)
    bad = {int(m.group(1)) for m in re.finditer(r"<stdin>:(\d+):\d+: (error|warning)", p.stderr)}
    return [i + 1 not in bad for i in range(len(lines))]


def main():
    rows = {}
    probes, owners = [], []
    for family, mnem, _op, text, _w in sweep_gfx11.sweep():
        if family not in ("vop1", "vop2", "vopc", "vop3") or mnem.startswith("v_cmpx_"):
            continue
        text, name = e64_text(mnem, text)
        if name in rows:
            continue
        rows[name] = 0
        nsrc = text.count(",")
        cand = [
            (MOD_CLAMP, text + " clamp"),
            (MOD_OMOD, text + " mul:2"),
            (MOD_OPSEL, text + " op_sel:[" + ",".join(["1"] + ["0"] * nsrc) + "]"),
            (MOD_NEG, with_first_source(text, lambda s: "-" + s)),
            (MOD_ABS, with_first_source(text, lambda s: "|" + s + "|")),
        ]
        for bit, line in cand:
            if line:
                probes.append(line)
                owners.append((name, bit))
    for (name, bit), ok in zip(owners, accepted(probes)):
        if ok:
            rows[name] |= bit
    print("/* SPDX-License-Identifier: MIT */")
    print("/* Generated from llvm-mc for gfx1151 by tools/asm/gen_mod_tables.py. */")
    print("#ifndef AMDOSS_ASM_MOD_TABLES_H")
    print("#define AMDOSS_ASM_MOD_TABLES_H")
    print("enum { MOD_CLAMP = %d, MOD_OMOD = %d, MOD_OPSEL = %d, MOD_NEG = %d, MOD_ABS = %d };"
          % (MOD_CLAMP, MOD_OMOD, MOD_OPSEL, MOD_NEG, MOD_ABS))
    print("static const struct name_op vop3_mod_defs[] = {")
    for name in sorted(rows):
        print('    { "%s", 0x%X },' % (name, rows[name]))
    print("};")
    print("#endif")


if __name__ == "__main__":
    main()
