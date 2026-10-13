#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Convert clang's gfx11 assembly output into the amdoss kernel source format.

Used once to seed tests/kernels/*.amdoss.s from the OpenCL kernels; the
converted files are then maintained by hand like any other source.
    convert_clang_s.py kernel.s > kernel.amdoss.s
"""
import re
import sys


def main():
    text = open(sys.argv[1]).read()
    meta = text.split(".amdgpu_metadata", 1)[1].split(".end_amdgpu_metadata")[0]
    kernels = {}
    cur = None
    arg = None
    for line in meta.splitlines():
        m = re.match(r"\s+- \.args:", line)
        s = line.strip()
        if s.startswith("- .args:"):
            cur = {"args": []}
            arg = None
            continue
        if cur is None:
            continue
        if s.startswith("- .address_space:") or s.startswith("- .offset:") or s.startswith("- .size:"):
            arg = {}
            cur["args"].append(arg)
            s = s[2:]
        mm = re.match(r"\.(\w+):\s*(.*)", s)
        if not mm:
            continue
        k, v = mm.group(1), mm.group(2).strip("'")
        if k in ("address_space", "is_const", "offset", "size", "type_name", "value_kind") and arg is not None \
                and k not in ("name", "symbol"):
            if k in ("offset", "size") or k in ("address_space", "is_const", "value_kind", "type_name"):
                arg[k] = v
            continue
        if k == "name":
            cur["name"] = v
            kernels[v] = cur
            arg = None
        elif k in ("vgpr_count", "sgpr_count", "max_flat_workgroup_size", "kernarg_segment_size",
                   "group_segment_fixed_size", "private_segment_fixed_size"):
            cur[k] = int(v)
            arg = None

    descs = {}
    for m in re.finditer(r"\.amdhsa_kernel (\w+)(.*?)\.end_amdhsa_kernel", text, re.S):
        d = {}
        for dm in re.finditer(r"\.amdhsa_(\w+) (\d+)", m.group(2)):
            d[dm.group(1)] = int(dm.group(2))
        descs[m.group(1)] = d

    print("; Converted from clang output by tools/asm/convert_clang_s.py.")
    print(".target gfx1151")
    for name, kern in kernels.items():
        if name not in descs:
            raise SystemExit("%s: no .amdhsa_kernel block" % name)
        d = descs[name]
        found = re.search(r"^%s:.*?\n(.*?)^\.Lfunc_end\d+:" % re.escape(name), text, re.S | re.M)
        if not found:
            raise SystemExit("%s: kernel body not found" % name)
        body = found.group(1)
        print()
        print(".kernel %s" % name)
        dims = [a for a, k in (("x", "x"), ("y", "y"), ("z", "z")) if d.get("system_sgpr_workgroup_id_" + k)]
        if dims:
            print("  .workgroup_id %s" % " ".join(dims))
        if d.get("system_vgpr_workitem_id"):
            print("  .workitem_id_dims %d" % d["system_vgpr_workitem_id"])
        if not d.get("wavefront_size32", 1):
            print("  .wave64")
        for key, directive in (("user_sgpr_dispatch_ptr", ".dispatch_ptr"),
                               ("user_sgpr_queue_ptr", ".queue_ptr"),
                               ("user_sgpr_dispatch_id", ".dispatch_id")):
            if d.get(key):
                print("  " + directive)
        print("  .vgprs %d" % d["next_free_vgpr"])
        # .sgprs is the kernel's total SGPR count, the number the metadata
        # note calls .sgpr_count; the descriptor's SGPR block field is
        # ceil(.sgprs / 8) - 1. next_free_sgpr is only the non-user part.
        print("  .sgprs %d" % kern["sgpr_count"])
        if d.get("group_segment_fixed_size"):
            print("  .lds %d" % d["group_segment_fixed_size"])
        if d.get("private_segment_fixed_size"):
            print("  .scratch %d" % d["private_segment_fixed_size"])
        print("  .kernarg_size %d" % d["kernarg_size"])
        print("  .max_workgroup_size %d" % kern.get("max_flat_workgroup_size", 1024))
        for a in kern["args"]:
            vk = a["value_kind"]
            kind = {"global_buffer": "global_buffer", "by_value": "by_value",
                    "dynamic_shared_pointer": "local_buffer"}.get(vk, "by_value")
            const = " const" if a.get("is_const") == "true" else ""
            print("  .arg %s %s %s%s" % (kind, a["offset"], a["size"], const))
        print()
        for raw in body.splitlines():
            s = raw.split(";")[0].strip()
            # clang emits the kernel descriptor (.section .rodata ...) before
            # .Lfunc_end; the code ends at the first non-label directive.
            if s.startswith(".") and not s.endswith(":"):
                break
            if s:
                print("  " + s if not s.endswith(":") else s)
        print(".end_kernel")


if __name__ == "__main__":
    main()
