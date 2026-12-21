#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate src/asm_gfx12_mem_tables.h: DS, VFLAT/VSCRATCH/VGLOBAL, and SMEM
instruction sets for gfx1201 (RDNA4), derived from llvm-mc's disassembler."""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(__file__))
import gfx12_mc

MC = gfx12_mc.llvm_mc()
VDST, ADDR, D0, D1 = 4, 8, 12, 16
_ROLE_MAP = {VDST: 1, ADDR: 2, D0: 3, D1: 4}
_ENCODED = {}
REG = re.compile(r"^v(?:\[(\d+):\d+\]|(\d+))$")


def bytes4(w):
    return ",".join("0x%02x" % ((w >> (8 * i)) & 255) for i in range(4))


def reproduces(text, words):
    got = _ENCODED.get(text)
    return got is not None and list(words[:len(got)]) == list(got) and \
        all(w == 0 for w in words[len(got):])


def disasm_each(tuples):
    src = "".join(" ".join(bytes4(w) for w in words) + "\n" for words in tuples)
    p = subprocess.run([MC, "-triple=amdgcn-amd-amdhsa", "-mcpu=" + gfx12_mc.MCPU,
                        "--disassemble", "-show-encoding"],
                       input=src, capture_output=True, text=True, check=False)
    decoded = {}
    for line in p.stdout.splitlines():
        m = re.match(r"\s+(\S.*?)\s*;\s*encoding:\s*\[([^\]]*)\]", line)
        if not m:
            continue
        by = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", m.group(2))]
        ws = tuple(int.from_bytes(bytes(by[i:i + 4]), "little") for i in range(0, len(by), 4))
        decoded.setdefault(ws, m.group(1))
    texts = [decoded.get(tuple(words)) for words in tuples]
    _ENCODED.update(gfx12_mc.enc_batch([t for t in texts if t and t not in _ENCODED]))
    return [t if t and reproduces(t, words) else None for t, words in zip(texts, tuples)]


def roles_of(text):
    mnem, _, rest = text.partition(" ")
    m = re.search(r"\s(offset0?:|offset1:|th:|scope:|gds|scale_offset|nv)", " " + rest)
    mods = ""
    if m:
        mods = rest[m.start():].strip() if m.start() else rest
        rest = rest[:m.start()]
    roles, extra = [], []
    for tok in [t.strip() for t in re.split(r",(?![^\[]*\])", rest) if t.strip()]:
        r = REG.match(tok)
        if r:
            v = int(r.group(1) or r.group(2))
            if v in _ROLE_MAP:
                roles.append(_ROLE_MAP[v])
            else:
                extra.append(tok)
        else:
            extra.append(tok)
    return mnem, roles, extra, mods


def pick(cands, prefix):
    for fields, text in cands:
        if not text or not text.startswith(prefix):
            continue
        mnem, roles, extra, mods = roles_of(text)
        if any(e not in ("off",) for e in extra):
            continue
        if sorted(roles) == sorted(_ROLE_MAP[f] for f in fields if f) and len(set(roles)) == len(roles):
            return mnem, roles, extra, mods, text
    return None


def ds_table():
    combos = [(a, v, d0, d1) for a in (ADDR, 0) for v in (VDST, 0) for d0 in (D0, 0) for d1 in (D1, 0)]
    pairs, keys = [], []
    for op in range(256):
        for c in combos:
            a, v, d0, d1 = c
            w0 = (0x36 << 26) | (op << 18) | 0x0201
            w1 = a | (d0 << 8) | (d1 << 16) | (v << 24)
            pairs.append([w0, w1])
            keys.append((op, c))
    texts = disasm_each(pairs)
    by_op = {}
    for (op, c), t in zip(keys, texts):
        by_op.setdefault(op, []).append((c, t))
    rows = []
    for op in range(256):
        got = pick(by_op[op], "ds_")
        if got:
            mnem, roles, _extra, mods, _text = got
            rows.append((mnem, op, roles, "offset0:" in mods))
    return rows


def flat_table():
    rows = []
    # GFX12 VFLAT (0xEC), VSCRATCH (0xED), VGLOBAL (0xEE): 3 dwords.
    # w0: [31:24]=0xEC+seg, [21:14]=op, [7:0]=saddr (0x7C=off)
    # w1: [30:23]=vdata, [22:20]=th, [19:18]=scope, [17]=sve, [7:0]=vdst
    # w2: [31:8]=ioffset, [7:0]=vaddr
    for seg, prefix in ((0, "flat_"), (1, "scratch_"), (2, "global_")):
        triples, keys = [], []
        for op in range(256):
            # Probe normal register combinations (th=0 and th=1 for returning atomics)
            for v in (VDST, 0):
                for d in (D0, 0):
                    for th in (0, 1):
                        sve = 1 if seg == 1 else 0
                        w0 = ((0xEC + seg) << 24) | (op << 14) | 0x7C
                        w1 = v | (sve << 17) | (th << 20) | (d << 23)
                        w2 = ADDR
                        triples.append([w0, w1, w2])
                        keys.append((op, (ADDR, v, d, 0)))
            # Also probe 0-operand cache control ops (global_inv, global_wb, global_wbinv)
            if seg == 2:
                w0 = (0xEE << 24) | (op << 14) | 0x7C
                w1 = (2 << 18)  # scope:SCOPE_DEV
                w2 = 0
                triples.append([w0, w1, w2])
                keys.append((op, (0, 0, 0, 0)))
        texts = disasm_each(triples)
        by_op = {}
        for (op, c), t in zip(keys, texts):
            by_op.setdefault(op, []).append((c, t))
        for op in range(256):
            got = pick(by_op[op], prefix)
            if got:
                mnem, roles, _extra, _mods, _text = got
                rows.append((mnem, op, seg, roles))
    return rows


def smem_table():
    pairs, keys = [], []
    for op in range(128):
        for noargs in (0, 1):
            # GFX12 SMEM: w0=[31:26]=0x3D, [24:23]=th, [22:21]=scope, [19:13]=op, [12:6]=sdata, [5:0]=sbase>>1
            # w1=[31:25]=soffset (0x7C=null), [23:0]=ioffset
            if noargs:
                w0 = (0x3D << 26) | (op << 13)
                w1 = 0
            else:
                w0 = (0x3D << 26) | (op << 13) | (4 << 6) | 2
                w1 = (0x7C << 25) | 0x10
            pairs.append([w0, w1])
            keys.append((op, noargs))
    texts = disasm_each(pairs)
    rows = {}
    for (op, noargs), t in zip(keys, texts):
        if not t or not t.startswith("s_"):
            continue
        has_args = " " in t
        if has_args == (not noargs) and op not in rows and not t.startswith("s_atc_probe"):
            rows[op] = (t.split()[0], has_args)
    return [(n, op, int(a)) for op, (n, a) in sorted(rows.items())]


def main():
    ds = ds_table()
    flat = flat_table()
    smem = smem_table()
    print("/* SPDX-License-Identifier: MIT */")
    print("/* Generated from llvm-mc for gfx1201 by tools/asm/gen_gfx12_mem_tables.py. */")
    print("#ifndef KILN_ASM_GFX12_MEM_TABLES_H")
    print("#define KILN_ASM_GFX12_MEM_TABLES_H")
    print("static const struct ds_def gfx12_ds_defs[] = {")
    for mnem, op, roles, two in ds:
        r = roles + [0] * (4 - len(roles))
        print('    { "%s", 0x%02X, %d, { %d, %d, %d, %d }, %d },' %
              (mnem, op, len(roles), r[0], r[1], r[2], r[3], int(two)))
    print("};")
    print()
    print("static const struct flat_def gfx12_flat_defs[] = {")
    for mnem, op, seg, roles in flat:
        r = roles + [0] * (3 - len(roles))
        print('    { "%s", 0x%02X, %d, %d, { %d, %d, %d } },' %
              (mnem, op, seg, len(roles), r[0], r[1], r[2]))
    print("};")
    print()
    print("static const struct mem_def gfx12_smem_defs[] = {")
    for mnem, op, has_args in smem:
        print('    { "%s", 0x%02X, %d },' % (mnem, op, has_args))
    print("};")
    print("#endif")


if __name__ == "__main__":
    main()
