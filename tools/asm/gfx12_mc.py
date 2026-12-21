#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Shared llvm-mc helpers for regenerating the in-repo GFX12 (RDNA4) assembler data.

Developer tool only: src/asm_gfx12.c and its tests never invoke llvm-mc at build or runtime.
Set KILN_LLVM_MC to choose the llvm-mc binary (e.g. ROCm LLVM 20+/22+).
"""
import os
import re
import shutil
import subprocess

MCPU = "gfx1201"


def llvm_mc():
    path = os.environ.get("KILN_LLVM_MC")
    if path:
        return path
    for cand in (
        "/opt/rocm/llvm/bin/llvm-mc",
        "/opt/venv/lib/python3.12/site-packages/_rocm_sdk_core/lib/llvm/bin/llvm-mc",
    ):
        if os.path.exists(cand):
            return cand
    for name in ("llvm-mc-22", "llvm-mc-21", "llvm-mc-20", "llvm-mc-19", "llvm-mc-18", "llvm-mc"):
        found = shutil.which(name)
        if found:
            return found
    raise SystemExit("llvm-mc not found; set KILN_LLVM_MC")


def _words(text):
    by = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", text)]
    return [int.from_bytes(bytes(by[i:i + 4]), "little") for i in range(0, len(by), 4)]


def enc(asm):
    p = subprocess.run([llvm_mc(), "-triple=amdgcn-amd-amdhsa", "-mcpu=" + MCPU,
                        "-show-encoding"], input="\t" + asm + "\n",
                       capture_output=True, text=True, check=False)
    m = re.search(r";\s*encoding:\s*\[([^\]]*)\]", p.stdout)
    if not m:
        raise RuntimeError("no encoding for %r: %s" % (asm, p.stderr.strip()))
    return _words(m.group(1))


def enc_many(lines):
    p = subprocess.run([llvm_mc(), "-triple=amdgcn-amd-amdhsa", "-mcpu=" + MCPU,
                        "-show-encoding"],
                       input="".join("\t" + x + "\n" for x in lines),
                       capture_output=True, text=True, check=False)
    encs = re.findall(r";\s*encoding:\s*\[([^\]]*)\]", p.stdout)
    if len(encs) != len(lines):
        raise RuntimeError("llvm-mc encoded %d of %d lines: %s"
                           % (len(encs), len(lines), p.stderr.strip()[:400]))
    return [_words(e) for e in encs]


def enc_batch(lines):
    lines = list(dict.fromkeys(lines))
    if not lines:
        return {}
    p = subprocess.run([llvm_mc(), "-triple=amdgcn-amd-amdhsa", "-mcpu=" + MCPU,
                        "-show-encoding"],
                       input="".join("\t" + x + "\n" for x in lines),
                       capture_output=True, text=True, check=False)
    bad = {int(m.group(1)) for m in re.finditer(r"<stdin>:(\d+):\d+: error", p.stderr)}
    warned = {int(m.group(1)) for m in re.finditer(r"<stdin>:(\d+):\d+: warning", p.stderr)}
    encs = re.findall(r";\s*encoding:\s*\[([^\]]*)\]", p.stdout)
    if len(encs) != len(lines) - len(bad):
        raise RuntimeError("llvm-mc encoded %d of %d accepted lines"
                           % (len(encs), len(lines) - len(bad)))
    accepted = [i for i in range(1, len(lines) + 1) if i not in bad]
    # Intentionally exclude lines that trigger llvm-mc warnings (e.g. deprecated or
    # operand-coerced aliases) so generated tables contain only clean canonical encodings.
    return {lines[i - 1]: _words(e) for i, e in zip(accepted, encs) if i not in warned}
