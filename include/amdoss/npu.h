/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_NPU_H
#define AMDOSS_NPU_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct amdoss_npu amdoss_npu;
typedef struct amdoss_npu_buffer amdoss_npu_buffer;

enum amdoss_npu_buffer_type {
  AMDOSS_NPU_BUFFER_SHMEM = 1,
  AMDOSS_NPU_BUFFER_DEVICE_HEAP = 2,
  AMDOSS_NPU_BUFFER_DEVICE = 3,
  AMDOSS_NPU_BUFFER_COMMAND = 4,
};

enum amdoss_npu_power_mode {
  AMDOSS_NPU_POWER_DEFAULT, AMDOSS_NPU_POWER_LOW, AMDOSS_NPU_POWER_MEDIUM,
  AMDOSS_NPU_POWER_HIGH, AMDOSS_NPU_POWER_TURBO,
};

struct amdoss_npu_info {
  char node[128];
  char pci_slot[32];
  uint16_t pci_device;
  uint16_t aie_cols, aie_rows;
  uint32_t aie_major, aie_minor;
  uint32_t firmware_major, firmware_minor, firmware_patch, firmware_build;
  uint64_t clock_max_mhz, tops_max, task_max, tops_current, task_current;
  enum amdoss_npu_power_mode power_mode;
};

/* Integer status APIs return 0 or negative errno. Calls on one device must
 * be serialized by the caller. Closing the device invalidates all its buffers.
 * Opens /dev/accel/accelN. Pass NULL to select the first AMDXDNA node. */
int amdoss_npu_open(amdoss_npu **out, const char *node);
void amdoss_npu_close(amdoss_npu *npu);
int amdoss_npu_info(const amdoss_npu *npu, struct amdoss_npu_info *out);
int amdoss_npu_set_power_mode(amdoss_npu *npu, enum amdoss_npu_power_mode mode);

/* Allocates a kernel-managed NPU buffer and maps it in this process.
 * DEVICE and contexts create a 64MiB DEVICE_HEAP automatically if needed.
 * The heap is retained until device close; destroying it is a no-op because
 * device BOs and hardware contexts depend on its mapping. */
int amdoss_npu_buffer_create(amdoss_npu *npu, size_t size,
                             enum amdoss_npu_buffer_type type,
                             amdoss_npu_buffer **out);
void amdoss_npu_buffer_destroy(amdoss_npu_buffer *buffer);
void *amdoss_npu_buffer_map(amdoss_npu_buffer *buffer);
size_t amdoss_npu_buffer_size(const amdoss_npu_buffer *buffer);
uint64_t amdoss_npu_buffer_device_address(const amdoss_npu_buffer *buffer);
uint32_t amdoss_npu_buffer_handle(const amdoss_npu_buffer *buffer);
int amdoss_npu_buffer_sync(amdoss_npu_buffer *buffer, int from_device,
                           size_t offset, size_t size);

/* Create/destroy a hardware AIE partition.  A command BO can then be submitted
 * with amdoss_npu_submit; its layout is the public AMDXDNA EXEC_CMD protocol. */
int amdoss_npu_context_create(amdoss_npu *npu, uint32_t columns,
                              uint32_t ops_per_cycle, uint32_t *out_handle);
int amdoss_npu_context_destroy(amdoss_npu *npu, uint32_t handle);
int amdoss_npu_submit(amdoss_npu *npu, uint32_t context, uint32_t command_bo,
                      const uint32_t *argument_bos, size_t argument_count,
                      uint64_t *out_sequence);
/* Wait for a submitted sequence using the context timeline syncobj.
 * timeout_ms may be UINT32_MAX for no deadline. */
int amdoss_npu_wait(amdoss_npu *npu, uint32_t context, uint64_t sequence,
                    uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
#endif
