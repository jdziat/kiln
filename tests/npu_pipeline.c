/* SPDX-License-Identifier: MIT */
/* Submit two independent RoPE commands on one NPU context before waiting on
 * either fence. This exercises command pipelining: the driver must hand out
 * distinct sequence numbers, both commands must reach ERT state 4, and each
 * output must reflect only its own input buffers. */
#include "amdoss/npu.h"
#include "npu_fixture_file.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROWS 128u
#define COLS 1024u
#define COLUMNS 8u
#define COMMANDS 2u

#define CHECK(x) do { \
  if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
    return 1; \
  } \
} while (0)

struct slot {
  amdoss_npu_buffer *x, *lut, *y, *instruction, *command;
  uint64_t sequence;
  uint16_t input[ROWS * COLS];
  uint16_t expected[ROWS * COLS];
};

static int check_rc(int rc, const char *what)
{
  if (!rc)
    return 0;
  fprintf(stderr, "%s: %s\n", what, strerror(-rc));
  return 1;
}

static float trunc_bf16(float value)
{
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  bits &= 0xffff0000u;
  float truncated;
  memcpy(&truncated, &bits, sizeof(truncated));
  return truncated;
}

static float from_bf16(uint16_t bits)
{
  uint32_t wide = (uint32_t)bits << 16;
  float value;
  memcpy(&value, &wide, sizeof(value));
  return value;
}

static uint16_t to_bf16_bits(float value)
{
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  return (uint16_t)((bits & 0xffff0000u) >> 16);
}

int main(void)
{
  size_t pdi_size = 0, insts_size = 0;
  uint8_t *pdi_data = amdoss_test_read_named_fixture("npu_rope_bf16.pdi", &pdi_size);
  uint8_t *insts = amdoss_test_read_named_fixture("npu_rope_bf16.insts.bin", &insts_size);
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL;
  struct slot slots[COMMANDS];
  uint32_t context = 0;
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
               "pdi buffer"))
    goto out;
  memcpy(amdoss_npu_buffer_map(pdi), pdi_data, pdi_size);
  if (check_rc(amdoss_npu_context_create(npu, COLUMNS, 0, &context), "context create"))
    goto out;
  struct amdoss_npu_cu cu = {.pdi = pdi, .function = 0};
  if (check_rc(amdoss_npu_context_configure(npu, context, &cu, 1), "configure CU"))
    goto out;

  for (unsigned s = 0; s < COMMANDS; ++s) {
    struct slot *slot = &slots[s];
    memset(slot, 0, sizeof(*slot));
    if (check_rc(amdoss_npu_buffer_create(npu, insts_size, AMDOSS_NPU_BUFFER_DEVICE,
                                          &slot->instruction), "instruction buffer") ||
        check_rc(amdoss_npu_buffer_create(npu, ROWS * COLS * 2, AMDOSS_NPU_BUFFER_SHMEM,
                                          &slot->x), "input buffer") ||
        check_rc(amdoss_npu_buffer_create(npu, ROWS * COLS * 2, AMDOSS_NPU_BUFFER_SHMEM,
                                          &slot->lut), "lut buffer") ||
        check_rc(amdoss_npu_buffer_create(npu, ROWS * COLS * 2, AMDOSS_NPU_BUFFER_SHMEM,
                                          &slot->y), "output buffer") ||
        check_rc(amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_COMMAND,
                                          &slot->command), "command buffer"))
      goto out;
  }

  for (unsigned s = 0; s < COMMANDS; ++s) {
    struct slot *slot = &slots[s];
    memcpy(amdoss_npu_buffer_map(slot->instruction), insts, insts_size);
  }

  for (unsigned s = 0; s < COMMANDS; ++s) {
    struct slot *slot = &slots[s];
    const unsigned cols = COLS;
    static const float cos_table[16] = {
      1.0f, 0.99609375f, 0.984375f, 0.96484375f, 0.9375f, 0.90234375f,
      0.859375f, 0.80859375f, 0.75f, 0.68359375f, 0.609375f, 0.52734375f,
      0.4375f, 0.33984375f, 0.234375f, 0.12109375f };
    static const float sin_table[16] = {
      0.0f, 0.0625f, 0.125f, 0.1875f, 0.25f, 0.3125f, 0.37109375f, 0.4296875f,
      0.484375f, 0.5390625f, 0.58984375f, 0.63671875f, 0.6796875f, 0.71875f,
      0.75f, 0.77734375f };
    for (unsigned i = 0; i < ROWS; ++i) {
      for (unsigned j = 0; j < cols; ++j) {
        float x = (float)((int)(((s + 1) * (i * 37 + j * 101)) % 129) - 64) / 64.0f;
        slot->input[i * cols + j] = to_bf16_bits(x);
      }
    }
    for (unsigned i = 0; i < ROWS; ++i) {
      for (unsigned j = 0; j < cols; j += 2) {
        unsigned p = ((j / 2) + s) % 16;
        uint16_t co = to_bf16_bits(cos_table[p]);
        uint16_t si = to_bf16_bits(sin_table[p]);
        float xe = from_bf16(slot->input[i * cols + j]);
        float xo = from_bf16(slot->input[i * cols + j + 1]);
        float cof = from_bf16(co);
        float sif = from_bf16(si);
        slot->expected[i * cols + j] = to_bf16_bits(trunc_bf16(trunc_bf16(xe * cof) - trunc_bf16(xo * sif)));
        slot->expected[i * cols + j + 1] = to_bf16_bits(trunc_bf16(trunc_bf16(xe * sif) + trunc_bf16(xo * cof)));
      }
    }
    /* Stage the packed inputs plus LUT built from the exact cos/sin tables. */
    uint16_t *x_map = amdoss_npu_buffer_map(slot->x);
    uint16_t *lut_map = amdoss_npu_buffer_map(slot->lut);
    uint16_t *y_map = amdoss_npu_buffer_map(slot->y);
    memcpy(x_map, slot->input, sizeof(slot->input));
    for (unsigned i = 0; i < ROWS; ++i) {
      for (unsigned j = 0; j < cols; j += 2) {
        unsigned p = ((j / 2) + s) % 16;
        lut_map[i * cols + j] = to_bf16_bits(cos_table[p]);
        lut_map[i * cols + j + 1] = to_bf16_bits(sin_table[p]);
      }
    }
    memset(y_map, 0xcd, ROWS * COLS * 2);
  }

  for (unsigned s = 0; s < COMMANDS; ++s) {
    struct slot *slot = &slots[s];
    uint32_t *words = amdoss_npu_buffer_map(slot->instruction);
    size_t word_count = insts_size / 4;
    uint64_t addresses[3] = {
      (uint64_t)(uintptr_t)amdoss_npu_buffer_map(slot->x),
      (uint64_t)(uintptr_t)amdoss_npu_buffer_map(slot->lut),
      (uint64_t)(uintptr_t)amdoss_npu_buffer_map(slot->y),
    };
    if (check_rc(amdoss_npu_transaction_resolve_ddr_patches(
                   words, &word_count, addresses, 3, UINT64_C(0x80000000)),
                 "resolve DDR patches"))
      goto out;
    if (check_rc(amdoss_npu_buffer_sync(slot->x, 0, 0, ROWS * COLS * 2), "sync input") ||
        check_rc(amdoss_npu_buffer_sync(slot->lut, 0, 0, ROWS * COLS * 2), "sync lut") ||
        check_rc(amdoss_npu_buffer_sync(slot->y, 0, 0, ROWS * COLS * 2), "sync output"))
      goto out;
    if (check_rc(amdoss_npu_buffer_sync(slot->instruction, 0, 0,
                                        word_count * sizeof(uint32_t)),
                 "sync instruction"))
      goto out;
    uint64_t instruction_address = amdoss_npu_buffer_device_address(slot->instruction);
    uint32_t registers[5 + 6];
    registers[0] = 3;
    registers[1] = 0;
    registers[2] = (uint32_t)instruction_address;
    registers[3] = (uint32_t)(instruction_address >> 32);
    registers[4] = (uint32_t)word_count;
    for (int i = 0; i < 3; ++i) {
      registers[5 + i * 2] = (uint32_t)addresses[i];
      registers[6 + i * 2] = (uint32_t)(addresses[i] >> 32);
    }
    if (check_rc(amdoss_npu_command_build_npu(slot->command, slot->instruction, 0,
                                              registers, 11), "encode command"))
      goto out;
  }

  for (unsigned s = 0; s < COMMANDS; ++s) {
    struct slot *slot = &slots[s];
    uint32_t argument_bos[4] = {
      amdoss_npu_buffer_handle(slot->instruction),
      amdoss_npu_buffer_handle(slot->x),
      amdoss_npu_buffer_handle(slot->lut),
      amdoss_npu_buffer_handle(slot->y),
    };
    if (check_rc(amdoss_npu_submit(npu, context, amdoss_npu_buffer_handle(slot->command),
                                   argument_bos, 4, &slot->sequence), "submit"))
      goto out;
  }
  if (slots[0].sequence == slots[1].sequence) {
    fprintf(stderr, "both commands got the same sequence number %llu\n",
            (unsigned long long)slots[0].sequence);
    goto out;
  }

  for (unsigned s = 0; s < COMMANDS; ++s) {
    struct slot *slot = &slots[s];
    if (check_rc(amdoss_npu_wait(npu, context, slot->sequence, 60000), "wait"))
      goto out;
    uint32_t state = 0;
    if (check_rc(amdoss_npu_command_state(slot->command, &state), "command state"))
      goto out;
    if (state != 4) {
      fprintf(stderr, "command %u failed with ERT state %u\n", s, state);
      goto out;
    }
    if (check_rc(amdoss_npu_buffer_sync(slot->y, 1, 0, ROWS * COLS * 2), "sync output"))
      goto out;
    const uint16_t *output = amdoss_npu_buffer_map(slot->y);
    for (size_t i = 0; i < ROWS * COLS; ++i) {
      float got = from_bf16(output[i]);
      float want = from_bf16(slot->expected[i]);
      if (fabsf(got - want) > 0.25f) {
        fprintf(stderr, "command %u output[%zu] = %.6f, expected %.6f\n", s, i,
                got, want);
        goto out;
      }
    }
  }
  printf("PASS: %u pipelined RoPE commands completed on one NPU context "
         "with distinct sequence numbers\n", COMMANDS);
  result = 0;

out:
  if (npu) {
    if (context)
      amdoss_npu_context_destroy(npu, context);
    for (unsigned s = 0; s < COMMANDS; ++s) {
      amdoss_npu_buffer_destroy(slots[s].command);
      amdoss_npu_buffer_destroy(slots[s].y);
      amdoss_npu_buffer_destroy(slots[s].lut);
      amdoss_npu_buffer_destroy(slots[s].x);
      amdoss_npu_buffer_destroy(slots[s].instruction);
    }
    amdoss_npu_buffer_destroy(pdi);
    amdoss_npu_close(npu);
  }
  free(insts);
  free(pdi_data);
  return result;
}
