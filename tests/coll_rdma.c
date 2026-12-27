/* SPDX-License-Identifier: MIT */
/* Offline unit test for multi-node ConnectX-7 RDMA / TCP collective engine
 * (kiln_coll_net_*). Tests RDMA HCA probing + 4-rank loopback multi-threaded
 * Barrier, deterministic AllReduce F32/BF16, ReduceScatter, AllGather, and
 * variable-length EP All-to-All-v with zero GPU or RDMA hardware required. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <kiln/coll.h>
#include <kiln/gpu.h>
#include <kiln/ops.h>

#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        return (void *)(intptr_t)1; \
    } \
} while (0)

#define W_TEST 4u

struct worker_arg {
    uint32_t rank;
    uint32_t world_size;
    uint16_t port;
    const char *master_addr;
    int init_rc;
    int hostname_only;
    float ar_f32_out[1027];
    uint16_t ar_bf16_out[515];
};

static uint16_t pick_free_port(void) {
    for (int attempt = 0; attempt < 16; ++attempt) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return 0;
        struct sockaddr_in sin;
        memset(&sin, 0, sizeof(sin));
        sin.sin_family = AF_INET;
        sin.sin_addr.s_addr = htonl(INADDR_ANY);
        sin.sin_port = 0;
        if (bind(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
            int err = errno;
            close(fd);
            if (err == EADDRINUSE) continue;
            return 0;
        }
        socklen_t sl = sizeof(sin);
        if (getsockname(fd, (struct sockaddr *)&sin, &sl) != 0) {
            close(fd);
            return 0;
        }
        uint16_t port = ntohs(sin.sin_port);
        close(fd);
        if (port != 0) return port;
    }
    return 0;
}

static void *worker_fn(void *p) {
    struct worker_arg *a = (struct worker_arg *)p;
    struct kiln_coll_net_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.master_addr = a->master_addr ? a->master_addr : "127.0.0.1";
    cfg.master_port = a->port;
    cfg.world_size = a->world_size;
    cfg.rank = a->rank;
    cfg.staging_bytes = 65536u;
    cfg.timeout_ms = 10000u;
    cfg.force_tcp = 1;

    kiln_coll_net *net = NULL;
    a->init_rc = kiln_coll_net_init(&cfg, &net);
    if (a->init_rc != 0) return (void *)(intptr_t)2;

    struct kiln_coll_net_info info;
    CHECK(kiln_coll_net_info(net, &info) == 0);
    CHECK(info.world_size == a->world_size);
    CHECK(info.rank == a->rank);
    CHECK(info.using_rdma == 0u);
    CHECK(strcmp(info.transport, "tcp") == 0);
    CHECK(kiln_coll_net_has_dmabuf_rdma(net) == 0);

    /* 1. Barrier */
    CHECK(kiln_coll_net_barrier(net) == 0);

    if (a->hostname_only) {
        kiln_coll_net_destroy(net);
        return NULL;
    }

    /* 2. AllReduce F32 (SUM, odd length 1027 to test shard + tail) */
    for (uint32_t i = 0; i < 1027u; ++i) {
        a->ar_f32_out[i] = (float)(a->rank + 1u) * 0.25f + (float)(i % 37u) * 0.125f;
    }
    CHECK(kiln_coll_net_allreduce_f32(net, a->ar_f32_out, 1027u, KILN_COLL_SUM) == 0);
    for (uint32_t i = 0; i < 1027u; ++i) {
        float want = 2.5f + 4.0f * (float)(i % 37u) * 0.125f;
        CHECK(fabsf(a->ar_f32_out[i] - want) < 1e-5f);
    }

    /* 3. AllReduce BF16 (MEAN, odd length 515) */
    for (uint32_t i = 0; i < 515u; ++i) {
        float v = (float)(a->rank + 1u) * 0.5f + (float)(i & 15u) * 0.25f;
        a->ar_bf16_out[i] = kiln_opt_f32_to_bf16_rn(v);
    }
    CHECK(kiln_coll_net_allreduce_bf16(net, a->ar_bf16_out, 515u, KILN_COLL_MEAN) == 0);
    for (uint32_t i = 0; i < 515u; ++i) {
        float want = 1.25f + (float)(i & 15u) * 0.25f;
        float got = kiln_opt_bf16_to_f32(a->ar_bf16_out[i]);
        CHECK(fabsf(got - want) < 0.02f);
    }

    /* 4. ReduceScatter F32 + AllGather roundtrip */
    float rs_in[256], rs_out[64], ag_out[256];
    for (uint32_t i = 0; i < 256u; ++i) rs_in[i] = (float)(a->rank + 1u) + (float)(i & 31u) * 0.5f;
    CHECK(kiln_coll_net_reduce_scatter_f32(net, rs_in, rs_out, 64u, KILN_COLL_SUM) == 0);
    CHECK(kiln_coll_net_allgather(net, rs_out, ag_out, 64u * sizeof(float)) == 0);
    for (uint32_t i = 0; i < 256u; ++i) {
        float want = 10.0f + 4.0f * (float)(i & 31u) * 0.5f;
        CHECK(fabsf(ag_out[i] - want) < 1e-4f);
    }

    /* 5. Variable-length EP All-to-All-v */
    uint64_t sb[W_TEST], rb[W_TEST];
    uint32_t s_words = 0, r_words = 0;
    for (uint32_t p = 0; p < W_TEST; ++p) {
        sb[p] = (uint64_t)((a->rank * 3u + p * 5u + 1u) * 4u);
        rb[p] = (uint64_t)((p * 3u + a->rank * 5u + 1u) * 4u);
        s_words += (uint32_t)(sb[p] / 4u);
        r_words += (uint32_t)(rb[p] / 4u);
    }
    uint32_t *ep_send = malloc(s_words * sizeof(uint32_t));
    uint32_t *ep_recv = calloc(r_words, sizeof(uint32_t));
    CHECK(ep_send != NULL && ep_recv != NULL);
    uint32_t pos = 0;
    for (uint32_t d = 0; d < W_TEST; ++d) {
        uint32_t nw = (uint32_t)(sb[d] / 4u);
        for (uint32_t k = 0; k < nw; ++k) ep_send[pos++] = (a->rank << 24) | (d << 16) | k;
    }
    CHECK(kiln_coll_net_ep_alltoall_v(net, ep_send, sb, ep_recv, rb) == 0);
    pos = 0;
    for (uint32_t s = 0; s < W_TEST; ++s) {
        uint32_t nw = (uint32_t)(rb[s] / 4u);
        for (uint32_t k = 0; k < nw; ++k) {
            uint32_t want = (s << 24) | (a->rank << 16) | k;
            CHECK(ep_recv[pos++] == want);
        }
    }
    free(ep_send);
    free(ep_recv);

    kiln_coll_net_destroy(net);
    return NULL;
}

static int run_workers_with_retry(uint32_t world_size, const char *master_addr,
                                  int hostname_only, struct worker_arg args[W_TEST]) {
    for (int attempt = 0; attempt < 8; ++attempt) {
        uint16_t port = pick_free_port();
        if (port == 0) {
            fprintf(stderr, "FAIL: pick_free_port\n");
            return 1;
        }

        pthread_t th[W_TEST];
        memset(args, 0, sizeof(args[0]) * world_size);
        for (uint32_t r = 0; r < world_size; ++r) {
            args[r].rank = r;
            args[r].world_size = world_size;
            args[r].port = port;
            args[r].master_addr = master_addr;
            args[r].hostname_only = hostname_only;
            if (pthread_create(&th[r], NULL, worker_fn, &args[r]) != 0) {
                for (uint32_t k = 0; k < r; ++k) pthread_join(th[k], NULL);
                fprintf(stderr, "FAIL: pthread_create rank %u\n", r);
                return 1;
            }
        }

        int failed = 0;
        for (uint32_t r = 0; r < world_size; ++r) {
            void *ret = NULL;
            pthread_join(th[r], &ret);
            if (ret != NULL) failed = 1;
        }
        if (!failed) return 0;
        if (args[0].init_rc == -EADDRINUSE && attempt + 1 < 8) continue;
        fprintf(stderr, "FAIL: coll-rdma worker suite failed (rank0 init_rc=%d)\n", args[0].init_rc);
        return 1;
    }
    return 1;
}

static int gpu_stage_copy_in(kiln_gpu *gpu, kiln_gpu_buffer *dst,
                             const void *src, uint64_t bytes) {
    void *p = NULL;
    if (kiln_gpu_buffer_map(dst, &p) == 0 && p != NULL) {
        memcpy(p, src, (size_t)bytes);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        return 0;
    }
    kiln_gpu_buffer *stg = NULL;
    int r = kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &stg);
    if (r != 0) return r;
    r = kiln_gpu_buffer_map(stg, &p);
    if (r == 0 && p != NULL) {
        memcpy(p, src, (size_t)bytes);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        r = kiln_gpu_copy(gpu, dst, 0ULL, stg, 0ULL, bytes);
    }
    kiln_gpu_buffer_free(stg);
    return r;
}

static int gpu_stage_copy_out(kiln_gpu *gpu, kiln_gpu_buffer *src,
                              void *dst, uint64_t bytes) {
    void *p = NULL;
    if (kiln_gpu_buffer_map(src, &p) == 0 && p != NULL) {
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        memcpy(dst, p, (size_t)bytes);
        return 0;
    }
    kiln_gpu_buffer *stg = NULL;
    int r = kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &stg);
    if (r != 0) return r;
    r = kiln_gpu_buffer_map(stg, &p);
    if (r == 0 && p != NULL) {
        r = kiln_gpu_copy(gpu, stg, 0ULL, src, 0ULL, bytes);
        if (r == 0) {
            r = kiln_gpu_wait_idle(gpu, 10000u);
        }
        if (r == 0) {
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            memcpy(dst, p, (size_t)bytes);
        }
    }
    kiln_gpu_buffer_free(stg);
    return r;
}

static void run_gpu_rank(uint32_t rank, uint16_t port, const char *gpu_path,
                         int force_tcp) {
    kiln_gpu *gpu = NULL;
    if (kiln_gpu_open(gpu_path, &gpu) != 0 || !gpu) {
        fprintf(stderr, "FAIL: kiln_gpu_open(%s) on rank %u\n", gpu_path, rank);
        _exit(1);
    }

    struct kiln_coll_net_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.master_addr = "127.0.0.1";
    cfg.master_port = port;
    cfg.world_size = 2u;
    cfg.rank = rank;
    cfg.staging_bytes = 65536u;
    cfg.timeout_ms = 10000u;
    cfg.force_tcp = force_tcp;
    cfg.gpu = gpu;

    kiln_coll_net *net = NULL;
    int rc = kiln_coll_net_init(&cfg, &net);
    if (rc != 0 || !net) {
        fprintf(stderr, "FAIL: kiln_coll_net_init(gpu) rank %u rc=%d\n", rank, rc);
        kiln_gpu_close(gpu);
        _exit(rc == -EADDRINUSE ? 2 : 1);
    }

    struct kiln_coll_net_info info;
    if (kiln_coll_net_info(net, &info) != 0) _exit(1);

    /* 1. Mapped GPU buffer (GTT / unified memory) F32 SUM/MEAN + BF16 MEAN + dmabuf probe. */
    const uint64_t NF = 1027u;
    const uint64_t NB = 515u;
    const uint64_t BUF_BYTES = 16384ULL;
    kiln_gpu_buffer *gbuf = NULL;
    if (kiln_gpu_buffer_alloc(gpu, BUF_BYTES, KILN_GPU_HEAP_GTT, &gbuf) != 0) _exit(1);

    int dmabuf_fd = -1;
    int dmabuf_rc = kiln_gpu_buffer_export_dmabuf(gbuf, &dmabuf_fd);
    if (dmabuf_rc == 0 && dmabuf_fd >= 0) close(dmabuf_fd);
    if (rank == 0u) {
        printf("  gpu loopback (%s, transport=%s, dmabuf_rdma=%d, gpu_dmabuf_export=%s)\n",
               (kiln_gpu_vendor(gpu) == KILN_GPU_VENDOR_NVIDIA) ? "nvidia" : "amd",
               info.transport, kiln_coll_net_has_dmabuf_rdma(net),
               (dmabuf_rc == 0) ? "ok" : "unsupported");
        fflush(stdout);
    }

    /* Undersized buffer check */
    if (kiln_coll_net_allreduce_f32_gpu(net, gbuf, BUF_BYTES, KILN_COLL_SUM) != -EINVAL) _exit(1);
    if (kiln_coll_net_allreduce_bf16_gpu(net, gbuf, BUF_BYTES, KILN_COLL_SUM) != -EINVAL) _exit(1);

    float host_f[1027];
    for (uint64_t i = 0; i < NF; ++i) {
        host_f[i] = (float)(rank + 1u) * 0.5f + (float)(i % 29u) * 0.125f;
    }
    if (gpu_stage_copy_in(gpu, gbuf, host_f, NF * sizeof(float)) != 0) _exit(1);
    if (kiln_coll_net_allreduce_f32_gpu(net, gbuf, NF, KILN_COLL_SUM) != 0) _exit(1);
    if (gpu_stage_copy_out(gpu, gbuf, host_f, NF * sizeof(float)) != 0) _exit(1);
    for (uint64_t i = 0; i < NF; ++i) {
        float want = 1.5f + 2.0f * (float)(i % 29u) * 0.125f;
        if (fabsf(host_f[i] - want) > 1e-5f) {
            fprintf(stderr, "FAIL: gpu F32 SUM mismatch at %llu: got=%f want=%f\n",
                    (unsigned long long)i, host_f[i], want);
            _exit(1);
        }
    }

    uint16_t host_bf[515];
    for (uint64_t i = 0; i < NB; ++i) {
        float v = (float)(rank + 1u) * 1.0f + (float)(i & 15u) * 0.25f;
        host_bf[i] = kiln_opt_f32_to_bf16_rn(v);
    }
    if (gpu_stage_copy_in(gpu, gbuf, host_bf, NB * sizeof(uint16_t)) != 0) _exit(1);
    if (kiln_coll_net_allreduce_bf16_gpu(net, gbuf, NB, KILN_COLL_MEAN) != 0) _exit(1);
    if (gpu_stage_copy_out(gpu, gbuf, host_bf, NB * sizeof(uint16_t)) != 0) _exit(1);
    for (uint64_t i = 0; i < NB; ++i) {
        float want = 1.5f + (float)(i & 15u) * 0.25f;
        float got = kiln_opt_bf16_to_f32(host_bf[i]);
        if (fabsf(got - want) > 0.02f) {
            fprintf(stderr, "FAIL: gpu BF16 MEAN mismatch at %llu: got=%f want=%f\n",
                    (unsigned long long)i, got, want);
            _exit(1);
        }
    }
    kiln_gpu_buffer_free(gbuf);

    /* 2. Device-local VRAM_DEVICE buffer test (exercises kiln_gpu_copy fallback
     *    when CPU map is unavailable, or direct dmabuf RDMA when RDMA active). */
    kiln_gpu_buffer *vbuf = NULL;
    if (kiln_gpu_buffer_alloc(gpu, BUF_BYTES, KILN_GPU_HEAP_VRAM_DEVICE, &vbuf) == 0 && vbuf) {
        int vdma_fd = -1;
        int vdma_rc = kiln_gpu_buffer_export_dmabuf(vbuf, &vdma_fd);
        if (vdma_rc == 0 && vdma_fd >= 0) close(vdma_fd);
        if (rank == 0u) {
            printf("  gpu VRAM_DEVICE dmabuf_export=%s\n",
                   (vdma_rc == 0) ? "ok" : "unsupported");
            fflush(stdout);
        }
        for (uint64_t i = 0; i < NF; ++i) {
            host_f[i] = (float)(rank * 3u + 1u) + (float)(i % 13u) * 0.25f;
        }
        if (gpu_stage_copy_in(gpu, vbuf, host_f, NF * sizeof(float)) == 0) {
            if (kiln_coll_net_allreduce_f32_gpu(net, vbuf, NF, KILN_COLL_MEAN) != 0) _exit(1);
            if (gpu_stage_copy_out(gpu, vbuf, host_f, NF * sizeof(float)) != 0) _exit(1);
            for (uint64_t i = 0; i < NF; ++i) {
                float want = 2.5f + (float)(i % 13u) * 0.25f;
                if (fabsf(host_f[i] - want) > 1e-4f) {
                    fprintf(stderr, "FAIL: gpu VRAM_DEVICE F32 MEAN mismatch at %llu\n",
                            (unsigned long long)i);
                    _exit(1);
                }
            }
        }
        kiln_gpu_buffer_free(vbuf);
    }

    kiln_coll_net_destroy(net);
    kiln_gpu_close(gpu);
    fflush(stdout);
    _exit(0);
}

static int run_gpu_loopback_test(const char *path0, const char *path1, int force_tcp) {
    for (int attempt = 0; attempt < 8; ++attempt) {
        uint16_t port = pick_free_port();
        if (port == 0) return 1;
        pid_t pids[2];
        const char *paths[2] = { path0, path1 };
        fflush(stdout);
        for (uint32_t r = 0; r < 2u; ++r) {
            pid_t pid = fork();
            if (pid < 0) {
                if (r == 1u) {
                    kill(pids[0], SIGTERM);
                    (void)waitpid(pids[0], NULL, 0);
                }
                return 1;
            }
            if (pid == 0) run_gpu_rank(r, port, paths[r], force_tcp);
            pids[r] = pid;
        }
        int fail = 0;
        int retry = 0;
        fflush(stdout);
        for (uint32_t r = 0; r < 2u; ++r) {
            int st = 0;
            if (waitpid(pids[r], &st, 0) < 0 || !WIFEXITED(st)) {
                fail = 1;
            } else if (WEXITSTATUS(st) == 2) {
                retry = 1;
            } else if (WEXITSTATUS(st) != 0) {
                fail = 1;
            }
        }
        if (!fail && !retry) return 0;
        if (retry && attempt + 1 < 8) continue;
        return 1;
    }
    return 1;
}

int main(void) {
    /* Probe RDMA HCAs (must succeed cleanly even with 0 HCAs). */
    struct kiln_coll_net_hca hcas[8];
    uint32_t nhca = 0;
    if (kiln_coll_net_probe(hcas, 8, &nhca) != 0) {
        fprintf(stderr, "FAIL: kiln_coll_net_probe returned error\n");
        return 1;
    }
    if (kiln_coll_net_has_dmabuf_rdma(NULL) != 0) {
        fprintf(stderr, "FAIL: kiln_coll_net_has_dmabuf_rdma(NULL) != 0\n");
        return 1;
    }
    if (kiln_coll_net_allreduce_f32_gpu(NULL, NULL, 16u, KILN_COLL_SUM) != -EINVAL ||
        kiln_coll_net_allreduce_bf16_gpu(NULL, NULL, 16u, KILN_COLL_SUM) != -EINVAL) {
        fprintf(stderr, "FAIL: NULL guard on gpu allreduce\n");
        return 1;
    }

    struct worker_arg args[W_TEST];
    if (run_workers_with_retry(W_TEST, "127.0.0.1", 0, args) != 0) return 1;

    /* Verify bit-identical F32 & BF16 AllReduce across all 4 ranks. */
    for (uint32_t r = 1u; r < W_TEST; ++r) {
        if (memcmp(args[0].ar_f32_out, args[r].ar_f32_out, sizeof(args[0].ar_f32_out)) != 0) {
            fprintf(stderr, "FAIL: non-deterministic F32 AllReduce on rank %u\n", r);
            return 1;
        }
        if (memcmp(args[0].ar_bf16_out, args[r].ar_bf16_out, sizeof(args[0].ar_bf16_out)) != 0) {
            fprintf(stderr, "FAIL: non-deterministic BF16 AllReduce on rank %u\n", r);
            return 1;
        }
    }

    /* Verify hostname resolution via getaddrinfo() on rank 0 when "localhost" resolves. */
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo("localhost", NULL, &hints, &res) == 0 && res != NULL) {
        freeaddrinfo(res);
        struct worker_arg hargs[W_TEST];
        if (run_workers_with_retry(2u, "localhost", 1, hargs) != 0) return 1;
    }

    /* Live GPU buffer AllReduce F32/BF16 + dma-buf export probe when GPU(s) exist. */
    char gpu_paths[16][64];
    uint32_t ngpus = 0u;
    if (kiln_gpu_enumerate(gpu_paths, 16u, &ngpus) == 0 && ngpus > 0u) {
        const char *p0 = gpu_paths[0];
        const char *p1 = (ngpus >= 2u) ? gpu_paths[1] : gpu_paths[0];
        if (run_gpu_loopback_test(p0, p1, 1) != 0) {
            fprintf(stderr, "FAIL: coll-rdma live GPU loopback TCP test failed\n");
            return 1;
        }
        if (nhca > 0u) {
            if (run_gpu_loopback_test(p0, p1, 0) != 0) {
                fprintf(stderr, "FAIL: coll-rdma live GPU loopback RDMA test failed\n");
                return 1;
            }
        }
    }

    printf("PASS: coll-rdma verified (rdma_hcas=%u, gpus=%u, %ux loopback Barrier/AllReduce F32+BF16/ReduceScatter/AllGather/EP AllToAll-v bit-exact)\n",
           nhca, ngpus, W_TEST);
    return 0;
}
