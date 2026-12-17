/* SPDX-License-Identifier: MIT */
/* amdoss-smi: unified, instant-startup AMD GPU + XDNA NPU system management
 * and telemetry CLI. Replaces separate rocm-smi and xrt-smi invocations with
 * a single zero-dependency C binary (human-readable table or --json). */
#include <amdoss/gpu.h>
#include <amdoss/kfd.h>
#include <amdoss/npu.h>
#include <amdoss/uapi/amdgpu_drm.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *power_mode_name(enum amdoss_npu_power_mode m) {
    switch (m) {
    case AMDOSS_NPU_POWER_DEFAULT: return "default";
    case AMDOSS_NPU_POWER_LOW:     return "low";
    case AMDOSS_NPU_POWER_MEDIUM:  return "medium";
    case AMDOSS_NPU_POWER_HIGH:    return "high";
    case AMDOSS_NPU_POWER_TURBO:   return "turbo";
    default:                       return "unknown";
    }
}

static void print_usage(const char *prog) {
    fprintf(stderr, "Usage: %s [--json] [--gpu NODE] [--npu NODE]\n", prog);
}

int main(int argc, char **argv) {
    int json = 0;
    const char *gpu_node = NULL;
    const char *npu_node = NULL;

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--json")) {
            json = 1;
        } else if (!strcmp(argv[i], "--gpu") && i + 1 < argc) {
            gpu_node = argv[++i];
        } else if (!strcmp(argv[i], "--npu") && i + 1 < argc) {
            npu_node = argv[++i];
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            print_usage(argv[0]);
            return 0;
        } else {
            print_usage(argv[0]);
            return 2;
        }
    }

    amdoss_gpu *gpu = NULL;
    amdoss_npu *npu = NULL;
    int has_gpu = (amdoss_gpu_open(gpu_node, &gpu) == 0);
    int has_npu = (amdoss_npu_open(&npu, npu_node) == 0);

    struct amdoss_gpu_identity gid = {0};
    struct amdoss_gpu_memory gmem = {0};
    struct amdoss_gpu_ip_info gcomp = {0}, gdma = {0};
    struct amdoss_gpu_sensor s_sclk = {0}, s_mclk = {0}, s_temp = {0}, s_load = {0}, s_pwr = {0};
    int have_sclk = 0, have_mclk = 0, have_temp = 0, have_load = 0, have_pwr = 0;
    int userq_compute = 0;
    uint32_t kfd_gpu_id = 0, kfd_gfx_ver = 0;

    if (has_gpu) {
        (void)amdoss_gpu_get_identity(gpu, &gid);
        (void)amdoss_gpu_get_memory(gpu, &gmem);
        (void)amdoss_gpu_ip_info(gpu, AMDGPU_HW_IP_COMPUTE, 0, &gcomp);
        (void)amdoss_gpu_ip_info(gpu, AMDGPU_HW_IP_DMA, 0, &gdma);
        (void)amdoss_gpu_user_queue_supported(gpu, AMDGPU_HW_IP_COMPUTE, &userq_compute);
        have_sclk = (amdoss_gpu_sensor(gpu, AMDGPU_INFO_SENSOR_GFX_SCLK, &s_sclk) == 0);
        have_mclk = (amdoss_gpu_sensor(gpu, AMDGPU_INFO_SENSOR_GFX_MCLK, &s_mclk) == 0);
        have_temp = (amdoss_gpu_sensor(gpu, AMDGPU_INFO_SENSOR_GPU_TEMP, &s_temp) == 0);
        have_load = (amdoss_gpu_sensor(gpu, AMDGPU_INFO_SENSOR_GPU_LOAD, &s_load) == 0);
        have_pwr = (amdoss_gpu_sensor(gpu, AMDGPU_INFO_SENSOR_GPU_AVG_POWER, &s_pwr) == 0);
        amdoss_kfd *kfd = NULL;
        if (amdoss_kfd_open(NULL, amdoss_gpu_fd(gpu), &kfd) == 0) {
            kfd_gpu_id = amdoss_kfd_gpu_id(kfd);
            kfd_gfx_ver = amdoss_kfd_gfx_version(kfd);
            amdoss_kfd_close(kfd);
        }
    }

    struct amdoss_npu_info ninfo = {0};
    struct amdoss_npu_clocks nclks = {0};
    struct amdoss_npu_aie_version naie = {0};
    struct amdoss_npu_hwctx ctxs[32];
    size_t nctx = 32;
    int have_nclks = 0, have_naie = 0, have_nctx = 0;

    if (has_npu) {
        (void)amdoss_npu_info(npu, &ninfo);
        have_nclks = (amdoss_npu_clocks(npu, &nclks) == 0);
        have_naie = (amdoss_npu_aie_version(npu, &naie) == 0);
        have_nctx = (amdoss_npu_query_contexts(npu, ctxs, &nctx) == 0);
        if (!have_nctx) nctx = 0;
    }

    if (json) {
        printf("{\n");
        if (has_gpu) {
            printf("  \"gpu\": {\n");
            printf("    \"pci_id\": \"%04x:%04x\",\n", gid.pci_vendor_id, gid.pci_device_id);
            printf("    \"drm_version\": \"%u.%u\",\n", gid.drm_major, gid.drm_minor);
            printf("    \"compute_units\": %u,\n", gid.compute_units);
            printf("    \"shader_engines\": %u,\n", gid.shader_engines);
            printf("    \"max_clock_mhz\": %" PRIu64 ",\n", gid.max_engine_clock_hz / UINT64_C(1000000));
            printf("    \"compute_ip\": \"%u.%u\",\n", gcomp.major, gcomp.minor);
            printf("    \"sdma_ip\": \"%u.%u\",\n", gdma.major, gdma.minor);
            printf("    \"userq_compute\": %s,\n", userq_compute ? "true" : "false");
            printf("    \"kfd_gpu_id\": %u,\n", kfd_gpu_id);
            printf("    \"gfx_target_version\": %u,\n", kfd_gfx_ver);
            printf("    \"vram_used_mb\": %" PRIu64 ",\n", gmem.vram_used >> 20);
            printf("    \"vram_total_mb\": %" PRIu64 ",\n", gmem.vram_total >> 20);
            printf("    \"gtt_used_mb\": %" PRIu64 ",\n", gmem.gtt_used >> 20);
            printf("    \"gtt_total_mb\": %" PRIu64 ",\n", gmem.gtt_total >> 20);
            printf("    \"sclk_mhz\": %u,\n", have_sclk ? s_sclk.value : 0u);
            printf("    \"mclk_mhz\": %u,\n", have_mclk ? s_mclk.value : 0u);
            printf("    \"temp_c\": %.1f,\n", have_temp ? (double)s_temp.value / 1000.0 : 0.0);
            printf("    \"load_pct\": %u,\n", have_load ? s_load.value : 0u);
            printf("    \"power_w\": %.1f\n", have_pwr ? (double)s_pwr.value : 0.0);
            printf("  },\n");
        } else {
            printf("  \"gpu\": null,\n");
        }
        if (has_npu) {
            printf("  \"npu\": {\n");
            printf("    \"node\": \"%s\",\n", ninfo.node);
            printf("    \"pci_slot\": \"%s\",\n", ninfo.pci_slot);
            printf("    \"pci_device\": \"1022:%04x\",\n", ninfo.pci_device);
            printf("    \"aie_cols\": %u,\n", ninfo.aie_cols);
            printf("    \"aie_rows\": %u,\n", ninfo.aie_rows);
            printf("    \"aie_version\": \"%u.%u\",\n",
                   have_naie ? naie.major : ninfo.aie_major,
                   have_naie ? naie.minor : ninfo.aie_minor);
            printf("    \"firmware\": \"%u.%u.%u.%u\",\n",
                   ninfo.firmware_major, ninfo.firmware_minor,
                   ninfo.firmware_patch, ninfo.firmware_build);
            printf("    \"mp_npu_clock_mhz\": %u,\n", have_nclks ? nclks.mp_npu_clock.freq_mhz : 0u);
            printf("    \"h_clock_mhz\": %u,\n", have_nclks ? nclks.h_clock.freq_mhz : 0u);
            printf("    \"tops_max\": %" PRIu64 ",\n", ninfo.tops_max);
            printf("    \"power_mode\": \"%s\",\n", power_mode_name(ninfo.power_mode));
            printf("    \"active_contexts\": %zu\n", nctx);
            printf("  }\n");
        } else {
            printf("  \"npu\": null\n");
        }
        printf("}\n");
    } else {
        printf("========================================================================\n");
        printf("  amdoss-smi  |  Unified AMD GPU + XDNA NPU Telemetry\n");
        printf("========================================================================\n");
        if (has_gpu) {
            printf("GPU  PCI %04x:%04x  |  DRM %u.%u  |  Compute IP %u.%u  |  SDMA %u.%u\n",
                   gid.pci_vendor_id, gid.pci_device_id, gid.drm_major, gid.drm_minor,
                   gcomp.major, gcomp.minor, gdma.major, gdma.minor);
            printf("     CUs: %-3u  SEs: %-2u  MaxClk: %" PRIu64 " MHz  KFD: id=%u gfx=%u  UserQ: %s\n",
                   gid.compute_units, gid.shader_engines, gid.max_engine_clock_hz / UINT64_C(1000000),
                   kfd_gpu_id, kfd_gfx_ver, userq_compute ? "yes" : "no");
            printf("     VRAM: %" PRIu64 " / %" PRIu64 " MiB (CPU-vis %" PRIu64 " MiB)   GTT: %" PRIu64 " / %" PRIu64 " MiB\n",
                   gmem.vram_used >> 20, gmem.vram_total >> 20, gmem.visible_vram_total >> 20,
                   gmem.gtt_used >> 20, gmem.gtt_total >> 20);
            printf("     Sensors: ");
            if (have_sclk) printf("SCLK=%u MHz  ", s_sclk.value);
            if (have_mclk) printf("MCLK=%u MHz  ", s_mclk.value);
            if (have_temp) printf("Temp=%.1f C  ", (double)s_temp.value / 1000.0);
            if (have_load) printf("Load=%u%%  ", s_load.value);
            if (have_pwr) printf("Power=%u W", s_pwr.value);
            printf("\n");
        } else {
            printf("GPU  (none detected)\n");
        }
        printf("------------------------------------------------------------------------\n");
        if (has_npu) {
            printf("NPU  %s  |  PCI %s (1022:%04x)  |  FW %u.%u.%u.%u\n",
                   ninfo.node, ninfo.pci_slot[0] ? ninfo.pci_slot : "n/a", ninfo.pci_device,
                   ninfo.firmware_major, ninfo.firmware_minor,
                   ninfo.firmware_patch, ninfo.firmware_build);
            printf("     AIE %u.%u (%ux%u array)  |  Max TOPS: %" PRIu64 "  |  Power: %s\n",
                   have_naie ? naie.major : ninfo.aie_major,
                   have_naie ? naie.minor : ninfo.aie_minor,
                   ninfo.aie_cols, ninfo.aie_rows, ninfo.tops_max,
                   power_mode_name(ninfo.power_mode));
            if (have_nclks) {
                printf("     Clocks: %s=%u MHz   %s=%u MHz\n",
                       nclks.mp_npu_clock.name[0] ? nclks.mp_npu_clock.name : "MP-NPU",
                       nclks.mp_npu_clock.freq_mhz,
                       nclks.h_clock.name[0] ? nclks.h_clock.name : "H-Clk",
                       nclks.h_clock.freq_mhz);
            }
            printf("     Active contexts: %zu", nctx);
            if (ninfo.aie_cols > 0 && ninfo.aie_cols <= 32) {
                printf("   Columns: ");
                for (unsigned c = 0; c < ninfo.aie_cols; ++c) {
                    int busy = 0;
                    for (size_t k = 0; k < nctx; ++k) {
                        if (c >= ctxs[k].start_col && c < ctxs[k].start_col + ctxs[k].num_col)
                            busy = 1;
                    }
                    printf("[%u:%c]", c, busy ? '#' : '.');
                }
            }
            printf("\n");
            for (size_t k = 0; k < nctx; ++k) {
                printf("       ctx %-3u pid=%-7" PRId64 " cols=%u..%u sub=%" PRIu64 " done=%" PRIu64 "\n",
                       ctxs[k].context_id, ctxs[k].pid, ctxs[k].start_col,
                       ctxs[k].start_col + ctxs[k].num_col - 1,
                       ctxs[k].command_submissions, ctxs[k].command_completions);
            }
        } else {
            printf("NPU  (none detected)\n");
        }
        printf("========================================================================\n");
    }

    if (npu) amdoss_npu_close(npu);
    if (gpu) amdoss_gpu_close(gpu);
    return (has_gpu || has_npu) ? 0 : 1;
}
