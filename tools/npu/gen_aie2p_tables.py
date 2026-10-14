#!/usr/bin/env python3
"""Generate src/aie2p_tables.h from LLVM-AIE's AIE2P TableGen records.

This is a maintainer tool. The generated header is committed, so building the
NPU assembler needs neither LLVM-AIE nor llvm-tblgen.

Usage:
  gen_aie2p_tables.py --json aie2p.json \
      --emitter-inc AIE2PMCCodeEmitterGen.inc -o src/aie2p_tables.h
"""
import argparse
import json
import re
import sys


def bits_value(bits):
    value = 0
    for i, b in enumerate(bits or []):
        if b == 1:
            value |= 1 << i
        elif b not in (0, None):
            raise ValueError("unexpected encoding bit %r" % (b,))
    return value


def args(dag):
    return [(a[0]["def"], a[1]) for a in dag["args"]]


def c_string(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\t", "\\t").replace("\n", "\\n").replace("\r", "\\r") + '"'


def parse_encoders(path):
    """Return encoder -> [(register class or register, shift, tag)]."""
    text = open(path).read()
    encoders = {}
    pattern = re.compile(r"void AIE2PMCCodeEmitter::(get\w+OpValue)\(.*?\n}\n", re.S)
    for m in pattern.finditer(text):
        rules = []
        body = m.group(0)
        branch = re.compile(
            r"(?:RegisterClasses\[AIE2P::(\w+)RegClassID\]\.contains\(Reg\)|Reg == AIE2P::(\w+))\)\s*{\s*"
            r"Result = (?:\(Encoding << (\d+)\) \| )?0b([01]+);")
        for b in branch.finditer(body):
            rules.append((b.group(1) or "", b.group(2) or "",
                          int(b.group(3) or -1), int(b.group(4), 2)))
        if not rules:
            raise ValueError("no rules parsed for " + m.group(1))
        encoders[m.group(1)] = rules
    return encoders


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", required=True)
    ap.add_argument("--emitter-inc", required=True)
    ap.add_argument("-o", "--output", required=True)
    opt = ap.parse_args()
    J = json.load(open(opt.json))
    io = J["!instanceof"]
    encoders = parse_encoders(opt.emitter_inc)

    slots = sorted(io["InstSlot"])
    real_slots = [s for s in slots if not J[s]["isDefaultSlot"]]
    slot_index = {s: i for i, s in enumerate(real_slots)}
    slot_names = [J[s]["SlotName"].lower() for s in real_slots]

    insts = sorted(n for n in io["Instruction"]
                   if J[n].get("Namespace") == "AIE2P" and J[n].get("Slot")
                   and J[n]["Slot"]["def"] in slot_index
                   and not J[n]["isPseudo"] and not J[n]["isCodeGenOnly"]
                   and not J[n].get("isAsmParserOnly")
                   and isinstance(J[n].get("Inst"), list))

    # Registers and the classes that contain them.
    regs = sorted((r for r in io["Register"] if J[r].get("Namespace") == "AIE2P"),
                  key=lambda r: J[r]["AsmName"] or r)
    reg_index = {r: i for i, r in enumerate(regs)}
    classes = sorted(n for n in io["RegisterClass"] if J[n].get("Namespace") == "AIE2P")

    def members(cls, seen=None):
        seen = seen or set()
        if cls in seen:
            return []
        seen.add(cls)
        out = []
        dag = J[cls]["MemberList"]
        if dag["operator"]["def"] != "add":
            raise ValueError("unsupported register-class operator in " + cls)
        for a in dag["args"]:
            name = a[0]["def"]
            if name in reg_index:
                out.append(name)
            elif name in J and "MemberList" in J[name]:
                out += members(name, seen)
            else:
                raise ValueError("unknown member %s in %s" % (name, cls))
        return out

    class_members = {c: sorted(set(members(c)), key=reg_index.get) for c in classes}

    # Pipeline timing from the AIE2P itineraries (AIE2PSchedule.td): the
    # cycle, counted from issue, at which each operand is read or written,
    # and its forwarding path. LLVM-AIE's scheduler requires a consumer to
    # issue at least def_cycle - use_cycle + 1 cycles after its producer,
    # one cycle fewer when both name the same bypass. Operand cycles follow
    # MachineInstr order: explicit defs, explicit uses, implicit defs,
    # implicit uses.
    itin = {J[k]["TheClass"]["def"]: J[k] for k in io["InstrItinData"]}
    bypass_id = {b["def"]: i + 1 for i, b in enumerate(J["AIE2PItineraries"]["BP"])}

    def timing(n):
        it = itin.get(J[n]["Itinerary"]["def"])
        if not it:
            return [], []
        return it["OperandCycles"], [bypass_id.get(b["def"], 0) for b in it["Bypasses"]]

    # Register units: the leaf registers a register overlaps (dm0 covers
    # bmll0..bmhh0, x0 covers wl0 and wh0), so a write to one is seen by a
    # read of another.
    def leaves(r):
        subs = J[r].get("SubRegs") or []
        if not subs:
            return [r]
        out = []
        for x in subs:
            out += leaves(x["def"])
        return out

    operand_types = {}
    used_classes = set()

    def operand_type(name):
        if name in operand_types:
            return operand_types[name]
        rec = J[name]
        sc = rec["!superclasses"]
        if "RegisterClass" in sc:
            info = ("reg", name, None, None)
            used_classes.add(name)
        elif "RegisterOperand" in sc:
            cls = rec["RegClass"]["def"]
            method = rec.get("EncoderMethod") or ""
            used_classes.add(cls)
            if method:
                for rc, _, _, _ in encoders[method]:
                    if rc:
                        used_classes.add(rc)
            info = ("regop", cls, method, None)
        elif "Operand" in sc:
            method = rec.get("EncoderMethod") or ""
            m = re.match(r"getSImmOpValueXStep<(\d+), (\d+), /\*offset=\*/(-?\d+), (\d+), (\d+)>", method)
            # printImmOffset (the load/store offsets) prints a decimal number
            # where printOperand prints hex; keep that so listings match.
            decimal = (rec.get("PrintMethod") or "").startswith("printImmOffset")
            if m:
                info = ("imm", None, None, tuple(int(x) for x in m.groups()) + (int(decimal),))
            else:
                # A plain Operand with no EncoderMethod is llvm-mc's generic
                # Imm: the assembler range-checks it against the width of its
                # encoding fields (signed or unsigned), so it carries no
                # immxstep parameters. Its DecoderMethod still says how
                # llvm-objdump reads it back: decodeSImmOperand<N> prints a
                # signed value, anything else (decodeUImmOperand<N>, program
                # addresses) an unsigned one.
                if method:
                    raise ValueError("unsupported encoder %s for %s" % (method, name))
                signed = (rec.get("DecoderMethod") or "").startswith("decodeSImmOperand<")
                info = ("imm", None, None, (0, 1, 0, 0, 0 if signed else 1, int(decimal)))
        else:
            raise ValueError("unsupported operand type " + name)
        operand_types[name] = info
        return info

    rows = []
    for n in insts:
        r = J[n]
        operands = args(r["OutOperandList"]) + args(r["InOperandList"])
        field_bits = {}
        fixed = 0
        for pos, b in enumerate(r["Inst"]):
            if isinstance(b, int):
                fixed |= b << pos
            elif isinstance(b, dict) and b.get("kind") == "varbit":
                field_bits.setdefault(b["var"], []).append((b["index"], pos))
            elif b is None:
                raise ValueError("unset bit %d in %s" % (pos, n))
            else:
                raise ValueError("unexpected bit %r in %s" % (b, n))
        ties = {}
        for c in filter(None, (x.strip() for x in r["Constraints"].split(","))):
            m = re.fullmatch(r"\$(\w+)\s*=\s*\$(\w+)", c)
            if not m:
                raise ValueError("unsupported constraint %r in %s" % (c, n))
            ties[m.group(1)] = m.group(2)
        ops = []
        for typ, name in operands:
            kind, cls, method, imm = operand_type(typ)
            ranges = []
            for src, dst in sorted(field_bits.get(name, [])):
                if ranges and ranges[-1][0] + ranges[-1][2] == src and ranges[-1][1] + ranges[-1][2] == dst:
                    ranges[-1][2] += 1
                else:
                    ranges.append([src, dst, 1])
            ops.append((name, typ, kind, cls, method, imm, ranges, ties.get(name, "")))
        cycles, bypasses = timing(n)
        implicit = [(x["def"], 1) for x in r.get("Defs", [])] + [(x["def"], 0) for x in r.get("Uses", [])]
        if cycles and len(cycles) != len(operands) + len(implicit):
            raise ValueError("itinerary of %s has %d operand cycles for %d operands"
                             % (n, len(cycles), len(operands) + len(implicit)))
        flags = (1 if r["hasDelaySlot"] else 0)
        rows.append((n, r["AsmString"], slot_index[r["Slot"]["def"]], r["Size"], len(r["Inst"]), fixed, ops,
                     len(args(r["OutOperandList"])), cycles, bypasses, implicit, flags))

    formats = []
    for n in io["AIE2PCompositeInst"]:
        r = J[n]
        bits = r["Inst"]
        fixed = 0
        fields = {}
        for pos, b in enumerate(bits):
            if isinstance(b, int):
                fixed |= b << pos
            elif isinstance(b, dict):
                fields.setdefault(b["var"], []).append((b["index"], pos))
            else:
                raise ValueError("unexpected bit %r in composite %s" % (b, n))
        slot_fields = []
        mask = 0
        for typ, name in args(r["InOperandList"]):
            s = slot_index[typ]
            mask |= 1 << s
            ranges = []
            for src, dst in sorted(fields.get(name, [])):
                if ranges and ranges[-1][0] + ranges[-1][2] == src and ranges[-1][1] + ranges[-1][2] == dst:
                    ranges[-1][2] += 1
                else:
                    ranges.append([src, dst, 1])
            if len(ranges) != 1:
                raise ValueError("slot %s in %s is not contiguous" % (name, n))
            slot_fields.append((s, ranges[0][1], ranges[0][2]))
        formats.append((r["Size"], mask, n, fixed, slot_fields))
    formats.sort(key=lambda x: (x[0], x[1]))

    out = []
    w = out.append
    w("/* SPDX-License-Identifier: MIT */")
    w("/* Generated by tools/npu/gen_aie2p_tables.py from LLVM-AIE AIE2P TableGen")
    w(" * records. Do not edit. */")
    w("#ifndef AMDOSS_AIE2P_TABLES_H")
    w("#define AMDOSS_AIE2P_TABLES_H")
    w("#include <stdint.h>")
    w("enum { AIE2P_SLOT_COUNT = %d, AIE2P_REG_COUNT = %d };" % (len(slot_names), len(regs)))
    w("static const char *const aie2p_slot_names[] = {%s};" % ", ".join(c_string(s) for s in slot_names))
    w("struct aie2p_reg { const char *name; uint16_t encoding; };")
    w("static const struct aie2p_reg aie2p_regs[] = {")
    for r in regs:
        w("  {%s, %d}," % (c_string(J[r]["AsmName"] or r), bits_value(J[r]["HWEncoding"])))
    w("};")
    class_list = sorted(used_classes)
    class_id = {c: i for i, c in enumerate(class_list)}
    w("static const uint16_t aie2p_class_regs[] = {")
    starts = []
    pos = 0
    for c in class_list:
        if not class_members[c]:
            raise ValueError("register class %s has no AIE2P registers" % c)
        starts.append((pos, len(class_members[c])))
        w("  " + ", ".join(str(reg_index[x]) for x in class_members[c]) + ",")
        pos += len(class_members[c])
    w("};")
    w("struct aie2p_class { const char *name; uint16_t first, count; };")
    w("static const struct aie2p_class aie2p_classes[] = {")
    for c, (a, b) in zip(class_list, starts):
        w("  {%s, %d, %d}," % (c_string(c), a, b))
    w("};")
    units = sorted({u for r in regs for u in leaves(r)}, key=reg_index.get)
    unit_index = {u: i for i, u in enumerate(units)}
    w("enum { AIE2P_UNIT_COUNT = %d };" % len(units))
    w("/* Register units each register overlaps, AIE2P_REG_COUNT lists. */")
    w("struct aie2p_reg_units { uint16_t first; uint8_t count; };")
    unit_list = []
    unit_rows = []
    for r in regs:
        u = sorted({unit_index[x] for x in leaves(r)})
        unit_rows.append((len(unit_list), len(u)))
        unit_list += u
    w("static const uint16_t aie2p_unit_list[] = {")
    for i in range(0, len(unit_list), 16):
        w("  " + ", ".join(str(x) for x in unit_list[i:i + 16]) + ",")
    w("};")
    w("static const struct aie2p_reg_units aie2p_reg_units[] = {")
    for a, b in unit_rows:
        w("  {%d, %d}," % (a, b))
    w("};")
    rules = []
    encoder_start = {}
    for method in sorted(encoders):
        encoder_start[method] = (len(rules), len(encoders[method]))
        for rc, reg, shift, tag in encoders[method]:
            if not rc and not reg:
                raise ValueError("encoder %s has a rule with no class or register" % method)
            if (rc and rc not in class_id) or (reg and reg not in reg_index):
                raise ValueError("encoder %s names unknown class/register %s" % (method, rc or reg))
            rules.append((class_id[rc] if rc else 0xffff, reg_index[reg] if reg else 0xffff, shift, tag))
    w("struct aie2p_encode_rule { uint16_t cls, reg; int8_t shift; uint16_t tag; };")
    w("static const struct aie2p_encode_rule aie2p_encode_rules[] = {")
    for x in rules:
        w("  {%d, %d, %d, 0x%x}," % x)
    w("};")
    w("enum aie2p_operand_kind { AIE2P_OP_REG, AIE2P_OP_IMM };")
    w("struct aie2p_field { uint8_t from, to, width; };")
    w("struct aie2p_operand { const char *name; uint8_t kind; uint16_t cls; uint16_t rule, rules;")
    w("  uint8_t imm_bits, imm_negative, imm_unsigned, imm_decimal; uint16_t imm_step; int16_t imm_offset;")
    w("  int8_t tied; uint16_t first_field; uint8_t fields; uint8_t def, cycle, bypass; };")
    fields = []
    operand_rows = []
    inst_rows = []
    implicit_rows = []
    for n, asm, slot, size, width, fixed, ops, outs, cycles, bypasses, implicit, flags in rows:
        first_op = len(operand_rows)
        names = [o[0] for o in ops]
        for i, (name, typ, kind, cls, method, imm, ranges, tie) in enumerate(ops):
            ff = len(fields)
            fields.extend(ranges)
            timing_row = (int(i < outs), cycles[i] if i < len(cycles) else 0,
                          bypasses[i] if i < len(bypasses) else 0)
            if kind == "imm":
                bits, step, offset, neg, uns, dec = imm
                operand_rows.append((name, 1, 0xffff, 0, 0, bits, neg, uns, dec, step, offset,
                                     names.index(tie) if tie else -1, ff, len(ranges)) + timing_row)
            else:
                rule, nrules = encoder_start.get(method, (0, 0))
                operand_rows.append((name, 0, class_id[cls], rule, nrules, 0, 0, 0, 0, 1, 0,
                                     names.index(tie) if tie else -1, ff, len(ranges)) + timing_row)
        first_imp = len(implicit_rows)
        for j, (reg, is_def) in enumerate(implicit):
            k = len(ops) + j
            implicit_rows.append((reg_index[reg], is_def, cycles[k] if k < len(cycles) else 0,
                                  bypasses[k] if k < len(bypasses) else 0))
        inst_rows.append((n, asm, slot, size, width, fixed, first_op, len(ops), first_imp,
                          len(implicit), int(bool(cycles)), flags))
    w("static const struct aie2p_field aie2p_fields[] = {")
    for f in fields:
        w("  {%d, %d, %d}," % tuple(f))
    w("};")
    w("static const struct aie2p_operand aie2p_operands[] = {")
    for x in operand_rows:
        w("  {%s, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d}," % ((c_string(x[0]),) + x[1:]))
    w("};")
    w("/* Registers an instruction reads or writes without naming them. */")
    w("struct aie2p_implicit { uint16_t reg; uint8_t def, cycle, bypass; };")
    w("static const struct aie2p_implicit aie2p_implicits[] = {")
    for x in implicit_rows:
        w("  {%d, %d, %d, %d}," % x)
    w("};")
    w("enum { AIE2P_DELAY_SLOT = 1 };")
    w("struct aie2p_inst { const char *name, *asm_string; uint8_t slot, size, width;")
    w("  uint64_t fixed; uint16_t first_operand; uint8_t operands;")
    w("  uint16_t first_implicit; uint8_t implicits, timed, flags; };")
    w("static const struct aie2p_inst aie2p_insts[] = {")
    for n, asm, slot, size, width, fixed, first, count, fi, ni, timed, flags in inst_rows:
        w("  {%s, %s, %d, %d, %d, UINT64_C(0x%x), %d, %d, %d, %d, %d, %d}," % (
            c_string(n), c_string(asm), slot, size, width, fixed, first, count, fi, ni, timed, flags))
    w("};")
    w("struct aie2p_slot_field { uint8_t slot, offset, width; };")
    w("struct aie2p_format { const char *name; uint8_t size; uint16_t mask; uint64_t fixed_lo, fixed_hi;")
    w("  uint8_t slots; struct aie2p_slot_field field[8]; };")
    w("static const struct aie2p_format aie2p_formats[] = {")
    for size, mask, n, fixed, sf in formats:
        if fixed >> 128:
            # fixed_lo/fixed_hi hold the 128-bit bundle; nothing is wider.
            raise ValueError("format %s has fixed bits above 128" % n)
        fs = ", ".join("{%d, %d, %d}" % x for x in sf)
        w("  {%s, %d, 0x%x, UINT64_C(0x%x), UINT64_C(0x%x), %d, {%s}}," % (
            c_string(n), size, mask, fixed & ((1 << 64) - 1), fixed >> 64, len(sf), fs))
    w("};")
    w("#endif")
    open(opt.output, "w").write("\n".join(out) + "\n")
    print("%d instructions, %d formats, %d registers" % (len(rows), len(formats), len(regs)), file=sys.stderr)


if __name__ == "__main__":
    main()
