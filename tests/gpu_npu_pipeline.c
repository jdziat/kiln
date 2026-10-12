/* SPDX-License-Identifier: MIT */
/* End-to-end zero-copy pipeline across both devices: the GPU allocates an
 * input and an output buffer, fills the input with SDMA, and exports both as
 * dma-bufs; the NPU imports those fds and runs vector_scalar_add on the AIE
 * cores with the GPU-created memory as its operands; the GPU then reads the
 * NPU's result back through SDMA. No host copy of the payload happens between
 * the two devices. */
#include "amdoss/npu.h"
#include "amdoss/gpu.h"
#include "npu_fixture_file.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define COUNT 1024u

static int check_rc(int rc, const char *what)
{
  if (!rc)
    return 0;
  fprintf(stderr, "%s: %s\n", what, strerror(-rc));
  return 1;
}

int main(void)
{
  size_t pdi_size = 0, insts_size = 0;
  uint8_t *pdi_data = amdoss_test_read_named_fixture("npu_vector_add.pdi", &pdi_size);
  uint8_t *insts = amdoss_test_read_named_fixture("npu_vector_add.insts.bin", &insts_size);
  amdoss_npu *npu = NULL;
  amdoss_gpu *gpu = NULL;
  amdoss_npu_buffer *pdi = NULL, *instruction = NULL, *command = NULL;
  amdoss_npu_buffer *np_in = NULL, *np_out = NULL;
  amdoss_gpu_buffer *g_in = NULL, *g_out = NULL, *g_check = NULL;
  uint32_t values[COUNT];
  uint32_t context = 0;
  uint64_t sequence = 0;
  int in_fd = -1, out_fd = -1;
  int result = 1;

  if (!pdi_data || !insts) {
    fprintf(stderr, "SKIP: fixture files not found (set AMDOSS_TEST_FIXTURES_DIR)\n");
    free(pdi_data);
    free(insts);
    return 77;
  }
  if (insts_size % 4) {
    fprintf(stderr, "instruction fixture is not word aligned\n");
    goto out;
  }

  int rc = amdoss_npu_open(&npu, NULL);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMDXDNA accelerator (%s)\n", strerror(-rc));
    result = 77;
    goto out;
  }
  if (check_rc(rc, "npu open"))
    goto out;
  rc = amdoss_gpu_open(NULL, &gpu);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMD GPU (%s)\n", strerror(-rc));
    result = 77;
    goto out;
  }
  if (check_rc(rc, "gpu open"))
    goto out;

  /* GPU owns the payload. Input is GPU-generated; output is GPU-allocated and
   * handed to the NPU to write. */
  if (check_rc(amdoss_gpu_buffer_alloc(gpu, COUNT * sizeof(uint32_t),
                                       AMDOSS_GPU_HEAP_GTT, &g_in), "gpu input") ||
      check_rc(amdoss_gpu_buffer_alloc(gpu, COUNT * sizeof(uint32_t),
                                       AMDOSS_GPU_HEAP_GTT, &g_out), "gpu output"))
    goto out;
  for (unsigned i = 0; i < COUNT; ++i)
    values[i] = (uint32_t)((int)((i * 37 + 11) % 2001) - 1000);

  void *g_in_map = NULL;
  if (check_rc(amdoss_gpu_buffer_map(g_in, &g_in_map), "map gpu input"))
    goto out;
  memcpy(g_in_map, values, sizeof(values));
  void *g_out_map = NULL;
  if (check_rc(amdoss_gpu_buffer_map(g_out, &g_out_map), "map gpu output"))
    goto out;
  memset(g_out_map, 0xcd, COUNT * sizeof(uint32_t));

  if (check_rc(amdoss_gpu_buffer_export_dmabuf(g_in, &in_fd), "export input") ||
      check_rc(amdoss_gpu_buffer_export_dmabuf(g_out, &out_fd), "export output"))
    goto out;
  if (check_rc(amdoss_npu_buffer_import_fd(npu, in_fd, &np_in), "import input") ||
      check_rc(amdoss_npu_buffer_import_fd(npu, out_fd, &np_out), "import output"))
    goto out;
  if (amdoss_npu_buffer_size(np_in) < COUNT * sizeof(uint32_t) ||
      amdoss_npu_buffer_size(np_out) < COUNT * sizeof(uint32_t)) {
    fprintf(stderr, "imported buffers too small\n");
    goto out;
  }

  if (check_rc(amdoss_npu_buffer_create(npu, pdi_size, AMDOSS_NPU_BUFFER_DEVICE, &pdi),
               "pdi buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, insts_size, AMDOSS_NPU_BUFFER_DEVICE,
                                        &instruction), "instruction buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &command),
               "command buffer"))
    goto out;
  memcpy(amdoss_npu_buffer_map(pdi), pdi_data, pdi_size);
  uint32_t *words = amdoss_npu_buffer_map(instruction);
  memcpy(words, insts, insts_size);
  size_t word_count = insts_size / 4;

  if (check_rc(amdoss_npu_context_create(npu, 1, 0, &context), "context create"))
    goto out;
  struct amdoss_npu_cu cu = {.pdi = pdi, .function = 0};
  if (check_rc(amdoss_npu_context_configure(npu, context, &cu, 1), "configure CU"))
    goto out;

  /* The instruction stream patches in device addresses; the NPU reports the
   * process VA it programs for each imported BO. Use those, not the GPU VAs. */
  uint64_t addresses[2] = {
    amdoss_npu_buffer_device_address(np_in),
    amdoss_npu_buffer_device_address(np_out),
  };
  if (!addresses[0] || addresses[0] == UINT64_MAX ||
      !addresses[1] || addresses[1] == UINT64_MAX) {
    fprintf(stderr, "imported buffers have no usable device address\n");
    goto out;
  }
  if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                 words, &word_count, addresses, 2, UINT64_C(0x80000000)),
               "resolve DDR patches"))
    goto out;

  if (check_rc(amdoss_npu_buffer_sync(np_in, 0, 0, COUNT * sizeof(uint32_t)), "sync in") ||
      check_rc(amdoss_npu_buffer_sync(np_out, 0, 0, COUNT * sizeof(uint32_t)), "sync out") ||
      check_rc(amdoss_npu_buffer_sync(instruction, 0, 0, word_count * sizeof(uint32_t)),
               "sync instruction"))
    goto out;

  uint64_t instruction_address = amdoss_npu_buffer_device_address(instruction);
  uint32_t registers[5 + 4];
  registers[0] = 3;
  registers[1] = 0;
  registers[2] = (uint32_t)instruction_address;
  registers[3] = (uint32_t)(instruction_address >> 32);
  registers[4] = (uint32_t)word_count;
  registers[5] = (uint32_t)addresses[0];
  registers[6] = (uint32_t)(addresses[0] >> 32);
  registers[7] = (uint32_t)addresses[1];
  registers[8] = (uint32_t)(addresses[1] >> 32);
  if (check_rc(amdoss_npu_command_build_npu(command, instruction, 0, registers, 9),
               "encode command"))
    goto out;

  uint32_t argument_bos[3] = {
    amdoss_npu_buffer_handle(instruction),
    amdoss_npu_buffer_handle(np_in),
    amdoss_npu_buffer_handle(np_out),
  };
  if (check_rc(amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(command),
                                 argument_bos, 3, &sequence), "submit"))
    goto out;
  if (check_rc(amdoss_npu_wait(npu, context, sequence, 30000), "wait"))
    goto out;
  uint32_t state = 0;
  if (check_rc(amdoss_npu_command_state(command, &state), "command state"))
    goto out;
  if (state != 4) {
    fprintf(stderr, "NPU command failed with ERT state %u\n", state);
    goto out;
  }
  if (check_rc(amdoss_npu_buffer_sync(np_out, 1, 0, COUNT * sizeof(uint32_t)), "sync out 1"))
    goto out;

  /* Bring the NPU's result back to the GPU with SDMA and read it there. */
  if (check_rc(amdoss_gpu_buffer_alloc(gpu, COUNT * sizeof(uint32_t),
                                       AMDOSS_GPU_HEAP_GTT, &g_check), "gpu check") ||
      check_rc(amdoss_gpu_copy(gpu, g_check, 0, g_out, 0, COUNT * sizeof(uint32_t)),
               "gpu copy result"))
    goto out;
  void *check_map = NULL;
  if (check_rc(amdoss_gpu_buffer_map(g_check, &check_map), "map check"))
    goto out;
  const uint32_t *check = check_map;
  for (unsigned i = 0; i < COUNT; ++i) {
    if (check[i] != values[i] + 1u) {
      fprintf(stderr, "pipeline output[%u] = %u, expected %u\n", i, check[i], values[i] + 1u);
      goto out;
    }
  }
  printf("PASS: GPU-produced data ran through the NPU AIE cores and back to the "
         "GPU with no host copy (%u elements)\n", COUNT);
  result = 0;

out:
  if (in_fd >= 0) close(in_fd);
  if (out_fd >= 0) close(out_fd);
  amdoss_npu_buffer_destroy(np_in);
  amdoss_npu_buffer_destroy(np_out);
  amdoss_npu_buffer_destroy(command);
  amdoss_npu_buffer_destroy(instruction);
  amdoss_npu_buffer_destroy(pdi);
  amdoss_gpu_buffer_free(g_check);
  amdoss_gpu_buffer_free(g_in);
  amdoss_gpu_buffer_free(g_out);
  if (context) amdoss_npu_context_destroy(npu, context);
  if (npu) amdoss_npu_close(npu);
  if (gpu) amdoss_gpu_close(gpu);
  free(pdi_data);
  free(insts);
  return result;
}

