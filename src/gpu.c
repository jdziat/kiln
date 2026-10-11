#define _GNU_SOURCE
#include <amdoss/gpu.h>

#include <amdgpu.h>
#include <drm/amdgpu_drm.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

struct amdoss_gpu { int fd; amdgpu_device_handle device; struct amdoss_gpu_identity identity; };
struct amdoss_gpu_buffer { amdoss_gpu *gpu; amdgpu_bo_handle bo; uint64_t size; void *mapping; };

static int result(int value) { return value > 0 ? -value : value; }
static int check_gpu(const amdoss_gpu *gpu) { return gpu && gpu->device ? 0 : -EINVAL; }

/* The render-node's sysfs device is the authoritative PCI identity. */
static uint32_t pci_device_id_for_fd(int fd) {
    struct stat st;
    char path[96], text[32];
    if (fstat(fd, &st) || !S_ISCHR(st.st_mode)) return 0;
    int n = snprintf(path, sizeof(path), "/sys/dev/char/%u:%u/device/device",
                     major(st.st_rdev), minor(st.st_rdev));
    if (n < 0 || (size_t)n >= sizeof(path)) return 0;
    FILE *file = fopen(path, "r");
    if (!file || !fgets(text, sizeof(text), file)) { if (file) fclose(file); return 0; }
    fclose(file);
    unsigned value = 0;
    return sscanf(text, "%x", &value) == 1 ? value : 0;
}

int amdoss_gpu_open(const char *path, amdoss_gpu **out_gpu) {
    if (!out_gpu) return -EINVAL;
    *out_gpu = NULL;
    amdoss_gpu *gpu = calloc(1, sizeof(*gpu));
    if (!gpu) return -ENOMEM;
    gpu->fd = open(path ? path : "/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    if (gpu->fd < 0) { int e = -errno; free(gpu); return e; }
    uint32_t major = 0, minor = 0;
    int r = result(amdgpu_device_initialize(gpu->fd, &major, &minor, &gpu->device));
    if (r) { close(gpu->fd); free(gpu); return r; }
    struct amdgpu_gpu_info info;
    memset(&info, 0, sizeof(info));
    r = result(amdgpu_query_gpu_info(gpu->device, &info));
    if (r) { amdgpu_device_deinitialize(gpu->device); close(gpu->fd); free(gpu); return r; }
    gpu->identity.pci_vendor_id = 0x1002;
    /* On AMD ASICs the asic id is a useful fallback when sysfs is hidden. */
    gpu->identity.pci_device_id = pci_device_id_for_fd(gpu->fd);
    if (!gpu->identity.pci_device_id) gpu->identity.pci_device_id = info.asic_id;
    gpu->identity.drm_major = major; gpu->identity.drm_minor = minor;
    gpu->identity.asic_id = info.asic_id; gpu->identity.family_id = info.family_id;
    gpu->identity.chip_revision = info.chip_rev; gpu->identity.compute_units = info.cu_active_number;
    gpu->identity.shader_engines = info.num_shader_engines;
    gpu->identity.max_engine_clock_hz = info.max_engine_clk * 1000;
    *out_gpu = gpu;
    return 0;
}

void amdoss_gpu_close(amdoss_gpu *gpu) {
    if (!gpu) return;
    if (gpu->device) amdgpu_device_deinitialize(gpu->device);
    if (gpu->fd >= 0) close(gpu->fd);
    free(gpu);
}

int amdoss_gpu_get_identity(amdoss_gpu *gpu, struct amdoss_gpu_identity *out) {
    if (!out || check_gpu(gpu)) return -EINVAL;
    *out = gpu->identity; return 0;
}

int amdoss_gpu_get_memory(amdoss_gpu *gpu, struct amdoss_gpu_memory *out) {
    if (!out || check_gpu(gpu)) return -EINVAL;
    struct drm_amdgpu_memory_info info;
    memset(&info, 0, sizeof(info));
    int r = result(amdgpu_query_info(gpu->device, AMDGPU_INFO_MEMORY, sizeof(info), &info));
    if (r) return r;
    out->vram_total = info.vram.total_heap_size; out->vram_used = info.vram.heap_usage;
    out->visible_vram_total = info.cpu_accessible_vram.total_heap_size;
    out->gtt_total = info.gtt.total_heap_size; out->gtt_used = info.gtt.heap_usage;
    return 0;
}

int amdoss_gpu_buffer_alloc(amdoss_gpu *gpu, uint64_t size, enum amdoss_gpu_heap heap,
                            amdoss_gpu_buffer **out) {
    if (!out || !size || check_gpu(gpu)) return -EINVAL;
    *out = NULL;
    struct amdgpu_bo_alloc_request request;
    memset(&request, 0, sizeof(request));
    request.alloc_size = size;
    if (heap == AMDOSS_GPU_HEAP_GTT) request.preferred_heap = AMDGPU_GEM_DOMAIN_GTT;
    else if (heap == AMDOSS_GPU_HEAP_VRAM) request.preferred_heap = AMDGPU_GEM_DOMAIN_VRAM;
    else return -EINVAL;
    amdoss_gpu_buffer *buffer = calloc(1, sizeof(*buffer));
    if (!buffer) return -ENOMEM;
    int r = result(amdgpu_bo_alloc(gpu->device, &request, &buffer->bo));
    if (r) { free(buffer); return r; }
    buffer->gpu = gpu; buffer->size = size; *out = buffer;
    return 0;
}

int amdoss_gpu_buffer_map(amdoss_gpu_buffer *buffer, void **out) {
    if (!buffer || !out || !buffer->bo) return -EINVAL;
    if (!buffer->mapping) { int r = result(amdgpu_bo_cpu_map(buffer->bo, &buffer->mapping)); if (r) return r; }
    *out = buffer->mapping; return 0;
}

int amdoss_gpu_buffer_unmap(amdoss_gpu_buffer *buffer) {
    if (!buffer || !buffer->bo) return -EINVAL;
    if (!buffer->mapping) return 0;
    int r = result(amdgpu_bo_cpu_unmap(buffer->bo));
    if (!r) buffer->mapping = NULL;
    return r;
}

void amdoss_gpu_buffer_free(amdoss_gpu_buffer *buffer) {
    if (!buffer) return;
    if (buffer->mapping) (void)amdgpu_bo_cpu_unmap(buffer->bo);
    if (buffer->bo) (void)amdgpu_bo_free(buffer->bo);
    free(buffer);
}

uint64_t amdoss_gpu_buffer_size(const amdoss_gpu_buffer *buffer) { return buffer ? buffer->size : 0; }

int amdoss_gpu_sdma_copy(amdoss_gpu *gpu, amdoss_gpu_buffer *dst, uint64_t dst_offset,
                         amdoss_gpu_buffer *src, uint64_t src_offset, uint64_t bytes) {
    if (check_gpu(gpu) || !dst || !src || dst->gpu != gpu || src->gpu != gpu ||
        dst_offset > dst->size || src_offset > src->size || bytes > dst->size - dst_offset ||
        bytes > src->size - src_offset) return -EINVAL;
    return -ENOTSUP;
}
