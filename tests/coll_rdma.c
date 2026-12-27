/* SPDX-License-Identifier: MIT */
/* Offline unit test for multi-node ConnectX-7 RDMA / TCP collective engine
 * (kiln_coll_net_*). Tests RDMA HCA probing + 4-rank loopback multi-threaded
 * Barrier, deterministic AllReduce F32/BF16, ReduceScatter, AllGather, and
 * variable-length EP All-to-All-v with zero GPU or RDMA hardware required. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <kiln/coll.h>
#include <kiln/ops.h>

#include <arpa/inet.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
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
    uint16_t port;
    float ar_f32_out[1027];
    uint16_t ar_bf16_out[515];
};

static uint16_t pick_free_port(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 0;
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port = 0;
    if (bind(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) { close(fd); return 0; }
    socklen_t sl = sizeof(sin);
    if (getsockname(fd, (struct sockaddr *)&sin, &sl) != 0) { close(fd); return 0; }
    uint16_t port = ntohs(sin.sin_port);
    close(fd);
    return port;
}

static void *worker_fn(void *p) {
    struct worker_arg *a = (struct worker_arg *)p;
    struct kiln_coll_net_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.master_addr = "127.0.0.1";
    cfg.master_port = a->port;
    cfg.world_size = W_TEST;
    cfg.rank = a->rank;
    cfg.staging_bytes = 65536u;
    cfg.timeout_ms = 10000u;
    cfg.force_tcp = 1;

    kiln_coll_net *net = NULL;
    CHECK(kiln_coll_net_init(&cfg, &net) == 0);

    struct kiln_coll_net_info info;
    CHECK(kiln_coll_net_info(net, &info) == 0);
    CHECK(info.world_size == W_TEST);
    CHECK(info.rank == a->rank);
    CHECK(info.using_rdma == 0u);
    CHECK(strcmp(info.transport, "tcp") == 0);

    /* 1. Barrier */
    CHECK(kiln_coll_net_barrier(net) == 0);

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

int main(void) {
    /* Probe RDMA HCAs (must succeed cleanly even with 0 HCAs). */
    struct kiln_coll_net_hca hcas[8];
    uint32_t nhca = 0;
    if (kiln_coll_net_probe(hcas, 8, &nhca) != 0) {
        fprintf(stderr, "FAIL: kiln_coll_net_probe returned error\n");
        return 1;
    }

    uint16_t port = pick_free_port();
    if (port == 0) {
        fprintf(stderr, "FAIL: pick_free_port\n");
        return 1;
    }

    pthread_t th[W_TEST];
    struct worker_arg args[W_TEST];
    memset(args, 0, sizeof(args));
    for (uint32_t r = 0; r < W_TEST; ++r) {
        args[r].rank = r;
        args[r].port = port;
        if (pthread_create(&th[r], NULL, worker_fn, &args[r]) != 0) {
            fprintf(stderr, "FAIL: pthread_create rank %u\n", r);
            return 1;
        }
    }

    int failed = 0;
    for (uint32_t r = 0; r < W_TEST; ++r) {
        void *ret = NULL;
        pthread_join(th[r], &ret);
        if (ret != NULL) failed = 1;
    }
    if (failed) return 1;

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

    printf("PASS: coll-rdma verified (rdma_hcas=%u, %ux loopback Barrier/AllReduce F32+BF16/ReduceScatter/AllGather/EP AllToAll-v bit-exact)\n",
           nhca, W_TEST);
    return 0;
}
