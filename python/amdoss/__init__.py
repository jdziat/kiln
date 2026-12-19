# SPDX-License-Identifier: MIT
"""Zero-dependency Python bindings for libamdoss (GPU, KFD AQL, XDNA NPU,
unified zero-copy Hetero buffers, in-memory GFX11 assembler, and cleanroom
multi-target GFX11/AIE2P kernel compiler)."""

from __future__ import annotations

import ctypes as C
import os
import pathlib
import struct
from typing import Any, Dict, Optional, Sequence, Tuple, Union


class AmdossError(OSError):
    """Raised when an amdoss C API call returns a negative errno."""

    def __init__(self, op: str, rc: int) -> None:
        err = -rc if rc < 0 else rc
        super().__init__(err, f"{op} failed: {os.strerror(err)} ({rc})")


def _find_lib(name: str, lib_dir: Optional[str] = None) -> C.CDLL:
    candidates = []
    if lib_dir:
        candidates.append(pathlib.Path(lib_dir) / name)
    env_dir = os.environ.get("AMDOSS_LIB_DIR")
    if env_dir:
        candidates.append(pathlib.Path(env_dir) / name)
    here = pathlib.Path(__file__).resolve().parent.parent.parent
    for sub in ("build-shared", "build", "build/lib", "/usr/local/lib", "/usr/lib"):
        candidates.append(pathlib.Path(sub) / name if sub.startswith("/") else here / sub / name)
    for path in candidates:
        if path.is_file():
            return C.CDLL(str(path), mode=C.RTLD_GLOBAL)
    return C.CDLL(name, mode=C.RTLD_GLOBAL)


class _CoDiag(C.Structure):
    _fields_ = [
        ("line", C.c_uint32),
        ("text", C.c_char * 96),
        ("message", C.c_char * 128),
    ]


class _IrDiag(C.Structure):
    _fields_ = [
        ("line", C.c_uint32),
        ("col", C.c_uint32),
        ("message", C.c_char * 160),
    ]


class _IrAie2pOutput(C.Structure):
    _fields_ = [
        ("pdi", C.c_void_p),
        ("pdi_size", C.c_size_t),
        ("insts", C.c_void_p),
        ("insts_size", C.c_size_t),
        ("placed_mlir", C.c_char_p),
        ("core_asm", C.c_char_p),
        ("bundle_count", C.c_uint32),
        ("packed_bundles", C.c_uint32),
    ]


class _GpuKernelInfo(C.Structure):
    _fields_ = [
        ("name", C.c_char * 64),
        ("code_offset", C.c_uint64),
        ("kernarg_size", C.c_uint64),
        ("group_segment_size", C.c_uint32),
        ("private_segment_size", C.c_uint32),
        ("vgpr_count", C.c_uint32),
        ("sgpr_count", C.c_uint32),
        ("wavefront_size", C.c_uint32),
        ("max_flat_workgroup_size", C.c_uint32),
    ]


class _GpuKernelArg(C.Structure):
    _fields_ = [
        ("offset", C.c_uint32),
        ("size", C.c_uint32),
        ("kind", C.c_uint32),
        ("address_space", C.c_uint32),
        ("is_const", C.c_uint32),
    ]


class _GpuKernelArgValue(C.Structure):
    _fields_ = [
        ("buffer", C.c_void_p),
        ("data", C.c_void_p),
    ]


class _GpuKernel(C.Structure):
    _fields_ = [
        ("kernel_index", C.c_int),
        ("workgroup_size", C.c_uint32 * 3),
        ("grid_workgroups", C.c_uint32 * 3),
        ("kernarg", C.c_void_p),
        ("buffers", C.POINTER(C.c_void_p)),
        ("buffer_count", C.c_uint32),
    ]


class _Libs:
    def __init__(self, lib_dir: Optional[str] = None) -> None:
        self.kfd = _find_lib("libamdoss_kfd.so", lib_dir)
        self.gpu = _find_lib("libamdoss_gpu.so", lib_dir)
        self.npu = _find_lib("libamdoss_npu.so", lib_dir)
        self.asm = _find_lib("libamdoss_asm.so", lib_dir)
        self.ir = _find_lib("libamdoss_ir.so", lib_dir)
        self.hetero = _find_lib("libamdoss_hetero.so", lib_dir)
        self._bind()

    def _bind(self) -> None:
        h = self.hetero
        h.amdoss_hetero_open.argtypes = [C.POINTER(C.c_void_p), C.c_char_p, C.c_char_p, C.c_uint32]
        h.amdoss_hetero_open.restype = C.c_int
        h.amdoss_hetero_close.argtypes = [C.c_void_p]
        h.amdoss_hetero_gpu.argtypes = [C.c_void_p]
        h.amdoss_hetero_gpu.restype = C.c_void_p
        h.amdoss_hetero_npu.argtypes = [C.c_void_p]
        h.amdoss_hetero_npu.restype = C.c_void_p
        h.amdoss_hetero_buffer_alloc.argtypes = [C.c_void_p, C.c_size_t, C.c_uint32, C.POINTER(C.c_void_p)]
        h.amdoss_hetero_buffer_alloc.restype = C.c_int
        h.amdoss_hetero_buffer_free.argtypes = [C.c_void_p]
        h.amdoss_hetero_buffer_host.argtypes = [C.c_void_p]
        h.amdoss_hetero_buffer_host.restype = C.c_void_p
        h.amdoss_hetero_buffer_size.argtypes = [C.c_void_p]
        h.amdoss_hetero_buffer_size.restype = C.c_size_t
        h.amdoss_hetero_buffer_gpu.argtypes = [C.c_void_p]
        h.amdoss_hetero_buffer_gpu.restype = C.c_void_p
        h.amdoss_hetero_buffer_npu.argtypes = [C.c_void_p]
        h.amdoss_hetero_buffer_npu.restype = C.c_void_p
        h.amdoss_hetero_buffer_gpu_address.argtypes = [C.c_void_p]
        h.amdoss_hetero_buffer_gpu_address.restype = C.c_uint64
        h.amdoss_hetero_buffer_npu_address.argtypes = [C.c_void_p]
        h.amdoss_hetero_buffer_npu_address.restype = C.c_uint64
        h.amdoss_hetero_npu_program_load.argtypes = [
            C.c_void_p, C.c_void_p, C.c_size_t, C.c_void_p, C.c_size_t,
            C.c_uint32, C.POINTER(C.c_void_p),
        ]
        h.amdoss_hetero_npu_program_load.restype = C.c_int
        h.amdoss_hetero_npu_program_free.argtypes = [C.c_void_p]
        h.amdoss_hetero_npu_run.argtypes = [
            C.c_void_p, C.c_void_p, C.POINTER(C.c_void_p), C.c_size_t, C.c_uint32,
        ]
        h.amdoss_hetero_npu_run.restype = C.c_int

        a = self.asm
        a.amdoss_co_assemble_source.argtypes = [
            C.c_char_p, C.POINTER(C.c_void_p), C.POINTER(C.c_size_t), C.POINTER(_CoDiag),
        ]
        a.amdoss_co_assemble_source.restype = C.c_int

        ir = self.ir
        ir.amdoss_ir_compile_source_gfx11.argtypes = [
            C.c_char_p, C.c_char_p, C.POINTER(C.c_void_p), C.POINTER(C.c_size_t),
            C.POINTER(C.c_void_p), C.POINTER(_IrDiag),
        ]
        ir.amdoss_ir_compile_source_gfx11.restype = C.c_int
        ir.amdoss_ir_compile_source_aie2p.argtypes = [
            C.c_char_p, C.POINTER(_IrAie2pOutput), C.POINTER(_IrDiag),
        ]
        ir.amdoss_ir_compile_source_aie2p.restype = C.c_int
        ir.amdoss_ir_free.argtypes = [C.c_void_p]
        ir.amdoss_ir_aie2p_output_free.argtypes = [C.POINTER(_IrAie2pOutput)]

        g = self.gpu
        g.amdoss_gpu_code_object_load.argtypes = [C.c_void_p, C.c_void_p, C.c_uint64, C.POINTER(C.c_void_p)]
        g.amdoss_gpu_code_object_load.restype = C.c_int
        g.amdoss_gpu_code_object_free.argtypes = [C.c_void_p]
        g.amdoss_gpu_code_object_find_kernel.argtypes = [C.c_void_p, C.c_char_p]
        g.amdoss_gpu_code_object_find_kernel.restype = C.c_int
        g.amdoss_gpu_code_object_kernel_info.argtypes = [C.c_void_p, C.c_int, C.POINTER(_GpuKernelInfo)]
        g.amdoss_gpu_code_object_kernel_info.restype = C.c_int
        g.amdoss_gpu_code_object_kernel_arg_count.argtypes = [C.c_void_p, C.c_int]
        g.amdoss_gpu_code_object_kernel_arg_count.restype = C.c_int
        g.amdoss_gpu_code_object_kernel_arg_info.argtypes = [
            C.c_void_p, C.c_int, C.c_int, C.POINTER(_GpuKernelArg),
        ]
        g.amdoss_gpu_code_object_kernel_arg_info.restype = C.c_int
        g.amdoss_gpu_kernel_pack_kernarg.argtypes = [
            C.c_void_p, C.c_int, C.POINTER(_GpuKernelArgValue), C.c_uint32, C.c_void_p, C.c_uint64,
        ]
        g.amdoss_gpu_kernel_pack_kernarg.restype = C.c_int
        g.amdoss_gpu_launch_kernel.argtypes = [C.c_void_p, C.c_void_p, C.POINTER(_GpuKernel)]
        g.amdoss_gpu_launch_kernel.restype = C.c_int
        g.amdoss_gpu_launch_kernel_async.argtypes = [C.c_void_p, C.c_void_p, C.POINTER(_GpuKernel), C.c_int]
        g.amdoss_gpu_launch_kernel_async.restype = C.c_int
        g.amdoss_gpu_wait_idle.argtypes = [C.c_void_p, C.c_uint32]
        g.amdoss_gpu_wait_idle.restype = C.c_int

        self.libc = C.CDLL(None)
        self.libc.free.argtypes = [C.c_void_p]


def assemble_gpu(source: str, lib_dir: Optional[str] = None) -> bytes:
    """Assemble GFX11 .amdoss.s assembly directly into an AMDHSA ELF64 code object."""
    libs = _Libs(lib_dir)
    img = C.c_void_p()
    size = C.c_size_t()
    diag = _CoDiag()
    rc = libs.asm.amdoss_co_assemble_source(source.encode("utf-8"), C.byref(img), C.byref(size), C.byref(diag))
    if rc != 0:
        msg = diag.message.decode("utf-8", errors="replace")
        raise RuntimeError(f"assemble_gpu failed at line {diag.line}: {msg} (rc={rc})")
    try:
        return C.string_at(img.value, size.value)
    finally:
        libs.libc.free(img)


def compile_gpu(
    source: str, target: str = "gfx1151", lib_dir: Optional[str] = None
) -> Tuple[bytes, str]:
    """Compile .amdoss.k kernel source into (ELF64 code object bytes, GFX11 asm text)."""
    libs = _Libs(lib_dir)
    co = C.c_void_p()
    co_sz = C.c_size_t()
    asm_ptr = C.c_void_p()
    diag = _IrDiag()
    rc = libs.ir.amdoss_ir_compile_source_gfx11(
        source.encode("utf-8"),
        target.encode("utf-8"),
        C.byref(co),
        C.byref(co_sz),
        C.byref(asm_ptr),
        C.byref(diag),
    )
    if rc != 0:
        msg = diag.message.decode("utf-8", errors="replace")
        raise RuntimeError(f"compile_gpu failed at {diag.line}:{diag.col}: {msg} (rc={rc})")
    try:
        co_bytes = C.string_at(co.value, co_sz.value)
        asm_str = C.string_at(asm_ptr.value).decode("utf-8", errors="replace") if asm_ptr.value else ""
        return co_bytes, asm_str
    finally:
        libs.ir.amdoss_ir_free(co)
        libs.ir.amdoss_ir_free(asm_ptr)


def compile_npu(source: str, lib_dir: Optional[str] = None) -> Dict[str, Any]:
    """Compile .amdoss.k kernel source into AIE2P PDI, insts.bin, placed MLIR, and core asm."""
    libs = _Libs(lib_dir)
    out = _IrAie2pOutput()
    diag = _IrDiag()
    rc = libs.ir.amdoss_ir_compile_source_aie2p(
        source.encode("utf-8"), C.byref(out), C.byref(diag)
    )
    if rc != 0:
        msg = diag.message.decode("utf-8", errors="replace")
        raise RuntimeError(f"compile_npu failed at {diag.line}:{diag.col}: {msg} (rc={rc})")
    try:
        return {
            "pdi": C.string_at(out.pdi, out.pdi_size),
            "insts": C.string_at(out.insts, out.insts_size),
            "placed_mlir": out.placed_mlir.decode("utf-8", errors="replace") if out.placed_mlir else "",
            "core_asm": out.core_asm.decode("utf-8", errors="replace") if out.core_asm else "",
            "bundle_count": int(out.bundle_count),
            "packed_bundles": int(out.packed_bundles),
        }
    finally:
        libs.ir.amdoss_ir_aie2p_output_free(C.byref(out))


class HeteroBuffer:
    """Zero-copy memory buffer shared across CPU, AMD GPU, and AMD XDNA NPU."""

    def __init__(self, libs: _Libs, handle: C.c_void_p) -> None:
        self._libs = libs
        self._handle = handle
        self.size = int(libs.hetero.amdoss_hetero_buffer_size(handle))
        self.gpu_address = int(libs.hetero.amdoss_hetero_buffer_gpu_address(handle))
        self.npu_address = int(libs.hetero.amdoss_hetero_buffer_npu_address(handle))
        host_ptr = libs.hetero.amdoss_hetero_buffer_host(handle)
        self._array = (C.c_ubyte * self.size).from_address(host_ptr) if host_ptr else None

    @property
    def handle(self) -> C.c_void_p:
        return self._handle

    @property
    def view(self) -> memoryview:
        if self._array is None:
            raise RuntimeError("buffer has no CPU host mapping")
        return memoryview(self._array).cast("B")

    def close(self) -> None:
        if self._handle:
            self._libs.hetero.amdoss_hetero_buffer_free(self._handle)
            self._handle = None

    def __enter__(self) -> "HeteroBuffer":
        return self

    def __exit__(self, *args: Any) -> None:
        self.close()

    def __del__(self) -> None:
        self.close()


class Hetero:
    """Unified CPU + AMD GPU + AMD XDNA NPU runtime context."""

    REQUIRE_GPU = 1
    REQUIRE_NPU = 2
    REQUIRE_BOTH = 3

    def __init__(
        self,
        gpu_node: Optional[str] = None,
        npu_node: Optional[str] = None,
        flags: int = 0,
        lib_dir: Optional[str] = None,
    ) -> None:
        self._libs = _Libs(lib_dir)
        handle = C.c_void_p()
        rc = self._libs.hetero.amdoss_hetero_open(
            C.byref(handle),
            gpu_node.encode() if gpu_node else None,
            npu_node.encode() if npu_node else None,
            flags,
        )
        if rc != 0:
            raise AmdossError("amdoss_hetero_open", rc)
        self._handle = handle

    @property
    def has_gpu(self) -> bool:
        return bool(self._libs.hetero.amdoss_hetero_gpu(self._handle))

    @property
    def has_npu(self) -> bool:
        return bool(self._libs.hetero.amdoss_hetero_npu(self._handle))

    def alloc(self, size: int, flags: int = 0) -> HeteroBuffer:
        buf = C.c_void_p()
        rc = self._libs.hetero.amdoss_hetero_buffer_alloc(self._handle, size, flags, C.byref(buf))
        if rc != 0:
            raise AmdossError("amdoss_hetero_buffer_alloc", rc)
        return HeteroBuffer(self._libs, buf)

    def run_gpu(
        self,
        code_object: bytes,
        kernel_name: str,
        args: Sequence[Union[HeteroBuffer, int, float]],
        grid: Tuple[int, int, int] = (1, 1, 1),
        workgroup: Tuple[int, int, int] = (64, 1, 1),
    ) -> None:
        """Load a GFX11 ELF64 code object, pack kernargs via AMDGPU metadata, and launch."""
        gpu = self._libs.hetero.amdoss_hetero_gpu(self._handle)
        if not gpu:
            raise RuntimeError("GPU device is not open in this Hetero context")

        co_handle = C.c_void_p()
        rc = self._libs.gpu.amdoss_gpu_code_object_load(
            gpu, code_object, len(code_object), C.byref(co_handle)
        )
        if rc != 0:
            raise AmdossError("amdoss_gpu_code_object_load", rc)
        try:
            kidx = self._libs.gpu.amdoss_gpu_code_object_find_kernel(
                co_handle, kernel_name.encode("utf-8")
            )
            if kidx < 0:
                raise AmdossError(f"amdoss_gpu_code_object_find_kernel({kernel_name})", kidx)

            kinfo = _GpuKernelInfo()
            rc = self._libs.gpu.amdoss_gpu_code_object_kernel_info(co_handle, kidx, C.byref(kinfo))
            if rc != 0:
                raise AmdossError("amdoss_gpu_code_object_kernel_info", rc)

            arg_vals = (_GpuKernelArgValue * len(args))()
            keep_alive = []
            gpu_bufs = []
            arg_count = self._libs.gpu.amdoss_gpu_code_object_kernel_arg_count(co_handle, kidx)
            if arg_count < 0:
                raise AmdossError("amdoss_gpu_code_object_kernel_arg_count", arg_count)
            for i, a in enumerate(args):
                if isinstance(a, HeteroBuffer):
                    gbuf = self._libs.hetero.amdoss_hetero_buffer_gpu(a.handle)
                    arg_vals[i].buffer = gbuf
                    arg_vals[i].data = None
                    gpu_bufs.append(gbuf)
                elif isinstance(a, (int, float)):
                    if i >= arg_count:
                        raise TypeError(f"kernel '{kernel_name}' accepts {arg_count} args, got {len(args)}")
                    ainfo = _GpuKernelArg()
                    info_rc = self._libs.gpu.amdoss_gpu_code_object_kernel_arg_info(
                        co_handle, kidx, i, C.byref(ainfo)
                    )
                    if info_rc != 0:
                        raise AmdossError("amdoss_gpu_code_object_kernel_arg_info", info_rc)
                    if ainfo.size not in (4, 8):
                        raise TypeError(f"unsupported by-value argument size {ainfo.size} for arg {i}")
                    arg_size = int(ainfo.size)
                    if isinstance(a, float):
                        fmt = "<d" if arg_size == 8 else "<f"
                    elif arg_size == 8:
                        fmt = "<q" if a < 0 else "<Q"
                    else:
                        fmt = "<i" if a < 0 else "<I"
                    try:
                        packed = struct.pack(fmt, a)
                    except struct.error as exc:
                        raise ValueError(f"scalar arg {i} ({a}) out of {arg_size}-byte range") from exc
                    raw = C.create_string_buffer(packed, len(packed))
                    keep_alive.append(raw)
                    arg_vals[i].buffer = None
                    arg_vals[i].data = C.cast(raw, C.c_void_p)
                else:
                    raise TypeError(f"unsupported GPU kernel argument {i}: {type(a).__name__}")

            karg_buf = C.create_string_buffer(max(int(kinfo.kernarg_size), 8))
            rc = self._libs.gpu.amdoss_gpu_kernel_pack_kernarg(
                co_handle, kidx, arg_vals, len(args), karg_buf, len(karg_buf)
            )
            if rc != 0:
                raise AmdossError("amdoss_gpu_kernel_pack_kernarg", rc)

            buf_arr = (C.c_void_p * len(gpu_bufs))(*gpu_bufs) if gpu_bufs else None
            launch = _GpuKernel()
            launch.kernel_index = kidx
            launch.workgroup_size[:] = [int(workgroup[0]), int(workgroup[1]), int(workgroup[2])]
            launch.grid_workgroups[:] = [int(grid[0]), int(grid[1]), int(grid[2])]
            launch.kernarg = C.cast(karg_buf, C.c_void_p)
            launch.buffers = buf_arr
            launch.buffer_count = len(gpu_bufs)

            rc = self._libs.gpu.amdoss_gpu_launch_kernel(gpu, co_handle, C.byref(launch))
            if rc != 0:
                raise AmdossError("amdoss_gpu_launch_kernel", rc)
        finally:
            self._libs.gpu.amdoss_gpu_code_object_free(co_handle)

    def run_npu(self, pdi: bytes, insts: bytes, buffers: Sequence[HeteroBuffer],
                columns: int = 1, timeout_ms: int = 10000) -> None:
        prog = C.c_void_p()
        rc = self._libs.hetero.amdoss_hetero_npu_program_load(
            self._handle, pdi, len(pdi), insts, len(insts), columns, C.byref(prog),
        )
        if rc != 0:
            raise AmdossError("amdoss_hetero_npu_program_load", rc)
        try:
            arr = (C.c_void_p * len(buffers))(*[b.handle for b in buffers])
            rc = self._libs.hetero.amdoss_hetero_npu_run(
                self._handle, prog, arr, len(buffers), timeout_ms,
            )
            if rc != 0:
                raise AmdossError("amdoss_hetero_npu_run", rc)
        finally:
            self._libs.hetero.amdoss_hetero_npu_program_free(prog)

    def close(self) -> None:
        if self._handle:
            self._libs.hetero.amdoss_hetero_close(self._handle)
            self._handle = None

    def __enter__(self) -> "Hetero":
        return self

    def __exit__(self, *args: Any) -> None:
        self.close()

    def __del__(self) -> None:
        self.close()


from .kernel import (  # noqa: E402, F401
    CompiledKernel,
    ConstGlobal,
    Global,
    Lane,
    Uniform,
    bf16,
    f16,
    f16x16,
    f32,
    f32x8,
    i32,
    kernel,
    lane_id,
    u32,
    workgroup_id,
    workgroup_size,
)
