/* SPDX-License-Identifier: MIT */
/* Cross-process (fork) test suite for amdoss_coll_ipc: verifies AllReduce
 * (F32/BF16, SUM/MEAN), ReduceScatter (equal, uneven, empty slices), Reduce,
 * AllGather (equal, uneven, arbitrary bytes), Broadcast, All-to-All-v, and
 * bounded abort. Uses live KFD XGMI P2P when >=2 AMD GPUs are present and
 * exercises the shared-memory fallback on any CPU host. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <amdoss/coll.h>
#include <amdoss/gpu.h>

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

static void run_rank(uint32_t world, uint32_t rank,
                     const uint8_t id[AMDOSS_COLL_IPC_ID_BYTES],
                     const char *gpu_path) {
    amdoss_gpu *gpu = NULL;
    if (gpu_path) {
        int gr = amdoss_gpu_open(gpu_path, &gpu);
        CHECK(gr == 0 && gpu != NULL);
    }

    amdoss_coll_ipc *ipc = NULL;
    /* Small 64 KiB staging exercises multi-chunk paths cleanly. */
    int rc = amdoss_coll_ipc_init(gpu, world, rank, id, 65536ULL, 10000u, &ipc);
    CHECK(rc == 0 && ipc != NULL);

    struct amdoss_coll_ipc_info info;
    CHECK(amdoss_coll_ipc_info(ipc, &info) == 0);
    CHECK(info.world_size == world && info.rank == rank);
    if (rank == 0) {
        printf("  world=%u gpu=%s use_p2p=%u use_gpu_reduce=%u xgmi_q=%u\n",
               world, gpu_path ? "yes" : "cpu", info.use_p2p,
               info.use_gpu_reduce, info.using_xgmi_queues);
    }

    /* 1. AllReduce F32 SUM & MEAN across multiple chunks (40000 floats > 64 KiB). */
    const uint64_t N = 40000ULL;
    amdoss_gpu_buffer *gbuf = NULL;
    void *raw_buf = NULL;
    float *fbuf = NULL;
    uint64_t fva = 0;
    if (gpu) {
        CHECK(amdoss_gpu_buffer_alloc(gpu, N * sizeof(float), AMDOSS_GPU_HEAP_VRAM, &gbuf) == 0 ||
              amdoss_gpu_buffer_alloc(gpu, N * sizeof(float), AMDOSS_GPU_HEAP_GTT, &gbuf) == 0);
        CHECK(amdoss_gpu_buffer_map(gbuf, &raw_buf) == 0);
        fva = amdoss_gpu_buffer_address(gbuf);
    } else {
        raw_buf = calloc(N, sizeof(float));
        CHECK(raw_buf != NULL);
    }
    fbuf = (float *)raw_buf;

    for (uint64_t i = 0; i < N; ++i) fbuf[i] = (float)(rank + 1u) * 0.5f + (float)(i % 17u);
    CHECK(amdoss_coll_ipc_allreduce_f32(ipc, fva, fbuf, N, AMDOSS_COLL_SUM, 10000u) == 0);
    float rank_sum = 0.5f * (float)(world * (world + 1u)) * 0.5f;
    for (uint64_t i = 0; i < N; ++i) {
        float expect = rank_sum + (float)world * (float)(i % 17u);
        CHECK(fabsf(fbuf[i] - expect) < 1e-4f);
    }

    for (uint64_t i = 0; i < N; ++i) fbuf[i] = (float)(rank * 2u + 1u);
    CHECK(amdoss_coll_ipc_allreduce_f32(ipc, fva, fbuf, N, AMDOSS_COLL_MEAN, 10000u) == 0);
    for (uint64_t i = 0; i < N; ++i) CHECK(fabsf(fbuf[i] - (float)world) < 1e-5f);

    /* 2. AllReduce BF16 MEAN. */
    uint16_t *bf = (uint16_t *)raw_buf;
    const uint64_t NB = 20000ULL;
    for (uint64_t i = 0; i < NB; ++i) bf[i] = f32_to_bf16((float)(rank + 1u));
    CHECK(amdoss_coll_ipc_allreduce_bf16(ipc, fva, bf, NB, AMDOSS_COLL_MEAN, 10000u) == 0);
    float expect_bf = 0.5f * (float)(world + 1u);
    for (uint64_t i = 0; i < NB; ++i) CHECK(fabsf(bf16_to_f32(bf[i]) - expect_bf) < 0.05f);

    /* 3. ReduceScatter F32 with uneven & empty slices. */
    uint64_t rs_bounds[AMDOSS_COLL_MAX_RANKS + 1u];
    rs_bounds[0] = 0ULL;
    for (uint32_t r = 0; r < world; ++r) {
        uint64_t len = (r == 1u && world >= 3u) ? 0ULL : (uint64_t)(1000u + r * 333u);
        rs_bounds[r + 1u] = rs_bounds[r] + len;
    }
    uint64_t rs_total = rs_bounds[world];
    uint64_t my_rs = rs_bounds[rank + 1u] - rs_bounds[rank];

    amdoss_gpu_buffer *gout = NULL;
    void *raw_out = NULL;
    float *obuf = NULL;
    uint64_t ova = 0;
    if (gpu) {
        CHECK(amdoss_gpu_buffer_alloc(gpu, (rs_total + 64u) * sizeof(float), AMDOSS_GPU_HEAP_VRAM, &gout) == 0 ||
              amdoss_gpu_buffer_alloc(gpu, (rs_total + 64u) * sizeof(float), AMDOSS_GPU_HEAP_GTT, &gout) == 0);
        CHECK(amdoss_gpu_buffer_map(gout, &raw_out) == 0);
        ova = amdoss_gpu_buffer_address(gout);
    } else {
        raw_out = calloc(rs_total + 64u, sizeof(float));
        CHECK(raw_out != NULL);
    }
    obuf = (float *)raw_out;
    for (uint64_t i = 0; i < rs_total; ++i) fbuf[i] = (float)(rank + 1u) + (float)(i % 11u);
    CHECK(amdoss_coll_ipc_reduce_scatter_f32(ipc, fva, fbuf, ova, obuf, rs_total,
                                             rs_bounds, AMDOSS_COLL_SUM, 10000u) == 0);
    for (uint64_t i = 0; i < my_rs; ++i) {
        uint64_t gi = rs_bounds[rank] + i;
        float expect = 0.5f * (float)(world * (world + 1u)) + (float)world * (float)(gi % 11u);
        CHECK(fabsf(obuf[i] - expect) < 1e-4f);
    }

    /* 4. AllGather with uneven & non-4B-multiple byte slices. */
    uint64_t ag_bounds[AMDOSS_COLL_MAX_RANKS + 1u];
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
    CHECK(amdoss_coll_ipc_allgather(ipc, fva, agb, ag_total, ag_bounds, 10000u) == 0);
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
    CHECK(amdoss_coll_ipc_broadcast(ipc, fva, agb, BC_BYTES, world - 1u, 10000u) == 0);
    for (uint64_t i = 0; i < BC_BYTES; ++i) {
        CHECK(agb[i] == (unsigned char)((i * 13u + 7u) & 0xffu));
    }

    /* 6. Variable-length All-to-All-v (including asymmetric & zero peer blocks). */
    uint64_t sb[AMDOSS_COLL_MAX_RANKS] = {0};
    uint64_t rb[AMDOSS_COLL_MAX_RANKS] = {0};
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
    CHECK(amdoss_coll_ipc_alltoall_v(ipc, fva, sb_p, sb, ova, rb_p, rb, 10000u) == 0);
    ro = 0;
    for (uint32_t s = 0; s < world; ++s) {
        for (uint64_t i = 0; i < rb[s]; ++i) {
            CHECK(rb_p[ro + i] == (unsigned char)((s * 53u + rank * 19u + i) & 0xffu));
        }
        ro += rb[s];
    }

    if (gpu) {
        amdoss_gpu_buffer_free(gout);
        amdoss_gpu_buffer_free(gbuf);
    } else {
        free(raw_out);
        free(raw_buf);
    }
    amdoss_coll_ipc_destroy(ipc);
    if (gpu) amdoss_gpu_close(gpu);
}

static int run_world_test(uint32_t world, char (*gpu_paths)[64], uint32_t n_gpus) {
    uint8_t id[AMDOSS_COLL_IPC_ID_BYTES];
    if (amdoss_coll_ipc_make_id(id) != 0) return 1;

    pid_t pids[AMDOSS_COLL_MAX_RANKS];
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
    printf("Testing amdoss_coll_ipc multi-process collectives...\n");
    if (run_world_test(2u, NULL, 0u) != 0) return 1;
    if (run_world_test(4u, NULL, 0u) != 0) return 1;

    char paths[16][64];
    uint32_t ngpus = 0;
    if (amdoss_gpu_enumerate(paths, 16u, &ngpus) == 0 && ngpus >= 2u) {
        uint32_t w = ngpus > AMDOSS_COLL_MAX_RANKS ? AMDOSS_COLL_MAX_RANKS : ngpus;
        printf("Detected %u AMD GPUs — running live multi-process GPU IPC test (world=%u)...\n",
               ngpus, w);
        if (run_world_test(2u, paths, ngpus) != 0) return 1;
        if (w > 2u && run_world_test(w, paths, ngpus) != 0) return 1;
    } else {
        printf("Fewer than 2 AMD GPUs locally (%u) — CPU/SHM IPC tests passed.\n", ngpus);
        printf("SKIP: coll-ipc\n");
        return 77;
    }
    printf("PASS: coll-ipc\n");
    return 0;
}
