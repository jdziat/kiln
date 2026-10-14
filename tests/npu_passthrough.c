/* SPDX-License-Identifier: MIT */
/* End-to-end NPU test using only artifacts in this repository: load the
 * in-repo-built MLIR-AIE npu2_1col passthrough PDI, configure a CU, patch the two
 * DDR addresses, submit a 16 MiB DMA copy, and verify every byte. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"

#define AMDOSS_TEST_NPU_PASSTHROUGH_SIZE (16u * 1024u * 1024u)

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { \
  if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
    return 1; \
  } \
} while (0)

static int check_rc(int rc, const char *what)
{
  if (!rc)
    return 0;
  fprintf(stderr, "%s: %s\n", what, strerror(-rc));
  return 1;
}

int main(void)
{
  const size_t size = AMDOSS_TEST_NPU_PASSTHROUGH_SIZE;
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL, *instruction = NULL, *command = NULL;
  amdoss_npu_buffer *source = NULL, *unused = NULL, *output = NULL;
  uint32_t context = 0;
  uint64_t sequence = 0;
  int result = 1;
  size_t pdi_size = 0, insts_size = 0;
  uint8_t *pdi_data = NULL, *insts = NULL;

  int rc = amdoss_npu_open(&npu, NULL);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMDXDNA accelerator (%s)\n", strerror(-rc));
    return 77;
  }
  if (check_rc(rc, "open"))
    return 1;
  pdi_data = amdoss_test_read_named_fixture("npu_passthrough.pdi", &pdi_size);
  insts = amdoss_test_read_named_fixture("npu_passthrough.insts.bin", &insts_size);
  if (!pdi_data || !insts || insts_size % 4) {
    fprintf(stderr, "SKIP: generated NPU fixtures not found or malformed\n");
    free(pdi_data);
    free(insts);
    amdoss_npu_close(npu);
    return 77;
  }

  if (check_rc(amdoss_npu_buffer_create(npu, pdi_size,
                                        AMDOSS_NPU_BUFFER_DEVICE, &pdi), "pdi buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, insts_size,
                                        AMDOSS_NPU_BUFFER_DEVICE, &instruction), "instruction buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, size, AMDOSS_NPU_BUFFER_SHMEM, &source), "source buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, size, AMDOSS_NPU_BUFFER_SHMEM, &unused), "unused buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, size, AMDOSS_NPU_BUFFER_SHMEM, &output), "output buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &command), "command buffer"))
    goto out;

  memcpy(amdoss_npu_buffer_map(pdi), pdi_data,
         pdi_size);
  uint32_t *words = amdoss_npu_buffer_map(instruction);
  memcpy(words, insts,
         insts_size);
  size_t word_count = insts_size / 4;

  if (check_rc(amdoss_npu_context_create(npu, 1, 0, &context), "context create"))
    goto out;
  struct amdoss_npu_cu cu = {.pdi = pdi, .function = 0};
  if (check_rc(amdoss_npu_context_configure(npu, context, &cu, 1), "configure CU"))
    goto out;

  uint8_t *source_map = amdoss_npu_buffer_map(source);
  uint8_t *output_map = amdoss_npu_buffer_map(output);
  for (size_t i = 0; i < size; ++i)
    source_map[i] = (uint8_t)i;
  memset(output_map, 0xcd, size);
  memset(amdoss_npu_buffer_map(unused), 0, size);

  /* The DDR patch targets are indices 0 and 2; index 1 stays unused. */
  uint64_t addresses[3] = {
    (uint64_t)(uintptr_t)source_map,
    (uint64_t)(uintptr_t)amdoss_npu_buffer_map(unused),
    (uint64_t)(uintptr_t)output_map,
  };
  if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                 words, &word_count, addresses, 3, UINT64_C(0x80000000)),
               "resolve DDR patches"))
    goto out;

  for (int i = 0; i < 3; ++i) {
    amdoss_npu_buffer *bo = i == 0 ? source : i == 1 ? unused : output;
    if (check_rc(amdoss_npu_buffer_sync(bo, 0, 0, size), "sync input"))
      goto out;
  }
  if (check_rc(amdoss_npu_buffer_sync(instruction, 0, 0,
                                      word_count * sizeof(uint32_t)), "sync instruction"))
    goto out;

  uint64_t instruction_address = amdoss_npu_buffer_device_address(instruction);
  uint32_t registers[5 + 6];
  registers[0] = 3;
  registers[1] = 0;
  registers[2] = (uint32_t)instruction_address;
  registers[3] = (uint32_t)(instruction_address >> 32);
  registers[4] = (uint32_t)word_count;
  for (int i = 0; i < 3; ++i) {
    registers[5 + i * 2] = (uint32_t)addresses[i];
    registers[6 + i * 2] = (uint32_t)(addresses[i] >> 32);
  }
  if (check_rc(amdoss_npu_command_build_npu(command, instruction, 0, registers, 11),
               "encode command"))
    goto out;

  uint32_t argument_bos[4] = {
    amdoss_npu_buffer_handle(instruction),
    amdoss_npu_buffer_handle(source),
    amdoss_npu_buffer_handle(unused),
    amdoss_npu_buffer_handle(output),
  };
  if (check_rc(amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(command),
                                 argument_bos, 4, &sequence), "submit"))
    goto out;
  printf("Submitted sequence %llu\n", (unsigned long long)sequence);
  if (check_rc(amdoss_npu_wait(npu, context, sequence, 30000), "wait"))
    goto out;

  uint32_t *command_map = amdoss_npu_buffer_map(command);
  uint32_t state = command_map[0] & 0xf;
  if (state != 4) {
    fprintf(stderr, "command failed with ERT state %u\n", state);
    goto out;
  }
  if (check_rc(amdoss_npu_buffer_sync(output, 1, 0, size), "sync output"))
    goto out;

  for (size_t i = 0; i < size; ++i) {
    if (output_map[i] != (uint8_t)i) {
      fprintf(stderr, "output differs at byte %zu: got 0x%02x, expected 0x%02x\n",
              i, output_map[i], (uint8_t)i);
      goto out;
    }
  }
  printf("PASS: verified %zu bytes copied by NPU\n", size);
  result = 0;

out:
  free(pdi_data);
  free(insts);
  if (context)
    amdoss_npu_context_destroy(npu, context);
  amdoss_npu_buffer_destroy(command);
  amdoss_npu_buffer_destroy(output);
  amdoss_npu_buffer_destroy(unused);
  amdoss_npu_buffer_destroy(source);
  amdoss_npu_buffer_destroy(instruction);
  amdoss_npu_buffer_destroy(pdi);
  amdoss_npu_close(npu);
  return result;
}

