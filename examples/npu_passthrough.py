#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the exact MLIR-AIE npu2_1col 16 MiB passthrough fixture.

Requires a shared amdoss_npu library and externally compiled artifacts. Hashes
restrict this example to the inspected PDI and instruction layout; this is
not a general transaction loader.
"""
import argparse
import ctypes as C
import hashlib
import os
import struct
from pathlib import Path

SIZE = 16 * 1024 * 1024
PDI_SHA = "9c06f5c66372ce174f79ef5bbff254acbe3b08c82fa13ef9c2b1eb60d9e0c214"
INST_SHA = "8c61834aeccd4cc9270576c44a1927556c215ee2254cde49e6238c91fe8f88fb"


def checked_artifact(path, expected):
    data = Path(path).read_bytes()
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError(f"unsupported artifact: {path}")
    return data


def patch_instructions(data, source, destination):
    if hashlib.sha256(data).hexdigest() != INST_SHA:
        raise ValueError("unsupported instruction layout")
    words = list(struct.unpack("<75I", data))
    # Two SHIM BD BLOCKWRITEs followed by DDR_PATCH custom operations.
    # Address fields are BD words 1 (low) and 2 (high 16 bits).
    for low, address in ((9, source), (39, destination)):
        address += 0x80000000  # AIE2 DDR aperture offset, XRT patch_shim48 ABI
        if address >= 1 << 48:
            raise ValueError("DMA address exceeds 48 bits")
        words[low] = address & 0xffffffff
        words[low + 1] = (words[low + 1] & 0xffff0000) | (address >> 32)
    # Delete the two resolved 48-byte DDR_PATCH operations, backwards.
    del words[46:58]
    del words[16:28]
    words[2] = 6
    words[3] = len(words) * 4
    return struct.pack(f"<{len(words)}I", *words)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library")
    parser.add_argument("pdi")
    parser.add_argument("instructions")
    args = parser.parse_args()
    pdi_data = checked_artifact(args.pdi, PDI_SHA)
    instructions = checked_artifact(args.instructions, INST_SHA)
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
        source, unused, output = [allocate(SIZE, 1) for _ in range(3)]
        # Shared virtual addressing uses the CPU mapping for SHARE BOs.
        source_addr, output_addr = mapping(source), mapping(output)
        patched = patch_instructions(instructions, source_addr, output_addr)
        instruction = allocate(len(patched), 3, patched)
        command = allocate(4096, 4)
        pattern = bytes(range(256)) * (SIZE // 256)
        C.memmove(source_addr, pattern, SIZE)
        C.memset(output_addr, 0xcd, SIZE)
        for bo, length in ((source, SIZE), (unused, SIZE), (output, SIZE),
                           (instruction, len(patched))):
            check(sync(bo, 0, 0, length), "sync input")
        instr_addr = address(instruction)
        registers = [3, 0, instr_addr & 0xffffffff, instr_addr >> 32, len(patched) // 4]
        for bo in (source, unused, output):
            addr = mapping(bo)
            registers.extend((addr & 0xffffffff, addr >> 32))
        regmap = (u32 * len(registers))(*registers)
        check(build(command, instruction, 0, regmap, len(registers)), "encode")
        bos = (u32 * 4)(*[handle(bo) for bo in (instruction, source, unused, output)])
        seq = u64()
        check(submit(device, context, handle(command), bos, len(bos), C.byref(seq)), "submit")
        print(f"Submitted sequence {seq.value}", flush=True)
        check(wait(device, context, seq, 10000), "wait")
        state = C.c_uint32.from_address(mapping(command)).value & 0xf
        if state != 4:
            raise RuntimeError(f"command failed with ERT state {state}")
        check(sync(output, 1, 0, SIZE), "sync output")
        actual = C.string_at(output_addr, SIZE)
        if actual != pattern:
            first = next(i for i, (a, b) in enumerate(zip(actual, pattern)) if a != b)
            raise RuntimeError(f"passthrough mismatch at byte {first}: {actual[first]} != {pattern[first]}")
        print(f"PASS: verified {SIZE} bytes copied by NPU")
    finally:
        if context.value:
            rc = context_destroy(device, context)
            if rc:
                print(f"context teardown returned {rc}")
        close(device)


if __name__ == "__main__":
    main()
