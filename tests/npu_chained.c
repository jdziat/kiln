/* SPDX-License-Identifier: MIT */
/* Runs two verified NPU transformer layers back to back, passing the data
 * through device memory with no host touch in between. An RMSNorm design and a
 * softmax design operate on the same buffer contents in two hardware contexts;
 * the first writes a shmem buffer, the second reads it as its input and writes
 * another, and the host compares the final result against a reference that
 * applies RMSNorm then softmax. This is the shape of a real transformer
 * subgraph (normalize, then score-activation) driven entirely through the
 * driver. */
#include "kiln/npu.h"
#include "npu_fixture_file.h"
#include "npu_design_shapes.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define RMSNORM_ROWS_ACTIVE 64u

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

struct layer {
  kiln_npu_buffer *pdi, *instruction, *command;
  uint32_t context;
  size_t word_count;
  uint64_t addresses[2];
};

/* Configure one context with its design and build a command whose instruction
 * patches point at in/out. Returns 0 or an errno. */
static int prepare_layer(kiln_npu *npu, struct layer *l, const uint8_t *pdi, size_t pdi_size,
                         const uint8_t *insts, size_t insts_size, uint32_t columns,
                         kiln_npu_buffer *in, kiln_npu_buffer *out, size_t bytes)
{
  int rc;
  if ((rc = kiln_npu_buffer_create(npu, pdi_size, KILN_NPU_BUFFER_DEVICE, &l->pdi))) return rc;
  if ((rc = kiln_npu_buffer_create(npu, insts_size, KILN_NPU_BUFFER_DEVICE, &l->instruction))) return rc;
  if ((rc = kiln_npu_buffer_create(npu, 4096, KILN_NPU_BUFFER_COMMAND, &l->command))) return rc;
  memcpy(kiln_npu_buffer_map(l->pdi), pdi, pdi_size);
  uint32_t *words = kiln_npu_buffer_map(l->instruction);
  memcpy(words, insts, insts_size);
  l->word_count = insts_size / 4;

  if ((rc = kiln_npu_context_create(npu, columns, 0, &l->context))) return rc;
  struct kiln_npu_cu cu = {.pdi = l->pdi, .function = 0};
  if ((rc = kiln_npu_context_configure(npu, l->context, &cu, 1))) return rc;

  l->addresses[0] = kiln_npu_buffer_device_address(in);
  l->addresses[1] = kiln_npu_buffer_device_address(out);
  if ((rc = kiln_npu_transaction_resolve_ddr_patches(
         words, &l->word_count, l->addresses, 2, UINT64_C(0x80000000)))) return rc;

  if ((rc = kiln_npu_buffer_sync(in, 0, 0, bytes))) return rc;
  if ((rc = kiln_npu_buffer_sync(out, 0, 0, bytes))) return rc;
  if ((rc = kiln_npu_buffer_sync(l->instruction, 0, 0, l->word_count * sizeof(uint32_t)))) return rc;

  uint64_t ia = kiln_npu_buffer_device_address(l->instruction);
  uint32_t registers[5 + 4];
  registers[0] = 3;
  registers[1] = 0;
  registers[2] = (uint32_t)ia;
  registers[3] = (uint32_t)(ia >> 32);
  registers[4] = (uint32_t)l->word_count;
  registers[5] = (uint32_t)l->addresses[0];
  registers[6] = (uint32_t)(l->addresses[0] >> 32);
  registers[7] = (uint32_t)l->addresses[1];
  registers[8] = (uint32_t)(l->addresses[1] >> 32);
  return kiln_npu_command_build_npu(l->command, l->instruction, 0, registers, 9);
}

static void destroy_layer(kiln_npu *npu, struct layer *l)
{
  if (l->context) kiln_npu_context_destroy(npu, l->context);
  kiln_npu_buffer_destroy(l->command);
  kiln_npu_buffer_destroy(l->instruction);
  kiln_npu_buffer_destroy(l->pdi);
}

int main(void)
{
  const unsigned rows = KILN_TEST_NPU_RMSNORM_ROWS;
  const unsigned cols = KILN_TEST_NPU_RMSNORM_COLS;
  const unsigned softmax_rows = KILN_TEST_NPU_SOFTMAX_ROWS;
  const size_t bytes = (size_t)rows * cols * sizeof(uint16_t);
  const size_t float_bytes = (size_t)rows * cols * sizeof(float);
  float *input = NULL;
  uint16_t *packed = NULL;
  kiln_npu *npu = NULL;
  kiln_npu_buffer *x = NULL, *norm = NULL, *smax = NULL;
  struct layer rms = {0}, soft = {0};
  int result = 1;

  if (rows < RMSNORM_ROWS_ACTIVE || softmax_rows < RMSNORM_ROWS_ACTIVE) {
    fprintf(stderr, "softmax handles %u rows but RMSNorm normalizes %u\n", softmax_rows, RMSNORM_ROWS_ACTIVE);
    return 1;
  }

  int rc = kiln_npu_open(&npu, NULL);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMDXDNA accelerator (%s)\n", strerror(-rc));
    return 77;
  }
  if (check_rc(rc, "open"))
    return 1;
  size_t kiln_test_npu_rmsnorm_pdi_len = 0;
  uint8_t *kiln_test_npu_rmsnorm_pdi = kiln_test_read_named_fixture("npu_rmsnorm_bf16.pdi", &kiln_test_npu_rmsnorm_pdi_len);
  size_t kiln_test_npu_rmsnorm_insts_len = 0;
  uint8_t *kiln_test_npu_rmsnorm_insts = kiln_test_read_named_fixture("npu_rmsnorm_bf16.insts.bin", &kiln_test_npu_rmsnorm_insts_len);
  if (!kiln_test_npu_rmsnorm_pdi || !kiln_test_npu_rmsnorm_insts ||
      kiln_test_npu_rmsnorm_insts_len % 4) {
    fprintf(stderr, "FAIL: generated NPU fixtures not found\n");
    free(kiln_test_npu_rmsnorm_pdi);
    free(kiln_test_npu_rmsnorm_insts);
    kiln_npu_close(npu);
    return 1;
  }
  size_t kiln_test_npu_softmax_pdi_len = 0;
  uint8_t *kiln_test_npu_softmax_pdi = kiln_test_read_named_fixture("npu_softmax.pdi", &kiln_test_npu_softmax_pdi_len);
  size_t kiln_test_npu_softmax_insts_len = 0;
  uint8_t *kiln_test_npu_softmax_insts = kiln_test_read_named_fixture("npu_softmax.insts.bin", &kiln_test_npu_softmax_insts_len);
  if (!kiln_test_npu_softmax_pdi || !kiln_test_npu_softmax_insts ||
      kiln_test_npu_softmax_insts_len % 4) {
    fprintf(stderr, "FAIL: generated NPU fixtures not found\n");
    free(kiln_test_npu_softmax_pdi);
    free(kiln_test_npu_softmax_insts);
    kiln_npu_close(npu);
    return 1;
  }

  input = malloc(float_bytes);
  packed = malloc(bytes);
  CHECK(input && packed);

  for (unsigned i = 0; i < rows; ++i)
    for (unsigned j = 0; j < cols; ++j)
      input[i * cols + j] = (float)((int)((i * 37 + j * 101) % 129) - 64) / 64.0f;
  for (size_t i = 0; i < (size_t)rows * cols; ++i)
    packed[i] = to_bf16(input[i]);

  if (check_rc(kiln_npu_buffer_create(npu, bytes, KILN_NPU_BUFFER_SHMEM, &x), "x") ||
      check_rc(kiln_npu_buffer_create(npu, bytes, KILN_NPU_BUFFER_SHMEM, &norm), "norm") ||
      check_rc(kiln_npu_buffer_create(npu, bytes, KILN_NPU_BUFFER_SHMEM, &smax), "smax"))
    goto out;
  memcpy(kiln_npu_buffer_map(x), packed, bytes);
  memset(kiln_npu_buffer_map(norm), 0xcd, bytes);
  memset(kiln_npu_buffer_map(smax), 0xcd, bytes);

  if (check_rc(prepare_layer(npu, &rms, kiln_test_npu_rmsnorm_pdi,
                            kiln_test_npu_rmsnorm_pdi_len,
                            kiln_test_npu_rmsnorm_insts,
                            kiln_test_npu_rmsnorm_insts_len,
                            KILN_TEST_NPU_RMSNORM_COLUMNS, x, norm, bytes),
               "prepare RMSNorm"))
    goto out;
  if (check_rc(prepare_layer(npu, &soft, kiln_test_npu_softmax_pdi,
                            kiln_test_npu_softmax_pdi_len,
                            kiln_test_npu_softmax_insts,
                            kiln_test_npu_softmax_insts_len,
                            KILN_TEST_NPU_SOFTMAX_COLUMNS, norm, smax, bytes),
               "prepare softmax"))
    goto out;

  uint64_t seq = 0;
  if (check_rc(kiln_npu_submit(npu, rms.context, kiln_npu_buffer_handle(rms.command),
                                 (uint32_t[]){kiln_npu_buffer_handle(rms.instruction),
                                              kiln_npu_buffer_handle(x),
                                              kiln_npu_buffer_handle(norm)}, 3, &seq),
               "submit RMSNorm") ||
      check_rc(kiln_npu_wait(npu, rms.context, seq, 30000), "wait RMSNorm"))
    goto out;
  uint32_t state = 0;
  if (check_rc(kiln_npu_command_state(rms.command, &state), "state RMSNorm"))
    goto out;
  if (state != 4) {
    fprintf(stderr, "RMSNorm ERT state %u\n", state);
    goto out;
  }
  if (check_rc(kiln_npu_buffer_sync(norm, 1, 0, bytes), "sync norm"))
    goto out;

  if (check_rc(kiln_npu_submit(npu, soft.context, kiln_npu_buffer_handle(soft.command),
                                 (uint32_t[]){kiln_npu_buffer_handle(soft.instruction),
                                              kiln_npu_buffer_handle(norm),
                                              kiln_npu_buffer_handle(smax)}, 3, &seq),
               "submit softmax") ||
      check_rc(kiln_npu_wait(npu, soft.context, seq, 30000), "wait softmax"))
    goto out;
  if (check_rc(kiln_npu_command_state(soft.command, &state), "state softmax"))
    goto out;
  if (state != 4) {
    fprintf(stderr, "softmax ERT state %u\n", state);
    goto out;
  }
  if (check_rc(kiln_npu_buffer_sync(smax, 1, 0, bytes), "sync smax"))
    goto out;

  /* Reference: RMSNorm every row, then softmax the first 64 rows of the
   * normalized output. The tail rows only had to be normalized. */
  const uint16_t *nrm = kiln_npu_buffer_map(norm);
  const uint16_t *out = kiln_npu_buffer_map(smax);
  double worst = 0.0;
  for (unsigned i = 0; i < RMSNORM_ROWS_ACTIVE; ++i) {
    double norm_row[KILN_TEST_NPU_SOFTMAX_COLS];
    for (unsigned j = 0; j < cols; ++j)
      norm_row[j] = (double)from_bf16(nrm[i * cols + j]);
    double max = -1e30, sum = 0.0;
    for (unsigned j = 0; j < cols; ++j)
      if (norm_row[j] > max)
        max = norm_row[j];
    for (unsigned j = 0; j < cols; ++j)
      sum += exp(norm_row[j] - max);
    for (unsigned j = 0; j < cols; ++j) {
      double ref = exp(norm_row[j] - max) / sum;
      double got = from_bf16(out[i * cols + j]);
      double err = fabs(got - ref);
      if (err > worst)
        worst = err;
      if (err > 5e-3) {
        fprintf(stderr, "chained[%u,%u] = %.6g, expected %.6g\n", i, j, got, ref);
        goto out;
      }
    }
  }
  printf("PASS: RMSNorm then softmax chained over one shmem buffer on the NPU "
         "(max abs error %.6g)\n", worst);
  result = 0;

out:
  free(kiln_test_npu_softmax_pdi);
  free(kiln_test_npu_softmax_insts);
  free(kiln_test_npu_rmsnorm_pdi);
  free(kiln_test_npu_rmsnorm_insts);
  destroy_layer(npu, &soft);
  destroy_layer(npu, &rms);
  kiln_npu_buffer_destroy(smax);
  kiln_npu_buffer_destroy(norm);
  kiln_npu_buffer_destroy(x);
  if (npu) kiln_npu_close(npu);
  free(packed);
  free(input);
  return result;
}

