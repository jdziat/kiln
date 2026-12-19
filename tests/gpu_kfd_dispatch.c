/* SPDX-License-Identifier: MIT */
/* Run a compiled AMDHSA kernel through a KFD AQL queue. The code object and
 * data buffers come from the render-node allocator, the kernarg segment comes
 * from KFD, and every result is checked on the CPU. */
#include "amdoss/gpu.h"
#include "amdoss/kfd.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { COUNT = 100003, GROUP = 64 };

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

static int fill(amdoss_gpu_buffer *buffer, uint32_t seed) {
  void *map = NULL;
  int r = amdoss_gpu_buffer_map(buffer, &map);
  if (r) return r;
  uint32_t *words = map;
  for (uint32_t i = 0; i < COUNT + 1; ++i) words[i] = seed ? i * seed + 7u : 0xcdcdcdcdu;
  return amdoss_gpu_buffer_unmap(buffer);
}

int main(int argc, char **argv) {
  if (argc != 2) { fprintf(stderr, "usage: %s vadd.co\n", argv[0]); return 2; }
  amdoss_gpu *gpu = NULL;
  amdoss_kfd *kfd = NULL;
  amdoss_kfd_queue *queue = NULL;
  amdoss_kfd_buffer *kernarg = NULL;
  amdoss_gpu_code_object *object = NULL;
  amdoss_gpu_buffer *a = NULL, *b = NULL, *c = NULL;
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
  int index = amdoss_gpu_code_object_find_kernel(object, "vadd");
  if (index < 0) { r = index; goto out; }
  struct amdoss_gpu_kernel_info info;
  if ((r = amdoss_gpu_code_object_kernel_info(object, index, &info))) goto out;

  uint64_t bytes = (uint64_t)(COUNT + 1) * sizeof(uint32_t);
  if ((r = amdoss_gpu_buffer_alloc(gpu, bytes, AMDOSS_GPU_HEAP_GTT, &a)) ||
      (r = amdoss_gpu_buffer_alloc(gpu, bytes, AMDOSS_GPU_HEAP_GTT, &b)) ||
      (r = amdoss_gpu_buffer_alloc(gpu, bytes, AMDOSS_GPU_HEAP_GTT, &c)) ||
      (r = fill(a, 3)) || (r = fill(b, 5)) || (r = fill(c, 0))) goto out;

  uint32_t count = COUNT;
  struct amdoss_gpu_kernel_arg_value values[] = {{.buffer = a}, {.buffer = b}, {.buffer = c}, {.data = &count}};
  if ((r = amdoss_kfd_buffer_alloc(kfd, info.kernarg_size, &kernarg))) goto out;
  void *kernarg_map = amdoss_kfd_buffer_map(kernarg);
  if (!kernarg_map) { r = -ENOMEM; goto out; }
  if ((r = amdoss_gpu_kernel_pack_kernarg(object, index, values, 4, kernarg_map,
                                          amdoss_kfd_buffer_size(kernarg)))) goto out;
  if ((r = amdoss_kfd_queue_create(kfd, 64, &queue))) goto out;

  uint32_t groups = (COUNT + GROUP - 1) / GROUP;
  struct amdoss_kfd_dispatch dispatch = {
      .kernel_object = amdoss_gpu_code_object_kernel_descriptor(object, index),
      .kernarg_address = amdoss_kfd_buffer_address(kernarg),
      .grid = {groups * GROUP, 1, 1},
      .block = {GROUP, 1, 1},
      .private_segment_size = info.private_segment_size,
      .group_segment_size = info.group_segment_size};
  if ((r = amdoss_kfd_dispatch(queue, &dispatch))) goto out;

  void *map = NULL;
  if ((r = amdoss_gpu_buffer_map(c, &map))) goto out;
  const uint32_t *out = map;
  for (uint32_t i = 0; i < COUNT; ++i) {
    uint32_t want = i * 8u + 14u;
    if (out[i] != want) {
      fprintf(stderr, "c[%u] = %#x, want %#x\n", i, out[i], want);
      r = -EIO;
      break;
    }
  }
  /* The grid is rounded up to whole workgroups; vadd.cl guards i < n, so the
   * word past the last element must be untouched. */
  if (out[COUNT] != 0xcdcdcdcdu) {
    fprintf(stderr, "kernel wrote past c[%u]\n", (unsigned)(COUNT - 1));
    r = -EIO;
  }
  int unmap = amdoss_gpu_buffer_unmap(c);
  if (!r) r = unmap;
  if (r) goto out;
  printf("PASS: KFD AQL dispatch ran '%s' over %u elements\n", info.name, (unsigned)COUNT);
  result = 0;

out:
  if (result == 1 && r) fprintf(stderr, "gpu kfd dispatch failed: %s\n", strerror(-r));
  amdoss_kfd_queue_destroy(queue);
  amdoss_kfd_buffer_free(kernarg);
  amdoss_kfd_close(kfd);
  amdoss_gpu_buffer_free(c);
  amdoss_gpu_buffer_free(b);
  amdoss_gpu_buffer_free(a);
  amdoss_gpu_code_object_free(object);
  free(image);
  amdoss_gpu_close(gpu);
  return result;
}

