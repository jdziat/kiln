# Runtime & Graph API

All `amdoss` C11 headers follow one uniform contract: integer-returning functions return `0` on success or a negative Linux `errno` (`-EINVAL`, `-ENOMEM`, `-ENODEV`, `-ENOTSUP`, `-ETIMEDOUT`, `-EIO`). Handles are opaque pointers with explicit `_open`/`_close`, `_alloc`/`_free`, or `_create`/`_destroy` pairs.

## 1. GPU Runtime (`<amdoss/gpu.h>`)

`libamdoss_gpu` wraps the AMDGPU DRM render-node ABI and lazily binds a persistent `/dev/kfd` AQL user queue to the same DRM VM so GPU buffers allocated via `amdoss_gpu_buffer_alloc()` are directly addressable by zero-syscall AQL kernels.

### Device Discovery & Memory Allocation

```c
#include <amdoss/gpu.h>

amdoss_gpu *gpu = NULL;
int rc = amdoss_gpu_open(NULL, &gpu); /* auto-discover first AMD node */

struct amdoss_gpu_identity id = {0};
amdoss_gpu_get_identity(gpu, &id);

amdoss_gpu_buffer *buf = NULL;
amdoss_gpu_buffer_alloc(gpu, 4096, AMDOSS_GPU_HEAP_GTT, &buf);

void *host = NULL;
amdoss_gpu_buffer_map(buf, &host);
uint64_t gpu_va = amdoss_gpu_buffer_address(buf);
```

Three buffer heaps are supported:

| Heap | Behavior |
| --- | --- |
| `AMDOSS_GPU_HEAP_GTT` | CPU-visible, GPU-accessible system memory (zero-copy on unified-memory APUs) |
| `AMDOSS_GPU_HEAP_VRAM` | CPU-visible device/APU VRAM |
| `AMDOSS_GPU_HEAP_VRAM_DEVICE` | Device-local VRAM without CPU BAR visibility requirements |

### Loading AMDHSA Code Objects & Packing Kernargs

`amdoss_gpu_code_object_load()` parses ELF64 `ET_DYN` objects produced by `amdoss-as` (or `clang`/`ld.lld` targeting `amdgcn-amd-amdhsa`) and extracts both `.kd` descriptors and `NT_AMDGPU_METADATA` MessagePack argument layouts:

```c
amdoss_gpu_code_object *co = NULL;
amdoss_gpu_code_object_load(gpu, co_bytes, co_size, &co);

int kidx = amdoss_gpu_code_object_find_kernel(co, "vadd");
uint32_t count = 4096;
struct amdoss_gpu_kernel_arg_value args[4] = {
    { .buffer = a },
    { .buffer = b },
    { .buffer = c },
    { .data   = &count },
};
unsigned char kernarg[64] = {0};
amdoss_gpu_kernel_pack_kernarg(co, kidx, args, 4, kernarg, sizeof(kernarg));
```

### Synchronous vs. Asynchronous AQL Dispatch

```c
amdoss_gpu_buffer *bufs[3] = { a, b, c };
struct amdoss_gpu_kernel kern = {
    .kernel_index    = kidx,
    .workgroup_size  = { 64, 1, 1 },
    .grid_workgroups = { count / 64, 1, 1 },
    .kernarg         = kernarg,
    .buffers         = bufs,
    .buffer_count    = 3,
};

// Zero-syscall async dispatch on persistent KFD AQL queue
amdoss_gpu_launch_kernel_async(gpu, co, &kern, /*barrier=*/1);
amdoss_gpu_flush(gpu);
amdoss_gpu_wait_idle(gpu, 10000);
```

The `barrier` argument controls AQL packet ordering and cache acquire scope:

| `barrier` value | AQL Header Behavior | When to use |
| --- | --- | --- |
| `0` | No barrier, `acquire_scope = NONE` | Independent dispatches that can overlap concurrently across CUs |
| `1` | Barrier bit set, agent-scope fence | Standard read-after-write hazard between dependent kernels |
| `2` | Barrier bit set, explicit `acquire_scope = AGENT` (GL0/GL1 invalidate) | First read by cached matmul/attention kernels after writes from another kernel or CPU |
| `3` | Barrier bit set, `acquire_scope = NONE` | Ordering between shader-level `glc`-coherent kernels without redundant cache invalidation |

### AQL Graph Capture & Replay (`amdoss_gpu_graph`)

For workloads that execute the same sequence of kernel dispatches repeatedly with updated buffer contents (such as autoregressive LLM token generation), `amdoss_gpu_graph` captures dispatches during an initial execution and uploads all kernarg payloads into a single persistent GPU buffer:

```c
amdoss_gpu_graph *graph = NULL;
amdoss_gpu_graph_begin(gpu, &graph);

for (uint32_t i = 0; i < n_ops; ++i) {
    amdoss_gpu_launch_kernel_async(gpu, co, &ops[i], barriers[i]);
}

amdoss_gpu_graph_end(gpu, graph);
amdoss_gpu_wait_idle(gpu, 10000);

// Subsequent tokens: zero kernarg copies, zero validation, batched doorbells
for (int tok = 0; tok < n_tokens; ++tok) {
    update_input_buffers_in_gtt(tok);
    amdoss_gpu_graph_replay(gpu, graph);
    amdoss_gpu_wait_idle(gpu, 10000);
}

amdoss_gpu_graph_destroy(graph);
```

During `amdoss_gpu_graph_replay()`, `amdoss_kfd_dispatch_batch()` writes pre-validated 64-byte AQL packets directly into the KFD ring, immediately rings the BAR2 doorbell after the first packet so the Command Processor begins executing without delay, and batches trailing doorbells. See [tests/gpu_graph.c](../tests/gpu_graph.c) for a complete hardware test.

### Batched SDMA 6.0 Copy & Fill

```c
// Arbitrary non-overlapping linear copy (chunked into 4 MiB packets inside a single IB)
amdoss_gpu_copy(gpu, dst, 0, src, 0, 64ull << 20);

// 32-bit constant fill
amdoss_gpu_fill(gpu, dst, 0, 4096, 0xdeadbeefu);
```

## 2. KFD User Queues & Signals (`<amdoss/kfd.h>`)

For callers that want direct control over `/dev/kfd` queues, signals, and SDMA user queues:

- `amdoss_kfd_open(NULL, amdoss_gpu_fd(gpu), &kfd)` binds KFD to an existing DRM render-node VM.
- `amdoss_kfd_signal_create()`, `amdoss_kfd_signal_store()`, `amdoss_kfd_signal_wait()` provide coherent 64-byte user-mode HSA completion signals polled with adaptive spin-yield.
- `amdoss_kfd_queue_create()` creates a 64-byte AQL compute ring (up to `1 << 20` entries); `amdoss_kfd_queue_create_type(kfd, KFD_IOC_QUEUE_TYPE_SDMA, ...)` creates a user-mode SDMA queue.
- `amdoss_kfd_dispatch_batch()` submits a pre-validated array of `struct amdoss_kfd_batch_item` packets directly into the AQL ring.

## 3. Unified Heterogeneous GPU + NPU Runtime (`<amdoss/hetero.h>`)

`libamdoss_hetero` bridges `amdoss_gpu` and `amdoss_npu` behind a single handle and zero-copy DMA-BUF buffer API:

```c
#include <amdoss/hetero.h>

amdoss_hetero *ctx = NULL;
amdoss_hetero_open(&ctx, NULL, NULL, AMDOSS_HETERO_REQUIRE_BOTH);

// One physical allocation mapped to CPU, GPU VM, and NPU PASID simultaneously
amdoss_hetero_buffer *in = NULL, *out = NULL;
amdoss_hetero_buffer_alloc(ctx, 4096, AMDOSS_HETERO_BUF_SHARED, &in);
amdoss_hetero_buffer_alloc(ctx, 4096, AMDOSS_HETERO_BUF_SHARED, &out);

// Load a compiled NPU program (PDI + XAie transaction stream)
amdoss_hetero_npu_program *prog = NULL;
amdoss_hetero_npu_program_load(ctx, pdi_bytes, pdi_len, insts_bytes, insts_len, 1, &prog);

// Overlap asynchronous NPU execution with GPU AQL kernels
uint64_t npu_seq = 0;
amdoss_hetero_buffer *npu_bufs[2] = { in, out };
amdoss_hetero_npu_submit(ctx, prog, npu_bufs, 2, &npu_seq);
amdoss_gpu_launch_kernel_async(amdoss_hetero_gpu(ctx), gpu_co, &gpu_kern, 1);

amdoss_hetero_npu_wait(ctx, prog, npu_seq, 10000);
amdoss_gpu_wait_idle(amdoss_hetero_gpu(ctx), 10000);
```

Buffer allocation flags:

- `AMDOSS_HETERO_BUF_SHARED`: GPU GTT buffer exported as DMA-BUF and imported into the NPU PASID space.
- `AMDOSS_HETERO_BUF_GPU_ONLY`: GPU GTT buffer without DMA-BUF export/NPU import overhead (recommended for large GPU-only weight/KV allocations).
- `AMDOSS_HETERO_BUF_NPU_ONLY`: NPU SHMEM buffer when the GPU is absent or not needed.

## 4. Direct XDNA NPU Runtime (`<amdoss/npu.h>`)

When targeting `/dev/accel/accel*` directly without `libamdoss_hetero`, `libamdoss_npu` exposes:

- Device queries (`amdoss_npu_open`, `amdoss_npu_info`, `amdoss_npu_clocks`, `amdoss_npu_set_power_mode`, `amdoss_npu_query_contexts`, `amdoss_npu_telemetry`)
- Memory management (`amdoss_npu_buffer_create` for `SHMEM`, `DEVICE`, `DEVICE_HEAP`, and `COMMAND` BOs, plus `amdoss_npu_buffer_export_fd` / `amdoss_npu_buffer_import_fd` DMA-BUF interop)
- Hardware contexts (`amdoss_npu_context_create`, `amdoss_npu_context_create_at` for AIE2 start-column hints, `amdoss_npu_context_configure`)
- Command submission (`amdoss_npu_command_build_npu`, `amdoss_npu_command_chain_build`, `amdoss_npu_transaction_resolve_ddr_patches`, `amdoss_npu_submit`, and `amdoss_npu_wait`)
