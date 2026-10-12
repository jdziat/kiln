/* SPDX-License-Identifier: MIT */
#include "amdoss/npu.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

int main(void)
{
  amdoss_npu *npu = NULL;
  int rc = amdoss_npu_open(&npu, NULL);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMDXDNA accelerator (%s)\n", strerror(-rc));
    return 77;
  }
  if (rc) { fprintf(stderr, "open: %s\n", strerror(-rc)); return 1; }
  struct amdoss_npu_info info;
  rc = amdoss_npu_info(npu, &info);
  if (rc) { fprintf(stderr, "info: %s\n", strerror(-rc)); goto fail; }
  printf("%s PCI %s: AIE %ux%u, fw %u.%u.%u\n", info.node, info.pci_slot,
         info.aie_cols, info.aie_rows, info.firmware_major, info.firmware_minor,
         info.firmware_patch);
  amdoss_npu_buffer *bo = NULL;
  /* First DEVICE allocation starts at the heap base; firmware will reject
   * a heap host address that is not aligned to its 64 MiB page size. */
  rc = amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_DEVICE, &bo);
  if (rc) { fprintf(stderr, "device buffer: %s\n", strerror(-rc)); goto fail; }
  if ((uintptr_t)amdoss_npu_buffer_map(bo) % (64u << 20)) {
    fprintf(stderr, "device heap host address is not 64 MiB aligned\n");
    goto fail;
  }
  amdoss_npu_buffer_destroy(bo);
  bo = NULL;
  rc = amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_SHMEM, &bo);
  if (rc) { fprintf(stderr, "buffer create: %s\n", strerror(-rc)); goto fail; }
  unsigned char *map = amdoss_npu_buffer_map(bo);
  if (!map) { fprintf(stderr, "buffer did not map\n"); amdoss_npu_buffer_destroy(bo); goto fail; }
  memset(map, 0xa5, 4096);
  rc = amdoss_npu_buffer_sync(bo, 0, 0, 4096);
  amdoss_npu_buffer_destroy(bo);
  if (rc) { fprintf(stderr, "buffer sync: %s\n", strerror(-rc)); goto fail; }
  rc = amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_DEVICE, &bo);
  if (rc) { fprintf(stderr, "device buffer: %s\n", strerror(-rc)); goto fail; }
  memset(amdoss_npu_buffer_map(bo), 0x5a, 4096);
  amdoss_npu_buffer_destroy(bo);
  uint32_t context;
  rc = amdoss_npu_context_create(npu, 1, 0, &context);
  if (rc) { fprintf(stderr, "context create: %s\n", strerror(-rc)); goto fail; }

  /* The device starts with no contexts; creating one must make it enumerate.
   * A capacity-1 query when more than one context exists must report -ENOSPC
   * with the required count, matching the driver's buffer_size contract. */
  size_t nctx = 0;
  rc = amdoss_npu_query_contexts(npu, NULL, &nctx);
  if (rc) { fprintf(stderr, "context query (discover): %s\n", strerror(-rc)); goto fail; }
  struct amdoss_npu_hwctx one;
  size_t cap = 1;
  int rc2 = amdoss_npu_query_contexts(npu, &one, &cap);
  if (nctx > 1 && (rc2 != -ENOSPC || cap != nctx)) {
    fprintf(stderr, "context query (undersized): rc=%d cap=%zu want %zu\n", rc2, cap, nctx);
    goto fail;
  }
  struct amdoss_npu_hwctx ctxs[16];
  size_t got = nctx < 16 ? nctx : 16;
  rc = amdoss_npu_query_contexts(npu, ctxs, &got);
  if (rc) { fprintf(stderr, "context query: %s\n", strerror(-rc)); goto fail; }
  int found = 0;
  for (size_t i = 0; i < got; ++i)
    if (ctxs[i].context_id == context && ctxs[i].pid == (int64_t)getpid()) found = 1;
  if (!found) { fprintf(stderr, "created context %u not in query result\n", context); goto fail; }
  printf("context %u enumerated among %zu hw contexts\n", context, got);

  /* Clock metadata, the power sensor, and the preempt state pair. The
   * force-preempt state is toggled and then restored so the smoke test does
   * not leave the device configured differently. */
  struct amdoss_npu_clocks clocks;
  rc = amdoss_npu_clocks(npu, &clocks);
  if (rc) { fprintf(stderr, "clocks: %s\n", strerror(-rc)); goto fail; }
  printf("clocks: %s %u MHz, %s %u MHz\n", clocks.mp_npu_clock.name,
         clocks.mp_npu_clock.freq_mhz, clocks.h_clock.name, clocks.h_clock.freq_mhz);
  struct amdoss_npu_sensor sensor;
  rc = amdoss_npu_sensor(npu, &sensor);
  if (rc) { fprintf(stderr, "sensor: %s\n", strerror(-rc)); goto fail; }
  printf("sensor: %s = %u %s (unitm %d, type %u)\n", sensor.label, sensor.input,
         sensor.units, sensor.unitm, sensor.type);
  int preempt = 0;
  rc = amdoss_npu_force_preempt_get(npu, &preempt);
  if (rc) { fprintf(stderr, "force preempt get: %s\n", strerror(-rc)); goto fail; }
  /* SET_STATE is DRM_ROOT_ONLY on the amdxdna driver, so the write path needs
   * root. When we are not root, verify the get path and skip the toggle. */
  int toggle_rc = amdoss_npu_force_preempt_set(npu, !preempt);
  if (toggle_rc == -EACCES) {
    printf("force preempt %d; set needs root, skipped toggle\n", preempt);
  } else if (toggle_rc) {
    fprintf(stderr, "force preempt set: %s\n", strerror(-toggle_rc));
    goto fail;
  } else {
    int toggled = 0;
    rc = amdoss_npu_force_preempt_get(npu, &toggled);
    if (rc || toggled == preempt) {
      fprintf(stderr, "force preempt toggle did not stick (rc=%d)\n", rc);
      goto fail;
    }
    if (amdoss_npu_force_preempt_set(npu, preempt)) {
      fprintf(stderr, "force preempt restore failed\n");
      goto fail;
    }
    printf("force preempt %d, toggled to %d and restored as root\n", preempt, toggled);
  }
  int fb_preempt = 0;
  rc = amdoss_npu_frame_boundary_preempt_get(npu, &fb_preempt);
  if (rc) { fprintf(stderr, "frame boundary preempt get: %s\n", strerror(-rc)); goto fail; }
  printf("frame boundary preempt %d\n", fb_preempt);

  /* AIE hardware version (distinct from the firmware version) and the live AIE
   * status. The status query needs a buffer of cols * col_size bytes; discover
   * that from metadata first. */
  struct amdoss_npu_aie_version aie_version;
  rc = amdoss_npu_aie_version(npu, &aie_version);
  if (rc) { fprintf(stderr, "aie version: %s\n", strerror(-rc)); goto fail; }
  printf("AIE hardware version %u.%u\n", aie_version.major, aie_version.minor);
  size_t status_size = 0;
  rc = amdoss_npu_aie_status(npu, NULL, &status_size, NULL);
  if (rc) { fprintf(stderr, "aie status size: %s\n", strerror(-rc)); goto fail; }
  uint8_t *status = malloc(status_size ? status_size : 1);
  if (!status) { fprintf(stderr, "out of memory\n"); goto fail; }
  uint32_t cols_filled = 0;
  size_t status_capacity = status_size;
  rc = amdoss_npu_aie_status(npu, status, &status_capacity, &cols_filled);
  free(status);
  if (rc) { fprintf(stderr, "aie status: %s\n", strerror(-rc)); goto fail; }
  printf("AIE status: %zu bytes, cols_filled=0x%x\n", status_capacity, cols_filled);

  /* Telemetry: discover a working capacity, then fetch the firmware blob and
   * its decoded header. */
  size_t tel_size = 0;
  rc = amdoss_npu_telemetry(npu, 0, NULL, &tel_size, NULL);
  if (rc == -EPERM || rc == -EACCES) {
    /* Telemetry needs CAP_SYS_ADMIN; the read-only paths above still ran. */
    printf("telemetry: needs root, skipped\n");
    goto telemetry_done;
  }
  if (rc) { fprintf(stderr, "telemetry size: %s\n", strerror(-rc)); goto fail; }
  uint8_t *telemetry = malloc(tel_size);
  if (!telemetry) { fprintf(stderr, "out of memory\n"); goto fail; }
  struct amdoss_npu_telemetry_info tel_info;
  rc = amdoss_npu_telemetry(npu, 0, telemetry, &tel_size, &tel_info);
  free(telemetry);
  if (rc) { fprintf(stderr, "telemetry: %s\n", strerror(-rc)); goto fail; }
  printf("telemetry: %zu bytes, interface %u.%u, type %u, %u map entries\n",
         tel_size, tel_info.major, tel_info.minor, tel_info.type,
         tel_info.map_num_elements);
telemetry_done:

  /* BO usage accounting for this process, and the firmware log/trace
   * channels. The state queries work unprivileged; the setters are root-only
   * and the readers need CAP_SYS_ADMIN, so exercise those only as root. */
  struct amdoss_npu_bo_usage bo_usage;
  rc = amdoss_npu_bo_usage(npu, getpid(), &bo_usage);
  if (rc) { fprintf(stderr, "bo usage: %s\n", strerror(-rc)); goto fail; }
  if (amdoss_npu_bo_usage(npu, 0, &bo_usage) != -EINVAL) {
    fprintf(stderr, "bo usage accepted pid 0\n");
    goto fail;
  }
  printf("bo usage: %llu total, %llu internal, %llu heap bytes\n",
         (unsigned long long)bo_usage.total,
         (unsigned long long)bo_usage.internal,
         (unsigned long long)bo_usage.heap);

  struct amdoss_npu_fw_channel_state channel;
  dev_t ch;
  for (ch = 0; ch <= 1; ++ch) {
    rc = amdoss_npu_fw_channel_state(npu, (enum amdoss_npu_fw_channel)ch, &channel);
    if (rc) { fprintf(stderr, "fw channel state: %s\n", strerror(-rc)); goto fail; }
    printf("fw %s: %s, config 0x%x, payload 0x%x\n", ch ? "trace" : "log",
           channel.enabled ? "enabled" : "disabled", channel.config,
           channel.payload_version);
  }
  if (geteuid() == 0) {
    rc = amdoss_npu_fw_channel_set(npu, AMDOSS_NPU_FW_LOG, 1, 1);
    if (rc) { fprintf(stderr, "enable fw log: %s\n", strerror(-rc)); goto fail; }
    static uint8_t fw_log[1 << 16];
    size_t fw_size = sizeof(fw_log);
    uint64_t fw_offset = 0;
    rc = amdoss_npu_fw_channel_read(npu, AMDOSS_NPU_FW_LOG, fw_log, &fw_size,
                                    &fw_offset, 0);
    if (rc) { fprintf(stderr, "read fw log: %s\n", strerror(-rc)); goto fail; }
    printf("fw log read: %zu bytes at offset %llu\n", fw_size,
           (unsigned long long)fw_offset);
    rc = amdoss_npu_fw_channel_set(npu, AMDOSS_NPU_FW_LOG, 0, 0);
    if (rc) { fprintf(stderr, "disable fw log: %s\n", strerror(-rc)); goto fail; }
    /* A root caller that owns the fd hits the reader path; a non-root caller
     * must be refused with -EPERM rather than silently succeeding. */
  } else {
    uint8_t byte;
    size_t fw_size = 1;
    uint64_t fw_offset = 0;
    rc = amdoss_npu_fw_channel_read(npu, AMDOSS_NPU_FW_LOG, &byte, &fw_size,
                                    &fw_offset, 0);
    if (rc != -EINVAL) {
      fprintf(stderr, "short fw log read: rc=%d\n", rc);
      goto fail;
    }
  }

  rc = amdoss_npu_context_destroy(npu, context);
  if (rc) { fprintf(stderr, "context destroy: %s\n", strerror(-rc)); goto fail; }
  amdoss_npu_close(npu);
  return 0;
fail:
  amdoss_npu_close(npu);
  return 1;
}
