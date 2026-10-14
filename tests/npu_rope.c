/* SPDX-License-Identifier: MIT */
/* End-to-end NPU test using only artifacts in this repository: run the
 * MLIR-AIE npu2 bf16 RoPE design over 128 rows of 1024 features (8 columns)
 * and compare every output against a scalar reference that mirrors the AIE
 * bf16 vector unit's truncating products and accumulation. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROWS 128u
#define COLS 1024u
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

/* The AIE bf16 vector unit truncates toward zero, so keep the high 16 bits of
 * the float rather than using round-to-nearest-even. */
static float trunc_bf16(float value)
{
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  bits &= 0xffff0000u;
  float truncated;
  memcpy(&truncated, &bits, sizeof(truncated));
  return truncated;
}

static float from_bf16(uint16_t bits)
{
  uint32_t wide = (uint32_t)bits << 16;
  float value;
  memcpy(&value, &wide, sizeof(value));
  return value;
}

/* Pack a float into bf16 by truncating the low 16 mantissa bits, matching the
 * AIE vector unit, then return the raw 16-bit pattern. */
static uint16_t to_bf16_bits(float value)
{
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  return (uint16_t)((bits & 0xffff0000u) >> 16);
}

int main(void)
{
  const unsigned cols = COLS;
  const unsigned half = cols / 2;
  const size_t bytes = (size_t)ROWS * cols * sizeof(uint16_t);
  const size_t float_bytes = (size_t)ROWS * cols * sizeof(float);
  float *expected = malloc(float_bytes);
  uint16_t *packed_in = malloc(bytes);
  uint16_t *packed_lut = malloc(bytes);
  size_t pdi_size = 0, insts_size = 0;
  uint8_t *pdi_data = amdoss_test_read_named_fixture("npu_rope_bf16.pdi", &pdi_size);
  uint8_t *insts = amdoss_test_read_named_fixture("npu_rope_bf16.insts.bin", &insts_size);
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL, *instruction = NULL, *command = NULL;
  amdoss_npu_buffer *x_bo = NULL, *lut_bo = NULL, *y_bo = NULL;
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
    free(packed_in);
    free(packed_lut);
    free(expected);
    amdoss_npu_close(npu);
    return 1;
  }

  CHECK(expected && packed_in && packed_lut);
  /* Values are multiples of 1/64, which bf16 represents exactly. */
  for (unsigned i = 0; i < ROWS; ++i) {
    for (unsigned j = 0; j < cols; ++j) {
      float x = (float)((int)((i * 37 + j * 101) % 129) - 64) / 64.0f;
      packed_in[i * cols + j] = to_bf16_bits(x);
    }
  }

  for (unsigned i = 0; i < ROWS; ++i) {
    for (unsigned j = 0; j < cols; ++j) {
      unsigned p = j / 2;
      double exponent = (double)(2 * p) / (double)cols;
      double angle = (double)i * pow(10000.0, -exponent);
      float value = (j % 2 == 0) ? (float)cos(angle) : (float)sin(angle);
      packed_lut[i * cols + j] = to_bf16_bits(value);
    }
  }

  for (unsigned i = 0; i < ROWS; ++i) {
    for (unsigned j = 0; j < half; ++j) {
      float xe = from_bf16(packed_in[i * cols + 2 * j]);
      float xo = from_bf16(packed_in[i * cols + 2 * j + 1]);
      float co = from_bf16(packed_lut[i * cols + 2 * j]);
      float si = from_bf16(packed_lut[i * cols + 2 * j + 1]);
      float even_cos = trunc_bf16(xe * co);
      float odd_sin = trunc_bf16(xo * si);
      float even_sin = trunc_bf16(xe * si);
      float odd_cos = trunc_bf16(xo * co);
      expected[i * cols + 2 * j] = trunc_bf16(even_cos - odd_sin);
      expected[i * cols + 2 * j + 1] = trunc_bf16(even_sin + odd_cos);
    }
  }

  if (check_rc(amdoss_npu_buffer_create(npu, pdi_size, AMDOSS_NPU_BUFFER_DEVICE, &pdi), "pdi buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, insts_size, AMDOSS_NPU_BUFFER_DEVICE, &instruction), "instruction buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, bytes, AMDOSS_NPU_BUFFER_SHMEM, &x_bo), "input buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, bytes, AMDOSS_NPU_BUFFER_SHMEM, &lut_bo), "lut buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, bytes, AMDOSS_NPU_BUFFER_SHMEM, &y_bo), "output buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &command), "command buffer"))
    goto out;

  memcpy(amdoss_npu_buffer_map(pdi), pdi_data, pdi_size);
  uint32_t *words = amdoss_npu_buffer_map(instruction);
  memcpy(words, insts, insts_size);
  CHECK(insts_size % 4 == 0);
  size_t word_count = insts_size / 4;

  uint8_t *x_map = amdoss_npu_buffer_map(x_bo);
  uint8_t *lut_map = amdoss_npu_buffer_map(lut_bo);
  uint8_t *y_map = amdoss_npu_buffer_map(y_bo);
  memcpy(x_map, packed_in, bytes);
  memcpy(lut_map, packed_lut, bytes);
  memset(y_map, 0xcd, bytes);

  if (check_rc(amdoss_npu_context_create(npu, COLUMNS, 0, &context), "context create"))
    goto out;
  struct amdoss_npu_cu cu = {.pdi = pdi, .function = 0};
  if (check_rc(amdoss_npu_context_configure(npu, context, &cu, 1), "configure CU"))
    goto out;

  uint64_t addresses[3] = {
    (uint64_t)(uintptr_t)x_map,
    (uint64_t)(uintptr_t)lut_map,
    (uint64_t)(uintptr_t)y_map,
  };
  if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                 words, &word_count, addresses, 3, UINT64_C(0x80000000)),
               "resolve DDR patches"))
    goto out;

  if (check_rc(amdoss_npu_buffer_sync(x_bo, 0, 0, bytes), "sync input") ||
      check_rc(amdoss_npu_buffer_sync(lut_bo, 0, 0, bytes), "sync lut") ||
      check_rc(amdoss_npu_buffer_sync(y_bo, 0, 0, bytes), "sync output") ||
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
    amdoss_npu_buffer_handle(x_bo),
    amdoss_npu_buffer_handle(lut_bo),
    amdoss_npu_buffer_handle(y_bo),
  };
  if (check_rc(amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(command),
                                 argument_bos, 4, &sequence), "submit"))
    goto out;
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
  for (size_t i = 0; i < (size_t)ROWS * cols; ++i) {
    float got = from_bf16(output[i]);
    double error = fabs((double)got - (double)expected[i]);
    if (error > max_abs)
      max_abs = error;
    if (error > 0.25) {
      fprintf(stderr, "output[%zu] = %.6f, expected %.6f\n", i, got, expected[i]);
      goto out;
    }
  }
  printf("PASS: verified RoPE of %ux%u bf16 values on the NPU "
         "(max abs error %.6f)\n", ROWS, COLS, max_abs);
  result = 0;

out:
  if (context)
    amdoss_npu_context_destroy(npu, context);
  amdoss_npu_buffer_destroy(command);
  amdoss_npu_buffer_destroy(y_bo);
  amdoss_npu_buffer_destroy(lut_bo);
  amdoss_npu_buffer_destroy(x_bo);
  amdoss_npu_buffer_destroy(instruction);
  amdoss_npu_buffer_destroy(pdi);
  amdoss_npu_close(npu);
  free(packed_lut);
  free(packed_in);
  free(expected);
  free(insts);
  free(pdi_data);
  return result;
}
