/* SPDX-License-Identifier: MIT */
/* Low-latency userspace compute driver over the AMD KFD (amdkfd) ABI.
 * Supports GFX9 (CDNA), GFX10, GFX11 (RDNA3/Strix Halo), and GFX12 (RDNA4)
 * across Linux 6.x and 7.x kernels, with zero-syscall async AQL dispatch,
 * barrier packets, user signals, and fixed SDMA ring management. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "kiln/kfd.h"

#include <kiln/uapi/kfd_ioctl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

/* kfd_priv.h in the kernel; not part of the uapi header. */
#define KILN_KFD_MMAP_TYPE_SHIFT 62
#define KILN_KFD_MMAP_TYPE_DOORBELL (0x3ULL << KILN_KFD_MMAP_TYPE_SHIFT)
#define KILN_KFD_MMAP_GPU_ID_SHIFT 46
#define KILN_KFD_MMAP_GPU_ID(id) (((uint64_t)(id)) << KILN_KFD_MMAP_GPU_ID_SHIFT)

#define KFD_VA_ALIGN 0x10000ULL /* 64 KiB VA allocation alignment */
#define KFD_DOORBELL_PAGE_BYTES 8192u
#define KFD_DEFAULT_TIMEOUT_MS 120000u
#define KFD_MIN_TIMEOUT_MS 1000u
#define KFD_MAX_TIMEOUT_MS 3600000u
#define KFD_SDMA_MAX_COPY_BYTES 0x400000u /* 4 MiB per SDMA 6.0 COPY_LINEAR */
#define KFD_SDMA_FENCE_OFFSET 64u         /* separate cache line from wptr/rptr */

uint32_t kiln_kfd_default_timeout_ms(void) {
  const char *env = getenv("KILN_WAIT_TIMEOUT_MS");
  if (env && env[0] >= '0' && env[0] <= '9') {
    char *end = NULL;
    errno = 0;
    unsigned long v = strtoul(env, &end, 10);
    if (errno == 0 && end && *end == '\0' &&
        v >= KFD_MIN_TIMEOUT_MS && v <= KFD_MAX_TIMEOUT_MS) {
      return (uint32_t)v;
    }
  }
  return KFD_DEFAULT_TIMEOUT_MS;
}

/* Free-list range for coalescing GPUVM virtual address reclamation. */
struct kfd_va_range {
  uint64_t base;
  uint64_t size;
  struct kfd_va_range *next;
};

#define KFD_MAX_PEER_GPUS 16u

struct kiln_kfd {
  int fd;
  int shared_fd; /* 1 when fd is borrowed from process-wide /dev/kfd handle */
  int drm_fd; /* borrowed; the render node that owns the VM */
  uint32_t gpu_id;
  uint32_t node_id;
  uint32_t gfx_version;
  uint32_t num_xcc;
  uint32_t lds_size_kb;
  uint32_t num_sdma_engines;
  uint32_t num_sdma_xgmi_engines;
  uint64_t hive_id;
  struct kiln_kfd_aperture aperture;
  struct kfd_va_range *va_free;
  int has_va_slot;
  uint32_t va_slot_bit;
  uint32_t cwsr_size;
  uint32_t cwsr_size_alt;
  uint32_t ctl_stack_size;
  uint32_t debug_memory_size;
  uint32_t compute_units;
  uint32_t scratch_slots_per_cu;
  uint32_t shader_engines;
  void *doorbells;
  struct kiln_kfd_buffer *buffers;
  struct kiln_kfd_queue *queues;
  struct kiln_kfd_signal *signals;
};

struct kiln_kfd_buffer {
  kiln_kfd *kfd;
  struct kiln_kfd_buffer *next;
  uint64_t handle;
  uint64_t size;
  uint64_t va_alloc_size;
  uint64_t address;
  uint64_t mmap_offset;
  uint64_t mapping_size;
  void *mapping;
  uint32_t peer_gpu_ids[KFD_MAX_PEER_GPUS];
  uint32_t peer_count;
};

/* Linux KFD permits only one open /dev/kfd file descriptor per process.
 * Share it across multiple kiln_kfd handles (for multi-GPU XGMI systems). */
static pthread_mutex_t g_kfd_fd_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_kfd_shared_fd = -1;
static unsigned g_kfd_shared_refs = 0;
static struct {
  uint32_t gpu_id;
  int drm_fd;
  uint64_t active_slots;
} g_kfd_acquired_vms[64];
static unsigned g_kfd_acquired_vm_count = 0;

static int kfd_acquire_shared_fd(const char *node, int *out_fd, int *out_shared) {
  if (node && strcmp(node, "/dev/kfd") != 0) {
    int fd = open(node, O_RDWR | O_CLOEXEC);
    if (fd < 0) return -errno;
    *out_fd = fd;
    *out_shared = 0;
    return 0;
  }
  pthread_mutex_lock(&g_kfd_fd_lock);
  if (g_kfd_shared_fd < 0) {
    int fd = -1;
    int last_err = 0;
    for (int attempt = 0; attempt < 50; ++attempt) {
      fd = open("/dev/kfd", O_RDWR | O_CLOEXEC);
      if (fd >= 0) break;
      last_err = -errno;
      if (last_err != -EBUSY) break;
      struct timespec ts = {.tv_sec = 0, .tv_nsec = 2000000L};
      nanosleep(&ts, NULL);
    }
    if (fd < 0) {
      pthread_mutex_unlock(&g_kfd_fd_lock);
      return last_err;
    }
    g_kfd_shared_fd = fd;
  }
  g_kfd_shared_refs++;
  *out_fd = g_kfd_shared_fd;
  *out_shared = 1;
  pthread_mutex_unlock(&g_kfd_fd_lock);
  return 0;
}

static void kfd_release_fd(int fd, int shared) {
  if (fd < 0) return;
  if (!shared) {
    close(fd);
    return;
  }
  pthread_mutex_lock(&g_kfd_fd_lock);
  if (g_kfd_shared_refs > 0) g_kfd_shared_refs--;
  if (g_kfd_shared_refs == 0 && g_kfd_shared_fd >= 0) {
    close(g_kfd_shared_fd);
    g_kfd_shared_fd = -1;
  }
  pthread_mutex_unlock(&g_kfd_fd_lock);
}

/* AMD runtime signal ABI: completion_signal points to kind, while the CP
 * decrements value. The remaining words hold optional event/timestamp data. */
struct kfd_signal {
  int64_t kind;
  int64_t value;
  uint64_t reserved[6];
};
_Static_assert(sizeof(struct kfd_signal) == 64, "AMD signal size");
_Static_assert(offsetof(struct kfd_signal, value) == 8, "AMD signal value");

struct kiln_kfd_signal {
  kiln_kfd *kfd;
  struct kiln_kfd_signal *next;
  struct kiln_kfd_buffer *bo;
  struct kfd_signal *hdr;
};

/* amd_queue_t from ROCR's amd_hsa_queue.h. The MEC finds this structure by
 * subtracting read_dispatch_id_field_base_byte_offset from the read pointer,
 * so KFD's read and write pointers must point into it. */
struct kfd_amd_queue {
  uint32_t hsa_type;
  uint32_t hsa_features;
  uint64_t hsa_base_address;
  uint64_t hsa_doorbell_signal;
  uint32_t hsa_size;
  uint32_t hsa_reserved1;
  uint64_t hsa_id;
  uint32_t caps;
  uint32_t reserved1[3];
  uint64_t write_dispatch_id;
  uint32_t group_segment_aperture_base_hi;
  uint32_t private_segment_aperture_base_hi;
  uint32_t max_cu_id;
  uint32_t max_wave_id;
  uint64_t max_legacy_doorbell_dispatch_id_plus_1;
  uint32_t legacy_doorbell_lock;
  uint32_t reserved2[9];
  uint64_t read_dispatch_id;
  uint32_t read_dispatch_id_field_base_byte_offset;
  uint32_t compute_tmpring_size;
  uint32_t scratch_resource_descriptor[4];
  uint64_t scratch_backing_memory_location;
  uint64_t scratch_backing_memory_byte_size;
  uint32_t scratch_wave64_lane_byte_size;
  uint32_t queue_properties;
  uint64_t reserved3[9];
};
_Static_assert(sizeof(struct kfd_amd_queue) == 256, "amd_queue_t size");
_Static_assert(offsetof(struct kfd_amd_queue, write_dispatch_id) == 56, "amd_queue_t write");
_Static_assert(offsetof(struct kfd_amd_queue, read_dispatch_id) == 128, "amd_queue_t read");
_Static_assert(offsetof(struct kfd_amd_queue, compute_tmpring_size) == 140, "amd_queue_t tmpring");
_Static_assert(offsetof(struct kfd_amd_queue, queue_properties) == 180, "amd_queue_t properties");

/* One AQL or SDMA queue plus its control structures. For AQL, the ring BO is
 * allocated at twice the CPU-usable size because of the GFX9+ AQL wraparound
 * workaround in amdgpu_amdkfd_gpuvm.c; only the first half is mapped. */
struct kiln_kfd_queue {
  kiln_kfd *kfd;
  struct kiln_kfd_queue *next;
  uint32_t queue_id;
  int created;
  uint32_t ring_entries;
  uint32_t ring_mask;
  struct kiln_kfd_buffer *ring;
  struct kiln_kfd_buffer *control;
  struct kiln_kfd_buffer *eop;
  struct kiln_kfd_buffer *cwsr;
  struct kiln_kfd_buffer *scratch;
  uint32_t scratch_per_thread;
  int timed_out;
  uint64_t retired_dispatches;
  uint64_t doorbell_dispatch_id;
  volatile uint64_t *doorbell;
  uint64_t doorbell_offset;
  struct kfd_amd_queue *amd_queue;
  struct kiln_kfd_buffer *signal;
  volatile int64_t *signal_ptr;
  uint32_t *packets;
  uint32_t queue_type;
  volatile uint64_t *wptr_mem;   /* SDMA: offset 0 in control BO (64-bit) */
  volatile uint32_t *fence_mem;  /* SDMA: offset 64 in control BO */
  uint32_t wptr_dwords;          /* SDMA: producer index, in dwords */
  uint32_t ring_dwords;          /* SDMA: ring capacity, in dwords */
  uint64_t sdma_seq;             /* SDMA: completion fence values issued */
};

static uint64_t align_up_u64(uint64_t v, uint64_t a) {
  return (v + a - 1ULL) & ~(a - 1ULL);
}

static uint64_t monotonic_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int call_ioctl(int fd, unsigned long request, void *arg) {
  int rc;
  do {
    rc = ioctl(fd, request, arg);
  } while (rc < 0 && errno == EINTR);
  return rc < 0 ? -errno : 0;
}

static int check_kfd(const kiln_kfd *kfd) {
  return kfd && kfd->fd >= 0 ? 0 : -EINVAL;
}

/* ---- Coalescing GPUVM VA free-list allocator --------------------------- */

static int kfd_va_init(kiln_kfd *kfd, uint32_t va_slot) {
  uint64_t base = align_up_u64(kfd->aperture.gpuvm_base, KFD_VA_ALIGN);
  /* Partition the GPUVM VA window across GPUs and per-GPU KFD handles so
   * peer-mapped buffers and multiple handles never collide (16 GiB per slot). */
  uint64_t stride = 1ULL << 34;
  if (kfd->aperture.gpuvm_limit <= base) return -ENOSPC;
  /* Keep secondary KFD handles (e.g. coll_ipc) clear of gpu.c's DRM VM allocator
   * (which starts at 4 GiB and grows up to 256+ GiB for large models on MI325X). */
  if (va_slot > 0 && kfd->aperture.gpuvm_limit > (1ULL << 42)) {
    uint64_t min_base = 1ULL << 40; /* 1 TiB */
    if (base < min_base) base = min_base;
  }
  uint64_t span = kfd->aperture.gpuvm_limit - base;
  if (va_slot > 0) {
    if (span / stride <= (uint64_t)va_slot) return -ENOSPC;
    base += stride * (uint64_t)va_slot;
  }
  if (base >= kfd->aperture.gpuvm_limit) return -ENOSPC;
  struct kfd_va_range *node = calloc(1, sizeof(*node));
  if (!node) return -ENOMEM;
  node->base = base;
  uint64_t avail = kfd->aperture.gpuvm_limit - base;
  if (avail > stride) avail = stride;
  node->size = avail & ~(KFD_VA_ALIGN - 1ULL);
  if (node->size == 0) {
    free(node);
    return -ENOSPC;
  }
  kfd->va_free = node;
  return 0;
}

static void kfd_va_fini(kiln_kfd *kfd) {
  struct kfd_va_range *cur = kfd->va_free;
  while (cur) {
    struct kfd_va_range *next = cur->next;
    free(cur);
    cur = next;
  }
  kfd->va_free = NULL;
}

static int kfd_va_alloc(kiln_kfd *kfd, uint64_t size, uint64_t *out_va,
                        uint64_t *out_alloc_size) {
  if (!size || size > UINT64_MAX - KFD_VA_ALIGN) return -EINVAL;
  uint64_t aligned = align_up_u64(size, KFD_VA_ALIGN);
  struct kfd_va_range **link = &kfd->va_free;
  while (*link) {
    struct kfd_va_range *node = *link;
    if (node->size >= aligned) {
      *out_va = node->base;
      *out_alloc_size = aligned;
      node->base += aligned;
      node->size -= aligned;
      if (node->size == 0) {
        *link = node->next;
        free(node);
      }
      return 0;
    }
    link = &node->next;
  }
  return -ENOSPC;
}

static void kfd_va_free(kiln_kfd *kfd, uint64_t base, uint64_t size) {
  if (!kfd || !size) return;
  struct kfd_va_range *prev = NULL, *cur = kfd->va_free;
  while (cur && cur->base < base) {
    prev = cur;
    cur = cur->next;
  }
  if (prev && prev->base + prev->size == base) {
    prev->size += size;
    if (cur && prev->base + prev->size == cur->base) {
      prev->size += cur->size;
      prev->next = cur->next;
      free(cur);
    }
    return;
  }
  if (cur && base + size == cur->base) {
    cur->base = base;
    cur->size += size;
    return;
  }
  struct kfd_va_range *node = calloc(1, sizeof(*node));
  if (!node) return;
  node->base = base;
  node->size = size;
  node->next = cur;
  if (prev) prev->next = node;
  else kfd->va_free = node;
}

/* ---- Topology queries -------------------------------------------------- */

static int kfd_topology_find_node(uint32_t gpu_id, uint32_t *out_node_id) {
  DIR *dir = opendir("/sys/class/kfd/kfd/topology/nodes");
  if (!dir) return -ENOENT;
  int found = -ENOENT;
  for (struct dirent *ent; (ent = readdir(dir)) != NULL;) {
    if (ent->d_name[0] < '0' || ent->d_name[0] > '9') continue;
    char *end = NULL;
    errno = 0;
    unsigned long idx = strtoul(ent->d_name, &end, 10);
    if (errno != 0 || !end || *end != '\0' || idx > UINT32_MAX) continue;
    char path[160];
    snprintf(path, sizeof(path), "/sys/class/kfd/kfd/topology/nodes/%lu/gpu_id", idx);
    FILE *node = fopen(path, "r");
    if (!node) continue;
    unsigned long value = 0;
    int scanned = fscanf(node, "%lu", &value);
    fclose(node);
    if (scanned == 1 && (uint32_t)value == gpu_id) {
      if (out_node_id) *out_node_id = (uint32_t)idx;
      found = 0;
      break;
    }
  }
  closedir(dir);
  return found;
}

static FILE *kfd_topology_properties(uint32_t gpu_id) {
  uint32_t idx = 0;
  if (kfd_topology_find_node(gpu_id, &idx) != 0) return NULL;
  char path[160];
  snprintf(path, sizeof(path), "/sys/class/kfd/kfd/topology/nodes/%u/properties", idx);
  return fopen(path, "r");
}

static uint64_t kfd_topology_read_u64(uint32_t gpu_id, const char *key, uint64_t fallback) {
  FILE *file = kfd_topology_properties(gpu_id);
  if (!file) return fallback;
  char line[256];
  uint64_t value = fallback;
  while (fgets(line, sizeof(line), file)) {
    char name[128];
    unsigned long long v = 0;
    if (sscanf(line, "%127s %llu", name, &v) == 2 && !strcmp(name, key)) {
      value = (uint64_t)v;
      break;
    }
  }
  fclose(file);
  return value;
}

static uint32_t kfd_topology_read_u32(uint32_t gpu_id, const char *key, uint32_t fallback) {
  return (uint32_t)kfd_topology_read_u64(gpu_id, key, fallback);
}

static int kfd_render_minor(int drm_fd, uint32_t *out_minor) {
  struct stat st;
  if (fstat(drm_fd, &st)) return -errno;
  if (!S_ISCHR(st.st_mode)) return -ENODEV;
  *out_minor = minor(st.st_rdev);
  return 0;
}

/* Compute CWSR sizes when the kernel topology does not publish cwsr_size
 * (Linux <= 6.17). Mirrors upstream kfd_queue_ctx_save_restore_size() and
 * ROCR's AqlQueue CWSR sizing across GFX9/GFX10/GFX11/GFX12. On multi-XCC
 * GPUs (e.g. MI300X/MI325X gfx942), KFD's CREATE_QUEUE ioctl expects per-XCC
 * ctl_stack_size and ctx_save_restore_size while the backing BO is sized for
 * all num_xcc dies. */
static void kfd_derive_cwsr_sizes(kiln_kfd *kfd, uint32_t gfx_version,
                                  uint32_t cu_num, uint32_t lds_kb,
                                  uint32_t num_xcc, uint64_t waves) {
  uint32_t cntl_bytes_per_wave = (gfx_version >= 100100u) ? 12u : 8u;
  uint32_t gfx_major = gfx_version / 10000u;
  /* 48 bytes covers sizeof(HsaUserContextSaveAreaHeader) + 8-byte guard. */
  uint64_t ctl_stack = align_up_u64(waves * cntl_bytes_per_wave + 48ULL, 4096ULL);
  if (num_xcc == 1u && ctl_stack < 16384ULL) ctl_stack = 16384ULL;
  if (ctl_stack <= UINT32_MAX) kfd->ctl_stack_size = (uint32_t)ctl_stack;

  if (kfd->cwsr_size) return;

  uint64_t vgpr_per_cu;
  if (gfx_major == 9u) {
    /* CDNA2/3 (gfx90a/gfx942/gfx950) double-VGPR (AccVGPR + ArchVGPR) = 512 KiB */
    vgpr_per_cu = 0x80000ULL;
  } else if (gfx_major == 10u) {
    vgpr_per_cu = 0x40000ULL;
  } else {
    /* GFX11 / GFX12: 384 KiB VGPR save area per CU */
    vgpr_per_cu = 0x60000ULL;
  }
  uint64_t sgpr_per_cu = 0x4000ULL;
  uint64_t lds_per_cu = (uint64_t)(lds_kb ? lds_kb : 64u) * 1024ULL;
  uint64_t hwreg_per_cu = 0x1000ULL;
  uint64_t wg_data = align_up_u64((uint64_t)cu_num * (vgpr_per_cu + sgpr_per_cu +
                                  lds_per_cu + hwreg_per_cu), 4096ULL);
  uint64_t per_xcc = align_up_u64(ctl_stack + wg_data, 4096ULL);
  if (per_xcc <= UINT32_MAX) kfd->cwsr_size = (uint32_t)per_xcc;

  /* Some ROCm amdgpu-dkms releases (e.g. 6.16.6) use 0x40000 VGPR/CU for APUs
   * like gfx1151 instead of 0x60000 and enforce exact cwsr_size equality in
   * kfd_queue_acquire_buffers(). Record the alternate size for -EINVAL retry. */
  if (gfx_major >= 11u) {
    uint64_t alt_vgpr = (vgpr_per_cu == 0x60000ULL) ? 0x40000ULL : 0x60000ULL;
    uint64_t alt_wg = align_up_u64((uint64_t)cu_num * (alt_vgpr + sgpr_per_cu +
                                   lds_per_cu + hwreg_per_cu), 4096ULL);
    uint64_t alt_per_xcc = align_up_u64(ctl_stack + alt_wg, 4096ULL);
    if (alt_per_xcc <= UINT32_MAX) kfd->cwsr_size_alt = (uint32_t)alt_per_xcc;
  }
}

int kiln_kfd_open(const char *node, int drm_fd, kiln_kfd **out) {
  if (!out) return -EINVAL;
  *out = NULL;
  if (drm_fd < 0) return -EINVAL;

  kiln_kfd *kfd = calloc(1, sizeof(*kfd));
  if (!kfd) return -ENOMEM;
  kfd->fd = -1;
  kfd->drm_fd = drm_fd;

  int rc = kfd_acquire_shared_fd(node, &kfd->fd, &kfd->shared_fd);
  if (rc) {
    free(kfd);
    return rc;
  }

  struct kfd_ioctl_get_version_args version = {0};
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_GET_VERSION, &version);
  if (rc) goto fail;

  struct kfd_process_device_apertures aperture_list[64];
  memset(aperture_list, 0, sizeof(aperture_list));
  uint32_t num_apertures = 0;
  struct kfd_ioctl_get_process_apertures_new_args apertures_new;
  memset(&apertures_new, 0, sizeof(apertures_new));
  apertures_new.kfd_process_device_apertures_ptr = (uint64_t)(uintptr_t)aperture_list;
  apertures_new.num_of_nodes = 64u;
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_GET_PROCESS_APERTURES_NEW, &apertures_new);
  if (rc == 0) {
    num_apertures = apertures_new.num_of_nodes;
    if (num_apertures > 64u) num_apertures = 64u;
  } else {
    struct kfd_ioctl_get_process_apertures_args apertures;
    memset(&apertures, 0, sizeof(apertures));
    apertures.num_of_nodes = NUM_OF_SUPPORTED_GPUS;
    rc = call_ioctl(kfd->fd, AMDKFD_IOC_GET_PROCESS_APERTURES, &apertures);
    if (rc) goto fail;
    num_apertures = apertures.num_of_nodes;
    if (num_apertures > NUM_OF_SUPPORTED_GPUS) num_apertures = NUM_OF_SUPPORTED_GPUS;
    memcpy(aperture_list, apertures.process_apertures,
           num_apertures * sizeof(aperture_list[0]));
  }
  if (num_apertures == 0) {
    rc = -ENODEV;
    goto fail;
  }
  uint32_t render_minor = 0;
  rc = kfd_render_minor(drm_fd, &render_minor);
  if (rc) goto fail;
  const struct kfd_process_device_apertures *selected = NULL;
  uint32_t selected_idx = 0;
  for (uint32_t i = 0; i < num_apertures; ++i) {
    const struct kfd_process_device_apertures *candidate = &aperture_list[i];
    uint32_t node_minor = kfd_topology_read_u32(candidate->gpu_id, "drm_render_minor", UINT32_MAX);
    if (node_minor != UINT32_MAX && node_minor == render_minor) {
      selected = candidate;
      selected_idx = i;
      break;
    }
  }
  if (!selected) {
    rc = -ENODEV;
    goto fail;
  }
  kfd->gpu_id = selected->gpu_id;
  (void)kfd_topology_find_node(kfd->gpu_id, &kfd->node_id);
  kfd->aperture.lds_base = selected->lds_base;
  kfd->aperture.lds_limit = selected->lds_limit;
  kfd->aperture.scratch_base = selected->scratch_base;
  kfd->aperture.scratch_limit = selected->scratch_limit;
  kfd->aperture.gpuvm_base = selected->gpuvm_base;
  kfd->aperture.gpuvm_limit = selected->gpuvm_limit;

  /* Bind the process to the DRM VM so KFD and render-node buffers share one VA space.
   * Hold g_kfd_fd_lock across slot lookup, ACQUIRE_VM, and slot reservation so
   * concurrent opens cannot race or leak a kernel VM binding. */
  uint32_t slot_bit = 0u;
  pthread_mutex_lock(&g_kfd_fd_lock);
  unsigned idx = g_kfd_acquired_vm_count;
  unsigned reuse = g_kfd_acquired_vm_count;
  for (unsigned i = 0; i < g_kfd_acquired_vm_count; ++i) {
    if (g_kfd_acquired_vms[i].gpu_id == kfd->gpu_id &&
        g_kfd_acquired_vms[i].drm_fd == drm_fd) {
      idx = i;
      break;
    }
    if (reuse == g_kfd_acquired_vm_count &&
        g_kfd_acquired_vms[i].active_slots == 0u) {
      reuse = i;
    }
  }
  if (idx == g_kfd_acquired_vm_count && reuse == g_kfd_acquired_vm_count &&
      g_kfd_acquired_vm_count >= 64u) {
    pthread_mutex_unlock(&g_kfd_fd_lock);
    rc = -ENOSPC;
    goto fail;
  }
  if (idx < g_kfd_acquired_vm_count &&
      g_kfd_acquired_vms[idx].active_slots == UINT64_MAX) {
    pthread_mutex_unlock(&g_kfd_fd_lock);
    rc = -ENOSPC;
    goto fail;
  }

  struct kfd_ioctl_acquire_vm_args acquire = {
      .drm_fd = (uint32_t)drm_fd, .gpu_id = kfd->gpu_id};
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_ACQUIRE_VM, &acquire);
  /* Only accept -EBUSY when kiln itself already bound this (gpu_id, drm_fd).
   * If another runtime (e.g. libhsa-runtime64/ROCm) owns /dev/kfd on a
   * different drm_fd, attaching a queue to that foreign VM would fault on
   * buffers mapped in our drm_fd. */
  if (rc == 0 || (rc == -EBUSY && idx < g_kfd_acquired_vm_count)) {
    if (idx == g_kfd_acquired_vm_count) {
      if (reuse < g_kfd_acquired_vm_count) {
        idx = reuse;
      } else {
        idx = g_kfd_acquired_vm_count++;
      }
      g_kfd_acquired_vms[idx].gpu_id = kfd->gpu_id;
      g_kfd_acquired_vms[idx].drm_fd = drm_fd;
      g_kfd_acquired_vms[idx].active_slots = 0u;
    }
    uint64_t used = g_kfd_acquired_vms[idx].active_slots;
    while ((used >> slot_bit) & 1ULL) slot_bit++;
    g_kfd_acquired_vms[idx].active_slots |= (1ULL << slot_bit);
    kfd->has_va_slot = 1;
    kfd->va_slot_bit = slot_bit;
    rc = 0;
  }
  pthread_mutex_unlock(&g_kfd_fd_lock);
  if (rc) goto fail;

  rc = kfd_va_init(kfd, selected_idx * 64u + slot_bit);
  if (rc) goto fail;

  kfd->cwsr_size = kfd_topology_read_u32(kfd->gpu_id, "cwsr_size", 0);
  kfd->ctl_stack_size = kfd_topology_read_u32(kfd->gpu_id, "ctl_stack_size", 16384u);
  uint32_t simd_count = kfd_topology_read_u32(kfd->gpu_id, "simd_count", 0);
  uint32_t simd_per_cu = kfd_topology_read_u32(kfd->gpu_id, "simd_per_cu", 0);
  uint32_t max_waves_per_simd = kfd_topology_read_u32(kfd->gpu_id, "max_waves_per_simd", 0);
  uint32_t gfx_version = kfd_topology_read_u32(kfd->gpu_id, "gfx_target_version", 0);
  uint32_t lds_kb = kfd_topology_read_u32(kfd->gpu_id, "lds_size_in_kb", 64);
  uint32_t num_xcc = kfd_topology_read_u32(kfd->gpu_id, "num_xcc", 1);
  if (!num_xcc) num_xcc = 1;
  kfd->gfx_version = gfx_version;
  kfd->num_xcc = num_xcc;
  kfd->lds_size_kb = lds_kb;
  kfd->hive_id = kfd_topology_read_u64(kfd->gpu_id, "hive_id", 0);
  kfd->num_sdma_engines = kfd_topology_read_u32(kfd->gpu_id, "num_sdma_engines", 0);
  kfd->num_sdma_xgmi_engines = kfd_topology_read_u32(kfd->gpu_id, "num_sdma_xgmi_engines", 0);
  kfd->scratch_slots_per_cu = kfd_topology_read_u32(kfd->gpu_id, "max_slots_scratch_cu", 0);
  uint32_t arrays = kfd_topology_read_u32(kfd->gpu_id, "array_count", 0);
  uint32_t arrays_per_engine = kfd_topology_read_u32(kfd->gpu_id, "simd_arrays_per_engine", 0);
  if (arrays_per_engine) kfd->shader_engines = arrays / arrays_per_engine;
  if (simd_per_cu && gfx_version) {
    uint32_t cu_num = simd_count / simd_per_cu / num_xcc;
    kfd->compute_units = cu_num;
    uint32_t waves_per_cu = (max_waves_per_simd && simd_per_cu)
                                ? (simd_per_cu * max_waves_per_simd)
                                : ((gfx_version < 100100u) ? 40u : 32u);
    uint64_t waves = (uint64_t)cu_num * waves_per_cu;
    if (gfx_version < 100100u && num_xcc == 1u) {
      uint64_t engine_waves = (uint64_t)kfd->shader_engines * 512u;
      if (arrays_per_engine && engine_waves < waves) waves = engine_waves;
    }
    /* Pre-GFX10 KFD reserves debug trap memory for 40 waves/CU (matching libhsakmt). */
    uint64_t debug_waves = (gfx_version < 100100u) ? ((uint64_t)cu_num * 40u) : waves;
    uint64_t debug_bytes = align_up_u64(debug_waves * 32u, 64ULL);
    if (debug_bytes > UINT32_MAX) {
      rc = -EOVERFLOW;
      goto fail;
    }
    kfd->debug_memory_size = (uint32_t)debug_bytes;
    kfd_derive_cwsr_sizes(kfd, gfx_version, cu_num, lds_kb, num_xcc, waves);
  }

  *out = kfd;
  return 0;

fail:
  kiln_kfd_close(kfd);
  return rc;
}

uint32_t kiln_kfd_gpu_id(const kiln_kfd *kfd) { return kfd ? kfd->gpu_id : 0; }
uint32_t kiln_kfd_gfx_version(const kiln_kfd *kfd) { return kfd ? kfd->gfx_version : 0; }
uint32_t kiln_kfd_num_xcc(const kiln_kfd *kfd) { return kfd ? kfd->num_xcc : 0; }
uint64_t kiln_kfd_hive_id(const kiln_kfd *kfd) { return kfd ? kfd->hive_id : 0; }
uint32_t kiln_kfd_lds_size_kb(const kiln_kfd *kfd) { return kfd ? kfd->lds_size_kb : 0; }
uint32_t kiln_kfd_sdma_xgmi_engines(const kiln_kfd *kfd) {
  return kfd ? kfd->num_sdma_xgmi_engines : 0;
}

int kiln_kfd_has_xgmi_peer(const kiln_kfd *kfd, const kiln_kfd *peer,
                             uint32_t *out_bandwidth_mb_s) {
  if (out_bandwidth_mb_s) *out_bandwidth_mb_s = 0;
  if (check_kfd(kfd) || check_kfd(peer)) return -EINVAL;
  if (kfd->gpu_id == peer->gpu_id) return 0;
  char dirpath[160];
  snprintf(dirpath, sizeof(dirpath), "/sys/class/kfd/kfd/topology/nodes/%u/io_links",
           kfd->node_id);
  DIR *dir = opendir(dirpath);
  if (!dir) return 0;
  int found = 0;
  for (struct dirent *ent; (ent = readdir(dir)) != NULL;) {
    if (ent->d_name[0] < '0' || ent->d_name[0] > '9') continue;
    char path[256];
    if (snprintf(path, sizeof(path), "%s/%s/properties", dirpath, ent->d_name) >= (int)sizeof(path))
      continue;
    FILE *f = fopen(path, "r");
    if (!f) continue;
    uint32_t type = 0, node_to = UINT32_MAX, max_bw = 0;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
      char key[64];
      unsigned long v = 0;
      if (sscanf(line, "%63s %lu", key, &v) != 2) continue;
      if (!strcmp(key, "type")) type = (uint32_t)v;
      else if (!strcmp(key, "node_to")) node_to = (uint32_t)v;
      else if (!strcmp(key, "max_bandwidth")) max_bw = (uint32_t)v;
    }
    fclose(f);
    /* KFD topology link type 11 = CRAT_IOLINK_TYPE_XGMI. */
    if (type == 11u && node_to == peer->node_id) {
      if (out_bandwidth_mb_s) *out_bandwidth_mb_s = max_bw;
      found = 1;
      break;
    }
  }
  closedir(dir);
  return found;
}

int kiln_kfd_aperture(const kiln_kfd *kfd, struct kiln_kfd_aperture *out) {
  if (check_kfd(kfd) || !out) return -EINVAL;
  *out = kfd->aperture;
  return 0;
}

/* ---- Buffer management ------------------------------------------------- */

static int kfd_alloc_map_flags(kiln_kfd *kfd, uint64_t size, uint32_t mem_flags,
                               uint64_t *out_va, uint64_t *out_va_size,
                               uint64_t *out_handle, uint64_t *out_mmap) {
  uint64_t va = 0, va_size = 0;
  int rc = kfd_va_alloc(kfd, size, &va, &va_size);
  if (rc) return rc;

  struct kfd_ioctl_alloc_memory_of_gpu_args args;
  memset(&args, 0, sizeof(args));
  args.va_addr = va;
  args.size = size;
  args.gpu_id = kfd->gpu_id;
  args.flags = mem_flags;
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_ALLOC_MEMORY_OF_GPU, &args);
  if (rc) {
    kfd_va_free(kfd, va, va_size);
    return rc;
  }

  uint32_t device = kfd->gpu_id;
  struct kfd_ioctl_map_memory_to_gpu_args map;
  memset(&map, 0, sizeof(map));
  map.handle = args.handle;
  map.device_ids_array_ptr = (uint64_t)(uintptr_t)&device;
  map.n_devices = 1;
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_MAP_MEMORY_TO_GPU, &map);
  if (rc || map.n_success != 1 || map.n_devices != 1) {
    struct kfd_ioctl_free_memory_of_gpu_args free_args = {.handle = args.handle};
    (void)call_ioctl(kfd->fd, AMDKFD_IOC_FREE_MEMORY_OF_GPU, &free_args);
    kfd_va_free(kfd, va, va_size);
    return rc ? rc : -EIO;
  }
  *out_va = args.va_addr;
  *out_va_size = va_size;
  *out_handle = args.handle;
  if (out_mmap) *out_mmap = args.mmap_offset;
  return 0;
}

static int kfd_make_buffer_flags(kiln_kfd *kfd, uint64_t size, uint32_t mem_flags,
                                 uint64_t map_size, kiln_kfd_buffer **out) {
  kiln_kfd_buffer *buffer = calloc(1, sizeof(*buffer));
  if (!buffer) return -ENOMEM;
  uint64_t va = 0, va_size = 0, handle = 0, mmap_offset = 0;
  int rc = kfd_alloc_map_flags(kfd, size, mem_flags, &va, &va_size, &handle, &mmap_offset);
  if (rc) {
    free(buffer);
    return rc;
  }
  buffer->kfd = kfd;
  buffer->handle = handle;
  buffer->size = size;
  buffer->va_alloc_size = va_size;
  buffer->address = va;
  buffer->mmap_offset = mmap_offset;
  if (map_size) {
    void *mapping = mmap(NULL, map_size, PROT_READ | PROT_WRITE, MAP_SHARED,
                         kfd->drm_fd, (off_t)mmap_offset);
    if (mapping == MAP_FAILED) {
      int err = -errno;
      uint32_t dev = kfd->gpu_id;
      struct kfd_ioctl_unmap_memory_from_gpu_args umap = {
          .handle = handle, .device_ids_array_ptr = (uint64_t)(uintptr_t)&dev, .n_devices = 1};
      (void)call_ioctl(kfd->fd, AMDKFD_IOC_UNMAP_MEMORY_FROM_GPU, &umap);
      struct kfd_ioctl_free_memory_of_gpu_args free_args = {.handle = handle};
      (void)call_ioctl(kfd->fd, AMDKFD_IOC_FREE_MEMORY_OF_GPU, &free_args);
      kfd_va_free(kfd, va, va_size);
      free(buffer);
      return err;
    }
    buffer->mapping = mapping;
    buffer->mapping_size = map_size;
  }
  buffer->next = kfd->buffers;
  kfd->buffers = buffer;
  *out = buffer;
  return 0;
}

static int kfd_make_buffer(kiln_kfd *kfd, uint64_t size, uint32_t extra_flags,
                           uint64_t map_size, kiln_kfd_buffer **out) {
  uint32_t flags = KFD_IOC_ALLOC_MEM_FLAGS_GTT | KFD_IOC_ALLOC_MEM_FLAGS_WRITABLE |
                   KFD_IOC_ALLOC_MEM_FLAGS_COHERENT | extra_flags;
  return kfd_make_buffer_flags(kfd, size, flags, map_size, out);
}

int kiln_kfd_buffer_alloc(kiln_kfd *kfd, uint64_t size, kiln_kfd_buffer **out) {
  if (!out) return -EINVAL;
  *out = NULL;
  if (check_kfd(kfd) || !size || size > UINT64_MAX - 0x1fffULL) return -EINVAL;
  size = align_up_u64(size, 4096ULL);
  kiln_kfd_buffer *buffer = NULL;
  int rc = kfd_make_buffer(kfd, size, 0, size, &buffer);
  if (rc) return rc;
  *out = buffer;
  return 0;
}

int kiln_kfd_buffer_alloc_vram(kiln_kfd *kfd, uint64_t size, kiln_kfd_buffer **out) {
  if (!out) return -EINVAL;
  *out = NULL;
  if (check_kfd(kfd) || !size || size > UINT64_MAX - 0x1fffULL) return -EINVAL;
  size = align_up_u64(size, 4096ULL);
  uint32_t base = KFD_IOC_ALLOC_MEM_FLAGS_VRAM | KFD_IOC_ALLOC_MEM_FLAGS_PUBLIC |
                  KFD_IOC_ALLOC_MEM_FLAGS_WRITABLE | KFD_IOC_ALLOC_MEM_FLAGS_COHERENT;
  kiln_kfd_buffer *buffer = NULL;
  int rc = kfd_make_buffer_flags(kfd, size, base | KFD_IOC_ALLOC_MEM_FLAGS_EXT_COHERENT,
                                 size, &buffer);
  if (rc) rc = kfd_make_buffer_flags(kfd, size, base, size, &buffer);
  if (rc) return rc;
  *out = buffer;
  return 0;
}

int kiln_kfd_buffer_map_peer(kiln_kfd_buffer *buffer, kiln_kfd *peer) {
  if (!buffer || !buffer->kfd || check_kfd(peer)) return -EINVAL;
  if (buffer->kfd->gpu_id == peer->gpu_id) return 0;
  pthread_mutex_lock(&g_kfd_fd_lock);
  for (uint32_t i = 0; i < buffer->peer_count; ++i) {
    if (buffer->peer_gpu_ids[i] == peer->gpu_id) {
      pthread_mutex_unlock(&g_kfd_fd_lock);
      return 0;
    }
  }
  if (buffer->peer_count >= KFD_MAX_PEER_GPUS) {
    pthread_mutex_unlock(&g_kfd_fd_lock);
    return -ENOSPC;
  }
  uint32_t device = peer->gpu_id;
  struct kfd_ioctl_map_memory_to_gpu_args map;
  memset(&map, 0, sizeof(map));
  map.handle = buffer->handle;
  map.device_ids_array_ptr = (uint64_t)(uintptr_t)&device;
  map.n_devices = 1;
  int rc = call_ioctl(buffer->kfd->fd, AMDKFD_IOC_MAP_MEMORY_TO_GPU, &map);
  if (rc || map.n_success != 1) {
    pthread_mutex_unlock(&g_kfd_fd_lock);
    return rc ? rc : -EIO;
  }
  buffer->peer_gpu_ids[buffer->peer_count++] = peer->gpu_id;
  pthread_mutex_unlock(&g_kfd_fd_lock);
  return 0;
}

int kiln_kfd_buffer_export_dmabuf(kiln_kfd_buffer *buffer, int *out_fd) {
  if (!buffer || !buffer->kfd || check_kfd(buffer->kfd) || !out_fd) return -EINVAL;
  *out_fd = -1;
  struct kfd_ioctl_export_dmabuf_args exp;
  memset(&exp, 0, sizeof(exp));
  exp.handle = buffer->handle;
  exp.flags = (uint32_t)(O_RDWR | O_CLOEXEC);
  int rc = call_ioctl(buffer->kfd->fd, AMDKFD_IOC_EXPORT_DMABUF, &exp);
  if (rc) return rc;
  *out_fd = (int)exp.dmabuf_fd;
  return 0;
}

int kiln_kfd_buffer_import_dmabuf(kiln_kfd *kfd, int dmabuf_fd,
                                    kiln_kfd_buffer **out) {
  if (!out) return -EINVAL;
  *out = NULL;
  if (check_kfd(kfd) || dmabuf_fd < 0) return -EINVAL;

  struct kfd_ioctl_get_dmabuf_info_args info;
  memset(&info, 0, sizeof(info));
  info.dmabuf_fd = (uint32_t)dmabuf_fd;
  int rc = call_ioctl(kfd->fd, AMDKFD_IOC_GET_DMABUF_INFO, &info);
  if (rc) return rc;
  if (!info.size) return -EINVAL;

  uint64_t size = align_up_u64(info.size, 4096ULL);
  uint64_t va = 0, va_size = 0;
  rc = kfd_va_alloc(kfd, size, &va, &va_size);
  if (rc) return rc;

  struct kfd_ioctl_import_dmabuf_args imp;
  memset(&imp, 0, sizeof(imp));
  imp.va_addr = va;
  imp.gpu_id = kfd->gpu_id;
  imp.dmabuf_fd = (uint32_t)dmabuf_fd;
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_IMPORT_DMABUF, &imp);
  if (rc) {
    kfd_va_free(kfd, va, va_size);
    return rc;
  }

  uint32_t device = kfd->gpu_id;
  struct kfd_ioctl_map_memory_to_gpu_args map;
  memset(&map, 0, sizeof(map));
  map.handle = imp.handle;
  map.device_ids_array_ptr = (uint64_t)(uintptr_t)&device;
  map.n_devices = 1;
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_MAP_MEMORY_TO_GPU, &map);
  if (rc || map.n_success != 1 || map.n_devices != 1) {
    struct kfd_ioctl_free_memory_of_gpu_args free_args = {.handle = imp.handle};
    (void)call_ioctl(kfd->fd, AMDKFD_IOC_FREE_MEMORY_OF_GPU, &free_args);
    kfd_va_free(kfd, va, va_size);
    return rc ? rc : -EIO;
  }

  kiln_kfd_buffer *buffer = calloc(1, sizeof(*buffer));
  if (!buffer) {
    struct kfd_ioctl_unmap_memory_from_gpu_args umap = {
        .handle = imp.handle,
        .device_ids_array_ptr = (uint64_t)(uintptr_t)&device,
        .n_devices = 1};
    (void)call_ioctl(kfd->fd, AMDKFD_IOC_UNMAP_MEMORY_FROM_GPU, &umap);
    struct kfd_ioctl_free_memory_of_gpu_args free_args = {.handle = imp.handle};
    (void)call_ioctl(kfd->fd, AMDKFD_IOC_FREE_MEMORY_OF_GPU, &free_args);
    kfd_va_free(kfd, va, va_size);
    return -ENOMEM;
  }
  buffer->kfd = kfd;
  buffer->handle = imp.handle;
  buffer->size = size;
  buffer->va_alloc_size = va_size;
  buffer->address = va;
  buffer->next = kfd->buffers;
  kfd->buffers = buffer;
  *out = buffer;
  return 0;
}

void *kiln_kfd_buffer_map(kiln_kfd_buffer *buffer) {
  return buffer ? buffer->mapping : NULL;
}

uint64_t kiln_kfd_buffer_address(const kiln_kfd_buffer *buffer) {
  return buffer ? buffer->address : 0;
}

uint64_t kiln_kfd_buffer_size(const kiln_kfd_buffer *buffer) {
  return buffer ? buffer->size : 0;
}

void kiln_kfd_buffer_free(kiln_kfd_buffer *buffer) {
  if (!buffer) return;
  kiln_kfd *kfd = buffer->kfd;
  if (buffer->mapping) munmap(buffer->mapping, buffer->mapping_size);
  if (kfd && kfd->fd >= 0) {
    uint32_t devs[KFD_MAX_PEER_GPUS + 1u];
    uint32_t ndevs = 0;
    devs[ndevs++] = kfd->gpu_id;
    for (uint32_t i = 0; i < buffer->peer_count && i < KFD_MAX_PEER_GPUS; ++i)
      devs[ndevs++] = buffer->peer_gpu_ids[i];
    struct kfd_ioctl_unmap_memory_from_gpu_args umap;
    memset(&umap, 0, sizeof(umap));
    umap.handle = buffer->handle;
    umap.device_ids_array_ptr = (uint64_t)(uintptr_t)devs;
    umap.n_devices = ndevs;
    (void)call_ioctl(kfd->fd, AMDKFD_IOC_UNMAP_MEMORY_FROM_GPU, &umap);
    struct kfd_ioctl_free_memory_of_gpu_args args = {.handle = buffer->handle};
    (void)call_ioctl(kfd->fd, AMDKFD_IOC_FREE_MEMORY_OF_GPU, &args);
    if (buffer->va_alloc_size) kfd_va_free(kfd, buffer->address, buffer->va_alloc_size);
    for (struct kiln_kfd_buffer **link = &kfd->buffers; *link; link = &(*link)->next)
      if (*link == buffer) {
        *link = buffer->next;
        break;
      }
  }
  free(buffer);
}

/* ---- Signals ----------------------------------------------------------- */

/* Adaptive wait on a 64-bit coherent signal value: ultra-low-latency spin for
 * microsecond dispatches, yielding cleanly for multi-millisecond kernels. */
static int wait_signal_value(volatile int64_t *ptr, int64_t expected,
                             uint32_t timeout_ms) {
  if (__atomic_load_n(ptr, __ATOMIC_ACQUIRE) == expected) return 0;
  if (timeout_ms == 0) return -ETIMEDOUT;

  uint64_t start_ns = monotonic_ns();
  uint64_t deadline = (timeout_ms == UINT32_MAX)
                          ? UINT64_MAX
                          : start_ns + (uint64_t)timeout_ms * 1000000ULL;
  /* Spin with pause for up to 50 ms so sub-50 ms LLM token syncs wake in < 1 us
   * instead of oversleeping 100-200 us in kernel nanosleep(). */
  uint64_t spin_until = start_ns + 50000000ULL;
  uint32_t spins = 0;
  for (;;) {
    if (__atomic_load_n(ptr, __ATOMIC_ACQUIRE) == expected) return 0;
    ++spins;
    if ((spins & 0x3ffu) != 0) {
#if defined(__x86_64__) || defined(__i386__)
      __asm__ __volatile__("pause");
#elif defined(__aarch64__)
      __asm__ __volatile__("yield");
#endif
      continue;
    }
    uint64_t now = monotonic_ns();
    if (deadline != UINT64_MAX && now >= deadline) return -ETIMEDOUT;
    if (now < spin_until) continue;
    struct timespec ts = {.tv_sec = 0, .tv_nsec = 50000};
    nanosleep(&ts, NULL);
  }
}

int kiln_kfd_signal_create(kiln_kfd *kfd, int64_t initial_value,
                             kiln_kfd_signal **out) {
  if (!out) return -EINVAL;
  *out = NULL;
  if (check_kfd(kfd)) return -EINVAL;

  kiln_kfd_signal *sig = calloc(1, sizeof(*sig));
  if (!sig) return -ENOMEM;
  int rc = kfd_make_buffer(kfd, 4096, KFD_IOC_ALLOC_MEM_FLAGS_EXECUTABLE, 4096, &sig->bo);
  if (rc) {
    free(sig);
    return rc;
  }
  sig->kfd = kfd;
  sig->hdr = (struct kfd_signal *)sig->bo->mapping;
  memset(sig->hdr, 0, sizeof(*sig->hdr));
  sig->hdr->kind = 1; /* AMD_SIGNAL_KIND_USER */
  __atomic_store_n(&sig->hdr->value, initial_value, __ATOMIC_RELEASE);
  sig->next = kfd->signals;
  kfd->signals = sig;
  *out = sig;
  return 0;
}

void kiln_kfd_signal_destroy(kiln_kfd_signal *sig) {
  if (!sig) return;
  kiln_kfd *kfd = sig->kfd;
  if (kfd) {
    for (struct kiln_kfd_signal **link = &kfd->signals; *link; link = &(*link)->next)
      if (*link == sig) {
        *link = sig->next;
        break;
      }
  }
  if (sig->bo) kiln_kfd_buffer_free(sig->bo);
  free(sig);
}

void kiln_kfd_signal_store(kiln_kfd_signal *sig, int64_t value) {
  if (!sig || !sig->hdr) return;
  __atomic_store_n(&sig->hdr->value, value, __ATOMIC_RELEASE);
}

int64_t kiln_kfd_signal_load(const kiln_kfd_signal *sig) {
  if (!sig || !sig->hdr) return 0;
  return __atomic_load_n(&sig->hdr->value, __ATOMIC_ACQUIRE);
}

int kiln_kfd_signal_wait(const kiln_kfd_signal *sig,
                           int64_t expected_value, uint32_t timeout_ms) {
  if (!sig || !sig->hdr) return -EINVAL;
  return wait_signal_value(&sig->hdr->value, expected_value, timeout_ms);
}

/* ---- Doorbells & AQL queues -------------------------------------------- */

static int kfd_doorbells(kiln_kfd *kfd) {
  if (kfd->doorbells) return 0;
  uint64_t va = 0, va_size = 0, handle = 0, mmap_offset = 0;
  int rc = kfd_alloc_map_flags(kfd, KFD_DOORBELL_PAGE_BYTES,
                               KFD_IOC_ALLOC_MEM_FLAGS_DOORBELL |
                                   KFD_IOC_ALLOC_MEM_FLAGS_WRITABLE |
                                   KFD_IOC_ALLOC_MEM_FLAGS_COHERENT,
                               &va, &va_size, &handle, &mmap_offset);
  if (rc) return rc;
  kiln_kfd_buffer *buffer = calloc(1, sizeof(*buffer));
  if (!buffer) {
    struct kfd_ioctl_free_memory_of_gpu_args free_args = {.handle = handle};
    (void)call_ioctl(kfd->fd, AMDKFD_IOC_FREE_MEMORY_OF_GPU, &free_args);
    kfd_va_free(kfd, va, va_size);
    return -ENOMEM;
  }
  buffer->kfd = kfd;
  buffer->handle = handle;
  buffer->size = KFD_DOORBELL_PAGE_BYTES;
  buffer->address = va;
  buffer->va_alloc_size = va_size;
  buffer->mmap_offset = mmap_offset;
  buffer->next = kfd->buffers;
  kfd->buffers = buffer;
  uint64_t offset = KILN_KFD_MMAP_TYPE_DOORBELL | KILN_KFD_MMAP_GPU_ID(kfd->gpu_id);
  void *mapping = mmap(NULL, KFD_DOORBELL_PAGE_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED,
                       kfd->fd, (off_t)offset);
  if (mapping == MAP_FAILED) {
    int rc_map = -errno;
    kiln_kfd_buffer_free(buffer);
    return rc_map;
  }
  buffer->mapping = mapping;
  buffer->mapping_size = KFD_DOORBELL_PAGE_BYTES;
  kfd->doorbells = mapping;
  return 0;
}

static uint32_t kfd_pow2_ceil(uint32_t value) {
  if (value <= 16) return 16;
  value--;
  value |= value >> 1;
  value |= value >> 2;
  value |= value >> 4;
  value |= value >> 8;
  value |= value >> 16;
  return value + 1;
}

static int kfd_queue_create_aql(kiln_kfd *kfd, uint32_t ring_entries,
                                kiln_kfd_queue **out) {
  if (!out) return -EINVAL;
  *out = NULL;
  if (check_kfd(kfd) || !kfd->cwsr_size) return -EINVAL;
  if (ring_entries > (1u << 20)) return -EINVAL;

  kiln_kfd_queue *queue = calloc(1, sizeof(*queue));
  if (!queue) return -ENOMEM;
  queue->kfd = kfd;
  queue->ring_entries = kfd_pow2_ceil(ring_entries);
  queue->ring_mask = queue->ring_entries - 1;
  /* Ring minimum is 4096 bytes (64 AQL packets) for GFX9+ AQL wraparound. */
  if (queue->ring_entries < 64u) {
    queue->ring_entries = 64u;
    queue->ring_mask = 63u;
  }
  uint64_t ring_bytes = (uint64_t)queue->ring_entries * 64;

  int rc = kfd_doorbells(kfd);
  if (rc) goto fail;

  /* The kernel's AQL workaround halves the BO and maps it at twice its BO
   * size, so request 2x the usable ring and expose only the usable half. */
  rc = kfd_make_buffer(kfd, ring_bytes * 2,
                       KFD_IOC_ALLOC_MEM_FLAGS_EXECUTABLE |
                       KFD_IOC_ALLOC_MEM_FLAGS_UNCACHED |
                       KFD_IOC_ALLOC_MEM_FLAGS_AQL_QUEUE_MEM,
                       ring_bytes, &queue->ring);
  if (rc) goto fail;
  queue->packets = queue->ring->mapping;

  uint64_t control_size = 4096;
  rc = kfd_make_buffer(kfd, control_size, KFD_IOC_ALLOC_MEM_FLAGS_EXECUTABLE,
                       control_size, &queue->control);
  if (rc) goto fail;
  if (kfd->num_xcc <= 1u) {
    rc = kfd_make_buffer(kfd, control_size, KFD_IOC_ALLOC_MEM_FLAGS_EXECUTABLE,
                         control_size, &queue->eop);
    if (rc) goto fail;
  }

  rc = kfd_make_buffer(kfd, control_size, KFD_IOC_ALLOC_MEM_FLAGS_EXECUTABLE,
                       control_size, &queue->signal);
  if (rc) goto fail;
  struct kfd_signal *signal = queue->signal->mapping;
  memset(signal, 0, sizeof(*signal));
  signal->kind = 1; /* AMD_SIGNAL_KIND_USER */
  queue->signal_ptr = &signal->value;

  uint32_t xcc = kfd->num_xcc ? kfd->num_xcc : 1u;
  uint64_t cwsr_bytes = align_up_u64(((uint64_t)kfd->cwsr_size + kfd->debug_memory_size) * xcc, 4096ULL);
  rc = kfd_make_buffer(kfd, cwsr_bytes, 0, cwsr_bytes, &queue->cwsr);
  if (rc) goto fail;

  memset(queue->packets, 0, ring_bytes);
  memset(queue->control->mapping, 0, control_size);
  if (queue->eop) memset(queue->eop->mapping, 0, control_size);
  memset(queue->cwsr->mapping, 0, cwsr_bytes);
  queue->amd_queue = queue->control->mapping;
  queue->amd_queue->hsa_type = 0;     /* HSA_QUEUE_TYPE_MULTI */
  queue->amd_queue->hsa_features = 1; /* HSA_QUEUE_FEATURE_KERNEL_DISPATCH */
  queue->amd_queue->hsa_base_address = queue->ring->address;
  queue->amd_queue->hsa_size = queue->ring_entries;
  queue->amd_queue->hsa_id = UINT64_MAX;
  queue->amd_queue->group_segment_aperture_base_hi = (uint32_t)(kfd->aperture.lds_base >> 32);
  queue->amd_queue->private_segment_aperture_base_hi = (uint32_t)(kfd->aperture.scratch_base >> 32);
  queue->amd_queue->read_dispatch_id_field_base_byte_offset =
      (uint32_t)offsetof(struct kfd_amd_queue, read_dispatch_id);
  queue->amd_queue->queue_properties = 1u << 1; /* AMD_QUEUE_PROPERTIES_IS_PTR64 */

  struct kfd_ioctl_create_queue_args args;
  memset(&args, 0, sizeof(args));
  args.ring_base_address = queue->ring->address;
  args.ring_size = (uint32_t)ring_bytes;
  args.gpu_id = kfd->gpu_id;
  args.queue_type = KFD_IOC_QUEUE_TYPE_COMPUTE_AQL;
  queue->queue_type = (uint32_t)args.queue_type;
  args.queue_percentage = 100;
  args.queue_priority = 7;
  args.write_pointer_address = queue->control->address +
                               offsetof(struct kfd_amd_queue, write_dispatch_id);
  args.read_pointer_address = queue->control->address +
                              offsetof(struct kfd_amd_queue, read_dispatch_id);
  if (queue->eop) {
    args.eop_buffer_address = queue->eop->address;
    args.eop_buffer_size = 4096;
  }
  args.ctx_save_restore_address = queue->cwsr->address;
  args.ctx_save_restore_size = kfd->cwsr_size;
  args.ctl_stack_size = kfd->ctl_stack_size ? kfd->ctl_stack_size : 16384u;
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_CREATE_QUEUE, &args);
  if (rc == -EINVAL && kfd->cwsr_size_alt && kfd->cwsr_size_alt != kfd->cwsr_size) {
    uint64_t alt_bytes = align_up_u64(((uint64_t)kfd->cwsr_size_alt + kfd->debug_memory_size) * xcc, 4096ULL);
    kiln_kfd_buffer *alt_cwsr = NULL;
    if (kfd_make_buffer(kfd, alt_bytes, 0, alt_bytes, &alt_cwsr) == 0) {
      memset(alt_cwsr->mapping, 0, alt_bytes);
      kiln_kfd_buffer_free(queue->cwsr);
      queue->cwsr = alt_cwsr;
      args.ctx_save_restore_address = queue->cwsr->address;
      args.ctx_save_restore_size = kfd->cwsr_size_alt;
      rc = call_ioctl(kfd->fd, AMDKFD_IOC_CREATE_QUEUE, &args);
      if (rc == 0) {
        kfd->cwsr_size = kfd->cwsr_size_alt;
      }
    }
  }
  if (rc) goto fail;
  queue->queue_id = args.queue_id;
  queue->created = 1;

  size_t doorbell_page_mask = KFD_DOORBELL_PAGE_BYTES - 1;
  size_t doorbell_offset = (size_t)(args.doorbell_offset & doorbell_page_mask);
  if (doorbell_offset + sizeof(uint64_t) > KFD_DOORBELL_PAGE_BYTES) {
    rc = -EINVAL;
    goto fail;
  }
  queue->doorbell_offset = args.doorbell_offset;
  queue->doorbell = (volatile uint64_t *)((unsigned char *)kfd->doorbells + doorbell_offset);

  queue->next = kfd->queues;
  kfd->queues = queue;
  *out = queue;
  return 0;

fail:
  kiln_kfd_queue_destroy(queue);
  return rc;
}

void kiln_kfd_queue_destroy(kiln_kfd_queue *queue) {
  if (!queue) return;
  kiln_kfd *kfd = queue->kfd;
  if (kfd && kfd->fd >= 0 && queue->created) {
    struct kfd_ioctl_destroy_queue_args args = {.queue_id = queue->queue_id};
    (void)call_ioctl(kfd->fd, AMDKFD_IOC_DESTROY_QUEUE, &args);
  }
  if (kfd) {
    for (struct kiln_kfd_queue **link = &kfd->queues; *link; link = &(*link)->next)
      if (*link == queue) {
        *link = queue->next;
        break;
      }
  }
  if (queue->ring) kiln_kfd_buffer_free(queue->ring);
  if (queue->control) kiln_kfd_buffer_free(queue->control);
  if (queue->eop) kiln_kfd_buffer_free(queue->eop);
  if (queue->signal) kiln_kfd_buffer_free(queue->signal);
  if (queue->cwsr) kiln_kfd_buffer_free(queue->cwsr);
  if (queue->scratch) kiln_kfd_buffer_free(queue->scratch);
  free(queue);
}

/* Program the queue's scratch descriptor across GFX9 (CDNA), GFX10/11, and GFX12. */
static int kfd_prepare_scratch(kiln_kfd_queue *queue, uint32_t per_thread) {
  if (!per_thread) return 0;
  if (per_thread > 262128u) return -E2BIG;
  if (per_thread <= queue->scratch_per_thread) return 0;
  kiln_kfd *kfd = queue->kfd;
  if (!kfd->compute_units || !kfd->scratch_slots_per_cu || !kfd->shader_engines)
    return -ENOTSUP;
  if (queue->timed_out) return -EIO;
  if (queue->scratch) {
    /* Wait for any in-flight dispatches before replacing the scratch buffer. */
    if (queue->retired_dispatches != queue->amd_queue->write_dispatch_id) {
      int wrc = kiln_kfd_queue_wait_idle(queue, kiln_kfd_default_timeout_ms());
      if (wrc) return wrc;
    }
    kiln_kfd_buffer_free(queue->scratch);
    queue->scratch = NULL;
    queue->scratch_per_thread = 0;
  }

  uint32_t gfx_major = kfd->gfx_version / 10000u;
  uint32_t lanes, granule, srd3;
  if (gfx_major == 9u) {
    lanes = 64u;
    granule = 1024u;
    per_thread = (per_thread + 15u) & ~15u; /* 1024 / 64 */
    srd3 = 0x00800000u;
  } else if (gfx_major >= 12u) {
    lanes = 32u;
    granule = 256u;
    per_thread = (per_thread + 7u) & ~7u;
    srd3 = 0x20014facu;
  } else {
    /* GFX10 / GFX11 / GFX11.5 */
    lanes = 32u;
    granule = 256u;
    per_thread = (per_thread + 7u) & ~7u;
    srd3 = 0x20814facu;
  }

  uint32_t xcc = kfd->num_xcc ? kfd->num_xcc : 1u;
  uint64_t waves_per_xcc = (uint64_t)kfd->compute_units * kfd->scratch_slots_per_cu;
  uint64_t total_waves = waves_per_xcc * xcc;
  uint64_t wave_bytes = (uint64_t)per_thread * lanes;
  uint64_t size = align_up_u64(wave_bytes * total_waves, 65536ULL);
  if (size > UINT32_MAX) return -E2BIG;
  int rc = kfd_make_buffer(kfd, size, 0, 0, &queue->scratch);
  if (rc) return rc;

  uint32_t wave_granules = (uint32_t)((wave_bytes + granule - 1u) / granule);
  uint32_t se_per_xcc = kfd->shader_engines / xcc;
  if (!se_per_xcc) se_per_xcc = kfd->shader_engines;
  uint32_t waves_per_engine = (uint32_t)(waves_per_xcc / se_per_xcc);
  if (waves_per_engine > 0xfffu) waves_per_engine = 0xfffu;
  struct kfd_amd_queue *amd = queue->amd_queue;
  uint64_t base = queue->scratch->address;
  amd->scratch_resource_descriptor[0] = (uint32_t)base;
  amd->scratch_resource_descriptor[1] = (uint32_t)(base >> 32) | (1u << 30);
  amd->scratch_resource_descriptor[2] = (uint32_t)size;
  amd->scratch_resource_descriptor[3] = srd3;
  amd->compute_tmpring_size = waves_per_engine | (wave_granules << 12);
  amd->scratch_backing_memory_location = base;
  amd->scratch_backing_memory_byte_size = size;
  amd->scratch_wave64_lane_byte_size = (per_thread * lanes) / 64u;
  queue->scratch_per_thread = per_thread;
  return 0;
}

/* One AQL kernel-dispatch packet, 64 bytes, matching hsa_kernel_dispatch_packet_t. */
struct aql_dispatch {
  uint16_t header;
  uint16_t setup;
  uint16_t workgroup_size[3];
  uint16_t reserved0;
  uint32_t grid_size[3];
  uint32_t private_segment_size;
  uint32_t group_segment_size;
  uint64_t kernel_object;
  uint64_t kernarg_address;
  uint64_t reserved2;
  uint64_t completion_signal;
};
_Static_assert(sizeof(struct aql_dispatch) == 64, "AQL dispatch packet size");

/* One AQL barrier-and packet, 64 bytes, matching hsa_barrier_and_packet_t. */
struct aql_barrier_and {
  uint16_t header;
  uint16_t reserved0;
  uint32_t reserved1;
  uint64_t dep_signal[5];
  uint64_t reserved2;
  uint64_t completion_signal;
};
_Static_assert(sizeof(struct aql_barrier_and) == 64, "AQL barrier packet size");

/* One AMD AQL VENDOR_SPECIFIC PM4_IB packet, 64 bytes (format == 1). */
struct aql_pm4_ib {
  uint16_t header;
  uint16_t pm4_ib_format;
  uint32_t pm4_ib_command[4];
  uint32_t dw_count_remain;
  uint32_t reserved[8];
  uint64_t completion_signal;
};
_Static_assert(sizeof(struct aql_pm4_ib) == 64, "AQL PM4_IB packet size");

#define AQL_PACKET_TYPE_VENDOR_SPECIFIC 0u
#define AQL_PACKET_TYPE_KERNEL_DISPATCH 2u
#define AQL_PACKET_TYPE_BARRIER_AND 3u
#define AMD_AQL_FORMAT_PM4_IB 1u
#define AQL_PACKET_HEADER(type, barrier, acquire, release) \
  ((uint16_t)((type) | (((barrier) ? 1u : 0u) << 8) | (((acquire) & 0x3u) << 9) | (((release) & 0x3u) << 11)))

static void kfd_ring_doorbell(kiln_kfd_queue *queue, uint64_t dispatch_id) {
  __atomic_store_n(&queue->amd_queue->write_dispatch_id, dispatch_id + 1, __ATOMIC_RELEASE);
#if defined(__x86_64__) || defined(__i386__)
  __asm__ __volatile__("sfence" ::: "memory");
#elif defined(__aarch64__)
  __asm__ __volatile__("dsb st" ::: "memory");
#else
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
  __atomic_store_n(queue->doorbell, dispatch_id, __ATOMIC_RELEASE);
  queue->doorbell_dispatch_id = dispatch_id + 1;
}

static int kfd_enqueue_dispatch(kiln_kfd_queue *queue,
                                const struct kiln_kfd_dispatch *d,
                                uint64_t signal_va, int barrier,
                                uint64_t *out_dispatch_id) {
  if (!queue || !d || !queue->kfd || !queue->amd_queue) return -EINVAL;
  if (!d->kernel_object || !d->block[0] || !d->block[1] || !d->block[2]) return -EINVAL;
  if (queue->timed_out) return -EIO;
  uint64_t threads = 1;
  for (unsigned i = 0; i < 3; ++i) {
    if (!d->grid[i] || d->block[i] > 1024u) return -EINVAL;
    threads *= d->block[i];
  }
  if (threads > 1024u) return -EINVAL;
  if (d->private_segment_size) {
    int rc = kfd_prepare_scratch(queue, d->private_segment_size);
    if (rc) return rc;
  }

  uint64_t dispatch_id = queue->amd_queue->write_dispatch_id;
  /* Reserve 1 slot so kiln_kfd_queue_wait_idle can always emit a barrier. */
  if (dispatch_id < queue->retired_dispatches ||
      dispatch_id - queue->retired_dispatches >= queue->ring_entries - 1u)
    return -EBUSY;

  uint32_t slot = (uint32_t)dispatch_id & queue->ring_mask;
  struct aql_dispatch *packet = (struct aql_dispatch *)&queue->packets[slot * 16];
  packet->setup = (d->grid[2] > 1 || d->block[2] > 1) ? 3u :
                  (d->grid[1] > 1 || d->block[1] > 1) ? 2u : 1u;
  packet->workgroup_size[0] = (uint16_t)d->block[0];
  packet->workgroup_size[1] = (uint16_t)d->block[1];
  packet->workgroup_size[2] = (uint16_t)d->block[2];
  packet->reserved0 = 0;
  packet->grid_size[0] = d->grid[0];
  packet->grid_size[1] = d->grid[1];
  packet->grid_size[2] = d->grid[2];
  packet->private_segment_size = d->private_segment_size;
  packet->group_segment_size = d->group_segment_size;
  packet->kernel_object = d->kernel_object;
  packet->kernarg_address = d->kernarg_address;
  packet->reserved2 = 0;
  packet->completion_signal = signal_va;

  /* Use SYSTEM acquire on the first dispatch after idle so GPU L2 sees host writes.
   * For chained async kernels:
   *   barrier == 0: no barrier, acquire=0
   *   barrier == 1 or 2: barrier=1, acquire=1 (safe AGENT coherence for general callers)
   *   barrier == 3: barrier=1, acquire=0 (opt-in for shader-coherent glc/dlc kernels)
   * KILN_KFD_SCOPE env var (0|1|2) overrides when explicitly set. */
  static int scope_env = -2;
  if (scope_env == -2) {
    const char *env = getenv("KILN_KFD_SCOPE");
    scope_env = (env && env[0]) ? atoi(env) : -1;
  }
  uint32_t hw_barrier = barrier ? 1u : 0u;
  uint32_t acquire_scope;
  if (signal_va || dispatch_id == queue->retired_dispatches) {
    acquire_scope = 2u;
  } else if (scope_env >= 0) {
    acquire_scope = (barrier >= 2 && barrier != 3) ? 1u : ((hw_barrier && scope_env >= 1) ? 1u : 0u);
  } else {
    acquire_scope = (barrier == 1 || barrier == 2) ? 1u : 0u;
  }
  /* Multi-XCC GPUs (e.g. CDNA3 gfx942 with 8 XCCs) have per-XCC L2 caches, so
   * every non-shader-coherent producer dispatch (including barrier == 0) must
   * release its dirty L2 lines to AGENT scope for any future consumer on another
   * XCC; barrier == 3 opts out for shader-coherent (sc0/sc1) kernels. */
  uint32_t release_scope;
  if (signal_va) {
    release_scope = 2u;
  } else if (scope_env >= 0) {
    release_scope = (scope_env >= 2) ? 1u : 0u;
  } else {
    release_scope = (queue->kfd->num_xcc > 1u && barrier != 3) ? 1u : 0u;
  }
  __atomic_store_n(&packet->header,
                   AQL_PACKET_HEADER(AQL_PACKET_TYPE_KERNEL_DISPATCH, hw_barrier,
                                     acquire_scope, release_scope),
                   __ATOMIC_RELEASE);
  /* Ring immediately on first dispatch after idle (zero launch latency), on
   * signalled dispatches, or every 32 batched packets; callers can also call
   * kiln_kfd_queue_flush() at graph boundaries. */
  if (signal_va || dispatch_id == queue->retired_dispatches ||
      (dispatch_id + 1u - queue->doorbell_dispatch_id) >= 32u) {
    kfd_ring_doorbell(queue, dispatch_id);
  } else {
    __atomic_store_n(&queue->amd_queue->write_dispatch_id, dispatch_id + 1, __ATOMIC_RELEASE);
  }
  if (out_dispatch_id) *out_dispatch_id = dispatch_id;
  return 0;
}

int kiln_kfd_queue_flush(kiln_kfd_queue *queue) {
  if (!queue || !queue->kfd || !queue->amd_queue) return -EINVAL;
  if (queue->timed_out) return -EIO;
  uint64_t write_id = queue->amd_queue->write_dispatch_id;
  if (write_id > queue->doorbell_dispatch_id) {
    kfd_ring_doorbell(queue, write_id - 1u);
  }
  return 0;
}

int kiln_kfd_dispatch_async(kiln_kfd_queue *queue,
                              const struct kiln_kfd_dispatch *d,
                              kiln_kfd_signal *completion_signal,
                              int barrier) {
  uint64_t signal_va = completion_signal ? completion_signal->bo->address : 0;
  return kfd_enqueue_dispatch(queue, d, signal_va, barrier, NULL);
}

int kiln_kfd_dispatch_batch(kiln_kfd_queue *queue,
                              const struct kiln_kfd_batch_item *items,
                              uint32_t count) {
  if (!queue || !queue->kfd || !queue->amd_queue) return -EINVAL;
  if (count && !items) return -EINVAL;
  if (queue->timed_out) return -EIO;
  if (count == 0) return 0;

  static int scope_env = -2;
  if (scope_env == -2) {
    const char *env = getenv("KILN_KFD_SCOPE");
    scope_env = (env && env[0]) ? atoi(env) : -1;
  }

  for (uint32_t i = 0; i < count; ++i) {
    const struct kiln_kfd_dispatch *d = &items[i].dispatch;
    int barrier = items[i].barrier;
    if (d->private_segment_size) {
      int rc = kfd_prepare_scratch(queue, d->private_segment_size);
      if (rc) return rc;
    }
    uint64_t dispatch_id = queue->amd_queue->write_dispatch_id;
    if (dispatch_id < queue->retired_dispatches ||
        dispatch_id - queue->retired_dispatches >= queue->ring_entries - 1u) {
      int wrc = kiln_kfd_queue_wait_idle(queue, kiln_kfd_default_timeout_ms());
      if (wrc) return wrc;
      dispatch_id = queue->amd_queue->write_dispatch_id;
    }

    uint32_t slot = (uint32_t)dispatch_id & queue->ring_mask;
    struct aql_dispatch *packet = (struct aql_dispatch *)&queue->packets[slot * 16];
    packet->setup = (d->grid[2] > 1 || d->block[2] > 1) ? 3u :
                    (d->grid[1] > 1 || d->block[1] > 1) ? 2u : 1u;
    packet->workgroup_size[0] = (uint16_t)d->block[0];
    packet->workgroup_size[1] = (uint16_t)d->block[1];
    packet->workgroup_size[2] = (uint16_t)d->block[2];
    packet->reserved0 = 0;
    packet->grid_size[0] = d->grid[0];
    packet->grid_size[1] = d->grid[1];
    packet->grid_size[2] = d->grid[2];
    packet->private_segment_size = d->private_segment_size;
    packet->group_segment_size = d->group_segment_size;
    packet->kernel_object = d->kernel_object;
    packet->kernarg_address = d->kernarg_address;
    packet->reserved2 = 0;
    packet->completion_signal = 0;

    uint32_t hw_barrier = barrier ? 1u : 0u;
    uint32_t acquire_scope;
    if (dispatch_id == queue->retired_dispatches) {
      acquire_scope = 2u;
    } else if (scope_env >= 0) {
      acquire_scope = (barrier >= 2 && barrier != 3) ? 1u : ((hw_barrier && scope_env >= 1) ? 1u : 0u);
    } else {
      acquire_scope = (barrier == 1 || barrier == 2) ? 1u : 0u;
    }
    uint32_t release_scope;
    if (scope_env >= 0) {
      release_scope = (scope_env >= 2) ? 1u : 0u;
    } else {
      release_scope = (queue->kfd->num_xcc > 1u && barrier != 3) ? 1u : 0u;
    }
    __atomic_store_n(&packet->header,
                     AQL_PACKET_HEADER(AQL_PACKET_TYPE_KERNEL_DISPATCH, hw_barrier,
                                       acquire_scope, release_scope),
                     __ATOMIC_RELEASE);

    if (dispatch_id == queue->retired_dispatches ||
        (dispatch_id + 1u - queue->doorbell_dispatch_id) >= 64u) {
      kfd_ring_doorbell(queue, dispatch_id);
    } else {
      __atomic_store_n(&queue->amd_queue->write_dispatch_id, dispatch_id + 1, __ATOMIC_RELEASE);
    }
  }

  return kiln_kfd_queue_flush(queue);
}

int kiln_kfd_submit_pm4_ib(kiln_kfd_queue *queue,
                             uint64_t ib_va,
                             uint32_t ib_dwords) {
  if (!queue || !queue->kfd || !queue->amd_queue) return -EINVAL;
  if (!ib_va || (ib_va & 3u) || !ib_dwords || ib_dwords > 0xFFFFFu) return -EINVAL;
  if (queue->timed_out) return -EIO;

  uint64_t dispatch_id = queue->amd_queue->write_dispatch_id;
  if (dispatch_id < queue->retired_dispatches ||
      dispatch_id - queue->retired_dispatches >= queue->ring_entries - 1u) {
    int wrc = kiln_kfd_queue_wait_idle(queue, kiln_kfd_default_timeout_ms());
    if (wrc) return wrc;
    dispatch_id = queue->amd_queue->write_dispatch_id;
  }

  uint32_t slot = (uint32_t)dispatch_id & queue->ring_mask;
  struct aql_pm4_ib *pkt = (struct aql_pm4_ib *)&queue->packets[slot * 16];
  memset((unsigned char *)pkt + 2, 0, sizeof(*pkt) - 2);
  /* PACKET3_INDIRECT_BUFFER (op 0x3F, 3 payload dwords, no shader_type bit). */
  pkt->pm4_ib_command[0] = 0xC0023F00u;
  pkt->pm4_ib_command[1] = (uint32_t)ib_va;
  pkt->pm4_ib_command[2] = (uint32_t)(ib_va >> 32);
  pkt->pm4_ib_command[3] = (ib_dwords & 0xFFFFFu) | (1u << 23); /* VALID = 1 */
  pkt->dw_count_remain = 10u;
  pkt->completion_signal = 0;

  uint32_t hdr = (uint32_t)AQL_PACKET_HEADER(AQL_PACKET_TYPE_VENDOR_SPECIFIC, 1u, 2u, 2u) |
                 ((uint32_t)AMD_AQL_FORMAT_PM4_IB << 16);
  __atomic_store_n((uint32_t *)pkt, hdr, __ATOMIC_RELEASE);
  kfd_ring_doorbell(queue, dispatch_id);
  return 0;
}

int kiln_kfd_queue_wait_idle(kiln_kfd_queue *queue, uint32_t timeout_ms) {
  if (!queue || !queue->kfd || !queue->amd_queue) return -EINVAL;
  if (queue->timed_out) return -EIO;
  uint64_t dispatch_id = queue->amd_queue->write_dispatch_id;
  if (dispatch_id == queue->retired_dispatches) return 0;
  if (dispatch_id < queue->retired_dispatches ||
      dispatch_id - queue->retired_dispatches >= queue->ring_entries)
    return -EBUSY;

  uint32_t slot = (uint32_t)dispatch_id & queue->ring_mask;
  struct aql_barrier_and *pkt = (struct aql_barrier_and *)&queue->packets[slot * 16];
  memset((unsigned char *)pkt + 2, 0, sizeof(*pkt) - 2);
  __atomic_store_n(queue->signal_ptr, 1LL, __ATOMIC_RELEASE);
  pkt->completion_signal = queue->signal->address;
  __atomic_store_n(&pkt->header,
                   AQL_PACKET_HEADER(AQL_PACKET_TYPE_BARRIER_AND, 1u, 2u, 2u),
                   __ATOMIC_RELEASE);
  kfd_ring_doorbell(queue, dispatch_id);

  int rc = wait_signal_value(queue->signal_ptr, 0, timeout_ms);
  if (rc == -ETIMEDOUT) {
    queue->timed_out = 1;
    return rc;
  }
  if (!rc) queue->retired_dispatches = dispatch_id + 1;
  return rc;
}

int kiln_kfd_dispatch(kiln_kfd_queue *queue, const struct kiln_kfd_dispatch *d) {
  if (!queue || !d || !queue->kfd || !queue->amd_queue) return -EINVAL;
  if (queue->timed_out) return -EIO;

  __atomic_store_n(queue->signal_ptr, 1LL, __ATOMIC_RELEASE);
  uint64_t dispatch_id = 0;
  int rc = kfd_enqueue_dispatch(queue, d, queue->signal->address, 0, &dispatch_id);
  if (rc) return rc;

  rc = wait_signal_value(queue->signal_ptr, 0, kiln_kfd_default_timeout_ms());
  if (rc == -ETIMEDOUT) {
    queue->timed_out = 1;
    return rc;
  }
  if (!rc) queue->retired_dispatches = dispatch_id + 1;
  return rc;
}

void kiln_kfd_close(kiln_kfd *kfd) {
  if (!kfd) return;
  while (kfd->queues) kiln_kfd_queue_destroy(kfd->queues);
  while (kfd->signals) kiln_kfd_signal_destroy(kfd->signals);
  while (kfd->buffers) kiln_kfd_buffer_free(kfd->buffers);
  kfd_va_fini(kfd);
  if (kfd->has_va_slot) {
    pthread_mutex_lock(&g_kfd_fd_lock);
    for (unsigned i = 0; i < g_kfd_acquired_vm_count; ++i) {
      if (g_kfd_acquired_vms[i].gpu_id == kfd->gpu_id &&
          g_kfd_acquired_vms[i].drm_fd == kfd->drm_fd) {
        g_kfd_acquired_vms[i].active_slots &= ~(1ULL << kfd->va_slot_bit);
        if (g_kfd_acquired_vms[i].active_slots == 0u) {
          g_kfd_acquired_vms[i].gpu_id = 0u;
          g_kfd_acquired_vms[i].drm_fd = -1;
        }
        break;
      }
    }
    pthread_mutex_unlock(&g_kfd_fd_lock);
  }
  kfd_release_fd(kfd->fd, kfd->shared_fd);
  free(kfd);
}

/* ---- SDMA queues ------------------------------------------------------- */

static int kfd_queue_create_sdma(kiln_kfd *kfd, uint32_t queue_type,
                                 uint32_t ring_entries,
                                 kiln_kfd_queue **out) {
  if (!out) return -EINVAL;
  *out = NULL;
  if (check_kfd(kfd)) return -EINVAL;
  if (!ring_entries || ring_entries > (1u << 20)) return -EINVAL;

  kiln_kfd_queue *queue = calloc(1, sizeof(*queue));
  if (!queue) return -ENOMEM;
  queue->kfd = kfd;
  queue->ring_entries = kfd_pow2_ceil(ring_entries);
  queue->ring_mask = queue->ring_entries - 1;
  uint64_t ring_bytes = (uint64_t)queue->ring_entries * 4;
  if (ring_bytes < KFD_MIN_QUEUE_RING_SIZE) ring_bytes = KFD_MIN_QUEUE_RING_SIZE;

  int rc = kfd_doorbells(kfd);
  if (rc) goto fail;

  rc = kfd_make_buffer(kfd, ring_bytes, KFD_IOC_ALLOC_MEM_FLAGS_UNCACHED,
                       ring_bytes, &queue->ring);
  if (rc) goto fail;
  queue->packets = NULL;

  uint64_t control_size = 4096;
  rc = kfd_make_buffer(kfd, control_size, KFD_IOC_ALLOC_MEM_FLAGS_UNCACHED,
                       control_size, &queue->control);
  if (rc) goto fail;
  memset(queue->control->mapping, 0, control_size);
  /* wptr at offset 0 (64-bit), rptr at offset 8, completion fence at offset 64. */
  queue->wptr_mem = (volatile uint64_t *)queue->control->mapping;
  queue->fence_mem = (volatile uint32_t *)((unsigned char *)queue->control->mapping +
                                           KFD_SDMA_FENCE_OFFSET);

  struct kfd_ioctl_create_queue_args args;
  memset(&args, 0, sizeof(args));
  args.ring_base_address = queue->ring->address;
  args.ring_size = (uint32_t)ring_bytes;
  args.gpu_id = kfd->gpu_id;
  args.queue_type = queue_type;
  args.queue_percentage = 100;
  args.queue_priority = 7;
  args.write_pointer_address = queue->control->address;
  args.read_pointer_address = queue->control->address + 8;
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_CREATE_QUEUE, &args);
  if (rc) goto fail;
  queue->queue_id = args.queue_id;
  queue->created = 1;
  queue->queue_type = queue_type;
  queue->ring_dwords = (uint32_t)(ring_bytes / 4);

  size_t mask = KFD_DOORBELL_PAGE_BYTES - 1;
  size_t off = (size_t)(args.doorbell_offset & mask);
  if (off + sizeof(uint64_t) > KFD_DOORBELL_PAGE_BYTES) {
    rc = -EINVAL;
    goto fail;
  }
  queue->doorbell_offset = args.doorbell_offset;
  queue->doorbell = (volatile uint64_t *)((unsigned char *)kfd->doorbells + off);

  queue->next = kfd->queues;
  kfd->queues = queue;
  *out = queue;
  return 0;

fail:
  kiln_kfd_queue_destroy(queue);
  return rc;
}

int kiln_kfd_queue_create_type(kiln_kfd *kfd, uint32_t queue_type,
                                 uint32_t ring_entries, kiln_kfd_queue **out) {
  switch (queue_type) {
  case KFD_IOC_QUEUE_TYPE_COMPUTE_AQL:
  case KFD_IOC_QUEUE_TYPE_COMPUTE:
    return kfd_queue_create_aql(kfd, ring_entries, out);
  case KFD_IOC_QUEUE_TYPE_SDMA:
  case KFD_IOC_QUEUE_TYPE_SDMA_XGMI:
    return kfd_queue_create_sdma(kfd, queue_type, ring_entries, out);
  default:
    return -ENOTSUP;
  }
}

int kiln_kfd_queue_create(kiln_kfd *kfd, uint32_t ring_entries,
                            kiln_kfd_queue **out) {
  return kfd_queue_create_aql(kfd, ring_entries, out);
}

static void sdma_emit_dwords(kiln_kfd_queue *queue, const uint32_t *pkt, uint32_t count) {
  uint32_t *ring = queue->ring->mapping;
  const uint32_t total_dw = queue->ring_dwords;
  uint32_t w = queue->wptr_dwords % total_dw;
  /* Never split an SDMA packet across the ring end: pad tail with NOPs (0) first. */
  if (w + count > total_dw) {
    for (uint32_t i = w; i < total_dw; ++i) ring[i] = 0;
    queue->wptr_dwords += total_dw - w;
    w = 0;
  }
  for (uint32_t i = 0; i < count; ++i) ring[w + i] = pkt[i];
  queue->wptr_dwords += count;
}

int kiln_kfd_sdma_wait_idle(kiln_kfd_queue *queue, uint32_t timeout_ms) {
  if (!queue || (queue->queue_type != KFD_IOC_QUEUE_TYPE_SDMA &&
                 queue->queue_type != KFD_IOC_QUEUE_TYPE_SDMA_XGMI))
    return -EINVAL;
  if (queue->timed_out) return -EIO;
  if (!queue->fence_mem) return -EINVAL;
  uint32_t target = (uint32_t)queue->sdma_seq;
  if (__atomic_load_n(queue->fence_mem, __ATOMIC_ACQUIRE) == target) return 0;
  if (timeout_ms == 0) return -ETIMEDOUT;

  uint64_t deadline = (timeout_ms == UINT32_MAX)
                          ? UINT64_MAX
                          : monotonic_ns() + (uint64_t)timeout_ms * 1000000ULL;
  uint32_t spins = 0;
  while (__atomic_load_n(queue->fence_mem, __ATOMIC_ACQUIRE) != target) {
    if (spins < 8192u) {
      ++spins;
#if defined(__x86_64__) || defined(__i386__)
      __asm__ __volatile__("pause");
#elif defined(__aarch64__)
      __asm__ __volatile__("yield");
#endif
      if ((spins & 0xfffu) == 0 && deadline != UINT64_MAX && monotonic_ns() >= deadline) {
        queue->timed_out = 1;
        return -ETIMEDOUT;
      }
    } else if (spins < 16384u) {
      ++spins;
      sched_yield();
      if ((spins & 0xffu) == 0 && deadline != UINT64_MAX && monotonic_ns() >= deadline) {
        queue->timed_out = 1;
        return -ETIMEDOUT;
      }
    } else {
      if (deadline != UINT64_MAX && monotonic_ns() >= deadline) {
        queue->timed_out = 1;
        return -ETIMEDOUT;
      }
      struct timespec ts = {.tv_sec = 0, .tv_nsec = 50000};
      nanosleep(&ts, NULL);
    }
  }
  return 0;
}

static int sdma_submit_batch(kiln_kfd_queue *queue, uint64_t src, uint64_t dst,
                             uint32_t bytes, int wait_after_last) {
  if (!queue || (queue->queue_type != KFD_IOC_QUEUE_TYPE_SDMA &&
                 queue->queue_type != KFD_IOC_QUEUE_TYPE_SDMA_XGMI))
    return -EINVAL;
  if (!bytes || (bytes & 3u)) return -EINVAL;
  if (!src || !dst || (src & 3u) || (dst & 3u)) return -EINVAL;
  if (queue->timed_out) return -EIO;
  if (!queue->ring || !queue->ring->mapping || queue->ring_dwords < 16u) return -EINVAL;

  uint32_t gfx_major = queue->kfd ? (queue->kfd->gfx_version / 10000u) : 11u;
  uint32_t remaining = bytes;
  uint64_t cur_src = src, cur_dst = dst;
  uint32_t max_chunks_per_batch = (queue->ring_dwords / 2u > 11u)
                                      ? (queue->ring_dwords / 2u - 4u) / 7u
                                      : 1u;
  if (max_chunks_per_batch == 0) max_chunks_per_batch = 1u;

  while (remaining > 0) {
    /* If async submissions are still in flight and we are about to emit another
     * batch, drain first so the ring never overwrites unconsumed packets. */
    if ((uint32_t)__atomic_load_n(queue->fence_mem, __ATOMIC_ACQUIRE) !=
        (uint32_t)queue->sdma_seq) {
      int wrc = kiln_kfd_sdma_wait_idle(queue, kiln_kfd_default_timeout_ms());
      if (wrc) return wrc;
    }

    uint32_t chunks = 0;
    while (remaining > 0 && chunks < max_chunks_per_batch) {
      uint32_t chunk = remaining > KFD_SDMA_MAX_COPY_BYTES ? KFD_SDMA_MAX_COPY_BYTES : remaining;
      uint32_t copy_pkt[7];
      copy_pkt[0] = (1u << 0) | (0u << 8); /* COPY, sub_op COPY_LINEAR */
      copy_pkt[1] = chunk - 1u;
      copy_pkt[2] = 0;
      copy_pkt[3] = (uint32_t)cur_src;
      copy_pkt[4] = (uint32_t)(cur_src >> 32);
      copy_pkt[5] = (uint32_t)cur_dst;
      copy_pkt[6] = (uint32_t)(cur_dst >> 32);
      sdma_emit_dwords(queue, copy_pkt, 7u);
      cur_src += chunk;
      cur_dst += chunk;
      remaining -= chunk;
      ++chunks;
    }

    uint64_t seq = ++queue->sdma_seq;
    uint64_t fence_addr = queue->control->address + KFD_SDMA_FENCE_OFFSET;
    uint32_t fence_pkt[4];
    /* SDMA 6.0 (GFX11+) encodes mtype=3 (UC) in bits [18:16]; SDMA 4/5 uses plain op=5. */
    fence_pkt[0] = (gfx_major >= 11u) ? ((5u << 0) | (3u << 16)) : (5u << 0);
    fence_pkt[1] = (uint32_t)fence_addr;
    fence_pkt[2] = (uint32_t)(fence_addr >> 32);
    fence_pkt[3] = (uint32_t)seq;
    sdma_emit_dwords(queue, fence_pkt, 4u);

    uint64_t wptr_bytes = (uint64_t)queue->wptr_dwords << 2;
    __atomic_store_n(queue->wptr_mem, wptr_bytes, __ATOMIC_RELEASE);
#if defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("sfence" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
    __atomic_store_n(queue->doorbell, wptr_bytes, __ATOMIC_RELEASE);

    if (remaining > 0 || wait_after_last) {
      int wrc = kiln_kfd_sdma_wait_idle(queue, kiln_kfd_default_timeout_ms());
      if (wrc) return wrc;
    }
  }
  return 0;
}

int kiln_kfd_sdma_copy_async(kiln_kfd_queue *queue, uint64_t src, uint64_t dst,
                               uint32_t bytes) {
  return sdma_submit_batch(queue, src, dst, bytes, 0);
}

int kiln_kfd_sdma_copy(kiln_kfd_queue *queue, uint64_t src, uint64_t dst,
                         uint32_t bytes) {
  return sdma_submit_batch(queue, src, dst, bytes, 1);
}
