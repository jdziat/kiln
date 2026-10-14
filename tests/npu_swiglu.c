/* SPDX-License-Identifier: MIT */
/* End-to-end NPU test for the MLIR-AIE npu2 8-column bf16 SwiGLU activation.
 * The design consumes an 8192-element bf16 input, an interleaved pair of
 * 8192-element bf16 weight vectors, and produces an 8192-element bf16 output
 * via the lut-based tanh approximation. Every output is checked against a
 * float reference within a per-element bf16 tolerance. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define SIZE 8192u
#define COLUMNS 8u
#define LINE 1024u

/* Each core reads 2*LINE weights: LINE gate weights for its slice, then LINE
 * up weights, so the weight buffer is per-slice interleaved. */
static size_t gate_index(unsigned i)
{
  return (size_t)(i / LINE) * 2 * LINE + i % LINE;
}

static size_t up_index(unsigned i)
{
  return gate_index(i) + LINE;
}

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
  uint8_t *pdi_data = amdoss_test_read_named_fixture("npu_swiglu.pdi", &pdi_size);
  uint8_t *insts = amdoss_test_read_named_fixture("npu_swiglu.insts.bin", &insts_size);
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL, *instruction = NULL, *command = NULL;
  amdoss_npu_buffer *in_bo = NULL, *wt_bo = NULL, *out_bo = NULL;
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
      check_rc(amdoss_npu_buffer_create(npu, SIZE * sizeof(uint16_t), AMDOSS_NPU_BUFFER_SHMEM, &in_bo), "input buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, 2 * SIZE * sizeof(uint16_t), AMDOSS_NPU_BUFFER_SHMEM, &wt_bo), "weight buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, SIZE * sizeof(uint16_t), AMDOSS_NPU_BUFFER_SHMEM, &out_bo), "output buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &command), "command buffer"))
    goto out;

  memcpy(amdoss_npu_buffer_map(pdi), pdi_data, pdi_size);
  uint32_t *words = amdoss_npu_buffer_map(instruction);
  memcpy(words, insts, insts_size);
  size_t word_count = insts_size / 4;

  uint16_t *in = amdoss_npu_buffer_map(in_bo);
  uint16_t *wt = amdoss_npu_buffer_map(wt_bo);
  uint16_t *out = amdoss_npu_buffer_map(out_bo);
  for (unsigned i = 0; i < SIZE; ++i) {
    float x = (float)((int)(i % 41) - 20) * 0.125f;
    float gate = (float)((int)(i % 17) - 8) * 0.0625f;
    float up = (float)((int)(i % 23) - 11) * 0.03125f;
    in[i] = to_bf16(x);
    wt[gate_index(i)] = to_bf16(gate);
    wt[up_index(i)] = to_bf16(up);
  }
  memset(out, 0, SIZE * sizeof(uint16_t));

  if (check_rc(amdoss_npu_context_create(npu, COLUMNS, 0, &context), "context create"))
    goto out;
  struct amdoss_npu_cu cu = {.pdi = pdi, .function = 0};
  if (check_rc(amdoss_npu_context_configure(npu, context, &cu, 1), "configure CU"))
    goto out;

  uint64_t addresses[3] = {
    (uint64_t)(uintptr_t)in,
    (uint64_t)(uintptr_t)wt,
    (uint64_t)(uintptr_t)out,
  };
  if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                 words, &word_count, addresses, 3, UINT64_C(0x80000000)),
               "resolve DDR patches"))
    goto out;

  if (check_rc(amdoss_npu_buffer_sync(in_bo, 0, 0, SIZE * sizeof(uint16_t)), "sync input") ||
      check_rc(amdoss_npu_buffer_sync(wt_bo, 0, 0, 2 * SIZE * sizeof(uint16_t)), "sync weights") ||
      check_rc(amdoss_npu_buffer_sync(out_bo, 0, 0, SIZE * sizeof(uint16_t)), "sync output") ||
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
    amdoss_npu_buffer_handle(in_bo),
    amdoss_npu_buffer_handle(wt_bo),
    amdoss_npu_buffer_handle(out_bo),
  };
  if (check_rc(amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(command),
                                 argument_bos, 4, &sequence), "submit"))
    goto out;
  if (check_rc(amdoss_npu_wait(npu, context, sequence, 30000), "wait"))
    goto out;
  printf("Submitted sequence %llu\n", (unsigned long long)sequence);

  uint32_t state = 0;
  if (check_rc(amdoss_npu_command_state(command, &state), "command state"))
    goto out;
  if (state != 4) {
    fprintf(stderr, "command failed with ERT state %u\n", state);
    goto out;
  }
  if (check_rc(amdoss_npu_buffer_sync(out_bo, 1, 0, SIZE * sizeof(uint16_t)), "sync output"))
    goto out;

  double max_err = 0.0;
  for (unsigned i = 0; i < SIZE; ++i) {
    double x = from_bf16(in[i]);
    double gate = from_bf16(wt[gate_index(i)]);
    double up = from_bf16(wt[up_index(i)]);
    double gate_x = x * gate;
    double up_x = x * up;
    double sigmoid = 1.0 / (1.0 + exp(-up_x));
    double expected = gate_x * up_x * sigmoid;
    double got = from_bf16(out[i]);
    double err = fabs(got - expected);
    if (err > max_err)
      max_err = err;
    if (err > 0.05) {
      fprintf(stderr, "output[%u] = %.6g, expected %.6g (err %.4g)\n",
              i, got, expected, err);
      goto out;
    }
  }
  printf("PASS: verified %u-element bf16 SwiGLU on %u NPU columns (max abs error %.4g)\n",
         SIZE, COLUMNS, max_err);
  result = 0;

out:
  if (context)
    amdoss_npu_context_destroy(npu, context);
  amdoss_npu_buffer_destroy(command);
  amdoss_npu_buffer_destroy(out_bo);
  amdoss_npu_buffer_destroy(wt_bo);
  amdoss_npu_buffer_destroy(in_bo);
  amdoss_npu_buffer_destroy(instruction);
  amdoss_npu_buffer_destroy(pdi);
  amdoss_npu_close(npu);
  free(insts);
  free(pdi_data);
  return result;
}
