# amdoss

`amdoss` is a small, open-source C library for Linux systems with AMD GPUs and
AMD XDNA NPUs. It calls the public kernel driver UAPIs directly: AMDGPU through
raw DRM ioctls and XDNA through the AMDXDNA DRM accelerator ABI. It does not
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

Tests that need an AMD GPU or XDNA NPU node return CTest's skip code (77) when
the device or its fixtures are absent, so the suite builds and runs on machines
without the hardware while still failing loudly on a real device error.

NPU contexts can request an explicit start column through
`amdoss_npu_context_create_at`, which validates that the column is a multiple
of four and that the requested width fits. `amdoss_npu_query_contexts` then
reports the driver's actual per-context placement and counters, which is the
authoritative view: the 2.23.0 aie2 scheduler ignores the requested column and
packs contexts onto a single partition.

The NPU smoke test opens `/dev/accel/accel0`, verifies the kernel-driver
identity, queries AIE/firmware resources, allocates, maps, synchronizes and
releases an AMDXDNA shared-memory buffer, then creates and destroys a hardware
context. The `npu-passthrough` test then loads an in-tree-built 880-byte PDI,
configures one CU, patches two DDR addresses, and verifies a 16 MiB NPU DMA
copy. The `npu-gemm` test runs an in-tree-built int16 64x64x64 matrix multiplication
and checks all 4096 results. The `npu-rmsnorm` test runs an in-tree-built bf16
128x1024 RMSNorm transformer layer. The `npu-softmax` test runs an in-tree-built bf16
softmax over 64 rows of 1024 values. Both check every output against a scalar
reference. The `npu-whole-array` test runs an 8-column int8 256x256x256 GEMM
whole-array design and checks every output, exercising a multi-column context.
Its bf16 sibling `npu-whole-array-bf16` checks a bf16 GEMM within bf16 tolerance.
`npu-whole-array-bf16-rect` runs a rectangular 512x2048x1024 bf16 whole-array
GEMM with B = identity and checks every output bit-for-bit against A.
The `npu-custom-kernel` test runs a kernel the build itself assembled and
packed with the in-repo NPU toolchain (`docs/kernel-toolchain.md`), a core
that adds 3 where every vendor image adds 1, and checks all 1,024 outputs.
The `npu-rope` test runs an 8-column bf16 rotary-position-embedding layer over
128 rows of 1024 features. The `npu-pipeline` test queues two RoPE commands on
one context before waiting, and checks each output against its own input. The
`npu-parallel` test runs two single-column vector_add jobs on two contexts at
the same time. With `-DAMDOSS_ENABLE_HANG_RECOVERY_TEST=ON`, an opt-in
`npu-recovery` test confirms a fresh context still runs after a firmware
timeout. The GPU test opens a
render node discovered on the DRM bus, allocates GTT and VRAM buffers, and
verifies actual SDMA 6.0 copies both within GTT and through VRAM. The GPU
dispatch test runs a vector-add shader over 100,003 elements on the compute
queue, checks every result, and checks that nothing is written past the end.
Access requires permission to the render/accel nodes (usually membership in
`render`).

## Scope

The NPU API includes direct buffer-object and hardware-context management plus
the public EXEC_CMD submission ABI. Before executable commands, call
`amdoss_npu_context_configure` with DEVICE buffers containing the compiled
PDIs and their CU function IDs. The API synchronizes each PDI and submits the
KMQ CU configuration. Keep those buffers alive until context destruction.
The ioctl layout and failure paths are tested without hardware. PDI loading
has also passed on this Strix Halo system using the locally compiled MLIR-AIE
one-column passthrough PDI (880 bytes). The matching 16 MiB passthrough workload also passes end to end.
`amdoss_npu_context_attach_debug_buffer` and
`amdoss_npu_context_detach_debug_buffer` expose the
`DRM_AMDXDNA_HWCTX_ASSIGN_DBG_BUF`/`REMOVE_DBG_BUF` config: the aie2 driver
forwards an `MSG_OP_CONFIG_DEBUG_BO` firmware request registering a DEVICE BO as
the context's coredump/log region. The driver refuses a BO already owned by
another context with `-EBUSY` and an unattached BO with `-EINVAL`; both paths
are checked on hardware by `npu-debug-buffer`.
To load a compatible one-column PDI without submitting instructions:

```sh
./build/amdoss-npu-load-pdi /path/to/main.pdi
```

This example loads code onto the NPU and releases the context afterwards; it
is an explicit hardware operation, not a general-purpose PDI validator. The
compiled PDI is external to this repository. See
[hardware validation](docs/hardware-validation.md) for artifact provenance.

A valid command buffer is model-specific;
produce instructions with an open compiler such as MLIR-AIE. Use
`amdoss_npu_command_build_npu` to encode the ERT_START_NPU descriptor with a
DEVICE instruction buffer and the kernel's register-map arguments (up to 35
words on this ABI). Synchronize inputs before submission; keep all command,
instruction and argument buffers alive until completion. This helper encodes
the packet. Use `amdoss_npu_transaction_resolve_ddr_patches` to fold the
legacy XRT DDR_PATCH operations into their preceding BLOCKWRITEs before
copying an instruction stream to a DEVICE buffer. It validates the whole
transaction and only supports the observed, zero-action legacy format.
Its packet layout has ABI tests and has completed the passthrough workload.
`amdoss_npu_command_state` reports the terminal ERT state, and
`amdoss_npu_command_chain_build` encodes the public ERT_CMD_CHAIN packet so
several ERT_START_NPU command BOs run in order from one submission, with one
sequence number and one fence.
`amdoss_npu_last_async_error` reads the firmware's cached XRT error record when
one exists, decoding its ErrorNum, Driver, Severity, Module and Class fields.
`amdoss_npu_query_contexts` enumerates every hardware context across all
clients via the driver's query ABI and reports each context's id, start column,
width, pid, and submission/completion counters.
`amdoss_npu_clocks` returns the MP-NPU and H clock rates,
`amdoss_npu_sensor` decodes the device's power sensor, and
`amdoss_npu_force_preempt_get`/`_set` and the frame-boundary pair read and write
the driver's preemption state (the setters are root-only).
`amdoss_npu_aie_version` reports the AIE array's hardware version, and
`amdoss_npu_aie_status` dumps the live AIE column status, sizing the firmware
buffer by probing because no query reports it in advance.
`amdoss_npu_telemetry` returns the firmware telemetry blob (header, context-id
map, and firmware data); it needs root.
`amdoss_npu_bo_usage` reports the buffer-object bytes accounted to a process,
split into total, driver-internal, and device-heap usage.
`amdoss_npu_fw_channel_state` reads the firmware log/trace channel state
(enabled, log level or trace categories, and record format version),
`amdoss_npu_fw_channel_set` enables or disables a channel (root-only), and
`amdoss_npu_fw_channel_read` drains new records with a resumable read offset
(needs CAP_SYS_ADMIN).
The GPU API
adds device discovery, allocation, mapping, and a fenced SDMA 6.0 linear copy
path for the current Strix Halo GPU. `amdoss_gpu_copy` chunks larger ranges
into the hardware's 4 MiB packets. It rejects other SDMA packet ABIs rather
than submit an incompatible command stream.
`amdoss_gpu_fill` writes a 32-bit pattern across a buffer range with the SDMA
6.0 constant-fill packet, chunked at the same 4 MiB limit.
`amdoss_npu_buffer_export_fd` exports an NPU buffer as a dma-buf and
`amdoss_gpu_buffer_import_dmabuf` imports it as a GPU buffer; the reverse
works too, with `amdoss_gpu_buffer_export_dmabuf` and
`amdoss_npu_buffer_import_fd` moving a GPU allocation into the NPU address
space. The same memory is addressable by both devices with no copy in either
direction, and an imported GPU buffer can be passed straight to an NPU kernel
as an operand (`tests/gpu_npu_pipeline.c` runs GPU data through the AIE cores
and back).
`amdoss_gpu_firmware_version` reports the kernel's firmware words for the GFX
ME/PFP/MEC/RLC, SDMA and SMC blocks, and `amdoss_gpu_ip_count`/
`amdoss_gpu_ip_info` inventory the hardware IP blocks with their version and
usable-ring count, straight from the `AMDGPU_INFO` queries.
`amdoss_gpu_sensor` reads a live AMDGPU sensor (GFX/memory clocks, temperature,
load, and power rails), and `amdoss_gpu_max_ibs` reports the kernel's per-gang
indirect-buffer limit.

Every GPU buffer gets a fixed GPU virtual address, returned by
`amdoss_gpu_buffer_address`. `amdoss_gpu_dispatch` runs wave32 GFX11 machine
code on compute ring 0: it programs the compute registers through PM4
`SET_SH_REG` packets, passes up to 16 dwords of user data in SGPRs, launches
with `DISPATCH_DIRECT`, and waits for the fence. Shaders can be assembled with
`llvm-mc -triple=amdgcn-amd-amdhsa -mcpu=gfx1151`.

`amdoss_gpu_code_object_load` also loads a compiled AMDHSA code object (clang
`-target amdgcn-amd-amdhsa` plus `ld.lld -shared`) without linking any HSA
runtime: it parses the ELF sections and the 64-byte kernel descriptors, copies
the code and read-only data into GPU memory, and applies the object's
relocations. `amdoss_gpu_launch_kernel` then launches a named kernel with a
kernarg segment, which is copied into a GTT buffer and passed to the shader in
the first user SGPR pair. `amdoss_gpu_code_object_kernel_arg_info` recovers the
formal parameters from the object's `NT_AMDGPU_METADATA` note, so
`amdoss_gpu_kernel_pack_kernarg` can build the segment from global-buffer and
by-value arguments instead of a hand-assembled byte layout. It does not yet
set up scratch memory or run on non-GFX11 GPUs.
The launcher follows the AMDHSA system-SGPR order for the dispatch and queue
pointers, dispatch id, flat-scratch init and private segment size, and uses the
kernel's own `COMPUTE_PGM_RSRC1/2/3` and wavefront size. Kernels whose
descriptors ask for scratch memory, a private segment buffer, or a preloaded
kernarg are refused with `-ENOTSUP` instead of being launched with a wrong
register map or a queue hang.

## KFD AQL queues

The render-node path above submits prebuilt PM4 through the kernel's command
submission ioctl. That ioctl cannot program a VMID's private (scratch)
aperture, which is why kernels with scratch are refused there. `amdoss_kfd`
uses the KFD ABI instead: `/dev/kfd` assigns the process a VMID, programs
`SH_MEM_BASES`, and maps a userspace AQL queue onto the MEC. The queue shares
the render node's VM, so buffers from `amdoss_gpu_buffer_alloc` and loaded
code objects are addressable by an AQL dispatch unchanged.

`amdoss_kfd_queue_create` allocates the ring, an `amd_queue_t` control block
(KFD's read and write pointers point at its `read_dispatch_id` and
`write_dispatch_id` fields, and the CP locates the block as the read pointer
minus 128), an EOP buffer, the CWSR area and a user-kind completion signal.
The signal's `kind` is at offset 0 and its `value` at offset 8.
`amdoss_kfd_dispatch` writes one 64-byte kernel-dispatch packet, rings the
doorbell and waits on the completion signal. Dispatch dimensions go in the
packet `setup` field as a count of 1, 2 or 3, the encoding ROCR uses.

Scratch is programmed the way ROCR does for GFX11: 8-byte per-thread alignment,
32-lane waves, one wave slot set per compute unit, a scratch resource
descriptor and `COMPUTE_TMPRING_SIZE` written into `amd_queue_t`.
`amdoss_kfd_dispatch` takes the kernel's private segment size per work-item
and sizes the scratch buffer to it.

```sh
ctest --test-dir build -R kfd --output-on-failure
```

## License

MIT. The vendored public AMDXDNA ABI header carries its upstream
`GPL-2.0 WITH Linux-syscall-note` license notice.

## NPU passthrough example

Build the shared library and supply the external artifacts described in
[hardware validation](docs/hardware-validation.md):

```sh
cmake -S . -B build -DBUILD_SHARED_LIBS=ON
cmake --build build
python3 examples/npu_passthrough.py build/libamdoss_npu.so /path/to/main.pdi /path/to/insts.bin
```

This example requires the exact recorded artifact hashes. It patches the two
DMA addresses, configures a CU, submits an ERT_START_NPU command, waits for its
fence, checks ERT completion, and compares all 16 MiB against the input. It is
an artifact-specific demonstration, not a general model loader. A timeout
still tears down the context before releasing its buffers.

## NPU compute example

`examples/npu_vector_add.py` runs the MLIR-AIE `vector_scalar_add` design on
the AIE cores rather than the DMA engines: each core reads 32-element tiles,
adds 1 and writes them back, and the script checks every computed value.

```sh
cd /path/to/mlir-aie/programming_examples/basic/vector_scalar_add
NPU2=1 make build/final.xclbin
aiecc.py --aie-generate-npu-insts --npu-insts-name=vsa_insts.bin \
    --no-compile-host --no-xchesscc --no-xbridge build/aie.mlir
python3 /path/to/amd-npu-oss/examples/npu_vector_add.py \
    /path/to/amd-npu-oss/build/libamdoss_npu.so \
    build/aie.mlir.prj/main.pdi build/vsa_insts.bin
```

Unlike the passthrough example this takes any npu2 design whose runtime
sequence has two buffer arguments, resolves its DDR patches through the
library, and verifies computed output instead of a byte-for-byte copy.

`examples/npu_compute.py` is the design-independent version. It reads the
number and order of external buffers from the instruction stream's own DDR
patch operations, so it is not tied to a fixed artifact, and it takes the
buffer sizes as `--buffers` (contiguous indices) or `--patches`
(explicit index=size pairs for designs that skip indices):

```sh
python3 examples/npu_compute.py build/libamdoss_npu.so \
    main.pdi insts.bin --buffers 4096,4096
```

It patches those addresses into the command stream, submits the register map
built from them, waits on the fence, and checks the buffer named by
`--output-index`. The runner also reads back the ERT command state and fails
unless it is `COMPLETE` (4), so a firmware timeout is never mistaken for a pass.
Three MLIR-AIE designs are verified end to end on the Strix
Halo NPU: `vector_scalar_add`, `vector_scalar_mul` (seeded through `--init`
and checked with `--expect-u16`), and the one-column `passthrough_dmas`
16 MiB copy (checked with `--expect-copy`).

`--columns N` requests an N-column hardware context so the runner can drive
whole-array designs. The bf16 LLM matmul from
`programming_examples/ml/llm_inference/matmul` occupies all 8 columns. Its
upstream build computed wrong values because it compiled the AIE2 microkernel
for the AIE2P NPU and had no L2-to-L1 tile transforms. With both fixed
(`tests/fixtures/llm_matmul_bf16.py`), the `npu-llm-matmul-bf16` CTest checks
every 512x512x512 output bit for bit against a host model of its bf16
accumulation, and `tools/probe_matmul.py --exact-ktile 64` checks the same at
1024x1024x1024 and 2048x4096x1024. The
`npu-rmsnorm` and `npu-rope` layers are fully verified because their layouts
are plain row-major.
The `npu-gemm-4096` CTest runs the whole-array int8 GEMM at 4096x4096x4096 on
all eight columns and checks the full int32 output with Freivalds' method plus
4096 exact samples; see [hardware validation](docs/hardware-validation.md).
The `npu-swiglu` CTest runs the LLaMA SwiGLU activation over 8192 bf16 elements
on eight columns and checks every output. The same design hangs the NPU when
built at the Makefile's default width of 11264, because that width does not
split into the kernel's fixed 1024-element lines on eight cores.
The `npu-chained` CTest runs RMSNorm and then softmax back to back on two
hardware contexts, with softmax reading the buffer RMSNorm wrote, so a
multi-layer subgraph moves through device memory without a host copy.
The `npu-cmd-chain` CTest chains three vector_scalar_add stages inside one
ERT_CMD_CHAIN submission, each stage reading the buffer the previous stage
wrote, so the firmware's in-order execution of a hardware command chain is
verified rather than sequential host submissions.
`npu-layer-chain` goes further and chains the RMSNorm and softmax designs as
two commands of one ERT_CMD_CHAIN job on a single context, so a real two-layer
subgraph runs as one fused hardware job.
`npu-attention-chain` fuses the rectangular bf16 GEMM into the softmax layer
the same way, running attention-shaped scores and their normalization as one
hardware job.
`npu-attention-full` completes the attention block: it chains the QK^T GEMM,
the softmax, and the PV GEMM as three commands of one ERT_CMD_CHAIN job on one
context, so a whole single-head attention pass runs as one fused hardware job.

## Large fixtures

Tests too large to embed as C arrays ship as binary files under `tests/fixtures/`
and are read by `tests/npu_fixture_file.h`. CTest sets
`AMDOSS_TEST_FIXTURES_DIR` for them, and running a test by hand can either set
that variable or run from the repository root.
