# SPDX-License-Identifier: MIT
"""Zero-dependency Python bindings for libkiln (GPU, KFD AQL, XDNA NPU,
unified zero-copy Hetero buffers, in-memory GFX11 assembler, and cleanroom
multi-target GFX11/AIE2P kernel compiler)."""

from __future__ import annotations

import ctypes as C
import errno
import hashlib
import os
import pathlib
import struct
from typing import Any, Dict, List, Optional, Sequence, Tuple, Union


class KilnError(OSError):
    """Raised when a kiln C API call returns a negative errno."""

    def __init__(self, op: str, rc: int) -> None:
        err = -rc if rc < 0 else rc
        super().__init__(err, f"{op} failed: {os.strerror(err)} ({rc})")


def _find_lib(name: str, lib_dir: Optional[str] = None) -> C.CDLL:
    candidates = []
    if lib_dir:
        candidates.append(pathlib.Path(lib_dir) / name)
    env_dir = os.environ.get("KILN_LIB_DIR")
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
        ("columns", C.c_uint32),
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
        self.kfd = _find_lib("libkiln_kfd.so", lib_dir)
        self.gpu = _find_lib("libkiln_gpu.so", lib_dir)
        self.npu = _find_lib("libkiln_npu.so", lib_dir)
        self.asm = _find_lib("libkiln_asm.so", lib_dir)
        self.ir = _find_lib("libkiln_ir.so", lib_dir)
        self.hetero = _find_lib("libkiln_hetero.so", lib_dir)
        self._bind()

    def _bind(self) -> None:
        h = self.hetero
        h.kiln_hetero_open.argtypes = [C.POINTER(C.c_void_p), C.c_char_p, C.c_char_p, C.c_uint32]
        h.kiln_hetero_open.restype = C.c_int
        h.kiln_hetero_close.argtypes = [C.c_void_p]
        h.kiln_hetero_gpu.argtypes = [C.c_void_p]
        h.kiln_hetero_gpu.restype = C.c_void_p
        h.kiln_hetero_npu.argtypes = [C.c_void_p]
        h.kiln_hetero_npu.restype = C.c_void_p
        h.kiln_hetero_buffer_alloc.argtypes = [C.c_void_p, C.c_size_t, C.c_uint32, C.POINTER(C.c_void_p)]
        h.kiln_hetero_buffer_alloc.restype = C.c_int
        h.kiln_hetero_buffer_free.argtypes = [C.c_void_p]
        h.kiln_hetero_buffer_host.argtypes = [C.c_void_p]
        h.kiln_hetero_buffer_host.restype = C.c_void_p
        h.kiln_hetero_buffer_size.argtypes = [C.c_void_p]
        h.kiln_hetero_buffer_size.restype = C.c_size_t
        h.kiln_hetero_buffer_gpu.argtypes = [C.c_void_p]
        h.kiln_hetero_buffer_gpu.restype = C.c_void_p
        h.kiln_hetero_buffer_npu.argtypes = [C.c_void_p]
        h.kiln_hetero_buffer_npu.restype = C.c_void_p
        h.kiln_hetero_buffer_gpu_address.argtypes = [C.c_void_p]
        h.kiln_hetero_buffer_gpu_address.restype = C.c_uint64
        h.kiln_hetero_buffer_npu_address.argtypes = [C.c_void_p]
        h.kiln_hetero_buffer_npu_address.restype = C.c_uint64
        h.kiln_hetero_npu_program_load.argtypes = [
            C.c_void_p, C.c_void_p, C.c_size_t, C.c_void_p, C.c_size_t,
            C.c_uint32, C.POINTER(C.c_void_p),
        ]
        h.kiln_hetero_npu_program_load.restype = C.c_int
        h.kiln_hetero_npu_program_free.argtypes = [C.c_void_p]
        h.kiln_hetero_npu_run.argtypes = [
            C.c_void_p, C.c_void_p, C.POINTER(C.c_void_p), C.c_size_t, C.c_uint32,
        ]
        h.kiln_hetero_npu_run.restype = C.c_int

        a = self.asm
        a.kiln_co_assemble_source.argtypes = [
            C.c_char_p, C.POINTER(C.c_void_p), C.POINTER(C.c_size_t), C.POINTER(_CoDiag),
        ]
        a.kiln_co_assemble_source.restype = C.c_int

        ir = self.ir
        ir.kiln_ir_compile_source_gpu.argtypes = [
            C.c_char_p, C.c_char_p, C.POINTER(C.c_void_p), C.POINTER(C.c_size_t),
            C.POINTER(C.c_void_p), C.POINTER(_IrDiag),
        ]
        ir.kiln_ir_compile_source_gpu.restype = C.c_int
        ir.kiln_ir_compile_source_gfx11.argtypes = [
            C.c_char_p, C.c_char_p, C.POINTER(C.c_void_p), C.POINTER(C.c_size_t),
            C.POINTER(C.c_void_p), C.POINTER(_IrDiag),
        ]
        ir.kiln_ir_compile_source_gfx11.restype = C.c_int
        ir.kiln_ir_compile_source_aie2p.argtypes = [
            C.c_char_p, C.POINTER(_IrAie2pOutput), C.POINTER(_IrDiag),
        ]
        ir.kiln_ir_compile_source_aie2p.restype = C.c_int
        ir.kiln_ir_free.argtypes = [C.c_void_p]
        ir.kiln_ir_aie2p_output_free.argtypes = [C.POINTER(_IrAie2pOutput)]

        g = self.gpu
        g.kiln_gpu_enumerate.argtypes = [C.c_void_p, C.c_uint32, C.POINTER(C.c_uint32)]
        g.kiln_gpu_enumerate.restype = C.c_int
        g.kiln_gpu_vendor.argtypes = [C.c_void_p]
        g.kiln_gpu_vendor.restype = C.c_int
        g.kiln_gpu_sm_version.argtypes = [C.c_void_p]
        g.kiln_gpu_sm_version.restype = C.c_uint32
        g.kiln_gpu_is_unified_memory.argtypes = [C.c_void_p]
        g.kiln_gpu_is_unified_memory.restype = C.c_int
        g.kiln_gpu_code_object_load.argtypes = [C.c_void_p, C.c_void_p, C.c_uint64, C.POINTER(C.c_void_p)]
        g.kiln_gpu_code_object_load.restype = C.c_int
        g.kiln_gpu_code_object_free.argtypes = [C.c_void_p]
        g.kiln_gpu_code_object_find_kernel.argtypes = [C.c_void_p, C.c_char_p]
        g.kiln_gpu_code_object_find_kernel.restype = C.c_int
        g.kiln_gpu_code_object_kernel_info.argtypes = [C.c_void_p, C.c_int, C.POINTER(_GpuKernelInfo)]
        g.kiln_gpu_code_object_kernel_info.restype = C.c_int
        g.kiln_gpu_code_object_kernel_arg_count.argtypes = [C.c_void_p, C.c_int]
        g.kiln_gpu_code_object_kernel_arg_count.restype = C.c_int
        g.kiln_gpu_code_object_kernel_arg_info.argtypes = [
            C.c_void_p, C.c_int, C.c_int, C.POINTER(_GpuKernelArg),
        ]
        g.kiln_gpu_code_object_kernel_arg_info.restype = C.c_int
        g.kiln_gpu_kernel_pack_kernarg.argtypes = [
            C.c_void_p, C.c_int, C.POINTER(_GpuKernelArgValue), C.c_uint32, C.c_void_p, C.c_uint64,
        ]
        g.kiln_gpu_kernel_pack_kernarg.restype = C.c_int
        g.kiln_gpu_launch_kernel.argtypes = [C.c_void_p, C.c_void_p, C.POINTER(_GpuKernel)]
        g.kiln_gpu_launch_kernel.restype = C.c_int
        g.kiln_gpu_launch_kernel_async.argtypes = [C.c_void_p, C.c_void_p, C.POINTER(_GpuKernel), C.c_int]
        g.kiln_gpu_launch_kernel_async.restype = C.c_int
        g.kiln_gpu_flush.argtypes = [C.c_void_p]
        g.kiln_gpu_flush.restype = C.c_int
        g.kiln_gpu_wait_idle.argtypes = [C.c_void_p, C.c_uint32]
        g.kiln_gpu_wait_idle.restype = C.c_int
        g.kiln_gpu_graph_begin.argtypes = [C.c_void_p, C.POINTER(C.c_void_p)]
        g.kiln_gpu_graph_begin.restype = C.c_int
        g.kiln_gpu_graph_end.argtypes = [C.c_void_p, C.c_void_p]
        g.kiln_gpu_graph_end.restype = C.c_int
        g.kiln_gpu_graph_replay.argtypes = [C.c_void_p, C.c_void_p]
        g.kiln_gpu_graph_replay.restype = C.c_int
        g.kiln_gpu_graph_count.argtypes = [C.c_void_p]
        g.kiln_gpu_graph_count.restype = C.c_uint32
        g.kiln_gpu_graph_destroy.argtypes = [C.c_void_p]
        g.kiln_gpu_graph_destroy.restype = None

        self.libc = C.CDLL(None)
        self.libc.free.argtypes = [C.c_void_p]


def assemble_gpu(source: str, lib_dir: Optional[str] = None) -> bytes:
    """Assemble GFX11 .kiln.s assembly directly into an AMDHSA ELF64 code object."""
    libs = _Libs(lib_dir)
    img = C.c_void_p()
    size = C.c_size_t()
    diag = _CoDiag()
    rc = libs.asm.kiln_co_assemble_source(source.encode("utf-8"), C.byref(img), C.byref(size), C.byref(diag))
    if rc != 0:
        msg = diag.message.decode("utf-8", errors="replace")
        raise RuntimeError(f"assemble_gpu failed at line {diag.line}: {msg} (rc={rc})")
    try:
        return C.string_at(img.value, size.value)
    finally:
        libs.libc.free(img)


def list_gpus(lib_dir: Optional[str] = None) -> List[str]:
    """Return up to 64 usable AMD (/dev/dri/renderD*) and NVIDIA (/dev/nvidia*) GPU paths."""
    libs = _Libs(lib_dir)
    buf = (C.c_char * 64 * 64)()
    count = C.c_uint32(0)
    rc = libs.gpu.kiln_gpu_enumerate(C.byref(buf), 64, C.byref(count))
    if rc != 0:
        raise KilnError(f"kiln_gpu_enumerate failed ({rc})", rc)
    n = min(count.value, 64)
    return [bytes(buf[i]).split(b"\x00", 1)[0].decode("utf-8", errors="replace") for i in range(n)]


def compile_gpu(
    source: str, target: str = "gfx1151", lib_dir: Optional[str] = None
) -> Tuple[bytes, str]:
    """Compile .kiln.k kernel source into (code object bytes, GPU asm/PTX text).
    Supports AMD RDNA3/3.5/4 (gfx1100..gfx1201), Instinct CDNA (gfx908..gfx950),
    and NVIDIA Blackwell / DGX Spark (sm_121, sm_121a, sm_120, sm_90, sm_89, sm_80)."""
    libs = _Libs(lib_dir)
    co = C.c_void_p()
    co_sz = C.c_size_t()
    asm_ptr = C.c_void_p()
    diag = _IrDiag()
    rc = libs.ir.kiln_ir_compile_source_gpu(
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
        libs.ir.kiln_ir_free(co)
        libs.ir.kiln_ir_free(asm_ptr)


def compile_npu(source: str, lib_dir: Optional[str] = None) -> Dict[str, Any]:
    """Compile .kiln.k kernel source into AIE2P PDI, insts.bin, placed MLIR, and core asm."""
    libs = _Libs(lib_dir)
    out = _IrAie2pOutput()
    diag = _IrDiag()
    rc = libs.ir.kiln_ir_compile_source_aie2p(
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
            "columns": int(out.columns),
        }
    finally:
        libs.ir.kiln_ir_aie2p_output_free(C.byref(out))


class HeteroBuffer:
    """Zero-copy memory buffer shared across CPU, AMD GPU, and AMD XDNA NPU."""

    def __init__(self, libs: _Libs, handle: C.c_void_p) -> None:
        self._libs = libs
        self._handle = handle
        self.size = int(libs.hetero.kiln_hetero_buffer_size(handle))
        self.gpu_address = int(libs.hetero.kiln_hetero_buffer_gpu_address(handle))
        self.npu_address = int(libs.hetero.kiln_hetero_buffer_npu_address(handle))
        host_ptr = libs.hetero.kiln_hetero_buffer_host(handle)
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
            self._libs.hetero.kiln_hetero_buffer_free(self._handle)
            self._handle = None

    def __enter__(self) -> "HeteroBuffer":
        return self

    def __exit__(self, *_args: Any) -> None:
        self.close()

    def __del__(self) -> None:
        self.close()


class GpuGraph:
    """Captured AQL GPU dispatch graph for zero-overhead repeated replay."""

    def __init__(self, hetero: "Hetero", libs: _Libs, handle: C.c_void_p) -> None:
        self._hetero: Optional[Hetero] = hetero
        self._libs = libs
        self._handle: Optional[C.c_void_p] = handle
        self._finalized = False
        self.pinned_code_objects: set[Tuple[int, bytes]] = set()

    @property
    def handle(self) -> Optional[C.c_void_p]:
        return self._handle

    @property
    def count(self) -> int:
        if not self._handle or not self._hetero:
            return 0
        return int(self._libs.gpu.kiln_gpu_graph_count(self._handle))

    def finalize(self) -> None:
        if not self._handle or not self._hetero:
            raise RuntimeError("GpuGraph has been closed")
        gpu = self._hetero.require_gpu()
        rc = self._libs.gpu.kiln_gpu_graph_end(gpu, self._handle)
        if rc != 0:
            self.close()
            raise KilnError("kiln_gpu_graph_end", rc)
        self._finalized = True

    def replay(self) -> None:
        if not self._handle or not self._hetero or not self._hetero.is_open:
            raise RuntimeError("GpuGraph or its parent Hetero context has been closed")
        if not self._finalized:
            raise RuntimeError("cannot replay GpuGraph before capture finishes")
        gpu = self._hetero.require_gpu()
        rc = self._libs.gpu.kiln_gpu_graph_replay(gpu, self._handle)
        if rc != 0:
            raise KilnError("kiln_gpu_graph_replay", rc)

    def close(self) -> None:
        if self._handle and self._hetero:
            self._libs.gpu.kiln_gpu_graph_destroy(self._handle)
            self._handle = None
            self.pinned_code_objects.clear()
            if self._hetero.capturing_graph is self:
                self._hetero.set_capturing_graph(None)
            self._hetero.untrack_graph(self)
            self._hetero = None

    def __del__(self) -> None:
        self.close()


class _GpuGraphCapture:
    """Context manager returned by Hetero.capture_graph()."""

    def __init__(self, hetero: "Hetero", libs: _Libs) -> None:
        self._hetero = hetero
        self._libs = libs
        self._graph: Optional[GpuGraph] = None

    def __enter__(self) -> GpuGraph:
        gpu = self._hetero.require_gpu()
        gh = C.c_void_p()
        rc = self._libs.gpu.kiln_gpu_graph_begin(gpu, C.byref(gh))
        if rc != 0:
            raise KilnError("kiln_gpu_graph_begin", rc)
        self._graph = GpuGraph(self._hetero, self._libs, gh)
        self._hetero.track_graph(self._graph)
        self._hetero.set_capturing_graph(self._graph)
        return self._graph

    def __exit__(self, exc_type: Any, exc_val: Any, exc_tb: Any) -> None:
        graph = self._graph
        self._graph = None
        if graph is None or not graph.handle:
            return
        if self._hetero.capturing_graph is graph:
            self._hetero.set_capturing_graph(None)
        if exc_type is not None:
            # CTO Condition 8: always abort capture on exception so gpu->capturing_graph never wedges.
            graph.close()
            return
        graph.finalize()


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
        max_cached_code_objects: int = 256,
    ) -> None:
        self._handle: Optional[C.c_void_p] = None
        self._co_cache: Dict[Tuple[int, bytes], C.c_void_p] = {}
        self._graphs: List[GpuGraph] = []
        self._capturing_graph: Optional[GpuGraph] = None
        self._max_co_cache = max(1, int(max_cached_code_objects))
        self._libs = _Libs(lib_dir)
        handle = C.c_void_p()
        rc = self._libs.hetero.kiln_hetero_open(
            C.byref(handle),
            gpu_node.encode() if gpu_node else None,
            npu_node.encode() if npu_node else None,
            flags,
        )
        if rc != 0:
            raise KilnError("kiln_hetero_open", rc)
        self._handle = handle

    @property
    def is_open(self) -> bool:
        return bool(self._handle)

    def track_graph(self, graph: GpuGraph) -> None:
        self._graphs.append(graph)

    @property
    def capturing_graph(self) -> Optional[GpuGraph]:
        return self._capturing_graph

    def set_capturing_graph(self, graph: Optional[GpuGraph]) -> None:
        self._capturing_graph = graph

    def untrack_graph(self, graph: GpuGraph) -> None:
        try:
            self._graphs.remove(graph)
        except ValueError:
            pass

    def require_gpu(self) -> C.c_void_p:
        if not self._handle:
            raise RuntimeError("Hetero context is closed")
        gpu = self._libs.hetero.kiln_hetero_gpu(self._handle)
        if not gpu:
            raise RuntimeError("GPU device is not open in this Hetero context")
        return gpu

    def _get_code_object(self, gpu: C.c_void_p, code_object: bytes) -> C.c_void_p:
        # Cache loaded GPU code objects by (len, sha256). Unpinned entries are evicted
        # in FIFO order once max_cached_code_objects is reached; entries pinned by live
        # GpuGraphs remain resident until their graphs close or clear_code_object_cache().
        key = (len(code_object), hashlib.sha256(code_object).digest())
        if self._capturing_graph is not None:
            self._capturing_graph.pinned_code_objects.add(key)
        cached = self._co_cache.get(key)
        if cached is not None:
            return cached
        if len(self._co_cache) >= self._max_co_cache:
            pinned = {k for g in self._graphs for k in g.pinned_code_objects}
            evict_key = next((k for k in self._co_cache if k not in pinned), None)
            if evict_key is not None:
                self.flush_gpu()
                self.wait_gpu()
                oldest_handle = self._co_cache.pop(evict_key)
                self._libs.gpu.kiln_gpu_code_object_free(oldest_handle)
        co_handle = C.c_void_p()
        rc = self._libs.gpu.kiln_gpu_code_object_load(
            gpu, code_object, len(code_object), C.byref(co_handle)
        )
        if rc != 0:
            raise KilnError("kiln_gpu_code_object_load", rc)
        self._co_cache[key] = co_handle
        return co_handle

    def _prepare_gpu_launch(
        self,
        gpu: C.c_void_p,
        code_object: bytes,
        kernel_name: str,
        args: Sequence[Union[HeteroBuffer, int, float]],
        grid: Tuple[int, int, int],
        workgroup: Tuple[int, int, int],
    ) -> Tuple[C.c_void_p, _GpuKernel, List[Any]]:
        co_handle = self._get_code_object(gpu, code_object)
        kidx = self._libs.gpu.kiln_gpu_code_object_find_kernel(
            co_handle, kernel_name.encode("utf-8")
        )
        if kidx == -errno.ENOENT:
            raise LookupError(f"kernel '{kernel_name}' not found in code object")
        if kidx < 0:
            raise KilnError(f"kiln_gpu_code_object_find_kernel({kernel_name})", kidx)

        kinfo = _GpuKernelInfo()
        rc = self._libs.gpu.kiln_gpu_code_object_kernel_info(co_handle, kidx, C.byref(kinfo))
        if rc != 0:
            raise KilnError("kiln_gpu_code_object_kernel_info", rc)

        arg_vals = (_GpuKernelArgValue * len(args))()
        keep_alive: List[Any] = []
        gpu_bufs: List[Any] = []
        arg_count = self._libs.gpu.kiln_gpu_code_object_kernel_arg_count(co_handle, kidx)
        if arg_count < 0:
            raise KilnError("kiln_gpu_code_object_kernel_arg_count", arg_count)
        if len(args) != arg_count:
            raise TypeError(f"kernel '{kernel_name}' expects {arg_count} args, got {len(args)}")
        for i, a in enumerate(args):
            if isinstance(a, HeteroBuffer):
                gbuf = self._libs.hetero.kiln_hetero_buffer_gpu(a.handle)
                arg_vals[i].buffer = gbuf
                arg_vals[i].data = None
                gpu_bufs.append(gbuf)
            elif isinstance(a, (int, float)):
                ainfo = _GpuKernelArg()
                info_rc = self._libs.gpu.kiln_gpu_code_object_kernel_arg_info(
                    co_handle, kidx, i, C.byref(ainfo)
                )
                if info_rc != 0:
                    raise KilnError("kiln_gpu_code_object_kernel_arg_info", info_rc)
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
        keep_alive.append(karg_buf)
        rc = self._libs.gpu.kiln_gpu_kernel_pack_kernarg(
            co_handle, kidx, arg_vals, len(args), karg_buf, len(karg_buf)
        )
        if rc != 0:
            raise KilnError("kiln_gpu_kernel_pack_kernarg", rc)

        buf_arr = (C.c_void_p * len(gpu_bufs))(*gpu_bufs) if gpu_bufs else None
        keep_alive.append(buf_arr)
        launch = _GpuKernel()
        launch.kernel_index = kidx
        launch.workgroup_size[:] = [int(workgroup[0]), int(workgroup[1]), int(workgroup[2])]
        launch.grid_workgroups[:] = [int(grid[0]), int(grid[1]), int(grid[2])]
        launch.kernarg = C.cast(karg_buf, C.c_void_p)
        launch.buffers = buf_arr
        launch.buffer_count = len(gpu_bufs)
        return co_handle, launch, keep_alive

    @property
    def has_gpu(self) -> bool:
        return bool(self._libs.hetero.kiln_hetero_gpu(self._handle))

    @property
    def has_npu(self) -> bool:
        return bool(self._libs.hetero.kiln_hetero_npu(self._handle))

    def alloc(self, size: int, flags: int = 0) -> HeteroBuffer:
        buf = C.c_void_p()
        rc = self._libs.hetero.kiln_hetero_buffer_alloc(self._handle, size, flags, C.byref(buf))
        if rc != 0:
            raise KilnError("kiln_hetero_buffer_alloc", rc)
        return HeteroBuffer(self._libs, buf)

    def run_gpu(
        self,
        code_object: bytes,
        kernel_name: str,
        args: Sequence[Union[HeteroBuffer, int, float]],
        grid: Tuple[int, int, int] = (1, 1, 1),
        workgroup: Tuple[int, int, int] = (64, 1, 1),
    ) -> None:
        """Load (cached) GFX11 ELF64 code object, pack kernargs via AMDGPU metadata, and launch."""
        gpu = self.require_gpu()
        co_handle, launch, _keep = self._prepare_gpu_launch(
            gpu, code_object, kernel_name, args, grid, workgroup
        )
        rc = self._libs.gpu.kiln_gpu_launch_kernel(gpu, co_handle, C.byref(launch))
        if rc != 0:
            raise KilnError("kiln_gpu_launch_kernel", rc)

    def run_gpu_async(
        self,
        code_object: bytes,
        kernel_name: str,
        args: Sequence[Union[HeteroBuffer, int, float]],
        grid: Tuple[int, int, int] = (1, 1, 1),
        workgroup: Tuple[int, int, int] = (64, 1, 1),
        with_barrier: bool = True,
    ) -> None:
        """Enqueue an asynchronous GPU kernel onto the persistent KFD AQL queue.

        The C runtime copies kernarg bytes into the GPU kernarg ring (and graph host
        staging memory during capture) synchronously before returning, so the ctypes
        staging buffers only need to outlive the C call.
        """
        gpu = self.require_gpu()
        co_handle, launch, _keep = self._prepare_gpu_launch(
            gpu, code_object, kernel_name, args, grid, workgroup
        )
        rc = self._libs.gpu.kiln_gpu_launch_kernel_async(
            gpu, co_handle, C.byref(launch), int(bool(with_barrier))
        )
        if rc != 0:
            raise KilnError("kiln_gpu_launch_kernel_async", rc)

    def flush_gpu(self) -> None:
        """Ring the persistent AQL queue doorbell to flush batched async dispatches."""
        gpu = self.require_gpu()
        rc = self._libs.gpu.kiln_gpu_flush(gpu)
        if rc != 0:
            raise KilnError("kiln_gpu_flush", rc)

    def wait_gpu(self, timeout_ms: int = 10000) -> None:
        """Wait for all enqueued async GPU kernels and graph replays to complete."""
        gpu = self.require_gpu()
        rc = self._libs.gpu.kiln_gpu_wait_idle(gpu, int(timeout_ms))
        if rc != 0:
            raise KilnError("kiln_gpu_wait_idle", rc)

    @property
    def cached_code_objects(self) -> int:
        """Number of GPU code objects currently cached on this Hetero context."""
        return len(self._co_cache)

    def clear_code_object_cache(self, timeout_ms: int = 10000) -> None:
        """Drain queued GPU work, close tracked graphs, and release cached GPU code objects.

        Captured GpuGraph instances hold device code VAs from cached code objects, so
        tracked graphs are closed before releasing the code objects.
        """
        if not self._co_cache and not self._graphs:
            return
        self.wait_gpu(timeout_ms=timeout_ms)
        for graph in list(self._graphs):
            graph.close()
        self._graphs.clear()
        for co_handle in self._co_cache.values():
            self._libs.gpu.kiln_gpu_code_object_free(co_handle)
        self._co_cache.clear()

    def capture_graph(self) -> _GpuGraphCapture:
        """Return a context manager capturing run_gpu_async() launches into a replayable GpuGraph."""
        return _GpuGraphCapture(self, self._libs)

    def run_npu(self, pdi: bytes, insts: bytes, buffers: Sequence[HeteroBuffer],
                columns: int = 1, timeout_ms: int = 10000) -> None:
        prog = C.c_void_p()
        rc = self._libs.hetero.kiln_hetero_npu_program_load(
            self._handle, pdi, len(pdi), insts, len(insts), columns, C.byref(prog),
        )
        if rc != 0:
            raise KilnError("kiln_hetero_npu_program_load", rc)
        try:
            arr = (C.c_void_p * len(buffers))(*[b.handle for b in buffers])
            rc = self._libs.hetero.kiln_hetero_npu_run(
                self._handle, prog, arr, len(buffers), timeout_ms,
            )
            if rc != 0:
                raise KilnError("kiln_hetero_npu_run", rc)
        finally:
            self._libs.hetero.kiln_hetero_npu_program_free(prog)

    def _close(self, ignore_errors: bool = False) -> None:
        if self._handle:
            # Drain GPU work before destroying tracked graphs, cached code objects, and hetero.
            gpu = self._libs.hetero.kiln_hetero_gpu(self._handle)
            if gpu:
                wait_rc = self._libs.gpu.kiln_gpu_wait_idle(gpu, 10000)
                if wait_rc != 0 and not ignore_errors:
                    raise KilnError("kiln_gpu_wait_idle", wait_rc)
            for graph in list(self._graphs):
                graph.close()
            self._graphs.clear()
            for co_handle in self._co_cache.values():
                self._libs.gpu.kiln_gpu_code_object_free(co_handle)
            self._co_cache.clear()
            self._libs.hetero.kiln_hetero_close(self._handle)
            self._handle = None

    def close(self) -> None:
        self._close(ignore_errors=False)

    def __enter__(self) -> "Hetero":
        return self

    def __exit__(self, exc_type: Any, _exc_val: Any, _exc_tb: Any) -> None:
        self._close(ignore_errors=exc_type is not None)

    def __del__(self) -> None:
        self._close(ignore_errors=True)


from .kernel import (  # noqa: E402
    CompiledKernel,
    ConstGlobal,
    Global,
    Lane,
    Uniform,
    barrier,
    bf16,
    f16,
    f16x16,
    f32,
    f32x4,
    f32x8,
    i8,
    i32,
    kernel,
    lane_id,
    shared,
    u8,
    u32,
    u32x4,
    u64,
    uniform_range,
    unroll,
    workgroup_id,
    workgroup_size,
)

__all__ = [
    "KilnError",
    "CompiledKernel",
    "ConstGlobal",
    "Global",
    "GpuGraph",
    "Hetero",
    "HeteroBuffer",
    "Lane",
    "Uniform",
    "assemble_gpu",
    "list_gpus",
    "barrier",
    "bf16",
    "compile_gpu",
    "compile_npu",
    "f16",
    "f16x16",
    "f32",
    "f32x4",
    "f32x8",
    "i8",
    "i32",
    "kernel",
    "lane_id",
    "shared",
    "u8",
    "u32",
    "u32x4",
    "u64",
    "uniform_range",
    "unroll",
    "workgroup_id",
    "workgroup_size",
]
