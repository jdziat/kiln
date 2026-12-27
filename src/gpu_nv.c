/* SPDX-License-Identifier: MIT */
/* Direct NVIDIA Open GPU Kernel Modules (NVRM + UVM) backend for libkiln_gpu.
 *
 * Targets NVIDIA DGX Spark (GB10, sm_121, 128 GB unified LPDDR5X on aarch64)
 * and Ampere/Ada/Hopper/Blackwell Linux GPUs with ZERO libcuda.so dependency.
 * Uses direct /dev/nvidiactl, /dev/nvidia*, /dev/nvidia-uvm ioctls, GPFIFO
 * command rings, Blackwell QMDv5 hardware-chained graphs, Copy Engine DMA,
 * and BAR0 usermode doorbells. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <kiln/nv.h>
#include <kiln/uapi/amdgpu_drm.h>

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

#define NV_GPFIFO_ENTRIES       8192u      /* 64 KiB GPFIFO ring per channel */
#define NV_GPFIFO_RING_BYTES    (NV_GPFIFO_ENTRIES * 8u)
#define NV_USERD_BYTES          4096u
#define NV_CHANNEL_STRIDE       0x20000u   /* 128 KiB per channel (ring + UserD) */
#define NV_SCRATCH_RING_BYTES   (4u << 20) /* 4 MiB persistent QMD + cbuf0 + cmdbuf ring */
#define NV_SCRATCH_RING_SEGS    4u         /* 4x 1 MiB tracked ring generations */
#define NV_SCRATCH_SEG_BYTES    (NV_SCRATCH_RING_BYTES / NV_SCRATCH_RING_SEGS)
#define NV_QMD_SLOT_STRIDE      512u       /* 256B aligned, fits 384B QMDv5 */
#define NV_DEFAULT_WAIT_MS      30000u

static uint64_t monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static inline void cpu_write_barrier(void) {
#if defined(__aarch64__)
    __asm__ __volatile__("dsb st" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("sfence" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static inline void cpu_spin_pause(void) {
#if defined(__aarch64__)
    __asm__ __volatile__("yield");
#elif defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("pause");
#endif
}

static uint64_t align_up_u64(uint64_t v, uint64_t a) {
    return (v + a - 1ULL) & ~(a - 1ULL);
}

static int nv_ioctl_iowr(int fd, uint32_t nr, void *arg, size_t size) {
    unsigned long req = (3UL << 30) | (((unsigned long)size & 0x1FFFUL) << 16) |
                        ((unsigned long)KILN_NV_IOCTL_MAGIC << 8) | (nr & 0xFFUL);
    int rc;
    do { rc = ioctl(fd, req, arg); } while (rc < 0 && (errno == EINTR || errno == EAGAIN));
    return rc < 0 ? -errno : 0;
}

static int uvm_ioctl(int fd, uint32_t cmd, void *arg) {
    int rc;
    do { rc = ioctl(fd, (unsigned long)cmd, arg); } while (rc < 0 && (errno == EINTR || errno == EAGAIN));
    return rc < 0 ? -errno : 0;
}

/* ---- Process-wide shared NVRM/UVM state -------------------------------- */

struct nv_peer_device {
    int                 valid;
    uint32_t            device_instance;
    uint32_t            minor_number;
    int                 fd_dev;
    uint32_t            hDevice;
    uint32_t            hSubdevice;
    struct kiln_nv_uuid uuid;
};

struct nv_global_state {
    pthread_mutex_t mu;
    int initialized;
    pid_t init_pid;
    int fd_ctl;
    int fd_uvm;
    int fd_uvm_mm;
    uint32_t root;
    char driver_version[64];
    uint32_t driver_major;
    struct kiln_nv_ioctl_card_info cards[KILN_NV_MAX_CARDS];
    uint32_t card_count;
    struct nv_peer_device peers[KILN_NV_MAX_DEVICES];
    uint64_t low_va_cursor;
    uint64_t high_va_cursor;
    uint32_t host_obj_enum;
};

static struct nv_global_state g_nv = {
    .mu = PTHREAD_MUTEX_INITIALIZER,
    .initialized = 0,
    .init_pid = 0,
    .fd_ctl = -1,
    .fd_uvm = -1,
    .fd_uvm_mm = -1,
    .low_va_cursor = 0x1000000000ULL,
    .high_va_cursor = 0x2000000000ULL,
    .host_obj_enum = 0x1000u
};

static pthread_once_t g_nv_atfork_once = PTHREAD_ONCE_INIT;

static void nv_atfork_prepare(void) {
    pthread_mutex_lock(&g_nv.mu);
}

static void nv_atfork_parent(void) {
    pthread_mutex_unlock(&g_nv.mu);
}

static void nv_atfork_child(void) {
    pthread_mutex_unlock(&g_nv.mu);
}

static void nv_register_atfork(void) {
    (void)pthread_atfork(nv_atfork_prepare, nv_atfork_parent, nv_atfork_child);
}

static int nv_debug_enabled(void) {
    static int cached = -1;
    if (cached < 0) {
        const char *e = getenv("KILN_NV_DEBUG");
        cached = (e && e[0] != '\0' && e[0] != '0') ? 1 : 0;
    }
    return cached;
}

static int rm_alloc(uint32_t parent, uint32_t hclass, void *params, uint32_t params_sz,
                    uint32_t root_override, uint32_t *out_handle) {
    struct kiln_nvos21_params p;
    memset(&p, 0, sizeof(p));
    p.hRoot = root_override ? root_override : g_nv.root;
    p.hObjectParent = parent;
    p.hClass = hclass;
    p.pAllocParms = (uint64_t)(uintptr_t)params;
    p.paramsSize = params_sz;
    int rc = nv_ioctl_iowr(g_nv.fd_ctl, KILN_NV_ESC_RM_ALLOC, &p, sizeof(p));
    if (rc) {
        if (nv_debug_enabled())
            fprintf(stderr, "[kiln-nv] rm_alloc(parent=0x%x, class=0x%x, sz=%u) ioctl rc=%d\n",
                    parent, hclass, params_sz, rc);
        return rc;
    }
    if (p.status != KILN_NV_OK && nv_debug_enabled()) {
        fprintf(stderr, "[kiln-nv] rm_alloc(parent=0x%x, class=0x%x, sz=%u) nv_status=0x%x\n",
                parent, hclass, params_sz, p.status);
    }
    if (p.status == KILN_NV_ERR_NO_MEMORY) return -ENOMEM;
    if (p.status != KILN_NV_OK) return -EIO;
    if (out_handle) *out_handle = p.hObjectNew;
    return 0;
}

static int rm_control(uint32_t obj, uint32_t cmd, void *params, uint32_t params_sz) {
    struct kiln_nvos54_params p;
    memset(&p, 0, sizeof(p));
    p.hClient = g_nv.root;
    p.hObject = obj;
    p.cmd = cmd;
    p.params = (uint64_t)(uintptr_t)params;
    p.paramsSize = params_sz;
    int rc = nv_ioctl_iowr(g_nv.fd_ctl, KILN_NV_ESC_RM_CONTROL, &p, sizeof(p));
    if (rc) {
        if (nv_debug_enabled())
            fprintf(stderr, "[kiln-nv] rm_control(obj=0x%x, cmd=0x%x, sz=%u) ioctl rc=%d\n",
                    obj, cmd, params_sz, rc);
        return rc;
    }
    if (p.status != KILN_NV_OK) {
        if (nv_debug_enabled())
            fprintf(stderr, "[kiln-nv] rm_control(obj=0x%x, cmd=0x%x, sz=%u) nv_status=0x%x\n",
                    obj, cmd, params_sz, p.status);
        return -EIO;
    }
    return 0;
}

static void rm_free(uint32_t parent, uint32_t handle) {
    if (!handle || g_nv.fd_ctl < 0) return;
    struct kiln_nvos00_params p;
    memset(&p, 0, sizeof(p));
    p.hRoot = g_nv.root;
    p.hObjectParent = parent;
    p.hObjectOld = handle;
    (void)nv_ioctl_iowr(g_nv.fd_ctl, KILN_NV_ESC_RM_FREE, &p, sizeof(p));
}

static uint64_t alloc_uvm_va(uint64_t size, uint64_t align, int force_low) {
    pthread_mutex_lock(&g_nv.mu);
    uint64_t *cur = force_low ? &g_nv.low_va_cursor : &g_nv.high_va_cursor;
    uint64_t va = align_up_u64(*cur, align);
    *cur = va + size;
    pthread_mutex_unlock(&g_nv.mu);
    return va;
}

static int nv_global_init(void) {
    (void)pthread_once(&g_nv_atfork_once, nv_register_atfork);
    pid_t pid = getpid();
    pthread_mutex_lock(&g_nv.mu);
    if (g_nv.initialized && g_nv.init_pid == pid) {
        pthread_mutex_unlock(&g_nv.mu);
        return 0;
    }
    if (g_nv.initialized && g_nv.init_pid != pid) {
        /* Inherited parent NVRM/UVM fds across fork(): close them without
         * freeing the parent's RM root handle and re-initialize for this child. */
        if (g_nv.fd_ctl >= 0) close(g_nv.fd_ctl);
        if (g_nv.fd_uvm >= 0) close(g_nv.fd_uvm);
        if (g_nv.fd_uvm_mm >= 0) close(g_nv.fd_uvm_mm);
        for (uint32_t i = 0; i < KILN_NV_MAX_DEVICES; ++i) {
            if (g_nv.peers[i].valid && g_nv.peers[i].fd_dev >= 0) {
                close(g_nv.peers[i].fd_dev);
            }
            memset(&g_nv.peers[i], 0, sizeof(g_nv.peers[i]));
            g_nv.peers[i].fd_dev = -1;
        }
        g_nv.fd_ctl = -1;
        g_nv.fd_uvm = -1;
        g_nv.fd_uvm_mm = -1;
        g_nv.root = 0;
        g_nv.driver_version[0] = '\0';
        g_nv.driver_major = 0;
        g_nv.card_count = 0;
        g_nv.low_va_cursor = 0x1000000000ULL;
        g_nv.high_va_cursor = 0x2000000000ULL;
        g_nv.host_obj_enum = 0x1000u;
        g_nv.initialized = 0;
        g_nv.init_pid = 0;
    }

    int fd_ctl = open("/dev/nvidiactl", O_RDWR | O_CLOEXEC);
    if (fd_ctl < 0) {
        int e = -errno;
        pthread_mutex_unlock(&g_nv.mu);
        return e;
    }
    int fd_uvm = open("/dev/nvidia-uvm", O_RDWR | O_CLOEXEC);
    if (fd_uvm < 0) {
        int e = -errno;
        close(fd_ctl);
        pthread_mutex_unlock(&g_nv.mu);
        return e;
    }
    int fd_uvm_mm = open("/dev/nvidia-uvm", O_RDWR | O_CLOEXEC);

    g_nv.fd_ctl = fd_ctl;
    g_nv.fd_uvm = fd_uvm;
    g_nv.fd_uvm_mm = fd_uvm_mm;

    uint32_t root = 0;
    struct kiln_nvos21_params rp;
    memset(&rp, 0, sizeof(rp));
    rp.hRoot = 0;
    rp.hObjectParent = 0;
    rp.hClass = KILN_NV01_ROOT_CLIENT;
    int rc = nv_ioctl_iowr(fd_ctl, KILN_NV_ESC_RM_ALLOC, &rp, sizeof(rp));
    if (rc || rp.status != KILN_NV_OK) {
        close(fd_ctl); close(fd_uvm);
        if (fd_uvm_mm >= 0) close(fd_uvm_mm);
        g_nv.fd_ctl = g_nv.fd_uvm = g_nv.fd_uvm_mm = -1;
        pthread_mutex_unlock(&g_nv.mu);
        return rc ? rc : -EIO;
    }
    root = rp.hObjectNew;
    g_nv.root = root;

    struct kiln_nv0000_build_ver_v2_params ver;
    memset(&ver, 0, sizeof(ver));
    if (rm_control(root, KILN_NV0000_CTRL_CMD_SYS_BUILD_VER_V2, &ver, sizeof(ver)) == 0) {
        ver.driverVersionBuffer[sizeof(ver.driverVersionBuffer) - 1u] = '\0';
        snprintf(g_nv.driver_version, sizeof(g_nv.driver_version), "%.63s", ver.driverVersionBuffer);
        g_nv.driver_major = (uint32_t)strtoul(g_nv.driver_version, NULL, 10);
    }

    struct kiln_uvm_init_params uinit;
    memset(&uinit, 0, sizeof(uinit));
    rc = uvm_ioctl(fd_uvm, KILN_UVM_INITIALIZE, &uinit);
    if (rc || uinit.rmStatus != KILN_NV_OK) {
        rm_free(0, root);
        close(fd_ctl); close(fd_uvm);
        if (fd_uvm_mm >= 0) close(fd_uvm_mm);
        g_nv.fd_ctl = g_nv.fd_uvm = g_nv.fd_uvm_mm = -1;
        g_nv.root = 0;
        pthread_mutex_unlock(&g_nv.mu);
        return rc ? rc : -EIO;
    }
    if (fd_uvm_mm >= 0) {
        struct kiln_uvm_mm_init_params umm;
        memset(&umm, 0, sizeof(umm));
        umm.uvmFd = fd_uvm;
        (void)uvm_ioctl(fd_uvm_mm, KILN_UVM_MM_INITIALIZE, &umm);
    }

    memset(g_nv.cards, 0, sizeof(g_nv.cards));
    rc = nv_ioctl_iowr(fd_ctl, KILN_NV_ESC_CARD_INFO, g_nv.cards, sizeof(g_nv.cards));
    if (rc == 0) {
        uint32_t n = 0;
        for (uint32_t i = 0; i < KILN_NV_MAX_CARDS; ++i) {
            if (g_nv.cards[i].valid) ++n;
        }
        g_nv.card_count = n;
    }

    g_nv.init_pid = pid;
    g_nv.initialized = 1;
    pthread_mutex_unlock(&g_nv.mu);
    return 0;
}

/* ---- Internal Buffer, Channel, GPU, CodeObj, Graph Structs ------------- */

struct kiln_nv_buffer {
    kiln_nv_gpu *nv;
    uint32_t     hParent;
    uint32_t     hMemory;
    uint64_t     va;
    uint64_t     size;
    void        *cpu_addr;
    int          is_host_mmap;
    int          has_cpu_map;
};

struct nv_channel {
    uint32_t          hChannel;
    uint32_t          hEngine;
    uint32_t          work_submit_token;
    int               uvm_registered;
    kiln_nv_buffer   *notifier;
    uint64_t         *ring_cpu;
    volatile uint32_t *gpput_cpu;
    uint64_t          put_idx;
    uint32_t          pending_kicks;
};

struct kiln_nv_code_object {
    kiln_nv_gpu         *nv;
    struct kiln_nv_cubin cubin;
    kiln_nv_buffer      *image_bo;
};

struct nv_graph_node {
    const kiln_nv_code_object *co;
    int                        kernel_index;
    uint32_t                   grid[3];
    uint32_t                   block[3];
    uint32_t                   ka_offset;
    uint32_t                   ka_size;
};

struct nv_graph_replay_state {
    uint64_t last_sem_val;
};

struct kiln_nv_graph {
    kiln_nv_gpu                  *nv;
    struct nv_graph_node         *nodes;
    uint32_t                      count;
    uint32_t                      capacity;
    uint8_t                      *ka_host;
    uint64_t                      ka_used;
    uint64_t                      ka_cap;
    /* Finalized GPU-resident hardware-chained QMD graph buffer */
    kiln_nv_buffer               *gpu_buf;
    uint64_t                      head_pb_va;
    uint32_t                      head_pb_dwords;
    void                         *tail_qmd_cpu;
    struct nv_graph_replay_state *replay_state;
    int                           finalized;
    int                           failed;
};

struct kiln_nv_gpu {
    int                   fd_dev;
    uint32_t              card_index;
    uint32_t              minor_number;
    uint32_t              gpu_id;
    uint32_t              device_instance;
    struct kiln_nv_pci_info pci_info;
    struct kiln_nv_uuid   uuid;
    char                  name[KILN_NV_GPU_NAME_MAX];

    uint32_t              hDevice;
    uint32_t              hSubdevice;
    uint32_t              hVirtMem;
    uint32_t              hVaSpace;
    uint32_t              hUsermode;
    uint32_t              hChannelGroup;
    uint32_t              hCtxShare;

    uint32_t              compute_class;
    uint32_t              gpfifo_class;
    uint32_t              dma_class;
    uint32_t              usermode_class;
    uint32_t              qmd_version;

    uint32_t              sm_version;       /* decimal e.g. 121 (GB10), 120, 89 */
    uint32_t              raw_sm_version;   /* raw RM NV_GR_INFO_SM_VERSION */
    uint32_t              num_gpcs;
    uint32_t              tpc_per_gpc;
    uint32_t              sm_per_tpc;
    uint32_t              max_warps_per_sm;
    uint32_t              compute_units;    /* total SM count */
    int                   is_unified_mem;

    volatile uint32_t    *usermode_mmio;
    size_t                usermode_mmio_sz;

    kiln_nv_buffer       *gpfifo_bo;
    kiln_nv_buffer       *scratch_bo;       /* QMD + cbuf0 + cmdbuf ring */
    uint64_t              scratch_cursor;
    uint32_t              scratch_seg;
    uint64_t              scratch_seg_compute_sem[NV_SCRATCH_RING_SEGS];
    uint64_t              scratch_seg_copy_sem[NV_SCRATCH_RING_SEGS];
    kiln_nv_buffer       *local_mem_bo;
    uint32_t              local_mem_per_tpc;
    kiln_nv_buffer       *sem_bo;           /* [0]=compute_sem (64b), [1]=copy_sem (64b) */
    uint64_t              compute_timeline;
    uint64_t              copy_timeline;

    struct nv_channel     compute_ch;
    struct nv_channel     copy_ch;
    int                   channels_ready;
    int                   perf_boosted;
    int                   compute_needs_wfi_sem;
    int                   uvm_gpu_registered;
    int                   uvm_vaspace_registered;
    kiln_nv_graph        *capturing_graph;
};

/* ---- Device FD & Memory Helpers ---------------------------------------- */

static int open_gpu_fd(uint32_t minor_number) {
    char devpath[64];
    snprintf(devpath, sizeof(devpath), "/dev/nvidia%u", minor_number);
    int fd = open(devpath, O_RDWR | O_CLOEXEC);
    if (fd < 0) return -errno;
    struct kiln_nv_ioctl_register_fd rfd;
    rfd.ctl_fd = g_nv.fd_ctl;
    int rc = nv_ioctl_iowr(fd, KILN_NV_ESC_REGISTER_FD, &rfd, sizeof(rfd));
    if (rc) {
        close(fd);
        return rc;
    }
    return fd;
}

static int gpu_mmap_object(kiln_nv_gpu *nv, uint32_t hMemory, uint64_t size,
                           uint64_t target_va, uint32_t flags, int system_mem,
                           void **out_ptr) {
    int mfd = system_mem ? open("/dev/nvidiactl", O_RDWR | O_CLOEXEC)
                         : open_gpu_fd(nv->minor_number);
    if (mfd < 0) return system_mem ? -errno : mfd;

    struct kiln_nvos33_params_with_fd mp;
    memset(&mp, 0, sizeof(mp));
    mp.fd = mfd;
    mp.params.hClient = g_nv.root;
    mp.params.hDevice = nv->hDevice;
    mp.params.hMemory = hMemory;
    mp.params.length = size;
    mp.params.flags = flags;
    int rc = nv_ioctl_iowr(g_nv.fd_ctl, KILN_NV_ESC_RM_MAP_MEMORY, &mp, sizeof(mp));
    if (rc || mp.params.status != KILN_NV_OK) {
        close(mfd);
        return rc ? rc : -EIO;
    }
    void *ptr = MAP_FAILED;
    if (target_va) {
        ptr = mmap((void *)(uintptr_t)target_va, (size_t)size,
                   PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED_NOREPLACE, mfd, 0);
        if (ptr == MAP_FAILED &&
            (errno == EEXIST || errno == EINVAL || errno == EOPNOTSUPP)) {
            ptr = mmap(NULL, (size_t)size, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
        }
    } else {
        ptr = mmap(NULL, (size_t)size, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
    }
    int saved_errno = errno;
    close(mfd);
    if (ptr == MAP_FAILED) return -saved_errno;
    *out_ptr = ptr;
    return 0;
}

static int nv_uvm_map_buffer(kiln_nv_gpu *nv, uint64_t va, uint64_t size,
                             uint32_t hMemory) {
    struct kiln_uvm_create_ext_range_params er;
    memset(&er, 0, sizeof(er));
    er.base = va;
    er.length = size;
    int rc = uvm_ioctl(g_nv.fd_uvm, KILN_UVM_CREATE_EXTERNAL_RANGE, &er);
    if (rc || er.rmStatus != KILN_NV_OK) return rc ? rc : -EIO;

    struct kiln_nvos46_params dma;
    memset(&dma, 0, sizeof(dma));
    dma.hClient = g_nv.root;
    dma.hDevice = nv->hDevice;
    dma.hDma = nv->hVirtMem;
    dma.hMemory = hMemory;
    dma.length = size;
    dma.flags = KILN_NVOS46_FLAGS_PAGE_SIZE_4KB |
                KILN_NVOS46_FLAGS_CACHE_SNOOP_ENABLE |
                KILN_NVOS46_FLAGS_DMA_OFFSET_FIXED_TRUE;
    dma.dmaOffset = va;
    rc = nv_ioctl_iowr(g_nv.fd_ctl, KILN_NV_ESC_RM_MAP_MEMORY_DMA, &dma, sizeof(dma));
    if (rc || dma.status != KILN_NV_OK) {
        struct kiln_uvm_free_params uf = { .base = va, .rmStatus = 0, ._pad = 0 };
        (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_FREE, &uf);
        return rc ? rc : -EIO;
    }

    struct kiln_uvm_map_ext_alloc_params *mp = calloc(1, sizeof(*mp));
    if (!mp) {
        struct kiln_uvm_free_params uf = { .base = va, .rmStatus = 0, ._pad = 0 };
        (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_FREE, &uf);
        return -ENOMEM;
    }
    mp->base = va;
    mp->length = size;
    mp->rmCtrlFd = g_nv.fd_ctl;
    mp->hClient = g_nv.root;
    mp->hMemory = hMemory;
    mp->gpuAttributesCount = 1u;
    mp->perGpuAttributes[0].gpuUuid = nv->uuid;
    mp->perGpuAttributes[0].gpuMappingType = 1u; /* UvmGpuMappingTypeReadWriteAtomic */
    rc = uvm_ioctl(g_nv.fd_uvm, KILN_UVM_MAP_EXTERNAL_ALLOCATION, mp);
    uint32_t st = mp->rmStatus;
    free(mp);
    if (rc || st != KILN_NV_OK) {
        struct kiln_uvm_free_params uf = { .base = va, .rmStatus = 0, ._pad = 0 };
        (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_FREE, &uf);
        return rc ? rc : -EIO;
    }
    return 0;
}

static int nv_alloc_internal(kiln_nv_gpu *nv, uint64_t size, int host_os_desc,
                             int system_uncached, int cpu_access, int contiguous,
                             uint32_t map_flags, kiln_nv_buffer **out) {
    if (!nv || !size || !out) return -EINVAL;
    *out = NULL;
    uint64_t page_sz = (host_os_desc || system_uncached) ? 4096ULL
                       : (size >= (8ULL << 20) ? (2ULL << 20) : 4096ULL);
    uint64_t alloc_sz = align_up_u64(size, page_sz);
    uint64_t va = alloc_uvm_va(alloc_sz, page_sz, cpu_access || host_os_desc || system_uncached);

    uint32_t hMemory = 0;
    void *cpu_ptr = NULL;
    int rc = 0;

    if (host_os_desc) {
        cpu_ptr = mmap((void *)(uintptr_t)va, (size_t)alloc_sz,
                       PROT_READ | PROT_WRITE,
                       MAP_FIXED_NOREPLACE | MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        if (cpu_ptr == MAP_FAILED &&
            (errno == EEXIST || errno == EINVAL || errno == EOPNOTSUPP)) {
            cpu_ptr = mmap(NULL, (size_t)alloc_sz,
                           PROT_READ | PROT_WRITE,
                           MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        }
        if (cpu_ptr == MAP_FAILED) return -errno;
        va = (uint64_t)(uintptr_t)cpu_ptr;

        pthread_mutex_lock(&g_nv.mu);
        uint32_t hNew = ++g_nv.host_obj_enum;
        pthread_mutex_unlock(&g_nv.mu);

        struct kiln_nvos02_params_with_fd mp;
        memset(&mp, 0, sizeof(mp));
        mp.fd = -1;
        mp.params.hRoot = g_nv.root;
        mp.params.hObjectParent = nv->hDevice;
        mp.params.hObjectNew = hNew;
        mp.params.hClass = KILN_NV01_MEMORY_SYSTEM_OS_DESC;
        mp.params.flags = KILN_NVOS02_FLAGS_PHYS_NONCONTIG |
                          KILN_NVOS02_FLAGS_COH_CACHED |
                          KILN_NVOS02_FLAGS_MAP_NO_MAP;
        mp.params.pMemory = (uint64_t)(uintptr_t)cpu_ptr;
        mp.params.limit = alloc_sz - 1ULL;
        rc = nv_ioctl_iowr(nv->fd_dev, KILN_NV_ESC_RM_ALLOC_MEMORY, &mp, sizeof(mp));
        if (rc || mp.params.status != KILN_NV_OK) {
            munmap(cpu_ptr, (size_t)alloc_sz);
            return rc ? rc : -EIO;
        }
        hMemory = mp.params.hObjectNew;
    } else {
        uint32_t attr = (contiguous ? KILN_NVOS32_ATTR_PHYS_CONTIGUOUS
                                    : KILN_NVOS32_ATTR_PHYS_ALLOW_NONCONTIG) |
                        (page_sz > 4096ULL ? KILN_NVOS32_ATTR_PAGE_SIZE_HUGE : 0u) |
                        (system_uncached ? KILN_NVOS32_ATTR_LOCATION_PCI : 0u);
        uint32_t attr2 = (system_uncached ? KILN_NVOS32_ATTR2_GPU_CACHEABLE_NO
                                          : KILN_NVOS32_ATTR2_GPU_CACHEABLE_YES) |
                         (page_sz > 4096ULL ? KILN_NVOS32_ATTR2_PAGE_SIZE_HUGE_2MB : 0u) |
                         KILN_NVOS32_ATTR2_ZBC_PREFER_NO_ZBC;
        uint32_t flags = KILN_NVOS32_ALLOC_MAP_NOT_REQUIRED |
                         KILN_NVOS32_ALLOC_MEMORY_HANDLE_PROVIDED |
                         KILN_NVOS32_ALLOC_ALIGNMENT_FORCE |
                         KILN_NVOS32_ALLOC_IGNORE_BANK_PLACEMENT |
                         (system_uncached ? 0u : KILN_NVOS32_ALLOC_PERSISTENT_VIDMEM);

        struct kiln_nv_mem_alloc_params ap;
        memset(&ap, 0, sizeof(ap));
        ap.owner = g_nv.root;
        ap.type = system_uncached ? KILN_NVOS32_TYPE_NOTIFIER : KILN_NVOS32_TYPE_IMAGE;
        ap.flags = flags;
        ap.attr = attr;
        ap.attr2 = attr2;
        ap.format = 6u;
        ap.size = alloc_sz;
        ap.alignment = page_sz;
        ap.limit = alloc_sz - 1ULL;

        uint32_t cls = system_uncached ? KILN_NV01_MEMORY_SYSTEM : KILN_NV01_MEMORY_USER;
        rc = rm_alloc(nv->hDevice, cls, &ap, sizeof(ap), 0, &hMemory);
        if (rc) return rc;

        if (cpu_access) {
            rc = gpu_mmap_object(nv, hMemory, alloc_sz, va, map_flags, system_uncached, &cpu_ptr);
            if (rc) {
                rm_free(nv->hDevice, hMemory);
                return rc;
            }
        }
    }

    rc = nv_uvm_map_buffer(nv, va, alloc_sz, hMemory);
    if (rc) {
        if (cpu_ptr) munmap(cpu_ptr, (size_t)alloc_sz);
        rm_free(nv->hDevice, hMemory);
        return rc;
    }

    kiln_nv_buffer *buf = calloc(1, sizeof(*buf));
    if (!buf) {
        struct kiln_uvm_free_params uf = { .base = va, .rmStatus = 0, ._pad = 0 };
        (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_FREE, &uf);
        if (cpu_ptr) munmap(cpu_ptr, (size_t)alloc_sz);
        rm_free(nv->hDevice, hMemory);
        return -ENOMEM;
    }
    buf->nv = nv;
    buf->hParent = nv->hDevice;
    buf->hMemory = hMemory;
    buf->va = va;
    buf->size = alloc_sz;
    buf->cpu_addr = cpu_ptr;
    buf->is_host_mmap = host_os_desc;
    buf->has_cpu_map = (cpu_ptr != NULL);
    *out = buf;
    return 0;
}

void kiln_nv_buffer_free(kiln_nv_buffer *buf) {
    if (!buf) return;
    struct kiln_uvm_free_params uf;
    memset(&uf, 0, sizeof(uf));
    uf.base = buf->va;
    if (g_nv.fd_uvm >= 0) (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_FREE, &uf);
    if (buf->nv) {
        uint32_t parent = buf->hParent ? buf->hParent : buf->nv->hDevice;
        rm_free(parent, buf->hMemory);
    }
    if (buf->cpu_addr) munmap(buf->cpu_addr, (size_t)buf->size);
    free(buf);
}

int kiln_nv_buffer_alloc(kiln_nv_gpu *nv, uint64_t size, enum kiln_gpu_heap heap,
                         kiln_nv_buffer **out_buf, uint64_t *out_va, void **out_cpu) {
    if (!nv || !size || !out_buf) return -EINVAL;
    int host_os = (heap == KILN_GPU_HEAP_GTT || heap == KILN_GPU_HEAP_GTT_COHERENT ||
                   nv->is_unified_mem);
    /* Lazy BAR1-map discrete VRAM on demand in kiln_nv_buffer_map() so pure
     * GPU/P2P VRAM allocations never consume BAR1 aperture unless CPU-mapped. */
    int cpu_vis = host_os;
    kiln_nv_buffer *buf = NULL;
    int rc = nv_alloc_internal(nv, size, host_os, 0, cpu_vis, 0, 0, &buf);
    if (rc && !host_os) {
        /* Graceful fallback to coherent unified host-mapped memory (e.g. GB10 Zero-FB). */
        rc = nv_alloc_internal(nv, size, 1, 0, 1, 0, 0, &buf);
    }
    if (rc) return rc;
    *out_buf = buf;
    if (out_va) *out_va = buf->va;
    if (out_cpu) *out_cpu = buf->cpu_addr;
    return 0;
}

int kiln_nv_buffer_map(kiln_nv_buffer *buf, void **out_addr) {
    if (!buf || !out_addr) return -EINVAL;
    if (!buf->cpu_addr) {
        if (buf->hParent && buf->nv && buf->hParent != buf->nv->hDevice) {
            /* Cross-GPU imported peer VRAM is accessed zero-copy by GPU CE/SMs,
             * not BAR1-mmapped via the local GPU device handle. */
            return -ENOTSUP;
        }
        int rc = gpu_mmap_object(buf->nv, buf->hMemory, buf->size, 0, 0, 0, &buf->cpu_addr);
        if (rc) return rc;
        buf->has_cpu_map = 1;
    }
    *out_addr = buf->cpu_addr;
    return 0;
}

int kiln_nv_buffer_unmap(kiln_nv_buffer *buf) {
    if (!buf) return -EINVAL;
    return 0; /* keep persistent mapping alive until buffer_free */
}

#define KILN_NV_IPC_META_MAGIC 0x4B4E5649u /* "KNVI" */

struct kiln_nv_ipc_meta {
    uint32_t magic;
    uint32_t version;
    uint64_t size;
    uint8_t  owner_uuid[16];
    uint32_t owner_minor;
    uint32_t is_sysmem;
};

int kiln_nv_buffer_export_dmabuf(kiln_nv_buffer *buf, int *out_fd) {
    if (!buf || !buf->nv || !out_fd) return -EINVAL;
    *out_fd = -1;

    struct kiln_nv_ioctl_export_dmabuf_fd *ep = calloc(1, sizeof(*ep));
    if (!ep) return -ENOMEM;

    /* Try bAllowMmap=1 first (enables CPU mmap + generic import); if the driver
     * rejects mmap for non-mappable VIDMEM, retry with bAllowMmap=0 (GPUDirect RDMA). */
    int rc = -ENOTSUP;
    for (uint8_t allow_mmap = 1u; ; ) {
        memset(ep, 0, sizeof(*ep));
        ep->fd = -1;
        ep->hClient = g_nv.root;
        ep->totalObjects = 1u;
        ep->numObjects = 1u;
        ep->index = 0u;
        ep->totalSize = buf->size;
        ep->mappingType = KILN_NV_DMABUF_MAPPING_TYPE_DEFAULT;
        ep->bAllowMmap = allow_mmap;
        ep->handles[0] = buf->hMemory;
        ep->offsets[0] = 0ULL;
        ep->sizes[0] = buf->size;
        rc = nv_ioctl_iowr(buf->nv->fd_dev, KILN_NV_ESC_EXPORT_DMABUF_FD, ep, sizeof(*ep));
        if (rc == 0 && ep->status == KILN_NV_OK && ep->fd >= 0) {
            *out_fd = ep->fd;
            free(ep);
            return 0;
        }
        if (nv_debug_enabled()) {
            fprintf(stderr, "[kiln-nv] EXPORT_DMABUF_FD(allow_mmap=%u) rc=%d status=0x%x fd=%d\n",
                    (unsigned)allow_mmap, rc, ep->status, ep->fd);
        }
        if (ep->fd >= 0) close(ep->fd);
        if (allow_mmap == 0u) break;
        allow_mmap = 0u;
    }
    uint32_t st = ep->status;
    free(ep);
    return rc ? rc : (st == KILN_NV_ERR_NO_MEMORY ? -ENOMEM : -ENOTSUP);
}

int kiln_nv_buffer_export_ipc_fd(kiln_nv_buffer *buf, int *out_fd) {
    if (!buf || !buf->nv || !out_fd) return -EINVAL;
    *out_fd = -1;

    /* NVRM requires the caller to supply a fresh /dev/nvidiactl control fd;
     * the kernel attaches the exported RM object handles & metadata to it. */
    int efd = open("/dev/nvidiactl", O_RDWR | O_CLOEXEC);
    if (efd < 0) return -errno;

    struct kiln_nv0000_export_objs_to_fd_params *ep = calloc(1, sizeof(*ep));
    if (!ep) { close(efd); return -ENOMEM; }

    struct kiln_nv_ipc_meta meta;
    memset(&meta, 0, sizeof(meta));
    meta.magic = KILN_NV_IPC_META_MAGIC;
    meta.version = 1u;
    meta.size = buf->size;
    memcpy(meta.owner_uuid, buf->nv->uuid.uuid, 16u);
    meta.owner_minor = buf->nv->minor_number;
    meta.is_sysmem = (uint32_t)(buf->is_host_mmap ? 1u : 0u);

    ep->fd = efd;
    ep->hDevice = buf->hParent ? buf->hParent : buf->nv->hDevice;
    ep->maxObjects = 1u;
    memcpy(ep->metadata, &meta, sizeof(meta));
    ep->objects[0] = buf->hMemory;
    ep->numObjects = 1u;
    ep->index = 0u;

    int rc = rm_control(g_nv.root, KILN_NV0000_CTRL_CMD_OS_UNIX_EXPORT_OBJECTS_TO_FD,
                        ep, sizeof(*ep));
    free(ep);
    if (rc) {
        close(efd);
        return rc;
    }
    *out_fd = efd;
    return 0;
}

static int nv_ensure_peer_device(uint32_t dev_inst, uint32_t minor_hint,
                                 const uint8_t uuid_hint[16],
                                 uint32_t *out_hDevice, struct kiln_nv_uuid *out_uuid) {
    if (dev_inst >= KILN_NV_MAX_DEVICES) return -EINVAL;
    pthread_mutex_lock(&g_nv.mu);
    struct nv_peer_device *pd = &g_nv.peers[dev_inst];
    if (pd->valid) {
        if (out_hDevice) *out_hDevice = pd->hDevice;
        if (out_uuid) *out_uuid = pd->uuid;
        pthread_mutex_unlock(&g_nv.mu);
        return 0;
    }
    pthread_mutex_unlock(&g_nv.mu);

    uint32_t minor = minor_hint;
    int fd_dev = open_gpu_fd(minor);
    if (fd_dev < 0) {
        /* Scan cards to find the minor matching dev_inst if hint wasn't accessible */
        for (uint32_t i = 0; i < KILN_NV_MAX_CARDS; ++i) {
            if (!g_nv.cards[i].valid) continue;
            struct kiln_nv0000_gpu_id_info_v2_params idp;
            memset(&idp, 0, sizeof(idp));
            idp.gpuId = g_nv.cards[i].gpu_id;
            if (rm_control(g_nv.root, KILN_NV0000_CTRL_CMD_GPU_GET_ID_INFO_V2,
                           &idp, sizeof(idp)) == 0 && idp.deviceInstance == dev_inst) {
                minor = g_nv.cards[i].minor_number;
                fd_dev = open_gpu_fd(minor);
                break;
            }
        }
    }
    if (fd_dev < 0) return fd_dev;

    struct kiln_nv0080_alloc_params dp;
    memset(&dp, 0, sizeof(dp));
    dp.deviceId = dev_inst;
    dp.hClientShare = g_nv.root;
    uint32_t hDev = 0;
    int rc = rm_alloc(g_nv.root, KILN_NV01_DEVICE_0, &dp, sizeof(dp), 0, &hDev);
    if (rc) { close(fd_dev); return rc; }

    struct kiln_nv2080_alloc_params sdp;
    memset(&sdp, 0, sizeof(sdp));
    uint32_t hSub = 0;
    rc = rm_alloc(hDev, KILN_NV20_SUBDEVICE_0, &sdp, sizeof(sdp), 0, &hSub);
    if (rc) { rm_free(g_nv.root, hDev); close(fd_dev); return rc; }

    struct kiln_nv_uuid uuid;
    memset(&uuid, 0, sizeof(uuid));
    struct kiln_nv2080_gid_info_params gid;
    memset(&gid, 0, sizeof(gid));
    gid.flags = KILN_NV2080_GID_FORMAT_BINARY;
    gid.length = 16u;
    if (rm_control(hSub, KILN_NV2080_CTRL_CMD_GPU_GET_GID_INFO, &gid, sizeof(gid)) == 0) {
        memcpy(uuid.uuid, gid.data, 16u);
    } else if (uuid_hint) {
        memcpy(uuid.uuid, uuid_hint, 16u);
    }

    struct kiln_uvm_register_gpu_params rgpu;
    memset(&rgpu, 0, sizeof(rgpu));
    rgpu.gpu_uuid = uuid;
    rgpu.rmCtrlFd = -1;
    (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_REGISTER_GPU, &rgpu);

    pthread_mutex_lock(&g_nv.mu);
    if (pd->valid) {
        /* Raced with another thread: use existing cached peer device */
        uint32_t existing_dev = pd->hDevice;
        struct kiln_nv_uuid existing_uuid = pd->uuid;
        pthread_mutex_unlock(&g_nv.mu);
        rm_free(hDev, hSub);
        rm_free(g_nv.root, hDev);
        close(fd_dev);
        if (out_hDevice) *out_hDevice = existing_dev;
        if (out_uuid) *out_uuid = existing_uuid;
        return 0;
    }
    pd->valid = 1;
    pd->device_instance = dev_inst;
    pd->minor_number = minor;
    pd->fd_dev = fd_dev;
    pd->hDevice = hDev;
    pd->hSubdevice = hSub;
    pd->uuid = uuid;
    pthread_mutex_unlock(&g_nv.mu);

    if (out_hDevice) *out_hDevice = hDev;
    if (out_uuid) *out_uuid = uuid;
    return 0;
}

static int nv_import_rm_ipc_fd(kiln_nv_gpu *nv, int fd, kiln_nv_buffer **out_buf,
                               uint64_t *out_va, uint64_t *out_size, void **out_cpu) {
    struct kiln_nv0000_get_export_obj_info_params info;
    memset(&info, 0, sizeof(info));
    info.fd = fd;
    int rc = rm_control(g_nv.root, KILN_NV0000_CTRL_CMD_OS_UNIX_GET_EXPORT_OBJECT_INFO,
                        &info, sizeof(info));
    if (rc) return rc;

    struct kiln_nv_ipc_meta meta;
    memcpy(&meta, info.metadata, sizeof(meta));
    if (meta.magic != KILN_NV_IPC_META_MAGIC || meta.size == 0ULL) return -EINVAL;

    uint32_t hParent = nv->hDevice;
    int is_peer_gpu = (info.deviceInstance != nv->device_instance &&
                       info.deviceInstance < KILN_NV_MAX_DEVICES);
    if (is_peer_gpu) {
        struct kiln_nv_uuid peer_uuid;
        memset(&peer_uuid, 0, sizeof(peer_uuid));
        rc = nv_ensure_peer_device(info.deviceInstance, meta.owner_minor,
                                   meta.owner_uuid, &hParent, &peer_uuid);
        if (rc) return rc;
        struct kiln_uvm_peer_access_params pap;
        memset(&pap, 0, sizeof(pap));
        pap.gpuUuidA = peer_uuid;
        pap.gpuUuidB = nv->uuid;
        (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_ENABLE_PEER_ACCESS, &pap);
    }

    pthread_mutex_lock(&g_nv.mu);
    uint32_t hNew = 0x50000000u + (++g_nv.host_obj_enum);
    pthread_mutex_unlock(&g_nv.mu);

    struct kiln_nv0000_import_objs_from_fd_params *ip = calloc(1, sizeof(*ip));
    if (!ip) return -ENOMEM;
    ip->fd = fd;
    ip->hParent = hParent;
    ip->objects[0] = hNew;
    ip->numObjects = 1u;
    ip->index = 0u;
    rc = rm_control(g_nv.root, KILN_NV0000_CTRL_CMD_OS_UNIX_IMPORT_OBJECTS_FROM_FD,
                    ip, sizeof(*ip));
    uint32_t hImported = ip->objects[0];
    uint8_t obj_type = ip->objectTypes[0];
    free(ip);
    if (rc || obj_type == KILN_NV0000_IMPORT_OBJ_TYPE_NONE || !hImported) {
        return rc ? rc : -EIO;
    }
    hNew = hImported;

    uint64_t alloc_sz = align_up_u64(meta.size, 4096ULL);
    uint64_t va = alloc_uvm_va(alloc_sz, 4096ULL, 0);

    if (!is_peer_gpu) {
        rc = nv_uvm_map_buffer(nv, va, alloc_sz, hNew);
    } else {
        struct kiln_uvm_create_ext_range_params er;
        memset(&er, 0, sizeof(er));
        er.base = va;
        er.length = alloc_sz;
        rc = uvm_ioctl(g_nv.fd_uvm, KILN_UVM_CREATE_EXTERNAL_RANGE, &er);
        if (rc == 0 && er.rmStatus != KILN_NV_OK) rc = -EIO;
        if (rc == 0) {
            struct kiln_uvm_map_ext_alloc_params *mp = calloc(1, sizeof(*mp));
            if (!mp) {
                rc = -ENOMEM;
            } else {
                mp->base = va;
                mp->length = alloc_sz;
                mp->rmCtrlFd = g_nv.fd_ctl;
                mp->hClient = g_nv.root;
                mp->hMemory = hNew;
                mp->gpuAttributesCount = 1u;
                mp->perGpuAttributes[0].gpuUuid = nv->uuid;
                mp->perGpuAttributes[0].gpuMappingType = 1u;
                rc = uvm_ioctl(g_nv.fd_uvm, KILN_UVM_MAP_EXTERNAL_ALLOCATION, mp);
                if (rc == 0 && mp->rmStatus != KILN_NV_OK) rc = -EIO;
                free(mp);
            }
            if (rc) {
                struct kiln_uvm_free_params uf = { .base = va, .rmStatus = 0, ._pad = 0 };
                (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_FREE, &uf);
            }
        }
    }
    if (rc) {
        rm_free(hParent, hNew);
        return rc;
    }

    kiln_nv_buffer *buf = calloc(1, sizeof(*buf));
    if (!buf) {
        struct kiln_uvm_free_params uf = { .base = va, .rmStatus = 0, ._pad = 0 };
        (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_FREE, &uf);
        rm_free(hParent, hNew);
        return -ENOMEM;
    }
    buf->nv = nv;
    buf->hParent = hParent;
    buf->hMemory = hNew;
    buf->va = va;
    buf->size = alloc_sz;
    buf->cpu_addr = NULL;
    buf->is_host_mmap = (obj_type == KILN_NV0000_IMPORT_OBJ_TYPE_SYSMEM);
    buf->has_cpu_map = 0;

    *out_buf = buf;
    if (out_va) *out_va = buf->va;
    if (out_size) *out_size = buf->size;
    if (out_cpu) *out_cpu = NULL;
    return 0;
}

static int nv_import_linux_dmabuf_fd(kiln_nv_gpu *nv, int fd, kiln_nv_buffer **out_buf,
                                     uint64_t *out_va, uint64_t *out_size, void **out_cpu) {
    off_t end = lseek(fd, 0, SEEK_END);
    uint64_t raw_sz = 0;
    if (end > 0) {
        raw_sz = (uint64_t)end;
        (void)lseek(fd, 0, SEEK_SET);
    } else {
        struct stat st;
        if (fstat(fd, &st) < 0 || st.st_size <= 0) return -EINVAL;
        raw_sz = (uint64_t)st.st_size;
    }
    uint64_t alloc_sz = align_up_u64(raw_sz, 4096ULL);

    void *cpu_ptr = mmap(NULL, (size_t)alloc_sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (cpu_ptr == MAP_FAILED) return -errno;
    uint64_t va = (uint64_t)(uintptr_t)cpu_ptr;

    pthread_mutex_lock(&g_nv.mu);
    uint32_t hNew = ++g_nv.host_obj_enum;
    pthread_mutex_unlock(&g_nv.mu);

    struct kiln_nvos02_params_with_fd mp;
    memset(&mp, 0, sizeof(mp));
    mp.fd = -1;
    mp.params.hRoot = g_nv.root;
    mp.params.hObjectParent = nv->hDevice;
    mp.params.hObjectNew = hNew;
    mp.params.hClass = KILN_NV01_MEMORY_SYSTEM_OS_DESC;
    mp.params.flags = KILN_NVOS02_FLAGS_PHYS_NONCONTIG |
                      KILN_NVOS02_FLAGS_COH_CACHED |
                      KILN_NVOS02_FLAGS_MAP_NO_MAP;
    mp.params.pMemory = (uint64_t)(uintptr_t)cpu_ptr;
    mp.params.limit = alloc_sz - 1ULL;
    int rc = nv_ioctl_iowr(nv->fd_dev, KILN_NV_ESC_RM_ALLOC_MEMORY, &mp, sizeof(mp));
    if (rc || mp.params.status != KILN_NV_OK) {
        munmap(cpu_ptr, (size_t)alloc_sz);
        return rc ? rc : -EIO;
    }
    uint32_t hMemory = mp.params.hObjectNew;

    rc = nv_uvm_map_buffer(nv, va, alloc_sz, hMemory);
    if (rc) {
        rm_free(nv->hDevice, hMemory);
        munmap(cpu_ptr, (size_t)alloc_sz);
        return rc;
    }

    kiln_nv_buffer *buf = calloc(1, sizeof(*buf));
    if (!buf) {
        struct kiln_uvm_free_params uf = { .base = va, .rmStatus = 0, ._pad = 0 };
        (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_FREE, &uf);
        rm_free(nv->hDevice, hMemory);
        munmap(cpu_ptr, (size_t)alloc_sz);
        return -ENOMEM;
    }
    buf->nv = nv;
    buf->hParent = nv->hDevice;
    buf->hMemory = hMemory;
    buf->va = va;
    buf->size = alloc_sz;
    buf->cpu_addr = cpu_ptr;
    buf->is_host_mmap = 1;
    buf->has_cpu_map = 1;

    *out_buf = buf;
    if (out_va) *out_va = buf->va;
    if (out_size) *out_size = buf->size;
    if (out_cpu) *out_cpu = cpu_ptr;
    return 0;
}

int kiln_nv_buffer_import_dmabuf(kiln_nv_gpu *nv, int fd, kiln_nv_buffer **out_buf,
                                 uint64_t *out_va, uint64_t *out_size, void **out_cpu) {
    if (!nv || fd < 0 || !out_buf) return -EINVAL;
    *out_buf = NULL;
    /* Path A: zero-copy NVRM exported object fd (same-GPU or cross-GPU P2P). */
    int rc = nv_import_rm_ipc_fd(nv, fd, out_buf, out_va, out_size, out_cpu);
    if (rc == 0) return 0;
    /* Path B: standard mappable Linux dma-buf fd (NV_ESC_EXPORT_TO_DMABUF_FD / DRM / NPU). */
    return nv_import_linux_dmabuf_fd(nv, fd, out_buf, out_va, out_size, out_cpu);
}

/* ---- Direct NVRM + Optional dlopen(libnvidia-ml.so.1) Telemetry -------- */

struct nv_nvml_api {
    int   probed;
    int   available;
    pid_t pid;
    void *handle;
    int (*init_v2)(void);
    int (*get_handle_by_uuid)(const char *uuid, void **device);
    int (*get_temp)(void *device, uint32_t sensor_type, uint32_t *temp);
    int (*get_clock)(void *device, uint32_t clock_type, uint32_t *mhz);
    int (*get_power)(void *device, uint32_t *milliwatts);
    int (*get_util)(void *device, uint32_t util_pair[2]);
};

static struct nv_nvml_api g_nvml;
static pthread_mutex_t g_nvml_mu = PTHREAD_MUTEX_INITIALIZER;

static int nv_nvml_ensure(void) {
    pid_t pid = getpid();
    pthread_mutex_lock(&g_nvml_mu);
    if (g_nvml.probed && g_nvml.pid == pid) {
        int ok = g_nvml.available;
        pthread_mutex_unlock(&g_nvml_mu);
        return ok;
    }
    if (g_nvml.probed && g_nvml.pid != pid) {
        g_nvml.available = 0;
        g_nvml.probed = 0;
    }
    g_nvml.probed = 1;
    g_nvml.pid = pid;
    void *h = dlopen("libnvidia-ml.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!h) h = dlopen("libnvidia-ml.so", RTLD_LAZY | RTLD_LOCAL);
    if (h) {
        void *sym;
        sym = dlsym(h, "nvmlInit_v2");
        if (!sym) sym = dlsym(h, "nvmlInit");
        memcpy(&g_nvml.init_v2, &sym, sizeof(sym));
        sym = dlsym(h, "nvmlDeviceGetHandleByUUID");
        memcpy(&g_nvml.get_handle_by_uuid, &sym, sizeof(sym));
        sym = dlsym(h, "nvmlDeviceGetTemperature");
        memcpy(&g_nvml.get_temp, &sym, sizeof(sym));
        sym = dlsym(h, "nvmlDeviceGetClockInfo");
        memcpy(&g_nvml.get_clock, &sym, sizeof(sym));
        sym = dlsym(h, "nvmlDeviceGetPowerUsage");
        memcpy(&g_nvml.get_power, &sym, sizeof(sym));
        sym = dlsym(h, "nvmlDeviceGetUtilizationRates");
        memcpy(&g_nvml.get_util, &sym, sizeof(sym));
        if (g_nvml.init_v2 && g_nvml.get_handle_by_uuid && g_nvml.init_v2() == 0) {
            g_nvml.handle = h;
            g_nvml.available = 1;
        } else {
            dlclose(h);
        }
    }
    int ok = g_nvml.available;
    pthread_mutex_unlock(&g_nvml_mu);
    return ok;
}

static int nv_nvml_sensor_fallback(const kiln_nv_gpu *nv, uint32_t sensor, uint32_t *out_val) {
    if (!nv_nvml_ensure()) return -ENOTSUP;
    char uuid_str[64];
    const uint8_t *u = nv->uuid.uuid;
    snprintf(uuid_str, sizeof(uuid_str),
             "GPU-%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7],
             u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
    void *dev = NULL;
    if (g_nvml.get_handle_by_uuid(uuid_str, &dev) != 0 || !dev) return -ENODEV;

    switch (sensor) {
    case AMDGPU_INFO_SENSOR_GFX_SCLK: {
        uint32_t mhz = 0;
        if (!g_nvml.get_clock || g_nvml.get_clock(dev, 0u /* GRAPHICS */, &mhz) != 0)
            return -ENOTSUP;
        *out_val = mhz;
        return 0;
    }
    case AMDGPU_INFO_SENSOR_GFX_MCLK: {
        uint32_t mhz = 0;
        if (!g_nvml.get_clock || g_nvml.get_clock(dev, 2u /* MEM */, &mhz) != 0)
            return -ENOTSUP;
        *out_val = mhz;
        return 0;
    }
    case AMDGPU_INFO_SENSOR_GPU_TEMP: {
        uint32_t temp_c = 0;
        if (!g_nvml.get_temp || g_nvml.get_temp(dev, 0u /* GPU */, &temp_c) != 0)
            return -ENOTSUP;
        *out_val = temp_c * 1000u;
        return 0;
    }
    case AMDGPU_INFO_SENSOR_GPU_LOAD: {
        uint32_t util[2] = {0, 0};
        if (!g_nvml.get_util || g_nvml.get_util(dev, util) != 0)
            return -ENOTSUP;
        *out_val = util[0];
        return 0;
    }
    case AMDGPU_INFO_SENSOR_GPU_AVG_POWER:
    case AMDGPU_INFO_SENSOR_GPU_INPUT_POWER: {
        uint32_t mw = 0;
        if (!g_nvml.get_power || g_nvml.get_power(dev, &mw) != 0)
            return -ENOTSUP;
        *out_val = (mw + 500u) / 1000u; /* Watts, matching kiln-smi */
        return 0;
    }
    default:
        return -ENOTSUP;
    }
}

int kiln_nv_sensor(kiln_nv_gpu *nv, uint32_t sensor, struct kiln_gpu_sensor *out) {
    if (!nv || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->sensor = sensor;

    switch (sensor) {
    case AMDGPU_INFO_SENSOR_GPU_TEMP: {
        struct kiln_nv2080_thermal_execute_v2_params tp;
        memset(&tp, 0, sizeof(tp));
        tp.clientAPIVersion = KILN_NV_THERMAL_API_VER;
        tp.clientAPIRevision = KILN_NV_THERMAL_API_REV;
        tp.clientInstructionSizeOf = (uint32_t)sizeof(struct kiln_nv2080_thermal_instr);
        tp.instructionListSize = 1u;
        tp.instructionList[0].opcode = KILN_NV_THERMAL_OP_GET_SENSOR_READING;
        tp.instructionList[0].operands[0] = 0u; /* GPU core sensor */
        if (rm_control(nv->hSubdevice, KILN_NV2080_CTRL_CMD_THERMAL_SYSTEM_EXEC_V2,
                       &tp, sizeof(tp)) == 0 &&
            tp.instructionList[0].executed &&
            tp.instructionList[0].result == KILN_NV_OK) {
            int32_t raw = (int32_t)tp.instructionList[0].operands[1];
            if (raw > 0) {
                /* Handle either 24.8 fixed-point degC or integer degC */
                uint32_t mdeg = (raw > 256)
                                    ? (uint32_t)(((int64_t)raw * 1000LL) / 256LL)
                                    : (uint32_t)raw * 1000u;
                out->value = mdeg;
                return 0;
            }
        }
        return nv_nvml_sensor_fallback(nv, sensor, &out->value);
    }
    case AMDGPU_INFO_SENSOR_GFX_SCLK:
    case AMDGPU_INFO_SENSOR_GFX_MCLK: {
        struct kiln_nv2080_clk_pmumon_get_samples_params *cp = calloc(1, sizeof(*cp));
        if (cp) {
            cp->retrievalMode = KILN_NV_PMUMON_RETRIEVAL_LATEST_ONLY;
            int rc = rm_control(nv->hSubdevice, KILN_NV2080_CTRL_CMD_CLK_PMUMON_GET_SAMPLES,
                                cp, sizeof(*cp));
            if (rc == 0 && cp->numSamples > 0u) {
                uint32_t khz = (sensor == AMDGPU_INFO_SENSOR_GFX_SCLK)
                                   ? ((cp->samples[0].gpcClkFreqKHz != KILN_NV_CLK_PMUMON_SAMPLE_INVALID &&
                                       cp->samples[0].gpcClkFreqKHz != 0u)
                                          ? cp->samples[0].gpcClkFreqKHz
                                          : cp->samples[0].activeGpcClkFreqKHz)
                                   : cp->samples[0].dramClkFreqKHz;
                free(cp);
                if (khz != KILN_NV_CLK_PMUMON_SAMPLE_INVALID && khz > 0u) {
                    out->value = khz / 1000u;
                    return 0;
                }
                return nv_nvml_sensor_fallback(nv, sensor, &out->value);
            }
            free(cp);
        }
        return nv_nvml_sensor_fallback(nv, sensor, &out->value);
    }
    case AMDGPU_INFO_SENSOR_GPU_LOAD: {
        struct kiln_nv2080_perf_gpumon_util_samples_v2_params *up = calloc(1, sizeof(*up));
        if (up) {
            up->type = KILN_NV_GPUMON_SAMPLE_TYPE_PERFMON_UTIL;
            up->bufSize = (uint32_t)(KILN_NV_GPUMON_PERFMON_SAMPLE_COUNT *
                                     sizeof(struct kiln_nv2080_perf_gpumon_util_sample));
            int rc = rm_control(nv->hSubdevice, KILN_NV2080_CTRL_CMD_PERF_GPUMON_UTIL_V2,
                                up, sizeof(*up));
            if (rc == 0 && up->count > 0u) {
                uint32_t cnt = up->count < KILN_NV_GPUMON_PERFMON_SAMPLE_COUNT
                                   ? up->count : KILN_NV_GPUMON_PERFMON_SAMPLE_COUNT;
                uint32_t idx = (up->tracker > 0u && up->tracker <= cnt)
                                   ? (up->tracker - 1u) : (cnt - 1u);
                uint32_t pct = up->samples[idx].gr.util / 100u;
                free(up);
                if (pct > 100u) pct = 100u;
                out->value = pct;
                return 0;
            }
            free(up);
        }
        return nv_nvml_sensor_fallback(nv, sensor, &out->value);
    }
    case AMDGPU_INFO_SENSOR_GPU_AVG_POWER:
    case AMDGPU_INFO_SENSOR_GPU_INPUT_POWER:
        return nv_nvml_sensor_fallback(nv, sensor, &out->value);
    default:
        return -ENOTSUP;
    }
}

int kiln_nv_enable_peer_access(kiln_nv_gpu *gpu_a, kiln_nv_gpu *gpu_b) {
    if (!gpu_a || !gpu_b) return -EINVAL;
    if (gpu_a == gpu_b) return 0;
    struct kiln_uvm_peer_access_params p;
    memset(&p, 0, sizeof(p));
    p.gpuUuidA = gpu_a->uuid;
    p.gpuUuidB = gpu_b->uuid;
    int rc = uvm_ioctl(g_nv.fd_uvm, KILN_UVM_ENABLE_PEER_ACCESS, &p);
    if (rc || p.rmStatus != KILN_NV_OK) {
        if (nv_debug_enabled()) {
            fprintf(stderr, "[kiln-nv] UVM_ENABLE_PEER_ACCESS(%u,%u) rc=%d rmStatus=0x%x\n",
                    gpu_a->minor_number, gpu_b->minor_number, rc, p.rmStatus);
        }
        return rc ? rc : -ENOTSUP;
    }
    return 0;
}

int kiln_nv_buffer_map_peer(kiln_nv_buffer *buf, kiln_nv_gpu *peer) {
    if (!buf || !peer) return -EINVAL;
    if (buf->nv == peer) return 0;
    struct kiln_uvm_map_ext_alloc_params *mp = calloc(1, sizeof(*mp));
    if (!mp) return -ENOMEM;
    mp->base = buf->va;
    mp->length = buf->size;
    mp->rmCtrlFd = g_nv.fd_ctl;
    mp->hClient = g_nv.root;
    mp->hMemory = buf->hMemory;
    mp->gpuAttributesCount = 1u;
    mp->perGpuAttributes[0].gpuUuid = peer->uuid;
    mp->perGpuAttributes[0].gpuMappingType = 1u; /* UvmGpuMappingTypeReadWriteAtomic */
    int rc = uvm_ioctl(g_nv.fd_uvm, KILN_UVM_MAP_EXTERNAL_ALLOCATION, mp);
    uint32_t st = mp->rmStatus;
    free(mp);
    if (rc || st != KILN_NV_OK) {
        if (nv_debug_enabled()) {
            fprintf(stderr, "[kiln-nv] peer map va=0x%llx -> gpu%u rc=%d rmStatus=0x%x\n",
                    (unsigned long long)buf->va, peer->minor_number, rc, st);
        }
        return rc ? rc : -EIO;
    }
    return 0;
}

/* ---- Channel Submission, Doorbell, & Semaphore Wait -------------------- */

static void nv_ring_kick(kiln_nv_gpu *nv, struct nv_channel *ch) {
    if (!ch->pending_kicks) return;
    uint32_t next_put = (uint32_t)(ch->put_idx % NV_GPFIFO_ENTRIES);
    cpu_write_barrier();
    __atomic_store_n(ch->gpput_cpu, next_put, __ATOMIC_RELEASE);
    cpu_write_barrier();
    *(volatile uint32_t *)((volatile uint8_t *)nv->usermode_mmio + KILN_NV_USERMODE_DOORBELL_OFF) =
        ch->work_submit_token;
    ch->pending_kicks = 0u;
}

static void nv_ring_enqueue(kiln_nv_gpu *nv, struct nv_channel *ch,
                            uint64_t cmdbuf_va, uint32_t cmdbuf_dwords) {
    uint64_t entry = kiln_nv_gpfifo_entry(cmdbuf_va, cmdbuf_dwords);
    uint32_t slot = (uint32_t)(ch->put_idx % NV_GPFIFO_ENTRIES);
    ch->ring_cpu[slot] = entry;
    ch->put_idx++;
    ch->pending_kicks++;
    if (ch->pending_kicks >= 64u) {
        nv_ring_kick(nv, ch);
    }
}

static void nv_ring_submit(kiln_nv_gpu *nv, struct nv_channel *ch,
                           uint64_t cmdbuf_va, uint32_t cmdbuf_dwords) {
    nv_ring_enqueue(nv, ch, cmdbuf_va, cmdbuf_dwords);
    nv_ring_kick(nv, ch);
}

static int nv_sem_wait64(volatile uint64_t *sem, uint64_t target, uint32_t timeout_ms) {
    if (__atomic_load_n(sem, __ATOMIC_ACQUIRE) >= target) return 0;
    if (timeout_ms == 0u) return -ETIMEDOUT;
    uint64_t start = monotonic_ns();
    uint64_t deadline = (timeout_ms == UINT32_MAX)
                            ? UINT64_MAX
                            : start + (uint64_t)timeout_ms * 1000000ULL;
    uint64_t spin_until = start + 50000000ULL; /* spin 50 ms for sub-us wakeups */
    uint32_t spins = 0;
    for (;;) {
        if (__atomic_load_n(sem, __ATOMIC_ACQUIRE) >= target) return 0;
        ++spins;
        if ((spins & 0x3FFu) != 0u) {
            cpu_spin_pause();
            continue;
        }
        uint64_t now = monotonic_ns();
        if (deadline != UINT64_MAX && now >= deadline) {
            if (nv_debug_enabled()) {
                fprintf(stderr, "[kiln-nv] nv_sem_wait64 timeout: cur=%llu target=%llu\n",
                        (unsigned long long)__atomic_load_n(sem, __ATOMIC_ACQUIRE),
                        (unsigned long long)target);
            }
            return -ETIMEDOUT;
        }
        if (now < spin_until) continue;
        struct timespec ts = { .tv_sec = 0, .tv_nsec = 50000L };
        nanosleep(&ts, NULL);
    }
}

static void nv_scratch_record_compute(kiln_nv_gpu *nv, uint64_t sem_val) {
    if (sem_val > nv->scratch_seg_compute_sem[nv->scratch_seg])
        nv->scratch_seg_compute_sem[nv->scratch_seg] = sem_val;
}

static void nv_scratch_record_copy(kiln_nv_gpu *nv, uint64_t sem_val) {
    if (sem_val > nv->scratch_seg_copy_sem[nv->scratch_seg])
        nv->scratch_seg_copy_sem[nv->scratch_seg] = sem_val;
}

static int nv_scratch_alloc(kiln_nv_gpu *nv, uint64_t bytes, uint64_t align,
                            uint64_t *out_va, void **out_cpu) {
    if (!nv || !nv->scratch_bo || bytes == 0u || bytes > NV_SCRATCH_SEG_BYTES)
        return -ENOSPC;
    uint32_t seg = nv->scratch_seg;
    uint64_t seg_end = (uint64_t)(seg + 1u) * NV_SCRATCH_SEG_BYTES;
    uint64_t cur = align_up_u64(nv->scratch_cursor, align);
    if (cur + bytes > seg_end) {
        nv_scratch_record_compute(nv, nv->compute_timeline);
        nv_scratch_record_copy(nv, nv->copy_timeline);

        uint32_t next_seg = (seg + 1u) % NV_SCRATCH_RING_SEGS;
        if (nv->channels_ready && nv->sem_bo && nv->sem_bo->cpu_addr) {
            uint64_t wait_comp = nv->scratch_seg_compute_sem[next_seg];
            if (wait_comp > 0u) {
                volatile uint64_t *csem = (volatile uint64_t *)nv->sem_bo->cpu_addr;
                if (__atomic_load_n(csem, __ATOMIC_ACQUIRE) < wait_comp) {
                    nv_ring_kick(nv, &nv->compute_ch);
                    int wrc = nv_sem_wait64(csem, wait_comp, NV_DEFAULT_WAIT_MS);
                    if (wrc) return wrc;
                }
            }
            uint64_t wait_copy = nv->scratch_seg_copy_sem[next_seg];
            if (wait_copy > 0u) {
                volatile uint64_t *dsem =
                    (volatile uint64_t *)((uint8_t *)nv->sem_bo->cpu_addr + 8u);
                if (__atomic_load_n(dsem, __ATOMIC_ACQUIRE) < wait_copy) {
                    nv_ring_kick(nv, &nv->copy_ch);
                    int wrc = nv_sem_wait64(dsem, wait_copy, NV_DEFAULT_WAIT_MS);
                    if (wrc) return wrc;
                }
            }
        }
        nv->scratch_seg_compute_sem[next_seg] = 0u;
        nv->scratch_seg_copy_sem[next_seg] = 0u;
        nv->scratch_seg = next_seg;
        cur = (uint64_t)next_seg * NV_SCRATCH_SEG_BYTES;
    }
    nv->scratch_cursor = cur + bytes;
    if (out_va) *out_va = nv->scratch_bo->va + cur;
    if (out_cpu) *out_cpu = (uint8_t *)nv->scratch_bo->cpu_addr + cur;
    return 0;
}

static int nv_create_channel(kiln_nv_gpu *nv, uint64_t gpfifo_off,
                             uint32_t engine_class, struct nv_channel *ch) {
    memset(ch, 0, sizeof(*ch));
    int rc = nv_alloc_internal(nv, 64ULL << 10, 0, 1, 0, 0, 0, &ch->notifier);
    if (rc) return rc;

    if (g_nv.driver_major >= 600u) {
        struct kiln_nv_channel_alloc_params_r610 cp610;
        memset(&cp610, 0, sizeof(cp610));
        cp610.hObjectError = ch->notifier->hMemory;
        cp610.hObjectBuffer = nv->gpfifo_bo->hMemory;
        cp610.gpFifoOffset = nv->gpfifo_bo->va + gpfifo_off;
        cp610.gpFifoEntries = NV_GPFIFO_ENTRIES;
        cp610.hContextShare = nv->hCtxShare;
        cp610.hUserdMemory[0] = nv->gpfifo_bo->hMemory;
        cp610.userdOffset[0] = gpfifo_off + NV_GPFIFO_RING_BYTES;
        rc = rm_alloc(nv->hChannelGroup, nv->gpfifo_class, &cp610, sizeof(cp610), 0, &ch->hChannel);
    } else {
        struct kiln_nv_channel_alloc_params cp;
        memset(&cp, 0, sizeof(cp));
        cp.hObjectError = ch->notifier->hMemory;
        cp.hObjectBuffer = nv->gpfifo_bo->hMemory;
        cp.gpFifoOffset = nv->gpfifo_bo->va + gpfifo_off;
        cp.gpFifoEntries = NV_GPFIFO_ENTRIES;
        cp.hContextShare = nv->hCtxShare;
        cp.hUserdMemory[0] = nv->gpfifo_bo->hMemory;
        cp.userdOffset[0] = gpfifo_off + NV_GPFIFO_RING_BYTES;
        rc = rm_alloc(nv->hChannelGroup, nv->gpfifo_class, &cp, sizeof(cp), 0, &ch->hChannel);
        if (rc) {
            struct kiln_nv_channel_alloc_params_r610 cp610;
            memset(&cp610, 0, sizeof(cp610));
            cp610.hObjectError = ch->notifier->hMemory;
            cp610.hObjectBuffer = nv->gpfifo_bo->hMemory;
            cp610.gpFifoOffset = nv->gpfifo_bo->va + gpfifo_off;
            cp610.gpFifoEntries = NV_GPFIFO_ENTRIES;
            cp610.hContextShare = nv->hCtxShare;
            cp610.hUserdMemory[0] = nv->gpfifo_bo->hMemory;
            cp610.userdOffset[0] = gpfifo_off + NV_GPFIFO_RING_BYTES;
            rc = rm_alloc(nv->hChannelGroup, nv->gpfifo_class, &cp610, sizeof(cp610), 0, &ch->hChannel);
        }
    }
    if (rc) { kiln_nv_buffer_free(ch->notifier); ch->notifier = NULL; return rc; }

    rc = rm_alloc(ch->hChannel, engine_class, NULL, 0, 0, &ch->hEngine);
    if (rc) {
        rm_free(nv->hChannelGroup, ch->hChannel);
        kiln_nv_buffer_free(ch->notifier);
        memset(ch, 0, sizeof(*ch));
        return rc;
    }

    struct kiln_nvc36f_work_submit_token_params tok;
    tok.workSubmitToken = 0xFFFFFFFFu;
    rc = rm_control(ch->hChannel, KILN_NVC36F_CTRL_CMD_GET_WORK_SUBMIT_TOKEN, &tok, sizeof(tok));
    if (rc) {
        rm_free(ch->hChannel, ch->hEngine);
        rm_free(nv->hChannelGroup, ch->hChannel);
        kiln_nv_buffer_free(ch->notifier);
        memset(ch, 0, sizeof(*ch));
        return rc;
    }
    ch->work_submit_token = tok.workSubmitToken;

    struct kiln_uvm_register_channel_params urc;
    memset(&urc, 0, sizeof(urc));
    urc.gpuUuid = nv->uuid;
    urc.rmCtrlFd = g_nv.fd_ctl;
    urc.hClient = g_nv.root;
    urc.hChannel = ch->hChannel;
    urc.base = alloc_uvm_va(0x4000000ULL, 4096ULL, 1);
    urc.length = 0x4000000ULL;
    rc = uvm_ioctl(g_nv.fd_uvm, KILN_UVM_REGISTER_CHANNEL, &urc);
    if (rc || urc.rmStatus != KILN_NV_OK) {
        if (nv_debug_enabled())
            fprintf(stderr, "[kiln-nv] UVM_REGISTER_CHANNEL(engine=0x%x) rc=%d rmStatus=0x%x\n",
                    engine_class, rc, urc.rmStatus);
        rm_free(ch->hChannel, ch->hEngine);
        rm_free(nv->hChannelGroup, ch->hChannel);
        kiln_nv_buffer_free(ch->notifier);
        memset(ch, 0, sizeof(*ch));
        return rc ? rc : -EIO;
    }

    uint8_t *base_cpu = (uint8_t *)nv->gpfifo_bo->cpu_addr + gpfifo_off;
    ch->ring_cpu = (uint64_t *)base_cpu;
    ch->gpput_cpu = (volatile uint32_t *)(base_cpu + NV_GPFIFO_RING_BYTES + KILN_NV_USERD_GPPUT_OFF);
    ch->uvm_registered = 1;
    return 0;
}

static int nv_ensure_channels(kiln_nv_gpu *nv) {
    if (nv->channels_ready) return 0;

    int rc = nv_alloc_internal(nv, 2u * NV_CHANNEL_STRIDE, nv->is_unified_mem,
                               0, 1, 1, KILN_NVOS33_FLAGS_CACHE_WRITECOMBINED,
                               &nv->gpfifo_bo);
    if (rc) {
        rc = nv_alloc_internal(nv, 2u * NV_CHANNEL_STRIDE, 1, 0, 1, 0, 0, &nv->gpfifo_bo);
        if (rc) return rc;
    }

    rc = nv_alloc_internal(nv, NV_SCRATCH_RING_BYTES, nv->is_unified_mem, 0, 1, 1,
                           KILN_NVOS33_FLAGS_CACHE_WRITECOMBINED, &nv->scratch_bo);
    if (rc) {
        rc = nv_alloc_internal(nv, NV_SCRATCH_RING_BYTES, 1, 0, 1, 0, 0, &nv->scratch_bo);
        if (rc) return rc;
    }

    rc = nv_alloc_internal(nv, 4096u, 1, 0, 1, 0, 0, &nv->sem_bo);
    if (rc) return rc;
    memset(nv->sem_bo->cpu_addr, 0, 4096u);

    rc = nv_create_channel(nv, 0u, nv->compute_class, &nv->compute_ch);
    if (rc) return rc;
    rc = nv_create_channel(nv, NV_CHANNEL_STRIDE, nv->dma_class, &nv->copy_ch);
    if (rc) return rc;

    struct kiln_nva06c_gpfifo_schedule_params sched;
    memset(&sched, 0, sizeof(sched));
    sched.bEnable = 1u;
    rc = rm_control(nv->hChannelGroup, KILN_NVA06C_CTRL_CMD_GPFIFO_SCHEDULE, &sched, sizeof(sched));
    if (rc) return rc;

    /* Initialize COMPUTE subchannel 1 (SET_OBJECT + local/shared windows) */
    uint64_t pb_va = 0;
    void *pb_cpu = NULL;
    rc = nv_scratch_alloc(nv, 256u, 256u, &pb_va, &pb_cpu);
    if (rc) return rc;
    uint32_t *pb = (uint32_t *)pb_cpu;
    size_t n = 0;
    pb[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_COMPUTE, KILN_NV_COMP_SET_OBJECT, 1u);
    pb[n++] = nv->compute_class;
    pb[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_COMPUTE, KILN_NV_COMP_SET_LOCAL_MEM_WINDOW_A, 2u);
    pb[n++] = (uint32_t)(KILN_NV_LOCAL_MEM_WINDOW >> 32);
    pb[n++] = (uint32_t)(KILN_NV_LOCAL_MEM_WINDOW & 0xFFFFFFFFULL);
    pb[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_COMPUTE, KILN_NV_COMP_SET_SHARED_MEM_WINDOW_A, 2u);
    pb[n++] = (uint32_t)(KILN_NV_SHARED_MEM_WINDOW >> 32);
    pb[n++] = (uint32_t)(KILN_NV_SHARED_MEM_WINDOW & 0xFFFFFFFFULL);
    uint64_t init_comp_sem = nv->compute_timeline + 1u;
    int rsem = kiln_nv_pb_host_sem_release(pb + n, 64u - n, nv->sem_bo->va, init_comp_sem);
    if (rsem < 0) return rsem;
    n += (size_t)rsem;
    nv->compute_timeline = init_comp_sem;
    nv_scratch_record_compute(nv, init_comp_sem);
    nv_ring_submit(nv, &nv->compute_ch, pb_va, (uint32_t)n);
    rc = nv_sem_wait64((volatile uint64_t *)nv->sem_bo->cpu_addr, nv->compute_timeline, NV_DEFAULT_WAIT_MS);
    if (rc) return rc;

    /* Initialize COPY subchannel 4 (SET_OBJECT) */
    rc = nv_scratch_alloc(nv, 256u, 256u, &pb_va, &pb_cpu);
    if (rc) return rc;
    pb = (uint32_t *)pb_cpu;
    n = 0;
    pb[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_DMA, KILN_NV_COMP_SET_OBJECT, 1u);
    pb[n++] = nv->dma_class;
    uint64_t init_copy_sem = nv->copy_timeline + 1u;
    rsem = kiln_nv_pb_host_sem_release(pb + n, 64u - n, nv->sem_bo->va + 8u, init_copy_sem);
    if (rsem < 0) return rsem;
    n += (size_t)rsem;
    nv->copy_timeline = init_copy_sem;
    nv_scratch_record_copy(nv, init_copy_sem);
    nv_ring_submit(nv, &nv->copy_ch, pb_va, (uint32_t)n);
    rc = nv_sem_wait64((volatile uint64_t *)((uint8_t *)nv->sem_bo->cpu_addr + 8u),
                       nv->copy_timeline, NV_DEFAULT_WAIT_MS);
    if (rc) return rc;

    nv->channels_ready = 1;
    /* Boost GPU clocks & PCIe link from idle P8/Gen1 to P0/Gen5 on first active
     * compute/DMA channel creation (keeps passive telemetry like kiln-smi idle). */
    struct kiln_nv2080_perf_boost_params pb_boost;
    memset(&pb_boost, 0, sizeof(pb_boost));
    pb_boost.flags = KILN_NV_PERF_BOOST_CMD_BOOST_TO_MAX | KILN_NV_PERF_BOOST_CUDA_YES;
    pb_boost.duration = KILN_NV_PERF_BOOST_DURATION_INFINITE;
    if (rm_control(nv->hSubdevice, KILN_NV2080_CTRL_CMD_PERF_BOOST,
                   &pb_boost, sizeof(pb_boost)) == 0) {
        nv->perf_boosted = 1;
    }
    return 0;
}

static int nv_ensure_local_mem(kiln_nv_gpu *nv, uint32_t slm_bytes) {
    uint32_t per_warp = (uint32_t)align_up_u64((uint64_t)slm_bytes * 32ULL, 0x200ULL);
    uint32_t warps_per_sm = nv->max_warps_per_sm ? nv->max_warps_per_sm : 64u;
    uint32_t sm_per_tpc = nv->sm_per_tpc ? nv->sm_per_tpc : 2u;
    uint32_t tpc_per_gpc = nv->tpc_per_gpc ? nv->tpc_per_gpc : 8u;
    uint32_t gpcs = nv->num_gpcs ? nv->num_gpcs : 6u;
    uint32_t per_tpc = (uint32_t)align_up_u64((uint64_t)per_warp * warps_per_sm * sm_per_tpc, 0x8000ULL);
    if (nv->local_mem_bo && nv->local_mem_per_tpc >= per_tpc) return 0;

    if (nv->local_mem_bo) {
        (void)kiln_nv_wait_idle(nv, NV_DEFAULT_WAIT_MS);
        kiln_nv_buffer_free(nv->local_mem_bo);
        nv->local_mem_bo = NULL;
    }
    uint64_t total = (uint64_t)per_tpc * tpc_per_gpc * gpcs;
    int rc = nv_alloc_internal(nv, total, nv->is_unified_mem, 0, 0, 0, 0, &nv->local_mem_bo);
    if (rc) return rc;
    nv->local_mem_per_tpc = per_tpc;

    uint64_t pb_va = 0;
    void *pb_cpu = NULL;
    rc = nv_scratch_alloc(nv, 256u, 256u, &pb_va, &pb_cpu);
    if (rc) return rc;
    uint32_t *pb = (uint32_t *)pb_cpu;
    size_t n = 0;
    pb[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_COMPUTE, KILN_NV_COMP_SET_LOCAL_MEM_A, 2u);
    pb[n++] = (uint32_t)(nv->local_mem_bo->va >> 32);
    pb[n++] = (uint32_t)(nv->local_mem_bo->va & 0xFFFFFFFFULL);
    pb[n++] = KILN_NV_METHOD_HDR(KILN_NV_SUBCH_COMPUTE, KILN_NV_COMP_SET_LOCAL_MEM_NON_THROT_A, 3u);
    pb[n++] = 0u;
    pb[n++] = per_tpc;
    pb[n++] = 0xFFu;
    uint64_t next_sem = nv->compute_timeline + 1u;
    int rsem = kiln_nv_pb_host_sem_release(pb + n, 64u - n, nv->sem_bo->va, next_sem);
    if (rsem < 0) return rsem;
    n += (size_t)rsem;
    nv->compute_timeline = next_sem;
    nv_scratch_record_compute(nv, next_sem);
    nv_ring_submit(nv, &nv->compute_ch, pb_va, (uint32_t)n);
    return 0;
}

/* ---- Enumeration, Open, Close, Telemetry ------------------------------- */

int kiln_nv_enumerate(char (*paths)[64], uint32_t max_count, uint32_t *out_count) {
    if (!out_count) return -EINVAL;
    *out_count = 0u;
    if (nv_global_init() != 0) return -ENOENT;
    uint32_t found = 0;
    for (uint32_t i = 0; i < KILN_NV_MAX_CARDS; ++i) {
        if (!g_nv.cards[i].valid) continue;
        char dev_path[64];
        snprintf(dev_path, sizeof(dev_path), "/dev/nvidia%u", g_nv.cards[i].minor_number);
        if (access(dev_path, R_OK | W_OK) != 0) continue;
        if (paths && found < max_count) {
            snprintf(paths[found], 64u, "%s", dev_path);
        }
        ++found;
    }
    *out_count = found;
    return found > 0u ? 0 : -ENOENT;
}

static uint32_t decode_sm_decimal(uint32_t raw_sm, uint32_t pci_dev_id, uint32_t compute_cls) {
    if (pci_dev_id == KILN_NV_PCI_DEV_GB10_SPARK) return 121u;
    if (raw_sm == 0xA04u || compute_cls == KILN_BLACKWELL_COMPUTE_B) return 120u;
    if (raw_sm == 0xA00u || compute_cls == KILN_BLACKWELL_COMPUTE_A) return 100u;
    uint32_t maj = (raw_sm >> 8) & 0xFFu;
    uint32_t min = raw_sm & 0xFFu;
    if (min > 0xFu) min >>= 4;
    if (maj >= 7u && maj <= 15u) return maj * 10u + min;
    return 121u;
}

static uint64_t read_meminfo_bytes(const char *key) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return 0;
    char line[128];
    size_t klen = strlen(key);
    uint64_t val = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, key, klen) == 0) {
            unsigned long long kb = 0;
            if (sscanf(line + klen, "%llu", &kb) == 1) val = (uint64_t)kb * 1024ULL;
            break;
        }
    }
    fclose(f);
    return val;
}

int kiln_nv_open(const char *path, kiln_nv_gpu **out_gpu) {
    if (!out_gpu) return -EINVAL;
    *out_gpu = NULL;
    int rc = nv_global_init();
    if (rc) return rc;
    if (g_nv.card_count == 0u) return -ENODEV;

    int target_minor = -1;
    if (path) {
        if (strncmp(path, "/dev/nvidia", 11) == 0 && path[11] >= '0' && path[11] <= '9') {
            target_minor = atoi(path + 11);
        } else if (strncmp(path, "nv:", 3) == 0) {
            target_minor = atoi(path + 3);
        } else {
            return -EINVAL;
        }
    }

    int card_idx = -1;
    for (uint32_t i = 0; i < KILN_NV_MAX_CARDS; ++i) {
        if (!g_nv.cards[i].valid) continue;
        if (target_minor < 0) {
            char dev_path[64];
            snprintf(dev_path, sizeof(dev_path), "/dev/nvidia%u", g_nv.cards[i].minor_number);
            if (access(dev_path, R_OK | W_OK) != 0) continue;
            card_idx = (int)i;
            break;
        }
        if ((int)g_nv.cards[i].minor_number == target_minor) {
            card_idx = (int)i;
            break;
        }
    }
    if (card_idx < 0) return -ENODEV;

    kiln_nv_gpu *nv = calloc(1, sizeof(*nv));
    if (!nv) return -ENOMEM;
    nv->fd_dev = -1;
    nv->card_index = (uint32_t)card_idx;
    nv->minor_number = g_nv.cards[card_idx].minor_number;
    nv->gpu_id = g_nv.cards[card_idx].gpu_id;
    nv->pci_info = g_nv.cards[card_idx].pci_info;

    nv->fd_dev = open_gpu_fd(nv->minor_number);
    if (nv->fd_dev < 0) { rc = nv->fd_dev; goto fail; }

    struct kiln_nv0000_gpu_id_info_v2_params idp;
    memset(&idp, 0, sizeof(idp));
    idp.gpuId = nv->gpu_id;
    rc = rm_control(g_nv.root, KILN_NV0000_CTRL_CMD_GPU_GET_ID_INFO_V2, &idp, sizeof(idp));
    if (rc) goto fail;
    nv->device_instance = idp.deviceInstance;

    struct kiln_nv0080_alloc_params dp;
    memset(&dp, 0, sizeof(dp));
    dp.deviceId = nv->device_instance;
    dp.hClientShare = g_nv.root;
    rc = rm_alloc(g_nv.root, KILN_NV01_DEVICE_0, &dp, sizeof(dp), 0, &nv->hDevice);
    if (rc) goto fail;

    struct kiln_nv2080_alloc_params sdp;
    memset(&sdp, 0, sizeof(sdp));
    rc = rm_alloc(nv->hDevice, KILN_NV20_SUBDEVICE_0, &sdp, sizeof(sdp), 0, &nv->hSubdevice);
    if (rc) goto fail;

    struct kiln_nv_mem_virtual_alloc_params vmp;
    memset(&vmp, 0, sizeof(vmp));
    vmp.limit = 0x1FFFFFFFFFFFFULL;
    rc = rm_alloc(nv->hDevice, KILN_NV01_MEMORY_VIRTUAL, &vmp, sizeof(vmp), 0, &nv->hVirtMem);
    if (rc) goto fail;

    /* Discover supported hardware classes dynamically */
    struct kiln_nv0080_classlist_params clp;
    memset(&clp, 0, sizeof(clp));
    rc = rm_control(nv->hDevice, KILN_NV0080_CTRL_CMD_GPU_GET_CLASSLIST, &clp, sizeof(clp));
    if (rc || clp.numClasses == 0u) { rc = rc ? rc : -ENOTSUP; goto fail; }
    uint32_t *classes = calloc(clp.numClasses, sizeof(uint32_t));
    if (!classes) { rc = -ENOMEM; goto fail; }
    clp.classList = (uint64_t)(uintptr_t)classes;
    rc = rm_control(nv->hDevice, KILN_NV0080_CTRL_CMD_GPU_GET_CLASSLIST, &clp, sizeof(clp));
    if (rc) { free(classes); goto fail; }

    static const uint32_t comp_pref[] = {
        KILN_BLACKWELL_COMPUTE_B, KILN_BLACKWELL_COMPUTE_A,
        KILN_HOPPER_COMPUTE_A, KILN_ADA_COMPUTE_A,
        KILN_AMPERE_COMPUTE_B, KILN_AMPERE_COMPUTE_A
    };
    static const uint32_t gpfifo_pref[] = {
        KILN_BLACKWELL_CHANNEL_GPFIFO_A, KILN_AMPERE_CHANNEL_GPFIFO_A
    };
    static const uint32_t dma_pref[] = {
        KILN_BLACKWELL_DMA_COPY_B, KILN_BLACKWELL_DMA_COPY_A,
        KILN_HOPPER_DMA_COPY_A, KILN_AMPERE_DMA_COPY_B, KILN_AMPERE_DMA_COPY_A
    };
    static const uint32_t um_pref[] = { KILN_HOPPER_USERMODE_A, KILN_TURING_USERMODE_A };

    for (size_t i = 0; i < sizeof(comp_pref) / sizeof(*comp_pref) && !nv->compute_class; ++i)
        for (uint32_t j = 0; j < clp.numClasses; ++j)
            if (classes[j] == comp_pref[i]) { nv->compute_class = comp_pref[i]; break; }
    for (size_t i = 0; i < sizeof(gpfifo_pref) / sizeof(*gpfifo_pref) && !nv->gpfifo_class; ++i)
        for (uint32_t j = 0; j < clp.numClasses; ++j)
            if (classes[j] == gpfifo_pref[i]) { nv->gpfifo_class = gpfifo_pref[i]; break; }
    for (size_t i = 0; i < sizeof(dma_pref) / sizeof(*dma_pref) && !nv->dma_class; ++i)
        for (uint32_t j = 0; j < clp.numClasses; ++j)
            if (classes[j] == dma_pref[i]) { nv->dma_class = dma_pref[i]; break; }
    for (size_t i = 0; i < sizeof(um_pref) / sizeof(*um_pref) && !nv->usermode_class; ++i)
        for (uint32_t j = 0; j < clp.numClasses; ++j)
            if (classes[j] == um_pref[i]) { nv->usermode_class = um_pref[i]; break; }
    free(classes);

    if (!nv->compute_class || !nv->gpfifo_class || !nv->dma_class || !nv->usermode_class) {
        rc = -ENOTSUP;
        goto fail;
    }
    nv->qmd_version = (nv->compute_class >= KILN_BLACKWELL_COMPUTE_A) ? 5u : 3u;

    /* Map BAR0 usermode doorbell page */
    rc = rm_alloc(nv->hSubdevice, nv->usermode_class, NULL, 0, 0, &nv->hUsermode);
    if (rc) goto fail;
    nv->usermode_mmio_sz = 0x10000u;
    void *mmio_ptr = NULL;
    rc = gpu_mmap_object(nv, nv->hUsermode, nv->usermode_mmio_sz, 0, 0, 0, &mmio_ptr);
    if (rc) goto fail;
    nv->usermode_mmio = (volatile uint32_t *)mmio_ptr;

    /* Allocate VASpace & register GPU with UVM */
    struct kiln_nv_vaspace_alloc_params vasp;
    memset(&vasp, 0, sizeof(vasp));
    vasp.vaBase = 0x1000ULL;
    vasp.vaSize = 0x1FFFFFB000000ULL;
    vasp.flags = KILN_NV_VASPACE_FLAG_ENABLE_PAGE_FAULTING |
                 KILN_NV_VASPACE_FLAG_EXTERNALLY_OWNED;
    rc = rm_alloc(nv->hDevice, KILN_FERMI_VASPACE_A, &vasp, sizeof(vasp), 0, &nv->hVaSpace);
    if (rc) goto fail;

    struct kiln_nv2080_gid_info_params gid;
    memset(&gid, 0, sizeof(gid));
    gid.flags = KILN_NV2080_GID_FORMAT_BINARY;
    gid.length = 16u;
    rc = rm_control(nv->hSubdevice, KILN_NV2080_CTRL_CMD_GPU_GET_GID_INFO, &gid, sizeof(gid));
    if (rc) goto fail;
    memcpy(nv->uuid.uuid, gid.data, 16u);

    struct kiln_uvm_register_gpu_params rgpu;
    memset(&rgpu, 0, sizeof(rgpu));
    rgpu.gpu_uuid = nv->uuid;
    rgpu.rmCtrlFd = -1;
    rc = uvm_ioctl(g_nv.fd_uvm, KILN_UVM_REGISTER_GPU, &rgpu);
    if (rc || rgpu.rmStatus != KILN_NV_OK) { rc = rc ? rc : -EIO; goto fail; }
    nv->uvm_gpu_registered = 1;

    struct kiln_uvm_register_gpu_vaspace_params rvas;
    memset(&rvas, 0, sizeof(rvas));
    rvas.gpuUuid = nv->uuid;
    rvas.rmCtrlFd = g_nv.fd_ctl;
    rvas.hClient = g_nv.root;
    rvas.hVaSpace = nv->hVaSpace;
    rc = uvm_ioctl(g_nv.fd_uvm, KILN_UVM_REGISTER_GPU_VASPACE, &rvas);
    if (rc || rvas.rmStatus != KILN_NV_OK) { rc = rc ? rc : -EIO; goto fail; }
    nv->uvm_vaspace_registered = 1;

    /* Channel group + async context share */
    struct kiln_nv_chan_group_alloc_params cgp;
    memset(&cgp, 0, sizeof(cgp));
    cgp.engineType = KILN_NV2080_ENGINE_TYPE_GRAPHICS;
    rc = rm_alloc(nv->hDevice, KILN_KEPLER_CHANNEL_GROUP_A, &cgp, sizeof(cgp), 0, &nv->hChannelGroup);
    if (rc) goto fail;

    struct kiln_nv_ctxshare_alloc_params csp;
    memset(&csp, 0, sizeof(csp));
    csp.hVASpace = nv->hVaSpace;
    csp.flags = KILN_NV_CTXSHARE_FLAG_SUBCONTEXT_ASYNC;
    rc = rm_alloc(nv->hChannelGroup, KILN_FERMI_CONTEXT_SHARE_A, &csp, sizeof(csp), 0, &nv->hCtxShare);
    if (rc) goto fail;

    /* Query GPU name, SM topology, and Zero-FB unified memory status */
    struct kiln_nv2080_name_string_params nsp;
    memset(&nsp, 0, sizeof(nsp));
    if (rm_control(nv->hSubdevice, KILN_NV2080_CTRL_CMD_GPU_GET_NAME_STRING, &nsp, sizeof(nsp)) == 0) {
        nsp.ascii[KILN_NV_GPU_NAME_MAX - 1u] = '\0';
        snprintf(nv->name, sizeof(nv->name), "%s", (const char *)nsp.ascii);
    } else if (nv->pci_info.device_id == KILN_NV_PCI_DEV_GB10_SPARK) {
        snprintf(nv->name, sizeof(nv->name), "NVIDIA GB10");
    } else {
        snprintf(nv->name, sizeof(nv->name), "NVIDIA GPU %04x", nv->pci_info.device_id);
    }

    struct kiln_nv_ctrl_info_entry gr_entries[6] = {
        { KILN_NV_GR_INFO_LITTER_NUM_GPCS, 0 },
        { KILN_NV_GR_INFO_LITTER_NUM_TPC_PER_GPC, 0 },
        { KILN_NV_GR_INFO_LITTER_NUM_SM_PER_TPC, 0 },
        { KILN_NV_GR_INFO_MAX_WARPS_PER_SM, 0 },
        { KILN_NV_GR_INFO_SM_VERSION, 0 },
        { KILN_NV_GR_INFO_SHADER_PIPE_SUB_COUNT, 0 }
    };
    struct kiln_nv2080_gr_get_info_params grp;
    memset(&grp, 0, sizeof(grp));
    grp.grInfoListSize = 6u;
    grp.grInfoList = (uint64_t)(uintptr_t)gr_entries;
    if (rm_control(nv->hSubdevice, KILN_NV2080_CTRL_CMD_GR_GET_INFO, &grp, sizeof(grp)) == 0) {
        nv->num_gpcs = gr_entries[0].data;
        nv->tpc_per_gpc = gr_entries[1].data;
        nv->sm_per_tpc = gr_entries[2].data;
        nv->max_warps_per_sm = gr_entries[3].data;
        nv->raw_sm_version = gr_entries[4].data;
        uint32_t tpcs = gr_entries[5].data;
        if (nv_debug_enabled()) {
            fprintf(stderr, "[kiln-nv] gr_info: gpcs=%u tpc_per_gpc=%u sm_per_tpc=%u warps=%u raw_sm=0x%x pipe_cnt=%u\n",
                    nv->num_gpcs, nv->tpc_per_gpc, nv->sm_per_tpc,
                    nv->max_warps_per_sm, nv->raw_sm_version, tpcs);
        }
        nv->compute_units = tpcs && nv->sm_per_tpc ? (tpcs * nv->sm_per_tpc)
                                                   : (nv->num_gpcs * nv->tpc_per_gpc * nv->sm_per_tpc);
    }
    nv->sm_version = decode_sm_decimal(nv->raw_sm_version, nv->pci_info.device_id, nv->compute_class);

    struct kiln_nv2080_fb_get_info_v2_params fbp;
    memset(&fbp, 0, sizeof(fbp));
    fbp.fbInfoListSize = 1u;
    fbp.fbInfoList[0].index = KILN_NV_FB_INFO_IS_ZERO_FB;
    if (rm_control(nv->hSubdevice, KILN_NV2080_CTRL_CMD_FB_GET_INFO_V2, &fbp, sizeof(fbp)) == 0 &&
        fbp.fbInfoList[0].data != 0u) {
        nv->is_unified_mem = 1;
    }
    if (nv->pci_info.device_id == KILN_NV_PCI_DEV_GB10_SPARK) {
        nv->is_unified_mem = 1;
        if (nv->compute_units == 0u) nv->compute_units = 48u;
    }

    *out_gpu = nv;
    return 0;

fail:
    kiln_nv_close(nv);
    return rc;
}

void kiln_nv_close(kiln_nv_gpu *nv) {
    if (!nv) return;
    if (nv->channels_ready) {
        (void)kiln_nv_wait_idle(nv, 2000u);
    }
    if (nv->perf_boosted && nv->hSubdevice) {
        struct kiln_nv2080_perf_boost_params pb_clear;
        memset(&pb_clear, 0, sizeof(pb_clear));
        pb_clear.flags = KILN_NV_PERF_BOOST_CMD_CLEAR | KILN_NV_PERF_BOOST_CUDA_YES;
        pb_clear.duration = 0u;
        (void)rm_control(nv->hSubdevice, KILN_NV2080_CTRL_CMD_PERF_BOOST,
                         &pb_clear, sizeof(pb_clear));
        nv->perf_boosted = 0;
    }
    if (nv->compute_ch.uvm_registered && g_nv.fd_uvm >= 0) {
        struct kiln_uvm_unregister_channel_params uc = {
            .hClient = g_nv.root, .hChannel = nv->compute_ch.hChannel, .rmStatus = 0
        };
        (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_UNREGISTER_CHANNEL, &uc);
    }
    if (nv->copy_ch.uvm_registered && g_nv.fd_uvm >= 0) {
        struct kiln_uvm_unregister_channel_params uc = {
            .hClient = g_nv.root, .hChannel = nv->copy_ch.hChannel, .rmStatus = 0
        };
        (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_UNREGISTER_CHANNEL, &uc);
    }
    if (nv->compute_ch.hEngine) rm_free(nv->compute_ch.hChannel, nv->compute_ch.hEngine);
    if (nv->compute_ch.hChannel) rm_free(nv->hChannelGroup, nv->compute_ch.hChannel);
    if (nv->compute_ch.notifier) kiln_nv_buffer_free(nv->compute_ch.notifier);
    if (nv->copy_ch.hEngine) rm_free(nv->copy_ch.hChannel, nv->copy_ch.hEngine);
    if (nv->copy_ch.hChannel) rm_free(nv->hChannelGroup, nv->copy_ch.hChannel);
    if (nv->copy_ch.notifier) kiln_nv_buffer_free(nv->copy_ch.notifier);

    if (nv->local_mem_bo) kiln_nv_buffer_free(nv->local_mem_bo);
    if (nv->sem_bo) kiln_nv_buffer_free(nv->sem_bo);
    if (nv->scratch_bo) kiln_nv_buffer_free(nv->scratch_bo);
    if (nv->gpfifo_bo) kiln_nv_buffer_free(nv->gpfifo_bo);

    if (nv->hCtxShare) rm_free(nv->hChannelGroup, nv->hCtxShare);
    if (nv->hChannelGroup) rm_free(nv->hDevice, nv->hChannelGroup);
    if (nv->usermode_mmio) munmap((void *)nv->usermode_mmio, nv->usermode_mmio_sz);
    if (nv->hUsermode) rm_free(nv->hSubdevice, nv->hUsermode);
    if (nv->uvm_vaspace_registered && g_nv.fd_uvm >= 0) {
        struct kiln_uvm_unregister_gpu_vaspace_params uvas;
        memset(&uvas, 0, sizeof(uvas));
        uvas.gpuUuid = nv->uuid;
        (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_UNREGISTER_GPU_VASPACE, &uvas);
    }
    if (nv->uvm_gpu_registered && g_nv.fd_uvm >= 0) {
        struct kiln_uvm_unregister_gpu_params ugpu;
        memset(&ugpu, 0, sizeof(ugpu));
        ugpu.gpu_uuid = nv->uuid;
        (void)uvm_ioctl(g_nv.fd_uvm, KILN_UVM_UNREGISTER_GPU, &ugpu);
    }
    if (nv->hVaSpace) rm_free(nv->hDevice, nv->hVaSpace);
    if (nv->hVirtMem) rm_free(nv->hDevice, nv->hVirtMem);
    if (nv->hSubdevice) rm_free(nv->hDevice, nv->hSubdevice);
    if (nv->hDevice) rm_free(g_nv.root, nv->hDevice);
    if (nv->fd_dev >= 0) close(nv->fd_dev);
    free(nv);
}

int kiln_nv_fd(const kiln_nv_gpu *nv) { return nv ? nv->fd_dev : -EINVAL; }
uint32_t kiln_nv_sm_version(const kiln_nv_gpu *nv) { return nv ? nv->sm_version : 0u; }
int kiln_nv_is_unified_memory(const kiln_nv_gpu *nv) { return nv ? nv->is_unified_mem : 0; }

int kiln_nv_get_name(const kiln_nv_gpu *nv, char *buf, size_t buf_size) {
    if (!nv || !buf || buf_size == 0u) return -EINVAL;
    snprintf(buf, buf_size, "%s", nv->name);
    return 0;
}

int kiln_nv_get_driver_version(const kiln_nv_gpu *nv, char *buf, size_t buf_size) {
    if (!nv || !buf || buf_size == 0u) return -EINVAL;
    snprintf(buf, buf_size, "%s", g_nv.driver_version);
    return 0;
}

int kiln_nv_get_uuid(const kiln_nv_gpu *nv, uint8_t out_uuid[16]) {
    if (!nv || !out_uuid) return -EINVAL;
    memcpy(out_uuid, nv->uuid.uuid, 16u);
    return 0;
}

int kiln_nv_get_identity(const kiln_nv_gpu *nv, struct kiln_gpu_identity *out) {
    if (!nv || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->pci_vendor_id = nv->pci_info.vendor_id ? nv->pci_info.vendor_id : KILN_NV_PCI_VENDOR_ID;
    out->pci_device_id = nv->pci_info.device_id;
    out->drm_major = g_nv.driver_major;
    out->drm_minor = nv->sm_version;
    out->asic_id = nv->sm_version;
    out->family_id = nv->compute_class;
    out->compute_units = nv->compute_units;
    out->shader_engines = nv->num_gpcs;
    return 0;
}

int kiln_nv_get_memory(kiln_nv_gpu *nv, struct kiln_gpu_memory *out) {
    if (!nv || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));

    struct kiln_nv2080_fb_get_info_v2_params fbp;
    memset(&fbp, 0, sizeof(fbp));
    fbp.fbInfoListSize = 3u;
    fbp.fbInfoList[0].index = KILN_NV_FB_INFO_HEAP_SIZE;
    fbp.fbInfoList[1].index = KILN_NV_FB_INFO_HEAP_FREE;
    fbp.fbInfoList[2].index = KILN_NV_FB_INFO_TOTAL_RAM_SIZE;
    if (rm_control(nv->hSubdevice, KILN_NV2080_CTRL_CMD_FB_GET_INFO_V2, &fbp, sizeof(fbp)) == 0) {
        uint64_t heap_total = (uint64_t)fbp.fbInfoList[0].data * 1024ULL;
        uint64_t heap_free  = (uint64_t)fbp.fbInfoList[1].data * 1024ULL;
        uint64_t total_ram  = (uint64_t)fbp.fbInfoList[2].data * 1024ULL;
        out->vram_total = total_ram ? total_ram : heap_total;
        out->vram_used = (heap_total >= heap_free) ? (heap_total - heap_free) : 0ULL;
        out->visible_vram_total = out->vram_total;
    }

    uint64_t sys_total = read_meminfo_bytes("MemTotal:");
    uint64_t sys_avail = read_meminfo_bytes("MemAvailable:");
    out->gtt_total = sys_total;
    out->gtt_used = (sys_total >= sys_avail) ? (sys_total - sys_avail) : 0ULL;
    if (nv->is_unified_mem && out->vram_total == 0ULL) {
        out->vram_total = sys_total;
        out->vram_used = out->gtt_used;
        out->visible_vram_total = sys_total;
    }
    return 0;
}

/* ---- Copy Engine DMA Copy & Constant Fill ------------------------------ */

int kiln_nv_copy_async(kiln_nv_gpu *nv, uint64_t dst_va, uint64_t src_va, uint64_t bytes) {
    if (!nv || !dst_va || !src_va) return -EINVAL;
    if (bytes == 0ULL) return 0;
    int rc = nv_ensure_channels(nv);
    if (rc) return rc;

    uint64_t pb_va = 0;
    void *pb_cpu = NULL;
    rc = nv_scratch_alloc(nv, 1024u, 256u, &pb_va, &pb_cpu);
    if (rc) return rc;
    uint32_t *pb = (uint32_t *)pb_cpu;
    int n1 = kiln_nv_pb_dma_copy(pb, 200u, dst_va, src_va, bytes);
    if (n1 < 0) return n1;
    uint64_t next_copy = nv->copy_timeline + 1u;
    int n2 = kiln_nv_pb_host_sem_release(pb + n1, 256u - (size_t)n1,
                                         nv->sem_bo->va + 8u, next_copy);
    if (n2 < 0) return n2;
    nv->copy_timeline = next_copy;
    nv_scratch_record_copy(nv, next_copy);
    nv_ring_submit(nv, &nv->copy_ch, pb_va, (uint32_t)(n1 + n2));
    return 0;
}

int kiln_nv_copy(kiln_nv_gpu *nv, uint64_t dst_va, uint64_t src_va, uint64_t bytes) {
    int rc = kiln_nv_copy_async(nv, dst_va, src_va, bytes);
    if (rc) return rc;
    return nv_sem_wait64((volatile uint64_t *)((uint8_t *)nv->sem_bo->cpu_addr + 8u),
                         nv->copy_timeline, NV_DEFAULT_WAIT_MS);
}

int kiln_nv_fill(kiln_nv_gpu *nv, uint64_t dst_va, uint64_t bytes, uint32_t pattern) {
    if (!nv || !dst_va || (bytes & 3ULL) != 0ULL) return -EINVAL;
    if (bytes == 0ULL) return 0;
    int rc = nv_ensure_channels(nv);
    if (rc) return rc;

    uint64_t pb_va = 0;
    void *pb_cpu = NULL;
    rc = nv_scratch_alloc(nv, 1024u, 256u, &pb_va, &pb_cpu);
    if (rc) return rc;
    uint32_t *pb = (uint32_t *)pb_cpu;
    int n1 = kiln_nv_pb_dma_fill32(pb, 200u, dst_va, bytes, pattern);
    if (n1 < 0) return n1;
    uint64_t next_copy = nv->copy_timeline + 1u;
    int n2 = kiln_nv_pb_host_sem_release(pb + n1, 256u - (size_t)n1,
                                         nv->sem_bo->va + 8u, next_copy);
    if (n2 < 0) return n2;
    nv->copy_timeline = next_copy;
    nv_scratch_record_copy(nv, next_copy);
    nv_ring_submit(nv, &nv->copy_ch, pb_va, (uint32_t)(n1 + n2));
    return nv_sem_wait64((volatile uint64_t *)((uint8_t *)nv->sem_bo->cpu_addr + 8u),
                         nv->copy_timeline, NV_DEFAULT_WAIT_MS);
}

/* ---- Code Object Loading (CUBIN ELF64 or PTX -> CUBIN JIT) ------------- */

int kiln_nv_code_object_load(kiln_nv_gpu *nv, const void *image, uint64_t size,
                             kiln_nv_code_object **out_co) {
    if (!nv || !image || size == 0ULL || !out_co) return -EINVAL;
    *out_co = NULL;

    uint8_t *jit_cubin = NULL;
    size_t jit_sz = 0;
    const void *cubin_ptr = image;
    size_t cubin_sz = (size_t)size;

    if (kiln_nv_is_ptx(image, (size_t)size)) {
        char arch[32];
        if (nv->sm_version == 121u) snprintf(arch, sizeof(arch), "sm_121a");
        else if (nv->sm_version == 120u) snprintf(arch, sizeof(arch), "sm_120a");
        else snprintf(arch, sizeof(arch), "sm_%u", nv->sm_version ? nv->sm_version : 121u);
        char err_log[512];
        int jrc = kiln_nv_ptx_to_cubin((const char *)image, (size_t)size, arch,
                                       &jit_cubin, &jit_sz, err_log, sizeof(err_log));
        if (jrc && nv->sm_version >= 120u) {
            /* Retry without 'a' suffix if driver rejects arch-accelerated tag */
            snprintf(arch, sizeof(arch), "sm_%u", nv->sm_version);
            jrc = kiln_nv_ptx_to_cubin((const char *)image, (size_t)size, arch,
                                       &jit_cubin, &jit_sz, err_log, sizeof(err_log));
        }
        if (jrc) {
            if (nv_debug_enabled()) {
                fprintf(stderr, "[kiln-nv] PTX JIT failed (arch=%s, rc=%d): %s\n",
                        arch, jrc, err_log);
            }
            return jrc;
        }
        cubin_ptr = jit_cubin;
        cubin_sz = jit_sz;
    } else if (!kiln_nv_is_cubin(image, (size_t)size)) {
        return -ENOEXEC;
    }

    kiln_nv_code_object *co = calloc(1, sizeof(*co));
    if (!co) { free(jit_cubin); return -ENOMEM; }
    co->nv = nv;

    int rc = kiln_nv_cubin_parse(cubin_ptr, cubin_sz, &co->cubin);
    free(jit_cubin);
    if (rc) { free(co); return rc; }

    rc = nv_alloc_internal(nv, co->cubin.image_size, nv->is_unified_mem, 0, 1, 1,
                           KILN_NVOS33_FLAGS_CACHE_WRITECOMBINED, &co->image_bo);
    if (rc) {
        rc = nv_alloc_internal(nv, co->cubin.image_size, 1, 0, 1, 0, 0, &co->image_bo);
    }
    if (rc) { kiln_nv_cubin_free(&co->cubin); free(co); return rc; }

    memcpy(co->image_bo->cpu_addr, co->cubin.image, co->cubin.image_size);
    rc = kiln_nv_cubin_apply_relocs(&co->cubin, (uint8_t *)co->image_bo->cpu_addr, co->image_bo->va);
    if (rc) { kiln_nv_code_object_free(co); return rc; }

    *out_co = co;
    return 0;
}

void kiln_nv_code_object_free(kiln_nv_code_object *co) {
    if (!co) return;
    if (co->image_bo) kiln_nv_buffer_free(co->image_bo);
    kiln_nv_cubin_free(&co->cubin);
    free(co);
}

int kiln_nv_code_object_kernel_count(const kiln_nv_code_object *co) {
    return co ? (int)co->cubin.kernel_count : -EINVAL;
}

int kiln_nv_code_object_kernel_info(const kiln_nv_code_object *co, int index,
                                    struct kiln_gpu_kernel_info *out_info) {
    if (!co || !out_info || index < 0 || (uint32_t)index >= co->cubin.kernel_count)
        return -EINVAL;
    const struct kiln_nv_cubin_kernel *k = &co->cubin.kernels[index];
    memset(out_info, 0, sizeof(*out_info));
    snprintf(out_info->name, sizeof(out_info->name), "%s", k->name);
    out_info->code_offset = k->text_offset;
    out_info->kernarg_size = k->cbuf0_param_size;
    out_info->group_segment_size = k->shared_mem_bytes;
    out_info->private_segment_size = k->local_mem_bytes;
    out_info->vgpr_count = k->reg_count;
    out_info->wavefront_size = 32u;
    out_info->max_flat_workgroup_size = k->max_threads;
    return 0;
}

int kiln_nv_code_object_find_kernel(const kiln_nv_code_object *co, const char *name) {
    if (!co || !name) return -EINVAL;
    for (uint32_t i = 0; i < co->cubin.kernel_count; ++i) {
        if (strcmp(co->cubin.kernels[i].name, name) == 0) return (int)i;
    }
    return -ENOENT;
}

int kiln_nv_code_object_kernel_arg_count(const kiln_nv_code_object *co, int index) {
    if (!co || index < 0 || (uint32_t)index >= co->cubin.kernel_count) return -EINVAL;
    return (int)co->cubin.kernels[index].arg_count;
}

int kiln_nv_code_object_kernel_arg_info(const kiln_nv_code_object *co, int index,
                                        int arg_index, struct kiln_gpu_kernel_arg *out_info) {
    if (!co || !out_info || index < 0 || (uint32_t)index >= co->cubin.kernel_count) return -EINVAL;
    const struct kiln_nv_cubin_kernel *k = &co->cubin.kernels[index];
    if (arg_index < 0 || (uint32_t)arg_index >= k->arg_count) return -EINVAL;
    memset(out_info, 0, sizeof(*out_info));
    out_info->offset = k->args[arg_index].offset;
    out_info->size = k->args[arg_index].size;
    out_info->kind = (k->args[arg_index].size == 8u) ? KILN_GPU_ARG_GLOBAL_BUFFER
                                                     : KILN_GPU_ARG_BY_VALUE;
    return 0;
}

int kiln_nv_kernel_pack_kernarg(const kiln_nv_code_object *co, int index,
                                const struct kiln_gpu_kernel_arg_value *values,
                                uint32_t value_count, void *out, uint64_t out_size) {
    if (!co || !out || index < 0 || (uint32_t)index >= co->cubin.kernel_count) return -EINVAL;
    const struct kiln_nv_cubin_kernel *k = &co->cubin.kernels[index];
    if (out_size < k->cbuf0_param_size) return -ENOSPC;
    memset(out, 0, k->cbuf0_param_size);
    if (value_count < k->arg_count) return -EINVAL;
    for (uint32_t i = 0; i < k->arg_count; ++i) {
        const struct kiln_nv_cubin_arg *a = &k->args[i];
        if (a->offset + a->size > out_size) return -ENOSPC;
        if (values[i].buffer) {
            uint64_t va = kiln_gpu_buffer_address(values[i].buffer);
            if (a->size != 8u) return -EINVAL;
            memcpy((uint8_t *)out + a->offset, &va, 8u);
        } else if (values[i].data) {
            memcpy((uint8_t *)out + a->offset, values[i].data, a->size);
        } else {
            return -EINVAL;
        }
    }
    return 0;
}

/* ---- Kernel Launch & Hardware-Chained QMD Graph Replay ----------------- */

static int nv_populate_qmd_and_cbuf0(kiln_nv_gpu *nv, const kiln_nv_code_object *co,
                                     int kernel_index, const uint32_t grid[3],
                                     const uint32_t block[3], const void *kernarg,
                                     uint64_t cbuf0_va, void *cbuf0_cpu, uint32_t cbuf0_bytes,
                                     void *qmd_cpu, uint64_t sem_va, uint64_t sem_val) {
    const struct kiln_nv_cubin_kernel *k = &co->cubin.kernels[kernel_index];
    uint32_t cbuf_stack[1024] = {0};
    uint32_t *cbuf_dst = (cbuf0_bytes <= sizeof(cbuf_stack)) ? cbuf_stack : (uint32_t *)cbuf0_cpu;
    uint32_t param_off = kiln_nv_cbuf0_init(cbuf_dst, cbuf0_bytes / 4u,
                                            nv->qmd_version, k->cbuf0_param_offset);
    if (kernarg && k->cbuf0_param_size > 0u) {
        if (param_off + k->cbuf0_param_size > cbuf0_bytes) return -ENOSPC;
        memcpy((uint8_t *)cbuf_dst + param_off, kernarg, k->cbuf0_param_size);
    }
    if (cbuf_dst == cbuf_stack) {
        memcpy(cbuf0_cpu, cbuf_stack, cbuf0_bytes);
    }

    struct kiln_nv_qmd_desc qd;
    memset(&qd, 0, sizeof(qd));
    qd.qmd_version = nv->qmd_version;
    qd.sm_version = nv->sm_version;
    qd.program_addr = co->image_bo->va + k->text_offset;
    qd.program_size = k->text_size;
    qd.register_count = k->reg_count;
    qd.shared_mem_bytes = k->shared_mem_bytes ? k->shared_mem_bytes : 0x400u;
    qd.local_mem_bytes = k->local_mem_bytes;
    qd.barrier_count = 1u;
    for (int i = 0; i < 3; ++i) { qd.grid[i] = grid[i]; qd.block[i] = block[i]; }
    qd.cbuf_addr[0] = cbuf0_va;
    qd.cbuf_size[0] = cbuf0_bytes;
    for (uint32_t b = 1u; b < KILN_NV_MAX_CONSTBUFS; ++b) {
        if (k->cbuf_size[b] > 0u) {
            qd.cbuf_addr[b] = co->image_bo->va + k->cbuf_offset[b];
            qd.cbuf_size[b] = k->cbuf_size[b];
        }
    }
    qd.release_sem_addr = sem_va;
    qd.release_sem_payload = sem_val;
    uint32_t qmd_stack[NV_QMD_SLOT_STRIDE / 4u];
    int qsz = kiln_nv_qmd_build(&qd, qmd_stack, sizeof(qmd_stack));
    if (qsz < 0) return qsz;
    memcpy(qmd_cpu, qmd_stack, (size_t)qsz);
    return 0;
}

static int nv_graph_record(kiln_nv_graph *g, const kiln_nv_code_object *co,
                           const struct kiln_gpu_kernel *kernel) {
    if (g->failed) return -ENOMEM;
    const struct kiln_nv_cubin_kernel *k = &co->cubin.kernels[kernel->kernel_index];
    if (g->count >= g->capacity) {
        uint32_t ncap = g->capacity ? g->capacity * 2u : 64u;
        struct nv_graph_node *nn = realloc(g->nodes, ncap * sizeof(*nn));
        if (!nn) { g->failed = 1; return -ENOMEM; }
        g->nodes = nn;
        g->capacity = ncap;
    }
    uint32_t ka_sz = k->cbuf0_param_size;
    uint32_t ka_off = (uint32_t)align_up_u64(g->ka_used, 16u);
    if (ka_off + ka_sz > g->ka_cap) {
        uint64_t ncap = g->ka_cap ? g->ka_cap * 2ULL : 4096ULL;
        while (ncap < ka_off + ka_sz) ncap *= 2ULL;
        uint8_t *nb = realloc(g->ka_host, (size_t)ncap);
        if (!nb) { g->failed = 1; return -ENOMEM; }
        g->ka_host = nb;
        g->ka_cap = ncap;
    }
    if (ka_sz > 0u && kernel->kernarg) {
        memcpy(g->ka_host + ka_off, kernel->kernarg, ka_sz);
    }
    g->ka_used = (uint64_t)ka_off + ka_sz;

    struct nv_graph_node *nd = &g->nodes[g->count++];
    nd->co = co;
    nd->kernel_index = kernel->kernel_index;
    for (int i = 0; i < 3; ++i) {
        nd->grid[i] = kernel->grid_workgroups[i];
        nd->block[i] = kernel->workgroup_size[i];
    }
    nd->ka_offset = ka_off;
    nd->ka_size = ka_sz;
    return 0;
}

int kiln_nv_launch_kernel_async(kiln_nv_gpu *nv, const kiln_nv_code_object *co,
                                const struct kiln_gpu_kernel *kernel, int barrier) {
    if (!nv || !co || !kernel) return -EINVAL;
    if (kernel->kernel_index < 0 || (uint32_t)kernel->kernel_index >= co->cubin.kernel_count)
        return -EINVAL;
    int rc = nv_ensure_channels(nv);
    if (rc) return rc;

    const struct kiln_nv_cubin_kernel *k = &co->cubin.kernels[kernel->kernel_index];
    rc = nv_ensure_local_mem(nv, k->local_mem_bytes);
    if (rc) return rc;

    if (nv->capturing_graph) {
        rc = nv_graph_record(nv->capturing_graph, co, kernel);
        if (rc) return rc;
    }

    uint32_t min_cbuf = (nv->qmd_version >= 5u) ? (KILN_NV_BLACKWELL_CBUF0_DWORDS * 4u) : 0x160u;
    uint32_t need_cbuf = k->cbuf0_param_offset + k->cbuf0_param_size;
    if (need_cbuf < min_cbuf) need_cbuf = min_cbuf;
    uint32_t cbuf0_bytes = (uint32_t)align_up_u64(need_cbuf, KILN_NV_CBUF_ALIGN);
    uint64_t slot_bytes = (uint64_t)cbuf0_bytes + NV_QMD_SLOT_STRIDE + 256u;

    uint64_t slot_va = 0;
    void *slot_cpu = NULL;
    rc = nv_scratch_alloc(nv, slot_bytes, KILN_NV_CBUF_ALIGN, &slot_va, &slot_cpu);
    if (rc) return rc;

    uint64_t cbuf0_va = slot_va;
    void *cbuf0_cpu = slot_cpu;
    uint64_t qmd_va = slot_va + cbuf0_bytes;
    void *qmd_cpu = (uint8_t *)slot_cpu + cbuf0_bytes;
    uint64_t pb_va = qmd_va + NV_QMD_SLOT_STRIDE;
    void *pb_cpu = (uint8_t *)qmd_cpu + NV_QMD_SLOT_STRIDE;

    uint64_t next_sem = 0;
    uint64_t sem_va = 0;
    if (barrier != 0) {
        next_sem = nv->compute_timeline + 1u;
        sem_va = nv->sem_bo->va;
    }
    rc = nv_populate_qmd_and_cbuf0(nv, co, kernel->kernel_index,
                                   kernel->grid_workgroups, kernel->workgroup_size,
                                   kernel->kernarg, cbuf0_va, cbuf0_cpu, cbuf0_bytes,
                                   qmd_cpu, sem_va, next_sem);
    if (rc) return rc;

    uint32_t pb_stack[64];
    memset(pb_stack, 0, sizeof(pb_stack));
    int pb_dw = kiln_nv_pb_compute_launch(pb_stack, 64u, qmd_va, barrier != 0);
    if (pb_dw < 0) return pb_dw;
    memcpy(pb_cpu, pb_stack, (size_t)pb_dw * 4u);
    if (barrier != 0) {
        nv->compute_timeline = next_sem;
        nv->compute_needs_wfi_sem = 0;
        nv_scratch_record_compute(nv, next_sem);
    } else {
        nv->compute_needs_wfi_sem = 1;
        nv_scratch_record_compute(nv, nv->compute_timeline + 1u);
    }
    nv_ring_enqueue(nv, &nv->compute_ch, pb_va, (uint32_t)pb_dw);
    return 0;
}

static int nv_emit_compute_wfi_sem(kiln_nv_gpu *nv) {
    if (!nv->compute_needs_wfi_sem) return 0;
    uint64_t pb_va = 0;
    void *pb_cpu = NULL;
    int rc = nv_scratch_alloc(nv, 256u, 256u, &pb_va, &pb_cpu);
    if (rc) return rc;
    uint32_t pb_stack[32];
    memset(pb_stack, 0, sizeof(pb_stack));
    uint64_t next_sem = nv->compute_timeline + 1u;
    int pb_dw = kiln_nv_pb_host_sem_release(pb_stack, 32u, nv->sem_bo->va, next_sem);
    if (pb_dw < 0) return pb_dw;
    memcpy(pb_cpu, pb_stack, (size_t)pb_dw * 4u);
    nv->compute_timeline = next_sem;
    nv->compute_needs_wfi_sem = 0;
    nv_scratch_record_compute(nv, next_sem);
    nv_ring_enqueue(nv, &nv->compute_ch, pb_va, (uint32_t)pb_dw);
    return 0;
}

int kiln_nv_launch_kernel(kiln_nv_gpu *nv, const kiln_nv_code_object *co,
                          const struct kiln_gpu_kernel *kernel) {
    int rc = kiln_nv_launch_kernel_async(nv, co, kernel, 1);
    if (rc) return rc;
    nv_ring_kick(nv, &nv->compute_ch);
    return kiln_nv_wait_idle(nv, NV_DEFAULT_WAIT_MS);
}

int kiln_nv_flush(kiln_nv_gpu *nv) {
    if (!nv) return -EINVAL;
    if (nv->channels_ready) {
        if (nv->compute_needs_wfi_sem) {
            int rc = nv_emit_compute_wfi_sem(nv);
            if (rc) return rc;
        }
        nv_ring_kick(nv, &nv->compute_ch);
        nv_ring_kick(nv, &nv->copy_ch);
    }
    return 0;
}

int kiln_nv_wait_idle(kiln_nv_gpu *nv, uint32_t timeout_ms) {
    if (!nv) return -EINVAL;
    if (!nv->channels_ready) return 0;
    if (nv->compute_needs_wfi_sem) {
        int rc = nv_emit_compute_wfi_sem(nv);
        if (rc) return rc;
    }
    nv_ring_kick(nv, &nv->compute_ch);
    nv_ring_kick(nv, &nv->copy_ch);
    int rc = nv_sem_wait64((volatile uint64_t *)nv->sem_bo->cpu_addr,
                           nv->compute_timeline, timeout_ms);
    if (rc) return rc;
    return nv_sem_wait64((volatile uint64_t *)((uint8_t *)nv->sem_bo->cpu_addr + 8u),
                         nv->copy_timeline, timeout_ms);
}

int kiln_nv_graph_begin(kiln_nv_gpu *nv, kiln_nv_graph **out_graph) {
    if (!nv || !out_graph) return -EINVAL;
    if (nv->capturing_graph) return -EBUSY;
    kiln_nv_graph *g = calloc(1, sizeof(*g));
    if (!g) return -ENOMEM;
    g->replay_state = calloc(1, sizeof(*g->replay_state));
    if (!g->replay_state) {
        free(g);
        return -ENOMEM;
    }
    g->nv = nv;
    nv->capturing_graph = g;
    *out_graph = g;
    return 0;
}

int kiln_nv_graph_end(kiln_nv_gpu *nv, kiln_nv_graph *g) {
    if (!nv || !g || nv->capturing_graph != g) return -EINVAL;
    nv->capturing_graph = NULL;
    if (g->failed) return -ENOMEM;
    if (g->count == 0u) {
        g->finalized = 1;
        return 0;
    }

    /* Layout one contiguous GPU buffer:
     *   [0 .. 255]                          : head pushbuffer (SEND_PCAS_A -> QMD[0])
     *   [256 .. 256 + N*512)                : hardware-chained QMD[0..N-1]
     *   [cbuf_base .. total_bytes)          : 256B-aligned cbuf0[0..N-1]
     */
    uint32_t min_cbuf = (nv->qmd_version >= 5u) ? (KILN_NV_BLACKWELL_CBUF0_DWORDS * 4u) : 0x160u;
    uint64_t qmd_base = 256ULL;
    uint64_t cbuf_base = qmd_base + (uint64_t)g->count * NV_QMD_SLOT_STRIDE;
    uint64_t total = cbuf_base;
    uint64_t *cbuf_offs = calloc(g->count, sizeof(uint64_t));
    uint32_t *cbuf_szs  = calloc(g->count, sizeof(uint32_t));
    if (!cbuf_offs || !cbuf_szs) { free(cbuf_offs); free(cbuf_szs); return -ENOMEM; }

    for (uint32_t i = 0; i < g->count; ++i) {
        const struct kiln_nv_cubin_kernel *k = &g->nodes[i].co->cubin.kernels[g->nodes[i].kernel_index];
        uint32_t need = k->cbuf0_param_offset + k->cbuf0_param_size;
        if (need < min_cbuf) need = min_cbuf;
        uint32_t sz = (uint32_t)align_up_u64(need, KILN_NV_CBUF_ALIGN);
        cbuf_offs[i] = total;
        cbuf_szs[i] = sz;
        total += sz;
    }

    int rc = nv_alloc_internal(nv, total, nv->is_unified_mem, 0, 1, 1,
                               KILN_NVOS33_FLAGS_CACHE_WRITECOMBINED, &g->gpu_buf);
    if (rc) {
        rc = nv_alloc_internal(nv, total, 1, 0, 1, 0, 0, &g->gpu_buf);
    }
    if (rc) { free(cbuf_offs); free(cbuf_szs); return rc; }

    uint8_t *base_cpu = (uint8_t *)g->gpu_buf->cpu_addr;
    uint64_t base_va = g->gpu_buf->va;

    for (uint32_t i = 0; i < g->count; ++i) {
        const struct nv_graph_node *nd = &g->nodes[i];
        void *qmd_cpu = base_cpu + qmd_base + (uint64_t)i * NV_QMD_SLOT_STRIDE;
        void *cbuf_cpu = base_cpu + cbuf_offs[i];
        uint64_t cbuf_va = base_va + cbuf_offs[i];
        const void *ka = (nd->ka_size > 0u) ? (g->ka_host + nd->ka_offset) : NULL;
        int is_last = (i + 1u == g->count);
        rc = nv_populate_qmd_and_cbuf0(nv, nd->co, nd->kernel_index, nd->grid, nd->block,
                                       ka, cbuf_va, cbuf_cpu, cbuf_szs[i], qmd_cpu,
                                       is_last ? nv->sem_bo->va : 0ULL, 0ULL);
        if (rc) { free(cbuf_offs); free(cbuf_szs); return rc; }
        if (!is_last) {
            uint64_t next_va = base_va + qmd_base + (uint64_t)(i + 1u) * NV_QMD_SLOT_STRIDE;
            uint32_t qtmp[NV_QMD_SLOT_STRIDE / 4u];
            memcpy(qtmp, qmd_cpu, KILN_NV_QMDV5_BYTES);
            rc = kiln_nv_qmd_set_dependent(qtmp, nv->qmd_version, next_va);
            if (rc) { free(cbuf_offs); free(cbuf_szs); return rc; }
            memcpy(qmd_cpu, qtmp, KILN_NV_QMDV5_BYTES);
        } else {
            g->tail_qmd_cpu = qmd_cpu;
        }
    }

    int pb_dw = kiln_nv_pb_compute_launch((uint32_t *)base_cpu, 64u, base_va + qmd_base, 0);
    free(cbuf_offs);
    free(cbuf_szs);
    if (pb_dw < 0) return pb_dw;

    g->head_pb_va = base_va;
    g->head_pb_dwords = (uint32_t)pb_dw;
    free(g->ka_host);
    g->ka_host = NULL;
    g->finalized = 1;
    return 0;
}

int kiln_nv_graph_replay(kiln_nv_gpu *nv, const kiln_nv_graph *g) {
    if (!nv || !g || !g->finalized || g->nv != nv) return -EINVAL;
    if (g->count == 0u) return 0;
    int rc = nv_ensure_channels(nv);
    if (rc) return rc;

    /* Guard against back-to-back replays overwriting the tail QMD's release
     * semaphore payload while an earlier replay is still in flight. Drain to
     * compute_timeline rather than only last_sem_val so interleaved barrier=0
     * launches on the shared semaphore cannot mask an in-flight graph tail. */
    if (g->replay_state && g->replay_state->last_sem_val > 0u) {
        uint64_t wait_val = nv->compute_timeline;
        if (wait_val < g->replay_state->last_sem_val)
            wait_val = g->replay_state->last_sem_val;
        volatile uint64_t *csem = (volatile uint64_t *)nv->sem_bo->cpu_addr;
        if (__atomic_load_n(csem, __ATOMIC_ACQUIRE) < wait_val) {
            nv_ring_kick(nv, &nv->compute_ch);
            rc = nv_sem_wait64(csem, wait_val, NV_DEFAULT_WAIT_MS);
            if (rc) return rc;
        }
    }

    /* Update only the tail QMD completion semaphore payload (pure WC writes,
     * zero BAR1 reads!), then ring ONE doorbell! */
    uint64_t next_sem = ++nv->compute_timeline;
    uint32_t *tw = (uint32_t *)g->tail_qmd_cpu;
    if (nv->qmd_version >= 5u) {
        tw[544u / 32u] = (uint32_t)(next_sem & 0xFFFFFFFFULL);
        tw[576u / 32u] = (uint32_t)(next_sem >> 32);
    } else {
        tw[832u / 32u] = (uint32_t)(next_sem & 0xFFFFFFFFULL);
        tw[864u / 32u] = (uint32_t)(next_sem >> 32);
    }
    cpu_write_barrier();
    nv_ring_submit(nv, &nv->compute_ch, g->head_pb_va, g->head_pb_dwords);
    if (g->replay_state) g->replay_state->last_sem_val = next_sem;
    return 0;
}

uint32_t kiln_nv_graph_count(const kiln_nv_graph *g) {
    return g ? g->count : 0u;
}

void kiln_nv_graph_destroy(kiln_nv_graph *g) {
    if (!g) return;
    if (g->nv && g->nv->capturing_graph == g) g->nv->capturing_graph = NULL;
    if (g->nv && g->nv->channels_ready && g->nv->sem_bo && g->nv->sem_bo->cpu_addr &&
        g->replay_state && g->replay_state->last_sem_val > 0u) {
        uint64_t wait_val = g->nv->compute_timeline;
        if (wait_val < g->replay_state->last_sem_val)
            wait_val = g->replay_state->last_sem_val;
        volatile uint64_t *csem = (volatile uint64_t *)g->nv->sem_bo->cpu_addr;
        if (__atomic_load_n(csem, __ATOMIC_ACQUIRE) < wait_val) {
            nv_ring_kick(g->nv, &g->nv->compute_ch);
            (void)nv_sem_wait64(csem, wait_val, 2000u);
        }
    }
    if (g->gpu_buf) kiln_nv_buffer_free(g->gpu_buf);
    free(g->replay_state);
    free(g->nodes);
    free(g->ka_host);
    free(g);
}
