/* SPDX-License-Identifier: MIT */
/* End-to-end NPU test using only artifacts in this repository: run the
 * in-repo-built MLIR-AIE npu2 bf16 RMSNorm design over 128 rows of 1024 features
 * and compare every output against a scalar reference. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"
#include "npu_design_shapes.h"

#include <errno.h>
#include <math.h>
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

/* Round a float to bfloat16 and return the bit pattern. */
static uint16_t to_bf16(float value)
{
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  uint32_t rounded = (bits + 0x8000u) & 0xffff0000u;
  return (uint16_t)(rounded >> 16);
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
  const unsigned rows = AMDOSS_TEST_NPU_RMSNORM_ROWS;
  const unsigned cols = AMDOSS_TEST_NPU_RMSNORM_COLS;
  const unsigned columns = AMDOSS_TEST_NPU_RMSNORM_COLUMNS;
  const size_t bytes = (size_t)rows * cols * sizeof(uint16_t);
  const size_t float_bytes = (size_t)rows * cols * sizeof(float);
  float *input = NULL;
  float *expected = NULL;
  uint16_t *packed = NULL;
  uint8_t *amdoss_test_npu_rmsnorm_pdi = NULL;
  uint8_t *amdoss_test_npu_rmsnorm_insts = NULL;
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL, *instruction = NULL, *command = NULL;
  amdoss_npu_buffer *x_bo = NULL, *y_bo = NULL;
  uint32_t context = 0;
  uint64_t sequence = 0;
  int result = 1;

  int rc = amdoss_npu_open(&npu, NULL);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMDXDNA accelerator (%s)\n", strerror(-rc));
    return 77;
  }
  if (check_rc(rc, "open"))
    return 1;
  size_t amdoss_test_npu_rmsnorm_pdi_len = 0;
  amdoss_test_npu_rmsnorm_pdi = amdoss_test_read_named_fixture("npu_rmsnorm_bf16.pdi", &amdoss_test_npu_rmsnorm_pdi_len);
  size_t amdoss_test_npu_rmsnorm_insts_len = 0;
  amdoss_test_npu_rmsnorm_insts = amdoss_test_read_named_fixture("npu_rmsnorm_bf16.insts.bin", &amdoss_test_npu_rmsnorm_insts_len);
  if (!amdoss_test_npu_rmsnorm_pdi || !amdoss_test_npu_rmsnorm_insts ||
      amdoss_test_npu_rmsnorm_insts_len % 4) {
    fprintf(stderr, "FAIL: generated NPU fixtures not found\n");
    goto out;
  }

  input = malloc(float_bytes);
  expected = malloc(float_bytes);
  packed = malloc(bytes);
  if (!input || !expected || !packed) {
    fprintf(stderr, "FAIL: out of memory allocating host buffers\n");
    goto out;
  }
  /* Inputs are multiples of 1/64 with magnitude at most 1, which bf16
   * represents exactly, so the comparison exercises the design's arithmetic
   * rather than the host's input rounding. */
  for (unsigned i = 0; i < rows; ++i) {
    for (unsigned j = 0; j < cols; ++j) {
      float value = (float)((int)((i * 37 + j * 101) % 129) - 64) / 64.0f;
      input[i * cols + j] = value;
    }
    double sum_sq = 0.0;
    for (unsigned j = 0; j < cols; ++j) {
      double value = input[i * cols + j];
      sum_sq += value * value;
    }
    double inv_rms = 1.0 / sqrt(sum_sq / cols + 1e-5);
    for (unsigned j = 0; j < cols; ++j)
      expected[i * cols + j] = (float)(input[i * cols + j] * inv_rms);
  }

  for (size_t i = 0; i < (size_t)rows * cols; ++i)
    packed[i] = to_bf16(input[i]);

  if (check_rc(amdoss_npu_buffer_create(npu, amdoss_test_npu_rmsnorm_pdi_len,
                                        AMDOSS_NPU_BUFFER_DEVICE, &pdi), "pdi buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, amdoss_test_npu_rmsnorm_insts_len,
                                        AMDOSS_NPU_BUFFER_DEVICE, &instruction), "instruction buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, bytes, AMDOSS_NPU_BUFFER_SHMEM, &x_bo), "input buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, bytes, AMDOSS_NPU_BUFFER_SHMEM, &y_bo), "output buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &command), "command buffer"))
    goto out;

  memcpy(amdoss_npu_buffer_map(pdi), amdoss_test_npu_rmsnorm_pdi,
         amdoss_test_npu_rmsnorm_pdi_len);
  uint32_t *words = amdoss_npu_buffer_map(instruction);
  memcpy(words, amdoss_test_npu_rmsnorm_insts, amdoss_test_npu_rmsnorm_insts_len);
  CHECK(amdoss_test_npu_rmsnorm_insts_len % 4 == 0);
  size_t word_count = amdoss_test_npu_rmsnorm_insts_len / 4;

  uint8_t *x_map = amdoss_npu_buffer_map(x_bo);
  uint8_t *y_map = amdoss_npu_buffer_map(y_bo);
  memcpy(x_map, packed, bytes);
  memset(y_map, 0xcd, bytes);

  if (check_rc(amdoss_npu_context_create(npu, columns, 0, &context), "context create"))
    goto out;
  struct amdoss_npu_cu cu = {.pdi = pdi, .function = 0};
  if (check_rc(amdoss_npu_context_configure(npu, context, &cu, 1), "configure CU"))
    goto out;

  uint64_t addresses[2] = {
    (uint64_t)(uintptr_t)x_map,
    (uint64_t)(uintptr_t)y_map,
  };
  if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                 words, &word_count, addresses, 2, UINT64_C(0x80000000)),
               "resolve DDR patches"))
    goto out;

  if (check_rc(amdoss_npu_buffer_sync(x_bo, 0, 0, bytes), "sync input") ||
      check_rc(amdoss_npu_buffer_sync(y_bo, 0, 0, bytes), "sync output") ||
      check_rc(amdoss_npu_buffer_sync(instruction, 0, 0,
                                      word_count * sizeof(uint32_t)),
               "sync instruction"))
    goto out;

  uint64_t instruction_address = amdoss_npu_buffer_device_address(instruction);
  uint32_t registers[5 + 4];
  registers[0] = 3;
  registers[1] = 0;
  registers[2] = (uint32_t)instruction_address;
  registers[3] = (uint32_t)(instruction_address >> 32);
  registers[4] = (uint32_t)word_count;
  for (int i = 0; i < 2; ++i) {
    registers[5 + i * 2] = (uint32_t)addresses[i];
    registers[6 + i * 2] = (uint32_t)(addresses[i] >> 32);
  }
  if (check_rc(amdoss_npu_command_build_npu(command, instruction, 0, registers, 9),
               "encode command"))
    goto out;

  uint32_t argument_bos[3] = {
    amdoss_npu_buffer_handle(instruction),
    amdoss_npu_buffer_handle(x_bo),
    amdoss_npu_buffer_handle(y_bo),
  };
  if (check_rc(amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(command),
                                 argument_bos, 3, &sequence), "submit"))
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
  if (check_rc(amdoss_npu_buffer_sync(y_bo, 1, 0, bytes), "sync output"))
    goto out;

  const uint16_t *output = (const uint16_t *)y_map;
  double max_abs = 0.0;
  for (size_t i = 0; i < (size_t)rows * cols; ++i) {
    float got = from_bf16(output[i]);
    double ref = expected[i];
    double error = fabs((double)got - ref);
    if (error > max_abs)
      max_abs = error;
    if (error > 0.02 * (1.0 + fabs(ref))) {
      fprintf(stderr, "output[%zu] = %.6f, expected %.6f\n", i, got, ref);
      goto out;
    }
  }
  printf("PASS: verified RMSNorm of %ux%u bf16 values on the NPU "
         "(max abs error %.6f)\n", rows, cols, max_abs);
  result = 0;

out:
  free(amdoss_test_npu_rmsnorm_pdi);
  free(amdoss_test_npu_rmsnorm_insts);
  if (context)
    amdoss_npu_context_destroy(npu, context);
  amdoss_npu_buffer_destroy(command);
  amdoss_npu_buffer_destroy(y_bo);
  amdoss_npu_buffer_destroy(x_bo);
  amdoss_npu_buffer_destroy(instruction);
  amdoss_npu_buffer_destroy(pdi);
  amdoss_npu_close(npu);
  free(packed);
  free(expected);
  free(input);
  return result;
}

