#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate src/asm_gfx12_mod_tables.h: which VOP3 opcodes accept which modifiers on gfx1201."""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(__file__))
import gfx12_mc
import sweep_gfx12

MOD_CLAMP, MOD_OMOD, MOD_OPSEL, MOD_NEG, MOD_ABS = 1, 2, 4, 8, 16


def e64_text(mnem, text):
    if mnem.endswith("_e32"):
        name = mnem[:-4] + "_e64"
        text = text.replace(mnem, name, 1).replace("vcc_lo, ", "s0, ", 1)
        return text, name
    return text, mnem


def with_first_source(text, wrap):
    head, _, ops = text.partition(" ")
    parts = [p.strip() for p in ops.split(",")]
    for i in range(1, len(parts)):
        if re.fullmatch(r"v\d+|v\[\d+:\d+\]", parts[i]):
            parts[i] = wrap(parts[i])
            return head + " " + ", ".join(parts)
    return None


def accepted(lines):
    src = "".join("\t" + ln + "\n" for ln in lines)
    p = subprocess.run([gfx12_mc.llvm_mc(), "-triple=amdgcn-amd-amdhsa", "-mcpu=" + gfx12_mc.MCPU,
                        "-show-encoding"], input=src, capture_output=True, text=True, check=False)
    bad = {int(m.group(1)) for m in re.finditer(r"<stdin>:(\d+):\d+: (error|warning)", p.stderr)}
    return [i + 1 not in bad for i in range(len(lines))]


def main():
    rows = {}
    probes, owners = [], []
    for family, mnem, _op, text, _w in sweep_gfx12.sweep():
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
    # Also include aliases that map to VOP3 ops
    aliases = [
        ("v_max_f32_e64", "v_max_num_f32_e64"),
        ("v_min_f32_e64", "v_min_num_f32_e64"),
        ("v_cvt_pkrtz_f16_f32_e64", "v_cvt_pk_rtz_f16_f32_e64"),
    ]
    for (name, bit), ok in zip(owners, accepted(probes)):
        if ok:
            rows[name] |= bit
    for alias, target in aliases:
        if target in rows and alias not in rows:
            rows[alias] = rows[target]
    print("/* SPDX-License-Identifier: MIT */")
    print("/* Generated from llvm-mc for gfx1201 by tools/asm/gen_gfx12_mod_tables.py. */")
    print("#ifndef KILN_ASM_GFX12_MOD_TABLES_H")
    print("#define KILN_ASM_GFX12_MOD_TABLES_H")
    print("enum { G12_MOD_CLAMP = %d, G12_MOD_OMOD = %d, G12_MOD_OPSEL = %d, G12_MOD_NEG = %d, G12_MOD_ABS = %d };"
          % (MOD_CLAMP, MOD_OMOD, MOD_OPSEL, MOD_NEG, MOD_ABS))
    print("static const struct name_op gfx12_vop3_mod_defs[] = {")
    for name in sorted(rows):
        print('    { "%s", 0x%X },' % (name, rows[name]))
    print("};")
    print("#endif")


if __name__ == "__main__":
    main()
