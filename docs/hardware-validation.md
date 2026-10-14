# Hardware validation

## Every NPU image is built in this tree

The hardware tests no longer load vendor-built images. Each design they run
has its sources under `tests/npu_designs/<design>`: the placed physical IR
from aiecc and one assembly listing per distinct core program, written by
`amdoss-aie2p-objdump` from the vendor core ELF. `VENDOR` records where each
came from. `tools/npu/import_design.py` produced them and refused any design
whose in-repo rebuild was not byte-identical to the vendor `main.pdi`.

At build time `amdoss_add_npu_kernel` assembles every core with
`amdoss-aie2p-as`, writes the CDOs with `amdoss-npu-cdo`, packs the PDI with
`amdoss-npu-pdi`, and lowers the runtime sequence with `amdoss-npu-runtime`
and `amdoss-npu-insts`. The `npu-design-*` tests require each of the 15 PDIs
and 11 instruction streams to equal the checked-in vendor fixture byte for
byte, and the hardware tests run with `AMDOSS_TEST_REQUIRE_GENERATED=1`, so a
test fails instead of falling back to a fixture when the build did not
produce its image. The fixtures remain only as the comparison oracle.

| Design | Cores | Fixtures |
| --- | --- | --- |
| `llm_matmul_bf16` | 32 | `npu_llm_matmul_bf16` |
| `gemm_4096_i8` | 32 | `npu_gemm_4096_i8` |
| `attn_qk_bf16`, `attn_pv_bf16` | 32 each | `npu_attn_qk_bf16`, `npu_attn_pv_bf16` |
| `whole_array_bf16_rect` | 32 | `npu_whole_array_bf16_rect` |
| `whole_array_bf16`, `whole_array_i8` | 16 each | `npu_whole_array_bf16`, `npu_whole_array_i8` |
| `swiglu` | 8 | `npu_swiglu`, `npu_swiglu_hang` |
| `rmsnorm` | 8 | `npu_rmsnorm_bf16` |
| `softmax` | 4 | `npu_softmax` |
| `rope_bf16` | 4 | `npu_rope_bf16` |
| `gemm` | 1 | `npu_gemm` |
| `vector_add` | 1 | `npu_vector_add` |
| `passthrough` | 0 | `npu_passthrough` |

The core programs are vendor code in assembly form: this repository can
rebuild and run them, but they were compiled by LLVM-AIE from MLIR-AIE's
`mm.cc` and norm kernels. The from-scratch kernels in `tests/aie2p` are the
ones written for this toolchain.

## Strix Halo PDI loading

Observed on 2026-10-11, Linux `7.0.0-30-generic`, Ryzen AI Max+ 395,
AMDXDNA device `1022:17f0`, firmware `1.1.2.65`.

Command executed from this repository:

```sh
./build/amdoss-npu-load-pdi \
  /home/jdziat/code/mlir-aie/programming_examples/basic/passthrough_dmas/build/aie.mlir.prj/main.pdi
```

Result (exit status 0):

```text
Configured one CU from 880-byte PDI
```

The library opened the accelerator, allocated and mapped a DEVICE BO, copied
the PDI into it, created a one-column KMQ hardware context, synchronized the
PDI, configured its CU, and destroyed the context. No XRT library was linked
by this example, and no instruction stream was submitted.

The external artifact's SHA-256 is
`9c06f5c66372ce174f79ef5bbff254acbe3b08c82fa13ef9c2b1eb60d9e0c214`.
Its adjacent MLIR specifies `npu2_1col`; the partition metadata specifies a
one-column image. The containing MLIR-AIE checkout's HEAD was
`045f9687854ab46eb95a4a7341e536f3f2fb2232`. This records the observed checkout,
not proof of the artifact's original build commit or reproducibility.

The ordinary test suite also passed all four tests after this load. This
evidence proves configuration of this particular PDI, not arbitrary PDI
compatibility, NPU inference, DMA correctness, or full driver completeness.

## NPU instruction execution

The matching `build/insts.bin` is 300 bytes, SHA-256
`8c61834aeccd4cc9270576c44a1927556c215ee2254cde49e6238c91fe8f88fb`.
The adjacent MLIR specifies 4194304 i32 elements (16 MiB) in each runtime
buffer. `examples/npu_passthrough.py` accepts only these exact artifact
hashes and resolves its two DDR_PATCH operations through
`amdoss_npu_transaction_resolve_ddr_patches` in userspace.

The first attempt failed during submission with EIO. Kernel journal evidence:
`aie2_map_host_buf: ... size 0x4000000`, followed by
`aie2_hwctx_start: Map host buffer failed, ret -22`. The host heap mapping was
not aligned to its required 64 MiB boundary. The installed open XDNA shim's
`buffer.cpp:bo_addr_align` confirms this requirement. Reserving and aligning
that VMA fixed the failure without changing drivers or module parameters.

After rebuilding the shared library, the example returned exit status zero:

```text
Submitted sequence 0
PASS: verified 16777216 bytes copied by NPU
```

Verification checks both the completion fence and ERT state 4, synchronizes
the output buffer, and compares every byte against a repeating 0..255 input
pattern. The output starts filled with 0xcd. This proves data movement for
this artifact, not general model inference or coverage of other AMD NPUs.

## GPU compute dispatch

Observed on 2026-10-11, Linux `7.0.0-30-generic`, Ryzen AI Max+ 395, Radeon
8060S (PCI `1002:1586`, 40 CU).

`tests/gpu_dispatch.c` runs a hand-written GFX11 wave32 shader over 100003
elements and checks every result plus an out-of-bounds guard. `tests/gpu_kernel.c`
compiles `tests/kernels/vadd.cl` with clang and `ld.lld` into an AMDHSA code
object, loads it with `amdoss_gpu_code_object_load`, launches it with
`amdoss_gpu_launch_kernel`, and checks all 100003 results.
`tests/gpu_multi_kernel.c` loads a two-kernel object, launches each kernel, and
checks both. Both tests build the kernarg segment from the code object's
`NT_AMDGPU_METADATA` note through `amdoss_gpu_kernel_pack_kernarg`, and check
that the recovered argument kinds, offsets, and sizes match the `.cl` source.
The note's `.max_flat_workgroup_size` is read into the kernel info and enforced
by the launcher; the kernel test checks that an oversized workgroup is refused.
`tests/gpu_local.c` loads `tests/kernels/local.cl`, a kernel with an LDS array
and a by-value argument, and dispatches it over 16 workgroups; the loader
reports the non-zero group segment size and the launcher programs it as
`COMPUTE_PGM_RSRC2.LDS_SIZE`. The same kernel source is also emitted as code
object version 4 and 5, and both are loaded and launched, so the descriptor
and metadata layouts for those versions are covered. `tests/gpu_grid2d.c`
launches a compiled kernel over a 16x256 two-dimensional grid and checks every
element, exercising the second workgroup-id SGPR. All thirteen tests passed,
and the GPU tests ran repeatedly without amdgpu faults or queue resets.

Command completion waits on a fence with a five-second bound, so a shader that
wedges the compute ring returns `-ETIMEDOUT` instead of blocking the process
forever. The kernel still resets the engine, and the driver reports the reset
when the fence signals with an error.

`tests/gpu_scratch_guard.c` loads a kernel compiled at `-O0` that spills into
scratch memory and checks that the launcher returns `-ENOTSUP` rather than
hanging the compute queue: the amdgpu compute CS path does not program the
queue-level scratch base.

This proves compute dispatch, code-object loading, and the scratch guard on
this GFX11 GPU, and automatic kernarg construction for kernels with global
buffer and by-value arguments. It does not prove scratch execution or
non-GFX11 support.

`tests/gpu_code_object.c` is a host-only test (no GPU required) for the loader's
AMDHSA target check and its argument handling. It confirms that the GFX11 ids
`0x41` through `0x47` plus `0x4a` are accepted and that other AMDGPU machine
ids, such as GFX9 `0x30` and GFX12 `0x50`, are reported as unsupported.

## GPU firmware and hardware IP inventory

Observed on 2026-10-12 on the same system. `amdoss_gpu_firmware_version`
wraps `AMDGPU_INFO_FW_VERSION`, and `amdoss_gpu_ip_count` and
`amdoss_gpu_ip_info` wrap the hardware IP count and `HW_IP_INFO` queries. The
`gpu-smoke` test reads the GFX ME, PFP, MEC, RLC, SDMA and SMC firmware
blocks and the GFX IP block:

```text
fw type 4: version 0x0000001d feature 0x00000023
fw type 5: version 0x00000027 feature 0x00000023
fw type 8: version 0x0000001a feature 0x00000023
fw type 7: version 0x11530502 feature 0x00000001
fw type 11: version 0x0000000e feature 0x0000003c
fw type 10: version 0x0a640600 feature 0x00000000
GFX IP 11.0, 1 rings
```

The test fails if no firmware block reports a version or the GFX IP block has
no usable rings. Versions are printed raw because each block packs its
`version` word differently; the test does not decode them into dotted fields.
The GFX IP reports version 11.0 with one usable ring, which matches the
single compute ring that the dispatch path submits to.

`amdoss_gpu_sensor` wraps `AMDGPU_INFO_SENSOR` and `amdoss_gpu_max_ibs` wraps
`AMDGPU_INFO_MAX_IBS`. `gpu-smoke` reads the shader clock, die temperature, and
average power, and requires the clock and temperature to land in a plausible
range; with the GPU idle they read, for example:

```text
sensors: 611 MHz GFX SCLK, 29000 mC, 7 mW; MAX_IBS 192
```

The temperature is in millidegrees and the power in milliwatts; the clock is
in MHz. `MAX_IBS` is the kernel's per-gang indirect-buffer limit (192 here),
which bounds how many buffers one submission may reference.

## GPU SDMA constant fill

Observed on 2026-10-12 on the same system. `amdoss_gpu_fill` submits an SDMA
6.0 `CONSTANT_FILL` packet (`op 11`) on DMA ring 0 and waits on its fence.
`tests/gpu_fill.c` fills 100000 dwords with `0xa5c3f00d`, checks every dword,
checks that a sentinel dword one past the range is untouched, fills a 16-byte
sub-range and checks the surrounding dwords, and confirms the validation
errors (unaligned offset or length, an oversize request, and a range past the
buffer end). All pass.

The packet's 2-bit `fillsize` field selects the fill width: 0 fills bytes, 1
fills 16-bit words, 2 fills 32-bit dwords, and 3 truncates. Only `fillsize` 2
reproduces the requested dword, so the wrapper pins it; the count field is a
byte count minus one, not a dword count, which a wrong guess makes visible
when all but the first output dword stay at the sentinel. The per-call limit
is the kernel's `fill_max_bytes`, 4 MiB, the same as the copy path.

## GPU/NPU shared dma-buf

Observed on 2026-10-12 on the same system. The amdxdna driver implements DRM
prime import and export, so an NPU buffer can be exported as a dma-buf and
imported into amdgpu. `amdoss_npu_buffer_export_fd` issues
`DRM_IOCTL_PRIME_HANDLE_TO_FD` on the shmem BO's GEM handle (the value
`AMDXDNA_CREATE_BO` returns); `amdoss_gpu_buffer_import_dmabuf` calls
`amdgpu_bo_import` with `amdgpu_bo_handle_type_dma_buf_fd` and maps the
result at a stable GPU virtual address.

`tests/gpu_npu_dmabuf.c` runs the whole path: the NPU allocates a 16 KiB
shmem buffer, exports it, and the GPU imports it; the GPU then fills all 4096
dwords with `0x7e57c0de` through SDMA and the NPU-side mapping is checked to
contain that pattern in every dword. Then the NPU writes `0x22222222` and the
GPU copies the shared buffer out through SDMA into a private GTT buffer, where
the same value is read back.

The reverse ownership is exercised in the same test. The GPU allocates a GTT
buffer, fills it with `0x12345678` through SDMA, and exports it as a dma-buf;
the NPU imports that fd with `DRM_IOCTL_PRIME_FD_TO_HANDLE`. The imported BO
exposes no device address until it is mapped in the process: `amdoss_npu_buffer_import_fd`
issues `AMDXDNA_GET_BO_INFO` to read the mmap offset, maps it, and re-queries so
`xdna_addr` reports the process virtual address the NPU programs under PASID
(`iommu_mode = PASID`). The mapping then reports all 4096 dwords, and the test
asserts the address is valid for use in commands. Both directions pass, and the
two devices address identical memory rather than a copy.

`tests/gpu_npu_pipeline.c` uses imported GPU memory as AIE kernel operands.
The GPU allocates a 1024-element input and an output buffer in GTT and exports
both; the NPU imports the fds and patches their NPU device addresses into the
`vector_scalar_add` instruction stream, submits the command on a one-column
context, and waits for ERT state 4. The GPU then copies the output buffer into
a private GTT buffer with SDMA and checks every element equals its input plus
one:

```text
PASS: GPU-produced data ran through the NPU AIE cores and back to the GPU with no host copy (1024 elements)
```

This proves an imported dma-buf is a valid NPU command argument (the driver
pins it as an argument BO) and that the AIE DMA reads and writes the GPU's
pages directly.

## NPU compute

Observed on 2026-10-11, Ryzen AI Max+ 395 (XDNA2, npu2).

The MLIR-AIE `vector_scalar_add` example was built for npu2 with `NPU2=1` and
its instruction stream generated with `--aie-generate-npu-insts`. Running it
through `examples/npu_vector_add.py` and the amdoss NPU library produced:

```text
Submitted sequence 0
PASS: NPU cores added 1 to all 1024 elements
```

The script resolves the design's two DDR address patches, configures one CU,
submits an ERT_START_NPU command with a two-buffer register map, waits for the
fence, checks ERT state 4, and compares every output element against input + 1.
This proves the AIE cores execute a compiled compute design through the
library; it does not prove general model inference.

The design-independent `examples/npu_compute.py` was then run against three
built designs on the same day. `vector_scalar_add` used `--buffers 4096,4096`
and reported 4096 output bytes changed. `vector_scalar_mul`, whose runtime
sequence is `memref<4096xi16>, memref<1xi32>, memref<4096xi16>` and whose patch
indices are `{0, 1, 2, 4}`, was run with
`--patches 0=8192,1=4,2=8192,4=64 --output-index 2`:

```text
PASS: NPU ran the design; 4096 output words are 0x6967
PASS: NPU ran the design; 4096 output words are 0xcdcd
```

The first run seeded the factor buffer with 3 and the 0xCD fill multiplied to
0x6967 across every output word; the second seeded it with 1 and left the fill
unchanged. The one-column `passthrough_dmas` design, whose runtime sequence is
three `memref<4194304xi32>` arguments and whose patch indices are `{0, 2}`, was
run with `--patches 0=16777216,2=16777216 --fill 0=0x5A --output-index 2
--expect-copy 0` and reported all 16777216 bytes copied from buffer 0.

The `npu-passthrough` CTest runs the in-tree build of `tests/npu_designs/passthrough`.
The generated image is byte-identical to
`programming_examples/basic/passthrough_dmas/build/aie.mlir.prj/main.pdi`
(SHA-256 `9c06f5c66372ce174f79ef5bbff254acbe3b08c82fa13ef9c2b1eb60d9e0c214`)
and `build/insts.bin`
(SHA-256 `8c61834aeccd4cc9270576c44a1927556c215ee2254cde49e6238c91fe8f88fb`).
It allocates 16 MiB SHMEM input, unused, and output buffers, fills the input
with a byte ramp, resolves the two DDR patches, submits one ERT_START_NPU
command, waits on the fence, confirms ERT completion, and compares all 16 MiB.

## NPU matrix multiplication

Observed on 2026-10-12 on the same system. An int16 64x64x64 GEMM was built
from `programming_examples/basic/matrix_multiplication/single_core` with
`--dev npu2 -M 64 -K 64 -N 64 -m 32 -k 32 -n 32 --dtype_in i16 --dtype_out
i32 --b-col-maj 0`, producing a 4144-byte PDI
(SHA-256 `74e92ff3beb339f98c82c37aa0bd514bf9d287469fd8b226c82dd8a375f0e3f8`)
and a 660-byte instruction stream with patch indices `{0, 1, 2}`
(SHA-256 `3ff55d6d05e4280bcd2fbca9ee82303224142c9333bd2e981cba1094ab25dfcc`).
The test runs the in-tree build of `tests/npu_designs/gemm`, and
`npu-design-npu_gemm-*` checks both outputs against these hashes.

The `npu-gemm` CTest fills A with `(i*K+j)%7+1` and B with `(i*N+j)%5+1`,
resolves the three DDR patches, submits the design through the amdoss NPU
library, waits on the fence, confirms ERT state 4, and compares all 4096
output elements against a scalar reference A*B (row-major, B row-major):

```text
Submitted sequence 0
PASS: verified 64x64x64 int16 GEMM on the NPU
```

This proves the NPU executes a compiled matrix-multiply design and that the
driver's buffer, patch, command, and submission paths deliver correct results
for it. It is still one fixed tile shape, not a general model loader or a
quantized transformer inference path.

## NPU RMSNorm layer

Observed on 2026-10-12 on the same system. The bf16 RMSNorm design
(128 rows x 1024 features, all 8 AIE columns) from
`programming_examples/ml/llm_inference/norms` was run through the amdoss NPU
library. Its 45760-byte PDI
(SHA-256 `e0faccf23cbd96682e21e57c60fc23503d0708aed0705e8784cb8f519482c36e`)
and 2288-byte instruction stream with patch indices `{0, 1}`
(SHA-256 `4104b0588a2b6009726b7aa415a575e983a135b5f12eb258222d72c969094a8d`)
are rebuilt from `tests/npu_designs/rmsnorm` and checked byte for byte.

The `npu-rmsnorm` CTest fills each row with values that bf16 represents exactly,
resolves the two DDR patches, requests an 8-column context, submits the design,
confirms ERT state 4, and compares every output against a scalar reference with
passband 1e-5:

```text
Submitted sequence 0
PASS: verified RMSNorm of 128x1024 bf16 values on the NPU (max abs error 0.014114)
```

Requesting fewer columns than the partition declares (`column_width` in
`main_aie_partition.json`) makes this design fail with ERT state 8 and no
output, which is why the test asks for all 8. This is the second verified
transformer layer through the driver, after the int16 GEMM, and shows the NPU
path handles a row-wise normalization kernel as well as matrix multiplication.
It is still a small hand-driven layer, not a full model loader or a quantized
transformer inference path.

## NPU softmax layer

Observed on 2026-10-12 on the same system. The bf16 softmax design from
`programming_examples/ml/llm_inference/softmax` treats the buffer as 64
independent rows of 1024 values on one AIE column. Its 15104-byte PDI
(SHA-256 `8452486129f6d33690c512e69431a4a74615b10ff27337e85b19a4a29fac74e2`)
and 300-byte instruction stream with patch indices `{0, 1}`
(SHA-256 `d50ff4dc0b78c8763f509626d53e58b5f1c6b08183a286ed7fdfe4335cbe52f7`)
are rebuilt from `tests/npu_designs/softmax` and checked byte for byte.

The `npu-softmax` CTest fills the input with values bf16 represents exactly,
submits the design, confirms ERT state 4, and compares every output against a
scalar softmax whose row sum is 1:

```text
Submitted sequence 0
PASS: verified softmax of 64 rows x 1024 bf16 values on the NPU (max abs error 0.000218355, worst row-sum error 0.0069464)
```

With the int16 GEMM and RMSNorm layers this makes three transformer-scale
operations that are verified end to end through the driver. They are still
hand-driven single layers with host-computed reference tensors, not a model
loader or a full quantized transformer inference path.

## NPU chained layers

Observed on 2026-10-12 on the same system. `tests/npu_chained.c` runs the
bf16 RMSNorm design and the bf16 softmax design back to back through the
driver with no host touch of the tensor between them. Two hardware contexts
are configured, one per design; RMSNorm reads the input shmem buffer and writes
a normalization buffer, and softmax reads that same normalization buffer as its
input and writes a third. The host only reads the final buffer to check it.

```text
PASS: RMSNorm then softmax chained over one shmem buffer on the NPU (max abs error 0.000152445)
```

The reference applies RMSNorm per row and then softmax to the first 64
normalized rows, matching the softmax design's 64-row tile, and every element
is within 5e-3 of the bf16 result.

Running this exposed a real defect. `amdoss_npu_buffer_create` read
`xdna_addr` from the create-time `AMDXDNA_GET_BO_INFO` response, which is
`UINT64_MAX` for a fresh shmem BO: under PASID the NPU programs the process
virtual address, and the kernel only reports it after the buffer is mapped. Any
design that resolved a patch against a shmem device address failed with
`-ERANGE`. The create path now re-queries `BO_INFO` after mapping (and falls
back to the mapping address) so both shmem and device BOs carry a usable
device address.

## NPU whole-array multi-column GEMM

Observed on 2026-10-12 on the same system. An int8 256x256x256 whole-array
design with a 64x64x64 microkernel was built for npu2 with
`whole_array.py --dev npu2 -M 256 -K 256 -N 256 -m 64 -k 64 -n 64 --n-aie-cols
4 --dtype_in i8`. Its partition declares `column_width: 8`, so the design needs
all eight AIE columns. The 64160-byte PDI and 1632-byte instruction stream with
patch indices `{0, 1, 2}` are stored as binary fixtures under `tests/fixtures/`
rather than embedded as C arrays:

```text
npu_whole_array_i8.pdi        bc9e2797a73992a8c98bb2dffc8896a3b57aba35500663c1f27653d21a6ba7b4
npu_whole_array_i8.insts.bin  d234b1dee707db02602c697fec252a70cc8a60cbbdf78fba80af2268e239a13c
```

The `npu-whole-array` CTest requests an 8-column context, fills A and B with
small integers, submits the design, confirms ERT state 4, and compares every
one of the 65536 int16 outputs against a scalar integer reference:

```text
Submitted sequence 0
PASS: verified 256x256x256 int8 GEMM on 8 NPU columns
```

This is the first multi-column design verified end to end through the driver.
Unlike the LLM-scale bf16 matmul, whose C buffer uses a design-specific tile
layout, this whole-array design stores C row-major, so the driver's output can
be checked exactly. It is still one hand-driven layer, not a model loader.

The same whole-array example was also built for bf16 (`--dtype_in bf16
--dtype_out bf16`, same 8-column partition) in `tests/fixtures/`:

```text
npu_whole_array_bf16.pdi        b14a59865e721da5670e6c2c04e22a4a1d7178238a33729c3571d3687a47822e
npu_whole_array_bf16.insts.bin  a5c146949ecfad247e89d1cf044f86f74597c4963fff00ad5a49e3462ff2d625
```

The `npu-whole-array-bf16` CTest does the same submission with bf16 A and B and
accepts results within bf16 accumulation tolerance:

```text
Submitted sequence 0
PASS: verified 256x256x256 bf16 GEMM on 8 NPU columns (max relative error 0.00731)
```

That gives the driver a verified matmul in both the int8 and bf16 data types the
LLM designs use. Both are single hand-driven layers, not a complete model.

The same bf16 whole-array example was then built at a rectangular LLM shape
(`-M 512 -K 2048 -N 1024 -m 64 -k 64 -n 64 --n-aie-cols 8 --dtype_in bf16`),
so the microkernel is exercised over K=2048 and a non-square 512x1024 output.
Its 219680-byte PDI and 4208-byte instruction stream carry patch indices
`{0, 1, 2}` with A, B, and C typed as bf16:

```text
npu_whole_array_bf16_rect.pdi        1b1141c15ede6dd94ffd0cba78ee8823b6550d7a84988f43e24b5b4276a38fe7
npu_whole_array_bf16_rect.insts.bin  244840578c90a2c64b016322ca738e44155051e0da8eb1884379437c002a48e8
```

The `npu-whole-array-bf16-rect` CTest drives this design with B = identity, so
the correct output is exactly A and every one of the 512x1024 bf16 outputs can
be compared bit-for-bit:

```text
PASS: 512x2048x1024 rectangular bf16 GEMM on 8 NPU columns returned A exactly with B = identity
```

Identity and all-ones B both return exact values (A, and K respectively), and a
single-impulse input produces the single expected nonzero, which confirms the
rectangular shape rather than only the square tile case. A dense A/B product
still differs from the float64 reference by bf16 accumulation error, whose
magnitude grows as expected with the reduction length rather than from a fixed
wrong output, so the design is correct at the value level even though the LLM
matmul xclbin in the design tree is not.

The same whole-array example was then built at full LLM scale
(`-M 4096 -K 4096 -N 4096 -m 64 -k 64 -n 64 --n-aie-cols 8 --dtype_in i8`,
int32 output). Its partition also declares `column_width: 8`. The 121888-byte
PDI and 33552-byte instruction stream carry patch indices `{0, 1, 2}` with the
three 16 MiB buffers typed as `memref<16777216xi8>` for A and B and
`memref<16777216xi32>` for C:

```text
npu_gemm_4096_i8.pdi        260567df41ce7c8e19fc8522e66ef3cd9a88d39578c26da0763445f5e3b0ca74
npu_gemm_4096_i8.insts.bin  6659c5bc6f1d34300769854b9696b43031d6078b735c02eee63635dd212000e4
```

A 4096^3 scalar reference is too slow to run inline, so `npu-gemm-4096` checks
every output with Freivalds' method: for random 64-bit vectors r drawn per
round, C*r must equal A*(B*r) modulo 2^64 for all 4096 rows. Any wrong output
entry survives a round with probability about 2^-64, and the test also computes
4096 randomly chosen and corner output entries exactly against a scalar
integer reference. It requests an 8-column context, confirms ERT state 4, and
reports the measured time:

```text
Submitted sequence 0
NPU time 0.022 s (6154.2 int8 GOPS including submit and fence wait)
PASS: verified 4096x4096x4096 int8 GEMM on 8 NPU columns (4096 exact samples, 3 Freivalds rounds)
```

This is the same design family as the 256^3 case, scaled to the full 4096
dimension, and it is the largest verified workload so far. Like the smaller
whole-array GEMM it is a single hand-driven layer with C stored row-major, not
a model loader, and the GOPS number includes submission and fence wait rather
than being a sustained-throughput measurement.

## NPU RoPE layer

The bf16 RoPE design from `programming_examples/ml/llm_inference/norms` was
built for npu2 with sequence length 128 and embedding dimension 1024. Its
partition declares `column_width: 8`. The 38640-byte PDI and 3216-byte
instruction stream with patch indices `{0, 1, 2}` are stored as binary fixtures:

```text
npu_rope_bf16.pdi        c313e21916a757b457e276f426af25a0bea68658ad673339f52c9a17e1e67813
npu_rope_bf16.insts.bin  1a0126d4e278f609ba4f223bd3323f6732d24496c2c67efa32f1a35faaa34f59
```

The design takes the input rows and a cos/sin LUT, both 128x1024 bf16, and
writes rotated rows to a third buffer. The `npu-rope` CTest supplies inputs and
LUT values that are exact in bf16, requests an 8-column context, confirms ERT
state 4, and compares every output against a scalar reference:

```text
PASS: verified RoPE of 128x1024 bf16 values on the NPU (max abs error 0.015625)
```

The reference mirrors the AIE bf16 vector unit by truncating each product and
the sum toward zero rather than using round-to-nearest-even, and the test
accepts a 0.25 absolute-error passband. With inputs and LUT values that are
exact in bf16 the hardware matches the reference within 0.015625. Feeding
round-to-nearest bf16 values instead leaves a 0.125 worst-case difference,
which is why the test uses exact inputs. This is the second transformer-layer
design verified end to end alongside RMSNorm, and it is still a hand-driven
layer rather than a model loader.

## NPU command pipelining

Observed on 2026-10-12 on the same system. The `npu-pipeline` CTest submits two
independent RoPE commands on a single NPU context before waiting on either
fence, using the same 8-column PDI and instruction fixtures as `npu-rope`. The
kernel returns distinct sequence numbers for the two jobs, and both commands
reach ERT state 4. Each output buffer is compared against a reference computed
from its own input, so a shared-state or cross-command contamination bug would
fail the test:

```text
PASS: 2 pipelined RoPE commands completed on one NPU context with distinct sequence numbers
```

This exercises queue depth and per-command fencing rather than the single
submit-and-wait the layer tests use.

## NPU hardware command chaining

Observed on 2026-10-12 on the same system. The `npu-cmd-chain` CTest packs
three ERT_START_NPU command BOs into one public `ERT_CMD_CHAIN` packet and
submits the chain as a single job. Each stage runs the same
`vector_scalar_add` design over 1024 u32 elements, and stage `s` reads the
buffer stage `s-1` wrote, so the final buffer equals the input plus three only
if the firmware ran all three commands in order. The test also checks that the
chain's `command_count` is honored (the whole chain carries one sequence
number and one fence) and that the chain reaches ERT state 4:

```text
PASS: 3 NPU commands ran in order from one ERT_CMD_CHAIN submission (sequence 0, 1024 elements)
```

The packet layout follows the kernel's `struct amdxdna_cmd_chain`: a header
with `count = 6 + 2*N` payload words, `command_count = N`, and N 64-bit command
BO handles starting after the six fixed words. This is the first test to
exercise the aie2 driver's `aie2_cmdlist_multi_execbuf` chain path, where the
driver resolves each handle as a `AMDXDNA_BO_SHARE` command BO and fills the
hardware command list. `npu-command-abi` and `npu-cmd-chain-abi` check the
single-command and chain encodings off hardware.

The `npu-layer-chain` CTest uses the same chain path to run two real
transformer layers as one job. It registers both the 8-column bf16 RMSNorm
design and the single-column bf16 softmax design as CUs on one context, chains
an RMSNorm command into a softmax command, and submits the chain once. Softmax
reads the buffer RMSNorm wrote, so the output only matches a reference that
applies RMSNorm then softmax if the firmware ran both commands, in order, from
the one submission:

```text
PASS: RMSNorm then softmax ran as one ERT_CMD_CHAIN job on one NPU context (max abs error 0.000152445)
```

The chain returns one sequence number and one fence for both layers, and the
driver's multi-execbuf path unifies the two commands into a single `count = 2`
hardware list. This is the first amdoss test to place two different designs on
one context and fuse a multi-layer subgraph into one hardware job.

The `npu-attention-chain` CTest extends the fused chain to a score-and-
normalize block: it registers the rectangular 512x2048x1024 bf16 GEMM and the
64x1024 bf16 softmax as two CUs on one context, chains GEMM into softmax, and
submits once. Softmax consumes the first 64 rows of the GEMM's 512x1024 score
buffer, so it only matches a reference that softmaxes the GEMM's own output if
the firmware ran both commands in order:

```text
PASS: bf16 GEMM then softmax ran as one ERT_CMD_CHAIN job on one NPU context (max abs error 6.0495e-05)
```

The reference softmaxes the on-device GEMM result rather than a host-computed
product, which isolates the fusion and shows the second command read the first
command's output. A deterministic small-integer A and B make the scores
reproducible. QK^T-shaped scores and their softmax now run in one hardware job;
the next subsection adds the value projection to complete the block.

### Full single-head attention block

The `npu-attention-full` CTest closes the block by adding the value projection.
It registers three designs as three CUs on one context: a 64x2048x1024 bf16 QK
GEMM, the 64x1024 bf16 softmax, and a 64x1024x1024 bf16 PV GEMM. All three are
chained as three commands inside a single `ERT_CMD_CHAIN` submission, so QK^T,
softmax, and PV run in order without a host round trip between stages:

```text
PASS: full attention block (QK GEMM, softmax, PV GEMM) ran as one ERT_CMD_CHAIN job on one NPU context (softmax max abs err 6.05e-05, score max rel err 0.05274)
```

Q and K are scaled by 1/16, an exact power of two in bf16 that stands in for
1/sqrt(d_k). The test checks two independent things: the softmax output against
a scalar reference softmax of the scores the QK GEMM itself produced (max abs
error 6.05e-05), and the raw QK scores against a float reference product (max
relative error 5.3%), which is the expected bf16 accumulation error for this
contraction. V is the identity, so PV must reproduce the softmax probabilities
bit-for-bit and the PV stage is verified end to end. QK and PV both run as
exact-identity-checked whole-array GEMMs; the fixtures ship as
`tests/fixtures/npu_attn_qk_bf16.{pdi,insts.bin}` (pdi sha256
`09a84810ea7fa8006817b6e6531d085231b1f67467eb0e97cdc687d543c14434`, insts sha256
`4f66b8ad755f55ff97a54b3ab36914602ed7487f93573d7abfa3301cb79b8e8e`) and
`tests/fixtures/npu_attn_pv_bf16.{pdi,insts.bin}` (pdi sha256
`99492d7f33511e6aedc830d85e87bde8367312fa584cac4fb0f5d9f90875c99c`, insts sha256
`4105d3c9ac5226aa472f0f9fffcfa7203240f3c11ff1d7fe0cbf5dc31bb5997d`). A whole
single-head attention pass now runs as one fused hardware job.

## NPU concurrent hardware contexts

Observed on 2026-10-12 on the same system. The `npu-parallel` CTest creates two
hardware contexts, configures both with the same single-column
`vector_scalar_add` PDI, and submits one job per context before waiting on
either fence. Both commands reach ERT state 4, and each output equals only its
own input plus one:

```text
PASS: 2 concurrent NPU contexts each completed their own vector_scalar_add job
```

Sequence numbers are per-context on this ABI, so both jobs report sequence 0;
the test does not treat that as sharing. This is what makes `npu-pipeline` and
`npu-parallel` different: the first queues commands on one context, the second
runs two contexts at once.

The two contexts are created with `amdoss_npu_context_create_at`, requesting
columns 0 and 4: `amdoss` validates that a requested start column is a multiple
of four and that the width fits, rejecting other values with `-EINVAL` before
submitting anything. On hardware, `create_at(4, 4)`, `create_at(4, 0)`,
`create_at(8, 0)` and `create_at(2, 0)` are accepted, while `create_at(4, 2)`,
`create_at(4, 5)` and `create_at(8, 4)` return `-EINVAL`, and a single-column job
requesting column 4 completes with ERT state 4 and correct output.

Requesting a start column does not by itself force the kernel to place the two
contexts on disjoint tiles. Under the 2.23.0 aie2 scheduler the request is
inert: `user_start_col` is only honored on the aie4/ve2 path
(`ve2_mgmt.c`), while the aie2 runqueue derives partitions purely from context
width. The debugfs `ctx_rq` node shows the real placement after both contexts
exist:

```text
Start column 0
Total columns 8
Number of partitions 1
Max cols 8
ctx.<pid>.1 status 0 pending 0
ctx.<pid>.2 status 0 pending 0
Part [0, 7]:
  Max hwctx 16
```

So both single-column contexts share one 8-column partition on this driver,
and `amdoss_npu_query_contexts` reports each as `start_col=0 num_col=8`. The
concurrency in `npu-parallel` is two independent hardware contexts sharing the
partition (each with its own command queue and fence), not two partitioned
tiles. The ABI test pins the ioctl shape and the pre-submit validation; the
placement itself is whatever the kernel reports.

## NPU hardware-context query

Observed on 2026-10-12 on the same system. `amdoss_npu_query_contexts` issues
`DRM_IOCTL_AMDXDNA_GET_INFO` with `param=DRM_AMDXDNA_QUERY_HW_CONTEXTS` and
decodes the driver's `struct amdxdna_drm_query_hwctx` records. The kernel
iterates every client and hardware context, copies the records that fit, and
sets `buffer_size` to the total number of bytes needed. `amdoss` maps a
`-EINVAL` overflow to `-ENOSPC` and fills in the required count; a null buffer
with a zero count returns the count directly.

The `npu-smoke` test discovers the (empty) initial count, creates one context,
and confirms it enumerates with this process's pid. The `npu-parallel` test
queries after both contexts have run one command each and checks the per-context
counters:

```text
hw-context query lists both contexts for pid 3696265 with 1/1 submission/completion counters
```

On this system the two contexts both report `start_col=0 num_col=8` (one shared
8-column partition, matching debugfs above); the test checks identity, pid, and
counters rather than assuming the requested columns. `command_submissions` and
`command_completions` are the kernel's per-context tallies and reach 1/1 after
one submitted-and-waited command. `migrations`, `preemptions` and `errors` are
zero, as the 2.23.0 ABI leaves them reserved. The query is exercised without
hardware by the `npu-config-abi` test, which substitutes its own ioctl to pin
the record layout and the `-ENOSPC`/discovery/error paths.

### NPU context debug buffer

Observed on 2026-10-12 on the same system. The aie2 driver implements
`DRM_AMDXDNA_HWCTX_ASSIGN_DBG_BUF` and `DRM_AMDXDNA_HWCTX_REMOVE_DBG_BUF`, the
config types the older wrapper never called. Assigning a DEVICE BO to a context
runs `amdxdna_gem_set_assigned_ctx` and submits `OP_REG_DEBUG_BO`, which the
driver turns into an `MSG_OP_CONFIG_DEBUG_BO` firmware request carrying the
buffer's offset and size relative to the shared heap. That is the registration
the firmware uses for the per-context coredump/log region. The `npu-debug-
buffer` test drives the whole path on hardware:

```text
PASS: attached and detached a device debug buffer on NPU context 1
```

The test also pins the two refusal paths the driver enforces before any
firmware request: assigning a BO that another context already owns returns
`-EBUSY` from `amdxdna_gem_set_assigned_ctx`, and detaching a BO the context
does not own returns `-EINVAL` from `aie2_ctx_detach_debug_bo`. `amdoss` only
mirrors the driver, so a device or firmware that does not implement the config
returning `-EOPNOTSUPP` is reported as a skip rather than a failure. This is a
live registration, not a coredump read: making the firmware dump the registered
region into a caller buffer still needs the AIE coredump path, which the shipped
1.1.2 firmware does not gate open.

## NPU clocks, power sensor, and preemption state

Observed on 2026-10-12 on the same system. Three more public `GET_INFO`
queries are now exposed. `amdoss_npu_clocks` decodes
`DRM_AMDXDNA_QUERY_CLOCK_METADATA` into the MP-NPU and H clock names and rates;
`amdoss_npu_sensor` decodes `DRM_AMDXDNA_QUERY_SENSORS`; and
`amdoss_npu_force_preempt_get`/`_set` plus the frame-boundary pair read and
write `DRM_AMDXDNA_GET_*_PREEMPT_STATE` and `DRM_AMDXDNA_SET_*_PREEMPT`. The
`npu-smoke` test runs all of them on hardware:

```text
clocks: MP-NPU Clock 1267 MHz, H Clock 1800 MHz
sensor: Total Power = 4294967295 mW (unitm -3, type 0)
force preempt 0; set needs root, skipped toggle
frame boundary preempt 0
```

The two clock rates are live (1267 MHz for MP-NPU, 1800 MHz for H here). The
sensor claim is narrower: this 2.23.0 driver hard-codes a single `Total Power`
sensor whose `input` is the `0xffffffff` "unknown" sentinel rather than a real
milliwatt reading, so the value is reported as the driver provides it and not
treated as a live power measurement.

`DRM_IOCTL_AMDXDNA_SET_STATE` is `DRM_ROOT_ONLY` in the driver. Without root the
get paths succeed but the setters return `-EACCES`, and the smoke test prints
that it skipped the toggle. Running the same test with `sudo` restores the
state it changes:

```text
force preempt 0, toggled to 1 and restored as root
```

The `npu-config-abi` test wraps `GET_INFO` and `SET_STATE` to pin the record
layouts (static asserts against `struct amdxdna_drm_query_sensor`,
`struct amdxdna_drm_query_clock_metadata`, and the clock entries) and to check
that the setters carry the requested param and a packed
`struct amdxdna_drm_attribute_state`.

## NPU AIE version and array status

Observed on 2026-10-12 on the same system. `amdoss_npu_aie_version` reads
`DRM_AMDXDNA_QUERY_AIE_VERSION`, the AIE array's hardware version, which is
separate from the firmware version. `amdoss_npu_aie_status` reads
`DRM_AMDXDNA_QUERY_AIE_STATUS`, which asks the firmware to dump the state of
active AIE columns into a caller buffer. The `npu-smoke` test runs both:

```text
AIE hardware version 1.1
AIE status: 16384 bytes, cols_filled=0xffffffff
```

No other query reports how large the status dump will be. The driver rejects
a buffer smaller than `cols * col_size` (8 x 504 = 4032 bytes here), and the
firmware then rejects one smaller than its own response, both with `-EINVAL`.
Sweeping sizes as root with no connected context, every size up to 8128 bytes
fails and 8192 is the first that succeeds; with a context created, 8192 fails
and 16384 succeeds. `amdoss_npu_aie_status` therefore probes by doubling
from 4096 bytes when given a null buffer, and when a supplied buffer is too
small it returns `-ENOSPC` with a size that works. That size may be larger than
the true minimum. The query is not root-only.

The `cols_filled` value needs care. The driver builds it by ORing
`GENMASK(start_col + num_col - 1, start_col)` over every context. A context
that has been created but not yet connected to a partition has `num_col = 0`,
so that mask underflows to `0xffffffff`. That explains the all-ones value
above: the smoke test's context has not run a command yet. The bitmap is
reported as the driver produces it; callers must not read it as "32 columns
active" on an 8-column array.

The `npu-config-abi` test mocks a driver that needs 8192 bytes, then checks
that discovery returns 8192, that a 4096-byte buffer returns `-ENOSPC` with
8192, and that a full buffer receives the data and the column bitmap.

## NPU firmware telemetry

Observed on 2026-10-12 on the same system. `amdoss_npu_telemetry` issues
`DRM_AMDXDNA_QUERY_TELEMETRY` and returns the driver's buffer verbatim: a
`struct amdxdna_drm_query_telemetry_header` (16 bytes), a `4*map_num_elements`
context-id map, and then the firmware data. On this system it returns a
header-only blob with interface version 1.1 and a 16-entry map:

```text
telemetry: 80 bytes, interface 1.1, type 0, 16 map entries
```

Sweeping sizes shows the driver accepts a size in
`[16 + 4*map_num_elements, 16 + 4*map_num_elements + 8192]` and rejects
anything outside it with `-EINVAL`; with no context connected the firmware
response is empty, so the blob is just the 80-byte header plus map. A null
buffer probes for a working size, and a supplied buffer outside the window
returns `-ENOSPC` with the nearest window bound. The header `map_num_elements`
is the driver's `hwctx_limit` (16 here), not the number of live contexts.

`QUERY_TELEMETRY` requires `CAP_SYS_ADMIN`. A normal user gets `-EPERM`, and
the `npu-smoke` test prints `telemetry: needs root, skipped`; running it with
`sudo` performs the query. The `npu-config-abi` test mocks a driver that
reports a 3-entry map and enforces the same window, checking the discovery,
both `-ENOSPC` bounds, the successful decode, and that a nonzero `type` is
passed through and rejected.

## NPU buffer-object accounting and firmware log channels

Observed on 2026-10-12 on the same system. `amdoss_npu_bo_usage` issues
`DRM_AMDXDNA_BO_USAGE`, a `GET_ARRAY` query that sums the buffer objects
accounted to one pid across every client that process has open on the device.
A process with no context that allocates one 1 MiB shared BO reads back
`total 1048576, internal 0, heap 0`. The `npu-smoke` test, which has a
connected context and its DEVICE allocations, reads:

```text
bo usage: 67108864 total, 67108864 internal, 16384 heap bytes
```

The 64 MiB total is the DEVICE_HEAP the driver allocates for the context,
which counts as internal; `heap` is the bytes handed out from that heap. The
kernel rejects `pid == 0` with `-EINVAL`; the wrapper rejects it before the
ioctl. A pid with no client on the device returns zeroed counters, not an
error.

The firmware log and trace channels are the driver's "DPT" ring buffers.
`amdoss_npu_fw_channel_state` issues `FW_LOG_CONFIG`/`FW_TRACE_CONFIG` and
reports the enabled flag, the log level or trace-category mask, and the
firmware record format (`payload_version`). Both channels read as disabled on
this system until enabled:

```text
fw log: disabled, config 0x0, payload 0x0
fw trace: disabled, config 0x0, payload 0x0
```

Enabling goes through `SET_STATE` with `SET_FW_LOG_STATE`/`SET_FW_TRACE_STATE`,
which the driver marks `DRM_ROOT_ONLY`; a normal user gets `-EACCES`. As root,
enabling the log with level 1 makes the state read back `enabled, config 0x1`
and `payload_version 0x200`, and `amdoss_npu_fw_channel_read` then drains the
ring. On this idle system the log is empty, so the read returns 0 bytes with
the offset advanced to the driver's write position; the read path itself needs
`CAP_SYS_ADMIN` and returns `-EPERM` for a normal user even on an enabled
channel. The `npu-config-abi` test mocks a driver that returns five log bytes
and enforces the footer round trip: the wrapper writes the caller's offset and
capacity into the driver's 4 KiB footer, the driver writes payload plus an
updated footer, and the wrapper copies the offset and byte count back out.

## NPU recovery after a firmware timeout

Observed on 2026-10-12 on the same system. Destroying a context whose command
ended in ERT state 8 leaves the device usable. The `npu-recovery` CTest runs the
known SwiGLU hang to state 8, destroys that context, then runs a single-column
`vector_scalar_add` on a fresh context and checks every output:

```text
no cached firmware error after the hang
PASS: device recovered after an ERT NORESPONSE; vector_add completed with state 4
```

This test is registered only with `-DAMDOSS_ENABLE_HANG_RECOVERY_TEST=ON`
because it deliberately hangs a hardware queue for several seconds and makes
the kernel print a timeout dump. It is not part of the default suite.

After the hang the test also calls `amdoss_npu_last_async_error`, which issues
the driver's `DRM_AMDXDNA_HW_LAST_ASYNC_ERR` `GET_ARRAY` query. On this 2.23.0
driver it returns a zeroed record, so the driver does not cache an XRT error
for a firmware timeout even though `dmesg` shows the context dump. The API is
still useful: it surfaces a record when the driver does cache one, and the ABI
test pins the query shape and the XRT bit-field decode.

## NPU SwiGLU activation

Observed on 2026-10-12 on the same system. The LLaMA SwiGLU design in
`programming_examples/ml/llm_inference/norms` was originally built with the
Makefile's intermediate dimension of 11264 on eight cores, and it hung: ERT
state 8 (`ERT_CMD_STATE_NORESPONSE`) and `aie2_tdr_work: Device isn't making
progress` in `dmesg`. That artifact is kept as `npu_swiglu_hang.*` for the
recovery test.

The hang is a sizing error in the generated design, not a driver or hardware
limit. The generator gives every core a fixed 1024-element ObjectFIFO line
(the kernel also hard-codes `input_size = 1024`), but slices the input as
`size / n_cores`. For 11264 on eight cores that is 1408 elements, so each shim
DMA pushes 1408-element input blocks and 2816-element weight blocks into
1024- and 2048-element buffers. The cores never see a complete transfer
boundary and the array stalls. The standalone `ml/swiglu` example states the
same constraint: the size must be a multiple of 1024 per column. Comparing the
two instruction streams shows only the BD lengths and offsets differ, scaled by
1408/1024.

Rebuilding the identical generator with `make swiglu INTERMEDIATE_DIM=8192`
(1024 elements per core) produces the same PDI bytes and an instruction stream
that completes:

```text
npu_swiglu.pdi        ac951e7f7f327d2bf9911b3eb0bb6bbd379a98848f2e3d734bc49cf69ebfb24f
npu_swiglu.insts.bin  59e27c6519e6d1ffbf922a4ab7921c97e6f384639046862f8c3d4628d301e034
```

The kernel computes `(x*w1) * (x*w2) * sigmoid(x*w2)` with the sigmoid taken
as `0.5*(tanh(0.5*v)+1)`. Each core reads its 2048-element weight slice as
1024 `w1` values followed by 1024 `w2` values. The `npu-swiglu` CTest fills
the input and weights with exact bf16 values in that layout, requests an
8-column context, confirms ERT state 4, and checks all 8192 outputs against a
double-precision reference with a 0.05 absolute tolerance:

```text
Submitted sequence 0
PASS: verified 8192-element bf16 SwiGLU on 8 NPU columns (max abs error 0.01486)
```

A real LLaMA-7B intermediate width of 11008 or 11264 does not divide into
1024-element lines on eight cores, so running it needs either padding to a
multiple of 8192 or several submissions. This is still one activation layer,
not a model.

## NPU LLM bf16 matmul

The bf16 matmul from `programming_examples/ml/llm_inference/matmul` used to
finish with ERT state 4 and return wrong values: with `B = I` at 512x512x512 it
returned numbers in -61..54 for inputs in [-4, 4], and the 1024x1024x1024 build
produced `inf` and NaN. The driver was not at fault. The design had two bugs:

- Its Makefile compiled the bf16 microkernel from `aie_kernels/aie2`, whose MAC
  shapes are for AIE2. Strix Halo is npu2 (AIE2P), and the whole-array example
  uses `aie_kernels/aie2p` for that target.
- `llm_matmul_bf16.py` moved A, B and C between L2 and L1 with no
  `dims_to_stream` transforms, while the vectorized kernel expects A in
  r x s blocks, B in s x t blocks and writes C in r x t blocks (r, s, t =
  4, 8, 8). It also tiled B as N x K. The fixed generator copies the transforms
  from `whole_array_iron.py`, tiles row-major K x N B column-first per core
  column, and passes `prune_step=False` to the tilers.

The fixed generator is saved as `tests/fixtures/llm_matmul_bf16.py`, and the
Makefile `kernel_dir` for bf16 points at `aie_kernels/aie2p`. Build:

```sh
make M=512 K=512 N=512 m=64 k=64 n=32 n_aie_cols=8
```

The kernel keeps the running C tile in bf16 and stores it after each 64-wide K
tile, rounding toward negative infinity. So C is not the fp32 product rounded
once; it is bit-identical to that tiled accumulation. `tools/probe_matmul.py
--check --exact-ktile 64` compares against that model, and `--scale-tol`
bounds the error against sum_k |A B|:

```text
512x512x512     B = I, A = B = 1: exact.  random: 0/262144 differ from model
1024x1024x1024  B = I, A = B = 1: exact.  random: 0/1048576 differ from model
2048x4096x1024  B = I: exact.            random: 0/2097152 differ from model
```

By the plain mlir-aie tolerance (0.5 absolute, 0.05 relative) a few elements
fail at each shape: 14 at 512, 2867 at 1024. Each is a sum that nearly cancels
while its partial sums are rounded to bf16, so the error is the accumulator
precision the design chose, not a wrong product: every one matches the model,
and all are within 2^-7 of sum_k |A B| at K <= 1024.

The `npu-llm-matmul-bf16` CTest runs the 512x512x512 build from these fixtures
with random integer A and B in [-4, 4] and checks all 262144 outputs bit for bit
against the host model:

```text
npu_llm_matmul_bf16.pdi        f3f9a7c6ad43d4029d0d97eba06f2f8dd5886106364659dddb4fdc987f2583fa
npu_llm_matmul_bf16.insts.bin  c1800dffa72802f1c7bfc1e60fb592e1580198e0b1db57bf9746ca1006755f71
PASS: 512x512x512 LLM bf16 matmul on 8 NPU columns matched the bf16 accumulation model bit for bit (max error vs fp32 9.0)
```

## KFD AQL compute queue

Hardware: Strix Halo `gfx1151`, KFD gpu_id 61583, render minor 128. Each test
binds `/dev/kfd` to the render node, creates an AQL queue and dispatches a
code object compiled for `gfx1151`.

```sh
cmake -S . -B /tmp/kb
cmake --build /tmp/kb -j8
ctest --test-dir /tmp/kb --output-on-failure
timeout -s KILL 20 /tmp/kb/amdoss-gpu-kfd-dispatch-test /tmp/kb/vadd.co
timeout -s KILL 20 /tmp/kb/amdoss-gpu-kfd-scratch-test /tmp/kb/scratch.co
```

Recorded results:

```
PASS: KFD AQL compute queue created on gpu_id 61583
PASS: KFD AQL dispatch ran 'vadd' over 100003 elements
PASS: KFD AQL scratch kernel used 296 private bytes per work-item
100% tests passed, 0 tests failed out of 41
```

The 296-byte kernel is the scratch kernel the render-node launcher refuses with
`-ENOTSUP`; every output element is checked against a CPU evaluation.

ABI facts the queue depends on, each learned from a hang or a wrong result:

- `amd_signal_t.value` is at offset 8; `kind` is at offset 0. Polling
  offset 0 never observes completion.
- The queue read and write pointers handed to KFD must address
  `read_dispatch_id` (offset 128) and `write_dispatch_id` (offset 56) inside
  an `amd_queue_t`. The CP derives the control block from the read pointer
  minus 128. `compute_tmpring_size` is at offset 140, the scratch descriptor
  at 144, `queue_properties` at 180, and the struct is 256 bytes.
- The AQL packet `setup` field holds the dimension count (1, 2 or 3).

References: ROCR 6.4.0 (`amd_blit_kernel.cpp`, `amd_aql_queue.cpp`) and the
amdgpu 6.16 KFD sources.

## In-repo PDI packaging

amdoss_npu_pdi_build() and amdoss-npu-pdi package AIE CDO files into the PDI
layout that the NPU firmware loads. The npu-pdi test rebuilds all 11 PDI
fixtures from their partitions and rebuilds npu_vector_add.pdi from the
original MLIR-AIE elfs, init and enable CDOs in
tests/fixtures/npu_vector_add_cdo/; every output is byte-identical.

Bootgen normalizes each source CDO independently: zero high address words turn
64-bit writes into 32-bit writes, existing NOPs stay, and NOP padding aligns
each DMA_WRITE payload to its destination address modulo 16 bytes, counted
from that CDO's own header. NPI-space DMA writes are rejected because bootgen
uses separate split-and-align rules for them.

## In-repo AIE2P kernel toolchain

amdoss also builds the NPU core programs and their array configuration, so an
end-to-end kernel needs no MLIR-AIE runtime, no `xchesscc`, no bootgen and no
vendor runtime. These pieces replace the usual `aiecc | xchesscc | bootgen`
pipeline after physical placement:

| Piece | Files | Job |
| --- | --- | --- |
| Assembler | `include/amdoss/npu_asm.h`, `src/npu_asm.c`, `src/aie2p_tables.h` | Encode AIE2P VLIW bundles and resolve labels |
| ELF writer | same | Wrap code in an `EM_AIE` (264) ELF32 the loader understands |
| ELF-to-CDO emitter | `include/amdoss/npu_pdi.h`, `src/npu_pdi.c` | Lower a core ELF into the `elfs` CDO |
| Physical-IR lowerer | `include/amdoss/npu_cdo.h`, `src/npu_cdo.c`, `src/aie2p_ss_tables.h` | Lower locks, DMA BDs, queues, stream switches and cascade control into the `init` CDO, and core starts into the `enable` CDO |
| CLI | `tools/amdoss_aie2p_as.c` (`amdoss-aie2p-as`) | Assemble a `.s` file to raw bytes or an ELF |
| CDO CLI | `tools/amdoss_npu_cdo.c` (`amdoss-npu-cdo`) | Write `elfs`, `init` and `enable` CDOs |
| Instruction-stream lowerer | `include/amdoss/npu_insts.h`, `src/npu_insts.c`, `tools/amdoss_npu_insts.c` (`amdoss-npu-insts`) | Lower the `aiex.npu.*` runtime sequence in `npu_insts.mlir` to the `insts.bin` the firmware runs after the PDI loads |

`amdoss-npu-pdi` packs the three CDOs into a PDI, and the NPU loader consumes
the result.

```sh
amdoss-aie2p-as -o core.elf core.s                 # ELF32 EM_AIE
amdoss-aie2p-as --raw -o core.bin core.s           # just program memory
amdoss-npu-cdo --elfs elfs.cdo --core 0,2=core.elf \
  --init init.cdo --enable enable.cdo input_physical.mlir
amdoss-npu-pdi -o image.pdi elfs.cdo init.cdo enable.cdo
```

The C API is:

```c
int amdoss_aie2p_encode(const char *bundle, uint8_t out[16]);
int amdoss_aie2p_assemble(const char *source, uint8_t **out, size_t *out_size, unsigned *error_line);
int amdoss_aie2p_write_elf(const uint8_t *code, size_t size, void **out, size_t *out_size);
int amdoss_aie2p_elfs_cdo(const struct amdoss_aie2p_elf *elfs, size_t count, void **out, size_t *out_size);
int amdoss_npu_cdo_generate(enum amdoss_npu_cdo_kind kind, const char *mlir, size_t size,
                            void **out, size_t *out_size);
```

### Source format

One VLIW bundle per line, slots separated by `;`, matching LLVM-AIE's textual
syntax. Labels end with `:` and a `#name` operand is replaced by that label's
byte offset. `.p2align N` pads the code so far with NOP bundles to a `2^N`
byte boundary, and `//` starts a comment.

```asm
__start:
  mova r1, #0x1; nopb ; nops ; movxm p1, #0x78000; nopv
  jl #main
main:
  lda r7, [p2], #4; add r7, r7, #0x1
```

`tests/aie2p/vector_scalar_add.s` is the full MLIR-AIE vector-scalar-add core
program converted from objdump, and assembling it reproduces the vendor
`main_core_0_2.elf` `.text` byte for byte.

### The encoding tables

`src/aie2p_tables.h` is generated from LLVM-AIE's AIE2P TableGen records and the
`AIE2PMCCodeEmitterGen.inc` code emitter. It holds every AIE2P instruction form,
VLIW bundle format and register, so the encoder is table driven and data-only.
The header is committed, so building the assembler needs neither LLVM-AIE nor
`llvm-tblgen`; regenerate it with `tools/npu/gen_aie2p_tables.py` only when
LLVM-AIE changes.

### The ELF-to-CDO emitter

`amdoss_aie2p_elfs_cdo` turns one or more core ELFs into the `elfs` CDO. For
each ELF it disables the core, resets the four DMA channels, writes every
`PT_LOAD` segment to the tile, then releases the resets. A segment whose
physical address is below the 16 KiB program memory goes there; anything else is
data memory addressed relative to the core, following the XAie loader's rules
(direction 4 south, 5 west, 6 north, 7 east; AIE2P is not checkerboarded, so the
west interface is always the adjacent column). The tile address is
`column << 25 | row << 20`.

### Tests and reproducibility

| Test | What it checks |
| --- | --- |
| `npu-asm` | Two committed instruction corpora, the vector-add program, label and `.p2align` handling, rejection of bad mnemonics and out-of-range immediates, the ELF header/segment, and the `elfs` CDO |
| `npu-pdi` | Rebuilds all 11 PDI fixtures plus the vector-add PDI from its CDOs |
| `npu-cdo` | Regenerates the vector-add and passthrough `init` and `enable` CDOs from physical IR and checks invalid IR is refused |
| `npu-kernel-build-cli` | Assembles vector-add, writes all three CDOs with `amdoss-npu-cdo`, packs them, and requires the vendor PDI byte for byte |
| `npu-insts` | Regenerates the vector-add and passthrough `insts.bin` from `npu_insts.mlir` and checks malformed input is refused |
| `npu-dump` | Decodes the vector-add PDI command by command, checks the partition id, size and first commands, and requires corrupt or truncated images to be refused |
| `npu-custom-kernel` | Runs on the NPU an image the build produced from `tests/aie2p/vector_scalar_add3.s`, a core that adds 3 where the vendor kernel adds 1, and checks all 1,024 outputs |
| `npu-custom-square` | Runs on the NPU an image the build produced from `tests/aie2p/square_plus7.s`, a core written from scratch that computes `x * x + 7` through a called subroutine, and checks all 1,024 outputs |
| `npu-custom-pipeline` | Runs two hand-written cores on the NPU: (0,2) computes `x * x + 7` into a FIFO in its own memory, and (0,3) reads it through its south memory view and writes `2 * y + 3`; checks all 1,024 outputs |
| `kernel-toolchain-package` | Installs the build, builds a GPU and an NPU kernel in `tests/kernel-consumer` through `find_package(amdoss)` and the `amdoss_add_*_kernel` rules, and requires the NPU image to match the in-tree one |

`tests/fixtures/aie2p/enc_corpus.tsv` holds 1,601 unique bundles taken from 946
real AIE2P ELFs, and `forms_corpus.tsv` holds 797 synthetic samples covering
every TableGen instruction form. Both were encoded with LLVM-AIE, and the test
re-encodes them in-repo and compares. They are committed for the same reason
the GFX11 corpora are: the normal build stays hermetic and needs no vendor
toolchain. Regenerate them with `tools/npu/gen_aie2p_corpus.py`, which needs an
LLVM-AIE install, only when bumping LLVM-AIE.

`tests/fixtures/npu_vector_add_cdo/elfs.bin` is the vendor `main_aie_cdo_elfs.bin`.
The `npu-asm` test assembles the vector-add core, wraps it in an ELF, lowers it
to a CDO, and requires a byte-identical match, which pins the tile addressing,
DMA-channel reset sequence and NOP alignment against the vendor build.
### The physical-IR lowerer

`amdoss_npu_cdo_generate` reads MLIR-AIE physical IR after tile placement,
buffer allocation, BD-id assignment and routing. It follows
`AIERTControl::addInitConfig`: compute cores are reset and their locks cleared,
explicit lock initial values are written, then compute-tile DMA regions,
memory-tile DMA regions and shim DMA regions are lowered. Each region walks its
basic blocks in MLIR-AIE's depth-first order, writes every BD, then writes and
enables each start queue. Stream-switch circuits, packet masters and rules,
shim mux selections and cascade direction registers follow.

BD fields come from the AIE2P register definitions. Lengths and base addresses
are converted from elements to 32-bit words, access dimensions are reversed so
the innermost loop is DMA dimension 0, and memory-tile buffers and locks in the
west, local or east tile get the 0, 1 or 2 neighbour offsets used by the
hardware. Unsupported IR, such as non-AIE2P coordinates, buffer initial values,
duplicate BDs in one block, or packet routing through an undefined arbiter,
is rejected with an error message.


During development the lowerer also reproduced all 40 local MLIR-AIE NPU2
builds under `programming_examples`, including GEMM, attention, softmax,
RMSNorm, RoPE and SwiGLU, byte for byte for both `init` and `enable` CDOs. The
committed fixtures cover a compute-tile design and a shim-to-memory-tile
passthrough design so the default build stays small and hermetic.

### The instruction-stream lowerer

`amdoss_npu_insts_generate` ports `AIETranslateNpuToBinary`. It reads the
`npu_insts.mlir` file aiecc leaves next to an app, where each runtime-sequence
op is already an `aiex.npu.write32`, `maskwrite32`, `blockwrite`,
`address_patch`, `sync`, `load_pdi` or `preempt`. It emits the transaction
header (rows, device generation, columns, memory-tile rows, op count, byte
size) followed by one record per op, with `memref.global` constants inlined
into the blockwrite payloads. Of the 45 `npu_insts.mlir` files in the local
MLIR-AIE tree, 44 match a vendor instruction file byte for byte. The remaining
one, the 11264-wide SwiGLU, has no vendor stream in the MLIR-AIE tree to
compare with. Its vendor stream does exist in this repository as
`tests/fixtures/npu_swiglu_hang.insts.bin`, and the in-tree design
`tests/npu_designs/swiglu_hang/` regenerates it byte for byte (`eca55607...`);
`npu-design-npu_swiglu_hang-insts.bin` holds that comparison.

## Phase 3 status and the REA/Hopper native-ELF result (current)

PLAN-driver.md Phase 3 asks for the GPU bring-up to be ours: `0000:c5:00.0`
probed and initialised with `amdgpu` never loaded, and `/dev/kfd` serving a
dispatch. Status against the current artifacts, measured — full per-item
evidence in `docs/validation-evidence/gpu-suite-status.txt`:

| Item | What holds today | Evidence |
| --- | --- | --- |
| 1 — probe/init with `amdgpu` never loaded | module builds and links into a loadable object; **not exercised on hardware** | `docs/validation-evidence/replacement-build.txt`; `docs/driver-status/phase0.md` |
| 2 — DRM render node | logic proof green (`drv-gpu-drm`, `drv-gpu-discovery`, `drv-gpu-address` Passed); no live node | `docs/validation-evidence/gpu-suite-status.txt` |
| 3 — `/dev/kfd` ABI, queue validation, scratch layout | logic proof green (`drv-gpu-kfd` Passed); the live-queue tests (`gpu-kfd-queue`, `gpu-kfd-sdma`, `gpu-user-queue`) Skip with the device unavailable | `docs/validation-evidence/gpu-suite-status.txt` |
| 4 — a live `/dev/kfd` dispatch with `amdgpu` unbound | **gated on the person's decision** to rebind `0000:c5:00.0` (G1); cannot be exercised without it | `docs/driver-status/gated-steps.md` (G1) |

**No live bind and no live-node pass is claimed.** `0000:c5:00.0` is still bound
to the stock `amdgpu`; the replacement module set is present on disk, not loaded
and not bound. Item 4 is gated on G1, the person's rebind decision. **G1 blocks
only the live-node acceptance, never the build** — the module compiles, links
and validates by construction (`docs/driver-status/phase0.md`).

### REA/Hopper native-ELF result — measured negative

The plan asks for validation with the reverse-engineer skill and Hopper "as
necessary". On this Linux host **Hopper cannot analyse a native ELF**, and that
is a measured refusal, not an assumption:

```text
$ rea list-architectures <built amdgpu.ko>
error: Analysis failed
code: capability_unavailable
category: unsupported_provider
message: This analysis is unavailable for the current target. Choose another analysis or target.
retryable: false
details:
  provider_id: hopper
  operation: list_architectures
  reason: Native macOS utilities require macOS.
```

Hopper is installed (`/opt/hopper/bin/Hopper`, `rea doctor hopper ok:true`) but
its native utilities are macOS-only. No Hopper claim for this host is made. The
fallback `pwntools-elf` provider **did** work once `REA_PWNTOOLS_PYTHON` was set
(`rea inspect-binary-layout`, rc 0 on both modules; it rejects the 743 MB
`amdgpu.ko` above the 32 MiB cap, so the stripped 18 MB copy was used). The
four-axis REA validation of the built module set — vermagic, symbol CRCs,
exported layout, srcversion — is in
`docs/validation-evidence/rea-replacement-module-set.txt`, raw captures under
`docs/validation-evidence/replacement-rea-raw/`, checked by
`tools/check-replacement-rea.sh`. See also
`docs/validation-rea-hopper.md` and `docs/driver-status/phase0.md`.
