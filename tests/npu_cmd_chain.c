/* SPDX-License-Identifier: MIT */
/* Submit three vector_scalar_add commands as one ERT_CMD_CHAIN. Each stage
 * reads the buffer the previous stage wrote (A -> B -> C -> D), so D equals
 * A + 3 only if the firmware ran every stage, in order, from one submission.
 * The chain is a single job: one sequence number, one fence, one ERT state. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT 1024u
#define STAGES 3u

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
  amdoss_npu_buffer *pdi = NULL, *chain = NULL;
  amdoss_npu_buffer *data[STAGES + 1] = {0};
  amdoss_npu_buffer *instruction[STAGES] = {0}, *command[STAGES] = {0};
  uint32_t context = 0;
  uint32_t values[COUNT];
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

  if (check_rc(amdoss_npu_buffer_create(npu, pdi_size, AMDOSS_NPU_BUFFER_DEVICE, &pdi),
               "pdi buffer") ||
      check_rc(amdoss_npu_context_create(npu, 1, 0, &context), "context create"))
    goto out;
  memcpy(amdoss_npu_buffer_map(pdi), pdi_data, pdi_size);
  struct amdoss_npu_cu cu = {.pdi = pdi, .function = 0};
  if (check_rc(amdoss_npu_context_configure(npu, context, &cu, 1), "configure CU"))
    goto out;

  for (unsigned s = 0; s <= STAGES; ++s) {
    if (check_rc(amdoss_npu_buffer_create(npu, COUNT * sizeof(uint32_t),
                                          AMDOSS_NPU_BUFFER_SHMEM, &data[s]), "data buffer"))
      goto out;
    memset(amdoss_npu_buffer_map(data[s]), 0xcd, COUNT * sizeof(uint32_t));
  }
  uint32_t *input = amdoss_npu_buffer_map(data[0]);
  for (unsigned i = 0; i < COUNT; ++i)
    input[i] = values[i] = (uint32_t)((int)((i * 53) % 4001) - 2000);
  for (unsigned s = 0; s <= STAGES; ++s)
    if (check_rc(amdoss_npu_buffer_sync(data[s], 0, 0, COUNT * sizeof(uint32_t)), "sync data"))
      goto out;

  for (unsigned s = 0; s < STAGES; ++s) {
    if (check_rc(amdoss_npu_buffer_create(npu, insts_size, AMDOSS_NPU_BUFFER_DEVICE,
                                          &instruction[s]), "instruction buffer") ||
        check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &command[s]),
                 "command buffer"))
      goto out;
    uint32_t *words = amdoss_npu_buffer_map(instruction[s]);
    memcpy(words, insts, insts_size);
    size_t word_count = insts_size / 4;
    uint64_t addresses[2] = {
      amdoss_npu_buffer_device_address(data[s]),
      amdoss_npu_buffer_device_address(data[s + 1]),
    };
    if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                   words, &word_count, addresses, 2, UINT64_C(0x80000000)),
                 "resolve DDR patches") ||
        check_rc(amdoss_npu_buffer_sync(instruction[s], 0, 0, word_count * sizeof(uint32_t)),
                 "sync instruction"))
      goto out;
    uint64_t instruction_address = amdoss_npu_buffer_device_address(instruction[s]);
    uint32_t registers[9] = {
      3, 0, (uint32_t)instruction_address, (uint32_t)(instruction_address >> 32),
      (uint32_t)word_count,
      (uint32_t)addresses[0], (uint32_t)(addresses[0] >> 32),
      (uint32_t)addresses[1], (uint32_t)(addresses[1] >> 32),
    };
    if (check_rc(amdoss_npu_command_build_npu(command[s], instruction[s], 0, registers, 9),
                 "encode stage"))
      goto out;
  }

  if (check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND, &chain),
               "chain buffer"))
    goto out;
  /* A one-command chain is rejected: a plain submit already covers it. */
  if (amdoss_npu_command_chain_build(chain, command, 1) != -EINVAL) {
    fprintf(stderr, "single-command chain was not rejected\n");
    goto out;
  }
  if (check_rc(amdoss_npu_command_chain_build(chain, command, STAGES), "encode chain"))
    goto out;

  /* The kernel pins argument BOs for the job's lifetime; the chained command
   * BOs are looked up by handle from the chain payload. */
  uint32_t argument_bos[2 * STAGES + 1];
  size_t nargs = 0;
  for (unsigned s = 0; s < STAGES; ++s)
    argument_bos[nargs++] = amdoss_npu_buffer_handle(instruction[s]);
  for (unsigned s = 0; s <= STAGES; ++s)
    argument_bos[nargs++] = amdoss_npu_buffer_handle(data[s]);
  uint64_t sequence = 0;
  if (check_rc(amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(chain),
                                 argument_bos, nargs, &sequence), "submit chain") ||
      check_rc(amdoss_npu_wait(npu, context, sequence, 30000), "wait chain"))
    goto out;
  uint32_t state = 0;
  if (check_rc(amdoss_npu_command_state(chain, &state), "chain state"))
    goto out;
  if (state != 4) {
    const uint32_t *packet = amdoss_npu_buffer_map(chain);
    fprintf(stderr, "chain finished in ERT state %u (error_index %u)\n", state, packet[3]);
    goto out;
  }

  for (unsigned s = 1; s <= STAGES; ++s) {
    if (check_rc(amdoss_npu_buffer_sync(data[s], 1, 0, COUNT * sizeof(uint32_t)),
                 "sync result"))
      goto out;
    const uint32_t *out = amdoss_npu_buffer_map(data[s]);
    for (unsigned i = 0; i < COUNT; ++i) {
      if (out[i] != values[i] + s) {
        fprintf(stderr, "stage %u output[%u] = %u, expected %u\n", s, i, out[i],
                values[i] + s);
        goto out;
      }
    }
  }
  printf("PASS: %u NPU commands ran in order from one ERT_CMD_CHAIN submission "
         "(sequence %llu, %u elements)\n", STAGES, (unsigned long long)sequence, COUNT);
  result = 0;

out:
  if (npu) {
    if (context)
      amdoss_npu_context_destroy(npu, context);
    amdoss_npu_buffer_destroy(chain);
    for (unsigned s = 0; s < STAGES; ++s) {
      amdoss_npu_buffer_destroy(command[s]);
      amdoss_npu_buffer_destroy(instruction[s]);
    }
    for (unsigned s = 0; s <= STAGES; ++s)
      amdoss_npu_buffer_destroy(data[s]);
    amdoss_npu_buffer_destroy(pdi);
    amdoss_npu_close(npu);
  }
  free(insts);
  free(pdi_data);
  return result;
}

