/* Check the consumer's kernels. argv[1] is the GPU code object built by
 * amdoss_add_gpu_kernel(); the NPU image is embedded by amdoss_add_npu_kernel()
 * through consumer_kernel.h. */
#include "consumer_kernel.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { \
  if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
    return 1; \
  } \
} while (0)

int main(int argc, char **argv)
{
  unsigned char ehdr[64];
  CHECK(argc == 2);
  FILE *f = fopen(argv[1], "rb");
  CHECK(f != NULL);
  size_t got = fread(ehdr, 1, sizeof(ehdr), f);
  fclose(f);
  CHECK(got == sizeof(ehdr));
  CHECK(memcmp(ehdr, "\x7f" "ELF", 4) == 0);
  CHECK(ehdr[4] == 2);                        /* ELFCLASS64 */
  CHECK(ehdr[7] == 64);                       /* ELFOSABI_AMDGPU_HSA */
  CHECK((ehdr[18] | ehdr[19] << 8) == 224);   /* EM_AMDGPU */

  CHECK(consumer_test_PDI_SIZE > 16u);
  CHECK(consumer_test_INSTS_SIZE > 0u && consumer_test_INSTS_SIZE % 4u == 0u);
  CHECK(sizeof(consumer_test_pdi) == consumer_test_PDI_SIZE);
  CHECK(sizeof(consumer_test_insts) == consumer_test_INSTS_SIZE);
  printf("PASS: installed amdoss built a GPU code object and an NPU image\n");
  return 0;
}
