/* SPDX-License-Identifier: MIT */
/* Runs a rectangular bf16 GEMM followed by a bf16 softmax as two commands in
 * one ERT_CMD_CHAIN job on a single NPU context. The GEMM scores 512x1024
 * (512x2048x1024, all 8 columns); softmax then normalizes the first 64 rows of
 * that output, reading the buffer the GEMM wrote. This is the shape of the
 * score-and-normalize half of an attention block, fused into one hardware job:
 * softmax only sees the GEMM's output if the firmware ran both commands in
 * order from a single submission. */
#include "amdoss/npu.h"
#define AMDOSS_TEST_NPU_SOFTMAX_ROWS 64u
#define AMDOSS_TEST_NPU_SOFTMAX_COLS 1024u
#define AMDOSS_TEST_NPU_SOFTMAX_COLUMNS 1u
#include "npu_fixture_file.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GEMM_M 512u
#define GEMM_K 2048u
#define GEMM_N 1024u
#define GEMM_COLUMNS 8u
#define SOFTMAX_ROWS AMDOSS_TEST_NPU_SOFTMAX_ROWS
#define SOFTMAX_COLS AMDOSS_TEST_NPU_SOFTMAX_COLS
#define SOFTMAX_COLUMNS AMDOSS_TEST_NPU_SOFTMAX_COLUMNS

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

/* Patch, sync, and encode one ERT_START_NPU command for a layer whose input and
 * output are SHMEM buffers. */
static int encode_layer(amdoss_npu_buffer *instruction,
                        amdoss_npu_buffer *command, const uint8_t *insts,
                        size_t insts_size, size_t input_bytes,
                        amdoss_npu_buffer *in, amdoss_npu_buffer *out,
                        uint32_t cu_index)
{
  int rc;
  memcpy(amdoss_npu_buffer_map(instruction), insts, insts_size);
  uint32_t *words = amdoss_npu_buffer_map(instruction);
  size_t word_count = insts_size / 4;
  uint64_t addresses[2] = {
    amdoss_npu_buffer_device_address(in),
    amdoss_npu_buffer_device_address(out),
  };
  if (!addresses[0] || addresses[0] == UINT64_MAX ||
      !addresses[1] || addresses[1] == UINT64_MAX)
    return -EINVAL;
  if ((rc = amdoss_npu_transaction_resolve_ddr_patches(
         words, &word_count, addresses, 2, UINT64_C(0x80000000))))
    return rc;
  if ((rc = amdoss_npu_buffer_sync(in, 0, 0, input_bytes))) return rc;
  if ((rc = amdoss_npu_buffer_sync(out, 0, 0, input_bytes))) return rc;
  if ((rc = amdoss_npu_buffer_sync(instruction, 0, 0, word_count * sizeof(uint32_t)))) return rc;

  uint64_t ia = amdoss_npu_buffer_device_address(instruction);
  uint32_t registers[9] = {
    3, 0, (uint32_t)ia, (uint32_t)(ia >> 32), (uint32_t)word_count,
    (uint32_t)addresses[0], (uint32_t)(addresses[0] >> 32),
    (uint32_t)addresses[1], (uint32_t)(addresses[1] >> 32),
  };
  return amdoss_npu_command_build_npu(command, instruction, cu_index, registers, 9);
}

int main(void)
{
  size_t gemm_pdi_size = 0, gemm_insts_size = 0;
  uint8_t *gemm_pdi_data = amdoss_test_read_named_fixture("npu_whole_array_bf16_rect.pdi", &gemm_pdi_size);
  uint8_t *gemm_insts = amdoss_test_read_named_fixture("npu_whole_array_bf16_rect.insts.bin", &gemm_insts_size);

  const size_t gemm_a_bytes = (size_t)GEMM_M * GEMM_K * sizeof(uint16_t);
  const size_t gemm_b_bytes = (size_t)GEMM_K * GEMM_N * sizeof(uint16_t);
  const size_t gemm_c_bytes = (size_t)GEMM_M * GEMM_N * sizeof(uint16_t);
  const size_t smax_in_bytes = (size_t)SOFTMAX_ROWS * SOFTMAX_COLS * sizeof(uint16_t);
  const size_t smax_out_bytes = (size_t)SOFTMAX_ROWS * SOFTMAX_COLS * sizeof(uint16_t);

  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *gemm_pdi = NULL, *gemm_inst = NULL, *gemm_cmd = NULL;
  amdoss_npu_buffer *a_bo = NULL, *b_bo = NULL, *c_bo = NULL;
  amdoss_npu_buffer *sm_pdi = NULL, *sm_inst = NULL, *sm_cmd = NULL, *sm_out = NULL;
  amdoss_npu_buffer *chain = NULL;
  uint32_t context = 0;
  int result = 1;
  size_t amdoss_test_npu_softmax_pdi_len = 0, amdoss_test_npu_softmax_insts_len = 0;
  uint8_t *amdoss_test_npu_softmax_pdi = amdoss_test_read_named_fixture(
      "npu_softmax.pdi", &amdoss_test_npu_softmax_pdi_len);
  uint8_t *amdoss_test_npu_softmax_insts = amdoss_test_read_named_fixture(
      "npu_softmax.insts.bin", &amdoss_test_npu_softmax_insts_len);

  if (!gemm_pdi_data || !gemm_insts || !amdoss_test_npu_softmax_pdi ||
      !amdoss_test_npu_softmax_insts ||
      amdoss_test_npu_softmax_insts_len % 4) {
    fprintf(stderr, "SKIP: fixture files not found (set AMDOSS_TEST_FIXTURES_DIR)\n");
    free(gemm_pdi_data);
    free(gemm_insts);
    free(amdoss_test_npu_softmax_pdi);
    free(amdoss_test_npu_softmax_insts);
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

  if (check_rc(amdoss_npu_buffer_create(npu, gemm_pdi_size, AMDOSS_NPU_BUFFER_DEVICE, &gemm_pdi), "gemm pdi") ||
      check_rc(amdoss_npu_buffer_create(npu, gemm_insts_size, AMDOSS_NPU_BUFFER_DEVICE, &gemm_inst), "gemm inst") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &gemm_cmd), "gemm cmd") ||
      check_rc(amdoss_npu_buffer_create(npu, gemm_a_bytes, AMDOSS_NPU_BUFFER_SHMEM, &a_bo), "A") ||
      check_rc(amdoss_npu_buffer_create(npu, gemm_b_bytes, AMDOSS_NPU_BUFFER_SHMEM, &b_bo), "B") ||
      check_rc(amdoss_npu_buffer_create(npu, gemm_c_bytes, AMDOSS_NPU_BUFFER_SHMEM, &c_bo), "C") ||
      check_rc(amdoss_npu_buffer_create(npu, amdoss_test_npu_softmax_pdi_len, AMDOSS_NPU_BUFFER_DEVICE, &sm_pdi), "sm pdi") ||
      check_rc(amdoss_npu_buffer_create(npu, amdoss_test_npu_softmax_insts_len, AMDOSS_NPU_BUFFER_DEVICE, &sm_inst), "sm inst") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &sm_cmd), "sm cmd") ||
      check_rc(amdoss_npu_buffer_create(npu, smax_out_bytes, AMDOSS_NPU_BUFFER_SHMEM, &sm_out), "sm out") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &chain), "chain"))
    goto out;

  memcpy(amdoss_npu_buffer_map(gemm_pdi), gemm_pdi_data, gemm_pdi_size);
  memcpy(amdoss_npu_buffer_map(sm_pdi), amdoss_test_npu_softmax_pdi,
         amdoss_test_npu_softmax_pdi_len);

  /* Deterministic A and B: small integers (exact in bf16) so the scores are a
   * reproducible integer product. */
  uint16_t *a = amdoss_npu_buffer_map(a_bo);
  uint16_t *b = amdoss_npu_buffer_map(b_bo);
  for (unsigned i = 0; i < GEMM_M; ++i)
    for (unsigned j = 0; j < GEMM_K; ++j)
      a[i * GEMM_K + j] = to_bf16((float)((int)((i * 13 + j * 7) % 9) - 4));
  for (unsigned i = 0; i < GEMM_K; ++i)
    for (unsigned j = 0; j < GEMM_N; ++j)
      b[i * GEMM_N + j] = to_bf16((float)((int)((i * 5 + j * 11) % 9) - 4));
  memset(amdoss_npu_buffer_map(c_bo), 0xcd, gemm_c_bytes);
  memset(amdoss_npu_buffer_map(sm_out), 0xcd, smax_out_bytes);

  if (check_rc(amdoss_npu_context_create(npu, GEMM_COLUMNS, 0, &context), "context create"))
    goto out;
  struct amdoss_npu_cu cus[2] = {
    {.pdi = gemm_pdi, .function = 0},
    {.pdi = sm_pdi, .function = 0},
  };
  if (check_rc(amdoss_npu_context_configure(npu, context, cus, 2), "configure both CUs"))
    goto out;

  /* GEMM reads A (MxK) and B (KxN) into C. The softmax design's input is the
   * first SOFTMAX_ROWS rows of C, i.e. 65536 of C's 524288 bf16 outputs.
   * encode_layer resolves two patch addresses; the bf16 GEMM needs three
   * (A, B, C), so patch and encode it explicitly here. */
  {
    memcpy(amdoss_npu_buffer_map(gemm_inst), gemm_insts, gemm_insts_size);
    uint32_t *words = amdoss_npu_buffer_map(gemm_inst);
    size_t word_count = gemm_insts_size / 4;
    uint64_t addresses[3] = {
      amdoss_npu_buffer_device_address(a_bo),
      amdoss_npu_buffer_device_address(b_bo),
      amdoss_npu_buffer_device_address(c_bo),
    };
    if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                   words, &word_count, addresses, 3, UINT64_C(0x80000000)),
                 "resolve GEMM patches"))
      goto out;
    if (check_rc(amdoss_npu_buffer_sync(a_bo, 0, 0, gemm_a_bytes), "sync A") ||
        check_rc(amdoss_npu_buffer_sync(b_bo, 0, 0, gemm_b_bytes), "sync B") ||
        check_rc(amdoss_npu_buffer_sync(c_bo, 0, 0, gemm_c_bytes), "sync C") ||
        check_rc(amdoss_npu_buffer_sync(gemm_inst, 0, 0, word_count * 4), "sync gemm inst"))
      goto out;
    uint64_t ia = amdoss_npu_buffer_device_address(gemm_inst);
    uint32_t regs[5 + 6];
    regs[0] = 3; regs[1] = 0;
    regs[2] = (uint32_t)ia; regs[3] = (uint32_t)(ia >> 32); regs[4] = (uint32_t)word_count;
    for (int i = 0; i < 3; ++i) {
      regs[5 + i * 2] = (uint32_t)addresses[i];
      regs[6 + i * 2] = (uint32_t)(addresses[i] >> 32);
    }
    if (check_rc(amdoss_npu_command_build_npu(gemm_cmd, gemm_inst, 0, regs, 11),
                 "encode GEMM"))
      goto out;
  }
  if (check_rc(encode_layer(sm_inst, sm_cmd, amdoss_test_npu_softmax_insts,
                            amdoss_test_npu_softmax_insts_len,
                            smax_in_bytes, c_bo, sm_out, 1), "encode softmax"))
    goto out;

  amdoss_npu_buffer *cmds[2] = {gemm_cmd, sm_cmd};
  if (check_rc(amdoss_npu_command_chain_build(chain, cmds, 2), "encode chain"))
    goto out;

  uint32_t argument_bos[6] = {
    amdoss_npu_buffer_handle(gemm_inst), amdoss_npu_buffer_handle(sm_inst),
    amdoss_npu_buffer_handle(a_bo), amdoss_npu_buffer_handle(b_bo),
    amdoss_npu_buffer_handle(c_bo), amdoss_npu_buffer_handle(sm_out),
  };
  uint64_t seq = 0;
  if (check_rc(amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(chain),
                                 argument_bos, 6, &seq), "submit chain") ||
      check_rc(amdoss_npu_wait(npu, context, seq, 30000), "wait chain"))
    goto out;

  uint32_t state = 0;
  if (check_rc(amdoss_npu_command_state(chain, &state), "chain state"))
    goto out;
  if (state != 4) {
    fprintf(stderr, "chain finished in ERT state %u\n", state);
    goto out;
  }
  if (check_rc(amdoss_npu_buffer_sync(c_bo, 1, 0, gemm_c_bytes), "sync C") ||
      check_rc(amdoss_npu_buffer_sync(sm_out, 1, 0, smax_out_bytes), "sync softmax"))
    goto out;

  /* Reference: softmax the first SOFTMAX_ROWS rows of the GEMM's own C. Using
   * the on-device score values isolates the chain from the GEMM's numeric
   * error and checks exactly that softmax consumed the GEMM output. */
  const uint16_t *scores = amdoss_npu_buffer_map(c_bo);
  const uint16_t *out = amdoss_npu_buffer_map(sm_out);
  double worst = 0.0;
  for (unsigned i = 0; i < SOFTMAX_ROWS; ++i) {
    double row[SOFTMAX_COLS];
    for (unsigned j = 0; j < SOFTMAX_COLS; ++j)
      row[j] = (double)from_bf16(scores[i * GEMM_N + j]);
    double max = -1e30, sum = 0.0;
    for (unsigned j = 0; j < SOFTMAX_COLS; ++j)
      if (row[j] > max)
        max = row[j];
    for (unsigned j = 0; j < SOFTMAX_COLS; ++j)
      sum += exp(row[j] - max);
    for (unsigned j = 0; j < SOFTMAX_COLS; ++j) {
      double ref = exp(row[j] - max) / sum;
      double got = from_bf16(out[i * SOFTMAX_COLS + j]);
      double err = fabs(got - ref);
      if (err > worst)
        worst = err;
      if (err > 5e-3) {
        fprintf(stderr, "softmax[%u,%u] = %.6g, expected %.6g\n", i, j, got, ref);
        goto out;
      }
    }
  }
  printf("PASS: bf16 GEMM then softmax ran as one ERT_CMD_CHAIN job on one NPU "
         "context (max abs error %.6g)\n", worst);
  result = 0;

out:
  free(amdoss_test_npu_softmax_pdi);
  free(amdoss_test_npu_softmax_insts);
  if (context)
    amdoss_npu_context_destroy(npu, context);
  amdoss_npu_buffer_destroy(chain);
  amdoss_npu_buffer_destroy(sm_out);
  amdoss_npu_buffer_destroy(sm_cmd);
  amdoss_npu_buffer_destroy(sm_inst);
  amdoss_npu_buffer_destroy(sm_pdi);
  amdoss_npu_buffer_destroy(c_bo);
  amdoss_npu_buffer_destroy(b_bo);
  amdoss_npu_buffer_destroy(a_bo);
  amdoss_npu_buffer_destroy(gemm_cmd);
  amdoss_npu_buffer_destroy(gemm_inst);
  amdoss_npu_buffer_destroy(gemm_pdi);
  if (npu)
    amdoss_npu_close(npu);
  free(gemm_insts);
  free(gemm_pdi_data);
  return result;
}

