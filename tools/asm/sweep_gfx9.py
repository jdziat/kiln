#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Sweep every GFX942 (CDNA3) opcode field through llvm-mc's disassembler."""
import re
import subprocess
import sys

sys.path.insert(0, __import__("os").path.dirname(__file__))
import gfx9_mc

FAMILIES = [
    ("sop2", 128, lambda op: [0x80000000 | (op << 23) | (0 << 16) | (2 << 8) | 1]),
    ("sopk", 32, lambda op: [0xB0000000 | (op << 23) | (0 << 16) | 4]),
    ("sop1", 256, lambda op: [0xBE800000 | (op << 8) | 2]),
    ("sopc", 128, lambda op: [0xBF000000 | (op << 16) | (2 << 8) | 1]),
    ("sopp", 128, lambda op: [0xBF800000 | (op << 16)]),
    ("vop2", 64, lambda op: [(op << 25) | (0 << 17) | (2 << 9) | 0x101]),
    ("vop1", 256, lambda op: [0x7E000000 | (op << 9) | 0x101]),
    ("vopc", 256, lambda op: [0x7C000000 | (op << 17) | (2 << 9) | 0x101]),
    # GFX9 VOP3 prefix is 0x34 << 26 (0xD0000000), opcode in [25:16] (10 bits).
    ("vop3", 1024, lambda op: [0xD0000000 | (op << 16), 0x101 | (0x102 << 9) | (0x103 << 18)]),
    ("vop3", 1024, lambda op: [0xD0000000 | (op << 16), 0x101 | (0x102 << 9)]),
    ("vop3", 1024, lambda op: [0xD0000000 | (op << 16), 0x101]),
    # GFX9 VOP3P / VOP3P-MAI prefix is 0xD3800000, opcode in [22:16] (7 bits).
    # Standard VOP3P (dot/pk): op_sel_hi = 111 (bit14 + w1[28:27]=3).
    ("vop3p", 128, lambda op: [0xD3800000 | (op << 16) | 0x4000, 0x18000000 | 0x101 | (0x102 << 9) | (0x103 << 18)]),
    ("vop3p", 128, lambda op: [0xD3800000 | (op << 16) | 0x4000, 0x18000000 | 0x101 | (0x102 << 9)]),
    ("vop3p", 128, lambda op: [0xD3800000 | (op << 16) | 0x4000, 0x18000000 | 0x100]),
    # VOP3P-MAI (MFMA): acc_cd=1 (bit15=1), op_sel/op_sel_hi=0, src0=v0, src1=v2, src2=a0, vdst=a0.
    ("vop3p", 128, lambda op: [0xD3800000 | (op << 16) | 0x8000, 0x100 | (0x102 << 9) | (0x100 << 18)]),
    ("vop3p", 128, lambda op: [0xD3800000 | (op << 16), 0x100 | (0x102 << 9) | (0x104 << 18) | 0]),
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
    if (w >> 23) == 0x1A7:
        return "vop3p"  # 0xD3800000..0xD3FFFFFF
    if w >> 26 == 0x34:
        return "vop3"  # 0xD0000000..0xD37FFFFF
    if w >> 31 == 0:
        return "vop2"
    return None


def disassemble(blobs):
    src = "".join(" ".join("0x%02x" % b for w in ws for b in w.to_bytes(4, "little")) + "\n"
                  for ws in blobs)
    p = subprocess.run([gfx9_mc.llvm_mc(), "-triple=amdgcn-amd-amdhsa", "-mcpu=" + gfx9_mc.MCPU,
                        "--disassemble", "-show-encoding"],
                       input=src, capture_output=True, text=True, check=False)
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
        blobs = [probe(op) for op in range(count)]
        # Batch disassemble for speed!
        decoded_map = {}
        for text, ws in disassemble(blobs):
            if ws:
                decoded_map.setdefault(tuple(ws), text)
        for op, want in enumerate(blobs):
            text = decoded_map.get(tuple(want))
            if not text:
                continue
            if family_of(want[0]) != family:
                continue
            text = re.sub(r"/\*.*?\*/", "", text).strip()
            mn = text.split()[0]
            key = (family, mn)
            if key in seen:
                continue
            seen.add(key)
            rows.append((family, mn, opcode(family, want[0]), text, want))
    return rows


def main():
    for family, mnem, op, text, ws in sweep():
        print("%s\t%s\t%d\t%s\t%s" % (family, mnem, op, text, " ".join("%08x" % w for w in ws)))


if __name__ == "__main__":
    main()
