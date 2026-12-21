#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Sweep every GFX12 (RDNA4) scalar and vector opcode field through llvm-mc's disassembler."""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(__file__))
import gfx12_mc

FAMILIES = [
    ("sop2", 128, lambda op: [0x80000000 | op << 23 | 0 << 16 | 4 << 8 | 2]),
    ("sopk", 32, lambda op: [0xB0000000 | op << 23 | 0 << 16 | 4]),
    ("sop1", 256, lambda op: [0xBE800000 | op << 8 | 2]),
    ("sop1", 256, lambda op: [0xBE800000 | op << 8 | 0xC1]),  # s_barrier_signal -1
    ("sopc", 128, lambda op: [0xBF000000 | op << 16 | 4 << 8 | 2]),
    ("sopp", 128, lambda op: [0xBF800000 | op << 16]),
    ("vop2", 64, lambda op: [op << 25 | 0 << 17 | 2 << 9 | 0x101]),
    ("vop1", 256, lambda op: [0x7E000000 | op << 9 | 0x101]),
    ("vop1", 256, lambda op: [0x7E000000 | op << 9]),
    ("vopc", 256, lambda op: [0x7C000000 | op << 17 | 2 << 9 | 0x101]),
    ("vop3", 1024, lambda op: [0xD4000000 | op << 16, 0x101 | 0x102 << 9 | 0x103 << 18]),
    ("vop3", 1024, lambda op: [0xD4000000 | op << 16, 0x101 | 0x102 << 9]),
    ("vop3", 1024, lambda op: [0xD4000000 | op << 16, 0x101]),
    ("vop3p", 128, lambda op: [0xCC000000 | op << 16 | 0x4000, 0x18000000 | 0x108 | 0x10C << 9 | 0x100 << 18]),
    ("vop3p", 128, lambda op: [0xCC000000 | op << 16 | 0x4000, 0x18000000 | 0x108 | 0x10C << 9]),
]


def opcode(family, w):
    return {
        "sop2": (w >> 23) & 0x7F, "sopk": (w >> 23) & 0x1F, "sop1": (w >> 8) & 0xFF,
        "sopc": (w >> 16) & 0x7F, "sopp": (w >> 16) & 0x7F, "vop2": (w >> 25) & 0x7F,
        "vop1": (w >> 9) & 0xFF, "vopc": (w >> 17) & 0xFF, "vop3": (w >> 16) & 0x3FF,
        "vop3p": (w >> 16) & 0x7F,
    }[family]


def family_of(w):
    if w >> 23 == 0x17D:
        return "sop1"
    if w >> 23 == 0x17E:
        return "sopc"
    if w >> 23 == 0x17F:
        return "sopp"
    if w >> 28 == 0xB:
        return "sopk"
    if w >> 30 == 0x2:
        return "sop2"
    if w >> 25 == 0x3F:
        return "vop1"
    if w >> 25 == 0x3E:
        return "vopc"
    if w >> 26 == 0x35:
        return "vop3"
    if w >> 24 == 0xCC:
        return "vop3p"
    if w >> 31 == 0:
        return "vop2"
    return None


def disassemble_batch(blobs):
    src = "".join(" ".join("0x%02x" % b for w in ws for b in w.to_bytes(4, "little")) + "\n"
                  for ws in blobs)
    p = subprocess.run([gfx12_mc.llvm_mc(), "-triple=amdgcn-amd-amdhsa", "-mcpu=" + gfx12_mc.MCPU,
                        "--disassemble", "-show-encoding"],
                       input=src, capture_output=True, text=True, check=False)
    by_words = {}
    for line in p.stdout.splitlines():
        m = re.match(r"\s*(.*?)\s*;\s*encoding:\s*\[(.*)\]", line)
        if not m:
            continue
        by = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", m.group(2)))
        ws = tuple(int.from_bytes(by[i:i + 4], "little") for i in range(0, len(by), 4))
        by_words.setdefault(ws, m.group(1))
    return by_words


def sweep():
    rows = []
    seen = set()
    for family, count, probe in FAMILIES:
        blobs = [probe(op) for op in range(count)]
        decoded = disassemble_batch(blobs)
        for op, want in enumerate(blobs):
            text = decoded.get(tuple(want))
            if not text:
                continue
            if family_of(want[0]) != family:
                continue
            text = re.sub(r"/\*.*?\*/", "", text).strip()
            mnem = text.split()[0]
            key = (family, mnem)
            if key in seen:
                continue
            seen.add(key)
            rows.append((family, mnem, opcode(family, want[0]), text, want))
    return rows


def main():
    for family, mnem, op, text, ws in sweep():
        print("%s\t%s\t%d\t%s\t%s" % (family, mnem, op, text, " ".join("%08x" % w for w in ws)))


if __name__ == "__main__":
    main()
