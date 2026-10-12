#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run an MLIR-AIE design with caller-supplied A/B and dump C.

Uses the same shared-virtual-addressing convention as examples/npu_compute.py:
SHMEM buffer CPU mappings are the device addresses patched into the stream.
"""
import argparse
import ctypes as C
import os
from pathlib import Path

import numpy as np


def bf16_floor(x):
    """Round float32 to bf16 toward negative infinity, as float32 values."""
    u = np.ascontiguousarray(x, dtype=np.float32).view(np.uint32)
    high = u >> 16
    step_down = (x < 0) & ((u & 0xFFFF) != 0)
    return ((high + step_down.astype(np.uint32)) << 16).view(np.float32)


def tiled_bf16_reference(a, b, ktile):
    """A @ B with a bf16 partial sum stored after each K tile."""
    acc = np.zeros((a.shape[0], b.shape[1]), np.float32)
    for start in range(0, a.shape[1], ktile):
        acc = bf16_floor(acc + a[:, start:start + ktile] @ b[start:start + ktile])
    return acc


def main():
    p = argparse.ArgumentParser()
    p.add_argument("library")
    p.add_argument("pdi")
    p.add_argument("instructions")
    p.add_argument("--rows", type=int, required=True)
    p.add_argument("--inner", type=int, required=True)
    p.add_argument("--cols", type=int, required=True)
    p.add_argument("--columns", type=int, default=8)
    p.add_argument("--dump", required=True)
    p.add_argument("--repeat", type=int, default=1)
    p.add_argument("--mode", default="random",
                   choices=["random", "zeros", "ones", "impulse", "rowcol",
                            "colrow", "ktile", "bident", "pos", "smallint"])
    p.add_argument("--ktile", type=int, default=0,
                   help="which k tile to fill in rowcol mode")
    p.add_argument("--b-layout", default="kn", choices=["kn", "nk"])
    p.add_argument("--dtype", default="bf16", choices=["bf16", "i8", "i16"],
                   help="input element type; i8 and i16 designs write int32 C")
    p.add_argument("--check", action="store_true",
                   help="compare C against the numpy A@B reference and exit "
                        "nonzero if any element is outside the mlir-aie bf16 "
                        "tolerance (0.5 absolute, 0.05 relative)")
    p.add_argument("--scale-tol", type=float, default=0.0,
                   help="with --check on bf16, also accept an element whose "
                        "error is within this fraction of sum_k |A[i,k]*B[k,j]|, "
                        "the dot-product error bound; bf16 partial sums stored "
                        "between K tiles need about 2**-7")
    p.add_argument("--exact-ktile", type=int, default=0,
                   help="with --check on bf16, require C to equal, bit for "
                        "bit, a reference that accumulates K in tiles of this "
                        "size and stores the partial sum to bf16 rounding "
                        "toward negative infinity after each tile, which is "
                        "what an AIE2P bf16 kernel with a bf16 C tile does")
    p.add_argument("--impulse", default="0,0,0,0",
                   help="i,j,p,q: A[i,p]=1 and B[p,q]=1 in impulse mode")
    args = p.parse_args()

    lib = C.CDLL(str(Path(args.library).resolve()))
    ptr, u32, u64, size = C.c_void_p, C.c_uint32, C.c_uint64, C.c_size_t

    def bind(name, types, result=C.c_int):
        fn = getattr(lib, "amdoss_npu_" + name)
        fn.argtypes, fn.restype = types, result
        return fn

    open_device = bind("open", [C.POINTER(ptr), C.c_char_p])
    close = bind("close", [ptr], None)
    create = bind("buffer_create", [ptr, size, C.c_int, C.POINTER(ptr)])
    mapping = bind("buffer_map", [ptr], ptr)
    address = bind("buffer_device_address", [ptr], u64)
    handle = bind("buffer_handle", [ptr], u32)
    sync = bind("buffer_sync", [ptr, C.c_int, size, size])
    context_create = bind("context_create", [ptr, u32, u32, C.POINTER(u32)])
    context_destroy = bind("context_destroy", [ptr, u32])
    configure = bind("context_configure", [ptr, u32, C.c_void_p, size])
    command = bind("command_build_npu", [ptr, ptr, u32, C.POINTER(u32), size])
    command_state = bind("command_state", [ptr, C.POINTER(u32)])
    submit = bind("submit", [ptr, u32, u32, C.POINTER(u32), size, C.POINTER(u64)])
    wait = bind("wait", [ptr, u32, u64, u32])
    resolve = bind("transaction_resolve_ddr_patches",
                   [C.POINTER(u32), C.POINTER(size), C.POINTER(u64), size, u64])

    class CU(C.Structure):
        _fields_ = [("pdi", ptr), ("function", u32)]

    def check(code, op):
        if code:
            raise OSError(-code, f"{op}: {os.strerror(-code)}")

    pdi_data = Path(args.pdi).read_bytes()
    instructions = Path(args.instructions).read_bytes()
    M, K, N = args.rows, args.inner, args.cols
    in_size = {"bf16": 2, "i8": 1, "i16": 2}[args.dtype]
    out_size = 2 if args.dtype == "bf16" else 4
    ab_bytes = M * K * in_size
    b_bytes = K * N * in_size
    c_bytes = M * N * out_size

    rng = np.random.default_rng(20261012)
    if args.mode == "zeros":
        a = np.zeros((M, K), dtype=np.float32)
        b = np.zeros((K, N), dtype=np.float32)
    elif args.mode == "ones":
        a = np.ones((M, K), dtype=np.float32)
        b = np.ones((K, N), dtype=np.float32)
    elif args.mode == "impulse":
        a = np.zeros((M, K), dtype=np.float32)
        b = np.zeros((K, N), dtype=np.float32)
        i, j, pp, q = (int(x) for x in args.impulse.split(","))
        a[i, pp] = 1.0
        b[j, q] = 1.0
    elif args.mode == "rowcol":
        # A[0,:] = 1, B[:,0] = 1 -> C[0,0] must be K
        a = np.zeros((M, K), dtype=np.float32)
        b = np.zeros((K, N), dtype=np.float32)
        a[0, :] = 1.0
        b[:, 0] = 1.0
    elif args.mode == "ktile":
        # Fill one 64-element k tile; C[0,0] must be 64.
        a = np.zeros((M, K), dtype=np.float32)
        b = np.zeros((K, N), dtype=np.float32)
        a[0, args.ktile * 64:(args.ktile + 1) * 64] = 1.0
        b[args.ktile * 64:(args.ktile + 1) * 64, 0] = 1.0
    elif args.mode == "bident":
        # B = identity, so a correct design must return C = A exactly.
        a = rng.integers(-4, 5, size=(M, K)).astype(np.float32)
        b = np.eye(K, N, dtype=np.float32)
    elif args.mode == "colrow":
        # A[:,0] = 1, B[0,:] = 1 -> C[:,0] must be K
        a = np.zeros((M, K), dtype=np.float32)
        b = np.zeros((K, N), dtype=np.float32)
        a[:, 0] = 1.0
        b[0, :] = 1.0
    elif args.mode == "smallint":
        # Same value distribution as the repo's npu_whole_array_bf16 test:
        # small integers that are exact in bf16, so a final bf16 rounding is
        # the only source of error.
        ai, aj = np.indices((M, K))
        a = (((ai * 31 + aj * 17) % 9) - 4).astype(np.float32)
        bi, bj = np.indices((K, N))
        b = (((bi * 13 + bj * 29) % 9) - 4).astype(np.float32)
    elif args.mode == "pos":
        # Positive-only inputs, like mlir-aie's own bf16 reference generator
        # (get_random<bfloat16> in [0,4)). Avoids the destructive cancellation
        # that makes any low-precision accumulator look broken.
        a = rng.uniform(0.0, 4.0, size=(M, K)).astype(np.float32)
        b = rng.uniform(0.0, 4.0, size=(K, N)).astype(np.float32)
    else:
        a = rng.integers(-4, 5, size=(M, K)).astype(np.float32)
        b = rng.integers(-4, 5, size=(K, N)).astype(np.float32)
    if args.dtype == "bf16":
        a_bf = (((a.view(np.uint32) + 0x8000) & 0xFFFF0000) >> 16).astype(np.uint16)
        b_bf = (((b.view(np.uint32) + 0x8000) & 0xFFFF0000) >> 16).astype(np.uint16)
    else:
        int_type = np.int8 if args.dtype == "i8" else np.int16
        a_bf = a.astype(int_type)
        b_bf = b.astype(int_type)
    if args.b_layout == "nk":
        b_bf = np.ascontiguousarray(b_bf.T)

    device, context = ptr(), u32()
    check(open_device(C.byref(device), None), "open")
    try:
        def allocate(length, kind, data=None):
            bo = ptr()
            check(create(device, length, kind, C.byref(bo)), "allocate")
            if data is not None:
                C.memmove(mapping(bo), data, length)
            return bo

        pdi = allocate(len(pdi_data), 3, pdi_data)
        check(context_create(device, args.columns, 0, C.byref(context)), "context")
        check(configure(device, context, C.byref(CU(pdi, 0)), 1), "configure")

        a_bo = allocate(ab_bytes, 1, a_bf.tobytes())
        b_bo = allocate(b_bytes, 1, b_bf.tobytes())
        c_bo = allocate(c_bytes, 1)
        C.memset(mapping(c_bo), 0xCD, c_bytes)
        command_bo = allocate(4096, 4)

        addresses = [mapping(x) for x in (a_bo, b_bo, c_bo)]
        word_count = size(len(instructions) // 4)
        words = (u32 * word_count.value).from_buffer_copy(instructions)
        addr_array = (u64 * len(addresses))(*addresses)
        check(resolve(words, C.byref(word_count), addr_array, len(addresses), 0x80000000),
              "resolve DDR patches")
        patched = bytes(words)[:word_count.value * 4]
        instruction = allocate(len(patched), 3, patched)

        for bo, length in ((a_bo, ab_bytes), (b_bo, b_bytes), (c_bo, c_bytes)):
            check(sync(bo, 0, 0, length), "sync input")
        check(sync(instruction, 0, 0, len(patched)), "sync instruction")

        instr_addr = address(instruction)
        registers = [3, 0, instr_addr & 0xFFFFFFFF, instr_addr >> 32,
                     len(patched) // 4]
        for addr in addresses:
            registers += [addr & 0xFFFFFFFF, addr >> 32]
        args_array = (u32 * len(registers))(*registers)
        check(command(command_bo, instruction, 0, args_array, len(registers)), "build command")

        handles = (u32 * 4)(handle(instruction), handle(a_bo), handle(b_bo), handle(c_bo))
        snapshots = {}
        for run in range(args.repeat):
            C.memset(mapping(c_bo), 0xCD, c_bytes)
            check(sync(c_bo, 0, 0, c_bytes), "reset output")
            seq = u64()
            check(submit(device, context.value, handle(command_bo), handles, 4, C.byref(seq)),
                  "submit")
            check(wait(device, context.value, seq.value, 60000), "wait")
            check(sync(c_bo, 1, 0, c_bytes), "read output")
            state = u32()
            check(command_state(command_bo, C.byref(state)), "state")
            print("run", run, "ERT state", state.value)
            c_bytes_out = C.string_at(mapping(c_bo), c_bytes)
            out_type = np.uint16 if args.dtype == "bf16" else np.int32
            snapshots[f"C{run}"] = np.frombuffer(c_bytes_out, dtype=out_type).reshape(M, N).copy()
        np.savez(args.dump, A=a_bf, B=b_bf, **snapshots)
        print("dumped", args.dump)
        if args.check:
            logical_b = b_bf if args.b_layout == "kn" else b_bf.T
            if args.dtype == "bf16":
                def to_float(x):
                    return (x.astype(np.uint32) << 16).view(np.float32)
                ref = to_float(a_bf) @ to_float(logical_b)
                got = to_float(snapshots[f"C{args.repeat - 1}"])
                abs_tol, rel_tol = 0.5, 0.05
                magnitude = np.abs(to_float(a_bf)) @ np.abs(to_float(logical_b))
            else:
                ref = a_bf.astype(np.int64) @ logical_b.astype(np.int64)
                got = snapshots[f"C{args.repeat - 1}"].astype(np.int64)
                abs_tol, rel_tol = 0.0, 0.0
                magnitude = np.zeros_like(ref)
            diff = np.abs(got - ref)
            allowed = abs_tol + rel_tol * np.maximum(np.abs(ref), np.abs(got))
            allowed = np.maximum(allowed, args.scale_tol * magnitude)
            bad = int((diff > allowed).sum())
            print(f"check: {bad}/{got.size} elements outside "
                  f"(abs {abs_tol}, rel {rel_tol}, scale {args.scale_tol}); "
                  f"max abs error {diff.max()}")
            exact_bad = 0
            if args.exact_ktile and args.dtype == "bf16":
                model = tiled_bf16_reference(to_float(a_bf), to_float(logical_b),
                                             args.exact_ktile)
                exact_bad = int((model != got).sum())
                print(f"exact: {exact_bad}/{got.size} elements differ from the "
                      f"k-tile {args.exact_ktile} bf16 accumulation model")
            if bad or exact_bad:
                raise SystemExit(2)
    finally:
        if context.value:
            context_destroy(device, context)
        close(device)


if __name__ == "__main__":
    main()

