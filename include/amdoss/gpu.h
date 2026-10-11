#ifndef AMDOSS_GPU_H
#define AMDOSS_GPU_H

/* Small, stable userspace interface over the upstream amdgpu DRM ABI.
 * All functions return zero on success or a negative errno value. */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct amdoss_gpu amdoss_gpu;
typedef struct amdoss_gpu_buffer amdoss_gpu_buffer;

enum amdoss_gpu_heap {
    AMDOSS_GPU_HEAP_GTT = 1,  /* CPU-visible, GPU-accessible system memory */
    AMDOSS_GPU_HEAP_VRAM = 2 /* local/APU VRAM; mapping is driver dependent */
};

struct amdoss_gpu_identity {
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

struct amdoss_gpu_memory {
    uint64_t vram_total;
    uint64_t vram_used;
    uint64_t visible_vram_total;
    uint64_t gtt_total;
    uint64_t gtt_used;
};

/* NULL selects a usable AMD PCI render node discovered by libdrm. An explicit
 * path selects that device only; the kernel driver must identify as amdgpu.
 * Render nodes need no DRM master. Selection order is libdrm's enumeration
 * order; use an explicit path when choosing among multiple AMD GPUs. */
int amdoss_gpu_open(const char *path, amdoss_gpu **out_gpu);
/* Free all buffers before closing their owning device. Calls on the same
 * device/buffer require caller-side synchronization. */
void amdoss_gpu_close(amdoss_gpu *gpu);
int amdoss_gpu_get_identity(amdoss_gpu *gpu, struct amdoss_gpu_identity *out_identity);
int amdoss_gpu_get_memory(amdoss_gpu *gpu, struct amdoss_gpu_memory *out_memory);

int amdoss_gpu_buffer_alloc(amdoss_gpu *gpu, uint64_t size,
                            enum amdoss_gpu_heap heap, amdoss_gpu_buffer **out_buffer);
int amdoss_gpu_buffer_map(amdoss_gpu_buffer *buffer, void **out_address);
int amdoss_gpu_buffer_unmap(amdoss_gpu_buffer *buffer);
void amdoss_gpu_buffer_free(amdoss_gpu_buffer *buffer);
uint64_t amdoss_gpu_buffer_size(const amdoss_gpu_buffer *buffer);

/* Submit a synchronous, non-overlapping SDMA 6.0 linear copy. The current
 * Strix Halo implementation accepts up to 4 MiB per call and returns
 * -ENOTSUP on a device whose DMA packet ABI is not SDMA 6.0. */
int amdoss_gpu_sdma_copy(amdoss_gpu *gpu, amdoss_gpu_buffer *dst, uint64_t dst_offset,
                         amdoss_gpu_buffer *src, uint64_t src_offset, uint64_t bytes);
/* Copy an arbitrary non-overlapping range by issuing the required SDMA 6.0
 * packets. This is synchronous and preserves the same device restrictions as
 * amdoss_gpu_sdma_copy. */
int amdoss_gpu_copy(amdoss_gpu *gpu, amdoss_gpu_buffer *dst, uint64_t dst_offset,
                    amdoss_gpu_buffer *src, uint64_t src_offset, uint64_t bytes);

#ifdef __cplusplus
}
#endif
#endif
