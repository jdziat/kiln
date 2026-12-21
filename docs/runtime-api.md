# Runtime & Graph API

All `kiln` C11 headers follow one uniform contract: integer-returning functions return `0` on success or a negative Linux `errno` (`-EINVAL`, `-ENOMEM`, `-ENODEV`, `-ENOTSUP`, `-ETIMEDOUT`, `-EIO`). Handles are opaque pointers with explicit `_open`/`_close`, `_alloc`/`_free`, or `_create`/`_destroy` pairs.

## 1. GPU Runtime (`<kiln/gpu.h>`)

`libkiln_gpu` wraps the AMDGPU DRM render-node ABI and lazily binds a persistent `/dev/kfd` AQL user queue to the same DRM VM so GPU buffers allocated via `kiln_gpu_buffer_alloc()` are directly addressable by zero-syscall AQL kernels.

### Device Discovery & Memory Allocation

```c
#include <kiln/gpu.h>

kiln_gpu *gpu = NULL;
int rc = kiln_gpu_open(NULL, &gpu); /* auto-discover first AMD node */

struct kiln_gpu_identity id = {0};
kiln_gpu_get_identity(gpu, &id);

kiln_gpu_buffer *buf = NULL;
kiln_gpu_buffer_alloc(gpu, 4096, KILN_GPU_HEAP_GTT, &buf);

void *host = NULL;
kiln_gpu_buffer_map(buf, &host);
uint64_t gpu_va = kiln_gpu_buffer_address(buf);
```

Three buffer heaps are supported:

| Heap | Behavior |
| --- | --- |
| `KILN_GPU_HEAP_GTT` | CPU-visible, GPU-accessible system memory (zero-copy on unified-memory APUs) |
| `KILN_GPU_HEAP_VRAM` | CPU-visible device/APU VRAM |
| `KILN_GPU_HEAP_VRAM_DEVICE` | Device-local VRAM without CPU BAR visibility requirements |

### Loading AMDHSA Code Objects & Packing Kernargs

`kiln_gpu_code_object_load()` parses ELF64 `ET_DYN` objects produced by `kiln-as` (or `clang`/`ld.lld` targeting `amdgcn-amd-amdhsa`) and extracts both `.kd` descriptors and `NT_AMDGPU_METADATA` MessagePack argument layouts:

```c
kiln_gpu_code_object *co = NULL;
kiln_gpu_code_object_load(gpu, co_bytes, co_size, &co);

int kidx = kiln_gpu_code_object_find_kernel(co, "vadd");
uint32_t count = 4096;
struct kiln_gpu_kernel_arg_value args[4] = {
    { .buffer = a },
    { .buffer = b },
    { .buffer = c },
    { .data   = &count },
};
unsigned char kernarg[64] = {0};
kiln_gpu_kernel_pack_kernarg(co, kidx, args, 4, kernarg, sizeof(kernarg));
```

### Synchronous vs. Asynchronous AQL Dispatch

```c
kiln_gpu_buffer *bufs[3] = { a, b, c };
struct kiln_gpu_kernel kern = {
    .kernel_index    = kidx,
    .workgroup_size  = { 64, 1, 1 },
    .grid_workgroups = { count / 64, 1, 1 },
    .kernarg         = kernarg,
    .buffers         = bufs,
    .buffer_count    = 3,
};

// Zero-syscall async dispatch on persistent KFD AQL queue
kiln_gpu_launch_kernel_async(gpu, co, &kern, /*barrier=*/1);
kiln_gpu_flush(gpu);
kiln_gpu_wait_idle(gpu, 10000);
```

The `barrier` argument controls AQL packet ordering and cache acquire scope:

| `barrier` value | AQL Header Behavior | When to use |
| --- | --- | --- |
| `0` | No barrier, `acquire_scope = NONE` | Independent dispatches that can overlap concurrently across CUs |
| `1` | Barrier bit set, agent-scope fence | Standard read-after-write hazard between dependent kernels |
| `2` | Barrier bit set, explicit `acquire_scope = AGENT` (GL0/GL1 invalidate) | First read by cached matmul/attention kernels after writes from another kernel or CPU |
| `3` | Barrier bit set, `acquire_scope = NONE` | Ordering between shader-level `glc`-coherent kernels without redundant cache invalidation |

### AQL Graph Capture & Replay (`kiln_gpu_graph`)

For workloads that execute the same sequence of kernel dispatches repeatedly with updated buffer contents (such as autoregressive LLM token generation), `kiln_gpu_graph` captures dispatches during an initial execution and uploads all kernarg payloads into a single persistent GPU buffer:

```c
kiln_gpu_graph *graph = NULL;
kiln_gpu_graph_begin(gpu, &graph);

for (uint32_t i = 0; i < n_ops; ++i) {
    kiln_gpu_launch_kernel_async(gpu, co, &ops[i], barriers[i]);
}

kiln_gpu_graph_end(gpu, graph);
kiln_gpu_wait_idle(gpu, 10000);

// Subsequent tokens: zero kernarg copies, zero validation, batched doorbells
for (int tok = 0; tok < n_tokens; ++tok) {
    update_input_buffers_in_gtt(tok);
    kiln_gpu_graph_replay(gpu, graph);
    kiln_gpu_wait_idle(gpu, 10000);
}

kiln_gpu_graph_destroy(graph);
```

During `kiln_gpu_graph_replay()`, `kiln_kfd_dispatch_batch()` writes pre-validated 64-byte AQL packets directly into the KFD ring, immediately rings the BAR2 doorbell after the first packet so the Command Processor begins executing without delay, and batches trailing doorbells. See [tests/gpu_graph.c](../tests/gpu_graph.c) for a complete hardware test.

### Batched SDMA 6.0 Copy & Fill

```c
// Arbitrary non-overlapping linear copy (chunked into 4 MiB packets inside a single IB)
kiln_gpu_copy(gpu, dst, 0, src, 0, 64ull << 20);

// 32-bit constant fill
kiln_gpu_fill(gpu, dst, 0, 4096, 0xdeadbeefu);
```

## 2. KFD User Queues & Signals (`<kiln/kfd.h>`)

For callers that want direct control over `/dev/kfd` queues, signals, and SDMA user queues:

- `kiln_kfd_open(NULL, kiln_gpu_fd(gpu), &kfd)` binds KFD to an existing DRM render-node VM.
- `kiln_kfd_signal_create()`, `kiln_kfd_signal_store()`, `kiln_kfd_signal_wait()` provide coherent 64-byte user-mode HSA completion signals polled with adaptive spin-yield.
- `kiln_kfd_queue_create()` creates a 64-byte AQL compute ring (up to `1 << 20` entries); `kiln_kfd_queue_create_type(kfd, KFD_IOC_QUEUE_TYPE_SDMA, ...)` creates a user-mode SDMA queue.
- `kiln_kfd_dispatch_batch()` submits a pre-validated array of `struct kiln_kfd_batch_item` packets directly into the AQL ring.

## 3. Unified Heterogeneous GPU + NPU Runtime (`<kiln/hetero.h>`)

`libkiln_hetero` bridges `kiln_gpu` and `kiln_npu` behind a single handle and zero-copy DMA-BUF buffer API:

```c
#include <kiln/hetero.h>

kiln_hetero *ctx = NULL;
kiln_hetero_open(&ctx, NULL, NULL, KILN_HETERO_REQUIRE_BOTH);

// One physical allocation mapped to CPU, GPU VM, and NPU PASID simultaneously
kiln_hetero_buffer *in = NULL, *out = NULL;
kiln_hetero_buffer_alloc(ctx, 4096, KILN_HETERO_BUF_SHARED, &in);
kiln_hetero_buffer_alloc(ctx, 4096, KILN_HETERO_BUF_SHARED, &out);

// Load a compiled NPU program (PDI + XAie transaction stream)
kiln_hetero_npu_program *prog = NULL;
kiln_hetero_npu_program_load(ctx, pdi_bytes, pdi_len, insts_bytes, insts_len, 1, &prog);

// Overlap asynchronous NPU execution with GPU AQL kernels
uint64_t npu_seq = 0;
kiln_hetero_buffer *npu_bufs[2] = { in, out };
kiln_hetero_npu_submit(ctx, prog, npu_bufs, 2, &npu_seq);
kiln_gpu_launch_kernel_async(kiln_hetero_gpu(ctx), gpu_co, &gpu_kern, 1);

kiln_hetero_npu_wait(ctx, prog, npu_seq, 10000);
kiln_gpu_wait_idle(kiln_hetero_gpu(ctx), 10000);
```

Buffer allocation flags:

- `KILN_HETERO_BUF_SHARED`: GPU GTT buffer exported as DMA-BUF and imported into the NPU PASID space.
- `KILN_HETERO_BUF_GPU_ONLY`: GPU GTT buffer without DMA-BUF export/NPU import overhead (recommended for large GPU-only weight/KV allocations).
- `KILN_HETERO_BUF_NPU_ONLY`: NPU SHMEM buffer when the GPU is absent or not needed.

## 4. Direct XDNA NPU Runtime (`<kiln/npu.h>`)

When targeting `/dev/accel/accel*` directly without `libkiln_hetero`, `libkiln_npu` exposes:

- Device queries (`kiln_npu_open`, `kiln_npu_info`, `kiln_npu_clocks`, `kiln_npu_set_power_mode`, `kiln_npu_query_contexts`, `kiln_npu_telemetry`)
- Memory management (`kiln_npu_buffer_create` for `SHMEM`, `DEVICE`, `DEVICE_HEAP`, and `COMMAND` BOs, plus `kiln_npu_buffer_export_fd` / `kiln_npu_buffer_import_fd` DMA-BUF interop)
- Hardware contexts (`kiln_npu_context_create`, `kiln_npu_context_create_at` for AIE2 start-column hints, `kiln_npu_context_configure`)
- Command submission (`kiln_npu_command_build_npu`, `kiln_npu_command_chain_build`, `kiln_npu_transaction_resolve_ddr_patches`, `kiln_npu_submit`, and `kiln_npu_wait`)
