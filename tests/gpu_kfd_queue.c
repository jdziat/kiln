/* SPDX-License-Identifier: MIT */
/* Bring up the KFD compute path in kiln. This exercises the parts of the
 * amdkfd ABI the DRM render-node path (src/gpu.c) does not touch: binding the
 * process to the render node's VM, reading the four flat address-space
 * apertures, and creating a real userspace AQL compute queue on the MEC.
 *
 * The AQL queue is the reason this path exists: KFD assigns the process a
 * VMID and programs its private/scratch aperture (SH_MEM_BASES), which the PM4
 * command-submission path cannot do from userspace. A dispatch through this
 * queue is the follow-up work; this test pins the pieces that already work on
 * hardware (open, VM bind, aperture, queue create/destroy) so they cannot
 * regress, and reports the doorbell placement. */
#include "kiln/gpu.h"
#include "kiln/kfd.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int main(void) {
  kiln_gpu *gpu = NULL;
  kiln_kfd *kfd = NULL;
  kiln_kfd_queue *queue = NULL;
  kiln_kfd_buffer *buffer = NULL;
  int result = 1;

  int r = kiln_gpu_open(NULL, &gpu);
  if (r == -ENOENT || r == -EACCES || r == -ENODEV) {
    fprintf(stderr, "SKIP: no usable AMD GPU (%s)\n", strerror(-r));
    return 77;
  }
  if (r) { fprintf(stderr, "gpu open: %s\n", strerror(-r)); goto out; }

  r = kiln_kfd_open(NULL, kiln_gpu_fd(gpu), &kfd);
  if (r == -ENOENT || r == -EACCES || r == -ENODEV) {
    fprintf(stderr, "SKIP: no usable /dev/kfd (%s)\n", strerror(-r));
    result = 77;
    goto out;
  }
  if (r) { fprintf(stderr, "kfd open: %s\n", strerror(-r)); goto out; }

  struct kiln_kfd_aperture aperture;
  if ((r = kiln_kfd_aperture(kfd, &aperture))) {
    fprintf(stderr, "aperture: %s\n", strerror(-r));
    goto out;
  }
  /* The scratch aperture is the whole point: it is what makes private memory
   * reachable, and the kernel must have published a nonzero window. */
  if (!aperture.scratch_base || aperture.scratch_limit <= aperture.scratch_base) {
    fprintf(stderr, "KFD reported no scratch aperture\n");
    goto out;
  }

  /* A KFD allocation must land inside the GPUVM aperture the driver assigned. */
  if ((r = kiln_kfd_buffer_alloc(kfd, 4096, &buffer))) {
    fprintf(stderr, "kfd buffer alloc: %s\n", strerror(-r));
    goto out;
  }
  uint64_t address = kiln_kfd_buffer_address(buffer);
  void *mapping = kiln_kfd_buffer_map(buffer);
  if (!mapping || address < aperture.gpuvm_base || address > aperture.gpuvm_limit) {
    fprintf(stderr, "kfd buffer address %#llx outside GPUVM aperture\n",
            (unsigned long long)address);
    goto out;
  }
  memset(mapping, 0xa5, 4096);
  if (*(volatile uint8_t *)mapping != 0xa5) {
    fprintf(stderr, "kfd buffer is not CPU-visible\n");
    goto out;
  }

  if ((r = kiln_kfd_queue_create(kfd, 64, &queue))) {
    fprintf(stderr, "queue create: %s\n", strerror(-r));
    goto out;
  }

  printf("PASS: KFD AQL compute queue created on gpu_id %u "
         "(scratch %#llx-%#llx, GPUVM %#llx-%#llx, buffer %#llx)\n",
         kiln_kfd_gpu_id(kfd),
         (unsigned long long)aperture.scratch_base,
         (unsigned long long)aperture.scratch_limit,
         (unsigned long long)aperture.gpuvm_base,
         (unsigned long long)aperture.gpuvm_limit,
         (unsigned long long)address);
  result = 0;

out:
  kiln_kfd_queue_destroy(queue);
  kiln_kfd_buffer_free(buffer);
  kiln_kfd_close(kfd);
  kiln_gpu_close(gpu);
  return result;
}

