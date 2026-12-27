/* SPDX-License-Identifier: MIT */
/* kiln-bench: reproducible latency & bandwidth benchmark suite for AMD GPU
 * (KFD AQL async/sync, PM4 CS, SDMA copy) and XDNA2 NPU (zero-copy hetero
 * pipeline, AIE2P compute). */
#define _POSIX_C_SOURCE 200809L
#include <kiln/asm.h>
#include <kiln/codeobj.h>
#include <kiln/gpu.h>
#include <kiln/hetero.h>
#include <kiln/ir.h>
#include <kiln/kfd.h>
#include <kiln/npu.h>
#include <kiln/uapi/amdgpu_drm.h>
#include <kiln/uapi/kfd_ioctl.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

/* Minimal GFX11 and GFX942 (CDNA3) no-op kernels assembled in-memory with zero LLVM/ROCm. */
static const char NOOP_GFX11_SRC[] =
    ".target gfx1151\n"
    ".kernel noop\n"
    "  .vgprs 8\n"
    "  .sgprs 8\n"
    "  .kernarg_size 8\n"
    "  .max_workgroup_size 64\n"
    "  .arg global_buffer 0 8\n"
    "  s_endpgm\n"
    ".end_kernel\n";

static const char NOOP_GFX942_SRC[] =
    ".target gfx942\n"
    ".kernel noop\n"
    "  .wave64\n"
    "  .vgprs 8\n"
    "  .sgprs 8\n"
    "  .kernarg_size 8\n"
    "  .max_workgroup_size 64\n"
    "  .arg global_buffer 0 8\n"
    "  s_endpgm\n"
    ".end_kernel\n";

static const char NOOP_GFX12_SRC[] =
    ".target gfx1201\n"
    ".kernel noop\n"
    "  .vgprs 8\n"
    "  .sgprs 8\n"
    "  .kernarg_size 8\n"
    "  .max_workgroup_size 64\n"
    "  .arg global_buffer 0 8\n"
    "  s_endpgm\n"
    ".end_kernel\n";

static const char NOOP_IR_SRC[] =
    "kernel noop(global u32* out) workgroup(32) {\n"
    "  if (lane_id.x == 0u) { out[0u] = 1u; }\n"
    "}\n";

static void bench_gpu(int iters) {
    kiln_gpu *gpu = NULL;
    if (kiln_gpu_open(NULL, &gpu) != 0) {
        printf("GPU benchmark: skipped (no AMD or NVIDIA GPU found)\n");
        return;
    }

    struct kiln_gpu_identity id = {0};
    struct kiln_gpu_memory gmem = {0};
    (void)kiln_gpu_get_identity(gpu, &id);
    (void)kiln_gpu_get_memory(gpu, &gmem);

    if (kiln_gpu_vendor(gpu) == KILN_GPU_VENDOR_NVIDIA) {
        char gname[64] = {0};
        (void)kiln_gpu_name(gpu, gname, sizeof(gname));
        uint32_t sm = kiln_gpu_sm_version(gpu);
        char tgt[16];
        snprintf(tgt, sizeof(tgt), "sm_%u", sm ? sm : 121u);
        printf("\n--- NVIDIA GPU Benchmarks (%s, PCI %04x:%04x, %s, %u SMs) ---\n",
               gname, id.pci_vendor_id, id.pci_device_id, tgt, id.compute_units);

        uint64_t t0 = now_ns();
        unsigned char *ptx_img = NULL;
        size_t ptx_sz = 0;
        struct kiln_ir_diag idiag = {0};
        int ir_rc = kiln_ir_compile_source_gpu(NOOP_IR_SRC, tgt, &ptx_img, &ptx_sz, NULL, &idiag);
        uint64_t ptx_ns = now_ns() - t0;
        if (ir_rc) {
            fprintf(stderr, "IR->PTX compile failed: %d (%s)\n", ir_rc, idiag.message);
            kiln_gpu_close(gpu);
            return;
        }
        printf("  Cleanroom IR -> PTX (%s):       %7.2f us  (%zu bytes, 0 external tools)\n",
               tgt, (double)ptx_ns / 1e3, ptx_sz);

        kiln_gpu_code_object *co = NULL;
        kiln_gpu_buffer *dummy = NULL;
        if (kiln_gpu_code_object_load(gpu, ptx_img, ptx_sz, &co) == 0 &&
            kiln_gpu_buffer_alloc(gpu, 4096, KILN_GPU_HEAP_GTT, &dummy) == 0) {
            uint64_t ka = kiln_gpu_buffer_address(dummy);
            kiln_gpu_buffer *bufs[1] = { dummy };
            struct kiln_gpu_kernel k = {
                .kernel_index = 0,
                .workgroup_size = {32, 1, 1},
                .grid_workgroups = {1, 1, 1},
                .kernarg = &ka,
                .buffers = bufs,
                .buffer_count = 1,
            };
            for (int i = 0; i < 16; ++i) (void)kiln_gpu_launch_kernel(gpu, co, &k);

            uint64_t *samples = calloc((size_t)iters, sizeof(uint64_t));
            if (samples) {
                uint64_t total = 0;
                for (int i = 0; i < iters; ++i) {
                    uint64_t s0 = now_ns();
                    if (kiln_gpu_launch_kernel(gpu, co, &k) != 0) break;
                    samples[i] = now_ns() - s0;
                    total += samples[i];
                }
                qsort(samples, (size_t)iters, sizeof(uint64_t), cmp_u64);
                printf("  GPU sync dispatch (QMDv5 doorbell): %7.2f us mean  (p50=%5.2f us, p99=%6.2f us)\n",
                       (double)total / (double)iters / 1e3,
                       (double)samples[iters / 2] / 1e3,
                       (double)samples[(iters * 99) / 100] / 1e3);
                free(samples);
            }

            const int batch = 512;
            uint64_t b0 = now_ns();
            int ok = 1;
            for (int i = 0; i < batch; ++i) {
                if (kiln_gpu_launch_kernel_async(gpu, co, &k, 1) != 0) { ok = 0; break; }
            }
            if (ok && kiln_gpu_wait_idle(gpu, 10000u) == 0) {
                uint64_t dt = now_ns() - b0;
                printf("  GPU async chained (%d kernels):    %7.2f us/kernel  (%.0f k dispatches/sec)\n",
                       batch, (double)dt / (double)batch / 1e3, (double)batch * 1e6 / (double)dt);
            }

            /* Hardware-chained QMDv5 single-doorbell graph replay */
            kiln_gpu_graph *gr = NULL;
            if (kiln_gpu_graph_begin(gpu, &gr) == 0) {
                for (int i = 0; i < batch; ++i) (void)kiln_gpu_launch_kernel_async(gpu, co, &k, 1);
                if (kiln_gpu_graph_end(gpu, gr) == 0 && kiln_gpu_wait_idle(gpu, 10000u) == 0) {
                    (void)kiln_gpu_graph_replay(gpu, gr);
                    (void)kiln_gpu_wait_idle(gpu, 10000u);
                    const int g_iters = 20;
                    uint64_t g0 = now_ns();
                    for (int i = 0; i < g_iters; ++i) {
                        (void)kiln_gpu_graph_replay(gpu, gr);
                        (void)kiln_gpu_wait_idle(gpu, 10000u);
                    }
                    uint64_t gdt = now_ns() - g0;
                    printf("  GPU QMD-chain graph (%d kernels):  %7.3f us/kernel  (%.2f us/graph)\n",
                           batch, (double)gdt / (double)(g_iters * batch) / 1e3,
                           (double)gdt / (double)g_iters / 1e3);
                }
                kiln_gpu_graph_destroy(gr);
            }
        }
        const uint64_t copy_bytes = 64ULL << 20;
        enum kiln_gpu_heap copy_heap = kiln_gpu_is_unified_memory(gpu)
                                           ? KILN_GPU_HEAP_GTT
                                           : KILN_GPU_HEAP_VRAM;
        kiln_gpu_buffer *src = NULL, *dst = NULL;
        if (kiln_gpu_buffer_alloc(gpu, copy_bytes, copy_heap, &src) == 0 &&
            kiln_gpu_buffer_alloc(gpu, copy_bytes, copy_heap, &dst) == 0) {
            (void)kiln_gpu_fill(gpu, src, 0, copy_bytes, 0x12345678u);
            (void)kiln_gpu_copy(gpu, dst, 0, src, 0, copy_bytes);
            const int copy_iters = 10;
            uint64_t c0 = now_ns();
            int cok = 1;
            for (int i = 0; i < copy_iters; ++i) {
                if (kiln_gpu_copy(gpu, dst, 0, src, 0, copy_bytes) != 0) { cok = 0; break; }
            }
            uint64_t dt = now_ns() - c0;
            if (cok && dt > 0) {
                double gb_s = ((double)copy_bytes * (double)copy_iters) / (double)dt;
                printf("  GPU Copy Engine 64 MiB copy:        %7.2f GB/s  (%.2f ms/copy)\n",
                       gb_s, (double)dt / (double)copy_iters / 1e6);
            }
        }
        if (dst) kiln_gpu_buffer_free(dst);
        if (src) kiln_gpu_buffer_free(src);
        if (dummy) kiln_gpu_buffer_free(dummy);
        if (co) kiln_gpu_code_object_free(co);
        kiln_ir_free(ptx_img);
        kiln_gpu_close(gpu);
        return;
    }
    struct kiln_gpu_ip_info comp_ip = {0};
    (void)kiln_gpu_ip_info(gpu, AMDGPU_HW_IP_COMPUTE, 0, &comp_ip);
    int is_gfx9 = (comp_ip.major == 9);
    int is_gfx12 = (comp_ip.major == 12);
    const char *isa_label = is_gfx9 ? "GFX942" : is_gfx12 ? "GFX12" : "GFX11";
    const char *noop_src = is_gfx9 ? NOOP_GFX942_SRC : is_gfx12 ? NOOP_GFX12_SRC : NOOP_GFX11_SRC;
    uint32_t wave = is_gfx9 ? 64u : 32u;

    printf("\n--- GPU Benchmarks (PCI %04x:%04x, %s, %u CUs, %.0f MHz) ---\n",
           id.pci_vendor_id, id.pci_device_id, isa_label, id.compute_units,
           (double)id.max_engine_clock_hz / 1e6);

    /* 1. Assemble no-op kernel in-memory with kiln_asm (measure compile time!) */
    uint64_t t0 = now_ns();
    unsigned char *co_img = NULL;
    size_t co_size = 0;
    struct kiln_co_diag diag = {0};
    int r = kiln_co_assemble_source(noop_src, &co_img, &co_size, &diag);
    uint64_t asm_ns = now_ns() - t0;
    if (r) {
        fprintf(stderr, "in-memory assemble failed: %d (%s)\n", r, diag.message);
        kiln_gpu_close(gpu);
        return;
    }
    printf("  In-memory %s assemble+ELF64:     %7.2f us  (%zu bytes, 0 external tools)\n",
           isa_label, (double)asm_ns / 1e3, co_size);

    kiln_gpu_code_object *co = NULL;
    kiln_gpu_buffer *dummy = NULL;
    if (kiln_gpu_code_object_load(gpu, co_img, co_size, &co) == 0 &&
        kiln_gpu_buffer_alloc(gpu, 4096, KILN_GPU_HEAP_GTT, &dummy) == 0) {
        uint64_t ka = kiln_gpu_buffer_address(dummy);
        kiln_gpu_buffer *bufs[1] = {dummy};
        struct kiln_gpu_kernel k = {
            .kernel_index = 0,
            .workgroup_size = {wave, 1, 1},
            .grid_workgroups = {1, 1, 1},
            .kernarg = &ka,
            .buffers = bufs,
            .buffer_count = 1,
        };

        /* Warmup */
        for (int i = 0; i < 16; ++i) (void)kiln_gpu_launch_kernel(gpu, co, &k);

        /* 2. Synchronous AQL dispatch latency */
        uint64_t *samples = calloc((size_t)iters, sizeof(uint64_t));
        if (samples) {
            uint64_t total = 0;
            for (int i = 0; i < iters; ++i) {
                uint64_t s0 = now_ns();
                if (kiln_gpu_launch_kernel(gpu, co, &k) != 0) break;
                samples[i] = now_ns() - s0;
                total += samples[i];
            }
            qsort(samples, (size_t)iters, sizeof(uint64_t), cmp_u64);
            printf("  GPU sync dispatch (AQL):            %7.2f us mean  (p50=%5.2f us, p99=%6.2f us)\n",
                   (double)total / (double)iters / 1e3,
                   (double)samples[iters / 2] / 1e3,
                   (double)samples[(iters * 99) / 100] / 1e3);
            free(samples);
        }

        /* 3. Batched async AQL dispatch throughput (amortized per-kernel latency) */
        const int batch = 512;
        uint64_t b0 = now_ns();
        int ok = 1;
        for (int i = 0; i < batch; ++i) {
            if (kiln_gpu_launch_kernel_async(gpu, co, &k, 1) != 0) { ok = 0; break; }
        }
        if (ok && kiln_gpu_wait_idle(gpu, 10000u) == 0) {
            uint64_t dt = now_ns() - b0;
            printf("  GPU async chained (%d kernels):    %7.2f us/kernel  (%.0f k dispatches/sec)\n",
                   batch, (double)dt / (double)batch / 1e3,
                   (double)batch * 1e6 / (double)dt);
        }

        /* 4. Legacy PM4 CS dispatch latency (for direct comparison!) */
        struct kiln_gpu_kernel_info ki = {0};
        (void)kiln_gpu_code_object_kernel_info(co, 0, &ki);
        uint32_t udata[2] = {(uint32_t)ka, (uint32_t)(ka >> 32)};
        struct kiln_gpu_dispatch raw = {
            .code = kiln_gpu_code_object_buffer(co),
            .code_offset = ki.code_offset,
            .vgpr_count = ki.vgpr_count,
            .lds_bytes = 0,
            .user_data = udata,
            .user_data_count = 2,
            .workgroup_size = {32, 1, 1},
            .grid_workgroups = {1, 1, 1},
            .buffers = bufs,
            .buffer_count = 1,
            .wavefront_size = 32,
        };
        if (kiln_gpu_dispatch(gpu, &raw) == 0) {
            const int pm4_iters = 200;
            uint64_t p0 = now_ns();
            for (int i = 0; i < pm4_iters; ++i) (void)kiln_gpu_dispatch(gpu, &raw);
            uint64_t dt = now_ns() - p0;
            printf("  GPU sync dispatch (DRM PM4 CS):     %7.2f us mean\n",
                   (double)dt / (double)pm4_iters / 1e3);
        }
    }

    /* 5. SDMA 64 MiB copy bandwidth (VRAM/HBM on large-BAR GPUs, else GTT) */
    const uint64_t copy_bytes = 64ULL << 20;
    enum kiln_gpu_heap copy_heap = (gmem.visible_vram_total >= (4ULL << 30))
                                         ? KILN_GPU_HEAP_VRAM
                                         : KILN_GPU_HEAP_GTT;
    kiln_gpu_buffer *src = NULL, *dst = NULL;
    if (kiln_gpu_buffer_alloc(gpu, copy_bytes, copy_heap, &src) == 0 &&
        kiln_gpu_buffer_alloc(gpu, copy_bytes, copy_heap, &dst) == 0) {
        (void)kiln_gpu_fill(gpu, src, 0, copy_bytes, 0x12345678u);
        (void)kiln_gpu_copy(gpu, dst, 0, src, 0, copy_bytes); /* warmup */
        const int copy_iters = 10;
        uint64_t c0 = now_ns();
        int cok = 1;
        for (int i = 0; i < copy_iters; ++i) {
            if (kiln_gpu_copy(gpu, dst, 0, src, 0, copy_bytes) != 0) { cok = 0; break; }
        }
        uint64_t dt = now_ns() - c0;
        if (cok && dt > 0) {
            double gb_s = ((double)copy_bytes * (double)copy_iters) / (double)dt;
            printf("  GPU SDMA 64 MiB %s copy (IB):     %7.2f GB/s  (%.2f ms/copy)\n",
                   copy_heap == KILN_GPU_HEAP_VRAM ? "HBM" : "GTT",
                   gb_s, (double)dt / (double)copy_iters / 1e6);
        }
    }

    /* 6. KFD SDMA user-queue 64 MiB copy bandwidth (fresh handle so KFD VM is clean) */
    if (dst) { kiln_gpu_buffer_free(dst); dst = NULL; }
    if (src) { kiln_gpu_buffer_free(src); src = NULL; }
    if (dummy) { kiln_gpu_buffer_free(dummy); dummy = NULL; }
    if (co) { kiln_gpu_code_object_free(co); co = NULL; }
    kiln_gpu_close(gpu);
    gpu = NULL;

    kiln_kfd *kfd = NULL;
    kiln_kfd_queue *sdma = NULL;
    if (kiln_gpu_open(NULL, &gpu) == 0 &&
        kiln_gpu_buffer_alloc(gpu, copy_bytes, KILN_GPU_HEAP_GTT, &src) == 0 &&
        kiln_gpu_buffer_alloc(gpu, copy_bytes, KILN_GPU_HEAP_GTT, &dst) == 0 &&
        kiln_kfd_open(NULL, kiln_gpu_fd(gpu), &kfd) == 0 &&
        kiln_kfd_queue_create_type(kfd, KFD_IOC_QUEUE_TYPE_SDMA, 1024, &sdma) == 0) {
        uint64_t sa = kiln_gpu_buffer_address(src), da = kiln_gpu_buffer_address(dst);
        (void)kiln_kfd_sdma_copy(sdma, sa, da, (uint32_t)copy_bytes); /* warmup */
        const int copy_iters = 10;
        uint64_t c0 = now_ns();
        int cok = 1;
        for (int i = 0; i < copy_iters; ++i) {
            if (kiln_kfd_sdma_copy(sdma, sa, da, (uint32_t)copy_bytes) != 0) { cok = 0; break; }
        }
        uint64_t dt = now_ns() - c0;
        if (cok && dt > 0) {
            double gb_s = ((double)copy_bytes * (double)copy_iters) / (double)dt;
            printf("  GPU KFD SDMA 64 MiB copy (user-q):  %7.2f GB/s  (%.2f ms/copy)\n",
                   gb_s, (double)dt / (double)copy_iters / 1e6);
        }
    }

    if (sdma) kiln_kfd_queue_destroy(sdma);
    if (kfd) kiln_kfd_close(kfd);
    if (dst) kiln_gpu_buffer_free(dst);
    if (src) kiln_gpu_buffer_free(src);
    free(co_img);
    if (gpu) kiln_gpu_close(gpu);
}

static void *load_file(const char *path, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END)) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n <= 0 || fseek(f, 0, SEEK_SET)) { fclose(f); return NULL; }
    void *p = malloc((size_t)n);
    if (!p) { fclose(f); return NULL; }
    if (fread(p, 1, (size_t)n, f) != (size_t)n) { free(p); fclose(f); return NULL; }
    fclose(f);
    *out_size = (size_t)n;
    return p;
}

static void bench_npu_and_hetero(const char *fixture_dir) {
    kiln_hetero *ctx = NULL;
    if (kiln_hetero_open(&ctx, NULL, NULL, KILN_HETERO_REQUIRE_NPU) != 0) {
        printf("\nNPU benchmark: skipped (no AMDXDNA NPU found)\n");
        return;
    }
    struct kiln_npu_info ni = {0};
    (void)kiln_npu_info(kiln_hetero_npu(ctx), &ni);
    printf("\n--- NPU & Zero-Copy Hetero Benchmarks (%ux%u AIE%u.%u, FW %u.%u.%u.%u) ---\n",
           ni.aie_cols, ni.aie_rows, ni.aie_major, ni.aie_minor,
           ni.firmware_major, ni.firmware_minor, ni.firmware_patch, ni.firmware_build);

    if (!fixture_dir) {
        printf("  (pass --fixtures <dir> to run NPU kernel & hetero pipeline benchmarks)\n");
        kiln_hetero_close(ctx);
        return;
    }

    char pdi_path[512], inst_path[512];
    size_t pdi_sz = 0, inst_sz = 0;

    /* 1. NPU 16 MiB DMA Passthrough throughput (patch indices 0 and 2; 1 unused) */
    snprintf(pdi_path, sizeof(pdi_path), "%s/npu_passthrough.pdi", fixture_dir);
    snprintf(inst_path, sizeof(inst_path), "%s/npu_passthrough.insts.bin", fixture_dir);
    void *pdi = load_file(pdi_path, &pdi_sz);
    void *inst = load_file(inst_path, &inst_sz);
    if (pdi && inst) {
        kiln_hetero_npu_program *prog = NULL;
        kiln_hetero_buffer *in = NULL, *unused = NULL, *out = NULL;
        const size_t sz = 16u << 20;
        if (kiln_hetero_npu_program_load(ctx, pdi, pdi_sz, inst, inst_sz, 1, &prog) == 0 &&
            kiln_hetero_buffer_alloc(ctx, sz, KILN_HETERO_BUF_SHARED, &in) == 0 &&
            kiln_hetero_buffer_alloc(ctx, 4096, KILN_HETERO_BUF_SHARED, &unused) == 0 &&
            kiln_hetero_buffer_alloc(ctx, sz, KILN_HETERO_BUF_SHARED, &out) == 0) {
            kiln_hetero_buffer *bufs[3] = {in, unused, out};
            (void)kiln_hetero_npu_run(ctx, prog, bufs, 3, 10000u); /* warmup */
            const int niters = 20;
            uint64_t t0 = now_ns();
            int ok = 1;
            for (int i = 0; i < niters; ++i) {
                if (kiln_hetero_npu_run(ctx, prog, bufs, 3, 10000u) != 0) { ok = 0; break; }
            }
            uint64_t dt = now_ns() - t0;
            if (ok && dt > 0) {
                double gb_s = ((double)sz * (double)niters) / (double)dt;
                printf("  NPU 16 MiB DMA passthrough (1-col): %7.2f GB/s  (%.2f ms/run, zero-copy DMA-BUF)\n",
                       gb_s, (double)dt / (double)niters / 1e6);
            }
        }
        kiln_hetero_buffer_free(out);
        kiln_hetero_buffer_free(unused);
        kiln_hetero_buffer_free(in);
        kiln_hetero_npu_program_free(prog);
    }
    free(pdi);
    free(inst);

    /* 2. NPU 8-column 512x512x512 bf16 GEMM throughput */
    snprintf(pdi_path, sizeof(pdi_path), "%s/npu_llm_matmul_bf16.pdi", fixture_dir);
    snprintf(inst_path, sizeof(inst_path), "%s/npu_llm_matmul_bf16.insts.bin", fixture_dir);
    pdi = load_file(pdi_path, &pdi_sz);
    inst = load_file(inst_path, &inst_sz);
    if (pdi && inst) {
        kiln_hetero_npu_program *prog = NULL;
        kiln_hetero_buffer *a = NULL, *b = NULL, *c = NULL;
        const size_t sz = 512u * 512u * 2u;
        if (kiln_hetero_npu_program_load(ctx, pdi, pdi_sz, inst, inst_sz, 8, &prog) == 0 &&
            kiln_hetero_buffer_alloc(ctx, sz, KILN_HETERO_BUF_SHARED, &a) == 0 &&
            kiln_hetero_buffer_alloc(ctx, sz, KILN_HETERO_BUF_SHARED, &b) == 0 &&
            kiln_hetero_buffer_alloc(ctx, sz, KILN_HETERO_BUF_SHARED, &c) == 0) {
            kiln_hetero_buffer *bufs[3] = {a, b, c};
            (void)kiln_hetero_npu_run(ctx, prog, bufs, 3, 10000u); /* warmup */
            const int niters = 50;
            uint64_t t0 = now_ns();
            int ok = 1;
            for (int i = 0; i < niters; ++i) {
                if (kiln_hetero_npu_run(ctx, prog, bufs, 3, 10000u) != 0) { ok = 0; break; }
            }
            uint64_t dt = now_ns() - t0;
            if (ok && dt > 0) {
                double flops = 2.0 * 512.0 * 512.0 * 512.0 * (double)niters;
                double tflops = flops / (double)dt / 1e3;
                printf("  NPU 8-col bf16 GEMM (512^3):        %7.2f TFLOPS  (%.2f us/run)\n",
                       tflops, (double)dt / (double)niters / 1e3);
            }
        }
        kiln_hetero_buffer_free(c);
        kiln_hetero_buffer_free(b);
        kiln_hetero_buffer_free(a);
        kiln_hetero_npu_program_free(prog);
    }
    free(pdi);
    free(inst);

    kiln_hetero_close(ctx);
}

int main(int argc, char **argv) {
    int iters = 1000;
    const char *fixture_dir = NULL;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--iters") && i + 1 < argc) {
            iters = atoi(argv[++i]);
            if (iters < 10) iters = 10;
        } else if (!strcmp(argv[i], "--fixtures") && i + 1 < argc) {
            fixture_dir = argv[++i];
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            fprintf(stderr, "Usage: %s [--iters N] [--fixtures DIR]\n", argv[0]);
            return 0;
        }
    }
    printf("========================================================================\n");
    printf("  kiln-bench  |  Zero-Overhead Multi-Vendor GPU (AMD/NVIDIA) + XDNA NPU Suite\n");
    printf("========================================================================\n");
    bench_gpu(iters);
    bench_npu_and_hetero(fixture_dir);
    printf("\n");
    return 0;
}
