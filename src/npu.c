/* SPDX-License-Identifier: MIT */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "amdoss/npu.h"
#include "amdoss/uapi/amdxdna_accel.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

/* The firmware log/trace reader is handed a whole buffer and keeps its own
 * 4 KiB footer at the end of it; the payload lives in the space before that. */
#define AMDOSS_NPU_DPT_FOOTER_SIZE 4096u

struct npu_context {
  uint32_t handle, syncobj;
  int configured;
  struct npu_context *next;
};
struct amdoss_npu {
  int fd;
  char node[128];
  struct amdoss_npu_buffer *buffers, *heap;
  struct npu_context *contexts;
};
struct amdoss_npu_buffer {
  amdoss_npu *npu;
  struct amdoss_npu_buffer *next;
  uint32_t handle;
  enum amdoss_npu_buffer_type type;
  size_t size;
  uint64_t address;
  void *map;
  int owns_mapping;
};

static int call_ioctl(int fd, unsigned long request, void *arg)
{
  int rc;
  do { rc = ioctl(fd, request, arg); } while (rc < 0 && errno == EINTR);
  return rc < 0 ? -errno : 0;
}

static int info_query(int fd, uint32_t param, void *buffer, uint32_t size)
{
  struct amdxdna_drm_get_info query = {
    .param = param, .buffer_size = size, .buffer = (uintptr_t)buffer,
  };
  return call_ioctl(fd, DRM_IOCTL_AMDXDNA_GET_INFO, &query);
}

/* DRM_AMDXDNA_GET_ARRAY takes one descriptor whose buffer holds an array of
 * element_size-byte records. The array queries use a single record, so this
 * helper hides the packing. num_element on the way in is how many records the
 * caller's buffer can take, and the driver clamps its copy to that. */
static int array_get(int fd, uint32_t param, void *buffer, uint32_t element_size)
{
  struct amdxdna_drm_get_array array = {
    .param = param, .element_size = element_size, .num_element = 1,
    .buffer = (uintptr_t)buffer,
  };
  return call_ioctl(fd, DRM_IOCTL_AMDXDNA_GET_ARRAY, &array);
}

static int state_set(int fd, uint32_t param, void *buffer, uint32_t size)
{
  struct amdxdna_drm_set_state set = {
    .param = param, .buffer_size = size, .buffer = (uintptr_t)buffer,
  };
  return call_ioctl(fd, DRM_IOCTL_AMDXDNA_SET_STATE, &set);
}

static int open_node(amdoss_npu **out, const char *path)
{
  if (strlen(path) >= sizeof((*out)->node))
    return -ENAMETOOLONG;
  int fd = open(path, O_RDWR | O_CLOEXEC);
  if (fd < 0)
    return -errno;
  char name[32] = {0};
  struct drm_version version = {.name = name, .name_len = sizeof(name)};
  int rc = call_ioctl(fd, DRM_IOCTL_VERSION, &version);
  if (!rc && ((version.name_len != 7 || memcmp(name, "amdxdna", 7)) &&
              (version.name_len != 20 || memcmp(name, "amdxdna_accel_driver", 20))))
    rc = -ENODEV;
  if (rc) {
    close(fd);
    return rc;
  }
  amdoss_npu *npu = calloc(1, sizeof(*npu));
  if (!npu) {
    close(fd);
    return -ENOMEM;
  }
  npu->fd = fd;
  strcpy(npu->node, path);
  *out = npu;
  return 0;
}

int amdoss_npu_open(amdoss_npu **out, const char *node)
{
  if (!out)
    return -EINVAL;
  *out = NULL;
  if (node)
    return open_node(out, node);
  DIR *directory = opendir("/dev/accel");
  if (!directory)
    return -errno;
  int result = -ENODEV;
  struct dirent *entry;
  while ((entry = readdir(directory))) {
    if (strncmp(entry->d_name, "accel", 5) || !entry->d_name[5] ||
        strspn(entry->d_name + 5, "0123456789") != strlen(entry->d_name + 5))
      continue;
    char path[sizeof((*out)->node)];
    if (snprintf(path, sizeof(path), "/dev/accel/%s", entry->d_name) >= (int)sizeof(path))
      continue;
    int rc = open_node(out, path);
    if (!rc) {
      result = 0;
      break;
    }
    if (rc != -ENODEV && rc != -ENOTTY)
      result = rc;
  }
  closedir(directory);
  return result;
}

static void pci_info(const amdoss_npu *npu, struct amdoss_npu_info *out)
{
  struct stat st;
  char path[PATH_MAX], resolved[PATH_MAX];
  if (fstat(npu->fd, &st))
    return;
  snprintf(path, sizeof(path), "/sys/dev/char/%u:%u/device", major(st.st_rdev), minor(st.st_rdev));
  if (!realpath(path, resolved))
    return;
  const char *slot = strrchr(resolved, '/');
  if (slot && strlen(slot + 1) < sizeof(out->pci_slot))
    strcpy(out->pci_slot, slot + 1);
  if (snprintf(path, sizeof(path), "%s/device", resolved) >= (int)sizeof(path))
    return;
  FILE *file = fopen(path, "r");
  unsigned value;
  if (file) {
    if (fscanf(file, "%x", &value) == 1)
      out->pci_device = (uint16_t)value;
    fclose(file);
  }
}

int amdoss_npu_info(const amdoss_npu *npu, struct amdoss_npu_info *out)
{
  if (!npu || !out)
    return -EINVAL;
  memset(out, 0, sizeof(*out));
  struct amdxdna_drm_query_aie_metadata meta = {0};
  struct amdxdna_drm_query_firmware_version fw = {0};
  struct amdxdna_drm_get_resource_info resources = {0};
  struct amdxdna_drm_get_power_mode power = {0};
  int rc = info_query(npu->fd, DRM_AMDXDNA_QUERY_AIE_METADATA, &meta, sizeof(meta));
  if (rc) return rc;
  rc = info_query(npu->fd, DRM_AMDXDNA_QUERY_FIRMWARE_VERSION, &fw, sizeof(fw));
  if (rc) return rc;
  rc = info_query(npu->fd, DRM_AMDXDNA_QUERY_RESOURCE_INFO, &resources, sizeof(resources));
  if (rc) return rc;
  rc = info_query(npu->fd, DRM_AMDXDNA_GET_POWER_MODE, &power, sizeof(power));
  if (rc) return rc;
  strcpy(out->node, npu->node);
  pci_info(npu, out);
  out->aie_cols = meta.cols;
  out->aie_rows = meta.rows;
  out->aie_major = meta.version.major;
  out->aie_minor = meta.version.minor;
  out->firmware_major = fw.major;
  out->firmware_minor = fw.minor;
  out->firmware_patch = fw.patch;
  out->firmware_build = fw.build;
  out->clock_max_mhz = resources.npu_clk_max;
  out->tops_max = resources.npu_tops_max;
  out->task_max = resources.npu_task_max;
  out->tops_current = resources.npu_tops_curr;
  out->task_current = resources.npu_task_curr;
  out->power_mode = power.power_mode;
  return 0;
}

int amdoss_npu_set_power_mode(amdoss_npu *npu, enum amdoss_npu_power_mode mode)
{
  if (!npu || mode < AMDOSS_NPU_POWER_DEFAULT || mode > AMDOSS_NPU_POWER_TURBO)
    return -EINVAL;
  struct amdxdna_drm_set_power_mode power = {.power_mode = mode};
  struct amdxdna_drm_set_state state = {
    .param = DRM_AMDXDNA_SET_POWER_MODE,
    .buffer_size = sizeof(power), .buffer = (uintptr_t)&power,
  };
  return call_ioctl(npu->fd, DRM_IOCTL_AMDXDNA_SET_STATE, &state);
}

int amdoss_npu_last_async_error(amdoss_npu *npu,
                                struct amdoss_npu_async_error *out)
{
  if (!npu || !out)
    return -EINVAL;
  struct amdxdna_async_error error = {0};
  struct amdxdna_drm_get_array query = {
    .param = DRM_AMDXDNA_HW_LAST_ASYNC_ERR,
    .element_size = sizeof(error),
    .num_element = 1,
    .buffer = (uintptr_t)&error,
  };
  int rc = call_ioctl(npu->fd, DRM_IOCTL_AMDXDNA_GET_ARRAY, &query);
  if (rc)
    return rc;
  out->err_code = error.err_code;
  out->ts_us = error.ts_us;
  out->extra_err_code = error.ex_err_code;
  return 0;
}

/* Bit layout of an XRT error code; see xrt_error_code.h. */
unsigned amdoss_npu_error_number(uint64_t err_code)
{
  return (unsigned)(err_code & 0xffff);
}

unsigned amdoss_npu_error_driver(uint64_t err_code)
{
  return (unsigned)((err_code >> 16) & 0xf);
}

unsigned amdoss_npu_error_severity(uint64_t err_code)
{
  return (unsigned)((err_code >> 24) & 0xf);
}

unsigned amdoss_npu_error_module(uint64_t err_code)
{
  return (unsigned)((err_code >> 32) & 0xf);
}

unsigned amdoss_npu_error_class(uint64_t err_code)
{
  return (unsigned)((err_code >> 40) & 0xf);
}

int amdoss_npu_query_contexts(amdoss_npu *npu, struct amdoss_npu_hwctx *out,
                              size_t *count)
{
  if (!npu || !count)
    return -EINVAL;
  if (!out && *count)
    return -EINVAL;
  if (*count > SIZE_MAX / sizeof(*out))
    return -E2BIG;

  /* The kernel only copies records while they fit in buffer_size and reports
   * the total needed through buffer_size, so a bump buffer keeps access_ok
   * happy for the size-discovery (count == 0) call. */
  struct amdoss_npu_hwctx bump = {0};
  struct amdxdna_drm_get_info query = {
    .param = DRM_AMDXDNA_QUERY_HW_CONTEXTS,
    .buffer_size = (uint32_t)(*count * sizeof(*out)),
    .buffer = (uintptr_t)(out ? out : &bump),
  };
  int rc = call_ioctl(npu->fd, DRM_IOCTL_AMDXDNA_GET_INFO, &query);
  if (rc == -EINVAL) {
    /* The only -EINVAL this query returns is a buffer-size overflow; the
     * driver sets buffer_size to the total bytes it needs. */
    *count = query.buffer_size / sizeof(*out);
    return out ? -ENOSPC : 0;
  }
  if (rc)
    return rc;
  *count = query.buffer_size / sizeof(*out);
  return 0;
}

int amdoss_npu_clocks(amdoss_npu *npu, struct amdoss_npu_clocks *out)
{
  if (!npu || !out)
    return -EINVAL;
  struct amdxdna_drm_query_clock_metadata clocks = {0};
  int rc = info_query(npu->fd, DRM_AMDXDNA_QUERY_CLOCK_METADATA, &clocks,
                      sizeof(clocks));
  if (rc)
    return rc;
  memset(out, 0, sizeof(*out));
  memcpy(out->mp_npu_clock.name, clocks.mp_npu_clock.name,
         sizeof(out->mp_npu_clock.name));
  out->mp_npu_clock.freq_mhz = clocks.mp_npu_clock.freq_mhz;
  memcpy(out->h_clock.name, clocks.h_clock.name, sizeof(out->h_clock.name));
  out->h_clock.freq_mhz = clocks.h_clock.freq_mhz;
  return 0;
}

int amdoss_npu_sensor(amdoss_npu *npu, struct amdoss_npu_sensor *out)
{
  if (!npu || !out)
    return -EINVAL;
  struct amdxdna_drm_query_sensor sensor = {0};
  int rc = info_query(npu->fd, DRM_AMDXDNA_QUERY_SENSORS, &sensor, sizeof(sensor));
  if (rc)
    return rc;
  memset(out, 0, sizeof(*out));
  memcpy(out->label, sensor.label, sizeof(out->label));
  out->input = sensor.input;
  out->max = sensor.max;
  out->average = sensor.average;
  out->highest = sensor.highest;
  memcpy(out->status, sensor.status, sizeof(out->status));
  memcpy(out->units, sensor.units, sizeof(out->units));
  out->unitm = sensor.unitm;
  out->type = sensor.type;
  return 0;
}

static int attribute_state_get(int fd, uint32_t param, int *enabled)
{
  struct amdxdna_drm_attribute_state state = {0};
  int rc = info_query(fd, param, &state, sizeof(state));
  if (rc)
    return rc;
  *enabled = state.state ? 1 : 0;
  return 0;
}

static int attribute_state_set(int fd, uint32_t param, int enabled)
{
  struct amdxdna_drm_attribute_state state = {.state = (uint8_t)(enabled ? 1 : 0)};
  struct amdxdna_drm_set_state set = {
    .param = param,
    .buffer_size = sizeof(state),
    .buffer = (uintptr_t)&state,
  };
  return call_ioctl(fd, DRM_IOCTL_AMDXDNA_SET_STATE, &set);
}

#define AMDOSS_NPU_AIE_STATUS_MIN 4096u
#define AMDOSS_NPU_AIE_STATUS_MAX (1u << 24)

/* A too-small AIE status buffer makes the driver and firmware both reject the
 * request with -EINVAL (driver: smaller than cols*col_size; firmware: smaller
 * than its response), so sizing is found by trying. The driver copies the
 * firmware's response into the buffer on success, so the probe buffer must be
 * the full size. Return 0 when size works. */
static int aie_status_probe(int fd, size_t size)
{
  uint8_t *probe = malloc(size);
  if (!probe)
    return -ENOMEM;
  struct amdxdna_drm_query_aie_status status = {
    .buffer = (uintptr_t)probe,
    .buffer_size = (uint32_t)size,
  };
  int rc = info_query(fd, DRM_AMDXDNA_QUERY_AIE_STATUS, &status, sizeof(status));
  free(probe);
  return rc;
}

int amdoss_npu_force_preempt_get(amdoss_npu *npu, int *enabled)
{
  if (!npu || !enabled)
    return -EINVAL;
  return attribute_state_get(npu->fd, DRM_AMDXDNA_GET_FORCE_PREEMPT_STATE, enabled);
}

int amdoss_npu_force_preempt_set(amdoss_npu *npu, int enabled)
{
  if (!npu)
    return -EINVAL;
  return attribute_state_set(npu->fd, DRM_AMDXDNA_SET_FORCE_PREEMPT, enabled);
}

int amdoss_npu_frame_boundary_preempt_get(amdoss_npu *npu, int *enabled)
{
  if (!npu || !enabled)
    return -EINVAL;
  return attribute_state_get(npu->fd, DRM_AMDXDNA_GET_FRAME_BOUNDARY_PREEMPT_STATE,
                             enabled);
}

int amdoss_npu_frame_boundary_preempt_set(amdoss_npu *npu, int enabled)
{
  if (!npu)
    return -EINVAL;
  return attribute_state_set(npu->fd, DRM_AMDXDNA_SET_FRAME_BOUNDARY_PREEMPT,
                             enabled);
}

int amdoss_npu_aie_version(amdoss_npu *npu, struct amdoss_npu_aie_version *out)
{
  if (!npu || !out)
    return -EINVAL;
  struct amdxdna_drm_query_aie_version version = {0};
  int rc = info_query(npu->fd, DRM_AMDXDNA_QUERY_AIE_VERSION, &version,
                      sizeof(version));
  if (rc)
    return rc;
  out->major = version.major;
  out->minor = version.minor;
  return 0;
}

int amdoss_npu_aie_status(amdoss_npu *npu, void *out, size_t *size,
                          uint32_t *cols_filled)
{
  if (!npu || !size || (!out && *size))
    return -EINVAL;

  /* The firmware's response size is not exposed through any other query, so a
   * small -EINVAL only tells us the buffer was too small. Probe by doubling
   * from a page until the driver accepts; on this hardware 8192 is the first
   * size that works with no connected context even though cols * column_size
   * is only 4032, and a connected context needs more. */
  size_t capacity = *size;
  if (!out || capacity < AMDOSS_NPU_AIE_STATUS_MIN) {
    size_t probe = AMDOSS_NPU_AIE_STATUS_MIN;
    for (; probe <= AMDOSS_NPU_AIE_STATUS_MAX; probe *= 2)
      if (!aie_status_probe(npu->fd, probe))
        break;
    if (probe > AMDOSS_NPU_AIE_STATUS_MAX)
      return -EIO;
    *size = probe;
    return out ? -ENOSPC : 0;
  }

  struct amdxdna_drm_query_aie_status status = {
    .buffer = (uintptr_t)out,
    .buffer_size = (uint32_t)capacity,
  };
  int rc = info_query(npu->fd, DRM_AMDXDNA_QUERY_AIE_STATUS, &status, sizeof(status));
  if (rc == -EINVAL) {
    /* The supplied buffer was too small; report the working size. */
    size_t probe = AMDOSS_NPU_AIE_STATUS_MIN;
    for (; probe <= AMDOSS_NPU_AIE_STATUS_MAX; probe *= 2)
      if (!aie_status_probe(npu->fd, probe))
        break;
    if (probe > AMDOSS_NPU_AIE_STATUS_MAX)
      return -EIO;
    *size = probe;
    return -ENOSPC;
  }
  if (rc)
    return rc;
  if (cols_filled)
    *cols_filled = status.cols_filled;
  return 0;
}

/* The telemetry request is the header itself: the driver copies the user's
 * buffer in, overwrites the header, and echoes header plus firmware data back.
 * The user must set header.type before the call. */
static int telemetry_fd_query(int fd, uint32_t type, void *buf, size_t size)
{
  struct amdxdna_drm_query_telemetry_header *header = buf;
  header->type = type;
  struct amdxdna_drm_get_info query = {
    .param = DRM_AMDXDNA_QUERY_TELEMETRY,
    .buffer_size = (uint32_t)size,
    .buffer = (uintptr_t)buf,
  };
  return call_ioctl(fd, DRM_IOCTL_AMDXDNA_GET_INFO, &query);
}

/* Learn map_num_elements (and with it the header size) by trying sizes. The
 * driver always reports hwctx_limit here, but nothing exposes that value
 * directly, so probe rather than hard-code it. */
static int telemetry_probe(int fd, uint32_t type, uint32_t *map_num_elements,
                           size_t *offset)
{
  for (size_t size = 4096; size <= (1u << 20); size *= 2) {
    uint8_t *buf = calloc(1, size);
    if (!buf)
      return -ENOMEM;
    int rc = telemetry_fd_query(fd, type, buf, size);
    if (!rc) {
      struct amdxdna_drm_query_telemetry_header *header = (void *)buf;
      *map_num_elements = header->map_num_elements;
      *offset = sizeof(*header) + (size_t)header->map_num_elements * sizeof(uint32_t);
      free(buf);
      return 0;
    }
    free(buf);
    if (rc != -EINVAL)
      return rc;
  }
  return -EIO;
}

int amdoss_npu_telemetry(amdoss_npu *npu, uint32_t type, void *out, size_t *size,
                         struct amdoss_npu_telemetry_info *info)
{
  if (!npu || !size || (!out && *size))
    return -EINVAL;

  uint32_t mapn = 0;
  size_t offset = 0;
  if (!out) {
    int rc = telemetry_probe(npu->fd, type, &mapn, &offset);
    if (rc)
      return rc;
    *size = offset;
    if (info) {
      memset(info, 0, sizeof(*info));
      info->map_num_elements = mapn;
    }
    return 0;
  }

  if (*size < sizeof(struct amdxdna_drm_query_telemetry_header))
    return -EINVAL;
  if (*size > UINT32_MAX)
    return -E2BIG;
  int rc = telemetry_fd_query(npu->fd, type, out, *size);
  if (rc == -EINVAL) {
    /* Either too small or larger than the firmware's 8192-byte data cap.
     * Probe the header size and report the valid window. */
    if (telemetry_probe(npu->fd, type, &mapn, &offset))
      return rc;
    *size = *size < offset ? offset : offset + 8192;
    return -ENOSPC;
  }
  if (rc)
    return rc;
  struct amdxdna_drm_query_telemetry_header *header = out;
  if (info) {
    info->major = header->major;
    info->minor = header->minor;
    info->type = header->type;
    info->map_num_elements = header->map_num_elements;
  }
  return 0;
}

static void close_bo(int fd, uint32_t handle)
{
  struct drm_gem_close close_arg = {.handle = handle};
  (void)call_ioctl(fd, DRM_IOCTL_GEM_CLOSE, &close_arg);
}

static int ensure_heap(amdoss_npu *npu)
{
  if (npu->heap)
    return 0;
  return amdoss_npu_buffer_create(npu, 64U << 20, AMDOSS_NPU_BUFFER_DEVICE_HEAP, &npu->heap);
}

int amdoss_npu_buffer_create(amdoss_npu *npu, size_t size,
                            enum amdoss_npu_buffer_type type, amdoss_npu_buffer **out)
{
  if (!out)
    return -EINVAL;
  *out = NULL;
  if (!npu || !size || type < AMDOSS_NPU_BUFFER_SHMEM || type > AMDOSS_NPU_BUFFER_COMMAND)
    return -EINVAL;
  if (type == AMDOSS_NPU_BUFFER_DEVICE_HEAP && npu->heap)
    return -EEXIST;
  if (type == AMDOSS_NPU_BUFFER_DEVICE) {
    int rc = ensure_heap(npu);
    if (rc) return rc;
  }
  amdoss_npu_buffer *bo = calloc(1, sizeof(*bo));
  if (!bo)
    return -ENOMEM;
  struct amdxdna_drm_create_bo create = {.size = size, .type = type};
  int rc = call_ioctl(npu->fd, DRM_IOCTL_AMDXDNA_CREATE_BO, &create);
  if (rc) { free(bo); return rc; }
  struct amdxdna_drm_get_bo_info info = {.handle = create.handle};
  rc = call_ioctl(npu->fd, DRM_IOCTL_AMDXDNA_GET_BO_INFO, &info);
  if (rc) goto fail;
  if (info.vaddr && info.vaddr != UINT64_MAX) {
    bo->map = (void *)(uintptr_t)info.vaddr;
  } else {
    if (type == AMDOSS_NPU_BUFFER_DEVICE_HEAP) {
      /* AIE2 MAP_HOST_BUFFER requires a 64 MiB aligned host heap address.
       * Reserve address space first: MAP_FIXED must replace only our VMA. */
      const size_t alignment = 64u << 20;
      if (size > SIZE_MAX - alignment || size % alignment) {
        rc = -EINVAL;
        goto fail;
      }
      void *reservation = mmap(NULL, size + alignment, PROT_NONE,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (reservation == MAP_FAILED) { rc = -errno; goto fail; }
      uintptr_t base = (uintptr_t)reservation;
      uintptr_t aligned = (base + alignment - 1) & ~(uintptr_t)(alignment - 1);
      bo->map = mmap((void *)aligned, size, PROT_READ | PROT_WRITE,
                     MAP_SHARED | MAP_FIXED, npu->fd, info.map_offset);
      if (bo->map == MAP_FAILED) {
        rc = -errno;
        munmap(reservation, size + alignment);
        goto fail;
      }
      if (aligned > base) munmap(reservation, aligned - base);
      size_t suffix = alignment - (aligned - base);
      if (suffix) munmap((void *)(aligned + size), suffix);
    } else {
      bo->map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, npu->fd, info.map_offset);
    }
    if (bo->map == MAP_FAILED) { rc = -errno; goto fail; }
    bo->owns_mapping = 1;
  }
  /* The kernel reports xdna_addr only once the BO is mapped: under PASID the
   * NPU programs the process VA, so a fresh shmem BO reads back UINT64_MAX
   * until then. Re-query so every buffer carries a usable device address. */
  if (bo->map) {
    struct amdxdna_drm_get_bo_info post = {.handle = create.handle};
    if (!call_ioctl(npu->fd, DRM_IOCTL_AMDXDNA_GET_BO_INFO, &post) &&
        post.xdna_addr && post.xdna_addr != UINT64_MAX)
      info.xdna_addr = post.xdna_addr;
    if (!info.xdna_addr || info.xdna_addr == UINT64_MAX)
      info.xdna_addr = (uint64_t)(uintptr_t)bo->map;
  }
  bo->npu = npu;
  bo->handle = create.handle;
  bo->type = type;
  bo->size = size;
  bo->address = info.xdna_addr;
  bo->next = npu->buffers;
  npu->buffers = bo;
  if (type == AMDOSS_NPU_BUFFER_DEVICE_HEAP)
    npu->heap = bo;
  *out = bo;
  return 0;
fail:
  close_bo(npu->fd, create.handle);
  free(bo);
  return rc;
}

void amdoss_npu_buffer_destroy(amdoss_npu_buffer *bo)
{
  if (!bo)
    return;
  amdoss_npu *npu = bo->npu;
  /* The KMQ heap backs every device BO and context; retain it until close. */
  if (bo == npu->heap)
    return;
  amdoss_npu_buffer **link = &npu->buffers;
  while (*link != bo)
    link = &(*link)->next;
  *link = bo->next;
  if (bo->owns_mapping)
    munmap(bo->map, bo->size);
  close_bo(npu->fd, bo->handle);
  free(bo);
}

void *amdoss_npu_buffer_map(amdoss_npu_buffer *bo) { return bo ? bo->map : NULL; }
size_t amdoss_npu_buffer_size(const amdoss_npu_buffer *bo) { return bo ? bo->size : 0; }
uint64_t amdoss_npu_buffer_device_address(const amdoss_npu_buffer *bo) { return bo ? bo->address : 0; }
uint32_t amdoss_npu_buffer_handle(const amdoss_npu_buffer *bo) { return bo ? bo->handle : 0; }

int amdoss_npu_buffer_sync(amdoss_npu_buffer *bo, int from_device, size_t offset, size_t size)
{
  if (!bo || (from_device != 0 && from_device != 1) || offset > bo->size || size > bo->size - offset)
    return -EINVAL;
  struct amdxdna_drm_sync_bo sync = {
    .handle = bo->handle, .direction = from_device,
    .offset = offset, .size = size,
  };
  return call_ioctl(bo->npu->fd, DRM_IOCTL_AMDXDNA_SYNC_BO, &sync);
}

int amdoss_npu_buffer_export_fd(amdoss_npu_buffer *bo, int *out_fd)
{
  if (!bo || !out_fd)
    return -EINVAL;
  struct drm_prime_handle handle = {.handle = bo->handle};
  int rc = call_ioctl(bo->npu->fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &handle);
  if (rc)
    return rc;
  *out_fd = handle.fd;
  return 0;
}

int amdoss_npu_buffer_import_fd(amdoss_npu *npu, int fd, amdoss_npu_buffer **out)
{
  if (!npu || fd < 0 || !out)
    return -EINVAL;
  *out = NULL;

  struct drm_prime_handle prime = {.fd = fd};
  int rc = call_ioctl(npu->fd, DRM_IOCTL_PRIME_FD_TO_HANDLE, &prime);
  if (rc)
    return rc;

  /* An imported BO only gets a device-visible (user) address once it has been
   * mapped in this process: with PASID enabled the NPU programs the same
   * virtual address the CPU uses. Query the map offset, map it, then read the
   * address back out of BO_INFO. */
  struct amdxdna_drm_get_bo_info info = {.handle = prime.handle};
  rc = call_ioctl(npu->fd, DRM_IOCTL_AMDXDNA_GET_BO_INFO, &info);
  if (rc)
    goto fail;

  /* The dma-buf exposes its length through lseek(SEEK_END). */
  off_t size = lseek(fd, 0, SEEK_END);
  if (size <= 0) {
    rc = size < 0 ? -errno : -EINVAL;
    goto fail;
  }

  amdoss_npu_buffer *bo = calloc(1, sizeof(*bo));
  if (!bo) {
    rc = -ENOMEM;
    goto fail;
  }
  void *map = mmap(NULL, (size_t)size, PROT_READ | PROT_WRITE, MAP_SHARED, npu->fd,
                   info.map_offset);
  if (map == MAP_FAILED) {
    rc = -errno;
    free(bo);
    goto fail;
  }
  info = (struct amdxdna_drm_get_bo_info){.handle = prime.handle};
  rc = call_ioctl(npu->fd, DRM_IOCTL_AMDXDNA_GET_BO_INFO, &info);
  if (rc || !info.xdna_addr || info.xdna_addr == UINT64_MAX) {
    rc = rc ? rc : -ENOTSUP;
    munmap(map, (size_t)size);
    free(bo);
    goto fail;
  }

  bo->npu = npu;
  bo->handle = prime.handle;
  bo->type = AMDOSS_NPU_BUFFER_SHMEM;
  bo->size = (size_t)size;
  bo->address = info.xdna_addr;
  bo->map = map;
  bo->owns_mapping = 1;
  bo->next = npu->buffers;
  npu->buffers = bo;
  *out = bo;
  return 0;

fail:
  close_bo(npu->fd, prime.handle);
  return rc;
}

static struct npu_context **find_context(amdoss_npu *npu, uint32_t handle)
{
  struct npu_context **link = &npu->contexts;
  while (*link && (*link)->handle != handle)
    link = &(*link)->next;
  return link;
}

/* A requested start column must be aligned to four columns; the 2.23.0 aie2
 * scheduler ignores it, but the value is still validated here and on the aie4
 * path that does honor it. */
#define AMDOSS_NPU_MIN_COL_ALIGN 4u

static int context_create(amdoss_npu *npu, uint32_t columns, uint32_t start_column,
                          uint32_t ops, uint32_t *out)
{
  if (!out)
    return -EINVAL;
  *out = 0;
  if (!npu || !columns)
    return -EINVAL;
  struct amdxdna_drm_query_aie_metadata meta = {0};
  int rc = info_query(npu->fd, DRM_AMDXDNA_QUERY_AIE_METADATA, &meta, sizeof(meta));
  if (rc) return rc;
  if (columns > meta.cols || !meta.core.row_count)
    return -EINVAL;
  if (start_column != USER_START_COL_NOT_REQUESTED) {
    if (start_column % AMDOSS_NPU_MIN_COL_ALIGN ||
        start_column + columns > meta.cols)
      return -EINVAL;
  }
  rc = ensure_heap(npu);
  if (rc) return rc;
  struct npu_context *context = calloc(1, sizeof(*context));
  if (!context) return -ENOMEM;
  struct amdxdna_qos_info qos = {
    .priority = AMDXDNA_QOS_NORMAL_PRIORITY,
    .user_start_col = start_column,
  };
  struct amdxdna_drm_create_hwctx create = {
    .qos_p = (uintptr_t)&qos, .max_opc = ops,
    .num_tiles = columns * meta.core.row_count,
  };
  rc = call_ioctl(npu->fd, DRM_IOCTL_AMDXDNA_CREATE_HWCTX, &create);
  if (rc) { free(context); return rc; }
  context->handle = create.handle;
  context->syncobj = create.syncobj_handle;
  context->next = npu->contexts;
  npu->contexts = context;
  *out = create.handle;
  return 0;
}

int amdoss_npu_context_create(amdoss_npu *npu, uint32_t columns, uint32_t ops,
                              uint32_t *out)
{
  return context_create(npu, columns, USER_START_COL_NOT_REQUESTED, ops, out);
}

int amdoss_npu_context_create_at(amdoss_npu *npu, uint32_t columns,
                                 uint32_t start_column, uint32_t ops,
                                 uint32_t *out)
{
  return context_create(npu, columns, start_column, ops, out);
}

int amdoss_npu_context_destroy(amdoss_npu *npu, uint32_t handle)
{
  if (!npu || !handle)
    return -EINVAL;
  struct npu_context **link = find_context(npu, handle);
  if (!*link) return -ENOENT;
  struct npu_context *context = *link;
  struct amdxdna_drm_destroy_hwctx destroy = {.handle = handle};
  int rc = call_ioctl(npu->fd, DRM_IOCTL_AMDXDNA_DESTROY_HWCTX, &destroy);
  if (rc) return rc;
  struct drm_syncobj_destroy sync = {.handle = context->syncobj};
  if (sync.handle)
    rc = call_ioctl(npu->fd, DRM_IOCTL_SYNCOBJ_DESTROY, &sync);
  *link = context->next;
  free(context);
  return rc;
}

int amdoss_npu_context_configure(amdoss_npu *npu, uint32_t handle,
                                 const struct amdoss_npu_cu *cus, size_t count)
{
  if (!npu || !handle || !cus || !count)
    return -EINVAL;
  /* CONFIG_HWCTX limits its parameter buffer to one page (4096 bytes). */
  const size_t header = sizeof(struct amdxdna_hwctx_param_config_cu);
  const size_t entry = sizeof(struct amdxdna_cu_config);
  if (count > (4096 - header) / entry)
    return -E2BIG;
  struct npu_context *context = *find_context(npu, handle);
  if (!context) return -ENOENT;
  if (context->configured) return -EALREADY;
  for (size_t i = 0; i < count; ++i) {
    if (!cus[i].pdi || cus[i].pdi->npu != npu ||
        cus[i].pdi->type != AMDOSS_NPU_BUFFER_DEVICE)
      return -EINVAL;
  }
  size_t size = header + count * entry;
  struct amdxdna_hwctx_param_config_cu *config = calloc(1, size);
  if (!config) return -ENOMEM;
  config->num_cus = count;
  int rc = 0;
  for (size_t i = 0; i < count; ++i) {
    rc = amdoss_npu_buffer_sync(cus[i].pdi, 0, 0, cus[i].pdi->size);
    if (rc) goto done;
    config->cu_configs[i].cu_bo = cus[i].pdi->handle;
    config->cu_configs[i].cu_func = cus[i].function;
  }
  struct amdxdna_drm_config_hwctx request = {
    .handle = handle, .param_type = DRM_AMDXDNA_HWCTX_CONFIG_CU,
    .param_val = (uintptr_t)config, .param_val_size = size,
  };
  rc = call_ioctl(npu->fd, DRM_IOCTL_AMDXDNA_CONFIG_HWCTX, &request);
  if (!rc) context->configured = 1;
done:
  free(config);
  return rc;
}

/* The aie2 driver implements DRM_AMDXDNA_HWCTX_ASSIGN_DBG_BUF/REMOVE_DBG_BUF
 * by sending an MSG_OP_CONFIG_DEBUG_BO firmware request that registers a
 * device BO as the context's debug buffer (coredump/log region). The kernel
 * passes the BO handle by value in param_val and ignores param_val_size. */
static int context_debug_buffer(amdoss_npu *npu, uint32_t handle,
                                amdoss_npu_buffer *buffer, uint32_t param_type)
{
  if (!npu || !handle || !buffer || buffer->npu != npu)
    return -EINVAL;
  struct npu_context *context = *find_context(npu, handle);
  if (!context) return -ENOENT;
  struct amdxdna_drm_config_hwctx request = {
    .handle = handle, .param_type = param_type,
    .param_val = buffer->handle, .param_val_size = 0,
  };
  return call_ioctl(npu->fd, DRM_IOCTL_AMDXDNA_CONFIG_HWCTX, &request);
}

int amdoss_npu_context_attach_debug_buffer(amdoss_npu *npu, uint32_t handle,
                                           amdoss_npu_buffer *buffer)
{
  return context_debug_buffer(npu, handle, buffer, DRM_AMDXDNA_HWCTX_ASSIGN_DBG_BUF);
}

int amdoss_npu_context_detach_debug_buffer(amdoss_npu *npu, uint32_t handle,
                                           amdoss_npu_buffer *buffer)
{
  return context_debug_buffer(npu, handle, buffer, DRM_AMDXDNA_HWCTX_REMOVE_DBG_BUF);
}

int amdoss_npu_command_build_npu(amdoss_npu_buffer *command,
                                 amdoss_npu_buffer *instruction,
                                 uint32_t cu_index,
                                 const uint32_t *args, size_t arg_words)
{
  if (!command || !instruction || command->npu != instruction->npu ||
      command->type != AMDOSS_NPU_BUFFER_COMMAND ||
      instruction->type != AMDOSS_NPU_BUFFER_DEVICE || !instruction->address || instruction->address == UINT64_MAX ||
      !instruction->size || instruction->size % 4 ||
      cu_index >= 32 || (arg_words && !args) || instruction->size > UINT32_MAX)
    return -EINVAL;
  /* ERT header + mandatory CU mask + ert_npu_data (4 words) + register map. */
  if (arg_words > 35 ||
      arg_words + 5 > 0x7ff || command->size < (arg_words + 6) * sizeof(uint32_t))
    return -E2BIG;
  uint32_t *packet = command->map;
  memset(packet, 0, (arg_words + 6) * sizeof(*packet));
  const uint32_t count = (uint32_t)arg_words + 5;
  packet[0] = 1u /* ERT_CMD_STATE_NEW */ | (count << 12) | (20u << 23) | (3u << 28); /* ERT_CU */
  packet[1] = 1u << cu_index;
  packet[2] = (uint32_t)instruction->address;
  packet[3] = (uint32_t)(instruction->address >> 32);
  packet[4] = (uint32_t)instruction->size;
  packet[5] = 0; /* no instruction properties */
  if (arg_words) memcpy(packet + 6, args, arg_words * sizeof(*args));
  return 0;
}

int amdoss_npu_command_chain_build(amdoss_npu_buffer *chain,
                                   amdoss_npu_buffer *const *commands,
                                   size_t command_count)
{
  if (!chain || chain->type != AMDOSS_NPU_BUFFER_COMMAND ||
      !commands || command_count < 2)
    return -EINVAL;
  /* ERT_CMD_CHAIN header + ert_cmd_chain_data (6 words) + 2 words per
   * 64-bit command BO handle. The chain may address at most 0x7ff payload
   * words minus the six-word fixed part. */
  if (command_count > (0x7ffu - 6u) / 2u)
    return -E2BIG;
  for (size_t i = 0; i < command_count; ++i) {
    if (!commands[i] || commands[i]->npu != chain->npu ||
        commands[i]->type != AMDOSS_NPU_BUFFER_COMMAND)
      return -EINVAL;
  }
  size_t payload_words = 6u + 2u * command_count;
  if (chain->size < (payload_words + 1u) * sizeof(uint32_t))
    return -E2BIG;
  uint32_t *packet = chain->map;
  memset(packet, 0, (payload_words + 1u) * sizeof(*packet));
  packet[0] = 1u /* ERT_CMD_STATE_NEW */ |
              ((uint32_t)payload_words << 12) | (19u << 23); /* ERT_CMD_CHAIN */
  packet[1] = (uint32_t)command_count; /* command_count */
  packet[2] = 0;                       /* submit_index */
  packet[3] = 0;                       /* error_index */
  /* packet[4..6] are reserved[3] and stay zero. */
  for (size_t i = 0; i < command_count; ++i) {
    uint64_t handle = amdoss_npu_buffer_handle(commands[i]);
    packet[7u + 2u * i] = (uint32_t)handle;
    packet[8u + 2u * i] = (uint32_t)(handle >> 32);
  }
  return 0;
}

int amdoss_npu_command_state(amdoss_npu_buffer *command, uint32_t *out_state)
{
  if (!command || !out_state || command->type != AMDOSS_NPU_BUFFER_COMMAND ||
      !command->map || command->size < 2 * sizeof(uint32_t))
    return -EINVAL;
  /* The low nibble of the header's first word is the ERT_CMD_STATE. */
  *out_state = ((const uint32_t *)command->map)[0] & 0xfu;
  return 0;
}

enum transaction_opcode {
  TXN_WRITE32 = 0x00, TXN_BLOCKWRITE = 0x01, TXN_MASKWRITE = 0x03,
  TXN_MASKPOLL = 0x04, TXN_SYNC = 0x80, TXN_DDR_PATCH = 0x81,
};

static int transaction_size(const uint32_t *words, size_t remaining,
                            size_t *out_words)
{
  if (!remaining) return -EINVAL;
  size_t bytes;
  switch (words[0] & 0xff) {
  case TXN_WRITE32: bytes = 24; break;
  case TXN_MASKWRITE: case TXN_MASKPOLL: bytes = 28; break;
  case TXN_BLOCKWRITE:
    if (remaining < 4) return -EINVAL;
    bytes = words[3];
    if (bytes < 16) return -EINVAL;
    break;
  case TXN_SYNC: case TXN_DDR_PATCH:
    if (remaining < 2) return -EINVAL;
    bytes = words[1];
    if (bytes < 8) return -EINVAL;
    break;
  default: return -EINVAL;
  }
  if (bytes % sizeof(uint32_t) || bytes / sizeof(uint32_t) > remaining)
    return -EINVAL;
  *out_words = bytes / sizeof(uint32_t);
  return 0;
}

/* Find the latest preceding BLOCKWRITE covering both address words. Reject
 * an intervening register write: folding across it would change execution. */
static int transaction_patch_target(uint32_t *words, size_t end, uint32_t reg,
                                    size_t *target)
{
  size_t pos = 4, found = 0;
  if (reg > UINT32_MAX - 4 || reg % 4) return -EINVAL;
  while (pos < end) {
    size_t length;
    if (transaction_size(words + pos, end - pos, &length)) return -EINVAL;
    uint32_t op = words[pos] & 0xff;
    if (op == TXN_BLOCKWRITE) {
      uint32_t base = words[pos + 2];
      size_t bytes = (length - 4) * 4;
      if ((uint64_t)base + bytes > UINT64_C(0x100000000)) return -EINVAL;
      if (reg >= base && (uint64_t)reg + 8 <= (uint64_t)base + bytes)
        found = pos + 4 + (reg - base) / 4;
      else if ((uint64_t)base < (uint64_t)reg + 8 && (uint64_t)reg < (uint64_t)base + bytes)
        found = 0;
    } else if (op != TXN_DDR_PATCH) {
      /* Only contiguous descriptor writes and patches can be folded safely. */
      found = 0;
    }
    pos += length;
  }
  if (!found) return -EINVAL;
  *target = found;
  return 0;
}

int amdoss_npu_transaction_resolve_ddr_patches(uint32_t *words,
                                               size_t *count,
                                               const uint64_t *addresses,
                                               size_t address_count,
                                               uint64_t aperture_offset)
{
  if (!words || !count || (address_count && !addresses) || *count < 4)
    return -EINVAL;
  if (*count > UINT32_MAX / sizeof(*words)) return -E2BIG;
  size_t original = *count, pos = 4, operations = 0;
  if (words[3] != original * sizeof(*words)) return -EINVAL;
  /* This implements the observed XAie legacy transaction 0.1 format. */
  if ((words[0] & 0xffff) != 0x0100) return -ENOTSUP;
  while (pos < original) {
    size_t length;
    if (transaction_size(words + pos, original - pos, &length)) return -EINVAL;
    pos += length;
    ++operations;
  }
  if (operations != words[2]) return -EINVAL;
  uint32_t *copy = malloc(original * sizeof(*copy));
  if (!copy) return -ENOMEM;
  memcpy(copy, words, original * sizeof(*copy));
  int rc = 0;
  size_t patches = 0;
  for (pos = 4; pos < original;) {
    size_t length;
    rc = transaction_size(copy + pos, original - pos, &length);
    if (rc) goto done;
    if ((copy[pos] & 0xff) == TXN_DDR_PATCH) {
      /* Legacy patch payload uses aligned 64-bit reg/arg/offset fields.
       * Only a 32-bit register aperture and action zero are supported. */
      if (length != 12 || copy[pos + 5] || copy[pos + 7] || copy[pos + 9] ||
          copy[pos + 8] >= address_count) { rc = -EINVAL; goto done; }
      uint64_t address = addresses[copy[pos + 8]];
      uint64_t offset = copy[pos + 10] | ((uint64_t)copy[pos + 11] << 32);
      if (UINT64_MAX - address < aperture_offset ||
          UINT64_MAX - (address += aperture_offset) < offset) {
        rc = -ERANGE; goto done;
      }
      address += offset;
      if (address >> 48) { rc = -ERANGE; goto done; }
      size_t target;
      rc = transaction_patch_target(copy, pos, copy[pos + 6], &target);
      if (rc) goto done;
      copy[target] = (uint32_t)address;
      copy[target + 1] = (copy[target + 1] & 0xffff0000u) | (uint32_t)(address >> 32);
      ++patches;
    }
    pos += length;
  }
  size_t out = 4;
  for (pos = 4; pos < original;) {
    size_t length;
    rc = transaction_size(copy + pos, original - pos, &length);
    if (rc) goto done;
    if ((copy[pos] & 0xff) != TXN_DDR_PATCH) {
      memmove(copy + out, copy + pos, length * sizeof(*copy));
      out += length;
    }
    pos += length;
  }
  copy[2] -= (uint32_t)patches;
  copy[3] = (uint32_t)(out * sizeof(*copy));
  memcpy(words, copy, out * sizeof(*copy));
  *count = out;
done:
  free(copy);
  return rc;
}

int amdoss_npu_bo_usage(amdoss_npu *npu, int64_t pid, struct amdoss_npu_bo_usage *out)
{
  if (!npu || !out || pid <= 0)
    return -EINVAL;
  struct amdxdna_drm_bo_usage usage = {.pid = (uint64_t)pid};
  int rc = array_get(npu->fd, DRM_AMDXDNA_BO_USAGE, &usage, sizeof(usage));
  if (rc)
    return rc;
  out->total = usage.total_usage;
  out->internal = usage.internal_usage;
  out->heap = usage.heap_usage;
  return 0;
}

static uint32_t fw_channel_get_param(enum amdoss_npu_fw_channel channel,
                                     uint32_t log_param, uint32_t trace_param)
{
  return channel == AMDOSS_NPU_FW_LOG ? log_param : trace_param;
}

int amdoss_npu_fw_channel_state(amdoss_npu *npu, enum amdoss_npu_fw_channel channel,
                                struct amdoss_npu_fw_channel_state *out)
{
  if (!npu || !out || (channel != AMDOSS_NPU_FW_LOG && channel != AMDOSS_NPU_FW_TRACE))
    return -EINVAL;
  struct amdxdna_drm_get_dpt_state state;
  uint32_t param = fw_channel_get_param(channel, DRM_AMDXDNA_FW_LOG_CONFIG,
                                        DRM_AMDXDNA_FW_TRACE_CONFIG);
  int rc = array_get(npu->fd, param, &state, sizeof(state));
  if (rc)
    return rc;
  out->payload_version = state.version;
  out->enabled = state.status;
  out->config = state.config;
  return 0;
}

int amdoss_npu_fw_channel_set(amdoss_npu *npu, enum amdoss_npu_fw_channel channel,
                              int enable, uint32_t config)
{
  if (!npu || (channel != AMDOSS_NPU_FW_LOG && channel != AMDOSS_NPU_FW_TRACE))
    return -EINVAL;
  struct amdxdna_drm_set_dpt_state state = {.action = enable ? 1u : 0u, .config = config};
  uint32_t param = fw_channel_get_param(channel, DRM_AMDXDNA_SET_FW_LOG_STATE,
                                        DRM_AMDXDNA_SET_FW_TRACE_STATE);
  return state_set(npu->fd, param, &state, sizeof(state));
}

int amdoss_npu_fw_channel_read(amdoss_npu *npu, enum amdoss_npu_fw_channel channel,
                               void *out, size_t *size, uint64_t *offset, int wait)
{
  if (!npu || !out || !size || !offset ||
      (channel != AMDOSS_NPU_FW_LOG && channel != AMDOSS_NPU_FW_TRACE))
    return -EINVAL;
  if (*size == 0 || *size > UINT32_MAX || *size < AMDOSS_NPU_DPT_FOOTER_SIZE)
    return -EINVAL;
  /* The driver keeps its own copy of the footer in the last 4 KiB of the
   * buffer and reads the caller's request from there before overwriting it
   * with the result, so the payload capacity is *size - footer. */
  struct amdxdna_dpt_metadata footer = {
    .offset = *offset,
    .size = (uint32_t)(*size - sizeof(footer)),
    .watch = !!wait,
  };
  memcpy((char *)out + *size - sizeof(footer), &footer, sizeof(footer));
  uint32_t param = fw_channel_get_param(channel, DRM_AMDXDNA_FW_LOG, DRM_AMDXDNA_FW_TRACE);
  int rc = array_get(npu->fd, param, out, (uint32_t)*size);
  if (rc)
    return rc;
  memcpy(&footer, (char *)out + *size - sizeof(footer), sizeof(footer));
  *offset = footer.offset;
  *size = footer.size;
  return 0;
}

int amdoss_npu_submit(amdoss_npu *npu, uint32_t context, uint32_t command,
                     const uint32_t *args, size_t count, uint64_t *seq)
{
  if (!npu || !context || !command || count > UINT32_MAX || (count && !args) || !seq)
    return -EINVAL;
  if (!*find_context(npu, context)) return -ENOENT;
  struct amdxdna_drm_exec_cmd submit = {
    .hwctx = context, .type = AMDXDNA_CMD_SUBMIT_EXEC_BUF,
    .cmd_handles = command, .args = (uintptr_t)args,
    .cmd_count = 1, .arg_count = count,
  };
  int rc = call_ioctl(npu->fd, DRM_IOCTL_AMDXDNA_EXEC_CMD, &submit);
  if (!rc) *seq = submit.seq;
  return rc;
}

int amdoss_npu_wait(amdoss_npu *npu, uint32_t context, uint64_t sequence, uint32_t timeout_ms)
{
  if (!npu || !context)
    return -EINVAL;
  struct npu_context *ctx = *find_context(npu, context);
  if (!ctx) return -ENOENT;
  if (!ctx->syncobj) return -EOPNOTSUPP;
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC, &now)) return -errno;
  struct drm_syncobj_timeline_wait wait = {
    .handles = (uintptr_t)&ctx->syncobj, .points = (uintptr_t)&sequence,
    .timeout_nsec = timeout_ms == UINT32_MAX ? INT64_MAX :
      (int64_t)now.tv_sec * 1000000000 + now.tv_nsec + (int64_t)timeout_ms * 1000000,
    .count_handles = 1, .flags = DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT,
  };
  return call_ioctl(npu->fd, DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT, &wait);
}

void amdoss_npu_close(amdoss_npu *npu)
{
  if (!npu) return;
  while (npu->contexts) {
    struct npu_context *context = npu->contexts;
    if (amdoss_npu_context_destroy(npu, context->handle) && npu->contexts == context) {
      npu->contexts = context->next;
      free(context);
    }
  }
  amdoss_npu_buffer *heap = npu->heap;
  for (amdoss_npu_buffer *bo = npu->buffers, *next; bo; bo = next) {
    next = bo->next;
    if (bo != heap) amdoss_npu_buffer_destroy(bo);
  }
  npu->heap = NULL;
  amdoss_npu_buffer_destroy(heap);
  close(npu->fd);
  free(npu);
}
