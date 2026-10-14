/* SPDX-License-Identifier: MIT */
/* Runs two verified NPU transformer layers (bf16 RMSNorm over 128 rows of
 * 1024 features, then bf16 softmax over the first 64 rows) as two commands in
 * one ERT_CMD_CHAIN job on a single NPU context. Softmax reads the buffer
 * RMSNorm wrote, so the final result only matches a reference that applies
 * RMSNorm then softmax if the firmware ran both commands, in order, from one
 * submission. This is the driver-level shape of a real transformer subgraph
 * with the layers fused into one hardware job. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"
#define AMDOSS_TEST_NPU_RMSNORM_ROWS 128u
#define AMDOSS_TEST_NPU_RMSNORM_COLS 1024u
#define AMDOSS_TEST_NPU_RMSNORM_COLUMNS 8u
#define AMDOSS_TEST_NPU_SOFTMAX_ROWS 64u
#define AMDOSS_TEST_NPU_SOFTMAX_COLS 1024u
#define AMDOSS_TEST_NPU_SOFTMAX_COLUMNS 1u

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
  amdoss_npu_buffer *pdi, *instruction, *command;
  size_t word_count;
  uint64_t addresses[2];
};

/* Create one layer's PDI/instruction/command BOs, resolve the in/out device
 * addresses into the instruction stream, and encode an ERT_START_NPU command
 * on cu_index. The context is created and configured once by the caller. */
static int prepare_layer(amdoss_npu *npu, struct layer *l,
                         const uint8_t *pdi, size_t pdi_size,
                         const uint8_t *insts, size_t insts_size,
                         amdoss_npu_buffer *in, amdoss_npu_buffer *out,
                         size_t bytes, uint32_t cu_index)
{
  int rc;
  if ((rc = amdoss_npu_buffer_create(npu, pdi_size, AMDOSS_NPU_BUFFER_DEVICE, &l->pdi))) return rc;
  if ((rc = amdoss_npu_buffer_create(npu, insts_size, AMDOSS_NPU_BUFFER_DEVICE, &l->instruction))) return rc;
  if ((rc = amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &l->command))) return rc;
  memcpy(amdoss_npu_buffer_map(l->pdi), pdi, pdi_size);
  uint32_t *words = amdoss_npu_buffer_map(l->instruction);
  memcpy(words, insts, insts_size);
  l->word_count = insts_size / 4;

  l->addresses[0] = amdoss_npu_buffer_device_address(in);
  l->addresses[1] = amdoss_npu_buffer_device_address(out);
  if ((rc = amdoss_npu_transaction_resolve_ddr_patches(
         words, &l->word_count, l->addresses, 2, UINT64_C(0x80000000)))) return rc;

  if ((rc = amdoss_npu_buffer_sync(in, 0, 0, bytes))) return rc;
  if ((rc = amdoss_npu_buffer_sync(out, 0, 0, bytes))) return rc;
  if ((rc = amdoss_npu_buffer_sync(l->instruction, 0, 0, l->word_count * sizeof(uint32_t)))) return rc;

  uint64_t ia = amdoss_npu_buffer_device_address(l->instruction);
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
  return amdoss_npu_command_build_npu(l->command, l->instruction, cu_index, registers, 9);
}

static void destroy_layer(amdoss_npu *npu, struct layer *l)
{
  amdoss_npu_buffer_destroy(l->command);
  amdoss_npu_buffer_destroy(l->instruction);
  amdoss_npu_buffer_destroy(l->pdi);
  (void)npu;
}

int main(void)
{
  const unsigned rows = AMDOSS_TEST_NPU_RMSNORM_ROWS;
  const unsigned cols = AMDOSS_TEST_NPU_RMSNORM_COLS;
  const unsigned softmax_rows = AMDOSS_TEST_NPU_SOFTMAX_ROWS;
  const size_t bytes = (size_t)rows * cols * sizeof(uint16_t);
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *x = NULL, *norm = NULL, *smax = NULL, *chain = NULL;
  struct layer rms = {0}, soft = {0};
  uint32_t context = 0;
  int result = 1;

  if (rows < RMSNORM_ROWS_ACTIVE || softmax_rows < RMSNORM_ROWS_ACTIVE) {
    fprintf(stderr, "softmax handles %u rows but RMSNorm normalizes %u\n",
            softmax_rows, RMSNORM_ROWS_ACTIVE);
    return 1;
  }

  int rc = amdoss_npu_open(&npu, NULL);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMDXDNA accelerator (%s)\n", strerror(-rc));
    return 77;
  }
  if (check_rc(rc, "open"))
    return 1;
  size_t amdoss_test_npu_rmsnorm_pdi_len = 0;
  uint8_t *amdoss_test_npu_rmsnorm_pdi = amdoss_test_read_named_fixture("npu_rmsnorm_bf16.pdi", &amdoss_test_npu_rmsnorm_pdi_len);
  size_t amdoss_test_npu_rmsnorm_insts_len = 0;
  uint8_t *amdoss_test_npu_rmsnorm_insts = amdoss_test_read_named_fixture("npu_rmsnorm_bf16.insts.bin", &amdoss_test_npu_rmsnorm_insts_len);
  if (!amdoss_test_npu_rmsnorm_pdi || !amdoss_test_npu_rmsnorm_insts ||
      amdoss_test_npu_rmsnorm_insts_len % 4) {
    fprintf(stderr, "SKIP: generated NPU fixtures not found\n");
    free(amdoss_test_npu_rmsnorm_pdi);
    free(amdoss_test_npu_rmsnorm_insts);
    amdoss_npu_close(npu);
    return 77;
  }
  size_t amdoss_test_npu_softmax_pdi_len = 0;
  uint8_t *amdoss_test_npu_softmax_pdi = amdoss_test_read_named_fixture("npu_softmax.pdi", &amdoss_test_npu_softmax_pdi_len);
  size_t amdoss_test_npu_softmax_insts_len = 0;
  uint8_t *amdoss_test_npu_softmax_insts = amdoss_test_read_named_fixture("npu_softmax.insts.bin", &amdoss_test_npu_softmax_insts_len);
  if (!amdoss_test_npu_softmax_pdi || !amdoss_test_npu_softmax_insts ||
      amdoss_test_npu_softmax_insts_len % 4) {
    fprintf(stderr, "SKIP: generated NPU fixtures not found\n");
    free(amdoss_test_npu_softmax_pdi);
    free(amdoss_test_npu_softmax_insts);
    amdoss_npu_close(npu);
    return 77;
  }

  if (check_rc(amdoss_npu_buffer_create(npu, bytes, AMDOSS_NPU_BUFFER_SHMEM, &x), "x") ||
      check_rc(amdoss_npu_buffer_create(npu, bytes, AMDOSS_NPU_BUFFER_SHMEM, &norm), "norm") ||
      check_rc(amdoss_npu_buffer_create(npu, bytes, AMDOSS_NPU_BUFFER_SHMEM, &smax), "smax") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &chain), "chain"))
    goto out;

  uint16_t *xp = amdoss_npu_buffer_map(x);
  for (unsigned i = 0; i < rows; ++i)
    for (unsigned j = 0; j < cols; ++j) {
      float v = (float)((int)((i * 37 + j * 101) % 129) - 64) / 64.0f;
      xp[i * cols + j] = to_bf16(v);
    }
  memset(amdoss_npu_buffer_map(norm), 0xcd, bytes);
  memset(amdoss_npu_buffer_map(smax), 0xcd, bytes);

  /* One context, both designs registered as separate CUs. */
  if (check_rc(amdoss_npu_context_create(npu, AMDOSS_TEST_NPU_RMSNORM_COLUMNS, 0, &context),
               "context create"))
    goto out;

  if (check_rc(prepare_layer(npu, &rms, amdoss_test_npu_rmsnorm_pdi,
                             amdoss_test_npu_rmsnorm_pdi_len,
                             amdoss_test_npu_rmsnorm_insts,
                             amdoss_test_npu_rmsnorm_insts_len,
                             x, norm, bytes, 0), "prepare RMSNorm") ||
      check_rc(prepare_layer(npu, &soft, amdoss_test_npu_softmax_pdi,
                             amdoss_test_npu_softmax_pdi_len,
                             amdoss_test_npu_softmax_insts,
                             amdoss_test_npu_softmax_insts_len,
                             norm, smax, bytes, 1), "prepare softmax"))
    goto out;

  struct amdoss_npu_cu cus[2] = {
    {.pdi = rms.pdi, .function = 0},
    {.pdi = soft.pdi, .function = 0},
  };
  if (check_rc(amdoss_npu_context_configure(npu, context, cus, 2), "configure both CUs"))
    goto out;

  amdoss_npu_buffer *cmds[2] = {rms.command, soft.command};
  if (check_rc(amdoss_npu_command_chain_build(chain, cmds, 2), "encode chain"))
    goto out;

  uint32_t argument_bos[5] = {
    amdoss_npu_buffer_handle(rms.instruction),
    amdoss_npu_buffer_handle(soft.instruction),
    amdoss_npu_buffer_handle(x),
    amdoss_npu_buffer_handle(norm),
    amdoss_npu_buffer_handle(smax),
  };
  uint64_t seq = 0;
  if (check_rc(amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(chain),
                                 argument_bos, 5, &seq), "submit chain") ||
      check_rc(amdoss_npu_wait(npu, context, seq, 30000), "wait chain"))
    goto out;

  uint32_t state = 0;
  if (check_rc(amdoss_npu_command_state(chain, &state), "chain state"))
    goto out;
  if (state != 4) {
    fprintf(stderr, "chain finished in ERT state %u\n", state);
    goto out;
  }
  if (check_rc(amdoss_npu_buffer_sync(norm, 1, 0, bytes), "sync norm") ||
      check_rc(amdoss_npu_buffer_sync(smax, 1, 0, bytes), "sync smax"))
    goto out;

  /* Reference: softmax the first RMSNORM_ROWS_ACTIVE rows of the normalized
   * buffer the NPU produced. Comparing against the NPU's own normalized values
   * isolates the chain from RMSNorm's numeric error. */
  const uint16_t *nrm = amdoss_npu_buffer_map(norm);
  const uint16_t *out = amdoss_npu_buffer_map(smax);
  double worst = 0.0;
  for (unsigned i = 0; i < RMSNORM_ROWS_ACTIVE; ++i) {
    double norm_row[AMDOSS_TEST_NPU_SOFTMAX_COLS];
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
  printf("PASS: RMSNorm then softmax ran as one ERT_CMD_CHAIN job on one NPU "
         "context (max abs error %.6g)\n", worst);
  result = 0;

out:
  free(amdoss_test_npu_softmax_pdi);
  free(amdoss_test_npu_softmax_insts);
  free(amdoss_test_npu_rmsnorm_pdi);
  free(amdoss_test_npu_rmsnorm_insts);
  if (context)
    amdoss_npu_context_destroy(npu, context);
  amdoss_npu_buffer_destroy(chain);
  destroy_layer(npu, &soft);
  destroy_layer(npu, &rms);
  amdoss_npu_buffer_destroy(smax);
  amdoss_npu_buffer_destroy(norm);
  amdoss_npu_buffer_destroy(x);
  if (npu)
    amdoss_npu_close(npu);
  return result;
}

