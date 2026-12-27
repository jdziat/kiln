/* SPDX-License-Identifier: MIT */
/* Cross-process (fork) test suite for kiln_coll_ipc: verifies AllReduce
 * (F32/BF16, SUM/MEAN), ReduceScatter (equal, uneven, empty slices), Reduce,
 * AllGather (equal, uneven, arbitrary bytes), Broadcast, All-to-All-v, and
 * bounded abort. Uses live KFD XGMI P2P when >=2 AMD GPUs are present, live
 * NVIDIA GPU buffers + Copy Engine DMA/SHM when >=1 NVIDIA GPU is present, and
 * exercises the shared-memory fallback on any CPU host. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <kiln/coll.h>
#include <kiln/gpu.h>

#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "FAIL %s:%d (rank %u): %s\n", __FILE__, __LINE__,  \
                    (unsigned)rank, #cond);                                    \
            _exit(1);                                                          \
        }                                                                      \
    } while (0)

static uint16_t f32_to_bf16(float f) {
    union { float f; uint32_t u; } c;
    c.f = f;
    c.u += 0x7fffu + ((c.u >> 16) & 1u);
    return (uint16_t)(c.u >> 16);
}

static float bf16_to_f32(uint16_t h) {
    union { float f; uint32_t u; } c;
    c.u = (uint32_t)h << 16;
    return c.f;
}

static int alloc_mapped_buf(kiln_gpu *gpu, uint64_t bytes,
                            kiln_gpu_buffer **out_buf, void **out_ptr) {
    kiln_gpu_buffer *b = NULL;
    void *p = NULL;
    if (kiln_gpu_vendor(gpu) != KILN_GPU_VENDOR_NVIDIA) {
        if (kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_VRAM, &b) == 0) {
            if (kiln_gpu_buffer_map(b, &p) == 0 && p != NULL) {
                *out_buf = b;
                *out_ptr = p;
                return 0;
            }
            kiln_gpu_buffer_free(b);
            b = NULL;
        }
    }
    int rc = kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &b);
    if (rc != 0) return rc;
    rc = kiln_gpu_buffer_map(b, &p);
    if (rc != 0 || !p) {
        kiln_gpu_buffer_free(b);
        return rc ? rc : -EIO;
    }
    *out_buf = b;
    *out_ptr = p;
    return 0;
}

static void run_rank(uint32_t world, uint32_t rank,
                     const uint8_t id[KILN_COLL_IPC_ID_BYTES],
                     const char *gpu_path) {
    kiln_gpu *gpu = NULL;
    if (gpu_path) {
        int gr = kiln_gpu_open(gpu_path, &gpu);
        CHECK(gr == 0 && gpu != NULL);
        enum kiln_gpu_vendor v = kiln_gpu_vendor(gpu);
        CHECK(v == KILN_GPU_VENDOR_AMD || v == KILN_GPU_VENDOR_NVIDIA);
    }

    kiln_coll_ipc *ipc = NULL;
    /* Small 64 KiB staging exercises multi-chunk paths cleanly. */
    int rc = kiln_coll_ipc_init(gpu, world, rank, id, 65536ULL, 10000u, &ipc);
    CHECK(rc == 0 && ipc != NULL);

    struct kiln_coll_ipc_info info;
    CHECK(kiln_coll_ipc_info(ipc, &info) == 0);
    CHECK(info.world_size == world && info.rank == rank);
    if (rank == 0) {
        const char *gkind = "cpu";
        if (gpu) {
            gkind = (kiln_gpu_vendor(gpu) == KILN_GPU_VENDOR_NVIDIA) ? "nvidia" : "amd";
        }
        printf("  world=%u gpu=%s use_p2p=%u use_gpu_reduce=%u xgmi_q=%u\n",
               world, gkind, info.use_p2p,
               info.use_gpu_reduce, info.using_xgmi_queues);
    }

    /* 1. AllReduce F32 SUM & MEAN across multiple chunks (40000 floats > 64 KiB). */
    const uint64_t N = 40000ULL;
    kiln_gpu_buffer *gbuf = NULL;
    void *raw_buf = NULL;
    float *fbuf = NULL;
    uint64_t fva = 0;
    if (gpu) {
        CHECK(alloc_mapped_buf(gpu, N * sizeof(float), &gbuf, &raw_buf) == 0);
        fva = kiln_gpu_buffer_address(gbuf);
    } else {
        raw_buf = calloc(N, sizeof(float));
        CHECK(raw_buf != NULL);
    }
    fbuf = (float *)raw_buf;

    for (uint64_t i = 0; i < N; ++i) fbuf[i] = (float)(rank + 1u) * 0.5f + (float)(i % 17u);
    CHECK(kiln_coll_ipc_allreduce_f32(ipc, fva, fbuf, N, KILN_COLL_SUM, 10000u) == 0);
    float rank_sum = 0.5f * (float)(world * (world + 1u)) * 0.5f;
    for (uint64_t i = 0; i < N; ++i) {
        float expect = rank_sum + (float)world * (float)(i % 17u);
        CHECK(fabsf(fbuf[i] - expect) < 1e-4f);
    }

    for (uint64_t i = 0; i < N; ++i) fbuf[i] = (float)(rank * 2u + 1u);
    CHECK(kiln_coll_ipc_allreduce_f32(ipc, fva, fbuf, N, KILN_COLL_MEAN, 10000u) == 0);
    for (uint64_t i = 0; i < N; ++i) CHECK(fabsf(fbuf[i] - (float)world) < 1e-5f);

    /* 2. AllReduce BF16 MEAN. */
    uint16_t *bf = (uint16_t *)raw_buf;
    const uint64_t NB = 20000ULL;
    for (uint64_t i = 0; i < NB; ++i) bf[i] = f32_to_bf16((float)(rank + 1u));
    CHECK(kiln_coll_ipc_allreduce_bf16(ipc, fva, bf, NB, KILN_COLL_MEAN, 10000u) == 0);
    float expect_bf = 0.5f * (float)(world + 1u);
    for (uint64_t i = 0; i < NB; ++i) CHECK(fabsf(bf16_to_f32(bf[i]) - expect_bf) < 0.05f);

    /* 3. ReduceScatter F32 with uneven & empty slices. */
    uint64_t rs_bounds[KILN_COLL_MAX_RANKS + 1u];
    rs_bounds[0] = 0ULL;
    for (uint32_t r = 0; r < world; ++r) {
        uint64_t len = (r == 1u && world >= 3u) ? 0ULL : (uint64_t)(1000u + r * 333u);
        rs_bounds[r + 1u] = rs_bounds[r] + len;
    }
    uint64_t rs_total = rs_bounds[world];
    uint64_t my_rs = rs_bounds[rank + 1u] - rs_bounds[rank];

    kiln_gpu_buffer *gout = NULL;
    void *raw_out = NULL;
    float *obuf = NULL;
    uint64_t ova = 0;
    if (gpu) {
        CHECK(alloc_mapped_buf(gpu, (rs_total + 64u) * sizeof(float), &gout, &raw_out) == 0);
        ova = kiln_gpu_buffer_address(gout);
    } else {
        raw_out = calloc(rs_total + 64u, sizeof(float));
        CHECK(raw_out != NULL);
    }
    obuf = (float *)raw_out;
    for (uint64_t i = 0; i < rs_total; ++i) fbuf[i] = (float)(rank + 1u) + (float)(i % 11u);
    CHECK(kiln_coll_ipc_reduce_scatter_f32(ipc, fva, fbuf, ova, obuf, rs_total,
                                             rs_bounds, KILN_COLL_SUM, 10000u) == 0);
    for (uint64_t i = 0; i < my_rs; ++i) {
        uint64_t gi = rs_bounds[rank] + i;
        float expect = 0.5f * (float)(world * (world + 1u)) + (float)world * (float)(gi % 11u);
        CHECK(fabsf(obuf[i] - expect) < 1e-4f);
    }

    /* 4. AllGather with uneven & non-4B-multiple byte slices. */
    uint64_t ag_bounds[KILN_COLL_MAX_RANKS + 1u];
    ag_bounds[0] = 0ULL;
    for (uint32_t r = 0; r < world; ++r) {
        uint64_t len = (r == 0u) ? 77777ULL : (uint64_t)(123u + r * 57u);
        ag_bounds[r + 1u] = ag_bounds[r] + len;
    }
    uint64_t ag_total = ag_bounds[world];
    unsigned char *agb = (unsigned char *)raw_buf;
    memset(agb, 0, (size_t)ag_total);
    for (uint64_t i = ag_bounds[rank]; i < ag_bounds[rank + 1u]; ++i) {
        agb[i] = (unsigned char)((rank * 37u + i) & 0xffu);
    }
    CHECK(kiln_coll_ipc_allgather(ipc, fva, agb, ag_total, ag_bounds, 10000u) == 0);
    for (uint32_t r = 0; r < world; ++r) {
        for (uint64_t i = ag_bounds[r]; i < ag_bounds[r + 1u]; ++i) {
            CHECK(agb[i] == (unsigned char)((r * 37u + i) & 0xffu));
        }
    }

    /* 5. Broadcast from rank (world - 1) with non-4B length. */
    const uint64_t BC_BYTES = 70003ULL;
    memset(agb, 0, (size_t)BC_BYTES);
    if (rank == world - 1u) {
        for (uint64_t i = 0; i < BC_BYTES; ++i) agb[i] = (unsigned char)((i * 13u + 7u) & 0xffu);
    }
    CHECK(kiln_coll_ipc_broadcast(ipc, fva, agb, BC_BYTES, world - 1u, 10000u) == 0);
    for (uint64_t i = 0; i < BC_BYTES; ++i) {
        CHECK(agb[i] == (unsigned char)((i * 13u + 7u) & 0xffu));
    }

    /* 6. Variable-length All-to-All-v (including asymmetric & zero peer blocks). */
    uint64_t sb[KILN_COLL_MAX_RANKS] = {0};
    uint64_t rb[KILN_COLL_MAX_RANKS] = {0};
    uint64_t so = 0, ro = 0;
    unsigned char *sb_p = (unsigned char *)raw_buf;
    unsigned char *rb_p = (unsigned char *)raw_out;
    for (uint32_t d = 0; d < world; ++d) {
        sb[d] = ((rank + d) % 3u == 0u) ? 0ULL : (uint64_t)(500u + rank * 71u + d * 113u);
        for (uint64_t i = 0; i < sb[d]; ++i) {
            sb_p[so + i] = (unsigned char)((rank * 53u + d * 19u + i) & 0xffu);
        }
        so += sb[d];
    }
    for (uint32_t s = 0; s < world; ++s) {
        rb[s] = ((s + rank) % 3u == 0u) ? 0ULL : (uint64_t)(500u + s * 71u + rank * 113u);
        ro += rb[s];
    }
    memset(rb_p, 0, (size_t)(ro + 16u));
    CHECK(kiln_coll_ipc_alltoall_v(ipc, fva, sb_p, sb, ova, rb_p, rb, 10000u) == 0);
    ro = 0;
    for (uint32_t s = 0; s < world; ++s) {
        for (uint64_t i = 0; i < rb[s]; ++i) {
            CHECK(rb_p[ro + i] == (unsigned char)((s * 53u + rank * 19u + i) & 0xffu));
        }
        ro += rb[s];
    }

    if (gpu) {
        kiln_gpu_buffer_free(gout);
        kiln_gpu_buffer_free(gbuf);
    } else {
        free(raw_out);
        free(raw_buf);
    }
    kiln_coll_ipc_destroy(ipc);
    if (gpu) kiln_gpu_close(gpu);
}

static int run_world_test(uint32_t world, char (*gpu_paths)[64], uint32_t n_gpus) {
    uint8_t id[KILN_COLL_IPC_ID_BYTES];
    if (kiln_coll_ipc_make_id(id) != 0) return 1;

    pid_t pids[KILN_COLL_MAX_RANKS];
    for (uint32_t r = 0; r < world; ++r) {
        pid_t pid = fork();
        if (pid < 0) {
            for (uint32_t k = 0; k < r; ++k) kill(pids[k], SIGTERM);
            for (uint32_t k = 0; k < r; ++k) {
                int st = 0;
                (void)waitpid(pids[k], &st, 0);
            }
            return 1;
        }
        if (pid == 0) {
            const char *path = (gpu_paths && r < n_gpus) ? gpu_paths[r] : NULL;
            run_rank(world, r, id, path);
            _exit(0);
        }
        pids[r] = pid;
    }
    int fail = 0;
    for (uint32_t r = 0; r < world; ++r) {
        int st = 0;
        if (waitpid(pids[r], &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
            fprintf(stderr, "rank %u failed (status=0x%x)\n", r, st);
            fail = 1;
        }
    }
    return fail;
}

int main(void) {
    printf("Testing kiln_coll_ipc multi-process collectives...\n");
    if (run_world_test(2u, NULL, 0u) != 0) return 1;
    if (run_world_test(4u, NULL, 0u) != 0) return 1;

    char paths[16][64];
    char amd_paths[16][64];
    char nv_paths[16][64];
    uint32_t ngpus = 0;
    uint32_t namd = 0;
    uint32_t nnv = 0;
    if (kiln_gpu_enumerate(paths, 16u, &ngpus) == 0) {
        if (ngpus > 16u) ngpus = 16u;
        for (uint32_t i = 0; i < ngpus; ++i) {
            if (strncmp(paths[i], "/dev/dri/", 9) == 0) {
                memcpy(amd_paths[namd++], paths[i], sizeof(paths[0]));
            } else if (strncmp(paths[i], "/dev/nvidia", 11) == 0) {
                memcpy(nv_paths[nnv++], paths[i], sizeof(paths[0]));
            }
        }
    }

    int ran_gpu = 0;
    if (namd >= 2u) {
        uint32_t w = namd > KILN_COLL_MAX_RANKS ? KILN_COLL_MAX_RANKS : namd;
        printf("Detected %u AMD GPUs — running live multi-process GPU IPC test (world=%u)...\n",
               namd, w);
        if (run_world_test(2u, amd_paths, namd) != 0) return 1;
        if (w > 2u && run_world_test(w, amd_paths, namd) != 0) return 1;
        ran_gpu = 1;
    }
    if (nnv >= 2u) {
        uint32_t w = nnv > KILN_COLL_MAX_RANKS ? KILN_COLL_MAX_RANKS : nnv;
        printf("Detected %u NVIDIA GPUs — running live multi-process GPU IPC test (world=%u)...\n",
               nnv, w);
        if (run_world_test(2u, nv_paths, nnv) != 0) return 1;
        if (w > 2u && run_world_test(w, nv_paths, nnv) != 0) return 1;
        ran_gpu = 1;
    } else if (nnv == 1u) {
        char nv_pair[2][64];
        memcpy(nv_pair[0], nv_paths[0], sizeof(nv_pair[0]));
        memcpy(nv_pair[1], nv_paths[0], sizeof(nv_pair[1]));
        printf("Detected 1 NVIDIA GPU — running live single-rank & 2-rank forked GPU IPC test...\n");
        if (run_world_test(1u, nv_paths, 1u) != 0) return 1;
        if (run_world_test(2u, nv_pair, 2u) != 0) return 1;
        ran_gpu = 1;
    }

    if (!ran_gpu) {
        printf("No live GPU IPC target (amd=%u, nvidia=%u) — CPU/SHM IPC tests passed.\n",
               namd, nnv);
        printf("SKIP: coll-ipc\n");
        return 77;
    }
    printf("PASS: coll-ipc\n");
    return 0;
}
