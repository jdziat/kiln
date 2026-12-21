/* SPDX-License-Identifier: MIT */
#include "../src/npu.c"
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)
int main(void)
{
  uint32_t chain_words[64];
  kiln_npu npu = {0};
  kiln_npu_buffer chain = {.npu = &npu, .type = KILN_NPU_BUFFER_COMMAND,
    .size = sizeof(chain_words), .map = chain_words};
  kiln_npu_buffer a = {.npu = &npu, .type = KILN_NPU_BUFFER_COMMAND, .handle = 0x11};
  kiln_npu_buffer b = {.npu = &npu, .type = KILN_NPU_BUFFER_COMMAND, .handle = 0x22};
  kiln_npu_buffer c = {.npu = &npu, .type = KILN_NPU_BUFFER_COMMAND, .handle = 0xffffffffu};
  kiln_npu_buffer d = {.npu = &npu, .type = KILN_NPU_BUFFER_COMMAND, .handle = 0x12345678u};
  kiln_npu_buffer *cmds[3] = {&a, &b, &c};

  CHECK(kiln_npu_command_chain_build(NULL, cmds, 3) == -EINVAL);
  CHECK(kiln_npu_command_chain_build(&chain, NULL, 3) == -EINVAL);
  /* A one-command chain is rejected: a plain submit already covers it. */
  CHECK(kiln_npu_command_chain_build(&chain, cmds, 1) == -EINVAL);
  kiln_npu_buffer *bad[2] = {&a, NULL};
  CHECK(kiln_npu_command_chain_build(&chain, bad, 2) == -EINVAL);
  kiln_npu_buffer shmem = {.npu = &npu, .type = KILN_NPU_BUFFER_SHMEM, .handle = 1};
  kiln_npu_buffer *wrong[2] = {&a, &shmem};
  CHECK(kiln_npu_command_chain_build(&chain, wrong, 2) == -EINVAL);
  kiln_npu other = {0};
  kiln_npu_buffer foreign = {.npu = &other, .type = KILN_NPU_BUFFER_COMMAND, .handle = 1};
  kiln_npu_buffer *cross[2] = {&a, &foreign};
  CHECK(kiln_npu_command_chain_build(&chain, cross, 2) == -EINVAL);

  CHECK(!kiln_npu_command_chain_build(&chain, cmds, 3));
  /* header: NEW, 12 payload words (6 fixed + 2*3 handles), opcode 19, type 0 */
  CHECK(chain_words[0] == (1u | (12u << 12) | (19u << 23)));
  CHECK(chain_words[1] == 3u && chain_words[2] == 0 && chain_words[3] == 0);
  CHECK(chain_words[4] == 0 && chain_words[5] == 0 && chain_words[6] == 0);
  CHECK(chain_words[7] == 0x11 && chain_words[8] == 0);
  CHECK(chain_words[9] == 0x22 && chain_words[10] == 0);
  CHECK(chain_words[11] == 0xffffffffu && chain_words[12] == 0);

  CHECK(!kiln_npu_command_chain_build(&chain, (kiln_npu_buffer *[]){&d, &d}, 2));
  CHECK(chain_words[1] == 2u && chain_words[0] == (1u | (10u << 12) | (19u << 23)));
  CHECK(chain_words[7] == 0x12345678u && chain_words[8] == 0);

  chain.size = 20; /* 5 words: smaller than the 7-word minimum */
  CHECK(kiln_npu_command_chain_build(&chain, cmds, 2) == -E2BIG);
  chain.size = sizeof(chain_words);

  size_t too_many = (0x7ffu - 6u) / 2u + 1u;
  kiln_npu_buffer **many = calloc(too_many, sizeof(*many));
  CHECK(many != NULL);
  for (size_t i = 0; i < too_many; ++i) many[i] = &a;
  CHECK(kiln_npu_command_chain_build(&chain, many, too_many) == -E2BIG);
  free(many);
  return 0;
}

