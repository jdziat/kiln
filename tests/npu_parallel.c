/* SPDX-License-Identifier: MIT */
/* Run two independent single-column vector_scalar_add jobs on two NPU contexts
 * at the same time. This exercises concurrent hardware contexts on disjoint
 * tiles: both jobs must complete, and each output must equal only its own
 * input plus one. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

  if (check_rc(amdoss_npu_buffer_create(npu, pdi_size, AMDOSS_NPU_BUFFER_DEVICE, &pdi),
               "pdi buffer"))
    goto out;
  memcpy(amdoss_npu_buffer_map(pdi), pdi_data, pdi_size);

  for (unsigned j = 0; j < CONTEXTS; ++j) {
    struct job *job = &jobs[j];
    /* Pin the two single-column contexts to different start columns so they
     * are placed on disjoint tiles instead of both defaulting to column 0. */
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
