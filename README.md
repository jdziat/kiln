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
render node, allocates GTT buffers, and verifies an actual SDMA 6.0 copy
between them.
Access requires permission to the render/accel nodes (usually membership in
`render`).

## Scope

The NPU API includes direct buffer-object and hardware-context management plus
the public EXEC_CMD submission ABI. Before executable commands, call
`amdoss_npu_context_configure` with DEVICE buffers containing the compiled
PDIs and their CU function IDs. The API synchronizes each PDI and submits the
KMQ CU configuration. Keep those buffers alive until context destruction.
The ioctl layout and failure paths are tested without hardware; PDI loading
and workload execution have not yet been verified on the NPU.
A valid command buffer is model-specific;
produce instructions with an open compiler such as MLIR-AIE. Use
`amdoss_npu_command_build_npu` to encode the ERT_START_NPU descriptor with a
DEVICE instruction buffer and the kernel's register-map arguments (up to 35
words on this ABI). Synchronize inputs before submission; keep all command,
instruction and argument buffers alive until completion. This helper encodes
the packet; it does not resolve transaction DDR patches or validate compiled
instructions. Its packet layout has ABI tests but remains unverified through
an actual NPU workload. The GPU API
adds device discovery, allocation, mapping, and a fenced SDMA 6.0 linear copy
path for the current Strix Halo GPU. It rejects other SDMA packet ABIs rather
than submit an incompatible command stream.

## License

MIT. The vendored public AMDXDNA ABI header carries its upstream
`GPL-2.0 WITH Linux-syscall-note` license notice.
