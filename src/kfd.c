/* SPDX-License-Identifier: MIT */
/* Minimal KFD userspace compute driver. See include/amdoss/kfd.h for why the
 * AQL path exists next to the PM4 render-node path in gpu.c. */
#include "amdoss/kfd.h"

#include <errno.h>
#include <fcntl.h>
#include <amdoss/uapi/kfd_ioctl.h>
#include <stdint.h>
#include <stddef.h>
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
#define AMDOSS_KFD_MMAP_TYPE_SHIFT 62
#define AMDOSS_KFD_MMAP_TYPE_DOORBELL (0x3ULL << AMDOSS_KFD_MMAP_TYPE_SHIFT)
#define AMDOSS_KFD_MMAP_GPU_ID_SHIFT 46
#define AMDOSS_KFD_MMAP_GPU_ID(id) ((((uint64_t)(id)) << AMDOSS_KFD_MMAP_GPU_ID_SHIFT))

struct amdoss_kfd {
  int fd;
  int drm_fd;         /* borrowed; the render node that owns the VM */
  uint32_t gpu_id;
  struct amdoss_kfd_aperture aperture;
  uint64_t next_va;
  uint32_t cwsr_size;
  uint32_t debug_memory_size;
  uint32_t compute_units;
  uint32_t scratch_slots_per_cu;
  uint32_t shader_engines;
  void *doorbells;
  struct amdoss_kfd_buffer *buffers;
  struct amdoss_kfd_queue *queues;
};

struct amdoss_kfd_buffer {
  amdoss_kfd *kfd;
  struct amdoss_kfd_buffer *next;
  uint64_t handle;
  uint64_t size;
  uint64_t address;
  uint64_t mmap_offset;
  uint64_t mapping_size;
  void *mapping;
};

/* AMD runtime signal ABI: completion_signal points to kind, while the CP
 * decrements value. The remaining words hold optional event/timestamp data. */
struct kfd_signal {
  int64_t kind;
  int64_t value;
  uint64_t reserved[6];
};
_Static_assert(sizeof(struct kfd_signal) == 64, "AMD signal size");
_Static_assert(offsetof(struct kfd_signal, value) == 8, "AMD signal value");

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

/* One AQL queue plus its control structures. The ring BO is allocated at twice
 * the CPU-usable size because of the GFX9+ AQL wraparound workaround in
 * amdgpu_amdkfd_gpuvm.c; only the first half is mapped and usable. */
struct amdoss_kfd_queue {
  amdoss_kfd *kfd;
  struct amdoss_kfd_queue *next;
  uint32_t queue_id;
  int created;
  uint32_t ring_entries;
  uint32_t ring_mask;
  struct amdoss_kfd_buffer *ring;
  struct amdoss_kfd_buffer *control;
  struct amdoss_kfd_buffer *eop;
  struct amdoss_kfd_buffer *cwsr;
  struct amdoss_kfd_buffer *scratch;
  uint32_t scratch_per_thread;
  int timed_out;                 /* a dispatch never signalled; its slot may still be live */
  uint64_t retired_dispatches;   /* dispatch ids known complete; the CP never writes the read pointer back */
  volatile uint64_t *doorbell;   /* within kfd->doorbells */
  uint64_t doorbell_offset;      /* raw args.doorbell_offset from CREATE_QUEUE */
  struct kfd_amd_queue *amd_queue;
  struct amdoss_kfd_buffer *signal;
  volatile int64_t *signal_ptr;
  uint32_t *packets;             /* the CPU-usable ring half */
  uint32_t queue_type;           /* KFD_IOC_QUEUE_TYPE_* */
  volatile uint32_t *wptr_mem;   /* SDMA: engine polls this for wptr<<2 */
  uint32_t wptr_dwords;          /* SDMA: producer index, in dwords */
  uint32_t ring_dwords;          /* SDMA: ring capacity, in dwords */
  uint64_t sdma_seq;             /* SDMA: completion fence values issued */
};

#define KFD_DOORBELL_PAGE_BYTES 8192u /* GFX9+: 1024 eight-byte doorbells */
#define KFD_DISPATCH_TIMEOUT_SEC 10

static int call_ioctl(int fd, unsigned long request, void *arg) {
  int rc;
  do { rc = ioctl(fd, request, arg); } while (rc < 0 && errno == EINTR);
  return rc < 0 ? -errno : 0;
}

static int check_kfd(const amdoss_kfd *kfd) {
  return kfd && kfd->fd >= 0 ? 0 : -EINVAL;
}

/* KFD's gpu_id is a topology hash, not the node directory index, so resolve
 * the node by reading each node's gpu_id file. */
static FILE *kfd_topology_properties(uint32_t gpu_id) {
  for (unsigned i = 0; i < 64; ++i) {
    char path[128];
    snprintf(path, sizeof(path), "/sys/class/kfd/kfd/topology/nodes/%u/gpu_id", i);
    FILE *node = fopen(path, "r");
    if (!node) continue;
    unsigned long value = 0;
    int scanned = fscanf(node, "%lu", &value);
    fclose(node);
    if (scanned != 1 || (uint32_t)value != gpu_id) continue;
    snprintf(path, sizeof(path), "/sys/class/kfd/kfd/topology/nodes/%u/properties", i);
    return fopen(path, "r");
  }
  return NULL;
}

static uint32_t kfd_topology_read_u32(uint32_t gpu_id, const char *key, uint32_t fallback) {
  FILE *file = kfd_topology_properties(gpu_id);
  if (!file) return fallback;
  char line[256];
  uint32_t value = fallback;
  while (fgets(line, sizeof(line), file)) {
    char name[128]; unsigned long v = 0;
    if (sscanf(line, "%127s %lu", name, &v) == 2 && !strcmp(name, key)) {
      value = (uint32_t)v; break;
    }
  }
  fclose(file);
  return value;
}

static int kfd_render_minor(int drm_fd, uint32_t *out_minor) {
  struct stat st;
  if (fstat(drm_fd, &st)) return -errno;
  if (!S_ISCHR(st.st_mode)) return -ENODEV;
  *out_minor = minor(st.st_rdev);
  return 0;
}

int amdoss_kfd_open(const char *node, int drm_fd, amdoss_kfd **out) {
  if (!out) return -EINVAL;
  *out = NULL;
  if (drm_fd < 0) return -EINVAL;

  amdoss_kfd *kfd = calloc(1, sizeof(*kfd));
  if (!kfd) return -ENOMEM;
  kfd->fd = -1;
  kfd->drm_fd = drm_fd;

  kfd->fd = open(node ? node : "/dev/kfd", O_RDWR | O_CLOEXEC);
  if (kfd->fd < 0) { int rc = -errno; free(kfd); return rc; }

  struct kfd_ioctl_get_version_args version = {0};
  int rc = call_ioctl(kfd->fd, AMDKFD_IOC_GET_VERSION, &version);
  if (rc) goto fail;

  struct kfd_ioctl_get_process_apertures_args apertures;
  memset(&apertures, 0, sizeof(apertures));
  apertures.num_of_nodes = NUM_OF_SUPPORTED_GPUS;
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_GET_PROCESS_APERTURES, &apertures);
  if (rc) goto fail;
  if (apertures.num_of_nodes == 0) { rc = -ENODEV; goto fail; }
  uint32_t render_minor = 0;
  rc = kfd_render_minor(drm_fd, &render_minor);
  if (rc) goto fail;
  const struct kfd_process_device_apertures *selected = NULL;
  for (uint32_t i = 0; i < apertures.num_of_nodes && i < NUM_OF_SUPPORTED_GPUS; ++i) {
    const struct kfd_process_device_apertures *candidate = &apertures.process_apertures[i];
    uint32_t node_minor = kfd_topology_read_u32(candidate->gpu_id, "drm_render_minor", UINT32_MAX);
    if (node_minor != UINT32_MAX && node_minor == render_minor) {
      selected = candidate;
      break;
    }
  }
  if (!selected) { rc = -ENODEV; goto fail; }
  kfd->gpu_id = selected->gpu_id;
  kfd->aperture.lds_base = selected->lds_base;
  kfd->aperture.lds_limit = selected->lds_limit;
  kfd->aperture.scratch_base = selected->scratch_base;
  kfd->aperture.scratch_limit = selected->scratch_limit;
  kfd->aperture.gpuvm_base = selected->gpuvm_base;
  kfd->aperture.gpuvm_limit = selected->gpuvm_limit;

  /* Bind the process to the DRM VM: after this, KFD and the render node share
   * one address space, so PM4/AQL and amdoss_gpu buffers agree on addresses. */
  struct kfd_ioctl_acquire_vm_args acquire = {
      .drm_fd = (uint32_t)drm_fd, .gpu_id = kfd->gpu_id};
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_ACQUIRE_VM, &acquire);
  if (rc) goto fail;

  kfd->cwsr_size = kfd_topology_read_u32(kfd->gpu_id, "cwsr_size", 0);
  /* debug_memory_size is derived, not published. kfd_queue.c
   * (kfd_queue_ctx_save_restore_size) computes ALIGN(wave_num * 32, 64) with
   * cu_num = simd_count / simd_per_cu / num_xcc and
   * wave_num = gfx < 10.1 ? min(cu_num * 40, array_count /
   * simd_arrays_per_engine * 512) : cu_num * 32. The queue's CWSR mapping must
   * cover cwsr_size + debug_memory_size. */
  uint32_t simd_count = kfd_topology_read_u32(kfd->gpu_id, "simd_count", 0);
  uint32_t simd_per_cu = kfd_topology_read_u32(kfd->gpu_id, "simd_per_cu", 0);
  uint32_t gfx_version = kfd_topology_read_u32(kfd->gpu_id, "gfx_target_version", 0);
  uint32_t num_xcc = kfd_topology_read_u32(kfd->gpu_id, "num_xcc", 1);
  if (!num_xcc) num_xcc = 1;
  kfd->scratch_slots_per_cu = kfd_topology_read_u32(kfd->gpu_id, "max_slots_scratch_cu", 0);
  uint32_t arrays = kfd_topology_read_u32(kfd->gpu_id, "array_count", 0);
  uint32_t arrays_per_engine = kfd_topology_read_u32(kfd->gpu_id, "simd_arrays_per_engine", 0);
  if (arrays_per_engine) kfd->shader_engines = arrays / arrays_per_engine;
  if (simd_per_cu && gfx_version) {
    uint32_t cu_num = simd_count / simd_per_cu / num_xcc;
    kfd->compute_units = cu_num;
    uint64_t waves = (uint64_t)cu_num * 32u;
    if (gfx_version < 100100) {
      waves = (uint64_t)cu_num * 40u;
      uint64_t engine_waves = (uint64_t)kfd->shader_engines * 512u;
      if (arrays_per_engine && engine_waves < waves) waves = engine_waves;
    }
    uint64_t debug_bytes = (waves * 32u + 63u) & ~63ULL;
    if (debug_bytes > UINT32_MAX) { rc = -EOVERFLOW; goto fail; }
    kfd->debug_memory_size = (uint32_t)debug_bytes;
  }

  *out = kfd;
  return 0;

fail:
  amdoss_kfd_close(kfd);
  return rc;
}

uint32_t amdoss_kfd_gpu_id(const amdoss_kfd *kfd) { return kfd ? kfd->gpu_id : 0; }

int amdoss_kfd_aperture(const amdoss_kfd *kfd, struct amdoss_kfd_aperture *out) {
  if (check_kfd(kfd) || !out) return -EINVAL;
  *out = kfd->aperture;
  return 0;
}

static int kfd_pick_va(amdoss_kfd *kfd, uint64_t size, uint64_t *out_va) {
  if (!kfd->next_va) kfd->next_va = kfd->aperture.gpuvm_base;
  uint64_t va = (kfd->next_va + 0xfffffULL) & ~0xfffffULL;
  if (!size || va < kfd->next_va || va > kfd->aperture.gpuvm_limit ||
      size - 1 > kfd->aperture.gpuvm_limit - va) return -ENOSPC;
  *out_va = va;
  kfd->next_va = va + size;
  return 0;
}

static int kfd_alloc_map(amdoss_kfd *kfd, uint64_t size, uint32_t extra_flags,
                         uint64_t *out_va, uint64_t *out_handle, uint64_t *out_mmap) {
  uint64_t va = 0;
  int rc = kfd_pick_va(kfd, size, &va);
  if (rc) return rc;
  /* Bump allocation: on failure below, give the range back if it is still
   * the most recent reservation so a failed map does not leak aperture. */
  uint64_t saved_next_va = va;
  struct kfd_ioctl_alloc_memory_of_gpu_args args;
  memset(&args, 0, sizeof(args));
  args.va_addr = va;
  args.size = size;
  args.gpu_id = kfd->gpu_id;
  args.flags = KFD_IOC_ALLOC_MEM_FLAGS_GTT | KFD_IOC_ALLOC_MEM_FLAGS_WRITABLE |
               KFD_IOC_ALLOC_MEM_FLAGS_COHERENT | extra_flags;
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_ALLOC_MEMORY_OF_GPU, &args);
  if (rc) {
    if (kfd->next_va == va + size) kfd->next_va = saved_next_va;
    return rc;
  }
  /* GPU-mapped so the VM resolves queue/kernarg/scratch pointers. */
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
    if (kfd->next_va == va + size) kfd->next_va = saved_next_va;
    return rc ? rc : -EIO;
  }
  *out_va = args.va_addr;
  *out_handle = args.handle;
  if (out_mmap) *out_mmap = args.mmap_offset;
  return 0;
}

static int kfd_make_buffer(amdoss_kfd *kfd, uint64_t size, uint32_t extra_flags,
                            uint64_t map_size, amdoss_kfd_buffer **out) {
  amdoss_kfd_buffer *buffer = calloc(1, sizeof(*buffer));
  if (!buffer) return -ENOMEM;
  uint64_t va = 0, handle = 0, mmap_offset = 0;
  int rc = kfd_alloc_map(kfd, size, extra_flags, &va, &handle, &mmap_offset);
  if (rc) { free(buffer); return rc; }
  buffer->kfd = kfd;
  buffer->handle = handle;
  buffer->size = size;
  buffer->address = va;
  buffer->mmap_offset = mmap_offset;
  if (map_size) {
    void *mapping = mmap(NULL, map_size, PROT_READ | PROT_WRITE, MAP_SHARED,
                         kfd->drm_fd, (off_t)mmap_offset);
    if (mapping == MAP_FAILED) {
      struct kfd_ioctl_free_memory_of_gpu_args free_args = {.handle = handle};
      (void)call_ioctl(kfd->fd, AMDKFD_IOC_FREE_MEMORY_OF_GPU, &free_args);
      free(buffer);
      return -errno;
    }
    buffer->mapping = mapping;
    buffer->mapping_size = map_size;
  }
  buffer->next = kfd->buffers;
  kfd->buffers = buffer;
  *out = buffer;
  return 0;
}

int amdoss_kfd_buffer_alloc(amdoss_kfd *kfd, uint64_t size, amdoss_kfd_buffer **out) {
  if (!out) return -EINVAL;
  *out = NULL;
  if (check_kfd(kfd) || !size || size > UINT64_MAX - 0x1fff) return -EINVAL;
  size = (size + 0xfff) & ~0xfffULL;
  amdoss_kfd_buffer *buffer = NULL;
  int rc = kfd_make_buffer(kfd, size, 0, size, &buffer);
  if (rc) return rc;
  *out = buffer;
  return 0;
}

void *amdoss_kfd_buffer_map(amdoss_kfd_buffer *buffer) {
  return buffer ? buffer->mapping : NULL;
}

uint64_t amdoss_kfd_buffer_address(const amdoss_kfd_buffer *buffer) {
  return buffer ? buffer->address : 0;
}

uint64_t amdoss_kfd_buffer_size(const amdoss_kfd_buffer *buffer) {
  return buffer ? buffer->size : 0;
}

void amdoss_kfd_buffer_free(amdoss_kfd_buffer *buffer) {
  if (!buffer) return;
  amdoss_kfd *kfd = buffer->kfd;
  if (buffer->mapping) munmap(buffer->mapping, buffer->mapping_size);
  if (kfd) {
    struct kfd_ioctl_free_memory_of_gpu_args args = {.handle = buffer->handle};
    (void)call_ioctl(kfd->fd, AMDKFD_IOC_FREE_MEMORY_OF_GPU, &args);
    for (struct amdoss_kfd_buffer **link = &kfd->buffers; *link; link = &(*link)->next)
      if (*link == buffer) { *link = buffer->next; break; }
  }
  free(buffer);
}

static int kfd_doorbells(amdoss_kfd *kfd) {
  if (kfd->doorbells) return 0;
  uint64_t va = 0, handle = 0, mmap_offset = 0;
  int rc = kfd_alloc_map(kfd, KFD_DOORBELL_PAGE_BYTES,
                         KFD_IOC_ALLOC_MEM_FLAGS_DOORBELL, &va, &handle, &mmap_offset);
  if (rc) return rc;
  (void)va;
  amdoss_kfd_buffer *buffer = calloc(1, sizeof(*buffer));
  if (!buffer) {
    struct kfd_ioctl_free_memory_of_gpu_args free_args = {.handle = handle};
    (void)call_ioctl(kfd->fd, AMDKFD_IOC_FREE_MEMORY_OF_GPU, &free_args);
    return -ENOMEM;
  }
  buffer->kfd = kfd;
  buffer->handle = handle;
  buffer->size = KFD_DOORBELL_PAGE_BYTES;
  buffer->mmap_offset = mmap_offset;
  buffer->next = kfd->buffers;
  kfd->buffers = buffer;
  uint64_t offset = AMDOSS_KFD_MMAP_TYPE_DOORBELL | AMDOSS_KFD_MMAP_GPU_ID(kfd->gpu_id);
  void *mapping = mmap(NULL, KFD_DOORBELL_PAGE_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED,
                       kfd->fd, (off_t)offset);
  if (mapping == MAP_FAILED) {
    int rc_map = -errno;
    amdoss_kfd_buffer_free(buffer);
    return rc_map;
  }
  buffer->mapping = mapping;
  buffer->mapping_size = KFD_DOORBELL_PAGE_BYTES;
  kfd->doorbells = mapping;
  return 0;
}

static uint32_t kfd_pow2_ceil(uint32_t value) {
  if (value <= 16) return 16;
  value--; value |= value >> 1; value |= value >> 2; value |= value >> 4;
  value |= value >> 8; value |= value >> 16;
  return value + 1;
}

static int kfd_queue_create_aql(amdoss_kfd *kfd, uint32_t ring_entries, amdoss_kfd_queue **out) {
  if (!out) return -EINVAL;
  *out = NULL;
  if (check_kfd(kfd) || !kfd->cwsr_size) return -EINVAL;
  if (ring_entries > (1u << 20)) return -EINVAL;

  amdoss_kfd_queue *queue = calloc(1, sizeof(*queue));
  if (!queue) return -ENOMEM;
  queue->kfd = kfd;
  queue->ring_entries = kfd_pow2_ceil(ring_entries);
  queue->ring_mask = queue->ring_entries - 1;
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
  rc = kfd_make_buffer(kfd, control_size, KFD_IOC_ALLOC_MEM_FLAGS_EXECUTABLE, control_size, &queue->control);
  if (rc) goto fail;
  rc = kfd_make_buffer(kfd, control_size, KFD_IOC_ALLOC_MEM_FLAGS_EXECUTABLE, control_size, &queue->eop);
  if (rc) goto fail;

  /* AQL completion signal. The MQD sets NO_UPDATE_RPTR, so the CP does not
   * write the read pointer back to memory; the only completion evidence a
   * userspace queue gets is the per-packet completion signal, which the CP
   * decrements from 1 to 0 when the dispatch retires. */
  rc = kfd_make_buffer(kfd, control_size, KFD_IOC_ALLOC_MEM_FLAGS_EXECUTABLE, control_size, &queue->signal);
  if (rc) goto fail;
  struct kfd_signal *signal = queue->signal->mapping;
  memset(signal, 0, sizeof(*signal));
  signal->kind = 1; /* AMD_SIGNAL_KIND_USER */
  queue->signal_ptr = &signal->value;

  uint64_t cwsr_bytes = (uint64_t)kfd->cwsr_size + kfd->debug_memory_size;
  cwsr_bytes = (cwsr_bytes + 0xfff) & ~0xfffULL;
  rc = kfd_make_buffer(kfd, cwsr_bytes, 0, cwsr_bytes, &queue->cwsr);
  if (rc) goto fail;

  memset(queue->packets, 0, ring_bytes);
  memset(queue->control->mapping, 0, control_size);
  memset(queue->eop->mapping, 0, control_size);
  memset(queue->cwsr->mapping, 0, cwsr_bytes);
  queue->amd_queue = queue->control->mapping;
  queue->amd_queue->hsa_type = 0;     /* HSA_QUEUE_TYPE_MULTI */
  queue->amd_queue->hsa_features = 1; /* HSA_QUEUE_FEATURE_KERNEL_DISPATCH */
  queue->amd_queue->hsa_base_address = queue->ring->address;
  /* hsa_queue_t.size counts packets, not bytes (hsa.h: "Maximum number of
   * packets the queue can hold"); only args.ring_size below is in bytes. */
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
  args.eop_buffer_address = queue->eop->address;
  args.eop_buffer_size = 4096;
  args.ctx_save_restore_address = queue->cwsr->address;
  /* The kernel registers ctx_save_restore_size + debug_memory_size bytes
   * (kfd_queue.c kfd_queue_buffer_get), and only checks that this field is at
   * least cwsr_size, so the raw topology cwsr_size is the correct value here.
   * The mapping above already reserves cwsr_size + debug_memory_size. */
  args.ctx_save_restore_size = kfd->cwsr_size;
  args.ctl_stack_size = 16384;
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_CREATE_QUEUE, &args);
  if (rc) goto fail;
  queue->queue_id = args.queue_id;
  queue->created = 1;
  /* kfd_chardev.c returns KFD_MMAP_TYPE_DOORBELL | KFD_MMAP_GPU_ID(gpu_id) |
   * offset_in_process. The type and gpu_id live in bits 46 and up and select
   * the mmap (already done when the doorbell page was mapped); on SOC15 the
   * process frame is two 4 KiB pages, so the byte offset of this queue's
   * doorbell within our 8 KiB mapping is exactly the low 13 bits. */
  size_t doorbell_page_mask = KFD_DOORBELL_PAGE_BYTES - 1;
  size_t doorbell_offset = (size_t)(args.doorbell_offset & doorbell_page_mask);
  if (doorbell_offset + sizeof(uint64_t) > KFD_DOORBELL_PAGE_BYTES) { rc = -EINVAL; goto fail; }
  queue->doorbell_offset = args.doorbell_offset;
  queue->doorbell = (volatile uint64_t *)((unsigned char *)kfd->doorbells +
                                          doorbell_offset);

  queue->next = kfd->queues;
  kfd->queues = queue;
  *out = queue;
  return 0;

fail:
  amdoss_kfd_queue_destroy(queue);
  return rc;
}

void amdoss_kfd_queue_destroy(amdoss_kfd_queue *queue) {
  if (!queue) return;
  amdoss_kfd *kfd = queue->kfd;
  if (kfd && kfd->fd >= 0 && queue->created) {
    struct kfd_ioctl_destroy_queue_args args = {.queue_id = queue->queue_id};
    (void)call_ioctl(kfd->fd, AMDKFD_IOC_DESTROY_QUEUE, &args);
  }
  if (kfd) {
    for (struct amdoss_kfd_queue **link = &kfd->queues; *link; link = &(*link)->next)
      if (*link == queue) { *link = queue->next; break; }
  }
  if (queue->ring) amdoss_kfd_buffer_free(queue->ring);
  if (queue->control) amdoss_kfd_buffer_free(queue->control);
  if (queue->eop) amdoss_kfd_buffer_free(queue->eop);
  if (queue->signal) amdoss_kfd_buffer_free(queue->signal);
  if (queue->cwsr) amdoss_kfd_buffer_free(queue->cwsr);
  if (queue->scratch) amdoss_kfd_buffer_free(queue->scratch);
  free(queue);
}

/* Program the queue's scratch descriptor the way ROCR's GFX11 AqlQueue does:
 * one 32-lane wave slot per scratch slot on every CU, a 256-byte WAVESIZE
 * granule, and a swizzled buffer resource whose base is the scratch backing. */
static int kfd_prepare_scratch(amdoss_kfd_queue *queue, uint32_t per_thread) {
  if (!per_thread) return 0;
  if (per_thread > 262128) return -E2BIG;
  if (per_thread <= queue->scratch_per_thread) return 0;
  amdoss_kfd *kfd = queue->kfd;
  if (!kfd->compute_units || !kfd->scratch_slots_per_cu || !kfd->shader_engines) return -ENOTSUP;
  if (queue->timed_out) return -EIO;
  if (queue->scratch) {
    /* Single-threaded synchronous queue: write_dispatch_id is only written by
     * this process, and retired_dispatches only advances once the CP has
     * signalled completion, so equality means no packet can touch scratch. */
    if (queue->retired_dispatches != queue->amd_queue->write_dispatch_id) return -EBUSY;
    amdoss_kfd_buffer_free(queue->scratch);
    queue->scratch = NULL;
    queue->scratch_per_thread = 0;
  }
  per_thread = (per_thread + 7u) & ~7u; /* 256-byte wave granule / 32 lanes */
  uint32_t lanes = 32;
  uint32_t waves = kfd->compute_units * kfd->scratch_slots_per_cu;
  uint64_t wave_bytes = (uint64_t)per_thread * lanes;
  uint64_t size = (wave_bytes * waves + 0xffffULL) & ~0xffffULL;
  if (size > UINT32_MAX) return -E2BIG;
  int rc = kfd_make_buffer(kfd, size, 0, 0, &queue->scratch);
  if (rc) return rc;

  /* Field values follow ROCR AqlQueue::FillComputeTmpRingSize_Gfx11 and
   * InitScratchSRD: WAVESIZE is ceil(lanes * per_thread / 256), WAVES is per
   * shader engine, and scratch_wave64_lane_byte_size is deliberately
   * per_thread * lanes / 64 ("the effective size for a 64 lane wave is
   * halved" for wave32). */
  uint32_t wave_granules = (uint32_t)((wave_bytes + 255) / 256);
  uint32_t waves_per_engine = waves / kfd->shader_engines;
  if (waves_per_engine > 0xfff) waves_per_engine = 0xfff;
  struct kfd_amd_queue *amd = queue->amd_queue;
  uint64_t base = queue->scratch->address;
  amd->scratch_resource_descriptor[0] = (uint32_t)base;
  amd->scratch_resource_descriptor[1] = (uint32_t)(base >> 32) | (1u << 30);
  amd->scratch_resource_descriptor[2] = (uint32_t)size;
  amd->scratch_resource_descriptor[3] = 0x20814facu;
  amd->compute_tmpring_size = waves_per_engine | (wave_granules << 12);
  amd->scratch_backing_memory_location = base;
  amd->scratch_backing_memory_byte_size = size;
  amd->scratch_wave64_lane_byte_size = (per_thread * lanes) / 64;
  queue->scratch_per_thread = per_thread;
  return 0;
}

/* One AQL kernel-dispatch packet, 64 bytes, matching hsa_kernel_dispatch_packet_t. */
struct aql_dispatch {
  uint16_t header;      /* type | barrier | acquire | release */
  uint16_t setup;       /* dimensions in bits 0..1 */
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

#define AQL_PACKET_TYPE_KERNEL_DISPATCH 2u
#define AQL_PACKET_HEADER(type, barrier, acquire, release) \
  ((uint16_t)((type) | ((barrier) << 8) | ((acquire & 0x3u) << 9) | ((release & 0x3u) << 11)))

int amdoss_kfd_dispatch(amdoss_kfd_queue *queue, const struct amdoss_kfd_dispatch *d) {
  if (!queue || !d || !queue->kfd || !queue->amd_queue) return -EINVAL;
  if (!d->kernel_object || !d->block[0] || !d->block[1] || !d->block[2]) return -EINVAL;
  if (queue->timed_out) return -EIO;
  uint64_t threads = 1;
  for (unsigned i = 0; i < 3; ++i) {
    if (!d->grid[i] || d->block[i] > 1024) return -EINVAL;
    threads *= d->block[i];
  }
  if (threads > 1024) return -EINVAL;
  int rc = kfd_prepare_scratch(queue, d->private_segment_size);
  if (rc) return rc;

  uint64_t dispatch_id = queue->amd_queue->write_dispatch_id;
  if (dispatch_id < queue->retired_dispatches ||
      dispatch_id - queue->retired_dispatches >= queue->ring_entries) return -EBUSY;
  uint32_t slot = (uint32_t)dispatch_id & queue->ring_mask;
  struct aql_dispatch *packet = (struct aql_dispatch *)&queue->packets[slot * 16];
  memset(packet, 0, 64);
  /* HSA_KERNEL_DISPATCH_PACKET_SETUP_DIMENSIONS stores the dimension count
   * itself (valid values 1, 2, 3), as ROCR's blit kernels do. */
  packet->setup = (d->grid[2] > 1 || d->block[2] > 1) ? 3 :
                  (d->grid[1] > 1 || d->block[1] > 1) ? 2 : 1;
  packet->workgroup_size[0] = (uint16_t)d->block[0];
  packet->workgroup_size[1] = (uint16_t)d->block[1];
  packet->workgroup_size[2] = (uint16_t)d->block[2];
  packet->grid_size[0] = d->grid[0];
  packet->grid_size[1] = d->grid[1];
  packet->grid_size[2] = d->grid[2];
  packet->private_segment_size = d->private_segment_size;
  packet->group_segment_size = d->group_segment_size;
  packet->kernel_object = d->kernel_object;
  packet->kernarg_address = d->kernarg_address;
  /* Arm the completion signal with 1; the CP decrements it to 0 on retire.
   * The packet carries the amd_signal_t handle, which is the address of the
   * signal object itself; the CP finds the value word 8 bytes in. The arm is
   * a release store sequenced before the header's release store, so the CP
   * cannot see a valid packet before it sees the armed value, and the wait
   * below cannot observe a stale 0 from an earlier dispatch. */
  uint64_t signal_va = queue->signal->address;
  __atomic_store_n(queue->signal_ptr, 1ULL, __ATOMIC_RELEASE);
  packet->completion_signal = signal_va;

  /* Release the packet to the GPU, then ring the doorbell in 64-byte units. */
  __atomic_store_n(&packet->header,
                   AQL_PACKET_HEADER(AQL_PACKET_TYPE_KERNEL_DISPATCH, 0, 2, 2),
                   __ATOMIC_RELEASE);
  /* ROCR stores dispatch_id + 1 in write_dispatch_id and rings the GFX9+
   * 64-bit doorbell with the packet's dispatch id: hsa_signal_store_relaxed
   * on the queue's doorbell signal is passed the packet index, and
   * AqlQueue::StoreRelaxed (doorbell_type_ 2) writes that value verbatim. */
  __atomic_store_n(&queue->amd_queue->write_dispatch_id, dispatch_id + 1, __ATOMIC_RELEASE);
  /* The AQL ring and the write pointer live in uncached (WC) memory, which x86
   * store-buffer ordering does not cover. libhsakmt/ROCR explicitly issue an
   * sfence before ringing the doorbell so the packet body and the new write
   * index are visible to the CP before it starts fetching. */
  __asm__ __volatile__("sfence" ::: "memory");
  __atomic_store_n(queue->doorbell, dispatch_id, __ATOMIC_RELEASE);
  /* Synchronous completion. The MQD sets NO_UPDATE_RPTR, so the CP does not
   * write the read pointer back to memory and the read pointer cannot be used
   * as a completion indicator. Wait on the packet's completion signal: the CP
   * decrements it from 1 to 0 when the dispatch retires. */
  struct timespec start;
  clock_gettime(CLOCK_MONOTONIC, &start);
  unsigned spins = 0;
  while (__atomic_load_n(queue->signal_ptr, __ATOMIC_ACQUIRE) != 0) {
    if ((++spins & 0xfffu) == 0) {
      struct timespec now;
      clock_gettime(CLOCK_MONOTONIC, &now);
      if (now.tv_sec - start.tv_sec >= KFD_DISPATCH_TIMEOUT_SEC) {
        /* The packet may still be executing and the CP may still write the
         * signal, so the slot and signal cannot be reused: retire the queue. */
        queue->timed_out = 1;
        return -ETIMEDOUT;
      }
    }
    __asm__ __volatile__("pause");
  }
  queue->retired_dispatches = dispatch_id + 1;
  return 0;
}

void amdoss_kfd_close(amdoss_kfd *kfd) {
  if (!kfd) return;
  while (kfd->queues) amdoss_kfd_queue_destroy(kfd->queues);
  while (kfd->buffers) amdoss_kfd_buffer_free(kfd->buffers);
  if (kfd->fd >= 0) close(kfd->fd);
  free(kfd);
}

/* ---- SDMA queues ------------------------------------------------------- */

/* KFD builds an SDMA queue in PM4 format: the ring is a command stream of
 * dwords, not AQL packets, so queue->packets / the amd_queue header do not
 * apply. The kernel's v11 MQD programs only ring, wptr and rptr for an SDMA
 * queue (kfd_mqd_manager_v11.c update_mqd_sdma; kfd_queue.c skips EOP and the
 * CWSR area for anything that is not a compute queue), and the engine polls the
 * userspace wptr memory for the byte value wptr << 2 (amdgpu sdma_v6_0.c
 * sdma_v6_0_ring_set_wptr). */
static int kfd_queue_create_sdma(amdoss_kfd *kfd, uint32_t ring_entries,
                                 amdoss_kfd_queue **out) {
  if (!out) return -EINVAL;
  *out = NULL;
  if (check_kfd(kfd)) return -EINVAL;
  if (!ring_entries || ring_entries > (1u << 20)) return -EINVAL;

  amdoss_kfd_queue *queue = calloc(1, sizeof(*queue));
  if (!queue) return -ENOMEM;
  queue->kfd = kfd;
  queue->ring_entries = kfd_pow2_ceil(ring_entries);
  queue->ring_mask = queue->ring_entries - 1;
  /* One ring entry is one SDMA dword. */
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
  /* The engine polls this u32 for the byte write pointer. */
  queue->wptr_mem = queue->control->mapping;
  *queue->wptr_mem = 0;

  struct kfd_ioctl_create_queue_args args;
  memset(&args, 0, sizeof(args));
  args.ring_base_address = queue->ring->address;
  args.ring_size = (uint32_t)ring_bytes;
  args.gpu_id = kfd->gpu_id;
  args.queue_type = KFD_IOC_QUEUE_TYPE_SDMA;
  args.queue_percentage = 100;
  args.queue_priority = 7;
  args.write_pointer_address = queue->control->address;
  args.read_pointer_address = queue->control->address + 4;
  /* SDMA queues take no EOP buffer and no CWSR area. */
  rc = call_ioctl(kfd->fd, AMDKFD_IOC_CREATE_QUEUE, &args);
  if (rc) goto fail;
  queue->queue_id = args.queue_id;
  queue->created = 1;
  queue->queue_type = KFD_IOC_QUEUE_TYPE_SDMA;
  queue->ring_dwords = (uint32_t)(ring_bytes / 4);

  size_t mask = KFD_DOORBELL_PAGE_BYTES - 1;
  size_t off = (size_t)(args.doorbell_offset & mask);
  if (off + sizeof(uint64_t) > KFD_DOORBELL_PAGE_BYTES) { rc = -EINVAL; goto fail; }
  queue->doorbell_offset = args.doorbell_offset;
  queue->doorbell = (volatile uint64_t *)((unsigned char *)kfd->doorbells + off);

  queue->next = kfd->queues;
  kfd->queues = queue;
  *out = queue;
  return 0;

fail:
  amdoss_kfd_queue_destroy(queue);
  return rc;
}

int amdoss_kfd_queue_create_type(amdoss_kfd *kfd, uint32_t queue_type,
                                 uint32_t ring_entries, amdoss_kfd_queue **out) {
  switch (queue_type) {
  case KFD_IOC_QUEUE_TYPE_COMPUTE_AQL:
  case KFD_IOC_QUEUE_TYPE_COMPUTE:
    return kfd_queue_create_aql(kfd, ring_entries, out);
  case KFD_IOC_QUEUE_TYPE_SDMA:
    return kfd_queue_create_sdma(kfd, ring_entries, out);
  default:
    /* SDMA_XGMI needs an XGMI-connected peer, which this tree never sets up. */
    return -ENOTSUP;
  }
}

int amdoss_kfd_queue_create(amdoss_kfd *kfd, uint32_t ring_entries,
                            amdoss_kfd_queue **out) {
  return kfd_queue_create_aql(kfd, ring_entries, out);
}

/* One linear copy, then a fence at the end of the stream. The packet layout is
 * the kernel's own (sdma_v6_0_0_pkt_open.h): op in the low byte of dword 0,
 * sub_op in bits 8..15, then dlp/pde/count, src/dst lo, src/dst hi, count,
 * and the fence is op 5 with an uncached mtype. */
int amdoss_kfd_sdma_copy(amdoss_kfd_queue *queue, uint64_t src, uint64_t dst,
                         uint32_t bytes) {
  if (!queue || queue->queue_type != KFD_IOC_QUEUE_TYPE_SDMA) return -EINVAL;
  if (!bytes || (bytes & 3)) return -EINVAL;
  if (!src || !dst || (src & 3) || (dst & 3)) return -EINVAL;
  if (queue->timed_out) return -EIO;

  uint32_t *ring = queue->ring->mapping;
  if (!ring) return -EINVAL;
  const uint32_t total_dw = queue->ring_dwords;
  /* copy = 7 dwords, fence = 4 dwords. */
  if (total_dw < 11) return -EINVAL;

  uint64_t seq = ++queue->sdma_seq;
  uint32_t w = queue->wptr_dwords % total_dw;
  uint32_t ring_slots = 0;
  uint32_t pkt[11];
  /* Field order is the kernel's sdma_v6_0_emit_copy_buffer: op|sub_op, then
   * count-1, the endian-swap word, then src lo/hi and dst lo/hi. */
  pkt[0] = (1u << 0) | (0u << 8);                    /* COPY, sub_op COPY_LINEAR */
  pkt[1] = bytes - 1;
  pkt[2] = 0;                                        /* src/dst endian swap */
  pkt[3] = (uint32_t)src;
  pkt[4] = (uint32_t)(src >> 32);
  pkt[5] = (uint32_t)dst;
  pkt[6] = (uint32_t)(dst >> 32);
  pkt[7] = (5u << 0) | (3u << 16);                   /* FENCE, mtype 3 (UC) */
  pkt[8] = (uint32_t)queue->control->address;        /* fence target lo */
  pkt[9] = (uint32_t)(queue->control->address >> 32);
  pkt[10] = (uint32_t)seq;

  for (uint32_t i = 0; i < 11; i++) ring[(w + i) % total_dw] = pkt[i];
  ring_slots = 11;
  if (w + ring_slots > total_dw) {
    /* Wrapped: the engine stops at the ring end, so the tail must be a NOP. */
    for (uint32_t i = w; i < total_dw; i++) ring[i] = 0;
    queue->wptr_dwords = (uint32_t)(total_dw + (ring_slots - (total_dw - w)));
  } else {
    queue->wptr_dwords += ring_slots;
  }

  /* The engine reads the write pointer from memory as bytes. */
  *queue->wptr_mem = queue->wptr_dwords << 2;
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
  *queue->doorbell = (uint64_t)(queue->wptr_dwords << 2);

  /* Wait for the fence value to appear in the target dword. */
  volatile uint32_t *fence = (volatile uint32_t *)queue->control->mapping;
  for (int i = 0; i < KFD_DISPATCH_TIMEOUT_SEC * 1000; i++) {
    if (fence[0] == (uint32_t)seq) return 0;
    struct timespec ts = { .tv_sec = 0, .tv_nsec = 1000000 };
    nanosleep(&ts, NULL);
  }
  queue->timed_out = 1;
  return -ETIMEDOUT;
}
