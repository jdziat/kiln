#ifndef KILN_GPU_H
#define KILN_GPU_H

/* Small, stable userspace interface over the upstream amdgpu DRM ABI.
 * All functions return zero on success or a negative errno value. */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct kiln_gpu kiln_gpu;
typedef struct kiln_gpu_buffer kiln_gpu_buffer;

enum kiln_gpu_vendor {
    KILN_GPU_VENDOR_UNKNOWN = 0,
    KILN_GPU_VENDOR_AMD     = 0x1002,
    KILN_GPU_VENDOR_APPLE   = 0x106B,
    KILN_GPU_VENDOR_NVIDIA  = 0x10DE
};

enum kiln_gpu_heap {
    KILN_GPU_HEAP_GTT = 1,          /* CPU-visible, GPU-accessible system memory */
    KILN_GPU_HEAP_VRAM = 2,         /* CPU-visible local/APU VRAM */
    KILN_GPU_HEAP_VRAM_DEVICE = 3,  /* Device-local VRAM (no BAR/CPU-access requirement) */
    KILN_GPU_HEAP_GTT_COHERENT = 4  /* CPU-visible, device-coherent, GPU-uncached GTT */
};

struct kiln_gpu_identity {
    uint32_t pci_vendor_id;
    uint32_t pci_device_id;
    uint32_t drm_major;
    uint32_t drm_minor;
    uint32_t asic_id;
    uint32_t family_id;
    uint32_t chip_revision;
    uint32_t compute_units;
    uint32_t shader_engines;
    uint64_t max_engine_clock_hz;
};

struct kiln_gpu_memory {
    uint64_t vram_total;
    uint64_t vram_used;
    uint64_t visible_vram_total;
    uint64_t gtt_total;
    uint64_t gtt_used;
};

/* NULL selects a usable AMD PCI render node discovered by libdrm. An explicit
 * path selects that device only; the kernel driver must identify as amdgpu.
 * Render nodes need no DRM master. Selection order is numeric renderD order;
 * use kiln_gpu_enumerate() to discover all AMD GPUs in a multi-GPU system. */
int kiln_gpu_open(const char *path, kiln_gpu **out_gpu);
/* Enumerate usable amdgpu render-node paths (e.g. "/dev/dri/renderD128") in
 * ascending numeric order. Writes up to max_count entries into paths and sets
 * *out_count to the number of AMD GPUs discovered (capped at 64). */
int kiln_gpu_enumerate(char (*paths)[64], uint32_t max_count, uint32_t *out_count);
/* Free all buffers before closing their owning device. Calls on the same
 * device/buffer require caller-side synchronization. */
void kiln_gpu_close(kiln_gpu *gpu);
/* The fd of the open render node, for binding a KFD queue to the same VM
 * (amdgpu_device_get_fd); -EINVAL when the GPU is not open. */
int kiln_gpu_fd(kiln_gpu *gpu);
int kiln_gpu_get_identity(kiln_gpu *gpu, struct kiln_gpu_identity *out_identity);
int kiln_gpu_get_memory(kiln_gpu *gpu, struct kiln_gpu_memory *out_memory);

/* Multi-vendor metadata helpers (AMD RDNA/CDNA & NVIDIA Blackwell/DGX Spark). */
enum kiln_gpu_vendor kiln_gpu_vendor(kiln_gpu *gpu);
/* NVIDIA SM version as decimal (e.g. 121 for GB10 DGX Spark, 120 for RTX 5090); 0 on AMD. */
uint32_t kiln_gpu_sm_version(kiln_gpu *gpu);
int kiln_gpu_name(kiln_gpu *gpu, char *buf, size_t buf_size);
int kiln_gpu_driver_version(kiln_gpu *gpu, char *buf, size_t buf_size);
int kiln_gpu_uuid(kiln_gpu *gpu, uint8_t out_uuid[16]);
/* Returns 1 on unified-memory platforms (e.g. Strix Halo APU, NVIDIA GB10 DGX Spark). */
int kiln_gpu_is_unified_memory(kiln_gpu *gpu);

/* A firmware block as reported by AMDGPU_INFO_FW_VERSION. version and feature
 * are the raw packed values the kernel returns; name is left empty. */
struct kiln_gpu_firmware {
    uint32_t fw_type;      /* AMDGPU_INFO_FW_* */
    uint32_t ip_instance;
    uint32_t index;
    uint32_t version;
    uint32_t feature;
    char name[64];
};
/* fw_type is an AMDGPU_INFO_FW_* constant. ip_instance selects the IP block
 * and index the engine within it (0 for most blocks). Returns -ENODEV/-EINVAL
 * when the block is absent, as libdrm does. `name` may be NULL. */
int kiln_gpu_firmware_version(kiln_gpu *gpu, uint32_t fw_type,
                                uint32_t ip_instance, uint32_t index,
                                struct kiln_gpu_firmware *out_firmware);

/* One hardware IP block (GFX, compute, SDMA, ...), from the DRM HW_IP_INFO
 * query. usable_rings maps to libdrm's ring bitmask; inst is the instance
 * count and the ring list covers usable_rings entries. */
struct kiln_gpu_ip_info {
    uint32_t type;         /* AMDGPU_HW_IP_* */
    uint32_t instance;
    uint32_t major, minor;
    uint32_t num_rings;
    uint32_t ring_count;   /* usable rings in the HW_IP_INFO ring array */
};
int kiln_gpu_ip_info(kiln_gpu *gpu, uint32_t ip_type, uint32_t instance,
                       struct kiln_gpu_ip_info *out_ip);
int kiln_gpu_ip_count(kiln_gpu *gpu, uint32_t ip_type, uint32_t *out_count);

/* One sensor reading, from AMDGPU_INFO_SENSOR. value is in the unit libdrm
 * documents for that sensor: MHz for clocks, millidegrees C for the
 * temperature, percent for the load, and milliwatts for the power rails.
 * sensor is an AMDGPU_INFO_SENSOR_* constant. Some sensors read zero or
 * return -EINVAL on a part that does not expose them. */
struct kiln_gpu_sensor {
    uint32_t sensor;   /* AMDGPU_INFO_SENSOR_* */
    uint32_t value;
};
/*
 * Ask the driver whether a usermode queue (a persistent queue) can be created
 * for an AMDGPU_HW_IP_* type. Sets *out_supported to 1 only when the driver's
 * userq_ip_mask advertises that IP. A persistent queue cannot be requested
 * through KFD: kfd_ioctl_create_queue_args has no flags field, so the only
 * persistence mechanism is DRM_AMDGPU_USERQ, and this is the interface that
 * reports whether the running kernel can serve it for a given engine.
 */
int kiln_gpu_user_queue_supported(kiln_gpu *gpu, uint32_t ip_type,
                                    int *out_supported);

int kiln_gpu_sensor(kiln_gpu *gpu, uint32_t sensor,
                      struct kiln_gpu_sensor *out_sensor);

/* The largest submission the kernel accepts, in indirect buffers per gang,
 * from AMDGPU_INFO_MAX_IBS. */
int kiln_gpu_max_ibs(kiln_gpu *gpu, uint32_t *out_max);

int kiln_gpu_buffer_alloc(kiln_gpu *gpu, uint64_t size,
                            enum kiln_gpu_heap heap, kiln_gpu_buffer **out_buffer);
/* Import an existing dma-buf (for example one exported by the NPU with
 * kiln_npu_buffer_export_fd) as a GPU buffer. This shares the underlying
 * memory: writes from either device are visible to the other. Requires
 * libdrm's import replication; the buffer owns the mapping, not the fd, so
 * the caller still closes the fd. */
int kiln_gpu_buffer_import_dmabuf(kiln_gpu *gpu, int fd, kiln_gpu_buffer **out_buffer);
/* Export a GPU buffer as a dma-buf file descriptor so another DRM device (or
 * process) can import it, for example with kiln_npu_buffer_import_fd or
 * GPUDirect RDMA (ibv_reg_dmabuf_mr). The caller owns the returned fd and
 * must close it. The buffer must outlive any importer using the fd. */
int kiln_gpu_buffer_export_dmabuf(kiln_gpu_buffer *buffer, int *out_fd);
/* Export a GPU buffer as the optimal zero-copy cross-process GPU-to-GPU IPC
 * file descriptor (DRM PRIME dma-buf on AMD; NVRM UNIX export fd on NVIDIA)
 * importable by kiln_gpu_buffer_import_dmabuf() in a peer process. */
int kiln_gpu_buffer_export_ipc_fd(kiln_gpu_buffer *buffer, int *out_fd);
int kiln_gpu_buffer_map(kiln_gpu_buffer *buffer, void **out_address);
int kiln_gpu_buffer_unmap(kiln_gpu_buffer *buffer);
void kiln_gpu_buffer_free(kiln_gpu_buffer *buffer);
uint64_t kiln_gpu_buffer_size(const kiln_gpu_buffer *buffer);
/* GPU virtual address of the buffer's first byte, stable until it is freed.
 * Pass it to shaders through kiln_gpu_dispatch.user_data. */
uint64_t kiln_gpu_buffer_address(const kiln_gpu_buffer *buffer);

/* Submit a synchronous, non-overlapping SDMA linear copy (supports SDMA 4.x
 * on MI Instinct CDNA and SDMA 6.0 on RDNA3/Strix Halo), up to 4 MiB per call.
 * Returns -ENOTSUP on devices whose DMA packet ABI is neither SDMA 4.x nor 6.0. */
int kiln_gpu_sdma_copy(kiln_gpu *gpu, kiln_gpu_buffer *dst, uint64_t dst_offset,
                         kiln_gpu_buffer *src, uint64_t src_offset, uint64_t bytes);
/* Copy an arbitrary non-overlapping range by issuing batched SDMA linear copy
 * packets (SDMA 4.x / 6.0). Synchronous; returns -ENOTSUP for other SDMA versions. */
int kiln_gpu_copy(kiln_gpu *gpu, kiln_gpu_buffer *dst, uint64_t dst_offset,
                    kiln_gpu_buffer *src, uint64_t src_offset, uint64_t bytes);

/* Multi-GPU peer-to-peer helpers (NVIDIA UVM P2P / unified VA peer mapping). */
int kiln_gpu_enable_peer_access(kiln_gpu *gpu_a, kiln_gpu *gpu_b);
int kiln_gpu_buffer_map_peer(kiln_gpu_buffer *buffer, kiln_gpu *peer);
int kiln_gpu_copy_va_async(kiln_gpu *gpu, uint64_t dst_va, uint64_t src_va, uint64_t bytes);

/* Fill a buffer range with a 32-bit pattern using SDMA constant-fill packets
 * (SDMA 4.x / 6.0), chunked automatically across 4 MiB hardware packets in a
 * single IB where possible. dst_offset and bytes must be multiples of 4.
 * Returns -ENOTSUP for other SDMA versions. */
int kiln_gpu_fill(kiln_gpu *gpu, kiln_gpu_buffer *dst, uint64_t dst_offset,
                    uint64_t bytes, uint32_t pattern);

/* A wave32 compute dispatch of raw GFX11 machine code (for example, the
 * .text of a kernel assembled by llvm-mc -mcpu=gfx1151). On entry the shader
 * sees user_data in s0..s(user_data_count-1), followed by the workgroup ids
 * for each dimension with grid_workgroups > 1 or enabled by workgroup_id_*
 * (x first), and the workitem ids packed into v0 as x | y << 10 | z << 20. */
struct kiln_gpu_dispatch {
    const kiln_gpu_buffer *code;
    uint64_t code_offset;          /* 256-byte aligned */
    uint32_t vgpr_count;           /* VGPRs used, 1..256 */
    uint32_t lds_bytes;            /* workgroup shared memory, up to 65536 */
    const uint32_t *user_data;
    uint32_t user_data_count;      /* 0..16 */
    uint32_t workgroup_size[3];    /* threads per workgroup, product <= 1024 */
    uint32_t grid_workgroups[3];   /* workgroups per dimension, each >= 1 */
    /* Every buffer the shader reads or writes must be listed so the kernel
     * keeps it resident for the dispatch. */
    kiln_gpu_buffer *const *buffers;
    uint32_t buffer_count;         /* 0..64 */
    /* Optional overrides used by the code-object launcher. When zero, the
     * dispatch derives the compute registers itself. */
    uint32_t compute_pgm_rsrc2;
    uint32_t compute_pgm_rsrc3;
    uint32_t wavefront_size;       /* 0, 32 or 64; 0 selects 32 */
};

/* Run one dispatch on compute ring 0 and wait for it to finish. Caches are
 * invalidated before the shader starts and written back before return, so
 * results are visible through kiln_gpu_buffer_map. Returns -ENOTSUP on GPUs
 * whose graphics IP is not GFX11, and -EIO if the shader hung the queue. */
int kiln_gpu_dispatch(kiln_gpu *gpu, const struct kiln_gpu_dispatch *dispatch);

/* A loaded AMDHSA code object (the output of clang + ld.lld for
 * amdgcn-amd-amdhsa). It owns GPU memory holding the kernel code and its
 * read-only data, plus the kernel descriptors parsed from the object. */
typedef struct kiln_gpu_code_object kiln_gpu_code_object;

struct kiln_gpu_kernel_info {
    char name[64];
    uint64_t code_offset;         /* byte offset of the entry point in the object */
    uint64_t kernarg_size;        /* bytes of the kernarg segment */
    uint32_t group_segment_size;  /* LDS bytes */
    uint32_t private_segment_size;
    uint32_t vgpr_count;
    uint32_t sgpr_count;
    uint32_t wavefront_size;
    uint32_t max_flat_workgroup_size;  /* from metadata, 0 when absent */
};

/* One formal parameter of a kernel, recovered from the code object's
 * NT_AMDGPU_METADATA note. Layout and value kind come from the compiler, so a
 * caller can build the kernarg image without hard-coding the ABI. */
enum kiln_gpu_kernel_arg_kind {
    KILN_GPU_ARG_BY_VALUE = 1,
    KILN_GPU_ARG_GLOBAL_BUFFER = 2,
    KILN_GPU_ARG_LOCAL_BUFFER = 3,
    KILN_GPU_ARG_OTHER = 4
};

struct kiln_gpu_kernel_arg {
    uint32_t offset;         /* byte offset in the kernarg segment */
    uint32_t size;           /* size of the argument as stored */
    uint32_t kind;           /* enum kiln_gpu_kernel_arg_kind */
    uint32_t address_space;  /* AMDHSA address space: private=0, global=1,
                              * constant=2, local=3, generic=4 */
    uint32_t is_const;       /* non-zero when the metadata marks it const */
};

/* Load a code object from memory. The loader requires a GFX11 target and
 * returns -ENOTSUP otherwise. The buffer keeps a copy of the object image, so
 * 'image' may be freed by the caller afterwards. */
int kiln_gpu_code_object_load(kiln_gpu *gpu, const void *image, uint64_t size,
                                kiln_gpu_code_object **out_object);
void kiln_gpu_code_object_free(kiln_gpu_code_object *object);
int kiln_gpu_code_object_kernel_count(const kiln_gpu_code_object *object);
int kiln_gpu_code_object_kernel_info(const kiln_gpu_code_object *object, int index,
                                       struct kiln_gpu_kernel_info *out_info);
int kiln_gpu_code_object_find_kernel(const kiln_gpu_code_object *object, const char *name);
/* GPU virtual address of a kernel's AMDHSA descriptor (.kd), for the
 * kernel_object field of an AQL dispatch. 0 when the index is invalid. */
uint64_t kiln_gpu_code_object_kernel_descriptor(const kiln_gpu_code_object *object, int index);
/* The code object's backing buffer, whose GPU address is a valid kernarg
 * destination for an AQL dispatch in the same VM. The object owns the buffer:
 * do not pass it to kiln_gpu_buffer_free; it is released by
 * kiln_gpu_code_object_free. */
kiln_gpu_buffer *kiln_gpu_code_object_buffer(const kiln_gpu_code_object *object);

/* Number of formal parameters and their metadata. Returns a negative errno on
 * bad arguments, or a count that may be zero when the object carries no
 * metadata note (older or hand-written objects). */
int kiln_gpu_code_object_kernel_arg_count(const kiln_gpu_code_object *object, int index);
int kiln_gpu_code_object_kernel_arg_info(const kiln_gpu_code_object *object, int index,
                                           int arg_index, struct kiln_gpu_kernel_arg *out_info);

/* A value supplied for one formal parameter, in declaration order. For
 * KILN_GPU_ARG_GLOBAL_BUFFER the driver reads the buffer's GPU address; for
 * KILN_GPU_ARG_BY_VALUE it copies 'data'. Other kinds are written as zero so
 * local and hidden arguments keep their ABI slot. */
struct kiln_gpu_kernel_arg_value {
    const kiln_gpu_buffer *buffer;
    const void *data;
};

/* Pack 'values' into the kernel's kernarg segment. 'out' must hold at least
 * the kernel's kernarg_size bytes, and 'out_size' is its capacity. The bytes
 * can then be passed verbatim as kiln_gpu_kernel.kernarg. */
int kiln_gpu_kernel_pack_kernarg(const kiln_gpu_code_object *object, int index,
                                   const struct kiln_gpu_kernel_arg_value *values,
                                   uint32_t value_count, void *out, uint64_t out_size);

struct kiln_gpu_kernel {
    int kernel_index;
    uint32_t workgroup_size[3];
    uint32_t grid_workgroups[3];
    const void *kernarg;           /* packed kernarg segment, kernarg_size bytes */
    kiln_gpu_buffer *const *buffers;
    uint32_t buffer_count;
};

/* Launch a kernel from a loaded code object and wait for it to finish.
 * Supports GFX11, GFX12 (RDNA4), and GFX9 (CDNA2/CDNA3) code objects. Uses a
 * lazily created persistent KFD AQL queue and mapped kernarg ring for
 * zero-syscall dispatch whenever KFD is available, falling back to cached
 * GFX11 compute PM4 CS when KFD is unavailable. -ENOTSUP is returned when a
 * kernel requires KFD (scratch/non-GFX11) and /dev/kfd is unusable. */
int kiln_gpu_launch_kernel(kiln_gpu *gpu, const kiln_gpu_code_object *object,
                             const struct kiln_gpu_kernel *kernel);

/* Asynchronous zero-syscall kernel launch through the persistent KFD AQL queue
 * and mapped kernarg ring. Set barrier != 0 to enforce ordering after prior
 * queued dispatches. Call kiln_gpu_wait_idle() to wait for completion. Falls
 * back to synchronous PM4 dispatch if KFD is unavailable and the kernel does
 * not require KFD. */
int kiln_gpu_launch_kernel_async(kiln_gpu *gpu, const kiln_gpu_code_object *object,
                                   const struct kiln_gpu_kernel *kernel, int barrier);

/* Flush any batched asynchronous GPU kernels by ringing the queue doorbell. */
int kiln_gpu_flush(kiln_gpu *gpu);

/* Wait for all previously enqueued asynchronous GPU kernels to complete.
 * timeout_ms == UINT32_MAX waits indefinitely. */
int kiln_gpu_wait_idle(kiln_gpu *gpu, uint32_t timeout_ms);

/* Captured AQL dispatch graph for zero-overhead replay of repeated compute
 * sequences (e.g. autoregressive LLM decode graphs). */
typedef struct kiln_gpu_graph kiln_gpu_graph;

/* Begin capturing subsequent kiln_gpu_launch_kernel_async() calls on gpu
 * while still executing them normally. Only one capture may be active at a
 * time per gpu. */
int kiln_gpu_graph_begin(kiln_gpu *gpu, kiln_gpu_graph **out);

/* Finalize an active capture, uploading all captured kernargs into a single
 * persistent GPU buffer so replays incur zero kernarg copies or validation. */
int kiln_gpu_graph_end(kiln_gpu *gpu, kiln_gpu_graph *graph);

/* Replay all captured dispatches directly into the persistent KFD AQL queue
 * and ring the doorbell. */
int kiln_gpu_graph_replay(kiln_gpu *gpu, const kiln_gpu_graph *graph);

/* Number of kernel dispatches stored in a finalized graph. */
uint32_t kiln_gpu_graph_count(const kiln_gpu_graph *graph);

/* Release a captured graph and its persistent GPU kernarg buffer. */
void kiln_gpu_graph_destroy(kiln_gpu_graph *graph);

#ifdef __cplusplus
}
#endif
#endif
