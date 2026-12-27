/* SPDX-License-Identifier: MIT */
/* kiln-smi: unified, instant-startup AMD GPU + XDNA NPU system management
 * and telemetry CLI. Supports single-GPU APUs (Strix Halo) and multi-GPU
 * AMD Instinct XGMI nodes (MI300X/MI325X). */
#include <kiln/gpu.h>
#include <kiln/kfd.h>
#include <kiln/npu.h>
#include <kiln/uapi/amdgpu_drm.h>

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_GPUS 32

struct gpu_snapshot {
    char node[64];
    char name[64];
    char driver[64];
    char uuid_str[40];
    enum kiln_gpu_vendor vendor;
    uint32_t sm_version;
    int unified_mem;
    struct kiln_gpu_identity gid;
    struct kiln_gpu_memory gmem;
    struct kiln_gpu_ip_info gcomp;
    struct kiln_gpu_ip_info gdma;
    struct kiln_gpu_sensor s_sclk, s_mclk, s_temp, s_load, s_pwr;
    int have_sclk, have_mclk, have_temp, have_load, have_pwr;
    int userq_compute;
    uint32_t kfd_gpu_id;
    uint32_t kfd_gfx_ver;
    uint32_t kfd_num_xcc;
    uint32_t kfd_sdma_xgmi;
    uint64_t kfd_hive_id;
    uint32_t xgmi_peers;
    uint32_t xgmi_bw_mb_s;
};

static const char *power_mode_name(enum kiln_npu_power_mode m) {
    switch (m) {
    case KILN_NPU_POWER_DEFAULT: return "default";
    case KILN_NPU_POWER_LOW:     return "low";
    case KILN_NPU_POWER_MEDIUM:  return "medium";
    case KILN_NPU_POWER_HIGH:    return "high";
    case KILN_NPU_POWER_TURBO:   return "turbo";
    default:                       return "unknown";
    }
}

static void print_usage(const char *prog) {
    fprintf(stderr, "Usage: %s [--json] [--gpu NODE] [--npu NODE]\n", prog);
}

static void print_gpu_json(const struct gpu_snapshot *g, const char *indent) {
    const char *vstr = (g->vendor == KILN_GPU_VENDOR_NVIDIA) ? "nvidia" :
                       (g->vendor == KILN_GPU_VENDOR_AMD) ? "amd" : "unknown";
    printf("%s\"node\": \"%s\",\n", indent, g->node);
    printf("%s\"vendor\": \"%s\",\n", indent, vstr);
    printf("%s\"name\": \"%s\",\n", indent, g->name);
    printf("%s\"driver\": \"%s\",\n", indent, g->driver);
    printf("%s\"sm_version\": %u,\n", indent, g->sm_version);
    printf("%s\"unified_memory\": %s,\n", indent, g->unified_mem ? "true" : "false");
    if (g->uuid_str[0]) printf("%s\"uuid\": \"%s\",\n", indent, g->uuid_str);
    printf("%s\"pci_id\": \"%04x:%04x\",\n", indent,
           g->gid.pci_vendor_id & 0xFFFFu, g->gid.pci_device_id & 0xFFFFu);
    printf("%s\"drm_version\": \"%u.%u\",\n", indent, g->gid.drm_major, g->gid.drm_minor);
    printf("%s\"compute_units\": %u,\n", indent, g->gid.compute_units);
    printf("%s\"shader_engines\": %u,\n", indent, g->gid.shader_engines);
    printf("%s\"num_xcc\": %u,\n", indent, g->kfd_num_xcc);
    printf("%s\"max_clock_mhz\": %" PRIu64 ",\n", indent,
           g->gid.max_engine_clock_hz / UINT64_C(1000000));
    printf("%s\"compute_ip\": \"%u.%u\",\n", indent, g->gcomp.major, g->gcomp.minor);
    printf("%s\"sdma_ip\": \"%u.%u\",\n", indent, g->gdma.major, g->gdma.minor);
    printf("%s\"sdma_xgmi_engines\": %u,\n", indent, g->kfd_sdma_xgmi);
    printf("%s\"userq_compute\": %s,\n", indent, g->userq_compute ? "true" : "false");
    printf("%s\"kfd_gpu_id\": %u,\n", indent, g->kfd_gpu_id);
    printf("%s\"gfx_target_version\": %u,\n", indent, g->kfd_gfx_ver);
    printf("%s\"hive_id\": \"0x%" PRIx64 "\",\n", indent, g->kfd_hive_id);
    printf("%s\"xgmi_peers\": %u,\n", indent, g->xgmi_peers);
    printf("%s\"xgmi_bandwidth_mb_s\": %u,\n", indent, g->xgmi_bw_mb_s);
    printf("%s\"vram_used_mb\": %" PRIu64 ",\n", indent, g->gmem.vram_used >> 20);
    printf("%s\"vram_total_mb\": %" PRIu64 ",\n", indent, g->gmem.vram_total >> 20);
    printf("%s\"gtt_used_mb\": %" PRIu64 ",\n", indent, g->gmem.gtt_used >> 20);
    printf("%s\"gtt_total_mb\": %" PRIu64 ",\n", indent, g->gmem.gtt_total >> 20);
    printf("%s\"sclk_mhz\": %u,\n", indent, g->have_sclk ? g->s_sclk.value : 0u);
    printf("%s\"mclk_mhz\": %u,\n", indent, g->have_mclk ? g->s_mclk.value : 0u);
    printf("%s\"temp_c\": %.1f,\n", indent, g->have_temp ? (double)g->s_temp.value / 1000.0 : 0.0);
    printf("%s\"load_pct\": %u,\n", indent, g->have_load ? g->s_load.value : 0u);
    printf("%s\"power_w\": %.1f\n", indent, g->have_pwr ? (double)g->s_pwr.value : 0.0);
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

    char node_paths[MAX_GPUS][64];
    uint32_t gpu_candidates = 0;
    int gpu_open_errors = 0;
    if (gpu_node) {
        if (strlen(gpu_node) >= sizeof(node_paths[0])) {
            fprintf(stderr, "kiln-smi: GPU node path too long: %s\n", gpu_node);
            return 2;
        }
        snprintf(node_paths[0], sizeof(node_paths[0]), "%s", gpu_node);
        gpu_candidates = 1;
    } else {
        uint32_t total = 0;
        int er = kiln_gpu_enumerate(node_paths, MAX_GPUS, &total);
        if (er == 0) {
            gpu_candidates = total < MAX_GPUS ? total : MAX_GPUS;
        } else if (er != -ENOENT) {
            fprintf(stderr, "kiln-smi: GPU enumeration failed: %d\n", er);
        }
    }

    kiln_gpu *gpus[MAX_GPUS] = {0};
    kiln_kfd *kfds[MAX_GPUS] = {0};
    struct gpu_snapshot snaps[MAX_GPUS];
    memset(snaps, 0, sizeof(snaps));
    uint32_t ngpu = 0;

    for (uint32_t i = 0; i < gpu_candidates; ++i) {
        kiln_gpu *g = NULL;
        int or = kiln_gpu_open(node_paths[i], &g);
        if (or != 0) {
            fprintf(stderr, "kiln-smi: failed to open %s (%d)\n", node_paths[i], or);
            ++gpu_open_errors;
            continue;
        }
        struct gpu_snapshot *s = &snaps[ngpu];
        memcpy(s->node, node_paths[i], sizeof(s->node));
        s->node[sizeof(s->node) - 1] = '\0';
        s->vendor = kiln_gpu_vendor(g);
        s->sm_version = kiln_gpu_sm_version(g);
        s->unified_mem = kiln_gpu_is_unified_memory(g);
        (void)kiln_gpu_name(g, s->name, sizeof(s->name));
        (void)kiln_gpu_driver_version(g, s->driver, sizeof(s->driver));
        uint8_t uuid[16];
        if (kiln_gpu_uuid(g, uuid) == 0) {
            snprintf(s->uuid_str, sizeof(s->uuid_str),
                     "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                     uuid[0], uuid[1], uuid[2], uuid[3], uuid[4], uuid[5], uuid[6], uuid[7],
                     uuid[8], uuid[9], uuid[10], uuid[11], uuid[12], uuid[13], uuid[14], uuid[15]);
        }
        (void)kiln_gpu_get_identity(g, &s->gid);
        (void)kiln_gpu_get_memory(g, &s->gmem);
        (void)kiln_gpu_ip_info(g, AMDGPU_HW_IP_COMPUTE, 0, &s->gcomp);
        (void)kiln_gpu_ip_info(g, AMDGPU_HW_IP_DMA, 0, &s->gdma);
        (void)kiln_gpu_user_queue_supported(g, AMDGPU_HW_IP_COMPUTE, &s->userq_compute);
        s->have_sclk = (kiln_gpu_sensor(g, AMDGPU_INFO_SENSOR_GFX_SCLK, &s->s_sclk) == 0);
        s->have_mclk = (kiln_gpu_sensor(g, AMDGPU_INFO_SENSOR_GFX_MCLK, &s->s_mclk) == 0);
        s->have_temp = (kiln_gpu_sensor(g, AMDGPU_INFO_SENSOR_GPU_TEMP, &s->s_temp) == 0);
        s->have_load = (kiln_gpu_sensor(g, AMDGPU_INFO_SENSOR_GPU_LOAD, &s->s_load) == 0);
        s->have_pwr = (kiln_gpu_sensor(g, AMDGPU_INFO_SENSOR_GPU_AVG_POWER, &s->s_pwr) == 0);
        if (!s->have_pwr)
            s->have_pwr = (kiln_gpu_sensor(g, AMDGPU_INFO_SENSOR_GPU_INPUT_POWER, &s->s_pwr) == 0);
        if (s->vendor == KILN_GPU_VENDOR_AMD) {
            kiln_kfd *kfd = NULL;
            if (kiln_kfd_open(NULL, kiln_gpu_fd(g), &kfd) == 0) {
                s->kfd_gpu_id = kiln_kfd_gpu_id(kfd);
                s->kfd_gfx_ver = kiln_kfd_gfx_version(kfd);
                s->kfd_num_xcc = kiln_kfd_num_xcc(kfd);
                s->kfd_hive_id = kiln_kfd_hive_id(kfd);
                s->kfd_sdma_xgmi = kiln_kfd_sdma_xgmi_engines(kfd);
                kfds[ngpu] = kfd;
            }
        }
        gpus[ngpu++] = g;
    }
    (void)gpu_open_errors;

    for (uint32_t i = 0; i < ngpu; ++i) {
        if (!kfds[i]) continue;
        for (uint32_t j = 0; j < ngpu; ++j) {
            if (i == j || !kfds[j]) continue;
            uint32_t bw = 0;
            if (kiln_kfd_has_xgmi_peer(kfds[i], kfds[j], &bw) > 0) {
                snaps[i].xgmi_peers++;
                if (bw > snaps[i].xgmi_bw_mb_s) snaps[i].xgmi_bw_mb_s = bw;
            }
        }
    }

    kiln_npu *npu = NULL;
    int has_npu = (kiln_npu_open(&npu, npu_node) == 0);
    struct kiln_npu_info ninfo = {0};
    struct kiln_npu_clocks nclks = {0};
    struct kiln_npu_aie_version naie = {0};
    struct kiln_npu_hwctx ctxs[32];
    size_t nctx = 32;
    int have_nclks = 0, have_naie = 0, have_nctx = 0;

    if (has_npu) {
        (void)kiln_npu_info(npu, &ninfo);
        have_nclks = (kiln_npu_clocks(npu, &nclks) == 0);
        have_naie = (kiln_npu_aie_version(npu, &naie) == 0);
        have_nctx = (kiln_npu_query_contexts(npu, ctxs, &nctx) == 0);
        if (!have_nctx) nctx = 0;
    }

    if (json) {
        printf("{\n");
        if (ngpu > 0) {
            printf("  \"gpu\": {\n");
            print_gpu_json(&snaps[0], "    ");
            printf("  },\n");
        } else {
            printf("  \"gpu\": null,\n");
        }
        printf("  \"gpus\": [\n");
        for (uint32_t i = 0; i < ngpu; ++i) {
            printf("    {\n");
            print_gpu_json(&snaps[i], "      ");
            printf("    }%s\n", (i + 1 < ngpu) ? "," : "");
        }
        printf("  ],\n");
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
        printf("  kiln-smi  |  Unified GPU (AMD/NVIDIA) + XDNA NPU Telemetry\n");
        printf("========================================================================\n");
        if (ngpu > 0) {
            for (uint32_t i = 0; i < ngpu; ++i) {
                const struct gpu_snapshot *g = &snaps[i];
                if (g->vendor == KILN_GPU_VENDOR_NVIDIA) {
                    printf("GPU%u %s  |  %s  |  PCI %04x:%04x  |  Driver %s\n",
                           i, g->node, g->name, g->gid.pci_vendor_id, g->gid.pci_device_id,
                           g->driver[0] ? g->driver : "nvidia-open");
                    printf("     Arch: sm_%u  SMs: %-3u  GPCs: %-2u  UnifiedMem: %s  UserQ: GPFIFO+QMD\n",
                           g->sm_version, g->gid.compute_units, g->gid.shader_engines,
                           g->unified_mem ? "yes" : "no");
                    printf("     Memory: %" PRIu64 " / %" PRIu64 " MiB   System/Unified: %" PRIu64 " / %" PRIu64 " MiB\n",
                           g->gmem.vram_used >> 20, g->gmem.vram_total >> 20,
                           g->gmem.gtt_used >> 20, g->gmem.gtt_total >> 20);
                    if (g->uuid_str[0]) printf("     UUID: GPU-%s\n", g->uuid_str);
                    if (g->have_sclk || g->have_mclk || g->have_temp || g->have_load || g->have_pwr) {
                        printf("     Sensors: ");
                        if (g->have_sclk) printf("SCLK=%u MHz  ", g->s_sclk.value);
                        if (g->have_mclk) printf("MCLK=%u MHz  ", g->s_mclk.value);
                        if (g->have_temp) printf("Temp=%.1f C  ", (double)g->s_temp.value / 1000.0);
                        if (g->have_load) printf("Load=%u%%  ", g->s_load.value);
                        if (g->have_pwr) printf("Power=%u W", g->s_pwr.value);
                        printf("\n");
                    }
                } else {
                    printf("GPU%u %s  |  PCI %04x:%04x  |  DRM %u.%u  |  Compute %u.%u  |  SDMA %u.%u\n",
                           i, g->node, g->gid.pci_vendor_id, g->gid.pci_device_id,
                           g->gid.drm_major, g->gid.drm_minor,
                           g->gcomp.major, g->gcomp.minor, g->gdma.major, g->gdma.minor);
                    printf("     CUs: %-3u  SEs: %-2u  XCCs: %-2u  MaxClk: %" PRIu64 " MHz  KFD: id=%u gfx=%u  UserQ: %s\n",
                           g->gid.compute_units, g->gid.shader_engines,
                           g->kfd_num_xcc ? g->kfd_num_xcc : 1u,
                           g->gid.max_engine_clock_hz / UINT64_C(1000000),
                           g->kfd_gpu_id, g->kfd_gfx_ver, g->userq_compute ? "yes" : "no");
                    printf("     VRAM: %" PRIu64 " / %" PRIu64 " MiB (CPU-vis %" PRIu64 " MiB)   GTT: %" PRIu64 " / %" PRIu64 " MiB\n",
                           g->gmem.vram_used >> 20, g->gmem.vram_total >> 20, g->gmem.visible_vram_total >> 20,
                           g->gmem.gtt_used >> 20, g->gmem.gtt_total >> 20);
                    if (g->kfd_hive_id || g->xgmi_peers || g->kfd_sdma_xgmi) {
                        printf("     XGMI: hive=0x%" PRIx64 "  peers=%u  link=%u MB/s  sdma_xgmi=%u\n",
                               g->kfd_hive_id, g->xgmi_peers, g->xgmi_bw_mb_s, g->kfd_sdma_xgmi);
                    }
                    printf("     Sensors: ");
                    if (g->have_sclk) printf("SCLK=%u MHz  ", g->s_sclk.value);
                    if (g->have_mclk) printf("MCLK=%u MHz  ", g->s_mclk.value);
                    if (g->have_temp) printf("Temp=%.1f C  ", (double)g->s_temp.value / 1000.0);
                    if (g->have_load) printf("Load=%u%%  ", g->s_load.value);
                    if (g->have_pwr) printf("Power=%u W", g->s_pwr.value);
                    printf("\n");
                }
                if (i + 1 < ngpu)
                    printf("------------------------------------------------------------------------\n");
            }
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

    if (npu) kiln_npu_close(npu);
    for (uint32_t i = 0; i < ngpu; ++i) {
        if (kfds[i]) kiln_kfd_close(kfds[i]);
        if (gpus[i]) kiln_gpu_close(gpus[i]);
    }
    if (gpu_open_errors > 0 && gpu_node) return 1;
    return (ngpu > 0 || has_npu) ? 0 : 1;
}
