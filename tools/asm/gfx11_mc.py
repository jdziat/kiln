#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Shared llvm-mc helpers for regenerating the in-repo GFX11 assembler data.

These scripts are developer tools only: the assembler in src/asm.c and its
tests never invoke llvm-mc. They regenerate src/asm_tables.h and the test
corpora from an LLVM install so the encodings stay checkable against an
independent reference. Set AMDOSS_LLVM_MC to choose the binary.
"""
import os
import re
import shutil
import subprocess

MCPU = "gfx1151"


def llvm_mc():
    path = os.environ.get("AMDOSS_LLVM_MC")
    if path:
        return path
    for name in ("llvm-mc-18", "llvm-mc-17", "llvm-mc"):
        found = shutil.which(name)
        if found:
            return found
    for ver in ("18", "17"):
        cand = "/usr/lib/llvm-%s/bin/llvm-mc" % ver
        if os.path.exists(cand):
            return cand
    raise SystemExit("llvm-mc not found; set AMDOSS_LLVM_MC")


def _words(text):
    by = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", text)]
    return [int.from_bytes(bytes(by[i:i + 4]), "little") for i in range(0, len(by), 4)]


def enc(asm):
    """Encode one instruction; returns its 32-bit words."""
    p = subprocess.run([llvm_mc(), "-triple=amdgcn-amd-amdhsa", "-mcpu=" + MCPU,
                        "-show-encoding"], input="\t" + asm + "\n",
                       capture_output=True, text=True)
    m = re.search(r";\s*encoding:\s*\[([^\]]*)\]", p.stdout)
    if not m:
        raise RuntimeError("no encoding for %r: %s" % (asm, p.stderr.strip()))
    return _words(m.group(1))


def enc_many(lines):
    """Encode many instructions in one llvm-mc run, in order."""
    p = subprocess.run([llvm_mc(), "-triple=amdgcn-amd-amdhsa", "-mcpu=" + MCPU,
                        "-show-encoding"],
                       input="".join("\t" + x + "\n" for x in lines),
                       capture_output=True, text=True)
    encs = re.findall(r";\s*encoding:\s*\[([^\]]*)\]", p.stdout)
    if len(encs) != len(lines):
        raise RuntimeError("llvm-mc encoded %d of %d lines: %s"
                           % (len(encs), len(lines), p.stderr.strip()[:400]))
    return [_words(e) for e in encs]


def enc_batch(lines):
    """Encode many instructions in one llvm-mc run.

    Returns a dict from instruction text to its words; instructions llvm-mc
    rejects are absent. llvm-mc keeps going after an error and reports the
    offending line number, so the surviving encodings can be matched back to
    their source lines without one process per instruction."""
    lines = list(dict.fromkeys(lines))
    p = subprocess.run([llvm_mc(), "-triple=amdgcn-amd-amdhsa", "-mcpu=" + MCPU,
                        "-show-encoding"],
                       input="".join("\t" + x + "\n" for x in lines),
                       capture_output=True, text=True)
    bad = {int(m.group(1)) for m in re.finditer(r"<stdin>:(\d+):\d+: error", p.stderr)}
    # A warning means llvm-mc changed or reinterpreted the probe; its
    # encoding would not describe the text we record, so refuse it.
    warned = re.search(r"<stdin>:\d+:\d+: warning.*", p.stderr)
    if warned:
        raise RuntimeError("llvm-mc warned: %s" % warned.group(0))
    encs = re.findall(r";\s*encoding:\s*\[([^\]]*)\]", p.stdout)
    good = [x for i, x in enumerate(lines, 1) if i not in bad]
    if len(encs) != len(good):
        raise RuntimeError("llvm-mc encoded %d of %d accepted lines" % (len(encs), len(good)))
    return {x: _words(e) for x, e in zip(good, encs)}
