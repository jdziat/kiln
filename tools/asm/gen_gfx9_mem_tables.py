#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate src/asm_gfx9_mem_tables.h: DS, FLAT/GLOBAL/SCRATCH, MUBUF and SMEM
instruction sets for gfx942 (CDNA3), derived from llvm-mc's disassembler."""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(__file__))
import gfx9_mc

MC = gfx9_mc.llvm_mc()
VDST, ADDR, D0, D1 = 4, 8, 12, 16  # 4-aligned probe registers so x2/x4/b64/b128 round-trip!
_ROLE_MAP = { VDST: 1, ADDR: 2, D0: 3, D1: 4 }
_ENCODED = {}
TEXTS = []
REG = re.compile(r"^[va](?:\[(\d+):\d+\]|(\d+))$")


def bytes4(w):
    return ",".join("0x%02x" % ((w >> (8 * i)) & 255) for i in range(4))


def reproduces(text, words):
    got = _ENCODED.get(text)
    return got is not None and list(words[:len(got)]) == list(got) and \
        all(w == 0 for w in words[len(got):])


def disasm_each(pairs):
    src = "".join(bytes4(w) + "\n" for words in pairs for w in words)
    p = subprocess.run([MC, "-triple=amdgcn-amd-amdhsa", "-mcpu=gfx942", "--disassemble",
                        "-show-encoding"], input=src, capture_output=True, text=True, check=False)
    decoded = {}
    for line in p.stdout.splitlines():
        m = re.match(r"\s+(\S.*?)\s*;\s*encoding:\s*\[([^\]]*)\]", line)
        if not m:
            continue
        by = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", m.group(2))]
        ws = tuple(int.from_bytes(bytes(by[i:i + 4]), "little") for i in range(0, len(by), 4))
        decoded.setdefault(ws, m.group(1))
    texts = [decoded.get(tuple(words)) or
             (decoded.get(tuple(words[:1])) if all(w == 0 for w in words[1:]) else None)
             for words in pairs]
    _ENCODED.update(gfx9_mc.enc_batch([t for t in texts if t and t not in _ENCODED]))
    return [t if t and reproduces(t, words) else None for t, words in zip(texts, pairs)]


def roles_of(text):
    mnem, _, rest = text.partition(" ")
    m = re.search(r"\s(offset0?:|offset1:|gds|sc0|sc1|nt|glc|slc|dlc)", " " + rest)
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
            # GFX9 DS: prefix 0x36 << 26, op in [24:17], offset1[15:8], offset0[7:0].
            w0 = (0x36 << 26) | (op << 17) | 0x0201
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
            mnem, roles, _extra, mods, text = got
            rows.append((mnem, op, roles, "offset0:" in mods))
            TEXTS.append(text)
    return rows


def flat_table():
    rows = []
    # GFX9 FLAT/SCRATCH/GLOBAL: prefix 0x37 << 26, op[24:18], seg[15:14], sve[13], sc0[16], nt[17]
    # w1: vaddr[7:0], data[15:8], saddr[22:16] (0x7F = off), acc[23], vdst[31:24].
    for seg, prefix in ((0, "flat_"), (1, "scratch_"), (2, "global_")):
        pairs, keys = [], []
        for op in range(128):
            for v in (VDST, 0):
                for d in (D0, 0):
                    for sc0 in (0, 1):
                        sve = 1 if seg == 1 else 0
                        w0 = (0x37 << 26) | (op << 18) | (sc0 << 16) | (seg << 14) | (sve << 13)
                        saddr = 0x7F if seg != 0 else 0
                        w1 = ADDR | (d << 8) | (saddr << 16) | (v << 24)
                        pairs.append([w0, w1])
                        keys.append((op, (ADDR, v, d, 0)))
        texts = disasm_each(pairs)
        by_op = {}
        for (op, c), t in zip(keys, texts):
            by_op.setdefault(op, []).append((c, t))
        for op in range(128):
            got = pick(by_op[op], prefix)
            if got:
                mnem, roles, _extra, _mods, text = got
                rows.append((mnem, op, seg, roles))
                TEXTS.append(text)
    return rows


def mubuf_table():
    pairs, keys = [], []
    for op in range(128):
        for noargs in (0, 1):
            w0 = (0x38 << 26) | (op << 18)
            w1 = 0 if noargs else (ADDR | (D0 << 8) | (1 << 16) | (0x80 << 24))
            pairs.append([w0, w1])
            keys.append((op, noargs))
    texts = disasm_each(pairs)
    rows = {}
    for (op, noargs), t in zip(keys, texts):
        if not t or not t.startswith("buffer_"):
            continue
        has_args = " " in t
        if has_args == (not noargs) and op not in rows:
            rows[op] = (t.split()[0], has_args)
            TEXTS.append(t)
    return [(n, op, int(a)) for op, (n, a) in sorted(rows.items())]


def smem_table():
    pairs, keys = [], []
    for op in range(256):
        for noargs in (0, 1):
            # GFX9 SMEM: prefix 0x30 << 26, op[25:18], imm[17], sdst[12:6], sbase[5:0].
            if noargs:
                w0 = (0x30 << 26) | (op << 18)
                w1 = 0
            else:
                w0 = (0x30 << 26) | (op << 18) | (1 << 17) | (4 << 6) | 2
                w1 = 0x10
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
            TEXTS.append(t)
    return [(n, op, int(a)) for op, (n, a) in sorted(rows.items())]


def corpus_lines():
    del TEXTS[:]
    ds_table()
    flat_table()
    mubuf_table()
    smem_table()
    return sorted(t for t in set(TEXTS) if "swizzle(" not in t)


def main():
    print("/* SPDX-License-Identifier: MIT */")
    print("/* Generated from llvm-mc for gfx942 by tools/asm/gen_gfx9_mem_tables.py. */")
    print("#ifndef AMDOSS_ASM_GFX9_MEM_TABLES_H")
    print("#define AMDOSS_ASM_GFX9_MEM_TABLES_H")
    print("static const struct ds_def gfx9_ds_defs[] = {")
    for mnem, op, roles, two in ds_table():
        print('    { "%s", 0x%02X, %d, { %s }, %d },' % (mnem, op, len(roles),
              ", ".join(str(r) for r in roles + [0] * (4 - len(roles))), int(two)))
    print("};\n")
    print("static const struct flat_def gfx9_flat_defs[] = {")
    for mnem, op, seg, roles in flat_table():
        print('    { "%s", 0x%02X, %d, %d, { %s } },' % (mnem, op, seg, len(roles),
              ", ".join(str(r) for r in roles + [0] * (3 - len(roles)))))
    print("};\n")
    print("static const struct mem_def gfx9_mubuf_defs[] = {")
    for mnem, op, a in mubuf_table():
        print('    { "%s", 0x%02X, %d },' % (mnem, op, a))
    print("};\n")
    print("static const struct mem_def gfx9_smem_defs[] = {")
    for mnem, op, a in smem_table():
        print('    { "%s", 0x%02X, %d },' % (mnem, op, a))
    print("};\n")
    print("#endif")


if __name__ == "__main__":
    main()
