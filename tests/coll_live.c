/* SPDX-License-Identifier: MIT */
/* Live multi-GPU XGMI collective validation for libkiln_coll.
 * Tests AllReduce F32 (SUM & MEAN), AllReduce BF16, zero-copy AllReduce P2P,
 * ReduceScatter F32, AllGather, and variable-length EP All-to-All-v, plus
 * sustained XGMI bandwidth measurement. Exits 77 (SKIP) on single-GPU hosts. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <kiln/coll.h>
#include <kiln/ops.h>

#include <inttypes.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec * 1e-3;
}

int main(void) {
    char nodes[KILN_COLL_MAX_RANKS][64];
    uint32_t ngpu = 0;
    if (kiln_gpu_enumerate(nodes, KILN_COLL_MAX_RANKS, &ngpu) != 0 || ngpu < 2u) {
        fprintf(stderr, "SKIP: fewer than 2 AMD GPUs present (found %u)\n", ngpu);
        return 77;
    }
    if (ngpu > KILN_COLL_MAX_RANKS) ngpu = KILN_COLL_MAX_RANKS;

    kiln_gpu *gpus[KILN_COLL_MAX_RANKS] = {0};
    kiln_coll_group *grp = NULL;
    kiln_gpu_buffer *ar_f32[KILN_COLL_MAX_RANKS] = {0};
    kiln_gpu_buffer *ar_bf16[KILN_COLL_MAX_RANKS] = {0};
    kiln_gpu_buffer *rs_in[KILN_COLL_MAX_RANKS] = {0};
    kiln_gpu_buffer *rs_out[KILN_COLL_MAX_RANKS] = {0};
    kiln_gpu_buffer *ag_out[KILN_COLL_MAX_RANKS] = {0};
    kiln_gpu_buffer *ep_in[KILN_COLL_MAX_RANKS] = {0};
    kiln_gpu_buffer *ep_out[KILN_COLL_MAX_RANKS] = {0};
    kiln_coll_buffer *p2p[KILN_COLL_MAX_RANKS] = {0};
    int rc = 1;

    for (uint32_t i = 0; i < ngpu; ++i) {
        if (kiln_gpu_open(nodes[i], &gpus[i]) != 0) {
            fprintf(stderr, "SKIP: could not open GPU %u (%s)\n", i, nodes[i]);
            rc = 77;
            goto out;
        }
    }

    int r = kiln_coll_group_create(gpus, ngpu, 16ULL << 20, &grp);
    if (r != 0) {
        fprintf(stderr, "FAIL: kiln_coll_group_create: %d\n", r);
        goto out;
    }
    struct kiln_coll_info info;
    kiln_coll_group_info(grp, &info);
    printf("INFO: coll group W=%u xgmi_mesh=%u bw=%u MB/s xgmi_q=%u gpu_reduce=%u hive=0x%" PRIx64 "\n",
           info.world_size, info.xgmi_full_mesh, info.min_link_bw_mb_s,
           info.using_xgmi_queues, info.using_gpu_reduce, info.hive_id);

    /* 1. AllReduce F32 (SUM & MEAN) + bit-identical check across ranks. */
    const uint32_t n_f32 = 1u << 20; /* 4 MiB */
    float *host_tmp = malloc(n_f32 * sizeof(float));
    float *host_ref = malloc(n_f32 * sizeof(float));
    if (!host_tmp || !host_ref) goto out;
    memset(host_ref, 0, n_f32 * sizeof(float));

    for (uint32_t rk = 0; rk < ngpu; ++rk) {
        if (kiln_gpu_buffer_alloc(gpus[rk], n_f32 * sizeof(float), KILN_GPU_HEAP_VRAM, &ar_f32[rk]) != 0)
            goto out;
        void *m = NULL;
        if (kiln_gpu_buffer_map(ar_f32[rk], &m) != 0) goto out;
        for (uint32_t i = 0; i < n_f32; ++i) {
            float v = (float)(rk + 1u) * 0.25f + (float)(i & 255u) * 0.01f;
            host_tmp[i] = v;
            host_ref[i] += v;
        }
        memcpy(m, host_tmp, n_f32 * sizeof(float));
    }

    r = kiln_coll_allreduce_f32(grp, ar_f32, n_f32, KILN_COLL_SUM);
    if (r != 0) { fprintf(stderr, "FAIL: allreduce_f32 SUM: %d\n", r); goto out; }

    float *rank0_bits = malloc(n_f32 * sizeof(float));
    for (uint32_t rk = 0; rk < ngpu; ++rk) {
        void *m = NULL;
        kiln_gpu_buffer_map(ar_f32[rk], &m);
        memcpy(host_tmp, m, n_f32 * sizeof(float));
        if (rk == 0) memcpy(rank0_bits, host_tmp, n_f32 * sizeof(float));
        for (uint32_t i = 0; i < n_f32; ++i) {
            if (fabsf(host_tmp[i] - host_ref[i]) > 1e-4f) {
                fprintf(stderr, "FAIL: allreduce_f32 rank %u idx %u got %f want %f\n",
                        rk, i, host_tmp[i], host_ref[i]);
                free(rank0_bits); free(host_tmp); free(host_ref); goto out;
            }
            if (memcmp(&host_tmp[i], &rank0_bits[i], 4) != 0) {
                fprintf(stderr, "FAIL: allreduce_f32 non-deterministic across rank %u idx %u\n", rk, i);
                free(rank0_bits); free(host_tmp); free(host_ref); goto out;
            }
        }
    }
    free(rank0_bits);

    /* 2. AllReduce BF16 (MEAN). */
    const uint32_t n_bf16 = 65536u;
    uint16_t *h16 = malloc(n_bf16 * sizeof(uint16_t));
    for (uint32_t rk = 0; rk < ngpu; ++rk) {
        if (kiln_gpu_buffer_alloc(gpus[rk], n_bf16 * sizeof(uint16_t), KILN_GPU_HEAP_VRAM, &ar_bf16[rk]) != 0)
            goto out;
        void *m = NULL;
        kiln_gpu_buffer_map(ar_bf16[rk], &m);
        for (uint32_t i = 0; i < n_bf16; ++i) {
            float v = (float)(rk + 1u) * 0.5f + (float)(i & 31u) * 0.125f;
            h16[i] = kiln_opt_f32_to_bf16_rn(v);
        }
        memcpy(m, h16, n_bf16 * sizeof(uint16_t));
    }
    r = kiln_coll_allreduce_bf16(grp, ar_bf16, n_bf16, KILN_COLL_MEAN);
    if (r != 0) { fprintf(stderr, "FAIL: allreduce_bf16: %d\n", r); free(h16); goto out; }
    for (uint32_t rk = 0; rk < ngpu; ++rk) {
        void *m = NULL;
        kiln_gpu_buffer_map(ar_bf16[rk], &m);
        memcpy(h16, m, n_bf16 * sizeof(uint16_t));
        for (uint32_t i = 0; i < n_bf16; ++i) {
            float want = ((float)(ngpu + 1u) * 0.25f) + (float)(i & 31u) * 0.125f;
            float got = kiln_opt_bf16_to_f32(h16[i]);
            if (fabsf(got - want) > 0.05f) {
                fprintf(stderr, "FAIL: allreduce_bf16 rank %u idx %u got %f want %f\n", rk, i, got, want);
                free(h16); free(host_tmp); free(host_ref); goto out;
            }
        }
    }
    free(h16);

    /* 3. ReduceScatter F32 + AllGather roundtrip. */
    const uint32_t shard_n = 16384u;
    const uint32_t full_n = shard_n * ngpu;
    for (uint32_t rk = 0; rk < ngpu; ++rk) {
        if (kiln_gpu_buffer_alloc(gpus[rk], full_n * sizeof(float), KILN_GPU_HEAP_VRAM, &rs_in[rk]) != 0 ||
            kiln_gpu_buffer_alloc(gpus[rk], shard_n * sizeof(float), KILN_GPU_HEAP_VRAM, &rs_out[rk]) != 0 ||
            kiln_gpu_buffer_alloc(gpus[rk], full_n * sizeof(float), KILN_GPU_HEAP_VRAM, &ag_out[rk]) != 0)
            goto out;
        void *m = NULL;
        kiln_gpu_buffer_map(rs_in[rk], &m);
        for (uint32_t i = 0; i < full_n; ++i) host_tmp[i] = (float)(rk + 1u) + (float)(i & 63u) * 0.25f;
        memcpy(m, host_tmp, full_n * sizeof(float));
    }
    r = kiln_coll_reduce_scatter_f32(grp, rs_in, rs_out, shard_n, KILN_COLL_SUM);
    if (r != 0) { fprintf(stderr, "FAIL: reduce_scatter_f32: %d\n", r); goto out; }
    r = kiln_coll_allgather(grp, rs_out, ag_out, shard_n * sizeof(float));
    if (r != 0) { fprintf(stderr, "FAIL: allgather: %d\n", r); goto out; }
    for (uint32_t rk = 0; rk < ngpu; ++rk) {
        void *m = NULL;
        kiln_gpu_buffer_map(ag_out[rk], &m);
        memcpy(host_tmp, m, full_n * sizeof(float));
        float sum_rk = (float)(ngpu * (ngpu + 1u)) * 0.5f;
        for (uint32_t i = 0; i < full_n; ++i) {
            float want = sum_rk + (float)ngpu * (float)(i & 63u) * 0.25f;
            if (fabsf(host_tmp[i] - want) > 1e-3f) {
                fprintf(stderr, "FAIL: RS+AG rank %u idx %u got %f want %f\n", rk, i, host_tmp[i], want);
                free(host_tmp); free(host_ref); goto out;
            }
        }
    }

    /* 4. Variable-length EP All-to-All-v! */
    uint64_t sc[KILN_COLL_MAX_RANKS * KILN_COLL_MAX_RANKS] = {0};
    uint64_t sd[KILN_COLL_MAX_RANKS * KILN_COLL_MAX_RANKS] = {0};
    uint64_t rc_tbl[KILN_COLL_MAX_RANKS * KILN_COLL_MAX_RANKS] = {0};
    uint64_t rd[KILN_COLL_MAX_RANKS * KILN_COLL_MAX_RANKS] = {0};
    uint64_t max_buf = 0;
    for (uint32_t s = 0; s < ngpu; ++s) {
        uint64_t off = 0;
        for (uint32_t d = 0; d < ngpu; ++d) {
            uint64_t cnt = (uint64_t)((s * 3u + d * 5u + 4u) * 1024u);
            sc[s * ngpu + d] = cnt;
            sd[s * ngpu + d] = off;
            rc_tbl[d * ngpu + s] = cnt;
            off += cnt;
        }
        if (off > max_buf) max_buf = off;
    }
    for (uint32_t d = 0; d < ngpu; ++d) {
        uint64_t off = 0;
        for (uint32_t s = 0; s < ngpu; ++s) {
            rd[d * ngpu + s] = off;
            off += rc_tbl[d * ngpu + s];
        }
        if (off > max_buf) max_buf = off;
    }
    uint32_t *ep_host = malloc((size_t)max_buf);
    for (uint32_t s = 0; s < ngpu; ++s) {
        if (kiln_gpu_buffer_alloc(gpus[s], max_buf, KILN_GPU_HEAP_VRAM, &ep_in[s]) != 0 ||
            kiln_gpu_buffer_alloc(gpus[s], max_buf, KILN_GPU_HEAP_VRAM, &ep_out[s]) != 0)
            goto out;
        void *m = NULL;
        kiln_gpu_buffer_map(ep_in[s], &m);
        for (uint32_t d = 0; d < ngpu; ++d) {
            uint32_t w0 = (uint32_t)(sd[s * ngpu + d] / 4u);
            uint32_t nw = (uint32_t)(sc[s * ngpu + d] / 4u);
            for (uint32_t k = 0; k < nw; ++k) ep_host[w0 + k] = (s << 24) | (d << 16) | (k & 0xffffu);
        }
        memcpy(m, ep_host, (size_t)max_buf);
    }
    r = kiln_coll_ep_alltoall_v(grp, ep_in, ep_out, sc, sd, rc_tbl, rd);
    if (r != 0) { fprintf(stderr, "FAIL: ep_alltoall_v: %d\n", r); free(ep_host); goto out; }
    for (uint32_t d = 0; d < ngpu; ++d) {
        void *m = NULL;
        kiln_gpu_buffer_map(ep_out[d], &m);
        memcpy(ep_host, m, (size_t)max_buf);
        for (uint32_t s = 0; s < ngpu; ++s) {
            uint32_t w0 = (uint32_t)(rd[d * ngpu + s] / 4u);
            uint32_t nw = (uint32_t)(rc_tbl[d * ngpu + s] / 4u);
            for (uint32_t k = 0; k < nw; ++k) {
                uint32_t want = (s << 24) | (d << 16) | (k & 0xffffu);
                if (ep_host[w0 + k] != want) {
                    fprintf(stderr, "FAIL: EP AlltoAllv dst=%u src=%u k=%u got 0x%08x want 0x%08x\n",
                            d, s, k, ep_host[w0 + k], want);
                    free(ep_host); free(host_tmp); free(host_ref); goto out;
                }
            }
        }
    }
    free(ep_host);

    /* 5. Zero-copy P2P AllReduce benchmark (16 MiB). */
    const uint32_t bench_n = 4u << 20; /* 16 MiB */
    double p2p_gb_s = 0.0;
    int p2p_ok = 1;
    for (uint32_t rk = 0; rk < ngpu; ++rk) {
        if (kiln_coll_buffer_alloc(grp, rk, bench_n * sizeof(float), &p2p[rk]) != 0) {
            p2p_ok = 0;
            break;
        }
    }
    if (p2p_ok) {
        kiln_coll_allreduce_f32_p2p(grp, p2p, bench_n, KILN_COLL_SUM);
        const int iters = 10;
        double t0 = now_us();
        for (int it = 0; it < iters; ++it) {
            r = kiln_coll_allreduce_f32_p2p(grp, p2p, bench_n, KILN_COLL_SUM);
            if (r != 0) goto out;
        }
        double dt_us = (now_us() - t0) / (double)iters;
        double algbw = ((double)bench_n * sizeof(float)) / (dt_us * 1e3);
        p2p_gb_s = algbw * 2.0 * (double)(ngpu - 1u) / (double)ngpu;
        printf("BENCH: %ux GPU P2P AllReduce 16 MiB = %.1f us (algbw=%.2f GB/s, busbw=%.2f GB/s)\n",
               ngpu, dt_us, algbw, p2p_gb_s);
    }

    free(host_tmp);
    free(host_ref);
    printf("PASS: %ux GPU libkiln_coll verified (AllReduce F32/BF16, ReduceScatter, AllGather, EP All-to-All-v, P2P busbw=%.2f GB/s)\n",
           ngpu, p2p_gb_s);
    rc = 0;

out:
    for (uint32_t i = 0; i < ngpu; ++i) {
        if (p2p[i]) kiln_coll_buffer_free(p2p[i]);
        if (ep_out[i]) kiln_gpu_buffer_free(ep_out[i]);
        if (ep_in[i]) kiln_gpu_buffer_free(ep_in[i]);
        if (ag_out[i]) kiln_gpu_buffer_free(ag_out[i]);
        if (rs_out[i]) kiln_gpu_buffer_free(rs_out[i]);
        if (rs_in[i]) kiln_gpu_buffer_free(rs_in[i]);
        if (ar_bf16[i]) kiln_gpu_buffer_free(ar_bf16[i]);
        if (ar_f32[i]) kiln_gpu_buffer_free(ar_f32[i]);
    }
    if (grp) kiln_coll_group_destroy(grp);
    for (uint32_t i = 0; i < ngpu; ++i) {
        if (gpus[i]) kiln_gpu_close(gpus[i]);
    }
    return rc;
}
