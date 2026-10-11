#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run a real MLIR-AIE compute design on the NPU through the amdoss library.

This is the vector_scalar_add example: one AIE core reads 32-element tiles,
adds 1 to each element and writes them back. Unlike the passthrough example
this exercises the AIE cores, not just the DMA engines, and it checks the
computed values instead of a byte-for-byte copy.

Usage:
    npu_vector_add.py libamdoss_npu.so main.pdi insts.bin
"""
import argparse
import ctypes as C
import os
from pathlib import Path

COUNT = 1024
ELEMENTS_PER_WORD = 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library")
    parser.add_argument("pdi")
    parser.add_argument("instructions")
    args = parser.parse_args()
    pdi_data = Path(args.pdi).read_bytes()
    instructions = Path(args.instructions).read_bytes()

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

    class CU(C.Structure):
        _fields_ = [("pdi", ptr), ("function", C.c_uint8)]

    configure = bind("context_configure", [ptr, u32, C.POINTER(CU), size])
    build = bind("command_build_npu", [ptr, ptr, u32, C.POINTER(u32), size])
    submit = bind("submit", [ptr, u32, u32, C.POINTER(u32), size, C.POINTER(u64)])
    wait = bind("wait", [ptr, u32, u64, u32])
    resolve = bind("transaction_resolve_ddr_patches",
                   [C.POINTER(u32), C.POINTER(size), C.POINTER(u64), size, u64])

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

        source, output = [allocate(COUNT * 4, 1) for _ in range(2)]
        source_addr, output_addr = mapping(source), mapping(output)
        word_count = size(len(instructions) // 4)
        words = (u32 * word_count.value).from_buffer_copy(instructions)
        addresses = (u64 * 2)(source_addr, output_addr)
        check(resolve(words, C.byref(word_count), addresses, 2, 0x80000000),
              "resolve DDR patches")
        patched = bytes(words)[:word_count.value * 4]
        instruction = allocate(len(patched), 3, patched)
        command = allocate(4096, 4)

        values = [((i * 7) % 251) - 125 for i in range(COUNT)]
        C.memmove(source_addr, (C.c_int32 * COUNT)(*values), COUNT * 4)
        C.memset(output_addr, 0xcd, COUNT * 4)
        for bo, length in ((source, COUNT * 4), (output, COUNT * 4),
                           (instruction, len(patched))):
            check(sync(bo, 0, 0, length), "sync input")

        instr_addr = address(instruction)
        registers = [3, 0, instr_addr & 0xffffffff, instr_addr >> 32,
                     len(patched) // 4]
        for bo in (source, output):
            addr = mapping(bo)
            registers.extend((addr & 0xffffffff, addr >> 32))
        regmap = (u32 * len(registers))(*registers)
        check(build(command, instruction, 0, regmap, len(registers)), "encode")
        bos = (u32 * 3)(*[handle(bo) for bo in (instruction, source, output)])
        seq = u64()
        check(submit(device, context, handle(command), bos, len(bos), C.byref(seq)),
              "submit")
        print(f"Submitted sequence {seq.value}", flush=True)
        check(wait(device, context, seq, 10000), "wait")
        state = C.c_uint32.from_address(mapping(command)).value & 0xf
        if state != 4:
            raise RuntimeError(f"command failed with ERT state {state}")
        check(sync(output, 1, 0, COUNT * 4), "sync output")
        result = C.cast(output_addr, C.POINTER(C.c_int32))
        for i in range(COUNT):
            want = values[i] + 1
            if result[i] != want:
                raise RuntimeError(f"output[{i}] = {result[i]}, want {want}")
        print(f"PASS: NPU cores added 1 to all {COUNT} elements")
    finally:
        if context.value:
            rc = context_destroy(device, context)
            if rc:
                print(f"context teardown returned {rc}")
        close(device)


if __name__ == "__main__":
    main()
