#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run a generic MLIR-AIE compute design on the NPU through the amdoss library.

Unlike npu_vector_add.py, this script is not tied to one artifact. It reads the
number of external buffer references from the instruction stream's own DDR
patch operations, patches that many device addresses into the command stream,
and submits a register map built from those addresses. The caller supplies the
sizes of the external buffers and, optionally, a checker for the output.

Usage:
    npu_compute.py libamdoss_npu.so main.pdi insts.bin --buffers 8192,4,8192

The buffer sizes are byte lengths in the order the design references them. Each
buffer is a SHMEM object addressed by its CPU mapping, which is how shared
virtual addressing reaches these buffers. The script then checks that the last
buffer was written, or that it is all zero when --expect-zero-output is given.
"""
import argparse
import ctypes as C
import os
import struct
from pathlib import Path


def ddr_patch_indices(instructions: bytes) -> list:
    """Return the sorted external-buffer indices used by an XAie command stream.

    The stream is the legacy transaction 0.1 format used by the MLIR-AIE NPU
    compiler: a 4-word header followed by 4-word WRITE32, 6-word BLOCKWRITE,
    7-word MASKWRITE, and 12-word DDR_PATCH operations. A DDR_PATCH carries a
    32-bit buffer index at offset 8, so the distinct indices give the number of
    external buffers the design references. """
    words = struct.unpack("<%dI" % (len(instructions) // 4), instructions)
    indices, pos = set(), 4
    while pos < len(words):
        op = words[pos] & 0xFF
        if op == 0x00:
            length = 6
        elif op in (0x03, 0x04):
            length = 7
        elif op == 0x01:
            length = words[pos + 3] // 4
        elif op in (0x80, 0x81):
            length = words[pos + 1] // 4
        else:
            raise ValueError(f"unknown transaction op 0x{op:02x} at word {pos}")
        if op == 0x81:
            indices.add(words[pos + 8])
        pos += length
    return sorted(indices)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library")
    parser.add_argument("pdi")
    parser.add_argument("instructions")
    parser.add_argument("--buffers",
                        help="comma-separated byte sizes for buffer indices 0..n-1")
    parser.add_argument("--patches",
                        help="explicit 'index=size' pairs for designs whose patch "
                             "indices are not contiguous, e.g. 0=8192,2=8192")
    parser.add_argument("--expect-zero-output", action="store_true",
                        help="require the last buffer to be all zero afterwards")
    parser.add_argument("--skip-check", action="store_true",
                        help="only require the command to finish, without "
                             "checking the output buffer")
    args = parser.parse_args()
    if args.patches:
        by_index = {}
        for pair in args.patches.split(","):
            index, _, size_text = pair.partition("=")
            by_index[int(index)] = int(size_text)
    elif args.buffers:
        by_index = dict(enumerate(int(x) for x in args.buffers.split(",")))
    else:
        raise SystemExit("supply --buffers or --patches")
    pdi_data = Path(args.pdi).read_bytes()
    instructions = Path(args.instructions).read_bytes()
    indices = ddr_patch_indices(instructions)
    missing = [i for i in indices if i not in by_index]
    if missing:
        raise SystemExit(
            f"instruction stream references buffer indices {indices}; "
            f"no size for {missing}")
    # The resolver indexes addresses by the patch index in the stream, so build a
    # dense array covering 0..max(indices). Unused indices are zero-length and
    # share a harmless one-byte allocation.
    slot_count = max(indices) + 1
    sizes = [by_index.get(i, 0) for i in range(slot_count)]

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
    submit = bind("submit", [ptr, u32, u32, C.POINTER(u32), size, C.POINTER(u64)])
    wait = bind("wait", [ptr, u32, u64, u32])
    resolve = bind("transaction_resolve_ddr_patches",
                   [C.POINTER(u32), C.POINTER(size), C.POINTER(u64), size, u64])

    class CU(C.Structure):
        _fields_ = [("pdi", ptr), ("function", u32)]

    def check(code, operation):
        if code:
            raise OSError(-code, f"{operation}: {os.strerror(-code)}")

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
        check(context_create(device, 1, 0, C.byref(context)), "context")
        check(configure(device, context, C.byref(CU(pdi, 0)), 1), "configure")

        buffers = [allocate(length if length else 1, 1) for length in sizes]
        addresses_ = [mapping(bo) for bo in buffers]
        for length, addr in zip(sizes, addresses_):
            if length:
                C.memset(addr, 0xCD, length)

        word_count = size(len(instructions) // 4)
        words = (u32 * word_count.value).from_buffer_copy(instructions)
        addresses = (u64 * len(addresses_))(*addresses_)
        check(resolve(words, C.byref(word_count), addresses, len(addresses_), 0x80000000),
              "resolve DDR patches")
        patched = bytes(words)[:word_count.value * 4]
        instruction = allocate(len(patched), 3, patched)
        command_bo = allocate(4096, 4)

        for bo, length in zip(buffers, sizes):
            check(sync(bo, 0, 0, length if length else 1), "sync input")
        check(sync(instruction, 0, 0, len(patched)), "sync instruction")

        instr_addr = address(instruction)
        registers = [3, 0, instr_addr & 0xFFFFFFFF, instr_addr >> 32,
                     len(patched) // 4]
        for addr in addresses_:
            registers += [addr & 0xFFFFFFFF, addr >> 32]
        args_array = (u32 * len(registers))(*registers)
        check(command(command_bo, instruction, 0, args_array, len(registers)),
              "build command")

        seq = u64()
        handles = (u32 * (1 + len(buffers)))(
            handle(command_bo), *[handle(bo) for bo in buffers])
        check(submit(device, context.value, handle(command_bo), handles, len(handles), C.byref(seq)),
              "submit")
        check(wait(device, context.value, seq.value, 30000), "wait")

        out_len = sizes[max(indices)]
        result = bytes(C.string_at(addresses_[-1], out_len))
        if args.skip_check:
            print(f"PASS: NPU command completed; output check skipped")
        elif args.expect_zero_output:
            if any(result):
                raise RuntimeError("expected a zero output buffer")
            print(f"PASS: NPU ran the design; {out_len} output bytes are zero")
        else:
            if result == b"\xcd" * out_len:
                raise RuntimeError("output buffer was never written")
            print(f"PASS: NPU ran the design; {out_len} output bytes changed")
    finally:
        if context.value:
            rc = context_destroy(device, context)
            if rc:
                print(f"context teardown returned {rc}")
        close(device)


if __name__ == "__main__":
    main()
