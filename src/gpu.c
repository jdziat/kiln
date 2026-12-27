#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <kiln/gpu.h>
#include <kiln/kfd.h>
#include <kiln/nv.h>

#include <kiln/uapi/amdgpu_drm.h>
#include <kiln/uapi/drm.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <dirent.h>
#include <time.h>
#include <unistd.h>

struct gpu_va_range {
    uint64_t base;
    uint64_t size;
    struct gpu_va_range *next;
};

#define KILN_GPU_IB_POOL_BYTES     65536u   /* 64 KiB persistent IB buffer */
#define KILN_GPU_KERNARG_RING_SIZE 2097152u /* 2 MiB persistent kernarg ring */
#define KILN_GPU_KERNARG_ALIGN     64u

struct kiln_gpu {
    kiln_nv_gpu *nv; /* non-NULL when backed by direct NVIDIA NVRM/UVM runtime */
    int fd;
    struct kiln_gpu_identity identity;
    uint64_t vm_base;
    uint64_t vm_end;
    uint64_t vm_alignment;
    uint64_t va_cursor;
    struct gpu_va_range *va_free;
    /* Persistent DRM CS resources (eliminates per-submit BO/ctx churn). */
    uint32_t cs_ctx_id;
    kiln_gpu_buffer *ib_bo;
    void *ib_map;
    struct drm_amdgpu_info_hw_ip compute_ip;
    struct drm_amdgpu_info_hw_ip dma_ip;
    int have_compute_ip;
    int have_dma_ip;
    /* Persistent mapped kernarg ring (eliminates per-launch BO churn). */
    kiln_gpu_buffer *kernarg_ring;
    void *kernarg_map;
    uint64_t kernarg_offset;
    /* Lazily created KFD state for zero-syscall AQL dispatch and scratch/CDNA/RDNA4. */
    kiln_kfd *kfd;
    kiln_kfd_queue *kfd_queue;
    int kfd_unavailable;
    /* Persistent GFX942 multi-XCC rendezvous + L1/L2/K$ barrier buffer (counter @ 0, code @ 256). */
    kiln_gpu_buffer *xcc_barrier_bo;
    uint32_t xcc_barrier_xccs;
    /* Active AQL graph capture (if non-NULL, async KFD launches are recorded). */
    struct kiln_gpu_graph *capturing_graph;
    /* Newly-mapped BOs whose PTEs must be flushed via DRM CS before KFD touches them
     * (required by ROCm amdgpu-dkms where AMDGPU_VA_OP_MAP defers PTE writes). */
    kiln_gpu_buffer *vm_dirty[64];
    uint32_t vm_dirty_count;
    int vm_flushing;
};

struct gpu_graph_pm4_node {
    uint64_t pc;
    uint32_t rsrc1;
    uint32_t rsrc2;
    uint32_t rsrc3;
    uint32_t grid_wg[3];
    uint32_t block[3];
    uint32_t wavefront_size;
    uint32_t pm4_ok;
};

struct kiln_gpu_graph {
    kiln_nv_graph *nv_graph;
    kiln_gpu *gpu;
    struct kiln_kfd_batch_item *items;
    struct gpu_graph_pm4_node *pm4_nodes;
    uint32_t count;
    uint32_t capacity;
    /* Staging host kernarg buffer during capture; freed on graph_end(). */
    unsigned char *ka_host;
    uint64_t ka_used;
    uint64_t ka_cap;
    /* Persistent GPU kernarg buffer populated on graph_end(). */
    kiln_gpu_buffer *ka_bo;
    /* Pre-compiled GFX942 PM4 indirect buffer for single-packet AQL PM4_IB replay. */
    kiln_gpu_buffer *ib_bo;
    uint32_t ib_dwords;
    int finalized;
    int failed;
};
struct gpu_va_mapping {
    uint64_t address;
    uint64_t size;
    uint32_t bo_handle;
    int mapped;
};
struct kiln_gpu_buffer { kiln_gpu *gpu; kiln_nv_buffer *nv_buf; uint32_t handle; uint64_t size; void *mapping; struct gpu_va_mapping va; };

/* SDMA 6.0 COPY_LINEAR packet, from the open amdgpu SDMA 6.0 packet ABI.
 * The packet is seven dwords: header, byte count minus one, parameters,
 * source address low/high, then destination address low/high. */
#define SDMA6_OP_COPY 1u
#define SDMA6_SUBOP_COPY_LINEAR 0u
#define SDMA6_OP_CONST_FILL 11u
#define SDMA6_CONST_FILL_DWORDS 5u
#define SDMA6_FILLSIZE_DWORD 2u
#define SDMA6_COPY_LINEAR_DWORDS 7u
#define KILN_GPU_PAGE_SIZE 4096u
/* Upper bound on how long a submitted command may run before the driver
 * reports the engine as wedged. A hung shader is reset by the kernel, but its
 * fence may never signal, so the wait must not be unbounded. */
#define KILN_GPU_FENCE_TIMEOUT_NS (5ull * 1000 * 1000 * 1000)

/* PM4 type-3 packets and GFX 11 compute registers, from the upstream amdgpu
 * nvd.h and gc_11_0_0/gc_11_5_0 register headers. Register numbers are dword
 * offsets in GC segment 0, which starts at dword 0x1260 on GFX 11. */
#define PM4_TYPE3(op, count) ((3u << 30) | (((count) - 1u) << 16) | ((op) << 8) | 2u)
#define PM4_NOP 0x10u
#define PM4_DISPATCH_DIRECT 0x15u
#define PM4_EVENT_WRITE 0x46u
#define PM4_ACQUIRE_MEM 0x58u
#define PM4_SET_SH_REG 0x76u
#define PM4_SH_REG(reg) ((reg) + 0x1260u - 0x2c00u)
/* GFX942 (CDNA3) compute SH register offsets (relative to 0x2c00 SH base). */
#define GFX9_SH_COMPUTE_START_X       0x204u
#define GFX9_SH_COMPUTE_PGM_LO        0x20Cu
#define GFX9_SH_COMPUTE_PGM_RSRC1     0x212u
#define GFX9_SH_COMPUTE_RESOURCE_LIM  0x215u
#define GFX9_SH_COMPUTE_TG_CHUNK_SIZE 0x227u
#define GFX9_SH_COMPUTE_PGM_RSRC3     0x22Du
#define GFX11_SH_COMPUTE_PGM_RSRC3    0x228u
#define GFX9_SH_COMPUTE_USER_DATA_0   0x240u
#define GFX9_EVENT_CS_PARTIAL_FLUSH   (0x07u | (4u << 8))
/* COMPUTE_DISPATCH_INITIATOR on GFX942 (gc_9_4_3_sh_mask.h):
 * COMPUTE_SHADER_EN(0) | FORCE_START_AT_000(2) | SCALAR_L1_INV_VOL(10) |
 * VECTOR_L1_INV_VOL(11). Invalidates per-CU L1/K$ on dispatch start so CUs
 * never read stale lines written by a prior dispatch on another CU/XCC. */
#define GFX942_DISPATCH_INITIATOR     0x00000C05u
/* GFX942 (CDNA3) PACKET3_ACQUIRE_MEM (6 payload dwords, shader_type=0):
 * TC_NC(3) | TC_WC(4) | TC_INV_METADATA(5) | TC_WB(18) | TCL1(22) | TC(23) |
 * SH_KCACHE(27) | SH_ICACHE(29) from upstream amdgpu soc15d.h / gfx_v9_4_3.c. */
#define GFX942_PM4_ACQUIRE_MEM_HDR    0xC0055800u
#define GFX942_COHER_CNTL_FULL_SYNC   0x28C40038u
/* GFX11 (RDNA3 / RDNA3.5) PACKET3_ACQUIRE_MEM (7 payload dwords, shader_type=0):
 * GCR_CNTL bits from upstream amdgpu nvd.h / gfx_v11_0.c. */
#define GFX11_PM4_ACQUIRE_MEM_HDR     0xC0065800u
#define GFX11_GCR_CNTL_FULL_SYNC      0x0000C3B1u
#define GFX11_GCR_CNTL_L1_INV         0x00000380u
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

static int check_gpu(const kiln_gpu *gpu) { return gpu && (gpu->fd >= 0 || gpu->nv != NULL) ? 0 : -EINVAL; }

static int drm_ioctl_arg(int fd, unsigned long request, void *arg) {
    int rc;
    do { rc = ioctl(fd, request, arg); } while (rc < 0 && (errno == EINTR || errno == EAGAIN));
    return rc < 0 ? -errno : 0;
}

static int gpu_query(kiln_gpu *gpu, uint32_t query, void *out, size_t out_size) {
    struct drm_amdgpu_info request;
    memset(&request, 0, sizeof(request));
    request.return_pointer = (uint64_t)(uintptr_t)out;
    request.return_size = (uint32_t)out_size;
    request.query = query;
    return drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_INFO, &request);
}

static int drm_driver_is_amdgpu(int fd, int *major, int *minor) {
    char name[32], date[32], description[128];
    struct drm_version version;
    memset(&version, 0, sizeof(version));
    version.version_major = -1;
    memset(name, 0, sizeof(name)); memset(date, 0, sizeof(date)); memset(description, 0, sizeof(description));
    version.name_len = sizeof(name) - 1; version.name = name;
    version.date_len = sizeof(date) - 1; version.date = date;
    version.desc_len = sizeof(description) - 1; version.desc = description;
    int rc = drm_ioctl_arg(fd, DRM_IOCTL_VERSION, &version);
    if (rc) return rc;
    if (major) *major = version.version_major;
    if (minor) *minor = version.version_minor;
    return !strcmp(name, "amdgpu") && version.version_major == 3 ? 0 : -ENODEV;
}

/* EF_AMDGPU_MACH_AMDGCN_* machine ids (low byte of e_flags). */
#define EF_AMDGPU_MACH_AMDGCN_GFX908  0x30u
#define EF_AMDGPU_MACH_AMDGCN_GFX90A  0x3fu
#define EF_AMDGPU_MACH_AMDGCN_GFX1100 0x41u
#define EF_AMDGPU_MACH_AMDGCN_GFX1150 0x43u
#define EF_AMDGPU_MACH_AMDGCN_GFX1103 0x44u
#define EF_AMDGPU_MACH_AMDGCN_GFX1101 0x46u
#define EF_AMDGPU_MACH_AMDGCN_GFX1102 0x47u
#define EF_AMDGPU_MACH_AMDGCN_GFX1200 0x48u
#define EF_AMDGPU_MACH_AMDGCN_GFX1151 0x4au
#define EF_AMDGPU_MACH_AMDGCN_GFX942  0x4cu
#define EF_AMDGPU_MACH_AMDGCN_GFX1201 0x4eu
#define EF_AMDGPU_MACH_AMDGCN_GFX950  0x4fu
#define EF_AMDGPU_MACH_AMDGCN_GFX1152 0x55u
#define EF_AMDGPU_MACH_AMDGCN_GFX1153 0x58u

static int kiln_gpu_mach_is_gfx11(uint32_t mach) {
    switch (mach) {
    case EF_AMDGPU_MACH_AMDGCN_GFX1100:
    case EF_AMDGPU_MACH_AMDGCN_GFX1101:
    case EF_AMDGPU_MACH_AMDGCN_GFX1102:
    case EF_AMDGPU_MACH_AMDGCN_GFX1103:
    case EF_AMDGPU_MACH_AMDGCN_GFX1150:
    case EF_AMDGPU_MACH_AMDGCN_GFX1151:
    case EF_AMDGPU_MACH_AMDGCN_GFX1152:
    case EF_AMDGPU_MACH_AMDGCN_GFX1153:
        return 1;
    default:
        return 0;
    }
}

static uint32_t kiln_gpu_mach_major(uint32_t mach) {
    if (kiln_gpu_mach_is_gfx11(mach)) return 11u;
    switch (mach) {
    case EF_AMDGPU_MACH_AMDGCN_GFX1200:
    case EF_AMDGPU_MACH_AMDGCN_GFX1201:
        return 12u;
    case EF_AMDGPU_MACH_AMDGCN_GFX908:
    case EF_AMDGPU_MACH_AMDGCN_GFX90A:
    case EF_AMDGPU_MACH_AMDGCN_GFX942:
    case EF_AMDGPU_MACH_AMDGCN_GFX950:
        return 9u;
    default:
        return 0u;
    }
}

static uint32_t kiln_gpu_mach_gfx9_minor(uint32_t mach) {
    switch (mach) {
    case EF_AMDGPU_MACH_AMDGCN_GFX908:
    case EF_AMDGPU_MACH_AMDGCN_GFX90A:
        return 0u;
    case EF_AMDGPU_MACH_AMDGCN_GFX942:
        return 4u;
    case EF_AMDGPU_MACH_AMDGCN_GFX950:
        return 5u;
    default:
        return UINT32_MAX;
    }
}

/* Non-zero when the ELF AMDGPU machine id names a target supported by either
 * the GFX11 PM4+AQL path or the multi-arch KFD AQL path (GFX12 RDNA4, GFX9 CDNA). */
static int kiln_gpu_code_object_target_supported(uint32_t mach) {
    return kiln_gpu_mach_major(mach) != 0u;
}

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

static int open_gpu_node(const char *path, kiln_gpu **out_gpu) {
    kiln_gpu *gpu = calloc(1, sizeof(*gpu));
    if (!gpu) return -ENOMEM;
    gpu->fd = open(path, O_RDWR | O_CLOEXEC);
    if (gpu->fd < 0) { int e = -errno; free(gpu); return e; }
    uint32_t major = 0, minor = 0;
    int r = drm_driver_is_amdgpu(gpu->fd, (int *)&major, (int *)&minor);
    if (r) { close(gpu->fd); free(gpu); return r; }
    uint32_t working = 0;
    r = gpu_query(gpu, AMDGPU_INFO_ACCEL_WORKING, &working, sizeof(working));
    if (r || !working) { close(gpu->fd); free(gpu); return r ? r : -EBADF; }
    struct drm_amdgpu_info_device info;
    memset(&info, 0, sizeof(info));
    r = gpu_query(gpu, AMDGPU_INFO_DEV_INFO, &info, sizeof(info));
    if (r) { close(gpu->fd); free(gpu); return r; }
    gpu->identity.pci_vendor_id = 0x1002;
    /* On AMD ASICs the asic id is a useful fallback when sysfs is hidden. */
    gpu->identity.pci_device_id = pci_device_id_for_fd(gpu->fd);
    if (!gpu->identity.pci_device_id) gpu->identity.pci_device_id = info.device_id;
    gpu->identity.drm_major = major; gpu->identity.drm_minor = minor;
    gpu->identity.asic_id = info.device_id; gpu->identity.family_id = info.family;
    gpu->identity.chip_revision = info.chip_rev; gpu->identity.compute_units = info.cu_active_number;
    gpu->identity.shader_engines = info.num_shader_engines;
    gpu->identity.max_engine_clock_hz = info.max_engine_clock * 1000;
    /* KFD's own GPUVM allocator starts at the raw virtual_address_offset
     * (e.g. 0x10000 on gfx1151) and grows upward. libdrm's amdgpu_va_range_alloc
     * for a general range uses vamgr_low, which begins at 4 GiB, keeping the
     * low aperture free for KFD and the 32-bit range. Mirror that split here so
     * the render-node and KFD allocators never hand out the same address in the
     * shared DRM VM. */
    gpu->vm_base = info.virtual_address_offset;
    if (gpu->vm_base < 0x100000000ULL) gpu->vm_base = 0x100000000ULL;
    gpu->vm_end = info.virtual_address_max;
    gpu->vm_alignment = info.virtual_address_alignment;
    if (gpu->vm_alignment < KILN_GPU_PAGE_SIZE) gpu->vm_alignment = KILN_GPU_PAGE_SIZE;
    if (gpu->vm_end > gpu->vm_base) {
        struct gpu_va_range *init_range = calloc(1, sizeof(*init_range));
        if (!init_range) { close(gpu->fd); free(gpu); return -ENOMEM; }
        init_range->base = (gpu->vm_base + gpu->vm_alignment - 1) & ~(gpu->vm_alignment - 1);
        init_range->size = (gpu->vm_end > init_range->base)
                               ? ((gpu->vm_end - init_range->base) & ~(gpu->vm_alignment - 1))
                               : 0;
        gpu->va_free = init_range;
    }
    *out_gpu = gpu;
    return 0;
}

static int cmp_render_path(const void *a, const void *b) {
    const char *sa = (const char *)a;
    const char *sb = (const char *)b;
    unsigned na = 0, nb = 0;
    const char *pa = strstr(sa, "renderD");
    const char *pb = strstr(sb, "renderD");
    int has_a = (pa != NULL && sscanf(pa + 7, "%u", &na) == 1);
    int has_b = (pb != NULL && sscanf(pb + 7, "%u", &nb) == 1);
    if (has_a && has_b) {
        if (na != nb) return (na > nb) - (na < nb);
        return strcmp(sa, sb);
    }
    if (has_a != has_b) return has_b - has_a;
    return strcmp(sa, sb);
}

int kiln_gpu_enumerate(char (*paths)[64], uint32_t max_count, uint32_t *out_count) {
    if (!out_count) return -EINVAL;
    *out_count = 0;
    char found[64][64];
    uint32_t stored = 0;
    DIR *dir = opendir("/dev/dri");
    if (dir) {
        for (struct dirent *entry; (entry = readdir(dir)) != NULL;) {
            if (strncmp(entry->d_name, "renderD", 7) != 0) continue;
            char node[64];
            if (snprintf(node, sizeof(node), "/dev/dri/%s", entry->d_name) >= (int)sizeof(node))
                continue;
            int fd = open(node, O_RDWR | O_CLOEXEC);
            if (fd < 0) continue;
            int is_amd = (drm_driver_is_amdgpu(fd, NULL, NULL) == 0);
            close(fd);
            if (is_amd && stored < 64u) {
                memcpy(found[stored], node, sizeof(found[stored]));
                ++stored;
            }
        }
        closedir(dir);
        if (stored > 1u) qsort(found, stored, sizeof(found[0]), cmp_render_path);
    }
    /* Also discover NVIDIA GPUs via direct NVRM (/dev/nvidiactl). */
    char nv_paths[64][64];
    uint32_t nv_count = 0;
    if (kiln_nv_enumerate(nv_paths, 64u, &nv_count) == 0 && nv_count > 0u) {
        for (uint32_t i = 0; i < nv_count && stored < 64u; ++i) {
            memcpy(found[stored], nv_paths[i], sizeof(found[stored]));
            ++stored;
        }
    }
    *out_count = stored;
    if (paths && max_count > 0) {
        uint32_t copy = stored < max_count ? stored : max_count;
        for (uint32_t i = 0; i < copy; ++i)
            memcpy(paths[i], found[i], sizeof(paths[i]));
    }
    return stored > 0u ? 0 : (dir ? 0 : -ENOENT);
}

static int open_nv_gpu_node(const char *path, kiln_gpu **out_gpu) {
    kiln_nv_gpu *nv = NULL;
    int rc = kiln_nv_open(path, &nv);
    if (rc) return rc;
    kiln_gpu *gpu = calloc(1, sizeof(*gpu));
    if (!gpu) { kiln_nv_close(nv); return -ENOMEM; }
    gpu->fd = -1;
    gpu->nv = nv;
    (void)kiln_nv_get_identity(nv, &gpu->identity);
    *out_gpu = gpu;
    return 0;
}

int kiln_gpu_open(const char *path, kiln_gpu **out_gpu) {
    if (!out_gpu) return -EINVAL;
    *out_gpu = NULL;
    if (path) {
        if (strncmp(path, "/dev/nvidia", 11) == 0 || strncmp(path, "nv:", 3) == 0) {
            return open_nv_gpu_node(path, out_gpu);
        }
        return open_gpu_node(path, out_gpu);
    }

    char nodes[64][64];
    uint32_t count = 0;
    if (kiln_gpu_enumerate(nodes, 64, &count) == 0 && count > 0) {
        if (count > 64u) count = 64u;
        int rc = -ENODEV;
        for (uint32_t i = 0; i < count; ++i) {
            int candidate = (strncmp(nodes[i], "/dev/nvidia", 11) == 0)
                                ? open_nv_gpu_node(nodes[i], out_gpu)
                                : open_gpu_node(nodes[i], out_gpu);
            if (!candidate) return 0;
            if (candidate != -ENODEV && candidate != -ENOTTY) rc = candidate;
        }
        return rc;
    }

    const char *render_dir = "/dev/dri/by-path";
    int rc = -ENODEV;
    DIR *dir = opendir(render_dir);
    if (!dir) { render_dir = "/dev/dri"; dir = opendir(render_dir); }
    if (!dir) return open_nv_gpu_node(NULL, out_gpu);
    for (struct dirent *entry; (entry = readdir(dir));) {
        size_t name_len = strlen(entry->d_name);
        if (strcmp(render_dir, "/dev/dri") == 0) {
            if (strncmp(entry->d_name, "renderD", 7)) continue;
        } else if (name_len < 7 ||
                   strcmp(entry->d_name + name_len - 7, "-render")) {
            continue;
        }
        char node[PATH_MAX];
        if (snprintf(node, sizeof(node), "%s/%s", render_dir, entry->d_name) >= (int)sizeof(node))
            continue;
        int candidate = open_gpu_node(node, out_gpu);
        if (!candidate) { rc = 0; break; }
        if (candidate != -ENODEV && candidate != -ENOTTY) rc = candidate;
    }
    closedir(dir);
    if (rc != 0) {
        int nvrc = open_nv_gpu_node(NULL, out_gpu);
        if (nvrc == 0) return 0;
    }
    return rc;
}

void kiln_gpu_close(kiln_gpu *gpu) {
    if (!gpu) return;
    if (gpu->nv) {
        kiln_nv_close(gpu->nv);
        free(gpu);
        return;
    }
    if (gpu->kfd_queue) kiln_kfd_queue_destroy(gpu->kfd_queue);
    if (gpu->kfd) kiln_kfd_close(gpu->kfd);
    if (gpu->kernarg_ring) { kiln_gpu_buffer_free(gpu->kernarg_ring); gpu->kernarg_ring = NULL; }
    if (gpu->xcc_barrier_bo) { kiln_gpu_buffer_free(gpu->xcc_barrier_bo); gpu->xcc_barrier_bo = NULL; }
    if (gpu->ib_bo) { kiln_gpu_buffer_free(gpu->ib_bo); gpu->ib_bo = NULL; }
    if (gpu->cs_ctx_id && gpu->fd >= 0) {
        union drm_amdgpu_ctx ctx_request;
        memset(&ctx_request, 0, sizeof(ctx_request));
        ctx_request.in.op = AMDGPU_CTX_OP_FREE_CTX;
        ctx_request.in.ctx_id = gpu->cs_ctx_id;
        (void)drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_CTX, &ctx_request);
        gpu->cs_ctx_id = 0;
    }
    struct gpu_va_range *va = gpu->va_free;
    while (va) { struct gpu_va_range *next = va->next; free(va); va = next; }
    gpu->va_free = NULL;
    if (gpu->fd >= 0) close(gpu->fd);
    free(gpu);
}

int kiln_gpu_fd(kiln_gpu *gpu) {
    if (check_gpu(gpu)) return -EINVAL;
    if (gpu->nv) return kiln_nv_fd(gpu->nv);
    return gpu->fd;
}

int kiln_gpu_get_identity(kiln_gpu *gpu, struct kiln_gpu_identity *out) {
    if (!out || check_gpu(gpu)) return -EINVAL;
    *out = gpu->identity; return 0;
}

enum kiln_gpu_vendor kiln_gpu_vendor(kiln_gpu *gpu) {
    if (check_gpu(gpu)) return KILN_GPU_VENDOR_UNKNOWN;
    if (gpu->nv || gpu->identity.pci_vendor_id == KILN_GPU_VENDOR_NVIDIA)
        return KILN_GPU_VENDOR_NVIDIA;
    if (gpu->identity.pci_vendor_id == KILN_GPU_VENDOR_AMD || gpu->fd >= 0)
        return KILN_GPU_VENDOR_AMD;
    return KILN_GPU_VENDOR_UNKNOWN;
}

uint32_t kiln_gpu_sm_version(kiln_gpu *gpu) {
    if (check_gpu(gpu) || !gpu->nv) return 0u;
    return kiln_nv_sm_version(gpu->nv);
}

int kiln_gpu_name(kiln_gpu *gpu, char *buf, size_t buf_size) {
    if (check_gpu(gpu) || !buf || buf_size == 0u) return -EINVAL;
    if (gpu->nv) return kiln_nv_get_name(gpu->nv, buf, buf_size);
    snprintf(buf, buf_size, "AMD GPU %04x:%04x",
             gpu->identity.pci_vendor_id & 0xFFFFu, gpu->identity.pci_device_id & 0xFFFFu);
    return 0;
}

int kiln_gpu_driver_version(kiln_gpu *gpu, char *buf, size_t buf_size) {
    if (check_gpu(gpu) || !buf || buf_size == 0u) return -EINVAL;
    if (gpu->nv) return kiln_nv_get_driver_version(gpu->nv, buf, buf_size);
    snprintf(buf, buf_size, "amdgpu %u.%u", gpu->identity.drm_major, gpu->identity.drm_minor);
    return 0;
}

int kiln_gpu_uuid(kiln_gpu *gpu, uint8_t out_uuid[16]) {
    if (check_gpu(gpu) || !out_uuid) return -EINVAL;
    if (gpu->nv) return kiln_nv_get_uuid(gpu->nv, out_uuid);
    memset(out_uuid, 0, 16u);
    return -ENOTSUP;
}

int kiln_gpu_is_unified_memory(kiln_gpu *gpu) {
    if (check_gpu(gpu)) return 0;
    if (gpu->nv) return kiln_nv_is_unified_memory(gpu->nv);
    return (gpu->identity.pci_device_id == 0x1586u) ? 1 : 0; /* Strix Halo APU */
}

int kiln_gpu_get_memory(kiln_gpu *gpu, struct kiln_gpu_memory *out) {
    if (!out || check_gpu(gpu)) return -EINVAL;
    if (gpu->nv) return kiln_nv_get_memory(gpu->nv, out);
    struct drm_amdgpu_memory_info info;
    memset(&info, 0, sizeof(info));
    int r = gpu_query(gpu, AMDGPU_INFO_MEMORY, &info, sizeof(info));
    if (r) return r;
    out->vram_total = info.vram.total_heap_size; out->vram_used = info.vram.heap_usage;
    out->visible_vram_total = info.cpu_accessible_vram.total_heap_size;
    out->gtt_total = info.gtt.total_heap_size; out->gtt_used = info.gtt.heap_usage;
    return 0;
}

int kiln_gpu_firmware_version(kiln_gpu *gpu, uint32_t fw_type,
                                uint32_t ip_instance, uint32_t index,
                                struct kiln_gpu_firmware *out) {
    if (!out || check_gpu(gpu)) return -EINVAL;
    if (gpu->nv) return -ENOTSUP;
    memset(out, 0, sizeof(*out));
    out->fw_type = fw_type;
    out->ip_instance = ip_instance;
    out->index = index;
    struct drm_amdgpu_info_firmware firmware;
    memset(&firmware, 0, sizeof(firmware));
    struct drm_amdgpu_info request;
    memset(&request, 0, sizeof(request));
    request.return_pointer = (uint64_t)(uintptr_t)&firmware;
    request.return_size = sizeof(firmware);
    request.query = AMDGPU_INFO_FW_VERSION;
    request.query_fw.fw_type = fw_type;
    request.query_fw.ip_instance = ip_instance;
    request.query_fw.index = index;
    int r = drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_INFO, &request);
    if (r) return r;
    out->version = firmware.ver;
    out->feature = firmware.feature;
    return 0;
}

int kiln_gpu_ip_count(kiln_gpu *gpu, uint32_t ip_type, uint32_t *out) {
    if (!out || check_gpu(gpu)) return -EINVAL;
    if (gpu->nv) {
        if (ip_type == AMDGPU_HW_IP_COMPUTE || ip_type == AMDGPU_HW_IP_DMA) {
            *out = 1u;
            return 0;
        }
        *out = 0u;
        return 0;
    }
    uint32_t count = 0;
    struct drm_amdgpu_info request;
    memset(&request, 0, sizeof(request));
    request.return_pointer = (uint64_t)(uintptr_t)&count;
    request.return_size = sizeof(count);
    request.query = AMDGPU_INFO_HW_IP_COUNT;
    request.query_hw_ip.type = ip_type;
    int r = drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_INFO, &request);
    if (r) return r;
    *out = count;
    return 0;
}

int kiln_gpu_ip_info(kiln_gpu *gpu, uint32_t ip_type, uint32_t instance,
                       struct kiln_gpu_ip_info *out) {
    if (!out || check_gpu(gpu)) return -EINVAL;
    if (gpu->nv) {
        memset(out, 0, sizeof(*out));
        out->type = ip_type;
        out->instance = instance;
        uint32_t sm = kiln_nv_sm_version(gpu->nv);
        if (ip_type == AMDGPU_HW_IP_COMPUTE) {
            out->major = sm / 10u;
            out->minor = sm % 10u;
            out->num_rings = 1u;
            out->ring_count = 1u;
            return 0;
        }
        if (ip_type == AMDGPU_HW_IP_DMA) {
            out->major = sm / 10u;
            out->minor = sm % 10u;
            out->num_rings = 1u;
            out->ring_count = 1u;
            return 0;
        }
        return -ENOTSUP;
    }
    struct drm_amdgpu_info_hw_ip info;
    memset(&info, 0, sizeof(info));
    struct drm_amdgpu_info request;
    memset(&request, 0, sizeof(request));
    request.return_pointer = (uint64_t)(uintptr_t)&info;
    request.return_size = sizeof(info);
    request.query = AMDGPU_INFO_HW_IP_INFO;
    request.query_hw_ip.type = ip_type;
    request.query_hw_ip.ip_instance = instance;
    int r = drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_INFO, &request);
    if (r) return r;
    out->type = ip_type;
    out->instance = instance;
    out->major = info.hw_ip_version_major;
    out->minor = info.hw_ip_version_minor;
    out->num_rings = (uint32_t)__builtin_popcount(info.available_rings);
    out->ring_count = (uint32_t)__builtin_popcount(info.available_rings);
    return 0;
}

int kiln_gpu_user_queue_supported(kiln_gpu *gpu, uint32_t ip_type,
                                    int *out_supported) {
    if (!out_supported || check_gpu(gpu)) return -EINVAL;
    if (gpu->nv) {
        *out_supported = (ip_type == AMDGPU_HW_IP_COMPUTE || ip_type == AMDGPU_HW_IP_DMA) ? 1 : 0;
        return 0;
    }
    if (ip_type >= 32) return -EINVAL;
    struct drm_amdgpu_info_device dev;
    memset(&dev, 0, sizeof(dev));
    struct drm_amdgpu_info request;
    memset(&request, 0, sizeof(request));
    request.return_pointer = (uint64_t)(uintptr_t)&dev;
    request.return_size = sizeof(dev);
    request.query = AMDGPU_INFO_DEV_INFO;
    int r = drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_INFO, &request);
    if (r) return r;
    /* userq_ip_mask is the driver's own answer: bit N is set when IP type N can
     * be served by a usermode queue. KFD queues are never persistent (its
     * create-queue ABI has no flags field at all), so a persistent queue has to
     * come from DRM_AMDGPU_USERQ, and this mask is what says whether it can. */
    *out_supported = (dev.userq_ip_mask & (1u << ip_type)) ? 1 : 0;
    return 0;
}

int kiln_gpu_sensor(kiln_gpu *gpu, uint32_t sensor,
                      struct kiln_gpu_sensor *out) {
    if (!out || check_gpu(gpu)) return -EINVAL;
    if (gpu->nv) return kiln_nv_sensor(gpu->nv, sensor, out);
    uint32_t value = 0;
    struct drm_amdgpu_info request;
    memset(&request, 0, sizeof(request));
    request.return_pointer = (uint64_t)(uintptr_t)&value;
    request.return_size = sizeof(value);
    request.query = AMDGPU_INFO_SENSOR;
    request.sensor_info.type = sensor;
    int r = drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_INFO, &request);
    if (r) return r;
    out->sensor = sensor;
    out->value = value;
    return 0;
}

int kiln_gpu_max_ibs(kiln_gpu *gpu, uint32_t *out) {
    if (!out || check_gpu(gpu)) return -EINVAL;
    if (gpu->nv) { *out = 1u; return 0; }
    uint32_t value = 0;
    int r = gpu_query(gpu, AMDGPU_INFO_MAX_IBS, &value, sizeof(value));
    if (r) return r;
    *out = value;
    return 0;
}

static int gpu_va_alloc_from(kiln_gpu *gpu, uint64_t aligned, uint64_t min_addr,
                             uint64_t *out_addr) {
    struct gpu_va_range **link = &gpu->va_free;
    while (*link) {
        struct gpu_va_range *node = *link;
        uint64_t end = node->base + node->size;
        uint64_t start = (min_addr > node->base) ? min_addr : node->base;
        if (start < end && end - start >= aligned) {
            *out_addr = start;
            if (start == node->base) {
                node->base += aligned;
                node->size -= aligned;
                if (node->size == 0) {
                    *link = node->next;
                    free(node);
                }
            } else if (start + aligned == end) {
                node->size = start - node->base;
            } else {
                struct gpu_va_range *tail = calloc(1, sizeof(*tail));
                if (!tail) return -ENOMEM;
                tail->base = start + aligned;
                tail->size = end - tail->base;
                tail->next = node->next;
                node->size = start - node->base;
                node->next = tail;
            }
            gpu->va_cursor = start + aligned;
            return 0;
        }
        link = &node->next;
    }
    return -ENOSPC;
}

static int gpu_va_alloc(kiln_gpu *gpu, uint64_t size, uint64_t *out_addr) {
    uint64_t align = gpu->vm_alignment;
    if (!align || (align & (align - 1))) return -ENOTSUP;
    if (size > UINT64_MAX - align) return -EOVERFLOW;
    uint64_t aligned = (size + align - 1) & ~(align - 1);
    /* Next-fit walks monotonically through the 48-bit GPU VA space before
     * wrapping, preventing immediate VA reuse across consecutive JIT code
     * object loads so SQC I-cache lines do not alias just-freed kernels. */
    if (gpu->va_cursor && gpu_va_alloc_from(gpu, aligned, gpu->va_cursor, out_addr) == 0) {
        return 0;
    }
    return gpu_va_alloc_from(gpu, aligned, 0, out_addr);
}

static void gpu_va_free(kiln_gpu *gpu, uint64_t base, uint64_t size) {
    if (!gpu || !size) return;
    uint64_t align = gpu->vm_alignment;
    uint64_t aligned = (size + align - 1) & ~(align - 1);
    struct gpu_va_range *prev = NULL, *cur = gpu->va_free;
    while (cur && cur->base < base) {
        prev = cur;
        cur = cur->next;
    }
    if (prev && prev->base + prev->size == base) {
        prev->size += aligned;
        if (cur && prev->base + prev->size == cur->base) {
            prev->size += cur->size;
            prev->next = cur->next;
            free(cur);
        }
        return;
    }
    if (cur && base + aligned == cur->base) {
        cur->base = base;
        cur->size += aligned;
        return;
    }
    struct gpu_va_range *node = calloc(1, sizeof(*node));
    if (!node) return;
    node->base = base;
    node->size = aligned;
    node->next = cur;
    if (prev) prev->next = node;
    else gpu->va_free = node;
}

static int map_gpu_va(kiln_gpu *gpu, uint32_t bo_handle, uint64_t size,
                      uint64_t flags, struct gpu_va_mapping *mapping) {
    memset(mapping, 0, sizeof(*mapping));
    if (size > UINT64_MAX - (KILN_GPU_PAGE_SIZE - 1)) return -EOVERFLOW;
    size = (size + KILN_GPU_PAGE_SIZE - 1) & ~(uint64_t)(KILN_GPU_PAGE_SIZE - 1);
    if (!gpu->vm_base || gpu->vm_end <= gpu->vm_base || !gpu->vm_alignment ||
        (gpu->vm_alignment & (gpu->vm_alignment - 1))) return -ENOTSUP;
    uint64_t addr = 0;
    int r = gpu_va_alloc(gpu, size, &addr);
    if (r) return r;
    mapping->address = addr;
    mapping->size = size;
    mapping->bo_handle = bo_handle;
    struct drm_amdgpu_gem_va request;
    memset(&request, 0, sizeof(request));
    request.handle = bo_handle;
    request.operation = AMDGPU_VA_OP_MAP;
    request.flags = flags;
    request.va_address = mapping->address;
    request.map_size = size;
    r = drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_GEM_VA, &request);
    if (r) {
        gpu_va_free(gpu, addr, size);
        return r;
    }
    mapping->mapped = 1;
    return 0;
}

static void unmap_gpu_va(kiln_gpu *gpu, struct gpu_va_mapping *mapping) {
    if (!mapping->mapped) return;
    struct drm_amdgpu_gem_va request;
    memset(&request, 0, sizeof(request));
    request.handle = mapping->bo_handle;
    request.operation = AMDGPU_VA_OP_UNMAP;
    request.va_address = mapping->address;
    request.map_size = mapping->size;
    (void)drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_GEM_VA, &request);
    gpu_va_free(gpu, mapping->address, mapping->size);
    mapping->mapped = 0;
}

static uint32_t gpu_default_vm_mtype(void) {
    const char *env = getenv("KILN_GPU_MTYPE");
    if (env && env[0]) {
        if (!strcmp(env, "default")) return AMDGPU_VM_MTYPE_DEFAULT;
        if (!strcmp(env, "nc"))      return AMDGPU_VM_MTYPE_NC;
        if (!strcmp(env, "wc"))      return AMDGPU_VM_MTYPE_WC;
        if (!strcmp(env, "cc"))      return AMDGPU_VM_MTYPE_CC;
        if (!strcmp(env, "uc"))      return AMDGPU_VM_MTYPE_UC;
        if (!strcmp(env, "rw"))      return AMDGPU_VM_MTYPE_RW;
    }
    return AMDGPU_VM_MTYPE_RW;
}

static int gpu_flush_vm(kiln_gpu *gpu);

static int gpu_mark_vm_dirty(kiln_gpu *gpu, kiln_gpu_buffer *buffer) {
    if (!gpu || !buffer || gpu->vm_flushing) return 0;
    if (gpu->vm_dirty_count >= 64u) {
        int r = gpu_flush_vm(gpu);
        if (r) return r;
    }
    if (gpu->vm_dirty_count >= 64u) return -ENOSPC;
    gpu->vm_dirty[gpu->vm_dirty_count++] = buffer;
    return 0;
}

static void gpu_unmark_vm_dirty(kiln_gpu *gpu, kiln_gpu_buffer *buffer) {
    if (!gpu || !buffer) return;
    for (uint32_t i = 0; i < gpu->vm_dirty_count; ++i) {
        if (gpu->vm_dirty[i] == buffer) {
            gpu->vm_dirty[i] = gpu->vm_dirty[--gpu->vm_dirty_count];
            return;
        }
    }
}

static int gpu_buffer_alloc_mtype(kiln_gpu *gpu, uint64_t size, enum kiln_gpu_heap heap,
                                  uint32_t mtype_flags, kiln_gpu_buffer **out) {
    if (!out || !size || check_gpu(gpu)) return -EINVAL;
    *out = NULL;
    kiln_gpu_buffer *buffer = calloc(1, sizeof(*buffer));
    if (!buffer) return -ENOMEM;
    union drm_amdgpu_gem_create request;
    memset(&request, 0, sizeof(request));
    if (heap == KILN_GPU_HEAP_GTT) {
        request.in.domains = AMDGPU_GEM_DOMAIN_GTT;
        request.in.domain_flags = AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED;
    } else if (heap == KILN_GPU_HEAP_GTT_COHERENT) {
        request.in.domains = AMDGPU_GEM_DOMAIN_GTT;
        request.in.domain_flags = AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED |
                                  AMDGPU_GEM_CREATE_COHERENT |
                                  AMDGPU_GEM_CREATE_UNCACHED;
        mtype_flags = AMDGPU_VM_MTYPE_UC;
    } else if (heap == KILN_GPU_HEAP_VRAM) {
        request.in.domains = AMDGPU_GEM_DOMAIN_VRAM;
        request.in.domain_flags = AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED;
    } else if (heap == KILN_GPU_HEAP_VRAM_DEVICE) {
        request.in.domains = AMDGPU_GEM_DOMAIN_VRAM;
        request.in.domain_flags = AMDGPU_GEM_CREATE_NO_CPU_ACCESS;
    } else {
        free(buffer);
        return -EINVAL;
    }
    request.in.bo_size = size;
    int r = drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_GEM_CREATE, &request);
    if (r == -EINVAL && heap == KILN_GPU_HEAP_GTT_COHERENT) {
        /* Older amdgpu kernels (e.g. Ubuntu 6.17 generic) reject GEM_CREATE_COHERENT|UNCACHED
         * on GTT; fall back to CPU-accessible GTT while keeping AMDGPU_VM_MTYPE_UC on the VA map. */
        memset(&request, 0, sizeof(request));
        request.in.bo_size = size;
        request.in.domains = AMDGPU_GEM_DOMAIN_GTT;
        request.in.domain_flags = AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED;
        r = drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_GEM_CREATE, &request);
    }
    if (r) { free(buffer); return r; }
    buffer->handle = request.out.handle;
    /* Every buffer has one stable GPU address for its whole lifetime. Shader
     * code may live in any buffer, so mappings are also executable. */
    uint32_t base_flags = AMDGPU_VM_PAGE_READABLE |
                          AMDGPU_VM_PAGE_WRITEABLE |
                          AMDGPU_VM_PAGE_EXECUTABLE;
    r = map_gpu_va(gpu, buffer->handle, size, base_flags | mtype_flags, &buffer->va);
    if (r && heap != KILN_GPU_HEAP_GTT_COHERENT && mtype_flags != AMDGPU_VM_MTYPE_DEFAULT) {
        r = map_gpu_va(gpu, buffer->handle, size, base_flags, &buffer->va);
    }
    if (r) {
        struct drm_gem_close close_request = {.handle = buffer->handle};
        (void)drm_ioctl_arg(gpu->fd, DRM_IOCTL_GEM_CLOSE, &close_request);
        free(buffer);
        return r;
    }
    buffer->gpu = gpu; buffer->size = size;
    r = gpu_mark_vm_dirty(gpu, buffer);
    if (r) { kiln_gpu_buffer_free(buffer); return r; }
    *out = buffer;
    return 0;
}

int kiln_gpu_buffer_alloc(kiln_gpu *gpu, uint64_t size, enum kiln_gpu_heap heap,
                            kiln_gpu_buffer **out) {
    if (!out || !size || check_gpu(gpu)) return -EINVAL;
    if (gpu->nv) {
        *out = NULL;
        kiln_gpu_buffer *b = calloc(1, sizeof(*b));
        if (!b) return -ENOMEM;
        uint64_t va = 0;
        void *cpu = NULL;
        int rc = kiln_nv_buffer_alloc(gpu->nv, size, heap, &b->nv_buf, &va, &cpu);
        if (rc) { free(b); return rc; }
        b->gpu = gpu;
        b->size = size;
        b->mapping = cpu;
        b->va.address = va;
        b->va.size = size;
        b->va.mapped = 1;
        *out = b;
        return 0;
    }
    return gpu_buffer_alloc_mtype(gpu, size, heap, gpu_default_vm_mtype(), out);
}

int kiln_gpu_buffer_import_dmabuf(kiln_gpu *gpu, int fd, kiln_gpu_buffer **out) {
    if (!out || fd < 0 || check_gpu(gpu)) return -EINVAL;
    if (gpu->nv) {
        *out = NULL;
        kiln_gpu_buffer *b = calloc(1, sizeof(*b));
        if (!b) return -ENOMEM;
        uint64_t va = 0, sz = 0;
        void *cpu = NULL;
        int rc = kiln_nv_buffer_import_dmabuf(gpu->nv, fd, &b->nv_buf, &va, &sz, &cpu);
        if (rc) { free(b); return rc; }
        b->gpu = gpu;
        b->size = sz;
        b->mapping = cpu;
        b->va.address = va;
        b->va.size = sz;
        b->va.mapped = 1;
        *out = b;
        return 0;
    }
    *out = NULL;
    kiln_gpu_buffer *buffer = calloc(1, sizeof(*buffer));
    if (!buffer) return -ENOMEM;
    struct drm_prime_handle request = {.handle = 0, .fd = fd};
    int r = drm_ioctl_arg(gpu->fd, DRM_IOCTL_PRIME_FD_TO_HANDLE, &request);
    if (r) { free(buffer); return r; }
    buffer->handle = request.handle;
    struct drm_gem_open open_request = {.name = 0};
    /* The generic GEM size ioctl is vendor-neutral; amdgpu reports the BO byte size. */
    (void)open_request;
    /* DMA-BUF size comes from fstat; GEM mapping size is rounded to pages below. */
    struct stat st;
    if (fstat(fd, &st) < 0) {
        int e = -errno;
        struct drm_gem_close close_request = {.handle = buffer->handle};
        (void)drm_ioctl_arg(gpu->fd, DRM_IOCTL_GEM_CLOSE, &close_request);
        free(buffer);
        return e;
    }
    buffer->size = (uint64_t)st.st_size;
    r = map_gpu_va(gpu, buffer->handle, buffer->size, AMDGPU_VM_PAGE_READABLE |
                   AMDGPU_VM_PAGE_WRITEABLE | AMDGPU_VM_PAGE_EXECUTABLE, &buffer->va);
    if (r) {
        struct drm_gem_close close_request = {.handle = buffer->handle};
        (void)drm_ioctl_arg(gpu->fd, DRM_IOCTL_GEM_CLOSE, &close_request);
        free(buffer);
        return r;
    }
    buffer->gpu = gpu;
    r = gpu_mark_vm_dirty(gpu, buffer);
    if (r) { kiln_gpu_buffer_free(buffer); return r; }
    *out = buffer;
    return 0;
}

int kiln_gpu_buffer_export_dmabuf(kiln_gpu_buffer *buffer, int *out_fd) {
    if (!buffer || !out_fd) return -EINVAL;
    if (buffer->nv_buf) return kiln_nv_buffer_export_dmabuf(buffer->nv_buf, out_fd);
    if (!buffer->handle) return -EINVAL;
    struct drm_prime_handle request = {.handle = buffer->handle, .fd = -1,
                                       .flags = DRM_CLOEXEC | DRM_RDWR};
    int r = drm_ioctl_arg(buffer->gpu->fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &request);
    if (r) return r;
    *out_fd = request.fd;
    return 0;
}

int kiln_gpu_buffer_export_ipc_fd(kiln_gpu_buffer *buffer, int *out_fd) {
    if (!buffer || !out_fd) return -EINVAL;
    if (buffer->nv_buf) {
        int rc = kiln_nv_buffer_export_ipc_fd(buffer->nv_buf, out_fd);
        if (rc == 0) return 0;
        return kiln_nv_buffer_export_dmabuf(buffer->nv_buf, out_fd);
    }
    return kiln_gpu_buffer_export_dmabuf(buffer, out_fd);
}

int kiln_gpu_buffer_map(kiln_gpu_buffer *buffer, void **out) {
    if (!buffer || !out) return -EINVAL;
    if (buffer->nv_buf) {
        int rc = kiln_nv_buffer_map(buffer->nv_buf, out);
        if (rc == 0) buffer->mapping = *out;
        return rc;
    }
    if (!buffer->handle) return -EINVAL;
    if (!buffer->mapping) {
        union drm_amdgpu_gem_mmap request;
        memset(&request, 0, sizeof(request));
        request.in.handle = buffer->handle;
        int r = drm_ioctl_arg(buffer->gpu->fd, DRM_IOCTL_AMDGPU_GEM_MMAP, &request);
        if (r) return r;
        buffer->mapping = mmap(NULL, buffer->size, PROT_READ | PROT_WRITE, MAP_SHARED,
                               buffer->gpu->fd, (off_t)request.out.addr_ptr);
        if (buffer->mapping == MAP_FAILED) {
            buffer->mapping = NULL;
            return -errno;
        }
    }
    *out = buffer->mapping; return 0;
}

int kiln_gpu_buffer_unmap(kiln_gpu_buffer *buffer) {
    if (!buffer) return -EINVAL;
    if (buffer->nv_buf) return kiln_nv_buffer_unmap(buffer->nv_buf);
    if (!buffer->handle) return -EINVAL;
    if (!buffer->mapping) return 0;
    int r = munmap(buffer->mapping, buffer->size) ? -errno : 0;
    if (!r) buffer->mapping = NULL;
    return r;
}

void kiln_gpu_buffer_free(kiln_gpu_buffer *buffer) {
    if (!buffer) return;
    if (buffer->nv_buf) {
        kiln_nv_buffer_free(buffer->nv_buf);
        free(buffer);
        return;
    }
    gpu_unmark_vm_dirty(buffer->gpu, buffer);
    if (buffer->mapping) (void)munmap(buffer->mapping, buffer->size);
    unmap_gpu_va(buffer->gpu, &buffer->va);
    if (buffer->handle) {
        struct drm_gem_close request = {.handle = buffer->handle};
        (void)drm_ioctl_arg(buffer->gpu->fd, DRM_IOCTL_GEM_CLOSE, &request);
    }
    free(buffer);
}

uint64_t kiln_gpu_buffer_size(const kiln_gpu_buffer *buffer) { return buffer ? buffer->size : 0; }
uint64_t kiln_gpu_buffer_address(const kiln_gpu_buffer *buffer) { return buffer ? buffer->va.address : 0; }

static int gpu_ensure_cs_resources(kiln_gpu *gpu) {
    if (!gpu->ib_bo) {
        int r = gpu_buffer_alloc_mtype(gpu, KILN_GPU_IB_POOL_BYTES,
                                       KILN_GPU_HEAP_GTT, AMDGPU_VM_MTYPE_DEFAULT,
                                       &gpu->ib_bo);
        if (r) return r;
        r = kiln_gpu_buffer_map(gpu->ib_bo, &gpu->ib_map);
        if (r) {
            kiln_gpu_buffer_free(gpu->ib_bo);
            gpu->ib_bo = NULL;
            return r;
        }
    }
    if (!gpu->cs_ctx_id) {
        union drm_amdgpu_ctx ctx_request;
        memset(&ctx_request, 0, sizeof(ctx_request));
        ctx_request.in.op = AMDGPU_CTX_OP_ALLOC_CTX;
        int r = drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_CTX, &ctx_request);
        if (r) return r;
        gpu->cs_ctx_id = ctx_request.out.alloc.ctx_id;
    }
    return 0;
}

static int gpu_get_cached_ip(kiln_gpu *gpu, uint32_t ip_type,
                             struct drm_amdgpu_info_hw_ip *out) {
    if (ip_type == AMDGPU_HW_IP_COMPUTE && gpu->have_compute_ip) {
        *out = gpu->compute_ip;
        return 0;
    }
    if (ip_type == AMDGPU_HW_IP_DMA && gpu->have_dma_ip) {
        *out = gpu->dma_ip;
        return 0;
    }
    struct drm_amdgpu_info_hw_ip ip = {0};
    struct drm_amdgpu_info request;
    memset(&request, 0, sizeof(request));
    request.return_pointer = (uint64_t)(uintptr_t)&ip;
    request.return_size = sizeof(ip);
    request.query = AMDGPU_INFO_HW_IP_INFO;
    request.query_hw_ip.type = ip_type;
    request.query_hw_ip.ip_instance = 0;
    int r = drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_INFO, &request);
    if (r) return r;
    if (ip_type == AMDGPU_HW_IP_COMPUTE) { gpu->compute_ip = ip; gpu->have_compute_ip = 1; }
    if (ip_type == AMDGPU_HW_IP_DMA) { gpu->dma_ip = ip; gpu->have_dma_ip = 1; }
    *out = ip;
    return 0;
}

/* Copy a packet stream into the persistent mapped indirect buffer, submit it
 * on ring 0 of the given engine using the persistent DRM context, and wait
 * for its fence with a proper relative timeout. */
static int submit_ib(kiln_gpu *gpu, unsigned ip_type,
                     const struct drm_amdgpu_info_hw_ip *ip, uint32_t pad_word,
                     const uint32_t *words, uint32_t count, uint32_t ib_flags,
                     kiln_gpu_buffer *const *buffers, uint32_t buffer_count) {
    uint32_t align = ip->ib_size_alignment ? ip->ib_size_alignment : 4;
    if (align % sizeof(uint32_t) || align > KILN_GPU_PAGE_SIZE ||
        ip->ib_start_alignment > KILN_GPU_PAGE_SIZE) return -ENOTSUP;
    uint64_t ib_bytes = (uint64_t)count * sizeof(uint32_t);
    ib_bytes = (ib_bytes + align - 1) / align * align;
    if (!count || ib_bytes > KILN_GPU_IB_POOL_BYTES) return -E2BIG;
    if (buffer_count > 66) return -E2BIG;
    for (uint32_t i = 0; i < buffer_count; ++i)
        if (!buffers[i] || buffers[i]->gpu != gpu) return -EINVAL;

    int r = gpu_ensure_cs_resources(gpu);
    if (r) return r;

    uint32_t *dwords = gpu->ib_map;
    memcpy(dwords, words, count * sizeof(uint32_t));
    for (uint64_t i = count; i < ib_bytes / sizeof(uint32_t); ++i) dwords[i] = pad_word;

    struct drm_amdgpu_bo_list_entry entries[67];
    for (uint32_t i = 0; i <= buffer_count; ++i) {
        entries[i].bo_handle = (i < buffer_count) ? buffers[i]->handle : gpu->ib_bo->handle;
        entries[i].bo_priority = 0;
    }
    struct drm_amdgpu_cs_chunk_data chunk_data;
    memset(&chunk_data, 0, sizeof(chunk_data));
    chunk_data.ib_data._pad = 0;
    chunk_data.ib_data.va_start = gpu->ib_bo->va.address;
    chunk_data.ib_data.ib_bytes = (uint32_t)ib_bytes;
    chunk_data.ib_data.ip_type = ip_type;
    chunk_data.ib_data.ip_instance = 0;
    chunk_data.ib_data.ring = 0;
    chunk_data.ib_data.flags = ib_flags;
    struct drm_amdgpu_cs_chunk chunks[2];
    memset(chunks, 0, sizeof(chunks));
    chunks[0].chunk_id = AMDGPU_CHUNK_ID_IB;
    chunks[0].length_dw = (uint32_t)(sizeof(chunk_data) / sizeof(uint32_t));
    chunks[0].chunk_data = (uint64_t)(uintptr_t)&chunk_data;
    struct drm_amdgpu_bo_list_in inline_bo_list = {
        .bo_number = buffer_count + 1,
        .bo_info_size = sizeof(struct drm_amdgpu_bo_list_entry),
        .bo_info_ptr = (uint64_t)(uintptr_t)entries
    };
    chunks[1].chunk_id = AMDGPU_CHUNK_ID_BO_HANDLES;
    chunks[1].length_dw = (uint32_t)(sizeof(inline_bo_list) / sizeof(uint32_t));
    chunks[1].chunk_data = (uint64_t)(uintptr_t)&inline_bo_list;
    union drm_amdgpu_cs cs_request;
    memset(&cs_request, 0, sizeof(cs_request));
    uint64_t chunk_array[2];
    for (unsigned i = 0; i < 2; ++i) chunk_array[i] = (uint64_t)(uintptr_t)&chunks[i];
    cs_request.in.chunks = (uint64_t)(uintptr_t)chunk_array;
    cs_request.in.num_chunks = 2;
    cs_request.in.ctx_id = gpu->cs_ctx_id;
    r = drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_CS, &cs_request);
    if (r) return r;

    /* DRM_IOCTL_AMDGPU_WAIT_CS takes a RELATIVE timeout in nanoseconds. */
    struct timespec start;
    if (clock_gettime(CLOCK_MONOTONIC, &start)) {
        r = -errno;
    } else {
        uint64_t deadline = (uint64_t)start.tv_sec * 1000000000ull + (uint64_t)start.tv_nsec +
                            KILN_GPU_FENCE_TIMEOUT_NS;
        for (;;) {
            struct timespec now;
            if (clock_gettime(CLOCK_MONOTONIC, &now)) { r = -errno; break; }
            uint64_t now_ns = (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
            if (now_ns >= deadline) { r = -ETIMEDOUT; break; }
            union drm_amdgpu_wait_cs wait_request;
            memset(&wait_request, 0, sizeof(wait_request));
            wait_request.in.timeout = deadline - now_ns;
            wait_request.in.ip_type = ip_type;
            wait_request.in.ip_instance = 0;
            wait_request.in.ring = 0;
            wait_request.in.ctx_id = gpu->cs_ctx_id;
            wait_request.in.handle = cs_request.out.handle;
            r = drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_WAIT_CS, &wait_request);
            if (r == -EINTR) continue;
            if (r) break;
            if (!wait_request.out.status) break;
        }
    }
    if (!r) {
        union drm_amdgpu_ctx state_request;
        memset(&state_request, 0, sizeof(state_request));
        state_request.in.op = AMDGPU_CTX_OP_QUERY_STATE2;
        state_request.in.ctx_id = gpu->cs_ctx_id;
        if (!drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_CTX, &state_request) &&
            (state_request.out.state.flags & AMDGPU_CTX_QUERY2_FLAGS_RESET)) {
            /* Discard reset context so subsequent submissions allocate a clean one. */
            union drm_amdgpu_ctx free_req;
            memset(&free_req, 0, sizeof(free_req));
            free_req.in.op = AMDGPU_CTX_OP_FREE_CTX;
            free_req.in.ctx_id = gpu->cs_ctx_id;
            (void)drm_ioctl_arg(gpu->fd, DRM_IOCTL_AMDGPU_CTX, &free_req);
            gpu->cs_ctx_id = 0;
            r = -EIO;
        }
    }
    return r;
}

static int sdma_version_supported(const struct drm_amdgpu_info_hw_ip *ip) {
    if (!(ip->available_rings & 1u)) return 0;
    /* SDMA 4.x (CDNA/Instinct MI100/MI200/MI300/MI325X), SDMA 6.0 (RDNA3/Strix Halo),
     * and SDMA 7.0 (RDNA4/GFX12) share the identical 7-dword COPY_LINEAR (header,
     * count-1, param=0, src_lo/hi, dst_lo/hi) and 5-dword CONST_FILL packet layouts
     * (see Linux sdma_v4_4_2.c, sdma_v6_0.c, and sdma_v7_0.c). */
    return ip->hw_ip_version_major == 4 ||
           (ip->hw_ip_version_major == 6 && ip->hw_ip_version_minor == 0) ||
           (ip->hw_ip_version_major == 7 && ip->hw_ip_version_minor == 0);
}

int kiln_gpu_sdma_copy(kiln_gpu *gpu, kiln_gpu_buffer *dst, uint64_t dst_offset,
                         kiln_gpu_buffer *src, uint64_t src_offset, uint64_t bytes) {
    if (check_gpu(gpu) || !dst || !src || dst->gpu != gpu || src->gpu != gpu ||
        dst_offset > dst->size || src_offset > src->size || bytes > dst->size - dst_offset ||
        bytes > src->size - src_offset) return -EINVAL;
    if (!bytes) return 0;
    if (gpu->nv) {
        if (src == dst && src_offset < dst_offset + bytes && dst_offset < src_offset + bytes)
            return -EINVAL;
        return kiln_nv_copy(gpu->nv, dst->va.address + dst_offset,
                            src->va.address + src_offset, bytes);
    }
    /* Match SDMA 4.x/6.0 copy_max_bytes per packet (4 MiB). */
    if (bytes > 0x400000) return -E2BIG;
    if (src == dst && src_offset < dst_offset + bytes &&
        dst_offset < src_offset + bytes) return -EINVAL;
    struct drm_amdgpu_info_hw_ip ip = {0};
    int query = gpu_get_cached_ip(gpu, AMDGPU_HW_IP_DMA, &ip);
    if (query) return query;
    if (!sdma_version_supported(&ip)) return -ENOTSUP;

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
    kiln_gpu_buffer *resources[] = { src, dst };
    return submit_ib(gpu, AMDGPU_HW_IP_DMA, &ip, 0, packet, SDMA6_COPY_LINEAR_DWORDS,
                     0, resources, 2);
}

int kiln_gpu_fill(kiln_gpu *gpu, kiln_gpu_buffer *dst, uint64_t dst_offset,
                    uint64_t bytes, uint32_t pattern) {
    if (check_gpu(gpu) || !dst || dst->gpu != gpu ||
        dst_offset > dst->size || bytes > dst->size - dst_offset) return -EINVAL;
    if (dst_offset % 4 || bytes % 4) return -EINVAL;
    if (!bytes) return 0;
    if (gpu->nv) return kiln_nv_fill(gpu->nv, dst->va.address + dst_offset, bytes, pattern);
    struct drm_amdgpu_info_hw_ip ip = {0};
    int query = gpu_get_cached_ip(gpu, AMDGPU_HW_IP_DMA, &ip);
    if (query) return query;
    if (!sdma_version_supported(&ip)) return -ENOTSUP;

    /* Batch up to 128 4-MiB constant-fill packets (512 MiB) into a single IB. */
    uint32_t packets[128 * SDMA6_CONST_FILL_DWORDS];
    kiln_gpu_buffer *resources[] = { dst };
    while (bytes) {
        uint32_t count = 0;
        while (bytes && count < 128) {
            uint64_t chunk = bytes > 0x400000 ? 0x400000 : bytes;
            uint64_t address = dst->va.address + dst_offset;
            uint32_t *p = &packets[count * SDMA6_CONST_FILL_DWORDS];
            p[0] = SDMA6_OP_CONST_FILL | (SDMA6_FILLSIZE_DWORD << 30);
            p[1] = (uint32_t)address;
            p[2] = (uint32_t)(address >> 32);
            p[3] = pattern;
            p[4] = (uint32_t)(chunk - 1);
            dst_offset += chunk;
            bytes -= chunk;
            ++count;
        }
        int r = submit_ib(gpu, AMDGPU_HW_IP_DMA, &ip, 0, packets,
                          count * SDMA6_CONST_FILL_DWORDS, 0, resources, 1);
        if (r) return r;
    }
    return 0;
}

int kiln_gpu_copy(kiln_gpu *gpu, kiln_gpu_buffer *dst, uint64_t dst_offset,
                    kiln_gpu_buffer *src, uint64_t src_offset, uint64_t bytes) {
    if (check_gpu(gpu) || !dst || !src || dst->gpu != gpu || src->gpu != gpu ||
        dst_offset > dst->size || src_offset > src->size || bytes > dst->size - dst_offset ||
        bytes > src->size - src_offset) return -EINVAL;
    if (src == dst && src_offset < dst_offset + bytes && dst_offset < src_offset + bytes)
        return -EINVAL;
    if (!bytes) return 0;
    if (gpu->nv) {
        return kiln_nv_copy(gpu->nv, dst->va.address + dst_offset,
                            src->va.address + src_offset, bytes);
    }
    struct drm_amdgpu_info_hw_ip ip = {0};
    int query = gpu_get_cached_ip(gpu, AMDGPU_HW_IP_DMA, &ip);
    if (query) return query;
    if (!sdma_version_supported(&ip)) return -ENOTSUP;

    /* Batch up to 128 4-MiB linear copies (512 MiB) into a single IB & fence. */
    uint32_t packets[128 * SDMA6_COPY_LINEAR_DWORDS];
    kiln_gpu_buffer *resources[] = { src, dst };
    while (bytes) {
        uint32_t count = 0;
        while (bytes && count < 128) {
            uint64_t chunk = bytes > 0x400000 ? 0x400000 : bytes;
            uint64_t src_addr = src->va.address + src_offset;
            uint64_t dst_addr = dst->va.address + dst_offset;
            uint32_t *p = &packets[count * SDMA6_COPY_LINEAR_DWORDS];
            p[0] = SDMA6_OP_COPY | (SDMA6_SUBOP_COPY_LINEAR << 8);
            p[1] = (uint32_t)(chunk - 1);
            p[2] = 0;
            p[3] = (uint32_t)src_addr;
            p[4] = (uint32_t)(src_addr >> 32);
            p[5] = (uint32_t)dst_addr;
            p[6] = (uint32_t)(dst_addr >> 32);
            dst_offset += chunk;
            src_offset += chunk;
            bytes -= chunk;
            ++count;
        }
        int r = submit_ib(gpu, AMDGPU_HW_IP_DMA, &ip, 0, packets,
                          count * SDMA6_COPY_LINEAR_DWORDS, 0, resources, 2);
        if (r) return r;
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
#define ELF_SHT_NOTE 7u
#define ELF_NOTE_AMDGPU_METADATA 0x20u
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

struct kiln_gpu_kernel_impl {
    char name[64];
    uint64_t entry_offset;
    uint64_t descriptor_offset;   /* AMDHSA kernel descriptor (.kd) address */
    uint64_t kernarg_size;
    uint32_t group_segment_size;
    uint32_t private_segment_size;
    uint32_t compute_pgm_rsrc1;
    uint32_t compute_pgm_rsrc2;
    uint32_t compute_pgm_rsrc3;
    uint32_t wavefront_size;
    uint16_t kernel_code_properties;
    uint16_t kernarg_preload;
    struct kiln_gpu_kernel_arg *args;   /* metadata formal parameters, may be NULL */
    uint32_t arg_count;
    uint32_t max_flat_workgroup_size;    /* metadata, 0 when absent */
};

struct kiln_gpu_code_object {
    kiln_nv_code_object *nv_co;
    kiln_gpu *gpu;
    kiln_gpu_buffer *buffer;   /* holds every allocated section */
    uint32_t mach;               /* EF_AMDGPU_MACH_AMDGCN_* */
    uint32_t kernel_count;
    struct kiln_gpu_kernel_impl *kernels;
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

/* Minimal MessagePack reader for the NT_AMDGPU_METADATA note. The note is a
 * small self-describing map; we only navigate it by key, so there is no need
 * to allocate or to support every wire type. */
struct mp_reader {
    const unsigned char *p;
    const unsigned char *end;
    int bad;
};

static uint64_t mp_be(const unsigned char *p, unsigned n) {
    uint64_t v = 0;
    for (unsigned i = 0; i < n; ++i) v = (v << 8) | p[i];
    return v;
}

static int mp_need(struct mp_reader *r, uint64_t n) {
    if (r->bad || n > (uint64_t)(r->end - r->p)) { r->bad = 1; return 0; }
    return 1;
}

/* Returns the length of a map or array header and advances past it, or -1 on
 * a mismatched or malformed value. */
static int64_t mp_container(struct mp_reader *r, int is_map) {
    if (!mp_need(r, 1)) return -1;
    unsigned char b = *r->p++;
    int64_t n = -1;
    if (is_map && (b & 0xf0) == 0x80) n = b & 0x0f;
    else if (!is_map && (b & 0xf0) == 0x90) n = b & 0x0f;
    else if (is_map && b == 0xde) { if (!mp_need(r, 2)) return -1; n = (int64_t)mp_be(r->p, 2); r->p += 2; }
    else if (is_map && b == 0xdf) { if (!mp_need(r, 4)) return -1; n = (int64_t)mp_be(r->p, 4); r->p += 4; }
    else if (!is_map && b == 0xdc) { if (!mp_need(r, 2)) return -1; n = (int64_t)mp_be(r->p, 2); r->p += 2; }
    else if (!is_map && b == 0xdd) { if (!mp_need(r, 4)) return -1; n = (int64_t)mp_be(r->p, 4); r->p += 4; }
    else r->bad = 1;
    return n;
}

static int mp_uint(struct mp_reader *r, uint64_t *out) {
    if (!mp_need(r, 1)) return -1;
    unsigned char b = *r->p++;
    if (b <= 0x7f) { *out = b; return 0; }
    unsigned n = 0;
    switch (b) {
    case 0xcc: n = 1; break;
    case 0xcd: n = 2; break;
    case 0xce: n = 4; break;
    case 0xcf: n = 8; break;
    default: r->bad = 1; return -1;
    }
    if (!mp_need(r, n)) return -1;
    *out = mp_be(r->p, n);
    r->p += n;
    return 0;
}

static int mp_str(struct mp_reader *r, const unsigned char **out, uint64_t *len) {
    if (!mp_need(r, 1)) return -1;
    unsigned char b = *r->p++;
    uint64_t n = 0;
    if ((b & 0xe0) == 0xa0) n = b & 0x1f;
    else if (b == 0xd9) { if (!mp_need(r, 1)) return -1; n = *r->p++; }
    else if (b == 0xda) { if (!mp_need(r, 2)) return -1; n = mp_be(r->p, 2); r->p += 2; }
    else if (b == 0xdb) { if (!mp_need(r, 4)) return -1; n = mp_be(r->p, 4); r->p += 4; }
    else { r->bad = 1; return -1; }
    if (!mp_need(r, n)) return -1;
    *out = r->p;
    *len = n;
    r->p += n;
    return 0;
}

static int mp_bool(struct mp_reader *r, int *out) {
    if (!mp_need(r, 1)) return -1;
    unsigned char b = *r->p++;
    if (b == 0xc2) { *out = 0; return 0; }
    if (b == 0xc3) { *out = 1; return 0; }
    r->bad = 1;
    return -1;
}

/* Advance past one complete value of any supported type. */
static int mp_skip(struct mp_reader *r);

static int mp_skip_container(struct mp_reader *r, int64_t n, int is_map) {
    int64_t count = is_map ? n * 2 : n;
    for (int64_t i = 0; i < count; ++i)
        if (mp_skip(r)) return -1;
    return 0;
}

static int mp_skip(struct mp_reader *r) {
    if (!mp_need(r, 1)) return -1;
    unsigned char b = *r->p;
    if (b <= 0x7f || b >= 0xe0) { r->p++; return 0; }
    if ((b & 0xf0) == 0x80) { r->p++; return mp_skip_container(r, b & 0x0f, 1); }
    if ((b & 0xf0) == 0x90) { r->p++; return mp_skip_container(r, b & 0x0f, 0); }
    if ((b & 0xe0) == 0xa0) { r->p++; if (!mp_need(r, b & 0x1f)) return -1; r->p += b & 0x1f; return 0; }
    switch (b) {
    case 0xc0: case 0xc2: case 0xc3: r->p++; return 0;
    case 0xcc: case 0xd0: r->p++; if (!mp_need(r, 1)) return -1; r->p += 1; return 0;
    case 0xcd: case 0xd1: r->p++; if (!mp_need(r, 2)) return -1; r->p += 2; return 0;
    case 0xce: case 0xd2: case 0xca: r->p++; if (!mp_need(r, 4)) return -1; r->p += 4; return 0;
    case 0xcf: case 0xd3: case 0xcb: r->p++; if (!mp_need(r, 8)) return -1; r->p += 8; return 0;
    case 0xc4: case 0xd9: { r->p++; if (!mp_need(r, 1)) return -1; uint64_t n = *r->p++; if (!mp_need(r, n)) return -1; r->p += n; return 0; }
    case 0xc5: case 0xda: { r->p++; if (!mp_need(r, 2)) return -1; uint64_t n = mp_be(r->p, 2); r->p += 2; if (!mp_need(r, n)) return -1; r->p += n; return 0; }
    case 0xc6: case 0xdb: { r->p++; if (!mp_need(r, 4)) return -1; uint64_t n = mp_be(r->p, 4); r->p += 4; if (!mp_need(r, n)) return -1; r->p += n; return 0; }
    case 0xdc: case 0xde: { r->p++; if (!mp_need(r, 2)) return -1; uint64_t n = mp_be(r->p, 2); r->p += 2; return mp_skip_container(r, (int64_t)n, b == 0xde); }
    case 0xdd: case 0xdf: { r->p++; if (!mp_need(r, 4)) return -1; uint64_t n = mp_be(r->p, 4); r->p += 4; return mp_skip_container(r, (int64_t)n, b == 0xdf); }
    case 0xd4: case 0xd5: case 0xd6: case 0xd7: case 0xd8: {
        unsigned extra = 1u << (b - 0xd4);
        r->p++; if (!mp_need(r, 1 + extra)) return -1; r->p += 1 + extra; return 0;
    }
    default: r->bad = 1; return -1;
    }
}

static uint32_t arg_kind_from_str(const unsigned char *s, uint64_t n) {
    static const struct { const char *name; uint32_t kind; } kinds[] = {
        { "by_value", KILN_GPU_ARG_BY_VALUE },
        { "global_buffer", KILN_GPU_ARG_GLOBAL_BUFFER },
        { "dynamic_shared_pointer", KILN_GPU_ARG_LOCAL_BUFFER },
        { "local_buffer", KILN_GPU_ARG_LOCAL_BUFFER },
    };
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); ++i) {
        size_t wl = strlen(kinds[i].name);
        if (n == wl && !memcmp(s, kinds[i].name, wl)) return kinds[i].kind;
    }
    return KILN_GPU_ARG_OTHER;
}

/* AMDHSA address-space names, from the AMDHSA metadata spec. */
static uint32_t address_space_from_str(const unsigned char *s, uint64_t n) {
    static const struct { const char *name; uint32_t space; } spaces[] = {
        { "private", 0 }, { "global", 1 }, { "constant", 2 },
        { "local", 3 }, { "generic", 4 },
    };
    for (size_t i = 0; i < sizeof(spaces) / sizeof(spaces[0]); ++i) {
        size_t wl = strlen(spaces[i].name);
        if (n == wl && !memcmp(s, spaces[i].name, wl)) return spaces[i].space;
    }
    return 0;
}

/* Walk the metadata note and attach the formal parameters of each named
 * kernel. Unknown keys and types are skipped, so a newer compiler that adds
 * fields still loads. */
static void parse_metadata_args(kiln_gpu_code_object *object, const unsigned char *note,
                                uint64_t note_size) {
    struct mp_reader r = { note, note + note_size, 0 };
    int64_t fields = mp_container(&r, 1);
    if (fields < 0) return;
    const unsigned char *kernels = NULL;
    uint64_t kernels_size = 0;
    for (int64_t i = 0; i < fields && !r.bad; ++i) {
        const unsigned char *key = NULL;
        uint64_t key_len = 0;
        if (mp_str(&r, &key, &key_len)) return;
        int is_kernels = key_len == strlen("amdhsa.kernels") &&
                         !memcmp(key, "amdhsa.kernels", key_len);
        if (is_kernels) kernels = r.p;
        if (mp_skip(&r)) return;
        if (is_kernels) kernels_size = (uint64_t)(r.p - kernels);
    }
    if (!kernels || r.bad) return;

    struct mp_reader ka = { kernels, kernels + kernels_size, 0 };
    int64_t count = mp_container(&ka, 0);
    if (count < 0) return;
    for (int64_t ki = 0; ki < count && !ka.bad; ++ki) {
        const unsigned char *kernel_start = ka.p;
        int64_t kfields = mp_container(&ka, 1);
        if (kfields < 0) return;
        const unsigned char *kernel_end = NULL;

        /* First pass: find the name and the arg array for this kernel. */
        const unsigned char *args = NULL;
        uint64_t args_size = 0;
        uint32_t max_flat = 0;
        struct mp_reader scan = ka;
        char name[64] = { 0 };
        for (int64_t f = 0; f < kfields; ++f) {
            const unsigned char *key = NULL;
            uint64_t key_len = 0;
            if (mp_str(&scan, &key, &key_len)) goto next_kernel;
            if (key_len == 5 && !memcmp(key, ".name", 5)) {
                const unsigned char *s = NULL;
                uint64_t n = 0;
                if (mp_str(&scan, &s, &n)) goto next_kernel;
                uint64_t copy = n < sizeof(name) - 1 ? n : sizeof(name) - 1;
                memcpy(name, s, copy);
            } else if (key_len == 5 && !memcmp(key, ".args", 5)) {
                args = scan.p;
                if (mp_skip(&scan)) { args = NULL; }
                else args_size = (uint64_t)(scan.p - args);
            } else if (key_len == 24 && !memcmp(key, ".max_flat_workgroup_size", 24)) {
                uint64_t v;
                if (mp_uint(&scan, &v)) goto next_kernel;
                max_flat = (uint32_t)v;
            } else {
                mp_skip(&scan);
            }
            if (scan.bad) break;
        }
        kernel_end = scan.p;

        if (name[0]) {
            int index = -1;
            for (uint32_t i = 0; i < object->kernel_count; ++i)
                if (!strcmp(object->kernels[i].name, name)) { index = (int)i; break; }
            if (index >= 0) object->kernels[index].max_flat_workgroup_size = max_flat;
            if (index >= 0 && args && args_size) {
                struct mp_reader ar = { args, args + args_size, 0 };
                int64_t nargs = mp_container(&ar, 0);
                if (nargs > 0) {
                    struct kiln_gpu_kernel_arg *parsed =
                        calloc((size_t)nargs, sizeof(*parsed));
                    if (parsed) {
                        int ok = 1;
                        for (int64_t ai = 0; ai < nargs && !ar.bad; ++ai) {
                            int64_t afields = mp_container(&ar, 1);
                            if (afields < 0) { ok = 0; break; }
                            struct kiln_gpu_kernel_arg arg;
                            memset(&arg, 0, sizeof(arg));
                            for (int64_t f = 0; f < afields; ++f) {
                                const unsigned char *key = NULL;
                                uint64_t key_len = 0;
                                if (mp_str(&ar, &key, &key_len)) { ok = 0; break; }
                                if (key_len == 7 && !memcmp(key, ".offset", 7)) {
                                    uint64_t v;
                                    if (mp_uint(&ar, &v)) { ok = 0; break; }
                                    arg.offset = (uint32_t)v;
                                } else if (key_len == 5 && !memcmp(key, ".size", 5)) {
                                    uint64_t v;
                                    if (mp_uint(&ar, &v)) { ok = 0; break; }
                                    arg.size = (uint32_t)v;
                                } else if (key_len == 11 && !memcmp(key, ".value_kind", 11)) {
                                    const unsigned char *s = NULL;
                                    uint64_t n = 0;
                                    if (mp_str(&ar, &s, &n)) { ok = 0; break; }
                                    arg.kind = arg_kind_from_str(s, n);
                                } else if (key_len == 14 && !memcmp(key, ".address_space", 14)) {
                                    const unsigned char *s = NULL;
                                    uint64_t n = 0;
                                    if (mp_str(&ar, &s, &n)) { ok = 0; break; }
                                    arg.address_space = address_space_from_str(s, n);
                                } else if (key_len == 9 && !memcmp(key, ".is_const", 9)) {
                                    int b;
                                    if (mp_bool(&ar, &b)) { ok = 0; break; }
                                    arg.is_const = (uint32_t)b;
                                } else if (mp_skip(&ar)) { ok = 0; break; }
                            }
                            if (!ok) break;
                            if (!arg.kind) arg.kind = KILN_GPU_ARG_OTHER;
                            parsed[ai] = arg;
                        }
                        if (ok && !ar.bad) {
                            struct kiln_gpu_kernel_impl *k = &object->kernels[index];
                            free(k->args);
                            k->args = parsed;
                            k->arg_count = (uint32_t)nargs;
                            parsed = NULL;
                        }
                        free(parsed);
                    }
                }
            }
        }

        ka.p = kernel_end;
        if (ka.bad) break;
        continue;
next_kernel:
        (void)kernel_start;
        return;
    }
}

int kiln_gpu_code_object_load(kiln_gpu *gpu, const void *image, uint64_t size,
                                kiln_gpu_code_object **out_object) {
    if (out_object) *out_object = NULL;
    if (check_gpu(gpu) || !image || !out_object || size == 0u)
        return -EINVAL;
    if (gpu->nv) {
        kiln_nv_code_object *nv_co = NULL;
        int rc = kiln_nv_code_object_load(gpu->nv, image, size, &nv_co);
        if (rc) return rc;
        kiln_gpu_code_object *obj = calloc(1, sizeof(*obj));
        if (!obj) { kiln_nv_code_object_free(nv_co); return -ENOMEM; }
        obj->gpu = gpu;
        obj->nv_co = nv_co;
        obj->kernel_count = (uint32_t)kiln_nv_code_object_kernel_count(nv_co);
        *out_object = obj;
        return 0;
    }
    if (size < sizeof(struct elf64_header))
        return -EINVAL;
    const unsigned char *base = image;
    const struct elf64_header *eh = (const struct elf64_header *)image;
    if (eh->ident[0] != 0x7f || eh->ident[1] != 'E' || eh->ident[2] != 'L' ||
        eh->ident[3] != 'F' || eh->ident[4] != 2 || eh->ident[5] != 1 ||
        read_le16((const unsigned char *)&eh->machine) != ELF_E_MACHINE_AMDGPU)
        return -EINVAL;
    uint32_t mach = read_le32((const unsigned char *)&eh->flags) & ELF_AMDGPU_MACH_MASK;
    if (!kiln_gpu_code_object_target_supported(mach))
        return -ENOTSUP;
    uint32_t mach_major = kiln_gpu_mach_major(mach);
    struct drm_amdgpu_info_hw_ip comp_ip = {0};
    if (gpu_get_cached_ip(gpu, AMDGPU_HW_IP_COMPUTE, &comp_ip) == 0 &&
        comp_ip.hw_ip_version_major) {
        if (comp_ip.hw_ip_version_major != mach_major) return -ENOTSUP;
        if (mach_major == 9u &&
            kiln_gpu_mach_gfx9_minor(mach) != comp_ip.hw_ip_version_minor)
            return -ENOTSUP;
    }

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

    struct kiln_gpu_code_object *object = calloc(1, sizeof(*object));
    if (!object) return -ENOMEM;
    object->gpu = gpu;
    object->mach = mach;
    void *map = NULL;
    int r = kiln_gpu_buffer_alloc(gpu, image_size, KILN_GPU_HEAP_GTT, &object->buffer);
    if (r) goto fail;
    r = kiln_gpu_buffer_map(object->buffer, &map);
    if (r) goto fail;
    memset(map, 0, image_size);

    /* Copy each allocatable section and record the kernel descriptors. */
    uint32_t kernel_capacity = 0;
    const unsigned char *metadata = NULL;
    uint64_t metadata_size = 0;
    for (uint16_t i = 0; i < shnum; ++i) {
        const unsigned char *sp = sections + (uint64_t)i * shentsize;
        uint32_t type = read_le32(sp + 4);
        uint64_t flags = read_le64(sp + 8), addr = read_le64(sp + 16);
        uint64_t offset = read_le64(sp + 24), sec_size = read_le64(sp + 32);
        if (type == ELF_SHT_NOTE && range_ok(offset, sec_size, size)) {
            const unsigned char *np = base + offset;
            uint64_t no = 0;
            while (no + 12 <= sec_size) {
                uint32_t namesz = read_le32(np + no);
                uint32_t descsz = read_le32(np + no + 4);
                uint32_t ntype = read_le32(np + no + 8);
                uint64_t name_start = no + 12;
                uint64_t desc_start = name_start + ((namesz + 3u) & ~3u);
                uint64_t next = desc_start + ((descsz + 3u) & ~3u);
                if (next > sec_size) break;
                if (ntype == ELF_NOTE_AMDGPU_METADATA && namesz >= 6 &&
                    !memcmp(np + name_start, "AMDGPU", 6)) {
                    metadata = np + desc_start;
                    metadata_size = descsz;
                }
                no = next;
            }
        }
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
                struct kiln_gpu_kernel_impl *k = &object->kernels[object->kernel_count++];
                memset(k, 0, sizeof(*k));
                k->entry_offset = (uint64_t)entry;
                k->descriptor_offset = kd_address;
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

    /* The metadata note names each kernel, so parse it after descriptor
     * discovery and name recovery have populated the kernel list. */
    if (metadata) parse_metadata_args(object, metadata, metadata_size);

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
            uint64_t gpu_address = kiln_gpu_buffer_address(object->buffer) + at;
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

    r = kiln_gpu_buffer_unmap(object->buffer);
    if (r) goto fail;
    *out_object = object;
    return 0;
fail:
    if (map) (void)kiln_gpu_buffer_unmap(object->buffer);
    if (object->buffer) kiln_gpu_buffer_free(object->buffer);
    for (uint32_t i = 0; i < object->kernel_count; ++i) free(object->kernels[i].args);
    free(object->kernels);
    free(object);
    return r;
}

void kiln_gpu_code_object_free(kiln_gpu_code_object *object) {
    if (!object) return;
    if (object->nv_co) {
        kiln_nv_code_object_free(object->nv_co);
        free(object);
        return;
    }
    kiln_gpu_buffer_free(object->buffer);
    for (uint32_t i = 0; i < object->kernel_count; ++i)
        free(object->kernels[i].args);
    free(object->kernels);
    free(object);
}

int kiln_gpu_code_object_kernel_count(const kiln_gpu_code_object *object) {
    if (!object) return -EINVAL;
    if (object->nv_co) return kiln_nv_code_object_kernel_count(object->nv_co);
    return (int)object->kernel_count;
}

int kiln_gpu_code_object_kernel_info(const kiln_gpu_code_object *object, int index,
                                       struct kiln_gpu_kernel_info *out_info) {
    if (!object || !out_info) return -EINVAL;
    if (object->nv_co) return kiln_nv_code_object_kernel_info(object->nv_co, index, out_info);
    if (index < 0 || (uint32_t)index >= object->kernel_count)
        return -EINVAL;
    const struct kiln_gpu_kernel_impl *k = &object->kernels[index];
    memset(out_info, 0, sizeof(*out_info));
    snprintf(out_info->name, sizeof(out_info->name), "%s", k->name);
    out_info->code_offset = k->entry_offset;
    out_info->kernarg_size = k->kernarg_size;
    out_info->group_segment_size = k->group_segment_size;
    out_info->private_segment_size = k->private_segment_size;
    out_info->vgpr_count = descriptor_vgpr_count(k->compute_pgm_rsrc1);
    out_info->sgpr_count = descriptor_sgpr_count(k->compute_pgm_rsrc1);
    out_info->wavefront_size = k->wavefront_size;
    out_info->max_flat_workgroup_size = k->max_flat_workgroup_size;
    return 0;
}

int kiln_gpu_code_object_find_kernel(const kiln_gpu_code_object *object, const char *name) {
    if (!object || !name) return -EINVAL;
    if (object->nv_co) return kiln_nv_code_object_find_kernel(object->nv_co, name);
    for (uint32_t i = 0; i < object->kernel_count; ++i)
        if (!strcmp(object->kernels[i].name, name)) return (int)i;
    return -ENOENT;
}

uint64_t kiln_gpu_code_object_kernel_descriptor(const kiln_gpu_code_object *object, int index) {
    if (!object || object->nv_co || index < 0 || (uint32_t)index >= object->kernel_count) return 0;
    return object->buffer->va.address + object->kernels[index].descriptor_offset;
}

kiln_gpu_buffer *kiln_gpu_code_object_buffer(const kiln_gpu_code_object *object) {
    return object ? object->buffer : NULL;
}

int kiln_gpu_code_object_kernel_arg_count(const kiln_gpu_code_object *object, int index) {
    if (!object) return -EINVAL;
    if (object->nv_co) return kiln_nv_code_object_kernel_arg_count(object->nv_co, index);
    if (index < 0 || (uint32_t)index >= object->kernel_count) return -EINVAL;
    return (int)object->kernels[index].arg_count;
}

int kiln_gpu_code_object_kernel_arg_info(const kiln_gpu_code_object *object, int index,
                                           int arg_index, struct kiln_gpu_kernel_arg *out_info) {
    if (!object || !out_info) return -EINVAL;
    if (object->nv_co) return kiln_nv_code_object_kernel_arg_info(object->nv_co, index, arg_index, out_info);
    if (index < 0 || (uint32_t)index >= object->kernel_count)
        return -EINVAL;
    const struct kiln_gpu_kernel_impl *k = &object->kernels[index];
    if (arg_index < 0 || (uint32_t)arg_index >= k->arg_count) return -EINVAL;
    *out_info = k->args[arg_index];
    return 0;
}

int kiln_gpu_kernel_pack_kernarg(const kiln_gpu_code_object *object, int index,
                                   const struct kiln_gpu_kernel_arg_value *values,
                                   uint32_t value_count, void *out, uint64_t out_size) {
    if (!object || !out) return -EINVAL;
    if (object->nv_co) return kiln_nv_kernel_pack_kernarg(object->nv_co, index, values, value_count, out, out_size);
    if (index < 0 || (uint32_t)index >= object->kernel_count ||
        (!values && value_count))
        return -EINVAL;
    const struct kiln_gpu_kernel_impl *k = &object->kernels[index];
    if (out_size < k->kernarg_size) return -EINVAL;
    if (value_count > k->arg_count) return -EINVAL;
    memset(out, 0, (size_t)k->kernarg_size);
    for (uint32_t i = 0; i < value_count; ++i) {
        const struct kiln_gpu_kernel_arg *arg = &k->args[i];
        const struct kiln_gpu_kernel_arg_value *v = &values[i];
        if ((uint64_t)arg->offset + arg->size > k->kernarg_size) return -EINVAL;
        unsigned char *slot = (unsigned char *)out + arg->offset;
        if (arg->kind == KILN_GPU_ARG_GLOBAL_BUFFER) {
            if (!v->buffer || arg->size < 8) return -EINVAL;
            uint64_t address = kiln_gpu_buffer_address(v->buffer);
            memcpy(slot, &address, sizeof(address));
        } else if (arg->kind == KILN_GPU_ARG_BY_VALUE) {
            if (!v->data) return -EINVAL;
            memcpy(slot, v->data, arg->size);
        }
        /* Local and hidden arguments keep their zero-filled ABI slot. */
    }
    return 0;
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

/* Non-zero when the render-node CS path cannot run this kernel and the KFD
 * AQL path must. The PM4 preamble in kiln_gpu_dispatch does not program a
 * scratch/private segment or the flat-scratch state, cannot preload kernarg,
 * and hard-codes an AMDHSA user-SGPR map of at most eight dwords. KFD's AQL
 * queue lets the CP build all of that from the kernel descriptor instead. */
static int kernel_needs_kfd(const struct kiln_gpu_kernel_impl *k) {
    if (k->private_segment_size) return 1;
    if (k->kernel_code_properties & (1u << 0)) return 1; /* private segment buffer SGPR */
    if (k->kernarg_preload) return 1;
    uint16_t props = k->kernel_code_properties;
    uint32_t count = 0;
    if (props & (1u << 1)) count += 2;   /* dispatch ptr */
    if (props & (1u << 2)) count += 2;   /* queue ptr */
    if (props & (1u << 3)) count += 2;   /* kernarg ptr */
    if (props & (1u << 4)) count += 2;   /* dispatch id */
    if (props & (1u << 5)) count += 2;   /* flat scratch init */
    if (props & (1u << 6)) count += 1;   /* private segment size */
    return !(props & (1u << 3)) || count > 8;
}

/* Lazily create the KFD AQL queue bound to this GPU's render fd and cache it
 * on the object. The first failure is sticky, so a machine without a usable
 * /dev/kfd is probed once, not on every launch. Returns -ENOTSUP when KFD is
 * genuinely unavailable (no node, open fails, or no queue can be created). */
static int gpu_kfd_queue_get(kiln_gpu *gpu, kiln_kfd_queue **out) {
    if (gpu->kfd_queue) { *out = gpu->kfd_queue; return 0; }
    if (gpu->kfd_unavailable) return gpu->kfd_unavailable;
    kiln_kfd *kfd = NULL;
    int r = kiln_kfd_open(NULL, gpu->fd, &kfd);
    if (!r) r = kiln_kfd_queue_create(kfd, 16384, &gpu->kfd_queue);
    if (r) {
        if (kfd) kiln_kfd_close(kfd);
        gpu->kfd = NULL;
        gpu->kfd_unavailable = -ENOTSUP;
        return gpu->kfd_unavailable;
    }
    gpu->kfd = kfd;
    *out = gpu->kfd_queue;
    return 0;
}

/* Allocate a slot in the persistent mapped kernarg ring (zero syscalls). */
static int gpu_kernarg_alloc(kiln_gpu *gpu, const void *src, uint64_t size,
                             uint64_t *out_va) {
    if (!gpu->kernarg_ring) {
        /* Prefer CPU-visible VRAM (HBM3E on Instinct Large-BAR GPUs) so all XCCs
         * read kernargs locally instead of fanning out over PCIe into host GTT.
         * Use MTYPE_UC so consecutive 64-byte CPU writes to adjacent slots in
         * the same 128-byte L2 cache line are never masked by stale GPU L2
         * lines during back-to-back async dispatches. */
        int r = gpu_buffer_alloc_mtype(gpu, KILN_GPU_KERNARG_RING_SIZE,
                                       KILN_GPU_HEAP_VRAM, AMDGPU_VM_MTYPE_UC,
                                       &gpu->kernarg_ring);
        if (r) {
            r = gpu_buffer_alloc_mtype(gpu, KILN_GPU_KERNARG_RING_SIZE,
                                       KILN_GPU_HEAP_GTT, AMDGPU_VM_MTYPE_UC,
                                       &gpu->kernarg_ring);
        }
        if (r) return r;
        r = kiln_gpu_buffer_map(gpu->kernarg_ring, &gpu->kernarg_map);
        if (r) {
            kiln_gpu_buffer_free(gpu->kernarg_ring);
            gpu->kernarg_ring = NULL;
            return r;
        }
        gpu->kernarg_offset = 0;
    }
    if (size > KILN_GPU_KERNARG_RING_SIZE) return -E2BIG;
    uint64_t slot_size = (size + KILN_GPU_KERNARG_ALIGN - 1) & ~(uint64_t)(KILN_GPU_KERNARG_ALIGN - 1);
    if (slot_size == 0) slot_size = KILN_GPU_KERNARG_ALIGN;
    if (slot_size > KILN_GPU_KERNARG_RING_SIZE) return -E2BIG;
    if (gpu->kernarg_offset + slot_size > KILN_GPU_KERNARG_RING_SIZE) {
        /* Drain any in-flight async kernels before wrapping the ring. */
        if (gpu->kfd_queue) {
            int wrc = kiln_kfd_queue_wait_idle(gpu->kfd_queue, kiln_kfd_default_timeout_ms());
            if (wrc) return wrc;
        }
        gpu->kernarg_offset = 0;
    }
    unsigned char *dst = (unsigned char *)gpu->kernarg_map + gpu->kernarg_offset;
    memcpy(dst, src, size);
    if (slot_size > size) memset(dst + size, 0, slot_size - size);
    /* Flush x86 write-combining (WC) buffers for CPU-visible VRAM before
     * publishing the AQL packet header or ringing the doorbell. */
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    *out_va = kiln_gpu_buffer_address(gpu->kernarg_ring) + gpu->kernarg_offset;
    gpu->kernarg_offset += slot_size;
    return 0;
}

static int gpu_graph_record(struct kiln_gpu_graph *g,
                            const struct kiln_kfd_dispatch *dispatch,
                            const struct gpu_graph_pm4_node *pm4_node,
                            int barrier,
                            const void *kernarg,
                            uint64_t kernarg_size) {
    if (!g || g->failed) return 0;
    uint64_t slot_size = (kernarg_size + KILN_GPU_KERNARG_ALIGN - 1) & ~(uint64_t)(KILN_GPU_KERNARG_ALIGN - 1);
    if (slot_size == 0) slot_size = KILN_GPU_KERNARG_ALIGN;
    if (g->count == g->capacity) {
        uint32_t new_cap = g->capacity ? g->capacity * 2u : 256u;
        struct kiln_kfd_batch_item *ni = realloc(g->items, (size_t)new_cap * sizeof(*ni));
        if (!ni) { g->failed = -ENOMEM; return -ENOMEM; }
        g->items = ni;
        struct gpu_graph_pm4_node *np = realloc(g->pm4_nodes, (size_t)new_cap * sizeof(*np));
        if (!np) { g->failed = -ENOMEM; return -ENOMEM; }
        g->pm4_nodes = np;
        g->capacity = new_cap;
    }
    if (g->ka_used + slot_size > g->ka_cap) {
        uint64_t new_cap = g->ka_cap ? g->ka_cap * 2u : 65536u;
        while (new_cap < g->ka_used + slot_size) new_cap *= 2u;
        unsigned char *nb = realloc(g->ka_host, (size_t)new_cap);
        if (!nb) { g->failed = -ENOMEM; return -ENOMEM; }
        g->ka_host = nb;
        g->ka_cap = new_cap;
    }
    uint64_t off = g->ka_used;
    memcpy(g->ka_host + off, kernarg, (size_t)kernarg_size);
    if (slot_size > kernarg_size) memset(g->ka_host + off + kernarg_size, 0, (size_t)(slot_size - kernarg_size));
    g->ka_used += slot_size;
    uint32_t idx = g->count++;
    struct kiln_kfd_batch_item *item = &g->items[idx];
    item->dispatch = *dispatch;
    item->dispatch.kernarg_address = off; /* relative offset until graph_end() */
    item->barrier = barrier;
    g->pm4_nodes[idx] = *pm4_node;
    return 0;
}

static int gpu_flush_vm(kiln_gpu *gpu) {
    if (!gpu || gpu->vm_dirty_count == 0u || gpu->vm_flushing) return 0;
    kiln_gpu_buffer *batch[64];
    uint32_t count = gpu->vm_dirty_count;
    memcpy(batch, gpu->vm_dirty, (size_t)count * sizeof(batch[0]));
    gpu->vm_dirty_count = 0u;
    gpu->vm_flushing = 1;
    struct drm_amdgpu_info_hw_ip ip;
    int r = gpu_get_cached_ip(gpu, AMDGPU_HW_IP_DMA, &ip);
    if (r == 0) {
        uint32_t nop = 0u;
        r = submit_ib(gpu, AMDGPU_HW_IP_DMA, &ip, 0u, &nop, 1u, 0u, batch, count);
    } else {
        r = gpu_get_cached_ip(gpu, AMDGPU_HW_IP_COMPUTE, &ip);
        if (r == 0) {
            uint32_t nop = PM4_TYPE3(PM4_NOP, 0x4000);
            r = submit_ib(gpu, AMDGPU_HW_IP_COMPUTE, &ip, nop, &nop, 1u, 0u, batch, count);
        }
    }
    gpu->vm_flushing = 0;
    if (r != 0) {
        for (uint32_t i = 0; i < count && gpu->vm_dirty_count < 64u; ++i) {
            int seen = 0;
            for (uint32_t j = 0; j < gpu->vm_dirty_count; ++j) {
                if (gpu->vm_dirty[j] == batch[i]) { seen = 1; break; }
            }
            if (!seen) gpu->vm_dirty[gpu->vm_dirty_count++] = batch[i];
        }
    }
    return r;
}

static int launch_kernel_kfd(kiln_gpu *gpu, const kiln_gpu_code_object *object,
                             const struct kiln_gpu_kernel *kernel,
                             const struct kiln_gpu_kernel_impl *k,
                             uint64_t kernarg_va, uint64_t kernarg_size,
                             int async, int barrier) {
    kiln_kfd_queue *queue = NULL;
    int r = gpu_kfd_queue_get(gpu, &queue);
    if (r) return r;
    if (gpu->vm_dirty_count) {
        r = gpu_flush_vm(gpu);
        if (r) return r;
    }
    uint32_t grid[3];
    for (int i = 0; i < 3; ++i) {
        uint64_t items = (uint64_t)kernel->grid_workgroups[i] * kernel->workgroup_size[i];
        if (!items || items > UINT32_MAX) return -EINVAL;
        grid[i] = (uint32_t)items;
    }
    struct kiln_kfd_dispatch dispatch = {
        .kernel_object = kiln_gpu_code_object_kernel_descriptor(object, kernel->kernel_index),
        .kernarg_address = kernarg_va,
        .grid = { grid[0], grid[1], grid[2] },
        .block = { kernel->workgroup_size[0], kernel->workgroup_size[1],
                   kernel->workgroup_size[2] },
        .private_segment_size = k->private_segment_size,
        .group_segment_size = k->group_segment_size,
    };
    if (async) {
        int arc = kiln_kfd_dispatch_async(queue, &dispatch, NULL, barrier);
        if (arc == 0 && gpu->capturing_graph) {
            uint32_t lds_blocks = (k->group_segment_size + 511u) / 512u;
            uint32_t rsrc2 = (k->compute_pgm_rsrc2 & ~(0x1ffu << 15)) |
                             ((lds_blocks & 0x1ffu) << 15);
            /* Eligible for direct GFX942 PM4_IB emission when no scratch and
             * user SGPRs are solely the 64-bit kernarg pointer (bit 3). */
            uint32_t simple_user_sgpr = ((k->kernel_code_properties & 0x7eu) == (1u << 3)) &&
                                        (k->kernarg_preload == 0u);
            struct gpu_graph_pm4_node pm4 = {
                .pc = object->buffer->va.address + k->entry_offset,
                .rsrc1 = k->compute_pgm_rsrc1,
                .rsrc2 = rsrc2,
                .rsrc3 = k->compute_pgm_rsrc3,
                .grid_wg = { kernel->grid_workgroups[0], kernel->grid_workgroups[1],
                             kernel->grid_workgroups[2] },
                .block = { kernel->workgroup_size[0], kernel->workgroup_size[1],
                           kernel->workgroup_size[2] },
                .wavefront_size = k->wavefront_size,
                .pm4_ok = (k->private_segment_size == 0u && simple_user_sgpr) ? 1u : 0u,
            };
            (void)gpu_graph_record(gpu->capturing_graph, &dispatch, &pm4, barrier,
                                   kernel->kernarg, kernarg_size);
        }
        return arc;
    }
    return kiln_kfd_dispatch(queue, &dispatch);
}

static int launch_kernel_impl(kiln_gpu *gpu, const kiln_gpu_code_object *object,
                              const struct kiln_gpu_kernel *kernel,
                              int async, int barrier) {
    if (check_gpu(gpu) || !object || object->gpu != gpu || !kernel ||
        kernel->kernel_index < 0 || (uint32_t)kernel->kernel_index >= object->kernel_count ||
        !kernel->kernarg || kernel->buffer_count > 64 ||
        (kernel->buffer_count && !kernel->buffers)) return -EINVAL;
    const struct kiln_gpu_kernel_impl *k = &object->kernels[kernel->kernel_index];
    if (!k->entry_offset || k->entry_offset % 256 || k->entry_offset >= object->buffer->size)
        return -EINVAL;
    if (k->max_flat_workgroup_size) {
        uint64_t threads = 1;
        for (int i = 0; i < 3; ++i) {
            if (!kernel->workgroup_size[i]) return -EINVAL;
            threads *= kernel->workgroup_size[i];
        }
        if (threads > k->max_flat_workgroup_size) return -EINVAL;
    }
    for (uint32_t i = 0; i < kernel->buffer_count; ++i) {
        if (!kernel->buffers[i] || kernel->buffers[i]->gpu != gpu)
            return -EINVAL;
    }

    uint64_t kernarg_size = k->kernarg_size ? k->kernarg_size : 8;
    uint64_t kernarg_address = 0;
    int r = gpu_kernarg_alloc(gpu, kernel->kernarg, kernarg_size, &kernarg_address);
    if (r) return r;

    int must_use_kfd = kernel_needs_kfd(k) || !kiln_gpu_mach_is_gfx11(object->mach);
    /* Prefer persistent KFD AQL queue (zero syscalls) whenever available. */
    kiln_kfd_queue *kfd_q = NULL;
    if (gpu_kfd_queue_get(gpu, &kfd_q) == 0) {
        r = launch_kernel_kfd(gpu, object, kernel, k, kernarg_address, kernarg_size, async, barrier);
        if (r != -EBUSY) return r;
        /* Queue full on async: drain and retry once. */
        r = kiln_kfd_queue_wait_idle(kfd_q, kiln_kfd_default_timeout_ms());
        if (r) return r;
        return launch_kernel_kfd(gpu, object, kernel, k, kernarg_address, kernarg_size, async, barrier);
    }
    if (must_use_kfd) return -ENOTSUP;

    /* Fallback: GFX11 PM4 compute CS path (always synchronous). */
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

    kiln_gpu_buffer *buffers[66];
    uint32_t nbuf = 0;
    for (uint32_t i = 0; i < kernel->buffer_count; ++i)
        buffers[nbuf++] = kernel->buffers[i];
    buffers[nbuf++] = gpu->kernarg_ring;
    struct kiln_gpu_dispatch dispatch = {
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
    return kiln_gpu_dispatch(gpu, &dispatch);
}

int kiln_gpu_launch_kernel(kiln_gpu *gpu, const kiln_gpu_code_object *object,
                             const struct kiln_gpu_kernel *kernel) {
    if (!gpu || !object || !kernel) return -EINVAL;
    if (gpu->nv) {
        if (!object->nv_co) return -EINVAL;
        return kiln_nv_launch_kernel(gpu->nv, object->nv_co, kernel);
    }
    return launch_kernel_impl(gpu, object, kernel, 0, 0);
}

int kiln_gpu_launch_kernel_async(kiln_gpu *gpu, const kiln_gpu_code_object *object,
                                   const struct kiln_gpu_kernel *kernel, int barrier) {
    if (!gpu || !object || !kernel) return -EINVAL;
    if (gpu->nv) {
        if (!object->nv_co) return -EINVAL;
        return kiln_nv_launch_kernel_async(gpu->nv, object->nv_co, kernel, barrier);
    }
    return launch_kernel_impl(gpu, object, kernel, 1, barrier);
}

int kiln_gpu_flush(kiln_gpu *gpu) {
    if (check_gpu(gpu)) return -EINVAL;
    if (gpu->nv) return kiln_nv_flush(gpu->nv);
    if (!gpu->kfd_queue) return 0;
    return kiln_kfd_queue_flush(gpu->kfd_queue);
}

int kiln_gpu_wait_idle(kiln_gpu *gpu, uint32_t timeout_ms) {
    if (check_gpu(gpu)) return -EINVAL;
    if (gpu->nv) return kiln_nv_wait_idle(gpu->nv, timeout_ms);
    if (!gpu->kfd_queue) return 0;
    int r = kiln_kfd_queue_wait_idle(gpu->kfd_queue, timeout_ms);
    if (r == 0) gpu->kernarg_offset = 0;
    return r;
}

int kiln_gpu_graph_begin(kiln_gpu *gpu, kiln_gpu_graph **out) {
    if (check_gpu(gpu) || !out) return -EINVAL;
    *out = NULL;
    if (gpu->nv) {
        kiln_nv_graph *nvg = NULL;
        int rc = kiln_nv_graph_begin(gpu->nv, &nvg);
        if (rc) return rc;
        kiln_gpu_graph *g = calloc(1, sizeof(*g));
        if (!g) { kiln_nv_graph_destroy(nvg); return -ENOMEM; }
        g->gpu = gpu;
        g->nv_graph = nvg;
        *out = g;
        return 0;
    }
    if (gpu->capturing_graph) return -EBUSY;
    kiln_kfd_queue *kfd_q = NULL;
    int r = gpu_kfd_queue_get(gpu, &kfd_q);
    if (r) return r;
    kiln_gpu_graph *g = calloc(1, sizeof(*g));
    if (!g) return -ENOMEM;
    g->gpu = gpu;
    gpu->capturing_graph = g;
    *out = g;
    return 0;
}

/* Lazily allocate a 4 KiB buffer holding the GFX942 cross-XCC rendezvous +
 * L1/L2/K$ barrier counter (offset 0) and 15-instruction kernel (offset 256).
 * Every XCC executes the PM4 IB independently, so CS_PARTIAL_FLUSH + ACQUIRE_MEM
 * only synchronizes one XCC; dispatching 1 wave per XCC through this barrier
 * flushes each XCC's L2, waits until all num_xcc XCCs arrive, then invalidates
 * each XCC's L1/L2/K$ before letting any XCC launch the next kernel. */
static int gpu_ensure_xcc_barrier_bo(kiln_gpu *gpu, uint32_t num_xcc) {
    if (gpu->xcc_barrier_bo && gpu->xcc_barrier_xccs == num_xcc) return 0;
    if (num_xcc < 2u || num_xcc > 64u || (num_xcc & (num_xcc - 1u)) != 0u) return -ENOTSUP;
    if (gpu->xcc_barrier_bo) {
        kiln_gpu_buffer_free(gpu->xcc_barrier_bo);
        gpu->xcc_barrier_bo = NULL;
    }
    kiln_gpu_buffer *bo = NULL;
    int r = gpu_buffer_alloc_mtype(gpu, 4096u, KILN_GPU_HEAP_VRAM, AMDGPU_VM_MTYPE_UC, &bo);
    if (r) r = gpu_buffer_alloc_mtype(gpu, 4096u, KILN_GPU_HEAP_GTT, AMDGPU_VM_MTYPE_UC, &bo);
    if (r) r = gpu_buffer_alloc_mtype(gpu, 4096u, KILN_GPU_HEAP_VRAM, AMDGPU_VM_MTYPE_DEFAULT, &bo);
    if (r) return r;
    void *map = NULL;
    r = kiln_gpu_buffer_map(bo, &map);
    if (r) {
        kiln_gpu_buffer_free(bo);
        return r;
    }
    memset(map, 0, 4096u);
    const uint32_t mask = ~(num_xcc - 1u);
    const uint32_t code[] = {
        0xE0A0C000u, 0x00000000u, /* buffer_wbl2 sc0 sc1 */
        0xBF8C0F70u,              /* s_waitcnt vmcnt(0) */
        0x7E000280u,              /* v_mov_b32_e32 v0, 0 */
        0x7E020281u,              /* v_mov_b32_e32 v1, 1 */
        0xDF098000u, 0x03000100u, /* global_atomic_add v3, v0, v1, s[0:1] sc0 sc1 */
        0xBF8C0F70u,              /* s_waitcnt vmcnt(0) */
        0x260206FFu, mask,        /* v_and_b32_e32 v1, ~(num_xcc-1), v3 */
        0x680202FFu, num_xcc,     /* v_add_u32_e32 v1, num_xcc, v1 */
        0xDE518000u, 0x02000000u, /* .Lspin: global_load_dword v2, v0, s[0:1] sc0 sc1 */
        0xBF8C0F70u,              /* s_waitcnt vmcnt(0) */
        0x6A040302u,              /* v_sub_u32_e32 v2, v2, v1 */
        0x7D880480u,              /* v_cmp_gt_i32_e32 vcc, 0, v2 */
        0xBF87FFFAu,              /* s_cbranch_vccnz .Lspin (-6 dwords) */
        0xE0A4C000u, 0x00000000u, /* buffer_inv sc0 sc1 */
        0xC0800000u, 0x00000000u, /* s_dcache_inv */
        0xBF8C0070u,              /* s_waitcnt vmcnt(0) lgkmcnt(0) */
        0xBF810000u,              /* s_endpgm */
    };
    memcpy((unsigned char *)map + 256u, code, sizeof(code));
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    gpu->xcc_barrier_bo = bo;
    gpu->xcc_barrier_xccs = num_xcc;
    return 0;
}

static uint32_t emit_gfx942_xcc_barrier(uint32_t *tmp, uint32_t n,
                                        uint64_t barrier_va, uint32_t num_xcc) {
    uint64_t code_va = barrier_va + 256u;
    tmp[n++] = PM4_TYPE3(PM4_EVENT_WRITE, 1);
    tmp[n++] = GFX9_EVENT_CS_PARTIAL_FLUSH;
    tmp[n++] = PM4_TYPE3(PM4_SET_SH_REG, 3);
    tmp[n++] = GFX9_SH_COMPUTE_PGM_LO;
    tmp[n++] = (uint32_t)(code_va >> 8);
    tmp[n++] = (uint32_t)(code_va >> 40);
    tmp[n++] = PM4_TYPE3(PM4_SET_SH_REG, 3);
    tmp[n++] = GFX9_SH_COMPUTE_PGM_RSRC1;
    tmp[n++] = (1u << 6); /* 8 VGPRs, 16 SGPRs (s[0:1] + reserved FLAT_SCRATCH/XNACK/VCC) */
    tmp[n++] = (2u << 1); /* user_sgpr = 2 (s[0:1] = barrier_va) */
    tmp[n++] = PM4_TYPE3(PM4_SET_SH_REG, 2);
    tmp[n++] = GFX9_SH_COMPUTE_PGM_RSRC3;
    tmp[n++] = 0u;
    tmp[n++] = PM4_TYPE3(PM4_SET_SH_REG, 3);
    tmp[n++] = GFX9_SH_COMPUTE_USER_DATA_0;
    tmp[n++] = (uint32_t)barrier_va;
    tmp[n++] = (uint32_t)(barrier_va >> 32);
    tmp[n++] = PM4_TYPE3(PM4_SET_SH_REG, 7);
    tmp[n++] = GFX9_SH_COMPUTE_START_X;
    tmp[n++] = 0u; tmp[n++] = 0u; tmp[n++] = 0u;
    tmp[n++] = 1u; tmp[n++] = 1u; tmp[n++] = 1u;
    tmp[n++] = PM4_TYPE3(PM4_DISPATCH_DIRECT, 4);
    tmp[n++] = num_xcc;
    tmp[n++] = 1u;
    tmp[n++] = 1u;
    tmp[n++] = 0x00000005u; /* COMPUTE_SHADER_EN | FORCE_START_AT_000 */
    tmp[n++] = PM4_TYPE3(PM4_EVENT_WRITE, 1);
    tmp[n++] = GFX9_EVENT_CS_PARTIAL_FLUSH;
    /* Invalidate non-volatile vector L1, scalar K$, and L2 across ALL CUs of
     * each XCC (not just the single CU that executed the barrier wave). */
    tmp[n++] = GFX942_PM4_ACQUIRE_MEM_HDR;
    tmp[n++] = GFX942_COHER_CNTL_FULL_SYNC;
    tmp[n++] = 0xFFFFFFFFu;
    tmp[n++] = 0x00FFFFFFu;
    tmp[n++] = 0u;
    tmp[n++] = 0u;
    tmp[n++] = 10u;
    return n;
}

/* Compile a captured GFX942, GFX11, or GFX12 graph into a single state-deduplicated
 * PM4 indirect buffer so replay executes in ONE 64-byte AQL VENDOR_SPECIFIC
 * PM4_IB packet. Non-fatal: leaves graph->ib_bo == NULL on unsupported
 * hardware or OOM so kiln_gpu_graph_replay() falls back to AQL batches. */
static void gpu_graph_compile_pm4_ib(kiln_gpu *gpu, kiln_gpu_graph *graph) {
    const char *disable = getenv("KILN_GRAPH_NO_PM4_IB");
    if (disable && disable[0] == '1') return;

    struct drm_amdgpu_info_hw_ip comp_ip = {0};
    if (gpu_get_cached_ip(gpu, AMDGPU_HW_IP_COMPUTE, &comp_ip) != 0) return;
    int is_gfx942 = (comp_ip.hw_ip_version_major == 9u && comp_ip.hw_ip_version_minor == 4u);
    int is_gfx11  = (comp_ip.hw_ip_version_major == 11u || comp_ip.hw_ip_version_major == 12u);
    if (!is_gfx942 && !is_gfx11) return;

    for (uint32_t i = 0; i < graph->count; ++i) {
        if (!graph->pm4_nodes[i].pm4_ok) return;
    }

    uint32_t num_xcc = (is_gfx942 && gpu->kfd) ? kiln_kfd_num_xcc(gpu->kfd) : 1u;
    if (num_xcc == 0u) num_xcc = 1u;
    /* On multi-XCC GFX942 (e.g. 8-XCC SPX MI300X/MI325X), native KFD AQL batch
     * replay uses hardware MEC cross-XCC barriers + hardware workgroup chunking
     * and is substantially faster than emulating cross-XCC barriers + full-CU
     * ACQUIRE_MEM invalidation inside a PM4 IB. Enable PM4 IB by default on
     * single-XCC GFX942 (e.g. CPX) and allow explicit opt-in on multi-XCC. */
    if (is_gfx942 && num_xcc > 1u) {
        const char *enable_gfx942_ib = getenv("KILN_GRAPH_PM4_IB_GFX942");
        if (!(enable_gfx942_ib && enable_gfx942_ib[0] == '1')) return;
    }
    uint64_t xcc_barrier_va = 0;
    if (is_gfx942 && num_xcc > 1u) {
        if (gpu_ensure_xcc_barrier_bo(gpu, num_xcc) != 0) return;
        xcc_barrier_va = kiln_gpu_buffer_address(gpu->xcc_barrier_bo);
    }

    /* Upper bound: at most 96 dwords per dispatch (44 dispatch + 48 XCC barrier)
     * plus 128 prologue/epilogue dwords. */
    uint64_t max_dw = (uint64_t)graph->count * 104u + 128u;
    if (max_dw > 0xFFFFFu) return;
    uint32_t *tmp = malloc((size_t)max_dw * sizeof(uint32_t));
    if (!tmp) return;

    uint32_t n = 0;
    uint64_t last_pc = 0;
    uint64_t last_ka = 0;
    uint32_t last_r1 = 0, last_r2 = 0, last_r3 = 0;
    uint32_t last_blk[3] = {0, 0, 0};
    int have_state = 0;

    /* Initial full cache invalidate before dispatch 0 so any CPU writes made
     * between graph replays are visible to all CUs/XCCs. */
    if (is_gfx11) {
        tmp[n++] = GFX11_PM4_ACQUIRE_MEM_HDR;
        tmp[n++] = 0u;
        tmp[n++] = 0xFFFFFFFFu;
        tmp[n++] = 0x00FFFFFFu;
        tmp[n++] = 0u;
        tmp[n++] = 0u;
        tmp[n++] = 10u;
        tmp[n++] = GFX11_GCR_CNTL_FULL_SYNC;
    } else {
        if (num_xcc > 1u) {
            /* Guarantee 1-workgroup-per-XCC round-robin chunking so the
             * (num_xcc, 1, 1) XCC barrier schedules exactly one wave per XCC. */
            tmp[n++] = PM4_TYPE3(PM4_SET_SH_REG, 2);
            tmp[n++] = GFX9_SH_COMPUTE_TG_CHUNK_SIZE;
            tmp[n++] = 1u;
        }
        tmp[n++] = GFX942_PM4_ACQUIRE_MEM_HDR;
        tmp[n++] = GFX942_COHER_CNTL_FULL_SYNC;
        tmp[n++] = 0xFFFFFFFFu;
        tmp[n++] = 0x00FFFFFFu;
        tmp[n++] = 0u;
        tmp[n++] = 0u;
        tmp[n++] = 10u;
    }

    for (uint32_t i = 0; i < graph->count; ++i) {
        const struct gpu_graph_pm4_node *nd = &graph->pm4_nodes[i];
        uint64_t ka = graph->items[i].dispatch.kernarg_address;
        int barrier = graph->items[i].barrier;

        if (i > 0 && barrier != 0) {
            if (is_gfx942 && num_xcc > 1u) {
                n = emit_gfx942_xcc_barrier(tmp, n, xcc_barrier_va, num_xcc);
                have_state = 0;
            } else {
                tmp[n++] = PM4_TYPE3(PM4_EVENT_WRITE, 1);
                tmp[n++] = GFX9_EVENT_CS_PARTIAL_FLUSH;
                /* barrier == 1 or 2: cache invalidate (on GFX11, GL0/GL1 only so
                 * unified GL2 + MALL stay hot; on single-XCC GFX942, full L1/L2);
                 * barrier == 3: shader-coherent kernels need CS_PARTIAL_FLUSH only. */
                if (barrier == 1 || barrier == 2) {
                    if (is_gfx11) {
                        tmp[n++] = GFX11_PM4_ACQUIRE_MEM_HDR;
                        tmp[n++] = 0u;
                        tmp[n++] = 0xFFFFFFFFu;
                        tmp[n++] = 0x00FFFFFFu;
                        tmp[n++] = 0u;
                        tmp[n++] = 0u;
                        tmp[n++] = 10u;
                        tmp[n++] = GFX11_GCR_CNTL_L1_INV;
                    } else {
                        tmp[n++] = GFX942_PM4_ACQUIRE_MEM_HDR;
                        tmp[n++] = GFX942_COHER_CNTL_FULL_SYNC;
                        tmp[n++] = 0xFFFFFFFFu;
                        tmp[n++] = 0x00FFFFFFu;
                        tmp[n++] = 0u;
                        tmp[n++] = 0u;
                        tmp[n++] = 10u;
                    }
                }
            }
        }

        if (!have_state || nd->block[0] != last_blk[0] ||
            nd->block[1] != last_blk[1] || nd->block[2] != last_blk[2]) {
            tmp[n++] = PM4_TYPE3(PM4_SET_SH_REG, 7);
            tmp[n++] = GFX9_SH_COMPUTE_START_X;
            tmp[n++] = 0u; tmp[n++] = 0u; tmp[n++] = 0u;
            tmp[n++] = nd->block[0];
            tmp[n++] = nd->block[1];
            tmp[n++] = nd->block[2];
            last_blk[0] = nd->block[0];
            last_blk[1] = nd->block[1];
            last_blk[2] = nd->block[2];
        }
        if (!have_state || nd->pc != last_pc) {
            tmp[n++] = PM4_TYPE3(PM4_SET_SH_REG, 3);
            tmp[n++] = GFX9_SH_COMPUTE_PGM_LO;
            tmp[n++] = (uint32_t)(nd->pc >> 8);
            tmp[n++] = (uint32_t)(nd->pc >> 40);
            last_pc = nd->pc;
        }
        if (!have_state || nd->rsrc1 != last_r1 || nd->rsrc2 != last_r2) {
            tmp[n++] = PM4_TYPE3(PM4_SET_SH_REG, 3);
            tmp[n++] = GFX9_SH_COMPUTE_PGM_RSRC1;
            tmp[n++] = nd->rsrc1;
            tmp[n++] = nd->rsrc2;
            last_r1 = nd->rsrc1;
            last_r2 = nd->rsrc2;
        }
        if (!have_state) {
            if (is_gfx11) {
                tmp[n++] = PM4_TYPE3(PM4_SET_SH_REG, 7);
                tmp[n++] = PM4_SH_REG(GFX11_COMPUTE_RESOURCE_LIMITS);
                tmp[n++] = 0u;
                tmp[n++] = UINT32_MAX;
                tmp[n++] = UINT32_MAX;
                tmp[n++] = 0u;
                tmp[n++] = UINT32_MAX;
                tmp[n++] = UINT32_MAX;
            } else {
                tmp[n++] = PM4_TYPE3(PM4_SET_SH_REG, 2);
                tmp[n++] = GFX9_SH_COMPUTE_RESOURCE_LIM;
                tmp[n++] = 0u;
            }
        }
        if (!have_state || nd->rsrc3 != last_r3) {
            tmp[n++] = PM4_TYPE3(PM4_SET_SH_REG, 2);
            tmp[n++] = is_gfx11 ? GFX11_SH_COMPUTE_PGM_RSRC3 : GFX9_SH_COMPUTE_PGM_RSRC3;
            tmp[n++] = nd->rsrc3;
            last_r3 = nd->rsrc3;
        }
        if (!have_state || ka != last_ka) {
            tmp[n++] = PM4_TYPE3(PM4_SET_SH_REG, 3);
            tmp[n++] = GFX9_SH_COMPUTE_USER_DATA_0;
            tmp[n++] = (uint32_t)ka;
            tmp[n++] = (uint32_t)(ka >> 32);
            last_ka = ka;
        }
        have_state = 1;

        uint32_t initiator = is_gfx11
            ? (GFX11_DISPATCH_COMPUTE_SHADER_EN | GFX11_DISPATCH_FORCE_START_AT_000 |
               GFX11_DISPATCH_ORDER_MODE |
               (nd->wavefront_size != 64u ? GFX11_DISPATCH_CS_W32_EN : 0u))
            : GFX942_DISPATCH_INITIATOR;
        tmp[n++] = PM4_TYPE3(PM4_DISPATCH_DIRECT, 4);
        tmp[n++] = nd->grid_wg[0];
        tmp[n++] = nd->grid_wg[1];
        tmp[n++] = nd->grid_wg[2];
        tmp[n++] = initiator;
    }

    /* Final drain + cache writeback so host reads after wait_idle see all GPU stores. */
    if (is_gfx942 && num_xcc > 1u) {
        n = emit_gfx942_xcc_barrier(tmp, n, xcc_barrier_va, num_xcc);
    } else {
        tmp[n++] = PM4_TYPE3(PM4_EVENT_WRITE, 1);
        tmp[n++] = GFX9_EVENT_CS_PARTIAL_FLUSH;
        if (is_gfx11) {
            tmp[n++] = GFX11_PM4_ACQUIRE_MEM_HDR;
            tmp[n++] = 0u;
            tmp[n++] = 0xFFFFFFFFu;
            tmp[n++] = 0x00FFFFFFu;
            tmp[n++] = 0u;
            tmp[n++] = 0u;
            tmp[n++] = 10u;
            tmp[n++] = GFX11_GCR_CNTL_FULL_SYNC;
        } else {
            tmp[n++] = GFX942_PM4_ACQUIRE_MEM_HDR;
            tmp[n++] = GFX942_COHER_CNTL_FULL_SYNC;
            tmp[n++] = 0xFFFFFFFFu;
            tmp[n++] = 0x00FFFFFFu;
            tmp[n++] = 0u;
            tmp[n++] = 0u;
            tmp[n++] = 10u;
        }
    }

    if (n == 0 || n > 0xFFFFFu) {
        free(tmp);
        return;
    }

    uint64_t ib_bytes = ((uint64_t)n * sizeof(uint32_t) + 4095u) & ~4095ull;
    kiln_gpu_buffer *ib_bo = NULL;
    int r = gpu_buffer_alloc_mtype(gpu, ib_bytes, KILN_GPU_HEAP_VRAM, AMDGPU_VM_MTYPE_DEFAULT, &ib_bo);
    if (r) {
        r = gpu_buffer_alloc_mtype(gpu, ib_bytes, KILN_GPU_HEAP_GTT, AMDGPU_VM_MTYPE_DEFAULT, &ib_bo);
    }
    if (r == 0) {
        void *ib_map = NULL;
        if (kiln_gpu_buffer_map(ib_bo, &ib_map) == 0) {
            memcpy(ib_map, tmp, (size_t)n * sizeof(uint32_t));
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            graph->ib_bo = ib_bo;
            graph->ib_dwords = n;
        } else {
            kiln_gpu_buffer_free(ib_bo);
        }
    }
    free(tmp);
}

int kiln_gpu_graph_end(kiln_gpu *gpu, kiln_gpu_graph *graph) {
    if (check_gpu(gpu) || !graph || graph->gpu != gpu) return -EINVAL;
    if (gpu->nv) {
        if (!graph->nv_graph) return -EINVAL;
        int rc = kiln_nv_graph_end(gpu->nv, graph->nv_graph);
        if (rc == 0) {
            graph->count = kiln_nv_graph_count(graph->nv_graph);
            graph->finalized = 1;
        }
        return rc;
    }
    if (gpu->capturing_graph != graph) return -EINVAL;
    gpu->capturing_graph = NULL;
    if (graph->failed) return graph->failed;
    if (graph->count == 0) {
        free(graph->ka_host);
        graph->ka_host = NULL;
        free(graph->pm4_nodes);
        graph->pm4_nodes = NULL;
        graph->finalized = 1;
        return 0;
    }
    uint64_t bo_size = graph->ka_used ? graph->ka_used : 4096u;
    int r = gpu_buffer_alloc_mtype(gpu, bo_size, KILN_GPU_HEAP_VRAM, AMDGPU_VM_MTYPE_DEFAULT, &graph->ka_bo);
    if (r) {
        r = gpu_buffer_alloc_mtype(gpu, bo_size, KILN_GPU_HEAP_GTT, AMDGPU_VM_MTYPE_DEFAULT, &graph->ka_bo);
    }
    if (r) return r;
    void *map = NULL;
    r = kiln_gpu_buffer_map(graph->ka_bo, &map);
    if (r) {
        kiln_gpu_buffer_free(graph->ka_bo);
        graph->ka_bo = NULL;
        return r;
    }
    /* Relocate every captured dispatch's kernarg_address from a relative offset
     * into this graph's private persistent graph->ka_bo (isolated from the
     * per-GPU kernarg_ring) before compiling the PM4 IB. */
    memcpy(map, graph->ka_host, (size_t)graph->ka_used);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    uint64_t base_va = kiln_gpu_buffer_address(graph->ka_bo);
    for (uint32_t i = 0; i < graph->count; ++i) {
        graph->items[i].dispatch.kernarg_address += base_va;
    }
    free(graph->ka_host);
    graph->ka_host = NULL;
    graph->ka_cap = 0;
    gpu_graph_compile_pm4_ib(gpu, graph);
    free(graph->pm4_nodes);
    graph->pm4_nodes = NULL;
    graph->finalized = 1;
    return 0;
}

int kiln_gpu_graph_replay(kiln_gpu *gpu, const kiln_gpu_graph *graph) {
    if (check_gpu(gpu) || !graph || graph->gpu != gpu || !graph->finalized) return -EINVAL;
    if (gpu->nv) return kiln_nv_graph_replay(gpu->nv, graph->nv_graph);
    if (graph->count == 0) return 0;
    kiln_kfd_queue *kfd_q = NULL;
    int r = gpu_kfd_queue_get(gpu, &kfd_q);
    if (r) return r;
    if (gpu->vm_dirty_count) {
        r = gpu_flush_vm(gpu);
        if (r) return r;
    }
    if (graph->ib_bo && graph->ib_dwords) {
        return kiln_kfd_submit_pm4_ib(kfd_q, kiln_gpu_buffer_address(graph->ib_bo),
                                        graph->ib_dwords);
    }
    return kiln_kfd_dispatch_batch(kfd_q, graph->items, graph->count);
}

uint32_t kiln_gpu_graph_count(const kiln_gpu_graph *graph) {
    if (!graph) return 0u;
    if (graph->nv_graph) return kiln_nv_graph_count(graph->nv_graph);
    return graph->count;
}

void kiln_gpu_graph_destroy(kiln_gpu_graph *graph) {
    if (!graph) return;
    if (graph->nv_graph) {
        kiln_nv_graph_destroy(graph->nv_graph);
        free(graph);
        return;
    }
    if (graph->gpu && graph->gpu->capturing_graph == graph) {
        graph->gpu->capturing_graph = NULL;
    }
    if (graph->ib_bo) kiln_gpu_buffer_free(graph->ib_bo);
    if (graph->ka_bo) kiln_gpu_buffer_free(graph->ka_bo);
    free(graph->ka_host);
    free(graph->pm4_nodes);
    free(graph->items);
    free(graph);
}

int kiln_gpu_dispatch(kiln_gpu *gpu, const struct kiln_gpu_dispatch *d) {
    if (check_gpu(gpu) || !d) return -EINVAL;
    if (gpu->nv) return -ENOTSUP;
    if (!d->code || d->code->gpu != gpu || d->code_offset % 256 ||
        d->code_offset >= d->code->size || !d->vgpr_count || d->vgpr_count > 256 ||
        d->lds_bytes > 65536 || d->user_data_count > 16 ||
        (d->user_data_count && !d->user_data) || d->buffer_count > 65 ||
        (d->buffer_count && !d->buffers)) return -EINVAL;
    uint64_t threads = 1;
    for (int i = 0; i < 3; ++i) {
        if (!d->workgroup_size[i] || !d->grid_workgroups[i]) return -EINVAL;
        threads *= d->workgroup_size[i];
    }
    if (threads > 1024) return -EINVAL;
    struct drm_amdgpu_info_hw_ip ip = {0};
    int r = gpu_get_cached_ip(gpu, AMDGPU_HW_IP_COMPUTE, &ip);
    if (r) return r;
    if (ip.hw_ip_version_major != 11 || !(ip.available_rings & 1)) return -ENOTSUP;

    uint64_t pc = d->code->va.address + d->code_offset;
    uint32_t vgpr_granule = (d->wavefront_size == 64) ? 4u : 8u;
    uint32_t vgpr_blocks = (d->vgpr_count + vgpr_granule - 1u) / vgpr_granule - 1u;
    if (vgpr_blocks > 0x3fu) return -EINVAL;
    uint32_t rsrc1 = vgpr_blocks | GFX11_PGM_RSRC1_FLOAT_DENORMS | GFX11_PGM_RSRC1_MEM_ORDERED;
    uint32_t rsrc2 = d->compute_pgm_rsrc2;
    rsrc2 &= ~(0x1ffu << 15);
    rsrc2 |= GFX11_PGM_RSRC2_LDS_SIZE((d->lds_bytes + GFX11_LDS_GRANULE - 1) / GFX11_LDS_GRANULE);
    uint32_t rsrc3 = d->compute_pgm_rsrc3;

    uint32_t words[64];
    uint32_t n = emit_compute_preamble(words, pc, rsrc1, rsrc2, rsrc3, d->workgroup_size,
                                       d->grid_workgroups, d->user_data, d->user_data_count,
                                       d->wavefront_size);

    kiln_gpu_buffer *resources[66];
    uint32_t count = 0;
    resources[count++] = (kiln_gpu_buffer *)d->code;
    for (uint32_t i = 0; i < d->buffer_count; ++i) {
        if (!d->buffers[i] || d->buffers[i]->gpu != gpu) return -EINVAL;
        if (d->buffers[i] != d->code) resources[count++] = d->buffers[i];
    }
    return submit_ib(gpu, AMDGPU_HW_IP_COMPUTE, &ip, PM4_TYPE3(PM4_NOP, 0x4000), words, n,
                     AMDGPU_IB_FLAG_EMIT_MEM_SYNC, resources, count);
}

int kiln_gpu_enable_peer_access(kiln_gpu *gpu_a, kiln_gpu *gpu_b) {
    if (!gpu_a || !gpu_b) return -EINVAL;
    if (gpu_a->nv && gpu_b->nv) return kiln_nv_enable_peer_access(gpu_a->nv, gpu_b->nv);
    return -ENOTSUP;
}

int kiln_gpu_buffer_map_peer(kiln_gpu_buffer *buffer, kiln_gpu *peer) {
    if (!buffer || !peer) return -EINVAL;
    if (buffer->nv_buf && peer->nv) return kiln_nv_buffer_map_peer(buffer->nv_buf, peer->nv);
    return -ENOTSUP;
}

int kiln_gpu_copy_va_async(kiln_gpu *gpu, uint64_t dst_va, uint64_t src_va, uint64_t bytes) {
    if (!gpu) return -EINVAL;
    if (gpu->nv) return kiln_nv_copy_async(gpu->nv, dst_va, src_va, bytes);
    return -ENOTSUP;
}
