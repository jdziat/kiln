/* SPDX-License-Identifier: MIT */
/* Runs a full single-head attention block as three commands in one
 * ERT_CMD_CHAIN job on a single NPU context: scores = Q K, then softmax over
 * the score rows, then output = P V. Three bf16 whole-array designs (QK
 * 64x2048x1024, softmax 64x1024, PV 64x1024x1024) are registered as CUs on one
 * context; each command consumes the previous command's buffer, so the chain
 * only produces the reference result if the firmware ran all three in order
 * from one submission. With V = identity the PV output must equal the softmax
 * output bit for bit, which isolates the fusion from numeric error. */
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

#define M 64u
#define DK 2048u
#define N 1024u
#define COLUMNS 8u
#define SOFT_ROWS AMDOSS_TEST_NPU_SOFTMAX_ROWS
#define SOFT_COLS AMDOSS_TEST_NPU_SOFTMAX_COLS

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

/* Patch a GEMM-style layer with A/B/C addresses (three patches) and encode an
 * ERT_START_NPU command on cu_index. */
static int encode_gemm(amdoss_npu_buffer *instruction, amdoss_npu_buffer *command,
                       const uint8_t *insts, size_t insts_size,
                       amdoss_npu_buffer *a, amdoss_npu_buffer *b,
                       amdoss_npu_buffer *c, size_t a_bytes, size_t b_bytes,
                       size_t c_bytes, uint32_t cu_index)
{
  int rc;
  uint32_t *words = amdoss_npu_buffer_map(instruction);
  memcpy(words, insts, insts_size);
  size_t word_count = insts_size / 4;
  uint64_t addresses[3] = {
    amdoss_npu_buffer_device_address(a),
    amdoss_npu_buffer_device_address(b),
    amdoss_npu_buffer_device_address(c),
  };
  for (int i = 0; i < 3; ++i)
    if (!addresses[i] || addresses[i] == UINT64_MAX)
      return -EINVAL;
  if ((rc = amdoss_npu_transaction_resolve_ddr_patches(
         words, &word_count, addresses, 3, UINT64_C(0x80000000))))
    return rc;
  if ((rc = amdoss_npu_buffer_sync(a, 0, 0, a_bytes))) return rc;
  if ((rc = amdoss_npu_buffer_sync(b, 0, 0, b_bytes))) return rc;
  if ((rc = amdoss_npu_buffer_sync(c, 0, 0, c_bytes))) return rc;
  if ((rc = amdoss_npu_buffer_sync(instruction, 0, 0, word_count * sizeof(uint32_t)))) return rc;

  uint64_t ia = amdoss_npu_buffer_device_address(instruction);
  uint32_t regs[5 + 6];
  regs[0] = 3;
  regs[1] = 0;
  regs[2] = (uint32_t)ia;
  regs[3] = (uint32_t)(ia >> 32);
  regs[4] = (uint32_t)word_count;
  for (int i = 0; i < 3; ++i) {
    regs[5 + i * 2] = (uint32_t)addresses[i];
    regs[6 + i * 2] = (uint32_t)(addresses[i] >> 32);
  }
  return amdoss_npu_command_build_npu(command, instruction, cu_index, regs, 11);
}

/* Patch a two-address layer (softmax) and encode its command. */
static int encode_pair(amdoss_npu_buffer *instruction, amdoss_npu_buffer *command,
                       const uint8_t *insts, size_t insts_size,
                       amdoss_npu_buffer *in, amdoss_npu_buffer *out,
                       size_t in_bytes, size_t out_bytes, uint32_t cu_index)
{
  int rc;
  uint32_t *words = amdoss_npu_buffer_map(instruction);
  memcpy(words, insts, insts_size);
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
  if ((rc = amdoss_npu_buffer_sync(in, 0, 0, in_bytes))) return rc;
  if ((rc = amdoss_npu_buffer_sync(out, 0, 0, out_bytes))) return rc;
  if ((rc = amdoss_npu_buffer_sync(instruction, 0, 0, word_count * sizeof(uint32_t)))) return rc;

  uint64_t ia = amdoss_npu_buffer_device_address(instruction);
  uint32_t regs[9] = {
    3, 0, (uint32_t)ia, (uint32_t)(ia >> 32), (uint32_t)word_count,
    (uint32_t)addresses[0], (uint32_t)(addresses[0] >> 32),
    (uint32_t)addresses[1], (uint32_t)(addresses[1] >> 32),
  };
  return amdoss_npu_command_build_npu(command, instruction, cu_index, regs, 9);
}

int main(void)
{
  size_t qk_pdi_size = 0, qk_insts_size = 0, pv_pdi_size = 0, pv_insts_size = 0;
  uint8_t *qk_pdi = amdoss_test_read_named_fixture("npu_attn_qk_bf16.pdi", &qk_pdi_size);
  uint8_t *qk_insts = amdoss_test_read_named_fixture("npu_attn_qk_bf16.insts.bin", &qk_insts_size);
  uint8_t *pv_pdi = amdoss_test_read_named_fixture("npu_attn_pv_bf16.pdi", &pv_pdi_size);
  uint8_t *pv_insts = amdoss_test_read_named_fixture("npu_attn_pv_bf16.insts.bin", &pv_insts_size);

  const size_t q_bytes = (size_t)M * DK * sizeof(uint16_t);
  const size_t k_bytes = (size_t)DK * N * sizeof(uint16_t);
  const size_t s_bytes = (size_t)M * N * sizeof(uint16_t);
  const size_t p_bytes = (size_t)SOFT_ROWS * SOFT_COLS * sizeof(uint16_t);
  const size_t v_bytes = (size_t)N * N * sizeof(uint16_t);
  const size_t o_bytes = (size_t)M * N * sizeof(uint16_t);

  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *q = NULL, *k = NULL, *s = NULL, *p = NULL, *v = NULL, *o = NULL;
  amdoss_npu_buffer *qk_pdi_bo = NULL, *qk_inst = NULL, *qk_cmd = NULL;
  amdoss_npu_buffer *sm_pdi_bo = NULL, *sm_inst = NULL, *sm_cmd = NULL;
  amdoss_npu_buffer *pv_pdi_bo = NULL, *pv_inst = NULL, *pv_cmd = NULL, *chain = NULL;
  uint32_t context = 0;
  int result = 1;
  size_t amdoss_test_npu_softmax_pdi_len = 0, amdoss_test_npu_softmax_insts_len = 0;
  uint8_t *amdoss_test_npu_softmax_pdi = amdoss_test_read_named_fixture(
      "npu_softmax.pdi", &amdoss_test_npu_softmax_pdi_len);
  uint8_t *amdoss_test_npu_softmax_insts = amdoss_test_read_named_fixture(
      "npu_softmax.insts.bin", &amdoss_test_npu_softmax_insts_len);

  if (!qk_pdi || !qk_insts || !pv_pdi || !pv_insts || !amdoss_test_npu_softmax_pdi ||
      !amdoss_test_npu_softmax_insts ||
      amdoss_test_npu_softmax_insts_len % 4) {
    fprintf(stderr, "SKIP: attention fixtures not found (set AMDOSS_TEST_FIXTURES_DIR)\n");
    free(qk_pdi); free(qk_insts); free(pv_pdi); free(pv_insts);
    free(amdoss_test_npu_softmax_pdi); free(amdoss_test_npu_softmax_insts);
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

  if (check_rc(amdoss_npu_buffer_create(npu, q_bytes, AMDOSS_NPU_BUFFER_SHMEM, &q), "Q") ||
      check_rc(amdoss_npu_buffer_create(npu, k_bytes, AMDOSS_NPU_BUFFER_SHMEM, &k), "K") ||
      check_rc(amdoss_npu_buffer_create(npu, s_bytes, AMDOSS_NPU_BUFFER_SHMEM, &s), "S") ||
      check_rc(amdoss_npu_buffer_create(npu, p_bytes, AMDOSS_NPU_BUFFER_SHMEM, &p), "P") ||
      check_rc(amdoss_npu_buffer_create(npu, v_bytes, AMDOSS_NPU_BUFFER_SHMEM, &v), "V") ||
      check_rc(amdoss_npu_buffer_create(npu, o_bytes, AMDOSS_NPU_BUFFER_SHMEM, &o), "O") ||
      check_rc(amdoss_npu_buffer_create(npu, qk_pdi_size, AMDOSS_NPU_BUFFER_DEVICE, &qk_pdi_bo), "qk pdi") ||
      check_rc(amdoss_npu_buffer_create(npu, qk_insts_size, AMDOSS_NPU_BUFFER_DEVICE, &qk_inst), "qk inst") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &qk_cmd), "qk cmd") ||
      check_rc(amdoss_npu_buffer_create(npu, amdoss_test_npu_softmax_pdi_len, AMDOSS_NPU_BUFFER_DEVICE, &sm_pdi_bo), "sm pdi") ||
      check_rc(amdoss_npu_buffer_create(npu, amdoss_test_npu_softmax_insts_len, AMDOSS_NPU_BUFFER_DEVICE, &sm_inst), "sm inst") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &sm_cmd), "sm cmd") ||
      check_rc(amdoss_npu_buffer_create(npu, pv_pdi_size, AMDOSS_NPU_BUFFER_DEVICE, &pv_pdi_bo), "pv pdi") ||
      check_rc(amdoss_npu_buffer_create(npu, pv_insts_size, AMDOSS_NPU_BUFFER_DEVICE, &pv_inst), "pv inst") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &pv_cmd), "pv cmd") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &chain), "chain"))
    goto out;

  memcpy(amdoss_npu_buffer_map(qk_pdi_bo), qk_pdi, qk_pdi_size);
  memcpy(amdoss_npu_buffer_map(sm_pdi_bo), amdoss_test_npu_softmax_pdi, amdoss_test_npu_softmax_pdi_len);
  memcpy(amdoss_npu_buffer_map(pv_pdi_bo), pv_pdi, pv_pdi_size);

  /* Q and K: small integers divided by 16 (exact powers of two in bf16), so
   * scores are reproducible and stay in a range the bf16 softmax can represent.
   * This is the scaling role of the usual 1/sqrt(d_k) factor. V = identity, so
   * the PV output must equal P exactly. */
  uint16_t *qp = amdoss_npu_buffer_map(q);
  uint16_t *kp = amdoss_npu_buffer_map(k);
  uint16_t *vp = amdoss_npu_buffer_map(v);
  for (unsigned i = 0; i < M; ++i)
    for (unsigned j = 0; j < DK; ++j)
      qp[i * DK + j] = to_bf16((float)((int)((i * 17 + j * 31) % 9) - 4) / 16.0f);
  for (unsigned i = 0; i < DK; ++i)
    for (unsigned j = 0; j < N; ++j)
      kp[i * N + j] = to_bf16((float)((int)((i * 13 + j * 7) % 9) - 4) / 16.0f);
  memset(vp, 0, v_bytes);
  for (unsigned i = 0; i < N; ++i)
    vp[i * N + i] = to_bf16(1.0f);
  memset(amdoss_npu_buffer_map(s), 0xcd, s_bytes);
  memset(amdoss_npu_buffer_map(p), 0xcd, p_bytes);
  memset(amdoss_npu_buffer_map(o), 0xcd, o_bytes);

  if (check_rc(amdoss_npu_context_create(npu, COLUMNS, 0, &context), "context create"))
    goto out;
  struct amdoss_npu_cu cus[3] = {
    {.pdi = qk_pdi_bo, .function = 0},
    {.pdi = sm_pdi_bo, .function = 0},
    {.pdi = pv_pdi_bo, .function = 0},
  };
  if (check_rc(amdoss_npu_context_configure(npu, context, cus, 3), "configure three CUs"))
    goto out;

  if (check_rc(encode_gemm(qk_inst, qk_cmd, qk_insts, qk_insts_size, q, k, s,
                           q_bytes, k_bytes, s_bytes, 0), "encode QK") ||
      check_rc(encode_pair(sm_inst, sm_cmd, amdoss_test_npu_softmax_insts,
                           amdoss_test_npu_softmax_insts_len, s, p,
                           s_bytes, p_bytes, 1), "encode softmax") ||
      check_rc(encode_gemm(pv_inst, pv_cmd, pv_insts, pv_insts_size, p, v, o,
                           p_bytes, v_bytes, o_bytes, 2), "encode PV"))
    goto out;

  amdoss_npu_buffer *cmds[3] = {qk_cmd, sm_cmd, pv_cmd};
  if (check_rc(amdoss_npu_command_chain_build(chain, cmds, 3), "encode chain"))
    goto out;

  uint32_t argument_bos[8] = {
    amdoss_npu_buffer_handle(qk_inst), amdoss_npu_buffer_handle(sm_inst),
    amdoss_npu_buffer_handle(pv_inst),
    amdoss_npu_buffer_handle(q), amdoss_npu_buffer_handle(k),
    amdoss_npu_buffer_handle(s), amdoss_npu_buffer_handle(p),
    amdoss_npu_buffer_handle(v),
  };
  uint64_t seq = 0;
  if (check_rc(amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(chain),
                                 argument_bos, 8, &seq), "submit chain") ||
      check_rc(amdoss_npu_wait(npu, context, seq, 30000), "wait chain"))
    goto out;

  uint32_t state = 0;
  if (check_rc(amdoss_npu_command_state(chain, &state), "chain state"))
    goto out;
  if (state != 4) {
    fprintf(stderr, "chain finished in ERT state %u\n", state);
    goto out;
  }
  if (check_rc(amdoss_npu_buffer_sync(s, 1, 0, s_bytes), "sync S") ||
      check_rc(amdoss_npu_buffer_sync(p, 1, 0, p_bytes), "sync P") ||
      check_rc(amdoss_npu_buffer_sync(o, 1, 0, o_bytes), "sync O"))
    goto out;

  const uint16_t *sp = amdoss_npu_buffer_map(s);
  const uint16_t *pp = amdoss_npu_buffer_map(p);
  const uint16_t *op = amdoss_npu_buffer_map(o);

  /* (1) V = I means PV must reproduce P exactly. */
  for (unsigned i = 0; i < M * N; ++i) {
    if (op[i] != pp[i]) {
      fprintf(stderr, "PV output[%u] = 0x%04x, expected softmax 0x%04x\n",
              i, op[i], pp[i]);
      goto out;
    }
  }
  /* (2) softmax must match a scalar softmax of the on-device scores. */
  double worst = 0.0;
  for (unsigned i = 0; i < SOFT_ROWS; ++i) {
    double row[SOFT_COLS];
    for (unsigned j = 0; j < SOFT_COLS; ++j)
      row[j] = (double)from_bf16(sp[i * N + j]);
    double max = -1e30, sum = 0.0;
    for (unsigned j = 0; j < SOFT_COLS; ++j)
      if (row[j] > max) max = row[j];
    for (unsigned j = 0; j < SOFT_COLS; ++j)
      sum += exp(row[j] - max);
    for (unsigned j = 0; j < SOFT_COLS; ++j) {
      double ref = exp(row[j] - max) / sum;
      double got = from_bf16(pp[i * N + j]);
      double err = fabs(got - ref);
      if (err > worst) worst = err;
      if (err > 5e-3) {
        fprintf(stderr, "softmax[%u,%u] = %.6g, expected %.6g\n", i, j, got, ref);
        goto out;
      }
    }
  }
  /* (3) the scores themselves must match the float Q K reference. The design
   * accumulates the K=2048 reduction in bf16 partial sums, which a host model
   * of tile-wise bf16 rounding puts near 6% relative error, so allow 8%. */
  double score_worst = 0.0;
  for (unsigned i = 0; i < M; ++i) {
    for (unsigned j = 0; j < N; ++j) {
      double ref = 0.0;
      for (unsigned p2 = 0; p2 < DK; ++p2)
        ref += (double)from_bf16(qp[i * DK + p2]) * (double)from_bf16(kp[p2 * N + j]);
      double got = from_bf16(sp[i * N + j]);
      double rel = fabs(got - ref) / (1.0 + fabs(ref));
      if (rel > score_worst) score_worst = rel;
      if (rel > 0.08) {
        fprintf(stderr, "score[%u,%u] = %.6g, expected %.6g (rel %.4g)\n",
                i, j, got, ref, rel);
        goto out;
      }
    }
  }
  printf("PASS: full attention block (QK GEMM, softmax, PV GEMM) ran as one "
         "ERT_CMD_CHAIN job on one NPU context (softmax max abs err %.4g, score "
         "max rel err %.4g)\n", worst, score_worst);
  result = 0;

out:
  free(amdoss_test_npu_softmax_pdi);
  free(amdoss_test_npu_softmax_insts);
  if (context)
    amdoss_npu_context_destroy(npu, context);
  amdoss_npu_buffer_destroy(chain);
  amdoss_npu_buffer_destroy(pv_cmd); amdoss_npu_buffer_destroy(pv_inst); amdoss_npu_buffer_destroy(pv_pdi_bo);
  amdoss_npu_buffer_destroy(sm_cmd); amdoss_npu_buffer_destroy(sm_inst); amdoss_npu_buffer_destroy(sm_pdi_bo);
  amdoss_npu_buffer_destroy(qk_cmd); amdoss_npu_buffer_destroy(qk_inst); amdoss_npu_buffer_destroy(qk_pdi_bo);
  amdoss_npu_buffer_destroy(o); amdoss_npu_buffer_destroy(v); amdoss_npu_buffer_destroy(p);
  amdoss_npu_buffer_destroy(s); amdoss_npu_buffer_destroy(k); amdoss_npu_buffer_destroy(q);
  if (npu)
    amdoss_npu_close(npu);
  free(qk_pdi); free(qk_insts); free(pv_pdi); free(pv_insts);
  return result;
}

