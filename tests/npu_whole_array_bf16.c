/* SPDX-License-Identifier: MIT */
/* End-to-end NPU test using only artifacts in this repository: run the
 * fixture-paged MLIR-AIE npu2 8-column bf16 256x256x256 whole-array GEMM and
 * compare every output against a float reference within bf16 tolerance. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define M 256u
#define K 256u
#define N 256u
#define COLUMNS 8u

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

static uint16_t to_bf16(float value)
{
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  return (uint16_t)(((bits + 0x8000u) & 0xffff0000u) >> 16);
}

static float from_bf16(uint16_t bits)
{
  uint32_t wide = (uint32_t)bits << 16;
  float value;
  memcpy(&value, &wide, sizeof(value));
  return value;
}

int main(void)
{
  size_t pdi_size = 0, insts_size = 0;
  uint8_t *pdi_data = amdoss_test_read_named_fixture("npu_whole_array_bf16.pdi", &pdi_size);
  uint8_t *insts = amdoss_test_read_named_fixture("npu_whole_array_bf16.insts.bin", &insts_size);
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL, *instruction = NULL, *command = NULL;
  amdoss_npu_buffer *a_bo = NULL, *b_bo = NULL, *c_bo = NULL;
  uint32_t context = 0;
  uint64_t sequence = 0;
  int result = 1;

  int rc = amdoss_npu_open(&npu, NULL);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMDXDNA accelerator (%s)\n", strerror(-rc));
    result = 77;
    goto out;
  }
  if (check_rc(rc, "open"))
    goto out;

  if (!pdi_data || !insts || !pdi_size || !insts_size || insts_size % 4) {
    fprintf(stderr, "FAIL: fixture files not found (set AMDOSS_TEST_FIXTURES_DIR)\n");
    free(pdi_data);
    free(insts);
    amdoss_npu_close(npu);
    return 1;
  }

  if (check_rc(amdoss_npu_buffer_create(npu, pdi_size, AMDOSS_NPU_BUFFER_DEVICE, &pdi), "pdi buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, insts_size, AMDOSS_NPU_BUFFER_DEVICE, &instruction), "instruction buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, M * K * sizeof(uint16_t), AMDOSS_NPU_BUFFER_SHMEM, &a_bo), "A buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, K * N * sizeof(uint16_t), AMDOSS_NPU_BUFFER_SHMEM, &b_bo), "B buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, M * N * sizeof(uint16_t), AMDOSS_NPU_BUFFER_SHMEM, &c_bo), "C buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &command), "command buffer"))
    goto out;

  memcpy(amdoss_npu_buffer_map(pdi), pdi_data, pdi_size);
  uint32_t *words = amdoss_npu_buffer_map(instruction);
  memcpy(words, insts, insts_size);
  CHECK(insts_size % 4 == 0);
  size_t word_count = insts_size / 4;

  uint16_t *a = amdoss_npu_buffer_map(a_bo);
  uint16_t *b = amdoss_npu_buffer_map(b_bo);
  uint16_t *c = amdoss_npu_buffer_map(c_bo);
  /* Small integers are exact in bf16. */
  for (unsigned i = 0; i < M; ++i)
    for (unsigned j = 0; j < K; ++j)
      a[i * K + j] = to_bf16((float)((int)((i * 31 + j * 17) % 9) - 4));
  for (unsigned i = 0; i < K; ++i)
    for (unsigned j = 0; j < N; ++j)
      b[i * N + j] = to_bf16((float)((int)((i * 13 + j * 29) % 9) - 4));
  memset(c, 0xcd, M * N * sizeof(uint16_t));

  if (check_rc(amdoss_npu_context_create(npu, COLUMNS, 0, &context), "context create"))
    goto out;
  struct amdoss_npu_cu cu = {.pdi = pdi, .function = 0};
  if (check_rc(amdoss_npu_context_configure(npu, context, &cu, 1), "configure CU"))
    goto out;

  uint64_t addresses[3] = {
    (uint64_t)(uintptr_t)a,
    (uint64_t)(uintptr_t)b,
    (uint64_t)(uintptr_t)c,
  };
  if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                 words, &word_count, addresses, 3, UINT64_C(0x80000000)),
               "resolve DDR patches"))
    goto out;

  if (check_rc(amdoss_npu_buffer_sync(a_bo, 0, 0, M * K * sizeof(uint16_t)), "sync A") ||
      check_rc(amdoss_npu_buffer_sync(b_bo, 0, 0, K * N * sizeof(uint16_t)), "sync B") ||
      check_rc(amdoss_npu_buffer_sync(c_bo, 0, 0, M * N * sizeof(uint16_t)), "sync C") ||
      check_rc(amdoss_npu_buffer_sync(instruction, 0, 0, word_count * sizeof(uint32_t)),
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
  if (check_rc(amdoss_npu_buffer_sync(c_bo, 1, 0, M * N * sizeof(uint16_t)), "sync output"))
    goto out;

  double max_rel = 0.0;
  for (unsigned i = 0; i < M; ++i) {
    for (unsigned j = 0; j < N; ++j) {
      double expected = 0.0;
      for (unsigned p = 0; p < K; ++p)
        expected += (double)from_bf16(a[i * K + p]) * (double)from_bf16(b[p * N + j]);
      double got = from_bf16(c[i * N + j]);
      double rel = fabs(got - expected) / (1.0 + fabs(expected));
      if (rel > max_rel)
        max_rel = rel;
      if (rel > 0.02) {
        fprintf(stderr, "output[%u,%u] = %.6g, expected %.6g (rel %.4g)\n",
                i, j, got, expected, rel);
        goto out;
      }
    }
  }
  printf("PASS: verified %ux%ux%u bf16 GEMM on %u NPU columns "
         "(max relative error %.4g)\n", M, K, N, COLUMNS, max_rel);
  result = 0;

out:
  if (context)
    amdoss_npu_context_destroy(npu, context);
  amdoss_npu_buffer_destroy(command);
  amdoss_npu_buffer_destroy(c_bo);
  amdoss_npu_buffer_destroy(b_bo);
  amdoss_npu_buffer_destroy(a_bo);
  amdoss_npu_buffer_destroy(instruction);
  amdoss_npu_buffer_destroy(pdi);
  amdoss_npu_close(npu);
  free(insts);
  free(pdi_data);
  return result;
}

