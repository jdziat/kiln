#define _GNU_SOURCE
#include <amdoss/gpu.h>

#include <amdgpu.h>
#include <xf86drm.h>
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

/* SDMA 6.0 COPY_LINEAR packet, from the open amdgpu SDMA 6.0 packet ABI.
 * The packet is seven dwords: header, byte count minus one, parameters,
 * source address low/high, then destination address low/high. */
#define SDMA6_OP_COPY 1u
#define SDMA6_SUBOP_COPY_LINEAR 0u
#define SDMA6_COPY_LINEAR_DWORDS 7u
#define AMDOSS_GPU_PAGE_SIZE 4096u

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

static int open_gpu_node(const char *path, amdoss_gpu **out_gpu) {
    amdoss_gpu *gpu = calloc(1, sizeof(*gpu));
    if (!gpu) return -ENOMEM;
    gpu->fd = open(path, O_RDWR | O_CLOEXEC);
    if (gpu->fd < 0) { int e = -errno; free(gpu); return e; }
    drmVersionPtr version = drmGetVersion(gpu->fd);
    if (!version) {
        int error = errno ? -errno : -ENODEV;
        close(gpu->fd);
        free(gpu);
        return error;
    }
    int compatible = version->name_len == 6 &&
                     version->name && !memcmp(version->name, "amdgpu", 6);
    drmFreeVersion(version);
    if (!compatible) { close(gpu->fd); free(gpu); return -ENODEV; }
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

int amdoss_gpu_open(const char *path, amdoss_gpu **out_gpu) {
    if (!out_gpu) return -EINVAL;
    *out_gpu = NULL;
    if (path) return open_gpu_node(path, out_gpu);

    int capacity = drmGetDevices2(0, NULL, 0);
    if (capacity < 0) return capacity;
    if (!capacity) return -ENODEV;
    drmDevicePtr *devices = calloc((size_t)capacity, sizeof(*devices));
    if (!devices) return -ENOMEM;
    int count = drmGetDevices2(0, devices, capacity);
    if (count < 0) { free(devices); return count; }
    int rc = -ENODEV;
    for (int i = 0; i < count; ++i) {
        drmDevicePtr device = devices[i];
        if (device->bustype != DRM_BUS_PCI || !device->deviceinfo.pci ||
            device->deviceinfo.pci->vendor_id != 0x1002 ||
            !(device->available_nodes & (1 << DRM_NODE_RENDER))) continue;
        int candidate = open_gpu_node(device->nodes[DRM_NODE_RENDER], out_gpu);
        if (!candidate) { rc = 0; break; }
        /* Preserve useful access/initialization errors over unrelated nodes. */
        if (candidate != -ENODEV && candidate != -ENOTTY) rc = candidate;
    }
    drmFreeDevices(devices, count);
    free(devices);
    return rc;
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

struct gpu_va_mapping {
    amdgpu_va_handle range;
    uint64_t address;
    uint64_t size;
    amdgpu_bo_handle bo;
    int mapped;
};

static int map_gpu_va(amdoss_gpu *gpu, amdgpu_bo_handle bo, uint64_t size,
                      uint64_t flags, struct gpu_va_mapping *mapping) {
    memset(mapping, 0, sizeof(*mapping));
    if (size > UINT64_MAX - (AMDOSS_GPU_PAGE_SIZE - 1)) return -EOVERFLOW;
    size = (size + AMDOSS_GPU_PAGE_SIZE - 1) & ~(uint64_t)(AMDOSS_GPU_PAGE_SIZE - 1);
    int r = result(amdgpu_va_range_alloc(gpu->device, amdgpu_gpu_va_range_general,
        size, AMDOSS_GPU_PAGE_SIZE, 0, &mapping->address, &mapping->range, 0));
    if (r) return r;
    mapping->size = size;
    mapping->bo = bo;
    r = result(amdgpu_bo_va_op(bo, 0, size, mapping->address, flags, AMDGPU_VA_OP_MAP));
    if (r) { (void)amdgpu_va_range_free(mapping->range); mapping->range = NULL; return r; }
    mapping->mapped = 1;
    return 0;
}

static void unmap_gpu_va(struct gpu_va_mapping *mapping) {
    if (!mapping->range) return;
    if (mapping->mapped)
        (void)amdgpu_bo_va_op(mapping->bo, 0, mapping->size, mapping->address, 0,
                               AMDGPU_VA_OP_UNMAP);
    (void)amdgpu_va_range_free(mapping->range);
}

int amdoss_gpu_sdma_copy(amdoss_gpu *gpu, amdoss_gpu_buffer *dst, uint64_t dst_offset,
                         amdoss_gpu_buffer *src, uint64_t src_offset, uint64_t bytes) {
    if (check_gpu(gpu) || !dst || !src || dst->gpu != gpu || src->gpu != gpu ||
        dst_offset > dst->size || src_offset > src->size || bytes > dst->size - dst_offset ||
        bytes > src->size - src_offset) return -EINVAL;
    if (!bytes) return 0;
    /* Match the kernel SDMA 6.0 copy_max_bytes per packet. */
    if (bytes > 0x400000) return -E2BIG;
    if (src == dst && src_offset < dst_offset + bytes &&
        dst_offset < src_offset + bytes) return -EINVAL;
    struct drm_amdgpu_info_hw_ip ip = {0};
    int query = result(amdgpu_query_hw_ip_info(gpu->device, AMDGPU_HW_IP_DMA, 0, &ip));
    if (query) return query;
    if (ip.hw_ip_version_major != 6 || ip.hw_ip_version_minor != 0 ||
        !(ip.available_rings & 1) || !ip.ib_size_alignment ||
        ip.ib_size_alignment > AMDOSS_GPU_PAGE_SIZE ||
        ip.ib_start_alignment > AMDOSS_GPU_PAGE_SIZE) return -ENOTSUP;

    int r;
    struct gpu_va_mapping src_va, dst_va, ib_va;
    memset(&src_va, 0, sizeof(src_va)); memset(&dst_va, 0, sizeof(dst_va)); memset(&ib_va, 0, sizeof(ib_va));
    amdgpu_bo_handle ib_bo = NULL;
    amdgpu_bo_list_handle resources = NULL;
    amdgpu_context_handle context = NULL;
    void *ib_map = NULL;
    struct amdgpu_bo_alloc_request alloc = {0};

    r = map_gpu_va(gpu, src->bo, src->size,
                   AMDGPU_VM_PAGE_READABLE | AMDGPU_VM_PAGE_WRITEABLE, &src_va);
    if (r) goto done;
    r = map_gpu_va(gpu, dst->bo, dst->size,
                   AMDGPU_VM_PAGE_READABLE | AMDGPU_VM_PAGE_WRITEABLE, &dst_va);
    if (r) goto done;
    alloc.alloc_size = AMDOSS_GPU_PAGE_SIZE;
    alloc.preferred_heap = AMDGPU_GEM_DOMAIN_GTT;
    r = result(amdgpu_bo_alloc(gpu->device, &alloc, &ib_bo));
    if (r) goto done;
    r = map_gpu_va(gpu, ib_bo, AMDOSS_GPU_PAGE_SIZE,
                   AMDGPU_VM_PAGE_READABLE | AMDGPU_VM_PAGE_EXECUTABLE, &ib_va);
    if (r) goto done;
    r = result(amdgpu_bo_cpu_map(ib_bo, &ib_map));
    if (r) goto done;
    memset(ib_map, 0, AMDOSS_GPU_PAGE_SIZE);
    uint32_t *packet = ib_map;
    packet[0] = SDMA6_OP_COPY | (SDMA6_SUBOP_COPY_LINEAR << 8);
    packet[1] = (uint32_t)(bytes - 1);
    packet[2] = 0;
    packet[3] = (uint32_t)(src_va.address + src_offset);
    packet[4] = (uint32_t)((src_va.address + src_offset) >> 32);
    packet[5] = (uint32_t)(dst_va.address + dst_offset);
    packet[6] = (uint32_t)((dst_va.address + dst_offset) >> 32);
    r = result(amdgpu_bo_cpu_unmap(ib_bo));
    if (r) goto done;
    ib_map = NULL;
    amdgpu_bo_handle bos[] = { src->bo, dst->bo, ib_bo };
    r = result(amdgpu_bo_list_create(gpu->device, 3, bos, NULL, &resources));
    if (r) goto done;
    r = result(amdgpu_cs_ctx_create(gpu->device, &context));
    if (r) goto done;
    uint32_t ib_bytes = SDMA6_COPY_LINEAR_DWORDS * sizeof(uint32_t);
    ib_bytes = ((ib_bytes + ip.ib_size_alignment - 1) / ip.ib_size_alignment) * ip.ib_size_alignment;
    if (ib_bytes > AMDOSS_GPU_PAGE_SIZE || ib_bytes % sizeof(uint32_t)) { r = -ENOTSUP; goto done; }
    struct amdgpu_cs_ib_info ib = { .ib_mc_address = ib_va.address, .size = ib_bytes / sizeof(uint32_t) };
    struct amdgpu_cs_request request = { .ip_type = AMDGPU_HW_IP_DMA, .ring = 0,
        .resources = resources, .number_of_ibs = 1, .ibs = &ib };
    r = result(amdgpu_cs_submit(context, 0, &request, 1));
    if (r) goto done;
    struct amdgpu_cs_fence fence = { .context = context, .ip_type = AMDGPU_HW_IP_DMA,
        .ring = 0, .fence = request.seq_no };
    uint32_t expired = 0;
    /* Keep VA and the IB alive until completion, including across signals.
     * The kernel scheduler handles a wedged engine and signals its fence. */
    do {
        r = result(amdgpu_cs_query_fence_status(&fence, UINT64_MAX, 0, &expired));
    } while (r == -EINTR || (!r && !expired));
done:
    if (ib_map) (void)amdgpu_bo_cpu_unmap(ib_bo);
    if (context) (void)amdgpu_cs_ctx_free(context);
    if (resources) (void)amdgpu_bo_list_destroy(resources);
    unmap_gpu_va(&ib_va);
    if (ib_bo) (void)amdgpu_bo_free(ib_bo);
    unmap_gpu_va(&dst_va); unmap_gpu_va(&src_va);
    return r;
}

int amdoss_gpu_copy(amdoss_gpu *gpu, amdoss_gpu_buffer *dst, uint64_t dst_offset,
                    amdoss_gpu_buffer *src, uint64_t src_offset, uint64_t bytes) {
    if (check_gpu(gpu) || !dst || !src || dst->gpu != gpu || src->gpu != gpu ||
        dst_offset > dst->size || src_offset > src->size || bytes > dst->size - dst_offset ||
        bytes > src->size - src_offset) return -EINVAL;
    if (src == dst && src_offset < dst_offset + bytes && dst_offset < src_offset + bytes)
        return -EINVAL;
    while (bytes) {
        uint64_t chunk = bytes > 0x400000 ? 0x400000 : bytes;
        int r = amdoss_gpu_sdma_copy(gpu, dst, dst_offset, src, src_offset, chunk);
        if (r) return r;
        dst_offset += chunk;
        src_offset += chunk;
        bytes -= chunk;
    }
    return 0;
}
