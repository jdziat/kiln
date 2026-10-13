#!/usr/bin/env python3
"""Build one assembly sample for every AIE2P instruction form and encode it
with LLVM-AIE. Output is tests/aie2p_corpus.tsv: hex bytes, tab, bundle."""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile


def args(d):
    return [(a[0]["def"], a[1]) for a in d["args"]]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", required=True)
    ap.add_argument("--llvm-aie-bin", required=True)
    ap.add_argument("-o", "--output", required=True)
    opt = ap.parse_args()
    J = json.load(open(opt.json))
    io = J["!instanceof"]
    regs = {r: J[r]["AsmName"] for r in io["Register"] if J[r].get("Namespace") == "AIE2P"}

    def members(c, seen=()):
        if c in seen:
            raise SystemExit("register class %s contains itself" % c)
        out = []
        for a in J[c]["MemberList"]["args"]:
            n = a[0]["def"]
            out += [regs[n]] if n in regs else members(n, seen + (c,))
        return out

    def last_member(c):
        m = members(c)
        if not m:
            raise SystemExit("register class %s has no AIE2P registers" % c)
        return m[-1]

    insts = sorted(n for n in io["Instruction"]
                   if J[n].get("Namespace") == "AIE2P" and J[n].get("Slot")
                   and J[n]["Slot"]["def"] != "default_slot" and not J[n]["isPseudo"]
                   and not J[n]["isCodeGenOnly"] and not J[n].get("isAsmParserOnly")
                   and isinstance(J[n].get("Inst"), list))
    lines = []
    for n in insts:
        r = J[n]
        types = dict((name, typ) for typ, name in args(r["OutOperandList"]) + args(r["InOperandList"]))
        text = r["AsmString"]

        def operand(m):
            name = m.group(1) or m.group(2)
            typ = types[name]
            rec = J[typ]
            sc = rec["!superclasses"]
            if "RegisterOperand" in sc:
                return last_member(rec["RegClass"]["def"])
            if "RegisterClass" in sc:
                return last_member(typ)
            method = rec.get("EncoderMethod") or ""
            # getSImmOpValueXStep<bits, step, /*offset=*/o, isNegative, isUnsigned>
            step = re.search(r"XStep<\d+, (\d+), /\*offset=\*/-?\d+, (\d+)", method)
            if not step:
                raise SystemExit("no XStep encoder for %s in %s" % (name, n))
            if step.group(2) == "1":
                return "-" + step.group(1)
            return step.group(1)
        text = re.sub(r"\$\{(\w+)\}|\$(\w+)", operand, text)
        lines.append((n, re.sub(r"\s+", " ", text.replace("\t", " ")).strip()))
    # Encode one sample per source so a form LLVM-AIE's parser rejects (some
    # TableGen strings are emitter-only spellings) is dropped individually.
    lines = encode_all(opt.llvm_aie_bin, lines)
    # Forms LLVM-AIE's parser rejects are dropped; report how many so a
    # systematic bad sample (wrong register pick, say) is visible.
    print("%d samples encoded" % len(lines), file=sys.stderr)
    with open(opt.output, "w") as f:
        for h, x in lines:
            f.write(h + "\t" + x + "\n")


def encode_all(bin_dir, lines):
    good = []
    with tempfile.TemporaryDirectory() as tmp:
        src = os.path.join(tmp, "x.s")
        obj = os.path.join(tmp, "x.o")
        for name, x in lines:
            open(src, "w").write(".text\n\t" + x + "\n")
            p = subprocess.run([os.path.join(bin_dir, "clang"), "--target=aie2p", "-c", src, "-o", obj],
                               capture_output=True, text=True)
            if p.returncode:
                continue
            dump = subprocess.run([os.path.join(bin_dir, "llvm-objdump"), "-d", obj],
                                  capture_output=True, text=True, check=True).stdout
            got = [m.group(1).replace(" ", "") for m in
                   (re.match(r"\s*[0-9a-f]+:\s+((?:[0-9a-f]{2} )+)", l) for l in dump.splitlines()) if m]
            # The object writer may add an alignment NOP bundle after it.
            if got:
                good.append((got[0], x))
    return good


if __name__ == "__main__":
    main()
