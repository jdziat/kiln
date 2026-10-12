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
virtual addressing reaches these buffers. The script then checks the buffer
named by --output-index (the highest patch index by default) for a change, or
that it is all zero when --expect-zero-output is given.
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
                        help="require the output buffer to be all zero afterwards")
    parser.add_argument("--output-index", type=int,
                        help="buffer index to check for output "
                             "(default: the highest patch index)")
    parser.add_argument("--init", action="append", default=[],
                        metavar="INDEX=VALUE",
                        help="write a 32-bit little-endian VALUE at the start "
                             "of buffer INDEX, for designs with scalar inputs")
    parser.add_argument("--fill", action="append", default=[],
                        metavar="INDEX=BYTE",
                        help="fill buffer INDEX with a repeating byte")
    parser.add_argument("--expect-copy", type=int, metavar="INDEX",
                        help="require the output to equal buffer INDEX")
    parser.add_argument("--expect-u16", type=lambda x: int(x, 0),
                        help="require every 16-bit word of the output to "
                             "equal this value")
    parser.add_argument("--skip-check", action="store_true",
                        help="only require the command to finish, without "
                             "checking the output buffer")
    parser.add_argument("--columns", type=int, default=1,
                        help="AIE columns to request for the hardware context "
                             "(default: 1); LLM-scale whole-array designs need "
                             "one per data-parallel section, e.g. 4")
    args = parser.parse_args()
    if args.columns < 1:
        raise SystemExit("--columns must be at least 1")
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
    output_index = args.output_index
    if output_index is None:
        output_index = max(indices)
    if not 0 <= output_index < slot_count or not sizes[output_index]:
        raise SystemExit(f"output index {output_index} has no buffer size")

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
        check(context_create(device, args.columns, 0, C.byref(context)), "context")
        check(configure(device, context, C.byref(CU(pdi, 0)), 1), "configure")

        buffers = [allocate(length if length else 1, 1) for length in sizes]
        addresses_ = [mapping(bo) for bo in buffers]
        for length, addr in zip(sizes, addresses_):
            if length:
                C.memset(addr, 0xCD, length)
        for pair in args.fill:
            index_text, _, byte_text = pair.partition("=")
            index = int(index_text)
            if not 0 <= index < slot_count or not sizes[index]:
                raise SystemExit(f"--fill index {index} has no buffer")
            C.memset(addresses_[index], int(byte_text, 0) & 0xFF, sizes[index])
        for pair in args.init:
            index_text, _, value_text = pair.partition("=")
            index = int(index_text)
            if not 0 <= index < slot_count or sizes[index] < 4:
                raise SystemExit(f"--init index {index} needs a 4-byte buffer")
            C.memmove(addresses_[index],
                      struct.pack("<I", int(value_text, 0) & 0xFFFFFFFF), 4)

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

        state = u32()
        check(command_state(command_bo, C.byref(state)), "read command state")
        if state.value != 4:
            raise RuntimeError(
                f"NPU command did not complete: ERT state {state.value} "
                f"(4 is COMPLETE; 5 ERROR, 6 ABORT, 7 TIMEOUT, 8 NORESPONSE)")

        out_len = sizes[output_index]
        result = bytes(C.string_at(addresses_[output_index], out_len))
        if args.skip_check:
            print(f"PASS: NPU command completed; output check skipped")
        elif args.expect_u16 is not None:
            want = args.expect_u16 & 0xFFFF
            words = struct.unpack("<%dH" % (out_len // 2), result[:out_len & ~1])
            if len(words) != out_len // 2 or any(w != want for w in words):
                bad = next((i for i, w in enumerate(words) if w != want), None)
                raise RuntimeError(
                    f"expected every 16-bit output word to be 0x{want:04x}; "
                    f"word {bad} is 0x{words[bad]:04x}" if bad is not None
                    else f"output length {out_len} is not a whole number of words")
            print(f"PASS: NPU ran the design; {len(words)} output words "
                  f"are 0x{want:04x}")
        elif args.expect_copy is not None:
            source_index = args.expect_copy
            if not 0 <= source_index < slot_count or not sizes[source_index]:
                raise SystemExit(f"--expect-copy index {source_index} has no buffer")
            if sizes[source_index] != out_len:
                raise SystemExit(
                    f"--expect-copy needs equal sizes; buffer {source_index} "
                    f"is {sizes[source_index]} bytes and the output is {out_len}")
            source = bytes(C.string_at(addresses_[source_index], out_len))
            if result != source:
                bad = next(i for i, (a, b) in enumerate(zip(result, source))
                           if a != b)
                raise RuntimeError(
                    f"output differs from buffer {source_index} at byte {bad}: "
                    f"got 0x{result[bad]:02x}, expected 0x{source[bad]:02x}")
            print(f"PASS: NPU ran the design; {out_len} bytes copied from "
                  f"buffer {source_index}")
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
