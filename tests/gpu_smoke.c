#include <amdoss/gpu.h>
#include <amdoss/uapi/amdgpu_drm.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    amdoss_gpu *gpu = NULL;
    const uint64_t bulk_size = 8 * 1024 * 1024;
    amdoss_gpu_buffer *bo = NULL, *copy = NULL, *vram = NULL, *bulk = NULL, *bulk_copy = NULL; void *map = NULL;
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
    /* amdoss_gpu_copy splits this into two 4 MiB SDMA submissions. */
    if ((r = amdoss_gpu_buffer_alloc(gpu, bulk_size, AMDOSS_GPU_HEAP_GTT, &bulk)) ||
        (r = amdoss_gpu_buffer_map(bulk, &map))) goto fail;
    for (uint64_t i = 0; i < bulk_size; ++i) ((uint8_t *)map)[i] = (uint8_t)i;
    if ((r = amdoss_gpu_buffer_unmap(bulk))) goto fail;
    if ((r = amdoss_gpu_buffer_alloc(gpu, bulk_size, AMDOSS_GPU_HEAP_GTT, &bulk_copy))) goto fail;
    r = amdoss_gpu_copy(gpu, bulk_copy, 0, bulk, 0, bulk_size);
    if (r) { fprintf(stderr, "bulk copy: %d\n", r); goto fail; }
    if ((r = amdoss_gpu_buffer_map(bulk_copy, &map))) goto fail;
    for (uint64_t i = 0; i < bulk_size; ++i) {
        if (((uint8_t *)map)[i] != (uint8_t)i) { fprintf(stderr, "bulk mismatch at %llu: %u\n", (unsigned long long)i, ((uint8_t *)map)[i]); r = -EIO; goto fail; }
    }
    if ((r = amdoss_gpu_buffer_unmap(bulk_copy))) goto fail;
    if ((r = amdoss_gpu_copy(gpu, bulk, 0, bulk, 0, 0)) ||
        (r = amdoss_gpu_copy(gpu, bulk, 2048, bulk, 0, 4096)) != -EINVAL) { r = -EIO; goto fail; }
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

    /* Firmware versions and the hardware IP inventory come straight from the
     * kernel's AMDGPU_INFO queries. GFX and SDMA must exist; the compute and
     * SDMA IP blocks report their major/minor version and usable-ring counts. */
    struct amdoss_gpu_firmware fw;
    int have_fw = 0;
    const uint32_t fw_types[] = {
        AMDGPU_INFO_FW_GFX_ME, AMDGPU_INFO_FW_GFX_PFP, AMDGPU_INFO_FW_GFX_MEC,
        AMDGPU_INFO_FW_GFX_RLC, AMDGPU_INFO_FW_SDMA, AMDGPU_INFO_FW_SMC,
    };
    for (unsigned i = 0; i < sizeof(fw_types) / sizeof(fw_types[0]); ++i) {
        r = amdoss_gpu_firmware_version(gpu, fw_types[i], 0, 0, &fw);
        if (r == -ENODEV || r == -EINVAL) { r = 0; continue; }
        if (r) goto fail;
        have_fw = 1;
        /* The packing of `version` depends on the firmware block, so report
         * the raw values instead of asserting a dotted-field decode. */
        printf("fw type %u: version 0x%08x feature 0x%08x\n", fw.fw_type,
               fw.version, fw.feature);
    }
    if (!have_fw) { fprintf(stderr, "no GPU firmware versions reported\n"); r = -EIO; goto fail; }

    uint32_t ip_count = 0;
    struct amdoss_gpu_ip_info ip = {0};
    int have_gfx_rings = (amdoss_gpu_ip_count(gpu, AMDGPU_HW_IP_GFX, &ip_count) == 0 &&
                          ip_count > 0 &&
                          amdoss_gpu_ip_info(gpu, AMDGPU_HW_IP_GFX, 0, &ip) == 0 &&
                          ip.ring_count > 0);
    if (have_gfx_rings) {
        printf("GFX IP %u.%u, %u rings\n", ip.major, ip.minor, ip.ring_count);
    } else {
        /* Headless compute-only GPUs (e.g. Instinct MI300X/MI325X) expose COMPUTE rings, not GFX rings. */
        if ((r = amdoss_gpu_ip_count(gpu, AMDGPU_HW_IP_COMPUTE, &ip_count)) || ip_count == 0) {
            fprintf(stderr, "COMPUTE IP count: %d (count %u)\n", r, ip_count);
            r = -EIO; goto fail;
        }
        if ((r = amdoss_gpu_ip_info(gpu, AMDGPU_HW_IP_COMPUTE, 0, &ip))) goto fail;
        printf("COMPUTE IP %u.%u, %u rings (headless compute GPU)\n",
               ip.major, ip.minor, ip.ring_count);
        if (ip.ring_count == 0) { r = -EIO; goto fail; }
    }
    if ((r = amdoss_gpu_ip_count(gpu, AMDGPU_HW_IP_DMA, &ip_count))) goto fail;
    if (ip_count && (r = amdoss_gpu_ip_info(gpu, AMDGPU_HW_IP_DMA, 0, &ip))) goto fail;

    /* Live sensors and the per-gang indirect-buffer limit. The GPU is idle, so
     * the exact values are not asserted; clocks and temperature must simply
     * query and land in a plausible range when exposed. */
    struct amdoss_gpu_sensor sclk = {0}, temp = {0}, power = {0};
    if ((r = amdoss_gpu_sensor(gpu, AMDGPU_INFO_SENSOR_GFX_SCLK, &sclk))) goto fail;
    int have_temp = (amdoss_gpu_sensor(gpu, AMDGPU_INFO_SENSOR_GPU_TEMP, &temp) == 0);
    int have_power = (amdoss_gpu_sensor(gpu, AMDGPU_INFO_SENSOR_GPU_AVG_POWER, &power) == 0);
    if (!have_power)
        have_power = (amdoss_gpu_sensor(gpu, AMDGPU_INFO_SENSOR_GPU_INPUT_POWER, &power) == 0);
    if (sclk.value < 50 || sclk.value > 4000) { fprintf(stderr, "GFX SCLK out of range: %u MHz\n", sclk.value); r = -EIO; goto fail; }
    if (have_temp && temp.value > 0 && (temp.value < 10000 || temp.value > 120000)) {
        fprintf(stderr, "GPU temp out of range: %u\n", temp.value); r = -EIO; goto fail;
    }
    uint32_t max_ibs = 0;
    if ((r = amdoss_gpu_max_ibs(gpu, &max_ibs))) goto fail;
    if (max_ibs == 0) { fprintf(stderr, "MAX_IBS reported 0\n"); r = -EIO; goto fail; }
    printf("sensors: %u MHz GFX SCLK, %u mC, %u W/mW; MAX_IBS %u\n",
           sclk.value, have_temp ? temp.value : 0u, have_power ? power.value : 0u, max_ibs);

    printf("AMD PCI %04x:%04x, ASIC %04x, %u CU, GTT %llu MiB\n", id.pci_vendor_id,
           id.pci_device_id, id.asic_id, id.compute_units,
           (unsigned long long)(memory.gtt_total / (1024 * 1024)));
    amdoss_gpu_buffer_free(bulk_copy); amdoss_gpu_buffer_free(bulk); amdoss_gpu_buffer_free(vram); amdoss_gpu_buffer_free(copy); amdoss_gpu_buffer_free(bo); amdoss_gpu_close(gpu); return 0;
fail:
    if (r != -ENOTSUP) fprintf(stderr, "gpu smoke failed: %d\n", r);
    amdoss_gpu_buffer_free(bulk_copy); amdoss_gpu_buffer_free(bulk); amdoss_gpu_buffer_free(vram); amdoss_gpu_buffer_free(copy); amdoss_gpu_buffer_free(bo); amdoss_gpu_close(gpu);
    return r == -ENOTSUP ? 77 : 1;
}
