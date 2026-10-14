/* SPDX-License-Identifier: MIT */
/* Killing a context must not poison the device. This test runs the known
 * SwiGLU hang, which the firmware ends as ERT state 8 (NORESPONSE), tears that
 * context down, then runs a good vector-add on a fresh context and requires
 * ERT state 4 with correct output. It is opt-in because it hangs a hardware
 * queue for several seconds on purpose. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT 1024u

static int check_rc(int rc, const char *what)
{
  if (!rc)
    return 0;
  fprintf(stderr, "%s: %s\n", what, strerror(-rc));
  return 1;
}

/* A device object, a PDI, an instruction stream and its argument buffers. */
struct pass {
  amdoss_npu_buffer *pdi, *instruction, *command;
  amdoss_npu_buffer *arguments[3];
  uint32_t context, state;
  uint64_t addresses[3];
};

static void pass_destroy(amdoss_npu *npu, struct pass *p)
{
  if (p->context)
    amdoss_npu_context_destroy(npu, p->context);
  for (unsigned i = 0; i < 3; ++i)
    amdoss_npu_buffer_destroy(p->arguments[i]);
  amdoss_npu_buffer_destroy(p->command);
  amdoss_npu_buffer_destroy(p->instruction);
  amdoss_npu_buffer_destroy(p->pdi);
  memset(p, 0, sizeof(*p));
}

static int pass_setup(amdoss_npu *npu, struct pass *p,
                      const uint8_t *pdi, size_t pdi_size,
                      const uint8_t *insts, size_t insts_size, uint32_t columns)
{
  if (check_rc(amdoss_npu_buffer_create(npu, pdi_size, AMDOSS_NPU_BUFFER_DEVICE,
                                        &p->pdi), "pdi buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, insts_size, AMDOSS_NPU_BUFFER_DEVICE,
                                        &p->instruction), "instruction buffer") ||
      check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND,
                                        &p->command), "command buffer") ||
      check_rc(amdoss_npu_context_create(npu, columns, 0, &p->context), "context create"))
    return 1;
  memcpy(amdoss_npu_buffer_map(p->pdi), pdi, pdi_size);
  memcpy(amdoss_npu_buffer_map(p->instruction), insts, insts_size);
  struct amdoss_npu_cu cu = {.pdi = p->pdi, .function = 0};
  return check_rc(amdoss_npu_context_configure(npu, p->context, &cu, 1), "configure CU");
}

/* Create argument buffer i, seed it (or 0xcd), and record its device address. */
static int pass_argument(amdoss_npu *npu, struct pass *p, unsigned i,
                         size_t size, const void *initial)
{
  if (check_rc(amdoss_npu_buffer_create(npu, size, AMDOSS_NPU_BUFFER_SHMEM,
                                        &p->arguments[i]), "argument buffer"))
    return 1;
  uint8_t *map = amdoss_npu_buffer_map(p->arguments[i]);
  if (initial)
    memcpy(map, initial, size);
  else
    memset(map, 0xcd, size);
  p->addresses[i] = (uint64_t)(uintptr_t)map;
  return 0;
}

/* Patch, synchronize, encode and submit the pass, then wait for its fence. */
static int pass_submit(amdoss_npu *npu, struct pass *p, unsigned arguments,
                       size_t insts_size, const size_t *sizes)
{
  uint32_t *words = amdoss_npu_buffer_map(p->instruction);
  size_t word_count = insts_size / 4;
  if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                 words, &word_count, p->addresses, arguments, UINT64_C(0x80000000)),
               "resolve DDR patches"))
    return 1;
  for (unsigned i = 0; i < arguments; ++i)
    if (check_rc(amdoss_npu_buffer_sync(p->arguments[i], 0, 0, sizes[i]), "sync argument"))
      return 1;
  if (check_rc(amdoss_npu_buffer_sync(p->instruction, 0, 0, word_count * sizeof(uint32_t)),
               "sync instruction"))
    return 1;

  uint32_t registers[5 + 6];
  uint64_t address = amdoss_npu_buffer_device_address(p->instruction);
  registers[0] = 3;
  registers[1] = 0;
  registers[2] = (uint32_t)address;
  registers[3] = (uint32_t)(address >> 32);
  registers[4] = (uint32_t)word_count;
  for (unsigned i = 0; i < arguments; ++i) {
    registers[5 + i * 2] = (uint32_t)p->addresses[i];
    registers[6 + i * 2] = (uint32_t)(p->addresses[i] >> 32);
  }
  if (check_rc(amdoss_npu_command_build_npu(p->command, p->instruction, 0, registers,
                                            5 + 2 * arguments), "encode command"))
    return 1;
  uint32_t argument_bos[4];
  argument_bos[0] = amdoss_npu_buffer_handle(p->instruction);
  for (unsigned i = 0; i < arguments; ++i)
    argument_bos[1 + i] = amdoss_npu_buffer_handle(p->arguments[i]);
  uint64_t sequence = 0;
  if (check_rc(amdoss_npu_submit(npu, p->context, amdoss_npu_buffer_handle(p->command),
                                 argument_bos, 1 + arguments, &sequence), "submit") ||
      check_rc(amdoss_npu_wait(npu, p->context, sequence, 30000), "wait"))
    return 1;
  return check_rc(amdoss_npu_command_state(p->command, &p->state), "command state");
}

int main(void)
{
  size_t hang_pdi_size = 0, hang_insts_size = 0, add_pdi_size = 0, add_insts_size = 0;
  uint8_t *hang_pdi = amdoss_test_read_named_fixture("npu_swiglu_hang.pdi", &hang_pdi_size);
  uint8_t *hang_insts = amdoss_test_read_named_fixture("npu_swiglu_hang.insts.bin", &hang_insts_size);
  uint8_t *add_pdi = amdoss_test_read_named_fixture("npu_vector_add.pdi", &add_pdi_size);
  uint8_t *add_insts = amdoss_test_read_named_fixture("npu_vector_add.insts.bin", &add_insts_size);
  amdoss_npu *npu = NULL;
  uint32_t *input = NULL;
  struct pass hang, add;
  int result = 1;

  memset(&hang, 0, sizeof(hang));
  memset(&add, 0, sizeof(add));
  int rc = amdoss_npu_open(&npu, NULL);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMDXDNA accelerator (%s)\n", strerror(-rc));
    result = 77;
    goto out;
  }
  if (check_rc(rc, "open"))
    goto out;

  if (!hang_pdi || !hang_insts || !add_pdi || !add_insts) {
    fprintf(stderr, "FAIL: fixture files not found (set AMDOSS_TEST_FIXTURES_DIR)\n");
    free(hang_pdi);
    free(hang_insts);
    free(add_pdi);
    free(add_insts);
    amdoss_npu_close(npu);
    return 1;
  }

  /* Pass 1: the SwiGLU design that the firmware aborts. */
  const size_t hang_sizes[3] = {22528, 45056, 22528};
  uint8_t *weights = calloc(1, hang_sizes[1]);
  if (!weights) {
    fprintf(stderr, "out of memory\n");
    goto out;
  }
  if (pass_setup(npu, &hang, hang_pdi, hang_pdi_size, hang_insts, hang_insts_size, 8) ||
      pass_argument(npu, &hang, 0, hang_sizes[0], weights) ||
      pass_argument(npu, &hang, 1, hang_sizes[1], weights) ||
      pass_argument(npu, &hang, 2, hang_sizes[2], NULL) ||
      pass_submit(npu, &hang, 3, hang_insts_size, hang_sizes)) {
    free(weights);
    goto out;
  }
  free(weights);
  if (hang.state != 8) {
    fprintf(stderr, "expected the SwiGLU design to hang with state 8, got %u\n",
            hang.state);
    goto out;
  }
  /* The aborted command should leave a cached firmware error. Report it; a
   * zeroed record is also acceptable on drivers that do not cache one. */
  struct amdoss_npu_async_error async_error = {0};
  if (check_rc(amdoss_npu_last_async_error(npu, &async_error), "last async error"))
    goto out;
  if (async_error.err_code) {
    printf("firmware error 0x%llx: num 0x%x driver %u severity %u module %u "
           "class %u ts %llu us\n",
           (unsigned long long)async_error.err_code,
           amdoss_npu_error_number(async_error.err_code),
           amdoss_npu_error_driver(async_error.err_code),
           amdoss_npu_error_severity(async_error.err_code),
           amdoss_npu_error_module(async_error.err_code),
           amdoss_npu_error_class(async_error.err_code),
           (unsigned long long)async_error.ts_us);
  } else {
    printf("no cached firmware error after the hang\n");
  }
  pass_destroy(npu, &hang);

  /* Pass 2: a fresh context must still execute correctly. */
  input = malloc(COUNT * sizeof(uint32_t));
  if (!input) {
    fprintf(stderr, "out of memory\n");
    goto out;
  }
  for (unsigned i = 0; i < COUNT; ++i)
    input[i] = (uint32_t)((int)(i * 37u % 2001u) - 1000);
  const size_t add_sizes[2] = {COUNT * sizeof(uint32_t), COUNT * sizeof(uint32_t)};
  if (pass_setup(npu, &add, add_pdi, add_pdi_size, add_insts, add_insts_size, 1) ||
      pass_argument(npu, &add, 0, add_sizes[0], input) ||
      pass_argument(npu, &add, 1, add_sizes[1], NULL) ||
      pass_submit(npu, &add, 2, add_insts_size, add_sizes))
    goto out;
  if (add.state != 4) {
    fprintf(stderr, "vector_add after the hang failed with ERT state %u\n", add.state);
    goto out;
  }
  if (check_rc(amdoss_npu_buffer_sync(add.arguments[1], 1, 0, add_sizes[1]), "sync output"))
    goto out;
  const uint32_t *output = amdoss_npu_buffer_map(add.arguments[1]);
  for (unsigned i = 0; i < COUNT; ++i) {
    if (output[i] != input[i] + 1u) {
      fprintf(stderr, "output[%u] = %u, expected %u\n", i, output[i], input[i] + 1u);
      goto out;
    }
  }
  printf("PASS: device recovered after an ERT NORESPONSE; vector_add completed "
         "with state 4\n");
  result = 0;

out:
  if (npu) {
    pass_destroy(npu, &add);
    pass_destroy(npu, &hang);
    amdoss_npu_close(npu);
  }
  free(input);
  free(add_insts);
  free(add_pdi);
  free(hang_insts);
  free(hang_pdi);
  return result;
}
