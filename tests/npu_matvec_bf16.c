/* SPDX-License-Identifier: MIT */
/* Hardware test for an in-repo bf16 matrix-vector kernel: y = W * x with W
 * 256x64 and x 64 long, all bf16, accumulated in fp32 on the core.
 *
 * tests/aie2p/matvec_bf16.s was written from scratch and built with only the
 * in-repo toolchain (amdoss_add_npu_kernel embeds the PDI and instruction
 * stream in KERNEL_HEADER). The host packs W the way the core reads it: in
 * chunks of 32 rows, column by column, so one 64-byte vector load holds one
 * column of a chunk. The CPU reference accumulates the same bf16 products in
 * fp32 (exact here: the inputs are small multiples of 1/8, so every product
 * and partial sum is exact) and rounds once to bf16. */
#include "amdoss/npu.h"
#include KERNEL_HEADER

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ROWS 256u
#define COLS 64u
#define CHUNK 32u
#define NPU_TIMEOUT_MS 30000u
#define JOIN2(a, b) a##b
#define JOIN(a, b) JOIN2(a, b)
#define IMAGE(suffix) JOIN(KERNEL_SYMBOL, suffix)

static float bf16_to_float(uint16_t h)
{
  uint32_t bits = (uint32_t)h << 16;
  float f;
  memcpy(&f, &bits, sizeof f);
  return f;
}

/* Round to nearest even; every value here stays finite. */
static uint16_t float_to_bf16(float f)
{
  uint32_t bits;
  memcpy(&bits, &f, sizeof bits);
  return (uint16_t)((bits + 0x7fffu + ((bits >> 16) & 1u)) >> 16);
}

static int check_rc(int rc, const char *what)
{
  if (!rc)
    return 0;
  fprintf(stderr, "%s: %s\n", what, strerror(-rc));
  return 1;
}

int main(void)
{
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL, *instruction = NULL, *command = NULL;
  amdoss_npu_buffer *x_bo = NULL, *w_bo = NULL, *y_bo = NULL;
  uint32_t context = 0, state = 0;
  uint64_t sequence = 0;
  int result = 1;
  static uint16_t w[ROWS][COLS];
  uint16_t x[COLS], reference[ROWS];

  int rc = amdoss_npu_open(&npu, NULL);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMDXDNA accelerator (%s)\n", strerror(-rc));
    return 77;
  }
  if (check_rc(rc, "open"))
    return 1;

  /* Values in [-2, 2] in steps of 1/8: products are multiples of 1/64 below
   * 4, and 64 of them sum exactly in fp32. */
  for (unsigned k = 0; k < COLS; ++k)
    x[k] = float_to_bf16((float)((int)((k * 29u + 3u) % 33u) - 16) / 8.0f);
  for (unsigned r = 0; r < ROWS; ++r)
    for (unsigned k = 0; k < COLS; ++k)
      w[r][k] = float_to_bf16((float)((int)((r * 13u + k * 7u + r * k) % 33u) - 16) / 8.0f);
  for (unsigned r = 0; r < ROWS; ++r) {
    float sum = 0.0f;
    for (unsigned k = 0; k < COLS; ++k)
      sum += bf16_to_float(w[r][k]) * bf16_to_float(x[k]);
    reference[r] = float_to_bf16(sum);
  }

  if (check_rc(amdoss_npu_buffer_create(npu, IMAGE(_PDI_SIZE),
                                        AMDOSS_NPU_BUFFER_DEVICE, &pdi), "pdi") ||
      check_rc(amdoss_npu_buffer_create(npu, IMAGE(_INSTS_SIZE),
                                        AMDOSS_NPU_BUFFER_DEVICE, &instruction), "insts") ||
      check_rc(amdoss_npu_buffer_create(npu, sizeof x, AMDOSS_NPU_BUFFER_SHMEM, &x_bo), "x") ||
      check_rc(amdoss_npu_buffer_create(npu, sizeof w, AMDOSS_NPU_BUFFER_SHMEM, &w_bo), "w") ||
      check_rc(amdoss_npu_buffer_create(npu, sizeof reference, AMDOSS_NPU_BUFFER_SHMEM, &y_bo), "y") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &command), "command"))
    goto done;

  memcpy(amdoss_npu_buffer_map(pdi), IMAGE(_pdi), IMAGE(_PDI_SIZE));
  uint32_t *stream = amdoss_npu_buffer_map(instruction);
  memcpy(stream, IMAGE(_insts), IMAGE(_INSTS_SIZE));
  size_t stream_words = IMAGE(_INSTS_SIZE) / sizeof(uint32_t);

  if (check_rc(amdoss_npu_context_create(npu, 1, 0, &context), "context"))
    goto done;
  struct amdoss_npu_cu cu = { .pdi = pdi, .function = 0 };
  if (check_rc(amdoss_npu_context_configure(npu, context, &cu, 1), "configure"))
    goto done;

  /* Chunk c, column k, lane j holds W[c * 32 + j][k]. */
  uint16_t *packed = amdoss_npu_buffer_map(w_bo);
  for (unsigned c = 0; c < ROWS / CHUNK; ++c)
    for (unsigned k = 0; k < COLS; ++k)
      for (unsigned j = 0; j < CHUNK; ++j)
        packed[(c * COLS + k) * CHUNK + j] = w[c * CHUNK + j][k];
  memcpy(amdoss_npu_buffer_map(x_bo), x, sizeof x);
  uint16_t *y = amdoss_npu_buffer_map(y_bo);
  memset(y, 0xcd, sizeof reference);

  uint64_t addresses[3] = {
    (uint64_t)(uintptr_t)amdoss_npu_buffer_map(x_bo),
    (uint64_t)(uintptr_t)packed,
    (uint64_t)(uintptr_t)y,
  };
  if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                   stream, &stream_words, addresses, 3, UINT64_C(0x80000000)),
               "ddr patches"))
    goto done;
  if (check_rc(amdoss_npu_buffer_sync(x_bo, 0, 0, sizeof x), "sync x") ||
      check_rc(amdoss_npu_buffer_sync(w_bo, 0, 0, sizeof w), "sync w") ||
      check_rc(amdoss_npu_buffer_sync(y_bo, 0, 0, sizeof reference), "sync y") ||
      check_rc(amdoss_npu_buffer_sync(instruction, 0, 0, stream_words * sizeof(uint32_t)),
               "sync insts"))
    goto done;

  uint64_t insts_addr = amdoss_npu_buffer_device_address(instruction);
  uint32_t registers[11] = {
    3, 0,
    (uint32_t)insts_addr, (uint32_t)(insts_addr >> 32), (uint32_t)stream_words,
  };
  for (int i = 0; i < 3; ++i) {
    registers[5 + i * 2] = (uint32_t)addresses[i];
    registers[6 + i * 2] = (uint32_t)(addresses[i] >> 32);
  }
  if (check_rc(amdoss_npu_command_build_npu(command, instruction, 0, registers, 11), "encode"))
    goto done;
  uint32_t handles[4] = {
    amdoss_npu_buffer_handle(instruction),
    amdoss_npu_buffer_handle(x_bo),
    amdoss_npu_buffer_handle(w_bo),
    amdoss_npu_buffer_handle(y_bo),
  };
  if (check_rc(amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(command),
                                 handles, 4, &sequence), "submit") ||
      check_rc(amdoss_npu_wait(npu, context, sequence, NPU_TIMEOUT_MS), "wait") ||
      check_rc(amdoss_npu_command_state(command, &state), "state"))
    goto done;
  if (state != 4) {
    fprintf(stderr, "command state %u, expected 4 (completed)\n", state);
    goto done;
  }
  if (check_rc(amdoss_npu_buffer_sync(y_bo, 1, 0, sizeof reference), "read back"))
    goto done;

  unsigned wrong = 0;
  for (unsigned r = 0; r < ROWS; ++r)
    if (y[r] != reference[r] && wrong++ < 8)
      fprintf(stderr, "y[%u] = %g (0x%04x), expected %g (0x%04x)\n", r,
              (double)bf16_to_float(y[r]), y[r], (double)bf16_to_float(reference[r]), reference[r]);
  if (wrong) {
    fprintf(stderr, "%u of %u outputs wrong\n", wrong, ROWS);
    goto done;
  }
  printf("PASS: matvec_bf16.s, built in-repo, ran on the NPU (%ux%u bf16 W times x)\n", ROWS, COLS);
  result = 0;

done:
  if (context)
    amdoss_npu_context_destroy(npu, context);
  amdoss_npu_buffer_destroy(command);
  amdoss_npu_buffer_destroy(y_bo);
  amdoss_npu_buffer_destroy(w_bo);
  amdoss_npu_buffer_destroy(x_bo);
  amdoss_npu_buffer_destroy(instruction);
  amdoss_npu_buffer_destroy(pdi);
  amdoss_npu_close(npu);
  return result;
}
