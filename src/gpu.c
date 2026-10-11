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
struct gpu_va_mapping {
    amdgpu_va_handle range;
    uint64_t address;
    uint64_t size;
    amdgpu_bo_handle bo;
    int mapped;
};
struct amdoss_gpu_buffer { amdoss_gpu *gpu; amdgpu_bo_handle bo; uint64_t size; void *mapping; struct gpu_va_mapping va; };

/* SDMA 6.0 COPY_LINEAR packet, from the open amdgpu SDMA 6.0 packet ABI.
 * The packet is seven dwords: header, byte count minus one, parameters,
 * source address low/high, then destination address low/high. */
#define SDMA6_OP_COPY 1u
#define SDMA6_SUBOP_COPY_LINEAR 0u
#define SDMA6_COPY_LINEAR_DWORDS 7u
#define AMDOSS_GPU_PAGE_SIZE 4096u

/* PM4 type-3 packets and GFX 11 compute registers, from the upstream amdgpu
 * nvd.h and gc_11_0_0/gc_11_5_0 register headers. Register numbers are dword
 * offsets in GC segment 0, which starts at dword 0x1260 on GFX 11. */
#define PM4_TYPE3(op, count) ((3u << 30) | (((count) - 1u) << 16) | ((op) << 8) | 2u)
#define PM4_NOP 0x10u
#define PM4_DISPATCH_DIRECT 0x15u
#define PM4_SET_SH_REG 0x76u
#define PM4_SH_REG(reg) ((reg) + 0x1260u - 0x2c00u)
#define GFX11_COMPUTE_START_X 0x1ba4u
#define GFX11_COMPUTE_PGM_LO 0x1bacu
#define GFX11_COMPUTE_PGM_RSRC1 0x1bb2u
#define GFX11_COMPUTE_RESOURCE_LIMITS 0x1bb5u
#define GFX11_COMPUTE_PGM_RSRC3 0x1bc8u
#define GFX11_COMPUTE_USER_DATA_0 0x1be0u
#define GFX11_PGM_RSRC1_FLOAT_DENORMS (0xc0u << 12)
#define GFX11_PGM_RSRC1_MEM_ORDERED (1u << 30)
#define GFX11_PGM_RSRC2_USER_SGPR(n) ((n) << 1)
#define GFX11_PGM_RSRC2_TGID_EN(dim) (1u << (7 + (dim)))
#define GFX11_PGM_RSRC2_TIDIG_COMP_CNT(n) ((n) << 11)
#define GFX11_PGM_RSRC2_LDS_SIZE(n) ((n) << 15)
#define GFX11_DISPATCH_COMPUTE_SHADER_EN (1u << 0)
#define GFX11_DISPATCH_FORCE_START_AT_000 (1u << 2)
#define GFX11_DISPATCH_ORDER_MODE (1u << 6)
#define GFX11_DISPATCH_CS_W32_EN (1u << 15)
#define GFX11_LDS_GRANULE 512u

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
    /* Every buffer has one stable GPU address for its whole lifetime. Shader
     * code may live in any buffer, so mappings are also executable. */
    r = map_gpu_va(gpu, buffer->bo, size, AMDGPU_VM_PAGE_READABLE |
                   AMDGPU_VM_PAGE_WRITEABLE | AMDGPU_VM_PAGE_EXECUTABLE, &buffer->va);
    if (r) { (void)amdgpu_bo_free(buffer->bo); free(buffer); return r; }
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
    unmap_gpu_va(&buffer->va);
    if (buffer->bo) (void)amdgpu_bo_free(buffer->bo);
    free(buffer);
}

uint64_t amdoss_gpu_buffer_size(const amdoss_gpu_buffer *buffer) { return buffer ? buffer->size : 0; }
uint64_t amdoss_gpu_buffer_address(const amdoss_gpu_buffer *buffer) { return buffer ? buffer->va.address : 0; }

/* Copy a packet stream into a fresh indirect buffer, submit it on ring 0 of
 * the given engine and wait for its fence. The kernel appends the fence and,
 * with AMDGPU_IB_FLAG_EMIT_MEM_SYNC, a full cache invalidation before the IB. */
static int submit_ib(amdoss_gpu *gpu, unsigned ip_type,
                     const struct drm_amdgpu_info_hw_ip *ip, uint32_t pad_word,
                     const uint32_t *words, uint32_t count, uint32_t ib_flags,
                     amdoss_gpu_buffer *const *buffers, uint32_t buffer_count) {
    uint32_t align = ip->ib_size_alignment ? ip->ib_size_alignment : 4;
    if (align % sizeof(uint32_t) || align > AMDOSS_GPU_PAGE_SIZE ||
        ip->ib_start_alignment > AMDOSS_GPU_PAGE_SIZE) return -ENOTSUP;
    uint64_t ib_bytes = (uint64_t)count * sizeof(uint32_t);
    ib_bytes = (ib_bytes + align - 1) / align * align;
    if (!count || ib_bytes > AMDOSS_GPU_PAGE_SIZE) return -E2BIG;
    if (buffer_count > 64) return -E2BIG;
    for (uint32_t i = 0; i < buffer_count; ++i)
        if (!buffers[i] || buffers[i]->gpu != gpu) return -EINVAL;

    amdoss_gpu_buffer *ib = NULL;
    amdgpu_bo_list_handle resources = NULL;
    amdgpu_context_handle context = NULL;
    amdgpu_bo_handle bos[65];
    void *map = NULL;
    int r = amdoss_gpu_buffer_alloc(gpu, AMDOSS_GPU_PAGE_SIZE, AMDOSS_GPU_HEAP_GTT, &ib);
    if (r) return r;
    r = amdoss_gpu_buffer_map(ib, &map);
    if (r) goto done;
    uint32_t *dwords = map;
    memcpy(dwords, words, count * sizeof(uint32_t));
    for (uint64_t i = count; i < ib_bytes / sizeof(uint32_t); ++i) dwords[i] = pad_word;
    r = amdoss_gpu_buffer_unmap(ib);
    if (r) goto done;
    for (uint32_t i = 0; i < buffer_count; ++i) bos[i] = buffers[i]->bo;
    bos[buffer_count] = ib->bo;
    r = result(amdgpu_bo_list_create(gpu->device, buffer_count + 1, bos, NULL, &resources));
    if (r) goto done;
    r = result(amdgpu_cs_ctx_create(gpu->device, &context));
    if (r) goto done;
    struct amdgpu_cs_ib_info info = { .flags = ib_flags, .ib_mc_address = ib->va.address,
        .size = (uint32_t)(ib_bytes / sizeof(uint32_t)) };
    struct amdgpu_cs_request request = { .ip_type = ip_type, .ring = 0,
        .resources = resources, .number_of_ibs = 1, .ibs = &info };
    r = result(amdgpu_cs_submit(context, 0, &request, 1));
    if (r) goto done;
    struct amdgpu_cs_fence fence = { .context = context, .ip_type = ip_type,
        .ring = 0, .fence = request.seq_no };
    uint32_t expired = 0;
    /* Keep the IB and every buffer alive until completion, including across
     * signals. The kernel scheduler resets a wedged engine and signals. */
    do {
        r = result(amdgpu_cs_query_fence_status(&fence, UINT64_MAX, 0, &expired));
    } while (r == -EINTR || (!r && !expired));
    if (!r) {
        /* A hung or reset context reports an error after the fence signals. */
        uint32_t state = 0, hangs = 0;
        if (!amdgpu_cs_query_reset_state(context, &state, &hangs) && state != AMDGPU_CTX_NO_RESET)
            r = -EIO;
    }
done:
    if (context) (void)amdgpu_cs_ctx_free(context);
    if (resources) (void)amdgpu_bo_list_destroy(resources);
    amdoss_gpu_buffer_free(ib);
    return r;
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
        !(ip.available_rings & 1)) return -ENOTSUP;

    uint32_t packet[SDMA6_COPY_LINEAR_DWORDS];
    uint64_t src_address = src->va.address + src_offset;
    uint64_t dst_address = dst->va.address + dst_offset;
    packet[0] = SDMA6_OP_COPY | (SDMA6_SUBOP_COPY_LINEAR << 8);
    packet[1] = (uint32_t)(bytes - 1);
    packet[2] = 0;
    packet[3] = (uint32_t)src_address;
    packet[4] = (uint32_t)(src_address >> 32);
    packet[5] = (uint32_t)dst_address;
    packet[6] = (uint32_t)(dst_address >> 32);
    amdoss_gpu_buffer *resources[] = { src, dst };
    return submit_ib(gpu, AMDGPU_HW_IP_DMA, &ip, 0, packet, SDMA6_COPY_LINEAR_DWORDS,
                     0, resources, 2);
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


/* ---- AMDHSA code object loader ---------------------------------------- */

/* Minimal ELF64 definitions, so the loader has no libelf dependency. */
#define ELF_E_MACHINE_AMDGPU 0xe0u
#define ELF_AMDGPU_MACH_MASK 0xffu
#define ELF_SHT_PROGBITS 1u
#define ELF_SHT_NOBITS 8u
#define ELF_SHF_ALLOC 2u
#define ELF_STT_FUNC 2u
#define ELF_STT_OBJECT 1u

struct elf64_header {
    unsigned char ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};

struct elf64_section {
    uint32_t name;
    uint32_t type;
    uint64_t flags, addr, offset, size;
    uint32_t link, info;
    uint64_t addralign, entsize;
};

struct elf64_symbol {
    uint32_t name;
    unsigned char info, other;
    uint16_t shndx;
    uint64_t value, size;
};

struct elf64_rela {
    uint64_t offset;
    uint64_t info;
    int64_t addend;
};

#define ELF_R_AMDGPU_RELATIVE64 13u
#define ELF_R_AMDGPU_ABS64 3u
#define ELF_R_AMDGPU_ABS32_LO 1u
#define ELF_R_AMDGPU_ABS32_HI 2u
#define ELF_R_AMDGPU_ABS32 6u
#define ELF_R_AMDGPU_REL32 4u
#define ELF_R_AMDGPU_REL32_LO 10u
#define ELF_R_AMDGPU_REL32_HI 11u

/* AMDHSA kernel descriptor, 64 bytes, from LLVM's AMDHSAKernelDescriptor.h. */
struct amdhsa_kernel_descriptor {
    uint32_t group_segment_fixed_size;
    uint32_t private_segment_fixed_size;
    uint32_t kernarg_size;
    uint8_t reserved0[4];
    int64_t kernel_code_entry_byte_offset;
    uint8_t reserved1[20];
    uint32_t compute_pgm_rsrc3;
    uint32_t compute_pgm_rsrc1;
    uint32_t compute_pgm_rsrc2;
    uint16_t kernel_code_properties;
    uint16_t kernarg_preload;   /* length in low 7 bits, offset in next 9 */
    uint8_t reserved3[4];
};
_Static_assert(sizeof(struct amdhsa_kernel_descriptor) == 64, "kernel descriptor layout");

struct amdoss_gpu_kernel_impl {
    char name[64];
    uint64_t entry_offset;
    uint64_t kernarg_size;
    uint32_t group_segment_size;
    uint32_t private_segment_size;
    uint32_t compute_pgm_rsrc1;
    uint32_t compute_pgm_rsrc2;
    uint32_t compute_pgm_rsrc3;
    uint32_t wavefront_size;
    uint16_t kernel_code_properties;
    uint16_t kernarg_preload;
};

struct amdoss_gpu_code_object {
    amdoss_gpu *gpu;
    amdoss_gpu_buffer *buffer;   /* holds every allocated section */
    uint32_t kernel_count;
    struct amdoss_gpu_kernel_impl *kernels;
};

static uint16_t read_le16(const unsigned char *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t read_le32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t read_le64(const unsigned char *p) {
    return (uint64_t)read_le32(p) | ((uint64_t)read_le32(p + 4) << 32);
}
static int range_ok(uint64_t offset, uint64_t length, uint64_t total) {
    return offset <= total && length <= total - offset;
}

static uint32_t descriptor_sgpr_count(uint32_t rsrc1) {
    return (((rsrc1 >> 6) & 0xf) + 1) * 8;
}
static uint32_t descriptor_vgpr_count(uint32_t rsrc1) {
    return ((rsrc1 & 0x3f) + 1) * 8;
}

int amdoss_gpu_code_object_load(amdoss_gpu *gpu, const void *image, uint64_t size,
                                amdoss_gpu_code_object **out_object) {
    if (out_object) *out_object = NULL;
    if (check_gpu(gpu) || !image || !out_object || size < sizeof(struct elf64_header))
        return -EINVAL;
    const unsigned char *base = image;
    const struct elf64_header *eh = (const struct elf64_header *)image;
    if (eh->ident[0] != 0x7f || eh->ident[1] != 'E' || eh->ident[2] != 'L' ||
        eh->ident[3] != 'F' || eh->ident[4] != 2 || eh->ident[5] != 1 ||
        read_le16((const unsigned char *)&eh->machine) != ELF_E_MACHINE_AMDGPU)
        return -EINVAL;
    uint32_t mach = read_le32((const unsigned char *)&eh->flags) & ELF_AMDGPU_MACH_MASK;
    /* GFX11 family targets only; the PM4 encoder below is GFX11 specific. */
    if (!((mach >= 0x41 && mach <= 0x47) || mach == 0x4a)) return -ENOTSUP;

    uint64_t shoff = read_le64((const unsigned char *)&eh->shoff);
    uint16_t shnum = read_le16((const unsigned char *)&eh->shnum);
    uint16_t shentsize = read_le16((const unsigned char *)&eh->shentsize);
    if (!shnum || shentsize < sizeof(struct elf64_section) ||
        !range_ok(shoff, (uint64_t)shnum * shentsize, size)) return -EINVAL;
    const unsigned char *sections = base + shoff;

    /* Sections keep their ELF virtual addresses inside the buffer. The buffer
     * is page aligned, so a section at a 256-byte-aligned vaddr (every code
     * object's .text) also lands 256-byte aligned, which GFX11 requires for
     * the kernel entry point. */
    uint64_t vaddr_max = 0;
    for (uint16_t i = 0; i < shnum; ++i) {
        const unsigned char *sp = sections + (uint64_t)i * shentsize;
        uint32_t type = read_le32(sp + 4);
        uint64_t flags = read_le64(sp + 8), addr = read_le64(sp + 16);
        uint64_t sec_size = read_le64(sp + 32);
        if (!(flags & ELF_SHF_ALLOC) || (type != ELF_SHT_PROGBITS && type != ELF_SHT_NOBITS))
            continue;
        if (addr + sec_size > vaddr_max) vaddr_max = addr + sec_size;
    }
    if (!vaddr_max) return -EINVAL;
    uint64_t image_size = vaddr_max;
    if (image_size > (1u << 28)) return -E2BIG;

    struct amdoss_gpu_code_object *object = calloc(1, sizeof(*object));
    if (!object) return -ENOMEM;
    object->gpu = gpu;
    void *map = NULL;
    int r = amdoss_gpu_buffer_alloc(gpu, image_size, AMDOSS_GPU_HEAP_GTT, &object->buffer);
    if (r) goto fail;
    r = amdoss_gpu_buffer_map(object->buffer, &map);
    if (r) goto fail;
    memset(map, 0, image_size);

    /* Copy each allocatable section and record the kernel descriptors. */
    uint32_t kernel_capacity = 0;
    for (uint16_t i = 0; i < shnum; ++i) {
        const unsigned char *sp = sections + (uint64_t)i * shentsize;
        uint32_t type = read_le32(sp + 4);
        uint64_t flags = read_le64(sp + 8), addr = read_le64(sp + 16);
        uint64_t offset = read_le64(sp + 24), sec_size = read_le64(sp + 32);
        if (!(flags & ELF_SHF_ALLOC) || (type != ELF_SHT_PROGBITS && type != ELF_SHT_NOBITS))
            continue;
        if (type == ELF_SHT_PROGBITS) {
            if (!range_ok(offset, sec_size, size) || addr + sec_size > image_size) {
                r = -EINVAL; goto fail;
            }
            memcpy((unsigned char *)map + addr, base + offset, sec_size);
        }
        /* Kernel descriptors live in a PROGBITS section in 64-byte strides. */
        for (uint64_t kd_off = 0; type == ELF_SHT_PROGBITS &&
             kd_off + sizeof(struct amdhsa_kernel_descriptor) <= sec_size; kd_off += 64) {
            const struct amdhsa_kernel_descriptor *kd =
                (const struct amdhsa_kernel_descriptor *)(base + offset + kd_off);
            /* The entry offset is relative to the descriptor's own address. */
            uint64_t kd_address = addr + kd_off;
            int64_t entry = (int64_t)kd_address +
                (int64_t)read_le64((const unsigned char *)&kd->kernel_code_entry_byte_offset);
            int reserved_clear = 1;
            for (int b = 0; b < 4; ++b) if (kd->reserved0[b]) reserved_clear = 0;
            for (int b = 0; b < 20; ++b) if (kd->reserved1[b]) reserved_clear = 0;
            for (int b = 0; b < 4; ++b) if (kd->reserved3[b]) reserved_clear = 0;
            /* A real descriptor points at code inside the allocatable image. */
            if (reserved_clear && entry > 0 && (uint64_t)entry < vaddr_max) {
                if (object->kernel_count == kernel_capacity) {
                    uint32_t next = kernel_capacity ? kernel_capacity * 2 : 4;
                    void *grown = realloc(object->kernels, next * sizeof(*object->kernels));
                    if (!grown) { r = -ENOMEM; goto fail; }
                    object->kernels = grown;
                    kernel_capacity = next;
                }
                struct amdoss_gpu_kernel_impl *k = &object->kernels[object->kernel_count++];
                memset(k, 0, sizeof(*k));
                k->entry_offset = (uint64_t)entry;
                k->kernarg_size = read_le32((const unsigned char *)&kd->kernarg_size);
                k->group_segment_size = read_le32((const unsigned char *)&kd->group_segment_fixed_size);
                k->private_segment_size = read_le32((const unsigned char *)&kd->private_segment_fixed_size);
                k->compute_pgm_rsrc1 = read_le32((const unsigned char *)&kd->compute_pgm_rsrc1);
                k->compute_pgm_rsrc2 = read_le32((const unsigned char *)&kd->compute_pgm_rsrc2);
                k->compute_pgm_rsrc3 = read_le32((const unsigned char *)&kd->compute_pgm_rsrc3);
                k->kernel_code_properties = read_le16((const unsigned char *)&kd->kernel_code_properties);
                k->kernarg_preload = read_le16((const unsigned char *)&kd->kernarg_preload);
                k->wavefront_size = (k->kernel_code_properties & (1u << 10)) ? 32 : 64;
            }
        }
    }
    if (!object->kernel_count) { r = -ENOENT; goto fail; }

    /* Recover kernel names from the ".kd" symbols. The descriptor sections and
     * their symbols are both emitted in kernel order, so the Nth .kd symbol
     * names the Nth descriptor found above. */
    uint32_t name_index = 0;
    for (uint16_t i = 0; i < shnum && name_index < object->kernel_count; ++i) {
        const unsigned char *sp = sections + (uint64_t)i * shentsize;
        if (read_le32(sp + 4) != 2 /* SHT_SYMTAB, not the dynamic table */) continue;
        uint64_t offset = read_le64(sp + 24), sym_size = read_le64(sp + 32);
        uint64_t entsize = read_le64(sp + 56);
        uint32_t link = read_le32(sp + 40);
        if (link >= shnum || entsize < sizeof(struct elf64_symbol) ||
            !range_ok(offset, sym_size, size)) continue;
        const unsigned char *strsp = sections + (uint64_t)link * shentsize;
        uint64_t str_off = read_le64(strsp + 24), str_size = read_le64(strsp + 32);
        if (!range_ok(str_off, str_size, size)) continue;
        const char *strtab = (const char *)(base + str_off);
        for (uint64_t o = 0; o + entsize <= sym_size && name_index < object->kernel_count; o += entsize) {
            const unsigned char *sym = base + offset + o;
            uint32_t name_off = read_le32(sym);
            if (name_off >= str_size) continue;
            const char *symbol_name = strtab + name_off;
            size_t name_len = strnlen(symbol_name, str_size - name_off);
            if (name_len < 3 || strcmp(symbol_name + name_len - 3, ".kd")) continue;
            snprintf(object->kernels[name_index].name, sizeof(object->kernels[name_index].name),
                     "%.*s", (int)(name_len - 3), symbol_name);
            name_index++;
        }
    }
    if (name_index != object->kernel_count) { r = -EINVAL; goto fail; }

    /* Apply the absolute/relative relocations lld may have emitted. */
    for (uint16_t i = 0; i < shnum; ++i) {
        const unsigned char *sp = sections + (uint64_t)i * shentsize;
        if (read_le32(sp + 4) != 4 /* SHT_RELA */) continue;
        uint64_t offset = read_le64(sp + 24), rela_size = read_le64(sp + 32);
        uint64_t entsize = read_le64(sp + 56);
        if (entsize < sizeof(struct elf64_rela) || !range_ok(offset, rela_size, size)) {
            r = -EINVAL; goto fail;
        }
        for (uint64_t o = 0; o + entsize <= rela_size; o += entsize) {
            const struct elf64_rela *rel = (const struct elf64_rela *)(base + offset + o);
            uint64_t at = read_le64((const unsigned char *)&rel->offset);
            uint32_t kind = (uint32_t)(read_le64((const unsigned char *)&rel->info) & 0xffffffffu);
            int64_t addend = (int64_t)read_le64((const unsigned char *)&rel->addend);
            if (at >= vaddr_max) continue;
            unsigned char *slot = (unsigned char *)map + at;
            uint64_t gpu_address = amdoss_gpu_buffer_address(object->buffer) + at;
            switch (kind) {
            case ELF_R_AMDGPU_RELATIVE64: case ELF_R_AMDGPU_ABS64:
                if (at + 8 > image_size) { r = -EINVAL; goto fail; }
                {
                    uint64_t value = (uint64_t)addend + (kind == ELF_R_AMDGPU_ABS64 ? gpu_address : 0);
                    for (int b = 0; b < 8; ++b) slot[b] = (unsigned char)(value >> (8 * b));
                }
                break;
            case ELF_R_AMDGPU_ABS32_LO: case ELF_R_AMDGPU_ABS32:
                if (at + 4 > image_size) { r = -EINVAL; goto fail; }
                {
                    uint32_t value = (uint32_t)((uint64_t)addend + gpu_address);
                    for (int b = 0; b < 4; ++b) slot[b] = (unsigned char)(value >> (8 * b));
                }
                break;
            case ELF_R_AMDGPU_ABS32_HI:
                if (at + 4 > image_size) { r = -EINVAL; goto fail; }
                {
                    uint32_t value = (uint32_t)(((uint64_t)addend + gpu_address) >> 32);
                    for (int b = 0; b < 4; ++b) slot[b] = (unsigned char)(value >> (8 * b));
                }
                break;
            case ELF_R_AMDGPU_REL32: case ELF_R_AMDGPU_REL32_LO: case ELF_R_AMDGPU_REL32_HI:
                if (at + 4 > image_size) { r = -EINVAL; goto fail; }
                {
                    int64_t delta = addend;
                    if (kind == ELF_R_AMDGPU_REL32)
                        delta = addend - (int64_t)(gpu_address + 4);
                    uint32_t value = (uint32_t)delta;
                    for (int b = 0; b < 4; ++b) slot[b] = (unsigned char)(value >> (8 * b));
                }
                break;
            default:
                r = -ENOTSUP; goto fail;
            }
        }
    }

    r = amdoss_gpu_buffer_unmap(object->buffer);
    if (r) goto fail;
    *out_object = object;
    return 0;
fail:
    if (map) (void)amdoss_gpu_buffer_unmap(object->buffer);
    if (object->buffer) amdoss_gpu_buffer_free(object->buffer);
    free(object->kernels);
    free(object);
    return r;
}

void amdoss_gpu_code_object_free(amdoss_gpu_code_object *object) {
    if (!object) return;
    amdoss_gpu_buffer_free(object->buffer);
    free(object->kernels);
    free(object);
}

int amdoss_gpu_code_object_kernel_count(const amdoss_gpu_code_object *object) {
    return object ? (int)object->kernel_count : -EINVAL;
}

int amdoss_gpu_code_object_kernel_info(const amdoss_gpu_code_object *object, int index,
                                       struct amdoss_gpu_kernel_info *out_info) {
    if (!object || !out_info || index < 0 || (uint32_t)index >= object->kernel_count)
        return -EINVAL;
    const struct amdoss_gpu_kernel_impl *k = &object->kernels[index];
    memset(out_info, 0, sizeof(*out_info));
    snprintf(out_info->name, sizeof(out_info->name), "%s", k->name);
    out_info->code_offset = k->entry_offset;
    out_info->kernarg_size = k->kernarg_size;
    out_info->group_segment_size = k->group_segment_size;
    out_info->private_segment_size = k->private_segment_size;
    out_info->vgpr_count = descriptor_vgpr_count(k->compute_pgm_rsrc1);
    out_info->sgpr_count = descriptor_sgpr_count(k->compute_pgm_rsrc1);
    out_info->wavefront_size = k->wavefront_size;
    return 0;
}

int amdoss_gpu_code_object_find_kernel(const amdoss_gpu_code_object *object, const char *name) {
    if (!object || !name) return -EINVAL;
    for (uint32_t i = 0; i < object->kernel_count; ++i)
        if (!strcmp(object->kernels[i].name, name)) return (int)i;
    return -ENOENT;
}

/* Shared PM4 preamble for a GFX11 compute dispatch: program START/threads,
 * program counter, resource registers, resource limits and user SGPRs. */
static uint32_t emit_compute_preamble(uint32_t *words, uint64_t pc,
                                      uint32_t rsrc1, uint32_t rsrc2, uint32_t rsrc3,
                                      const uint32_t workgroup_size[3],
                                      const uint32_t grid_workgroups[3],
                                      const uint32_t *user_data, uint32_t user_data_count,
                                      uint32_t wavefront_size) {
    uint32_t tidig = workgroup_size[2] > 1 ? 2 : workgroup_size[1] > 1 ? 1 : 0;
    rsrc2 &= ~(0x1fu << 1);
    rsrc2 |= GFX11_PGM_RSRC2_USER_SGPR(user_data_count);
    rsrc2 &= ~(7u << 7);
    rsrc2 |= GFX11_PGM_RSRC2_TGID_EN(0);
    if (grid_workgroups[1] > 1 || grid_workgroups[2] > 1) rsrc2 |= GFX11_PGM_RSRC2_TGID_EN(1);
    if (grid_workgroups[2] > 1) rsrc2 |= GFX11_PGM_RSRC2_TGID_EN(2);
    rsrc2 &= ~(3u << 11);
    rsrc2 |= GFX11_PGM_RSRC2_TIDIG_COMP_CNT(tidig);

    uint32_t n = 0;
    words[n++] = PM4_TYPE3(PM4_SET_SH_REG, 7);
    words[n++] = PM4_SH_REG(GFX11_COMPUTE_START_X);
    words[n++] = 0; words[n++] = 0; words[n++] = 0;
    for (int i = 0; i < 3; ++i) words[n++] = workgroup_size[i];
    words[n++] = PM4_TYPE3(PM4_SET_SH_REG, 3);
    words[n++] = PM4_SH_REG(GFX11_COMPUTE_PGM_LO);
    words[n++] = (uint32_t)(pc >> 8);
    words[n++] = (uint32_t)(pc >> 40);
    words[n++] = PM4_TYPE3(PM4_SET_SH_REG, 3);
    words[n++] = PM4_SH_REG(GFX11_COMPUTE_PGM_RSRC1);
    words[n++] = rsrc1;
    words[n++] = rsrc2;
    words[n++] = PM4_TYPE3(PM4_SET_SH_REG, 7);
    words[n++] = PM4_SH_REG(GFX11_COMPUTE_RESOURCE_LIMITS);
    words[n++] = 0; words[n++] = UINT32_MAX; words[n++] = UINT32_MAX;
    words[n++] = 0; words[n++] = UINT32_MAX; words[n++] = UINT32_MAX;
    words[n++] = PM4_TYPE3(PM4_SET_SH_REG, 2);
    words[n++] = PM4_SH_REG(GFX11_COMPUTE_PGM_RSRC3);
    words[n++] = rsrc3;
    if (user_data_count) {
        words[n++] = PM4_TYPE3(PM4_SET_SH_REG, 1 + user_data_count);
        words[n++] = PM4_SH_REG(GFX11_COMPUTE_USER_DATA_0);
        memcpy(words + n, user_data, user_data_count * sizeof(uint32_t));
        n += user_data_count;
    }
    words[n++] = PM4_TYPE3(PM4_DISPATCH_DIRECT, 4);
    for (int i = 0; i < 3; ++i) words[n++] = grid_workgroups[i];
    uint32_t initiator = GFX11_DISPATCH_COMPUTE_SHADER_EN | GFX11_DISPATCH_FORCE_START_AT_000 |
        GFX11_DISPATCH_ORDER_MODE;
    if (wavefront_size != 64) initiator |= GFX11_DISPATCH_CS_W32_EN;
    words[n++] = initiator;
    return n;
}

int amdoss_gpu_launch_kernel(amdoss_gpu *gpu, const amdoss_gpu_code_object *object,
                             const struct amdoss_gpu_kernel *kernel) {
    if (check_gpu(gpu) || !object || object->gpu != gpu || !kernel ||
        kernel->kernel_index < 0 || (uint32_t)kernel->kernel_index >= object->kernel_count ||
        !kernel->kernarg || kernel->buffer_count > 64 ||
        (kernel->buffer_count && !kernel->buffers)) return -EINVAL;
    const struct amdoss_gpu_kernel_impl *k = &object->kernels[kernel->kernel_index];
    if (!k->entry_offset || k->entry_offset % 256 || k->entry_offset >= object->buffer->size)
        return -EINVAL;
    /* Scratch memory needs a queue-level scratch base that the amdgpu
     * compute CS path does not program, and private segment buffers and
     * preloaded kernargs need state this launcher does not build. Refuse
     * these instead of hanging the queue or using a wrong register map. */
    if (k->private_segment_size || (k->kernel_code_properties & (1u << 0)) ||
        k->kernarg_preload)
        return -ENOTSUP;

    /* Packed kernarg segment in its own GTT buffer. */
    uint64_t kernarg_size = k->kernarg_size ? k->kernarg_size : 8;
    amdoss_gpu_buffer *kernarg = NULL;
    void *kernarg_map = NULL;
    int r = amdoss_gpu_buffer_alloc(gpu, (kernarg_size + AMDOSS_GPU_PAGE_SIZE - 1) &
                                    ~(uint64_t)(AMDOSS_GPU_PAGE_SIZE - 1),
                                    AMDOSS_GPU_HEAP_GTT, &kernarg);
    if (r) return r;
    r = amdoss_gpu_buffer_map(kernarg, &kernarg_map);
    if (r) { amdoss_gpu_buffer_free(kernarg); return r; }
    memset(kernarg_map, 0, kernarg_size);
    memcpy(kernarg_map, kernel->kernarg, kernarg_size);
    r = amdoss_gpu_buffer_unmap(kernarg);
    if (r) { amdoss_gpu_buffer_free(kernarg); return r; }

    uint64_t kernarg_address = amdoss_gpu_buffer_address(kernarg);
    /* AMDHSA system SGPR order: dispatch ptr, queue ptr, kernarg ptr, dispatch
     * id, flat scratch init, private segment size. The AQL-only dispatch and
     * queue pointers are not dereferenced by compute shaders. */
    uint32_t user_data[8];
    uint32_t count = 0;
    uint16_t props = k->kernel_code_properties;
    if (props & (1u << 1)) { user_data[count++] = 0; user_data[count++] = 0; }
    if (props & (1u << 2)) { user_data[count++] = 0; user_data[count++] = 0; }
    if (props & (1u << 3)) {
        user_data[count++] = (uint32_t)kernarg_address;
        user_data[count++] = (uint32_t)(kernarg_address >> 32);
    }
    if (props & (1u << 4)) { user_data[count++] = 0; user_data[count++] = 0; }
    if (props & (1u << 5)) { user_data[count++] = 0; user_data[count++] = 0; }
    if (props & (1u << 6)) user_data[count++] = 0;
    if (!(props & (1u << 3)) || count > 8) {
        amdoss_gpu_buffer_free(kernarg); return -ENOTSUP;
    }

    amdoss_gpu_buffer *buffers[66];
    uint32_t nbuf = 0;
    for (uint32_t i = 0; i < kernel->buffer_count; ++i) {
        if (!kernel->buffers[i] || kernel->buffers[i]->gpu != gpu) {
            amdoss_gpu_buffer_free(kernarg); return -EINVAL;
        }
        buffers[nbuf++] = kernel->buffers[i];
    }
    buffers[nbuf++] = kernarg;
    struct amdoss_gpu_dispatch dispatch = {
        .code = object->buffer,
        .code_offset = k->entry_offset,
        .vgpr_count = descriptor_vgpr_count(k->compute_pgm_rsrc1),
        .lds_bytes = k->group_segment_size,
        .user_data = user_data,
        .user_data_count = count,
        .workgroup_size = { kernel->workgroup_size[0], kernel->workgroup_size[1],
                            kernel->workgroup_size[2] },
        .grid_workgroups = { kernel->grid_workgroups[0], kernel->grid_workgroups[1],
                             kernel->grid_workgroups[2] },
        .buffers = buffers,
        .buffer_count = nbuf,
        .compute_pgm_rsrc2 = k->compute_pgm_rsrc2,
        .compute_pgm_rsrc3 = k->compute_pgm_rsrc3,
        .wavefront_size = k->wavefront_size,
    };
    r = amdoss_gpu_dispatch(gpu, &dispatch);
    amdoss_gpu_buffer_free(kernarg);
    return r;
}

int amdoss_gpu_dispatch(amdoss_gpu *gpu, const struct amdoss_gpu_dispatch *d) {
    if (check_gpu(gpu) || !d || !d->code || d->code->gpu != gpu || d->code_offset % 256 ||
        d->code_offset >= d->code->size || !d->vgpr_count || d->vgpr_count > 256 ||
        d->lds_bytes > 65536 || d->user_data_count > 16 ||
        (d->user_data_count && !d->user_data) || d->buffer_count > 64 ||
        (d->buffer_count && !d->buffers)) return -EINVAL;
    uint64_t threads = 1;
    for (int i = 0; i < 3; ++i) {
        if (!d->workgroup_size[i] || !d->grid_workgroups[i]) return -EINVAL;
        threads *= d->workgroup_size[i];
    }
    if (threads > 1024) return -EINVAL;
    struct drm_amdgpu_info_hw_ip ip = {0};
    int r = result(amdgpu_query_hw_ip_info(gpu->device, AMDGPU_HW_IP_COMPUTE, 0, &ip));
    if (r) return r;
    if (ip.hw_ip_version_major != 11 || !(ip.available_rings & 1)) return -ENOTSUP;

    uint64_t pc = d->code->va.address + d->code_offset;
    uint32_t rsrc1 = ((d->vgpr_count + 7) / 8 - 1) | GFX11_PGM_RSRC1_FLOAT_DENORMS | GFX11_PGM_RSRC1_MEM_ORDERED;
    uint32_t rsrc2 = d->compute_pgm_rsrc2;
    rsrc2 &= ~(0x1ffu << 15);
    rsrc2 |= GFX11_PGM_RSRC2_LDS_SIZE((d->lds_bytes + GFX11_LDS_GRANULE - 1) / GFX11_LDS_GRANULE);
    uint32_t rsrc3 = d->compute_pgm_rsrc3;

    uint32_t words[64];
    uint32_t n = emit_compute_preamble(words, pc, rsrc1, rsrc2, rsrc3, d->workgroup_size,
                                       d->grid_workgroups, d->user_data, d->user_data_count,
                                       d->wavefront_size);

    amdoss_gpu_buffer *resources[65];
    uint32_t count = 0;
    resources[count++] = (amdoss_gpu_buffer *)d->code;
    for (uint32_t i = 0; i < d->buffer_count; ++i) {
        if (!d->buffers[i] || d->buffers[i]->gpu != gpu) return -EINVAL;
        if (d->buffers[i] != d->code) resources[count++] = d->buffers[i];
    }
    return submit_ib(gpu, AMDGPU_HW_IP_COMPUTE, &ip, PM4_TYPE3(PM4_NOP, 0x4000) , words, n,
                     AMDGPU_IB_FLAG_EMIT_MEM_SYNC, resources, count);
}
