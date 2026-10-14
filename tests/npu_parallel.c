/* SPDX-License-Identifier: MIT */
/* Run two independent single-column vector_scalar_add jobs on two NPU contexts
 * at the same time. This exercises two concurrent hardware contexts: both jobs
 * must complete, and each output must equal only its own input plus one. The
 * contexts are created with distinct requested start columns, but the 2.23.0
 * aie2 scheduler ignores that hint and packs them onto one partition; the
 * driver's hardware-context query reports the real placement. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define COUNT 1024u
#define CONTEXTS 2u

#define CHECK(x) do { \
  if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
    return 1; \
  } \
} while (0)

struct job {
  amdoss_npu_buffer *input, *output, *instruction, *command;
  uint32_t context;
  uint64_t sequence;
  uint32_t values[COUNT];
};

static int check_rc(int rc, const char *what)
{
  if (!rc)
    return 0;
  fprintf(stderr, "%s: %s\n", what, strerror(-rc));
  return 1;
}

int main(void)
{
  size_t pdi_size = 0, insts_size = 0;
  uint8_t *pdi_data = amdoss_test_read_named_fixture("npu_vector_add.pdi", &pdi_size);
  uint8_t *insts = amdoss_test_read_named_fixture("npu_vector_add.insts.bin", &insts_size);
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL;
  struct job jobs[CONTEXTS];
  int result = 1;

  memset(jobs, 0, sizeof(jobs));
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

  if (check_rc(amdoss_npu_buffer_create(npu, pdi_size, AMDOSS_NPU_BUFFER_DEVICE, &pdi),
               "pdi buffer"))
    goto out;
  memcpy(amdoss_npu_buffer_map(pdi), pdi_data, pdi_size);

  for (unsigned j = 0; j < CONTEXTS; ++j) {
    struct job *job = &jobs[j];
    /* Request different start columns. This is only a hint on the aie2 path
     * (it is honored on aie4/ve2), so the query result, not this request, is
     * what the test verifies for placement. */
    if (check_rc(amdoss_npu_context_create_at(npu, 1, 4 * j, 0, &job->context),
                 "context create") ||
        check_rc(amdoss_npu_buffer_create(npu, insts_size, AMDOSS_NPU_BUFFER_DEVICE,
                                          &job->instruction), "instruction buffer") ||
        check_rc(amdoss_npu_buffer_create(npu, COUNT * sizeof(uint32_t),
                                          AMDOSS_NPU_BUFFER_SHMEM, &job->input), "input buffer") ||
        check_rc(amdoss_npu_buffer_create(npu, COUNT * sizeof(uint32_t),
                                          AMDOSS_NPU_BUFFER_SHMEM, &job->output), "output buffer") ||
        check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND,
                                          &job->command), "command buffer"))
      goto out;
    struct amdoss_npu_cu cu = {.pdi = pdi, .function = 0};
    if (check_rc(amdoss_npu_context_configure(npu, job->context, &cu, 1), "configure CU"))
      goto out;
    memcpy(amdoss_npu_buffer_map(job->instruction), insts, insts_size);
  }

  for (unsigned j = 0; j < CONTEXTS; ++j) {
    struct job *job = &jobs[j];
    uint32_t *input = amdoss_npu_buffer_map(job->input);
    uint32_t *output = amdoss_npu_buffer_map(job->output);
    for (unsigned i = 0; i < COUNT; ++i)
      input[i] = job->values[i] = (uint32_t)((int)((i * 37 + j * 101) % 2001) - 1000);
    memset(output, 0xcd, COUNT * sizeof(uint32_t));

    uint32_t *words = amdoss_npu_buffer_map(job->instruction);
    size_t word_count = insts_size / 4;
    uint64_t addresses[2] = {
      (uint64_t)(uintptr_t)input,
      (uint64_t)(uintptr_t)output,
    };
    if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                   words, &word_count, addresses, 2, UINT64_C(0x80000000)),
                 "resolve DDR patches"))
      goto out;
    if (check_rc(amdoss_npu_buffer_sync(job->input, 0, 0, COUNT * sizeof(uint32_t)),
                 "sync input") ||
        check_rc(amdoss_npu_buffer_sync(job->output, 0, 0, COUNT * sizeof(uint32_t)),
                 "sync output") ||
        check_rc(amdoss_npu_buffer_sync(job->instruction, 0, 0,
                                        word_count * sizeof(uint32_t)),
                 "sync instruction"))
      goto out;
    uint64_t instruction_address = amdoss_npu_buffer_device_address(job->instruction);
    uint32_t registers[5 + 4];
    registers[0] = 3;
    registers[1] = 0;
    registers[2] = (uint32_t)instruction_address;
    registers[3] = (uint32_t)(instruction_address >> 32);
    registers[4] = (uint32_t)word_count;
    registers[5] = (uint32_t)addresses[0];
    registers[6] = (uint32_t)(addresses[0] >> 32);
    registers[7] = (uint32_t)addresses[1];
    registers[8] = (uint32_t)(addresses[1] >> 32);
    if (check_rc(amdoss_npu_command_build_npu(job->command, job->instruction, 0,
                                              registers, 9), "encode command"))
      goto out;
  }

  /* Submit both jobs before waiting on either fence. */
  for (unsigned j = 0; j < CONTEXTS; ++j) {
    struct job *job = &jobs[j];
    uint32_t argument_bos[3] = {
      amdoss_npu_buffer_handle(job->instruction),
      amdoss_npu_buffer_handle(job->input),
      amdoss_npu_buffer_handle(job->output),
    };
    if (check_rc(amdoss_npu_submit(npu, job->context,
                                   amdoss_npu_buffer_handle(job->command),
                                   argument_bos, 3, &job->sequence), "submit"))
      goto out;
  }
  /* Sequence numbers are per-context on this ABI, so equal values across
   * contexts are expected and not a sign of a shared queue. */
  for (unsigned j = 0; j < CONTEXTS; ++j) {
    struct job *job = &jobs[j];
    if (check_rc(amdoss_npu_wait(npu, job->context, job->sequence, 30000), "wait"))
      goto out;
    uint32_t state = 0;
    if (check_rc(amdoss_npu_command_state(job->command, &state), "command state"))
      goto out;
    if (state != 4) {
      fprintf(stderr, "context %u command failed with ERT state %u\n", j, state);
      goto out;
    }
    if (check_rc(amdoss_npu_buffer_sync(job->output, 1, 0, COUNT * sizeof(uint32_t)),
                 "sync output"))
      goto out;
    const uint32_t *output = amdoss_npu_buffer_map(job->output);
    for (unsigned i = 0; i < COUNT; ++i) {
      if (output[i] != job->values[i] + 1u) {
        fprintf(stderr, "context %u output[%u] = %u, expected %u\n", j, i,
                output[i], job->values[i] + 1u);
        goto out;
      }
    }
  }
  printf("PASS: %u concurrent NPU contexts each completed their own "
         "vector_scalar_add job\n", CONTEXTS);

  /* Both contexts must show up in the driver's hardware-context query with
   * this process's pid and 1/1 submission/completion counters. Placement is
   * read back rather than assumed: the 2.23.0 aie2 scheduler ignores the
   * requested start column, and an undersized buffer reports -ENOSPC with the
   * required count. */
  size_t nctx = 0;
  if (check_rc(amdoss_npu_query_contexts(npu, NULL, &nctx), "query discover"))
    goto out;
  struct amdoss_npu_hwctx hwctx[16];
  if (nctx < CONTEXTS || nctx > 16) {
    fprintf(stderr, "query reported %zu hw contexts, expected %u..16\n", nctx, CONTEXTS);
    goto out;
  }
  size_t small = 1;
  struct amdoss_npu_hwctx one;
  int qrc = amdoss_npu_query_contexts(npu, &one, &small);
  if (qrc != -ENOSPC || small != nctx) {
    fprintf(stderr, "undersized query: rc=%d count=%zu want -%d/%zu\n", qrc, small,
            ENOSPC, nctx);
    goto out;
  }
  size_t got = nctx;
  if (check_rc(amdoss_npu_query_contexts(npu, hwctx, &got), "query"))
    goto out;
  int seen[CONTEXTS] = {0};
  for (size_t i = 0; i < got; ++i) {
    if (hwctx[i].pid != (int64_t)getpid())
      continue;
    for (unsigned j = 0; j < CONTEXTS; ++j)
      if (hwctx[i].context_id == jobs[j].context) {
        /* Each context submitted and completed exactly one command, so the
         * driver's per-context counters must be one. */
        if (hwctx[i].command_submissions != 1 || hwctx[i].command_completions != 1) {
          fprintf(stderr, "context %u counters sub=%llu comp=%llu, want 1/1\n",
                  jobs[j].context,
                  (unsigned long long)hwctx[i].command_submissions,
                  (unsigned long long)hwctx[i].command_completions);
          goto out;
        }
        if (hwctx[i].num_col < 1) {
          fprintf(stderr, "context %u reports num_col=%u\n", jobs[j].context,
                  hwctx[i].num_col);
          goto out;
        }
        seen[j] = 1;
      }
  }
  for (unsigned j = 0; j < CONTEXTS; ++j)
    if (!seen[j]) {
      fprintf(stderr, "context %u missing from hw-context query\n", jobs[j].context);
      goto out;
    }
  printf("hw-context query lists both contexts for pid %d with 1/1 "
         "submission/completion counters\n", (int)getpid());
  result = 0;

out:
  if (npu) {
    for (unsigned j = 0; j < CONTEXTS; ++j) {
      if (jobs[j].context)
        amdoss_npu_context_destroy(npu, jobs[j].context);
      amdoss_npu_buffer_destroy(jobs[j].command);
      amdoss_npu_buffer_destroy(jobs[j].output);
      amdoss_npu_buffer_destroy(jobs[j].input);
      amdoss_npu_buffer_destroy(jobs[j].instruction);
    }
    amdoss_npu_buffer_destroy(pdi);
    amdoss_npu_close(npu);
  }
  free(insts);
  free(pdi_data);
  return result;
}
