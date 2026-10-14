/* SPDX-License-Identifier: MIT */
/* The MLIR-AIE LLM bf16 matmul (programming_examples/ml/llm_inference/matmul,
 * 512x512x512, 64x64x32 microkernel, all 8 columns) with the AIE2P mm.cc
 * kernel and row-major A/B/C tile transforms. The PDI and instruction stream
 * are built in this tree: the 32 cores from tests/aie2p/llm_matmul_bf16, the
 * array configuration and runtime from the physical IR. A and B are random integers in
 * [-4, 4]. Each core sums one 64-wide K tile exactly in fp32 and stores the
 * running C tile as bf16 rounded toward negative infinity, so C must equal,
 * bit for bit, the same accumulation done on the host. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define M 512u
#define K 512u
#define N 512u
#define KTILE 64u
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

static float from_bf16(uint16_t value)
{
  uint32_t bits = (uint32_t)value << 16;
  float out;
  memcpy(&out, &bits, sizeof(out));
  return out;
}

/* bf16 rounding toward negative infinity, as the AIE2P kernel stores C. */
static uint16_t to_bf16_floor(float value)
{
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  uint16_t high = (uint16_t)(bits >> 16);
  if (value < 0.0f && (bits & 0xffffu))
    ++high;
  return high;
}

static int small_int(uint32_t *state)
{
  *state = *state * 1664525u + 1013904223u;
  return (int)((*state >> 16) % 9u) - 4;
}

int main(void)
{
  size_t pdi_size = 0, insts_size = 0;
  /* The image this build assembled and packed from the core listing. */
  uint8_t *pdi_data = amdoss_test_read_fixture(LLM_MATMUL_PDI, &pdi_size);
  uint8_t *insts = amdoss_test_read_fixture(LLM_MATMUL_INSTS, &insts_size);
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL, *instruction = NULL, *command = NULL;
  amdoss_npu_buffer *a_bo = NULL, *b_bo = NULL, *c_bo = NULL;
  uint32_t context = 0;
  uint64_t sequence = 0;
  int result = 1;

  if (!pdi_data || !insts) {
    fprintf(stderr, "SKIP: fixture files not found (set AMDOSS_TEST_FIXTURES_DIR)\n");
    free(pdi_data);
    free(insts);
    return 77;
  }

  int rc = amdoss_npu_open(&npu, NULL);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMDXDNA accelerator (%s)\n", strerror(-rc));
    result = 77;
    goto out;
  }
  if (check_rc(rc, "open"))
    goto out;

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
  uint32_t seed = 0x5eedu;
  for (unsigned i = 0; i < M * K; ++i)
    a[i] = to_bf16((float)small_int(&seed));
  for (unsigned i = 0; i < K * N; ++i)
    b[i] = to_bf16((float)small_int(&seed));
  memset(c, 0xcd, M * N * sizeof(uint16_t));

  if (check_rc(amdoss_npu_context_create(npu, COLUMNS, 0, &context), "context create"))
    goto out;
  struct amdoss_npu_cu cu = {.pdi = pdi, .function = 0};
  if (check_rc(amdoss_npu_context_configure(npu, context, &cu, 1), "configure CU"))
    goto out;

  uint64_t addresses[3] = {
    amdoss_npu_buffer_device_address(a_bo),
    amdoss_npu_buffer_device_address(b_bo),
    amdoss_npu_buffer_device_address(c_bo),
  };
  if (!addresses[0] || addresses[0] == UINT64_MAX ||
      !addresses[1] || addresses[1] == UINT64_MAX ||
      !addresses[2] || addresses[2] == UINT64_MAX) {
    fprintf(stderr, "buffers have no usable device address\n");
    goto out;
  }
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
  if (check_rc(amdoss_npu_wait(npu, context, sequence, 30000), "wait"))
    goto out;

  uint32_t state = 0;
  if (check_rc(amdoss_npu_command_state(command, &state), "command state"))
    goto out;
  if (state != 4) {
    fprintf(stderr, "command failed with ERT state %u\n", state);
    goto out;
  }
  if (check_rc(amdoss_npu_buffer_sync(c_bo, 1, 0, M * N * sizeof(uint16_t)), "sync output"))
    goto out;

  /* Products and K-tile sums are integers below 2^24, so the fp32 tile sum is
   * exact in any order and only the bf16 store rounds. */
  double max_error = 0.0;
  for (unsigned i = 0; i < M; ++i) {
    for (unsigned j = 0; j < N; ++j) {
      uint16_t expected = 0;
      float exact = 0.0f;
      for (unsigned k0 = 0; k0 < K; k0 += KTILE) {
        float tile = 0.0f;
        for (unsigned k = k0; k < k0 + KTILE; ++k)
          tile += from_bf16(a[i * K + k]) * from_bf16(b[k * N + j]);
        exact += tile;
        expected = to_bf16_floor(from_bf16(expected) + tile);
      }
      if (c[i * N + j] != expected) {
        fprintf(stderr, "C[%u,%u] = 0x%04x, expected 0x%04x\n",
                i, j, c[i * N + j], expected);
        goto out;
      }
      double error = fabs((double)from_bf16(expected) - (double)exact);
      if (error > max_error)
        max_error = error;
    }
  }
  printf("PASS: %ux%ux%u LLM bf16 matmul on %u NPU columns matched the "
         "bf16 accumulation model bit for bit (max error vs fp32 %.1f)\n",
         M, K, N, COLUMNS, max_error);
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

