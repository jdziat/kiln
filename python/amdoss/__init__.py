# SPDX-License-Identifier: MIT
"""Zero-dependency Python bindings for libamdoss (GPU, KFD AQL, XDNA NPU,
unified zero-copy Hetero buffers, and in-memory GFX11 kernel assembly)."""

from __future__ import annotations

import ctypes as C
import os
import pathlib
from typing import Optional, Sequence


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
        ("text", C.c_char * 128),
        ("message", C.c_char * 128),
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

        g = self.gpu
        g.amdoss_gpu_code_object_load.argtypes = [C.c_void_p, C.c_void_p, C.c_uint64, C.POINTER(C.c_void_p)]
        g.amdoss_gpu_code_object_load.restype = C.c_int
        g.amdoss_gpu_code_object_free.argtypes = [C.c_void_p]
        g.amdoss_gpu_code_object_find_kernel.argtypes = [C.c_void_p, C.c_char_p]
        g.amdoss_gpu_code_object_find_kernel.restype = C.c_int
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
    def view(self) -> memoryview:
        if self._array is None:
            raise RuntimeError("buffer has no CPU host mapping")
        return memoryview(self._array)

    def close(self) -> None:
        if self._handle:
            self._libs.hetero.amdoss_hetero_buffer_free(self._handle)
            self._handle = None

    def __enter__(self) -> "HeteroBuffer":
        return self

    def __exit__(self, *args) -> None:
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

    def run_npu(self, pdi: bytes, insts: bytes, buffers: Sequence[HeteroBuffer],
                columns: int = 1, timeout_ms: int = 10000) -> None:
        prog = C.c_void_p()
        rc = self._libs.hetero.amdoss_hetero_npu_program_load(
            self._handle, pdi, len(pdi), insts, len(insts), columns, C.byref(prog),
        )
        if rc != 0:
            raise AmdossError("amdoss_hetero_npu_program_load", rc)
        try:
            arr = (C.c_void_p * len(buffers))(*[b._handle for b in buffers])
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

    def __exit__(self, *args) -> None:
        self.close()

    def __del__(self) -> None:
        self.close()
