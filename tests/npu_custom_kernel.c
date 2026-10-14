/* SPDX-License-Identifier: MIT */
/* Hardware test for the in-repo kernel toolchain: assemble a custom AIE2P core
 * program, pack its CDOs into a PDI, lower the runtime sequence to an NPU
 * instruction stream, load the result on the NPU and check the arithmetic.
 *
 * Unlike the other NPU tests, the image here is not a checked-in fixture.
 * amdoss_add_npu_kernel built it at build time from a placed design and core
 * assembly with only the in-repo tools, and embedded the bytes in the header
 * named by KERNEL_HEADER. KERNEL_SYMBOL is its embed prefix and KERNEL_EXPECT
 * the function the core computes, so each image is checked against its own
 * arithmetic and no vendor image can pass:
 *   add3:       tests/aie2p/vector_scalar_add3.s, input + 3 (vendor adds 1)
 *   square7:    tests/aie2p/square_plus7.s, written from scratch, input^2 + 7
 *
 * With KERNEL_BF16 defined each 32-bit word holds two bf16 lanes and
 * KERNEL_EXPECT is a float expression of x. The core rounds its fp32
 * result to bf16 to nearest even, as the reference does, so outputs must
 * match exactly. */
#include "amdoss/npu.h"
#include KERNEL_HEADER

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT 1024u
#define NPU_TIMEOUT_MS 30000u
#define JOIN2(a, b) a##b
#define JOIN(a, b) JOIN2(a, b)
#define IMAGE(suffix) JOIN(KERNEL_SYMBOL, suffix)
#define TEXT2(x) #x
#define TEXT(x) TEXT2(x)

#ifdef KERNEL_BF16
static float bf16_to_float(uint16_t h)
{
  uint32_t bits = (uint32_t)h << 16;
  float f;
  memcpy(&f, &bits, sizeof f);
  return f;
}

/* Round to nearest even; the inputs and references stay finite. */
static uint16_t float_to_bf16(float f)
{
  uint32_t bits;
  memcpy(&bits, &f, sizeof bits);
  return (uint16_t)((bits + 0x7fffu + ((bits >> 16) & 1u)) >> 16);
}

static uint16_t expect_lane(uint16_t lane)
{
  float x = bf16_to_float(lane);
  return float_to_bf16(KERNEL_EXPECT);
}

/* Small multiples of 1/8 are exact in bf16 and keep x*x + x exact in fp32. */
static uint32_t make_input(unsigned i)
{
  uint16_t lo = float_to_bf16((float)((int)((i * 37u) % 61u) - 30) / 8.0f);
  uint16_t hi = float_to_bf16((float)((int)((i * 11u) % 53u) - 26) / 4.0f);
  return (uint32_t)lo | (uint32_t)hi << 16;
}

static uint32_t expect(uint32_t word)
{
  return (uint32_t)expect_lane((uint16_t)word) | (uint32_t)expect_lane((uint16_t)(word >> 16)) << 16;
}

static int output_matches(uint32_t got, uint32_t want)
{
  return got == want;
}
#else
static uint32_t make_input(unsigned i)
{
  return (uint32_t)((int32_t)((i * 37u) % 2001u) - 1000);
}

static uint32_t expect(uint32_t x)
{
  return KERNEL_EXPECT;
}

static int output_matches(uint32_t got, uint32_t want)
{
  return got == want;
}
#endif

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

int main(void)
{
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL, *instruction = NULL, *command = NULL;
  amdoss_npu_buffer *input = NULL, *output = NULL;
  uint32_t context = 0, state = 0;
  uint64_t sequence = 0;
  int result = 1;
  uint32_t reference[COUNT];

  int rc = amdoss_npu_open(&npu, NULL);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMDXDNA accelerator (%s)\n", strerror(-rc));
    return 77;
  }
  if (check_rc(rc, "open"))
    return 1;

  if (check_rc(amdoss_npu_buffer_create(npu, IMAGE(_PDI_SIZE),
                                        AMDOSS_NPU_BUFFER_DEVICE, &pdi), "pdi") ||
      check_rc(amdoss_npu_buffer_create(npu, IMAGE(_INSTS_SIZE),
                                        AMDOSS_NPU_BUFFER_DEVICE, &instruction), "insts") ||
      check_rc(amdoss_npu_buffer_create(npu, COUNT * sizeof(uint32_t),
                                        AMDOSS_NPU_BUFFER_SHMEM, &input), "input") ||
      check_rc(amdoss_npu_buffer_create(npu, COUNT * sizeof(uint32_t),
                                        AMDOSS_NPU_BUFFER_SHMEM, &output), "output") ||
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

  uint32_t *in = amdoss_npu_buffer_map(input);
  uint32_t *out = amdoss_npu_buffer_map(output);
  for (unsigned i = 0; i < COUNT; ++i) {
    in[i] = make_input(i);
    reference[i] = expect(in[i]);
  }
  memset(out, 0xcd, COUNT * sizeof(uint32_t));

  uint64_t addresses[2] = {
    (uint64_t)(uintptr_t)in,
    (uint64_t)(uintptr_t)out,
  };
  if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                   stream, &stream_words, addresses, 2, UINT64_C(0x80000000)),
               "ddr patches"))
    goto done;

  if (check_rc(amdoss_npu_buffer_sync(input, 0, 0, COUNT * sizeof(uint32_t)), "sync input") ||
      check_rc(amdoss_npu_buffer_sync(output, 0, 0, COUNT * sizeof(uint32_t)), "sync output") ||
      check_rc(amdoss_npu_buffer_sync(instruction, 0, 0, stream_words * sizeof(uint32_t)),
               "sync insts"))
    goto done;

  uint64_t insts_addr = amdoss_npu_buffer_device_address(instruction);
  uint32_t registers[9] = {
    3, 0,
    (uint32_t)insts_addr, (uint32_t)(insts_addr >> 32), (uint32_t)stream_words,
    (uint32_t)addresses[0], (uint32_t)(addresses[0] >> 32),
    (uint32_t)addresses[1], (uint32_t)(addresses[1] >> 32),
  };
  if (check_rc(amdoss_npu_command_build_npu(command, instruction, 0, registers, 9), "encode"))
    goto done;

  uint32_t handles[3] = {
    amdoss_npu_buffer_handle(instruction),
    amdoss_npu_buffer_handle(input),
    amdoss_npu_buffer_handle(output),
  };
  if (check_rc(amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(command),
                                 handles, 3, &sequence), "submit"))
    goto done;
  if (check_rc(amdoss_npu_wait(npu, context, sequence, NPU_TIMEOUT_MS), "wait"))
    goto done;
  if (check_rc(amdoss_npu_command_state(command, &state), "state"))
    goto done;
  CHECK(state == 4);

  if (check_rc(amdoss_npu_buffer_sync(output, 1, 0, COUNT * sizeof(uint32_t)), "read back"))
    goto done;

  unsigned wrong = 0;
  for (unsigned i = 0; i < COUNT; ++i) {
    if (!output_matches(out[i], reference[i]) && wrong++ < 8)
      fprintf(stderr, "output[%u] = 0x%08x, expected 0x%08x (input 0x%08x)\n",
              i, out[i], reference[i], in[i]);
  }
  if (wrong) {
    fprintf(stderr, "%u of %u outputs wrong\n", wrong, COUNT);
    goto done;
  }

  printf("PASS: %s, built in-repo, ran on the NPU (%u outputs, x -> %s)\n",
         KERNEL_SOURCE, COUNT, TEXT(KERNEL_EXPECT));
  result = 0;

done:
  if (context)
    amdoss_npu_context_destroy(npu, context);
  amdoss_npu_buffer_destroy(command);
  amdoss_npu_buffer_destroy(output);
  amdoss_npu_buffer_destroy(input);
  amdoss_npu_buffer_destroy(instruction);
  amdoss_npu_buffer_destroy(pdi);
  amdoss_npu_close(npu);
  return result;
}

