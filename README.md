# amdoss

`amdoss` is a small, open-source C library for Linux systems with AMD GPUs and
AMD XDNA NPUs. It calls the public kernel driver UAPIs directly: AMDGPU through
libdrm_amdgpu and XDNA through the AMDXDNA DRM accelerator ABI. It does not
replace the kernel's `amdgpu` or `amdxdna` drivers, firmware, scheduler, or
memory manager.

The initial target is the AMD Ryzen AI Max / Strix Halo system used to develop
it: Radeon 8060S (`1002:1586`) and NPU (`1022:17f0`). The interfaces are
portable across compatible AMDGPU/XDNA kernel drivers.

## Build and test

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

The NPU smoke test opens `/dev/accel/accel0`, verifies the kernel-driver
identity, queries AIE/firmware resources, allocates, maps, synchronizes and
releases an AMDXDNA shared-memory buffer, then creates and destroys a hardware
context. It never submits a model or changes power mode. The GPU test opens a
render node and allocates, maps, writes, unmaps and releases a GTT buffer.
Access requires permission to the render/accel nodes (usually membership in
`render`).

## Scope

The NPU API includes direct buffer-object and hardware-context management plus
the public EXEC_CMD submission ABI. A valid command buffer is model-specific;
produce it with an open compiler such as MLIR-AIE or XRT tooling. The GPU API
adds device discovery, allocation and mapping. `amdoss_gpu_sdma_copy` validates
arguments but returns `-ENOTSUP` until an SDMA command stream and fence path
are validated for the target ASIC; mapped GTT buffers can be CPU-copied today.

## License

MIT. The vendored public AMDXDNA ABI header carries its upstream
`GPL-2.0 WITH Linux-syscall-note` license notice.
