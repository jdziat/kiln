#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Sweep every GFX11 opcode field through llvm-mc's disassembler.

Each instruction family is probed with fixed operand fields and every opcode
value; an opcode counts only when llvm-mc decodes the probe back to the same
first word, so a misdecode can never name the wrong opcode. Prints
"family<TAB>mnemonic<TAB>opcode<TAB>text<TAB>words" lines."""
import re
import subprocess
import sys

sys.path.insert(0, __import__("os").path.dirname(__file__))
import gfx11_mc

FAMILIES = [
    # family, opcode count, probe builder, opcode extractor
    ("sop2", 128, lambda op: [0x80000000 | op << 23 | 0 << 16 | 2 << 8 | 1]),
    ("sopk", 32, lambda op: [0xB0000000 | op << 23 | 0 << 16 | 4]),
    ("sop1", 256, lambda op: [0xBE800000 | op << 8 | 2]),
    ("sopc", 128, lambda op: [0xBF000000 | op << 16 | 2 << 8 | 1]),
    ("sopp", 128, lambda op: [0xBF800000 | op << 16]),
    ("vop2", 64, lambda op: [op << 25 | 0 << 17 | 2 << 9 | 0x101]),
    ("vop1", 256, lambda op: [0x7E000000 | op << 9 | 0x101]),
    ("vopc", 256, lambda op: [0x7C000000 | op << 17 | 2 << 9 | 0x101]),
    ("vop3", 1024, lambda op: [0xD4000000 | op << 16, 0x101 | 0x102 << 9 | 0x103 << 18]),
    # Two-source and one-source VOP3 opcodes refuse a non-zero src2/src1.
    ("vop3", 1024, lambda op: [0xD4000000 | op << 16, 0x101 | 0x102 << 9]),
    ("vop3", 1024, lambda op: [0xD4000000 | op << 16, 0x101]),
    ("vop3p", 128, lambda op: [0xCC000000 | op << 16 | 0x4000, 0x18000000 | 0x101 | 0x102 << 9 | 0x103 << 18]),
]


def opcode(family, w):
    return {
        "sop2": (w >> 23) & 0x7F, "sopk": (w >> 23) & 0x1F, "sop1": (w >> 8) & 0xFF,
        "sopc": (w >> 16) & 0x7F, "sopp": (w >> 16) & 0x7F, "vop2": (w >> 25) & 0x7F,
        "vop1": (w >> 9) & 0xFF, "vopc": (w >> 16) & 0xFF, "vop3": (w >> 16) & 0x3FF,
        "vop3p": (w >> 16) & 0x7F,
    }[family]


def family_of(w):
    """The encoding family of a first word, from its fixed prefix bits."""
    if w >> 23 == 0x17D: return "sop1"
    if w >> 23 == 0x17E: return "sopc"
    if w >> 23 == 0x17F: return "sopp"
    if w >> 28 == 0xB: return "sopk"
    if w >> 30 == 0x2: return "sop2"
    if w >> 25 == 0x3F: return "vop1"
    if w >> 25 == 0x3E: return "vopc"
    if w >> 26 == 0x35: return "vop3"
    if w >> 24 == 0xCC: return "vop3p"
    if w >> 31 == 0: return "vop2"
    return None


def disassemble(blobs):
    src = "".join(" ".join("0x%02x" % b for w in ws for b in w.to_bytes(4, "little")) + "\n"
                  for ws in blobs)
    p = subprocess.run([gfx11_mc.llvm_mc(), "-triple=amdgcn-amd-amdhsa", "-mcpu=" + gfx11_mc.MCPU,
                        "--disassemble", "-show-encoding"],
                       input=src, capture_output=True, text=True)
    out = []
    for line in p.stdout.splitlines():
        m = re.match(r"\s*(.*?)\s*;\s*encoding:\s*\[(.*)\]", line)
        if not m:
            continue
        by = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", m.group(2)))
        ws = [int.from_bytes(by[i:i + 4], "little") for i in range(0, len(by), 4)]
        out.append((m.group(1), ws))
    return out


def sweep():
    rows = []
    seen = set()
    for family, count, probe in FAMILIES:
        for op in range(count):
            want = probe(op)
            for text, ws in disassemble([want]):
                if ws[0] != want[0] or family_of(ws[0]) != family:
                    continue
                text = re.sub(r"/\*.*?\*/", "", text).strip()
                key = (family, text.split()[0])
                if key in seen:
                    continue
                seen.add(key)
                rows.append((family, key[1], opcode(family, ws[0]), text, ws))
    return rows


def main():
    for family, mnem, op, text, ws in sweep():
        print("%s\t%s\t%d\t%s\t%s" % (family, mnem, op, text, " ".join("%08x" % w for w in ws)))


if __name__ == "__main__":
    main()

