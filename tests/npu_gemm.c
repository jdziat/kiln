/* SPDX-License-Identifier: MIT */
/* End-to-end NPU test using only artifacts in this repository: load the
 * in-repo-built MLIR-AIE npu2_1col 64x64x64 int16 GEMM PDI, configure one CU, patch
 * the three DDR addresses, submit the matmul, and compare every output element
 * against a reference product. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"

#define AMDOSS_TEST_NPU_GEMM_M 64u
#define AMDOSS_TEST_NPU_GEMM_K 64u
#define AMDOSS_TEST_NPU_GEMM_N 64u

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
  const unsigned m = AMDOSS_TEST_NPU_GEMM_M;
  const unsigned k = AMDOSS_TEST_NPU_GEMM_K;
  const unsigned n = AMDOSS_TEST_NPU_GEMM_N;
  const size_t a_bytes = (size_t)m * k * sizeof(int16_t);
  const size_t b_bytes = (size_t)k * n * sizeof(int16_t);
  const size_t c_bytes = (size_t)m * n * sizeof(int32_t);
  int16_t *a = NULL, *b = NULL;
  int32_t *c = NULL, *expected = NULL;
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL, *instruction = NULL, *command = NULL;
  amdoss_npu_buffer *a_bo = NULL, *b_bo = NULL, *c_bo = NULL;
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
  pdi_data = amdoss_test_read_named_fixture("npu_gemm.pdi", &pdi_size);
  insts = amdoss_test_read_named_fixture("npu_gemm.insts.bin", &insts_size);
  if (!pdi_data || !insts || insts_size % 4) {
    fprintf(stderr, "SKIP: generated NPU fixtures not found or malformed\n");
    free(pdi_data);
    free(insts);
    amdoss_npu_close(npu);
    return 77;
  }

  a = malloc(a_bytes);
  b = malloc(b_bytes);
  expected = malloc(c_bytes);
  CHECK(a && b && expected);
  for (unsigned i = 0; i < m; ++i)
    for (unsigned j = 0; j < k; ++j)
      a[i * k + j] = (int16_t)((i * k + j) % 7 + 1);
  for (unsigned i = 0; i < k; ++i)
    for (unsigned j = 0; j < n; ++j)
      b[i * n + j] = (int16_t)((i * n + j) % 5 + 1);
  for (unsigned i = 0; i < m; ++i) {
    for (unsigned j = 0; j < n; ++j) {
      int32_t sum = 0;
      for (unsigned p = 0; p < k; ++p)
        sum += (int32_t)a[i * k + p] * b[p * n + j];
      expected[i * n + j] = sum;
    }
  }

  if (check_rc(amdoss_npu_buffer_create(npu, pdi_size,
                                        AMDOSS_NPU_BUFFER_DEVICE, &pdi), "pdi buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, insts_size,
                                        AMDOSS_NPU_BUFFER_DEVICE, &instruction), "instruction buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, a_bytes, AMDOSS_NPU_BUFFER_SHMEM, &a_bo), "A buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, b_bytes, AMDOSS_NPU_BUFFER_SHMEM, &b_bo), "B buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, c_bytes, AMDOSS_NPU_BUFFER_SHMEM, &c_bo), "C buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &command), "command buffer"))
    goto out;

  memcpy(amdoss_npu_buffer_map(pdi), pdi_data,
         pdi_size);
  uint32_t *words = amdoss_npu_buffer_map(instruction);
  memcpy(words, insts, insts_size);
  size_t word_count = insts_size / 4;

  uint8_t *a_map = amdoss_npu_buffer_map(a_bo);
  uint8_t *b_map = amdoss_npu_buffer_map(b_bo);
  c = amdoss_npu_buffer_map(c_bo);
  memcpy(a_map, a, a_bytes);
  memcpy(b_map, b, b_bytes);
  memset(c, 0xcd, c_bytes);

  if (check_rc(amdoss_npu_context_create(npu, 1, 0, &context), "context create"))
    goto out;
  struct amdoss_npu_cu cu = {.pdi = pdi, .function = 0};
  if (check_rc(amdoss_npu_context_configure(npu, context, &cu, 1), "configure CU"))
    goto out;

  /* The DDR patch targets are buffer indices 0, 1, and 2; each SHMEM buffer is
   * addressed by its CPU mapping through shared virtual addressing. */
  uint64_t addresses[3] = {
    (uint64_t)(uintptr_t)a_map,
    (uint64_t)(uintptr_t)b_map,
    (uint64_t)(uintptr_t)c,
  };
  if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                 words, &word_count, addresses, 3, UINT64_C(0x80000000)),
               "resolve DDR patches"))
    goto out;

  if (check_rc(amdoss_npu_buffer_sync(a_bo, 0, 0, a_bytes), "sync A") ||
      check_rc(amdoss_npu_buffer_sync(b_bo, 0, 0, b_bytes), "sync B") ||
      check_rc(amdoss_npu_buffer_sync(c_bo, 0, 0, c_bytes), "sync C") ||
      check_rc(amdoss_npu_buffer_sync(instruction, 0, 0,
                                      word_count * sizeof(uint32_t)),
               "sync instruction"))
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
    amdoss_npu_buffer_handle(a_bo),
    amdoss_npu_buffer_handle(b_bo),
    amdoss_npu_buffer_handle(c_bo),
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
  if (check_rc(amdoss_npu_buffer_sync(c_bo, 1, 0, c_bytes), "sync output"))
    goto out;

  for (unsigned i = 0; i < m * n; ++i) {
    if (c[i] != expected[i]) {
      fprintf(stderr, "output[%u] = %d, expected %d\n", i, c[i], expected[i]);
      goto out;
    }
  }
  printf("PASS: verified %ux%ux%u int16 GEMM on the NPU\n", m, k, n);
  result = 0;

out:
  free(pdi_data);
  free(insts);
  if (context)
    amdoss_npu_context_destroy(npu, context);
  amdoss_npu_buffer_destroy(command);
  amdoss_npu_buffer_destroy(c_bo);
  amdoss_npu_buffer_destroy(b_bo);
  amdoss_npu_buffer_destroy(a_bo);
  amdoss_npu_buffer_destroy(instruction);
  amdoss_npu_buffer_destroy(pdi);
  amdoss_npu_close(npu);
  free(expected);
  free(b);
  free(a);
  return result;
}

