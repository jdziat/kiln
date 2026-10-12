/* SPDX-License-Identifier: MIT */
/* Run the MLIR-AIE npu2 8-column whole-array int8 GEMM at 4096x4096x4096
 * (int32 output, 64x64x64 core tiles) through the driver. A 4096^3 scalar
 * reference is too slow for a test, so every output is checked with
 * Freivalds' method: for a random 64-bit vector r, C*r must equal A*(B*r)
 * modulo 2^64. Any wrong entry escapes one round with probability about
 * 2^-64, and the test also checks a sample of entries exactly. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DIM 4096u
#define COLUMNS 8u
#define ROUNDS 3u
#define SAMPLE_ENTRIES 4096u

static int check_rc(int rc, const char *what)
{
  if (!rc)
    return 0;
  fprintf(stderr, "%s: %s\n", what, strerror(-rc));
  return 1;
}

static uint64_t next_random(uint64_t *state)
{
  /* splitmix64 */
  uint64_t z = (*state += UINT64_C(0x9e3779b97f4a7c15));
  z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
  z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
  return z ^ (z >> 31);
}

static int8_t a_value(unsigned i, unsigned j)
{
  return (int8_t)((int)((i * 31u + j * 17u + (i >> 5) * 7u) % 23u) - 11);
}

static int8_t b_value(unsigned i, unsigned j)
{
  return (int8_t)((int)((i * 13u + j * 29u + (j >> 4) * 5u) % 19u) - 9);
}

static double seconds_since(const struct timespec *start)
{
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (double)(now.tv_sec - start->tv_sec) +
         (double)(now.tv_nsec - start->tv_nsec) / 1e9;
}

/* Returns 0 when C*r == A*(B*r) mod 2^64 for every row. */
static int freivalds_round(const int8_t *a, const int8_t *b, const int32_t *c,
                           uint64_t *seed, uint64_t *r, uint64_t *br)
{
  for (unsigned j = 0; j < DIM; ++j)
    r[j] = next_random(seed);
  for (unsigned p = 0; p < DIM; ++p) {
    uint64_t sum = 0;
    const int8_t *row = b + (size_t)p * DIM;
    for (unsigned j = 0; j < DIM; ++j)
      sum += (uint64_t)(int64_t)row[j] * r[j];
    br[p] = sum;
  }
  for (unsigned i = 0; i < DIM; ++i) {
    uint64_t left = 0, right = 0;
    const int32_t *c_row = c + (size_t)i * DIM;
    const int8_t *a_row = a + (size_t)i * DIM;
    for (unsigned j = 0; j < DIM; ++j)
      left += (uint64_t)(int64_t)c_row[j] * r[j];
    for (unsigned p = 0; p < DIM; ++p)
      right += (uint64_t)(int64_t)a_row[p] * br[p];
    if (left != right) {
      fprintf(stderr, "Freivalds mismatch in output row %u\n", i);
      return 1;
    }
  }
  return 0;
}

int main(void)
{
  size_t pdi_size = 0, insts_size = 0;
  uint8_t *pdi_data = amdoss_test_read_named_fixture("npu_gemm_4096_i8.pdi", &pdi_size);
  uint8_t *insts = amdoss_test_read_named_fixture("npu_gemm_4096_i8.insts.bin", &insts_size);
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL, *instruction = NULL, *command = NULL;
  amdoss_npu_buffer *a_bo = NULL, *b_bo = NULL, *c_bo = NULL;
  uint64_t *r = NULL, *br = NULL;
  uint32_t context = 0;
  uint64_t sequence = 0;
  int result = 1;
  const size_t ab_bytes = (size_t)DIM * DIM;
  const size_t c_bytes = (size_t)DIM * DIM * sizeof(int32_t);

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
  if (check_rc(rc, "open"))
    goto out;

  if (check_rc(amdoss_npu_buffer_create(npu, pdi_size, AMDOSS_NPU_BUFFER_DEVICE, &pdi), "pdi buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, insts_size, AMDOSS_NPU_BUFFER_DEVICE, &instruction), "instruction buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, ab_bytes, AMDOSS_NPU_BUFFER_SHMEM, &a_bo), "A buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, ab_bytes, AMDOSS_NPU_BUFFER_SHMEM, &b_bo), "B buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, c_bytes, AMDOSS_NPU_BUFFER_SHMEM, &c_bo), "C buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &command), "command buffer"))
    goto out;

  memcpy(amdoss_npu_buffer_map(pdi), pdi_data, pdi_size);
  uint32_t *words = amdoss_npu_buffer_map(instruction);
  memcpy(words, insts, insts_size);
  size_t word_count = insts_size / 4;

  int8_t *a = amdoss_npu_buffer_map(a_bo);
  int8_t *b = amdoss_npu_buffer_map(b_bo);
  int32_t *c = amdoss_npu_buffer_map(c_bo);
  for (unsigned i = 0; i < DIM; ++i)
    for (unsigned j = 0; j < DIM; ++j) {
      a[(size_t)i * DIM + j] = a_value(i, j);
      b[(size_t)i * DIM + j] = b_value(i, j);
    }
  memset(c, 0xcd, c_bytes);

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

  if (check_rc(amdoss_npu_buffer_sync(a_bo, 0, 0, ab_bytes), "sync A") ||
      check_rc(amdoss_npu_buffer_sync(b_bo, 0, 0, ab_bytes), "sync B") ||
      check_rc(amdoss_npu_buffer_sync(c_bo, 0, 0, c_bytes), "sync C") ||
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
  struct timespec start;
  clock_gettime(CLOCK_MONOTONIC, &start);
  if (check_rc(amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(command),
                                 argument_bos, 4, &sequence), "submit"))
    goto out;
  if (check_rc(amdoss_npu_wait(npu, context, sequence, 120000), "wait"))
    goto out;
  double elapsed = seconds_since(&start);
  printf("Submitted sequence %llu\n", (unsigned long long)sequence);

  uint32_t state = 0;
  if (check_rc(amdoss_npu_command_state(command, &state), "command state"))
    goto out;
  if (state != 4) {
    fprintf(stderr, "command failed with ERT state %u\n", state);
    goto out;
  }
  if (check_rc(amdoss_npu_buffer_sync(c_bo, 1, 0, c_bytes), "sync output"))
    goto out;

  uint64_t seed = UINT64_C(0x5eed4096);
  for (unsigned sample = 0; sample < SAMPLE_ENTRIES; ++sample) {
    unsigned i = (unsigned)(next_random(&seed) % DIM);
    unsigned j = (unsigned)(next_random(&seed) % DIM);
    if (sample < 4) {
      i = sample ? DIM - 1 : 0;
      j = (sample & 1) ? DIM - 1 : 0;
    }
    int32_t expected = 0;
    const int8_t *a_row = a + (size_t)i * DIM;
    for (unsigned p = 0; p < DIM; ++p)
      expected += (int32_t)a_row[p] * b[(size_t)p * DIM + j];
    int32_t got = c[(size_t)i * DIM + j];
    if (got != expected) {
      fprintf(stderr, "output[%u,%u] = %d, expected %d\n", i, j, got, expected);
      goto out;
    }
  }

  r = malloc(DIM * sizeof(*r));
  br = malloc(DIM * sizeof(*br));
  if (!r || !br) {
    fprintf(stderr, "out of memory\n");
    goto out;
  }
  for (unsigned round = 0; round < ROUNDS; ++round)
    if (freivalds_round(a, b, c, &seed, r, br))
      goto out;

  double ops = 2.0 * (double)DIM * DIM * DIM;
  printf("NPU time %.3f s (%.1f int8 GOPS including submit and fence wait)\n",
         elapsed, ops / elapsed / 1e9);
  printf("PASS: verified %ux%ux%u int8 GEMM on %u NPU columns "
         "(%u exact samples, %u Freivalds rounds)\n",
         DIM, DIM, DIM, COLUMNS, SAMPLE_ENTRIES, ROUNDS);
  result = 0;

out:
  free(br);
  free(r);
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
