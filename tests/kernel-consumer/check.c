/* Check the consumer's kernels. argv[1] is the GPU code object built by
 * amdoss_add_gpu_kernel(), argv[2] is the one built by amdoss_compile_kernel();
 * the NPU images are embedded through consumer_kernel.h and consumer_cc_npu.h. */
#include "consumer_kernel.h"
#include "consumer_cc_npu.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { \
  if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
    return 1; \
  } \
} while (0)

static int check_elf(const char *path)
{
  unsigned char ehdr[64];
  FILE *f = fopen(path, "rb");
  CHECK(f != NULL);
  size_t got = fread(ehdr, 1, sizeof(ehdr), f);
  fclose(f);
  CHECK(got == sizeof(ehdr));
  CHECK(memcmp(ehdr, "\x7f" "ELF", 4) == 0);
  CHECK(ehdr[4] == 2);                        /* ELFCLASS64 */
  CHECK(ehdr[7] == 64);                       /* ELFOSABI_AMDGPU_HSA */
  CHECK((ehdr[18] | ehdr[19] << 8) == 224);   /* EM_AMDGPU */
  return 0;
}

int main(int argc, char **argv)
{
  CHECK(argc == 3);
  if (check_elf(argv[1])) return 1;
  if (check_elf(argv[2])) return 1;

  CHECK(consumer_test_PDI_SIZE > 16u);
  CHECK(consumer_test_INSTS_SIZE > 0u && consumer_test_INSTS_SIZE % 4u == 0u);
  CHECK(sizeof(consumer_test_pdi) == consumer_test_PDI_SIZE);
  CHECK(sizeof(consumer_test_insts) == consumer_test_INSTS_SIZE);

  CHECK(consumer_cc_npu_PDI_SIZE > 64u);
  CHECK(consumer_cc_npu_INSTS_SIZE > 0u && consumer_cc_npu_INSTS_SIZE % 4u == 0u);
  CHECK(sizeof(consumer_cc_npu_pdi) == consumer_cc_npu_PDI_SIZE);
  CHECK(sizeof(consumer_cc_npu_insts) == consumer_cc_npu_INSTS_SIZE);
  printf("PASS: installed amdoss built GPU + NPU images via amdoss_add_* and amdoss_compile_kernel\n");
  return 0;
}
