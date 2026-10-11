/* SPDX-License-Identifier: MIT */
#include "../src/npu.c"
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)
int main(void)
{
  uint32_t command_words[32], args[] = {3, 0, 0x89abcdef, 0x01234567, 42};
  amdoss_npu npu = {0};
  amdoss_npu_buffer command = {.npu = &npu, .type = AMDOSS_NPU_BUFFER_COMMAND,
    .size = sizeof(command_words), .map = command_words};
  amdoss_npu_buffer instruction = {.npu = &npu, .type = AMDOSS_NPU_BUFFER_DEVICE,
    .size = 80, .address = UINT64_C(0x1234567889abcdef)};
  CHECK(amdoss_npu_command_build_npu(NULL, &instruction, 0, args, 5) == -EINVAL);
  CHECK(amdoss_npu_command_build_npu(&command, &instruction, 32, args, 5) == -EINVAL);
  CHECK(amdoss_npu_command_build_npu(&command, &instruction, 0, NULL, 1) == -EINVAL);
  CHECK(!amdoss_npu_command_build_npu(&command, &instruction, 7, args, 5));
  CHECK(command_words[0] == (1u | (10u << 12) | (20u << 23) | (3u << 28)));
  CHECK(command_words[1] == (1u << 7));
  CHECK(command_words[2] == 0x89abcdef && command_words[3] == 0x12345678);
  CHECK(command_words[4] == 80 && command_words[5] == 0);
  CHECK(!memcmp(command_words + 6, args, sizeof(args)));
  command.size = 8;
  CHECK(amdoss_npu_command_build_npu(&command, &instruction, 0, args, 5) == -E2BIG);
  return 0;
}
