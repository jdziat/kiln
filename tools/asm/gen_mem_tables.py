#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate src/asm_mem_tables.h: the DS, FLAT/GLOBAL/SCRATCH, MUBUF and SMEM
instruction sets for gfx1151, taken from llvm-mc's disassembler.

Every opcode is probed with register fields set to known values. The operand
order llvm prints tells us which encoded field plays which role, so the C
encoder is a generic table walk rather than hand-written per-instruction code.
Only combinations whose printed operands account for every non-zero field are
kept, so an opcode that ignores a field cannot mislead the table.
"""
import re
import subprocess
import sys

import gfx11_mc

MC = gfx11_mc.llvm_mc()
VDST, ADDR, D0, D1 = 1, 2, 3, 4          # probe values double as role ids


def bytes4(w):
    return ",".join("0x%02x" % ((w >> (8 * i)) & 255) for i in range(4))


def disasm_each(pairs):
    """Disassemble each dword list; return one instruction text (or None).

    Every decoded instruction is keyed by its own encoding bytes, so a probe
    llvm-mc rejects cannot shift the results for its neighbours. A decoded
    text is kept only if assembling it again reproduces the probe words."""
    src = "".join(bytes4(w) + "\n" for words in pairs for w in words)
    p = subprocess.run([MC, "-triple=amdgcn-amd-amdhsa", "-mcpu=gfx1151", "--disassemble",
                        "-show-encoding"], input=src, capture_output=True, text=True)
    decoded = {}
    for line in p.stdout.splitlines():
        m = re.match(r"\s+(\S.*?)\s*;\s*encoding:\s*\[([^\]]*)\]", line)
        if not m:
            continue
        by = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", m.group(2))]
        ws = tuple(int.from_bytes(bytes(by[i:i + 4]), "little") for i in range(0, len(by), 4))
        decoded.setdefault(ws, m.group(1))
    # A one-word decode is a fallback only for probes whose second word is
    # zero; otherwise it would name a different, shorter instruction.
    texts = [decoded.get(tuple(words)) or
             (decoded.get(tuple(words[:1])) if all(w == 0 for w in words[1:]) else None)
             for words in pairs]
    _ENCODED.update(gfx11_mc.enc_batch([t for t in texts if t and t not in _ENCODED]))
    return [t if t and reproduces(t, words) else None for t, words in zip(texts, pairs)]


def reproduces(text, words):
    """True when assembling text gives back exactly the probe words."""
    got = _ENCODED.get(text)
    return got is not None and list(words[:len(got)]) == list(got) and \
        all(w == 0 for w in words[len(got):])


_ENCODED = {}


TEXTS = []
REG = re.compile(r"^v(?:\[(\d+):\d+\]|(\d+))$")


def roles_of(text):
    """Return (mnemonic, [role ids in printed order], extra operands, modifiers)."""
    mnem, _, rest = text.partition(" ")
    m = re.search(r"\s(offset0?:|offset1:|gds|glc|slc|dlc)", " " + rest)
    mods = ""
    if m:
        mods = rest[m.start():].strip() if m.start() else rest
        rest = rest[:m.start()]
    roles, extra = [], []
    for tok in [t.strip() for t in re.split(r",(?![^\[]*\])", rest) if t.strip()]:
        r = REG.match(tok)
        if r:
            roles.append(int(r.group(1) or r.group(2)))
        else:
            extra.append(tok)
    return mnem, roles, extra, mods


def pick(cands, prefix):
    """First probe whose printed registers are exactly its non-zero fields."""
    for fields, text in cands:
        if not text or not text.startswith(prefix):
            continue
        mnem, roles, extra, mods = roles_of(text)
        # Only the address-mode keywords may print without a register role;
        # any other operand would be dropped from roles[].
        if any(e not in ("off",) for e in extra):
            continue
        if sorted(roles) == sorted(f for f in fields if f) and len(set(roles)) == len(roles):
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
            pairs.append([w0, w1]); keys.append((op, c))
    texts = disasm_each(pairs)
    by_op = {}
    for (op, c), t in zip(keys, texts):
        by_op.setdefault(op, []).append((c, t))
    rows = []
    for op in range(256):
        got = pick(by_op[op], "ds_")
        if got:
            mnem, roles, extra, mods, text = got
            rows.append((mnem, op, roles, "offset0:" in mods))
            TEXTS.append(text)
    return rows


def flat_table():
    rows = []
    for seg, prefix in ((0, "flat_"), (1, "scratch_"), (2, "global_")):
        pairs, keys = [], []
        for op in range(128):
            for v in (VDST, 0):
                for d in (D0, 0):
                    for glc in (0, 1):
                        w0 = (0x37 << 26) | (op << 18) | (seg << 16) | (glc << 14)
                        sve = 1 if seg == 1 else 0
                        w1 = ADDR | (d << 8) | (0x7C << 16) | (sve << 23) | (v << 24)
                        pairs.append([w0, w1]); keys.append((op, (ADDR, v, d, 0)))
        texts = disasm_each(pairs)
        by_op = {}
        for (op, c), t in zip(keys, texts):
            by_op.setdefault(op, []).append((c, t))
        for op in range(128):
            got = pick(by_op[op], prefix)
            if got:
                mnem, roles, extra, mods, text = got
                rows.append((mnem, op, seg, roles))
                TEXTS.append(text)
    return rows


def mubuf_table():
    pairs, keys = [], []
    for op in range(128):
        for noargs in (0, 1):
            w0 = (0x38 << 26) | (op << 18)
            w1 = 0 if noargs else (ADDR | (D0 << 8) | (1 << 16) | (1 << 22) | (0x80 << 24))
            pairs.append([w0, w1]); keys.append((op, noargs))
    texts = disasm_each(pairs)
    rows = {}
    # tbuffer_* share the MUBUF opcode space but take a format operand the
    # encoder does not model, so only buffer_* rows enter the table.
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
    for op in range(64):
        for noargs in (0, 1):
            w0 = (0x3D << 26) | (op << 18) | (4 << 6) | 2      # sbase 2: s[4:5], or s[4:7] for buffers
            w1 = 0 if noargs else ((0x7C << 25) | 0x10)
            if noargs: w0 = (0x3D << 26) | (op << 18)
            pairs.append([w0, w1]); keys.append((op, noargs))
    texts = disasm_each(pairs)
    rows = {}
    for (op, noargs), t in zip(keys, texts):
        if not t or not t.startswith("s_"):
            continue
        has_args = " " in t
        # s_atc_probe* are privileged address-translation probes, not kernel code.
        if has_args == (not noargs) and op not in rows and not t.startswith("s_atc_probe"):
            rows[op] = (t.split()[0], has_args)
            TEXTS.append(t)
    return [(n, op, int(a)) for op, (n, a) in sorted(rows.items())]


def corpus_lines():
    """Every instruction the tables describe, as llvm-mc printed it."""
    del TEXTS[:]
    ds_table(); flat_table(); mubuf_table(); smem_table()
    return sorted(t for t in set(TEXTS) if "swizzle(" not in t)


def main():
    print("/* SPDX-License-Identifier: MIT */")
    print("/* Generated from llvm-mc for gfx1151 by tools/asm/gen_mem_tables.py. */")
    print("#ifndef AMDOSS_ASM_MEM_TABLES_H")
    print("#define AMDOSS_ASM_MEM_TABLES_H")
    print("/* Role ids: 1 = VDST, 2 = VADDR, 3 = DATA0, 4 = DATA1. roles[] lists them")
    print(" * in assembly operand order. */")
    print("struct ds_def { const char *name; uint8_t op, nroles, roles[4], two_offsets; };")
    print("static const struct ds_def ds_defs[] = {")
    for mnem, op, roles, two in ds_table():
        print('    { "%s", 0x%02X, %d, { %s }, %d },' % (mnem, op, len(roles),
              ", ".join(str(r) for r in roles + [0] * (4 - len(roles))), int(two)))
    print("};\n")
    print("/* seg: 0 = flat, 1 = scratch, 2 = global. */")
    print("struct flat_def { const char *name; uint8_t op, seg, nroles, roles[3]; };")
    print("static const struct flat_def flat_defs[] = {")
    for mnem, op, seg, roles in flat_table():
        print('    { "%s", 0x%02X, %d, %d, { %s } },' % (mnem, op, seg, len(roles),
              ", ".join(str(r) for r in roles + [0] * (3 - len(roles)))))
    print("};\n")
    print("struct mem_def { const char *name; uint8_t op, has_args; };")
    print("static const struct mem_def mubuf_defs[] = {")
    for mnem, op, a in mubuf_table():
        print('    { "%s", 0x%02X, %d },' % (mnem, op, a))
    print("};\n")
    print("static const struct mem_def smem_defs[] = {")
    for mnem, op, a in smem_table():
        print('    { "%s", 0x%02X, %d },' % (mnem, op, a))
    print("};\n")
    print("#endif")


if __name__ == "__main__":
    main()
