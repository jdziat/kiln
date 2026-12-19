/* SPDX-License-Identifier: MIT */
/* Run the scratch-spilling kernel through KFD. The render-node launcher must
 * reject this kernel because it cannot program scratch; the AQL queue gives it
 * a scratch descriptor and every output proves the private array round-trip. */
#include "amdoss/gpu.h"
#include "amdoss/kfd.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { COUNT = 256, GROUP = 64, SEED = 3 };

static int read_file(const char *path, void **out, size_t *out_size) {
  FILE *file = fopen(path, "rb");
  if (!file) return -errno;
  if (fseek(file, 0, SEEK_END)) { fclose(file); return -EIO; }
  long size = ftell(file);
  if (size <= 0 || fseek(file, 0, SEEK_SET)) { fclose(file); return -EIO; }
  void *data = malloc((size_t)size);
  if (!data) { fclose(file); return -ENOMEM; }
  if (fread(data, 1, (size_t)size, file) != (size_t)size) { free(data); fclose(file); return -EIO; }
  fclose(file);
  *out = data;
  *out_size = (size_t)size;
  return 0;
}

/* tests/kernels/scratch.cl with the same seed, evaluated on the CPU. */
static uint32_t expected(uint32_t i) {
  uint32_t tmp[64] = {0};
  for (uint32_t k = 0; k < 64; ++k) tmp[(k * SEED + i) & 63u] = k + i;
  uint32_t sum = 0;
  for (uint32_t k = 0; k < 64; ++k) sum += tmp[(k * 7u + SEED) & 63u];
  return sum;
}

int main(int argc, char **argv) {
  if (argc != 2) { fprintf(stderr, "usage: %s scratch.co\n", argv[0]); return 2; }
  amdoss_gpu *gpu = NULL;
  amdoss_kfd *kfd = NULL;
  amdoss_kfd_queue *queue = NULL;
  amdoss_kfd_buffer *kernarg = NULL;
  amdoss_gpu_code_object *object = NULL;
  amdoss_gpu_buffer *c = NULL;
  void *image = NULL;
  size_t image_size = 0;
  int result = 1;

  int r = amdoss_gpu_open(NULL, &gpu);
  if (r == -ENOENT || r == -EACCES || r == -ENODEV) return 77;
  if (r) goto out;
  r = amdoss_kfd_open(NULL, amdoss_gpu_fd(gpu), &kfd);
  if (r == -ENOENT || r == -EACCES || r == -ENODEV) { result = 77; goto out; }
  if (r) goto out;
  if ((r = read_file(argv[1], &image, &image_size))) goto out;
  if ((r = amdoss_gpu_code_object_load(gpu, image, image_size, &object))) {
    if (r == -ENOTSUP) result = 77;
    goto out;
  }
  int index = amdoss_gpu_code_object_find_kernel(object, "scratch");
  if (index < 0) { r = index; goto out; }
  struct amdoss_gpu_kernel_info info;
  if ((r = amdoss_gpu_code_object_kernel_info(object, index, &info))) goto out;
  if (!info.private_segment_size) { r = -EINVAL; goto out; }

  if ((r = amdoss_gpu_buffer_alloc(gpu, (COUNT + 1) * sizeof(uint32_t), AMDOSS_GPU_HEAP_GTT, &c))) goto out;
  void *map = NULL;
  if ((r = amdoss_gpu_buffer_map(c, &map))) goto out;
  memset(map, 0xcd, (COUNT + 1) * sizeof(uint32_t));
  if ((r = amdoss_gpu_buffer_unmap(c))) goto out;

  uint32_t n = COUNT, seed = SEED;
  struct amdoss_gpu_kernel_arg_value values[] = {{.buffer = c}, {.data = &n}, {.data = &seed}};
  if ((r = amdoss_kfd_buffer_alloc(kfd, info.kernarg_size, &kernarg))) goto out;
  void *kernarg_map = amdoss_kfd_buffer_map(kernarg);
  if (!kernarg_map) { r = -ENOMEM; goto out; }
  if ((r = amdoss_gpu_kernel_pack_kernarg(object, index, values, 3, kernarg_map,
                                          amdoss_kfd_buffer_size(kernarg)))) goto out;
  if ((r = amdoss_kfd_queue_create(kfd, 64, &queue))) goto out;
  struct amdoss_kfd_dispatch dispatch = {
      .kernel_object = amdoss_gpu_code_object_kernel_descriptor(object, index),
      .kernarg_address = amdoss_kfd_buffer_address(kernarg),
      .grid = {COUNT, 1, 1},
      .block = {GROUP, 1, 1},
      .private_segment_size = info.private_segment_size,
      .group_segment_size = info.group_segment_size};
  if ((r = amdoss_kfd_dispatch(queue, &dispatch))) goto out;

  if ((r = amdoss_gpu_buffer_map(c, &map))) goto out;
  const uint32_t *words = map;
  for (uint32_t i = 0; i < COUNT; ++i) {
    if (words[i] != expected(i)) {
      fprintf(stderr, "c[%u] = %#x, want %#x\n", i, words[i], expected(i));
      r = -EIO;
      break;
    }
  }
  if (words[COUNT] != 0xcdcdcdcdu) {
    fprintf(stderr, "kernel wrote past c[%u]\n", (unsigned)(COUNT - 1));
    r = -EIO;
  }
  int unmap = amdoss_gpu_buffer_unmap(c);
  if (!r) r = unmap;
  if (r) goto out;
  printf("PASS: KFD AQL scratch kernel used %u private bytes per work-item\n",
         info.private_segment_size);
  result = 0;

out:
  if (result == 1 && r) fprintf(stderr, "gpu kfd scratch failed: %s\n", strerror(-r));
  amdoss_kfd_queue_destroy(queue);
  amdoss_kfd_buffer_free(kernarg);
  amdoss_kfd_close(kfd);
  amdoss_gpu_buffer_free(c);
  amdoss_gpu_code_object_free(object);
  free(image);
  amdoss_gpu_close(gpu);
  return result;
}

