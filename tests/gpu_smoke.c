#include <amdoss/gpu.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    amdoss_gpu *gpu = NULL;
    amdoss_gpu_buffer *bo = NULL, *copy = NULL, *vram = NULL; void *map = NULL;
    int r = amdoss_gpu_open(NULL, &gpu);
    if (r) {
        fprintf(stderr, "amdoss_gpu_open: %d\n", r);
        return r == -ENOENT || r == -EACCES || r == -ENODEV ? 77 : 1;
    }
    struct amdoss_gpu_identity id;
    struct amdoss_gpu_memory memory;
    if ((r = amdoss_gpu_get_identity(gpu, &id)) || (r = amdoss_gpu_get_memory(gpu, &memory))) goto fail;
    if ((r = amdoss_gpu_buffer_alloc(gpu, 4096, AMDOSS_GPU_HEAP_GTT, &bo)) ||
        (r = amdoss_gpu_buffer_map(bo, &map))) goto fail;
    memset(map, 0xa5, 4096);
    if ((r = amdoss_gpu_buffer_unmap(bo))) goto fail;
    if ((r = amdoss_gpu_buffer_map(bo, &map))) goto fail;
    for (unsigned i = 0; i < 4096; ++i) {
        if (((uint8_t *)map)[i] != 0xa5) { r = -EIO; goto fail; }
    }
    if ((r = amdoss_gpu_buffer_unmap(bo))) goto fail;
    if (amdoss_gpu_sdma_copy(gpu, bo, 4096, bo, 0, 1) != -EINVAL) { r = -EIO; goto fail; }
    if ((r = amdoss_gpu_buffer_alloc(gpu, 4096, AMDOSS_GPU_HEAP_GTT, &copy)) ||
        (r = amdoss_gpu_sdma_copy(gpu, copy, 0, bo, 0, 4096)) ||
        (r = amdoss_gpu_buffer_map(copy, &map))) goto fail;
    for (unsigned i = 0; i < 4096; ++i) {
        if (((uint8_t *)map)[i] != 0xa5) { r = -EIO; goto fail; }
    }
    if ((r = amdoss_gpu_buffer_unmap(copy))) goto fail;
    /* Exercise SDMA across the CPU-visible GTT and the APU's VRAM domain. */
    if ((r = amdoss_gpu_buffer_map(copy, &map))) goto fail;
    memset(map, 0xcd, 4096);
    if ((r = amdoss_gpu_buffer_unmap(copy))) goto fail;
    if ((r = amdoss_gpu_buffer_alloc(gpu, 4096, AMDOSS_GPU_HEAP_VRAM, &vram)) ||
        (r = amdoss_gpu_sdma_copy(gpu, vram, 0, bo, 0, 4096)) ||
        (r = amdoss_gpu_sdma_copy(gpu, copy, 0, vram, 0, 4096)) ||
        (r = amdoss_gpu_buffer_map(copy, &map))) goto fail;
    for (unsigned i = 0; i < 4096; ++i) {
        if (((uint8_t *)map)[i] != 0xa5) { r = -EIO; goto fail; }
    }
    if ((r = amdoss_gpu_buffer_unmap(copy))) goto fail;
    printf("AMD PCI %04x:%04x, ASIC %04x, %u CU, GTT %llu MiB\n", id.pci_vendor_id,
           id.pci_device_id, id.asic_id, id.compute_units,
           (unsigned long long)(memory.gtt_total / (1024 * 1024)));
    amdoss_gpu_buffer_free(vram); amdoss_gpu_buffer_free(copy); amdoss_gpu_buffer_free(bo); amdoss_gpu_close(gpu); return 0;
fail:
    fprintf(stderr, "gpu smoke failed: %d\n", r);
    amdoss_gpu_buffer_free(vram); amdoss_gpu_buffer_free(copy); amdoss_gpu_buffer_free(bo); amdoss_gpu_close(gpu); return 1;
}
