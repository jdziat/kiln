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

/* Export a buffer as a dma-buf file descriptor so another DRM device (or
 * another process) can import it. The caller owns the returned fd and must
 * close it. Works for the shmem buffer type; a DEVICE or DEVICE_HEAP buffer
 * may be refused by the kernel. */
int amdoss_npu_buffer_export_fd(amdoss_npu_buffer *buffer, int *out_fd);

/* Import a dma-buf exported by another DRM device as an NPU buffer. The
 * returned buffer maps the shared memory in this process and reports a
 * device address usable in NPU commands. The caller keeps ownership of fd
 * and may close it once this returns. */
int amdoss_npu_buffer_import_fd(amdoss_npu *npu, int fd,
                                amdoss_npu_buffer **out_buffer);

/* Create/destroy a hardware AIE partition.  A command BO can then be submitted
 * with amdoss_npu_submit; its layout is the public AMDXDNA EXEC_CMD protocol. */
int amdoss_npu_context_create(amdoss_npu *npu, uint32_t columns,
                              uint32_t ops_per_cycle, uint32_t *out_handle);
/* Like amdoss_npu_context_create, but request a specific starting column in
 * the QoS hint. amdoss validates that start_column is a multiple of 4 and that
 * start_column + columns fits inside the array before submitting, returning
 * -EINVAL otherwise. Whether the request is honored is up to the kernel: the
 * 2.23.0 aie2 scheduler ignores user_start_col and packs contexts onto one
 * partition, so use amdoss_npu_query_contexts to read the actual placement
 * rather than assuming the requested column was used. */
int amdoss_npu_context_create_at(amdoss_npu *npu, uint32_t columns,
                                 uint32_t start_column, uint32_t ops_per_cycle,
                                 uint32_t *out_handle);
int amdoss_npu_context_destroy(amdoss_npu *npu, uint32_t handle);
struct amdoss_npu_cu {
  amdoss_npu_buffer *pdi;
  uint8_t function;
};
/* Configure the KMQ compute units before submitting executable commands.
 * Each PDI must be a DEVICE buffer owned by npu, containing a compatible
 * compiled image. This call synchronizes the buffers to the device. Keep
 * them alive and unchanged until the context is destroyed. Configuration
 * is allowed once per context; failures may be retried. */
int amdoss_npu_context_configure(amdoss_npu *npu, uint32_t context,
                                 const struct amdoss_npu_cu *cus, size_t count);
/* Attach or detach the context's firmware debug buffer. The aie2 driver
 * forwards an MSG_OP_CONFIG_DEBUG_BO request to firmware registering a DEVICE
 * BO as the coredump/log region for this context; the buffer must outlive the
 * attachment. Returns 0, a negative errno, or -EOPNOTSUPP when the firmware
 * rejects the registration (older firmware without coredump support). */
int amdoss_npu_context_attach_debug_buffer(amdoss_npu *npu, uint32_t context,
                                           amdoss_npu_buffer *buffer);
int amdoss_npu_context_detach_debug_buffer(amdoss_npu *npu, uint32_t context,
                                           amdoss_npu_buffer *buffer);
/* Write a public ERT_START_NPU packet to command. instruction must be a
 * synchronized DEVICE BO. kernel_args are the kernel-specific u32 register
 * map words that follow the NPU instruction descriptor. cu_index selects one
 * configured CU (0 through 31). Pass the argument BO handles separately to
 * amdoss_npu_submit so the kernel can keep them alive for the job. */
int amdoss_npu_command_build_npu(amdoss_npu_buffer *command,
                                 amdoss_npu_buffer *instruction,
                                 uint32_t cu_index,
                                 const uint32_t *kernel_args,
                                 size_t kernel_arg_words);
/* Write a public ERT_CMD_CHAIN packet to chain that references command_count
 * ERT_START_NPU command BOs. The whole chain is submitted as one job with
 * amdoss_npu_submit using the chain BO handle, and the firmware runs the
 * commands in order on the context. commands must hold at least two entries,
 * all COMMAND BOs owned by the same npu as chain. */
int amdoss_npu_command_chain_build(amdoss_npu_buffer *chain,
                                   amdoss_npu_buffer *const *commands,
                                   size_t command_count);
/* Read the ERT command state from a command buffer written by
 * amdoss_npu_command_build_npu. Values match the kernel's ert.h: 0 NEW,
 * 1 QUEUED, 2 SUBMITTED, 3 RUNNING, 4 COMPLETE, 5 ERROR, 6 ABORT,
 * 7 TIMEOUT, 8 NORESPONSE. Returns 0 or a negative errno. */
int amdoss_npu_command_state(amdoss_npu_buffer *command, uint32_t *out_state);
/* Resolve XRT-style DDR_PATCH instructions in an AIE transaction stream.
 * words is modified in place and word_count is reduced as patch instructions
 * are removed. addresses[arg_index], plus aperture_offset and the instruction
 * argument offset, is written into the matching BLOCKWRITE BD address fields.
 * Supports legacy transaction version 0.1, action-zero patches targeting a
 * preceding BLOCKWRITE with no intervening non-BLOCKWRITE operation.
 * Preserves the input and count on error. Returns -EINVAL for malformed,
 * unknown, or unresolved operations, -ENOTSUP for other versions, and
 * -ERANGE for address overflow. Does not validate all hardware register
 * semantics; callers must supply compatible compiled instructions. */
int amdoss_npu_transaction_resolve_ddr_patches(uint32_t *words,
                                               size_t *word_count,
                                               const uint64_t *addresses,
                                               size_t address_count,
                                               uint64_t aperture_offset);
int amdoss_npu_submit(amdoss_npu *npu, uint32_t context, uint32_t command_bo,
                      const uint32_t *argument_bos, size_t argument_count,
                      uint64_t *out_sequence);
/* Wait for a submitted sequence using the context timeline syncobj.
 * timeout_ms may be UINT32_MAX for no deadline. */
int amdoss_npu_wait(amdoss_npu *npu, uint32_t context, uint64_t sequence,
                    uint32_t timeout_ms);

/* Read the firmware's last cached asynchronous error for this device. The
 * XDNA driver records an entry when a hardware context faults; this returns
 * it so callers can report why a command ended in ERROR/TIMEOUT/NORESPONSE.
 * The err_code layout is the XRT code: ErrorNum, Driver, Severity, Module and
 * Class bit fields; the amdoss_npu_error_* helpers decode it. A zero err_code
 * with a zero return means the driver has no cached error. Returns 0 or a
 * negative errno. */
struct amdoss_npu_async_error {
  uint64_t err_code;
  uint64_t ts_us;
  uint64_t extra_err_code;
};
int amdoss_npu_last_async_error(amdoss_npu *npu,
                                struct amdoss_npu_async_error *out);
unsigned amdoss_npu_error_number(uint64_t err_code);
unsigned amdoss_npu_error_driver(uint64_t err_code);
unsigned amdoss_npu_error_severity(uint64_t err_code);
unsigned amdoss_npu_error_module(uint64_t err_code);
unsigned amdoss_npu_error_class(uint64_t err_code);

/* One hardware-context status record, matching the driver's
 * struct amdxdna_drm_query_hwctx byte for byte. command_submissions and
 * command_completions are per-context counters the kernel keeps; migrations,
 * preemptions and errors are reserved by the 2.23.0 ABI and currently zero. */
struct amdoss_npu_hwctx {
  uint32_t context_id;
  uint32_t start_col;
  uint32_t num_col;
  int64_t pid;
  uint64_t command_submissions;
  uint64_t command_completions;
  uint64_t migrations;
  uint64_t preemptions;
  uint64_t errors;
};
/* Enumerate every hardware context on the device, across all clients. count is
 * the capacity of out on entry and the number of records written on success.
 * Pass out == NULL with count == 0 to discover how many records the driver
 * would return. Returns 0, -ENOSPC when the buffer is too small (count is set
 * to the required size), or another negative errno. */
int amdoss_npu_query_contexts(amdoss_npu *npu, struct amdoss_npu_hwctx *out,
                              size_t *count);

/* A named clock exposed by the driver (name is NUL-terminated, up to 15 chars). */
struct amdoss_npu_clock {
  char name[16];
  uint32_t freq_mhz;
  uint32_t pad;
};
struct amdoss_npu_clocks {
  struct amdoss_npu_clock mp_npu_clock;
  struct amdoss_npu_clock h_clock;
};
/* DRM_AMDXDNA_QUERY_CLOCK_METADATA: the current MP-NPU and H clock rates. */
int amdoss_npu_clocks(amdoss_npu *npu, struct amdoss_npu_clocks *out);

/* A single device sensor. input/max/average/highest are in units scaled by
 * pow(10, unitm); on this driver only a Total Power sensor is exposed, with
 * unitm == -3 (milliwatts) and input currently the driver's "unknown"
 * sentinel rather than a live reading. */
struct amdoss_npu_sensor {
  char label[64];
  uint32_t input;
  uint32_t max;
  uint32_t average;
  uint32_t highest;
  char status[64];
  char units[16];
  int8_t unitm;
  uint8_t type;
  uint8_t pad[6];
};
/* DRM_AMDXDNA_QUERY_SENSORS. Only AMDOSS_NPU_SENSOR_POWER is defined today. */
#define AMDOSS_NPU_SENSOR_POWER 0
int amdoss_npu_sensor(amdoss_npu *npu, struct amdoss_npu_sensor *out);

/* DRM_AMDXDNA_GET_FORCE_PREEMPT_STATE / DRM_AMDXDNA_SET_FORCE_PREEMPT. */
int amdoss_npu_force_preempt_get(amdoss_npu *npu, int *enabled);
int amdoss_npu_force_preempt_set(amdoss_npu *npu, int enabled);

/* DRM_AMDXDNA_GET_FRAME_BOUNDARY_PREEMPT_STATE /
 * DRM_AMDXDNA_SET_FRAME_BOUNDARY_PREEMPT. */
int amdoss_npu_frame_boundary_preempt_get(amdoss_npu *npu, int *enabled);
int amdoss_npu_frame_boundary_preempt_set(amdoss_npu *npu, int enabled);

/* DRM_AMDXDNA_QUERY_AIE_VERSION: the AIE array's hardware version, distinct
 * from the firmware version reported by amdoss_npu_info. */
struct amdoss_npu_aie_version {
  uint32_t major, minor;
};
int amdoss_npu_aie_version(amdoss_npu *npu, struct amdoss_npu_aie_version *out);

/* DRM_AMDXDNA_QUERY_AIE_STATUS: the live AIE array status, dumped by the
 * firmware into a caller buffer. cols_filled is a bitmap of the AIE columns
 * whose data was written (one bit per column).
 *
 * The firmware picks the response size, and the driver rejects a buffer that
 * is too small with -EINVAL. That size is larger than cols * column_size on
 * this hardware, so the exact requirement is only learned by trying. Pass
 * out == NULL to probe: amdoss tries doubling sizes from a page and returns
 * the first that works in *size (a size that works, not necessarily the
 * minimum). Pass a buffer whose capacity is *size; on a real query *size is
 * left at the capacity used and the data lands in out. If a caller-supplied
 * buffer is too small the function probes for the working size, sets *size to
 * it, and returns -ENOSPC. */
int amdoss_npu_aie_status(amdoss_npu *npu, void *out, size_t *size,
                          uint32_t *cols_filled);

/* DRM_AMDXDNA_QUERY_TELEMETRY: the firmware telemetry blob.
 *
 * out receives the driver's buffer verbatim: an
 * amdxdna_drm_query_telemetry_header (16 bytes) followed by
 * 4*map_num_elements bytes of context-id map and then firmware-defined data.
 * *size is the capacity of out on entry and the bytes written on success.
 * info, when non-NULL, receives the decoded header fields.
 *
 * Call with out == NULL to discover a working capacity in *size (this probes
 * and reports the header-only minimum). The firmware caps its data region at
 * 8192 bytes, so any capacity in [16 + 4*map_num_elements,
 * 16 + 4*map_num_elements + 8192] succeeds; a smaller buffer returns -ENOSPC
 * with *size set to the minimum, and a larger one returns -EINVAL. */
struct amdoss_npu_telemetry_info {
  uint32_t major;
  uint32_t minor;
  uint32_t type;
  uint32_t map_num_elements;
};
int amdoss_npu_telemetry(amdoss_npu *npu, uint32_t type, void *out, size_t *size,
                         struct amdoss_npu_telemetry_info *info);

/* DRM_AMDXDNA_BO_USAGE: buffer-object memory accounted to a process, summed
 * over every client that process has open on the device. total counts all
 * BOs, internal the driver-managed ones (the DEVICE_HEAP), and heap the
 * device-heap bytes in use. A pid with no client reports zeros, not an
 * error. pid must be nonzero; pass getpid() for the calling process. */
struct amdoss_npu_bo_usage {
  uint64_t total;
  uint64_t internal;
  uint64_t heap;
};
int amdoss_npu_bo_usage(amdoss_npu *npu, int64_t pid, struct amdoss_npu_bo_usage *out);

/* Firmware log and firmware trace (the driver's "DPT" channels). The state
 * query works for any user: enabled is 0 or 1, config is the log level for
 * the log channel and the event-category mask for the trace channel, and
 * payload_version is the firmware's record format (only meaningful while
 * enabled). Changing the state goes through SET_STATE, which the driver
 * marks DRM_ROOT_ONLY, so the setters return -EACCES for normal users.
 * Enabling takes a nonzero config; disabling ignores it. */
enum amdoss_npu_fw_channel {
  AMDOSS_NPU_FW_LOG = 0,
  AMDOSS_NPU_FW_TRACE = 1,
};
struct amdoss_npu_fw_channel_state {
  uint32_t payload_version;
  uint32_t enabled;
  uint32_t config;
};
int amdoss_npu_fw_channel_state(amdoss_npu *npu, enum amdoss_npu_fw_channel channel,
                                struct amdoss_npu_fw_channel_state *out);
int amdoss_npu_fw_channel_set(amdoss_npu *npu, enum amdoss_npu_fw_channel channel,
                              int enable, uint32_t config);
/* Read new firmware log or trace bytes. The driver keeps a ring buffer with a
 * 64-bit monotonic write position; *offset is the caller's read position (start
 * at 0) and is advanced to the driver's write position on return. *size is
 * the capacity of out on entry and the payload bytes copied on return; when
 * the reader fell more than one ring behind, the driver restarts it at the
 * oldest surviving byte. With wait set the call blocks until new data arrives
 * (-EINTR on a signal, -ESHUTDOWN if the channel is disabled meanwhile);
 * without it an empty read returns 0 with *size == 0. Needs CAP_SYS_ADMIN
 * (-EPERM otherwise) and an enabled channel (-ESHUTDOWN otherwise). */
int amdoss_npu_fw_channel_read(amdoss_npu *npu, enum amdoss_npu_fw_channel channel,
                               void *out, size_t *size, uint64_t *offset, int wait);

#ifdef __cplusplus
}
#endif
#endif
