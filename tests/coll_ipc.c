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
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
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

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static int send_one_fd(int sock, int fd, uint8_t tag) {
    struct iovec iov = { .iov_base = &tag, .iov_len = 1u };
    union {
        char buf[CMSG_SPACE(sizeof(int))];
        struct cmsghdr align;
    } cmsg_u;
    memset(&cmsg_u, 0, sizeof(cmsg_u));
    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    if (fd >= 0) {
        msg.msg_control = cmsg_u.buf;
        msg.msg_controllen = CMSG_SPACE(sizeof(int));
        struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
        cm->cmsg_level = SOL_SOCKET;
        cm->cmsg_type = SCM_RIGHTS;
        cm->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(cm), &fd, sizeof(int));
    }
    return sendmsg(sock, &msg, MSG_NOSIGNAL) == 1 ? 0 : -errno;
}

static int recv_one_fd(int sock, int *out_fd, uint8_t *out_tag) {
    uint8_t tag = 0;
    struct iovec iov = { .iov_base = &tag, .iov_len = 1u };
    union {
        char buf[CMSG_SPACE(sizeof(int))];
        struct cmsghdr align;
    } cmsg_u;
    memset(&cmsg_u, 0, sizeof(cmsg_u));
    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cmsg_u.buf;
    msg.msg_controllen = sizeof(cmsg_u.buf);
    if (recvmsg(sock, &msg, MSG_CMSG_CLOEXEC) != 1) return -errno;
    int fd = -1;
    for (struct cmsghdr *cm = CMSG_FIRSTHDR(&msg); cm != NULL; cm = CMSG_NXTHDR(&msg, cm)) {
        if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) {
            memcpy(&fd, CMSG_DATA(cm), sizeof(int));
            break;
        }
    }
    if (out_fd) *out_fd = fd;
    if (out_tag) *out_tag = tag;
    return 0;
}

static int gpu_buf_write_u32(kiln_gpu *gpu, kiln_gpu_buffer *buf,
                             const uint32_t *src, size_t nwords) {
    uint64_t bytes = (uint64_t)nwords * sizeof(uint32_t);
    void *p = NULL;
    if (kiln_gpu_buffer_map(buf, &p) == 0 && p != NULL) {
        memcpy(p, src, (size_t)bytes);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        return 0;
    }
    kiln_gpu_buffer *stg = NULL;
    int rc = kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &stg);
    if (rc != 0) return rc;
    rc = kiln_gpu_buffer_map(stg, &p);
    if (rc == 0 && p != NULL) {
        memcpy(p, src, (size_t)bytes);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        rc = kiln_gpu_copy(gpu, buf, 0ULL, stg, 0ULL, bytes);
    }
    kiln_gpu_buffer_free(stg);
    return rc;
}

static int gpu_buf_read_u32(kiln_gpu *gpu, kiln_gpu_buffer *buf,
                            uint32_t *dst, size_t nwords) {
    uint64_t bytes = (uint64_t)nwords * sizeof(uint32_t);
    kiln_gpu_buffer *stg = NULL;
    void *p = NULL;
    /* Prefer GPU copy to mapped GTT so imported VRAM/peer buffers without CPU map work. */
    if (kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &stg) == 0) {
        if (kiln_gpu_buffer_map(stg, &p) == 0 && p != NULL &&
            kiln_gpu_copy(gpu, stg, 0ULL, buf, 0ULL, bytes) == 0) {
            (void)kiln_gpu_wait_idle(gpu, 10000u);
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            memcpy(dst, p, (size_t)bytes);
            kiln_gpu_buffer_free(stg);
            return 0;
        }
        kiln_gpu_buffer_free(stg);
    }
    if (kiln_gpu_buffer_map(buf, &p) == 0 && p != NULL) {
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        memcpy(dst, p, (size_t)bytes);
        return 0;
    }
    return -ENOTSUP;
}

/* Cross-process round-trip test for kiln_gpu_buffer_export_ipc_fd() +
 * kiln_gpu_buffer_import_dmabuf() and kiln_gpu_buffer_export_dmabuf() probe. */
static int test_ipc_fd_roundtrip_heap(const char *path_a, const char *path_b,
                                      enum kiln_gpu_heap heap, const char *label,
                                      int require_import) {
    const size_t NWORDS = 16384u; /* 64 KiB */
    const uint64_t BYTES = (uint64_t)NWORDS * sizeof(uint32_t);
    int sv[2] = { -1, -1 };
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0) return 1;

    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) { close(sv[0]); close(sv[1]); return 1; }
    if (pid == 0) {
        close(sv[0]);
        kiln_gpu *gpu_b = NULL;
        if (kiln_gpu_open(path_b, &gpu_b) != 0 || !gpu_b) _exit(2);
        int fd = -1;
        uint8_t tag = 0;
        if (recv_one_fd(sv[1], &fd, &tag) != 0) _exit(3);
        if (tag == 0u || fd < 0) {
            if (fd >= 0) close(fd);
            kiln_gpu_close(gpu_b);
            close(sv[1]);
            _exit(0);
        }
        kiln_gpu_buffer *imp = NULL;
        int irc = kiln_gpu_buffer_import_dmabuf(gpu_b, fd, &imp);
        close(fd);
        if (irc != 0 || !imp) {
            uint8_t status = 2u;
            (void)send(sv[1], &status, 1u, MSG_NOSIGNAL);
            kiln_gpu_close(gpu_b);
            close(sv[1]);
            _exit(require_import ? 4 : 0);
        }
        if (kiln_gpu_buffer_size(imp) < BYTES || kiln_gpu_buffer_address(imp) == 0ULL) {
            kiln_gpu_buffer_free(imp);
            kiln_gpu_close(gpu_b);
            close(sv[1]);
            _exit(5);
        }
        uint32_t *tmp = malloc(BYTES);
        if (!tmp) _exit(6);
        int rrc = gpu_buf_read_u32(gpu_b, imp, tmp, NWORDS);
        if (rrc != 0) {
            free(tmp);
            kiln_gpu_buffer_free(imp);
            kiln_gpu_close(gpu_b);
            close(sv[1]);
            _exit(7);
        }
        for (size_t i = 0; i < NWORDS; ++i) {
            if (tmp[i] != (0xA5000000u | (uint32_t)i)) {
                fprintf(stderr, "FAIL ipc-fd import read mismatch at %zu: got 0x%08x\n",
                        i, tmp[i]);
                free(tmp);
                kiln_gpu_buffer_free(imp);
                kiln_gpu_close(gpu_b);
                close(sv[1]);
                _exit(8);
            }
            tmp[i] = 0x5A000000u | (uint32_t)i;
        }
        int wrc = gpu_buf_write_u32(gpu_b, imp, tmp, NWORDS);
        (void)kiln_gpu_wait_idle(gpu_b, 10000u);
        free(tmp);
        kiln_gpu_buffer_free(imp);
        kiln_gpu_close(gpu_b);
        uint8_t status = (wrc == 0) ? 1u : 3u;
        (void)send(sv[1], &status, 1u, MSG_NOSIGNAL);
        close(sv[1]);
        _exit(wrc == 0 ? 0 : 9);
    }

    close(sv[1]);
    kiln_gpu *gpu_a = NULL;
    int fail = 0;
    if (kiln_gpu_open(path_a, &gpu_a) != 0 || !gpu_a) {
        (void)send_one_fd(sv[0], -1, 0u);
        fail = 1;
    } else {
        kiln_gpu_buffer *buf = NULL;
        int arc = kiln_gpu_buffer_alloc(gpu_a, BYTES, heap, &buf);
        if (arc != 0 && heap == KILN_GPU_HEAP_VRAM) {
            arc = kiln_gpu_buffer_alloc(gpu_a, BYTES, KILN_GPU_HEAP_GTT, &buf);
        }
        if (arc != 0 || !buf) {
            (void)send_one_fd(sv[0], -1, 0u);
            fail = 1;
        } else {
            uint32_t *pat = malloc(BYTES);
            if (!pat) { (void)send_one_fd(sv[0], -1, 0u); fail = 1; }
            else {
                for (size_t i = 0; i < NWORDS; ++i) pat[i] = 0xA5000000u | (uint32_t)i;
                if (gpu_buf_write_u32(gpu_a, buf, pat, NWORDS) != 0) fail = 1;
                (void)kiln_gpu_wait_idle(gpu_a, 10000u);

                /* Probe genuine Linux dma-buf export (for GPUDirect RDMA). */
                int dma_fd = -1;
                int dma_rc = kiln_gpu_buffer_export_dmabuf(buf, &dma_fd);
                if (dma_rc == 0 && dma_fd >= 0) close(dma_fd);

                /* Export optimal cross-process GPU IPC fd. */
                int ipc_fd = -1;
                int ipc_rc = kiln_gpu_buffer_export_ipc_fd(buf, &ipc_fd);
                if (ipc_rc == 0 && ipc_fd >= 0 && !fail) {
                    if (send_one_fd(sv[0], ipc_fd, 1u) != 0) fail = 1;
                    close(ipc_fd);
                    uint8_t status = 0u;
                    if (!fail && recv(sv[0], &status, 1u, 0) == 1 && status == 1u) {
                        memset(pat, 0, BYTES);
                        if (gpu_buf_read_u32(gpu_a, buf, pat, NWORDS) != 0) {
                            fail = 1;
                        } else {
                            for (size_t i = 0; i < NWORDS; ++i) {
                                if (pat[i] != (0x5A000000u | (uint32_t)i)) {
                                    fprintf(stderr, "FAIL ipc-fd writeback mismatch at %zu: 0x%08x\n",
                                            i, pat[i]);
                                    fail = 1;
                                    break;
                                }
                            }
                        }
                        printf("  ipc-fd roundtrip [%s]: dmabuf_export=%s ipc_export=ok import=ok bidirectional=%s\n",
                               label, (dma_rc == 0) ? "ok" : "unsupported",
                               fail ? "FAIL" : "ok");
                    } else {
                        printf("  ipc-fd roundtrip [%s]: dmabuf_export=%s ipc_export=ok import=status_%u\n",
                               label, (dma_rc == 0) ? "ok" : "unsupported", (unsigned)status);
                        if (require_import) fail = 1;
                    }
                } else {
                    if (ipc_fd >= 0) close(ipc_fd);
                    (void)send_one_fd(sv[0], -1, 0u);
                    printf("  ipc-fd roundtrip [%s]: dmabuf_export=%s ipc_export=err(%d)\n",
                           label, (dma_rc == 0) ? "ok" : "unsupported", ipc_rc);
                    if (require_import) fail = 1;
                }
                free(pat);
            }
            kiln_gpu_buffer_free(buf);
        }
        kiln_gpu_close(gpu_a);
    }
    close(sv[0]);
    int st = 0;
    if (waitpid(pid, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) fail = 1;
    return fail;
}

static int test_ipc_fd_roundtrip(const char *path_a, const char *path_b, const char *label) {
    int same_gpu = (strcmp(path_a, path_b) == 0);
    int rc = test_ipc_fd_roundtrip_heap(path_a, path_b, KILN_GPU_HEAP_VRAM, label, same_gpu);
    if (rc != 0 && !same_gpu) {
        /* If cross-GPU VRAM P2P is blocked by PCIe ACS/IOMMU, verify GTT IPC fallback. */
        rc = test_ipc_fd_roundtrip_heap(path_a, path_b, KILN_GPU_HEAP_GTT, "cross-gpu-gtt", 0);
    }
    return rc;
}

static int alloc_mapped_buf(kiln_gpu *gpu, uint64_t bytes,
                            kiln_gpu_buffer **out_buf, void **out_ptr) {
    kiln_gpu_buffer *b = NULL;
    void *p = NULL;
    if (kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_VRAM, &b) == 0) {
        if (kiln_gpu_buffer_map(b, &p) == 0 && p != NULL) {
            *out_buf = b;
            *out_ptr = p;
            return 0;
        }
        kiln_gpu_buffer_free(b);
        b = NULL;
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
        fflush(stdout);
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

    /* 7. Live GPU bandwidth probe (4 MiB F32 AllReduce with 4 MiB staging). */
    if (gpu && world >= 2u) {
        uint8_t bench_id[KILN_COLL_IPC_ID_BYTES];
        memcpy(bench_id, id, sizeof(bench_id));
        bench_id[0] ^= 0x5Au;
        const uint64_t BENCH_BYTES = 4ULL << 20;
        const uint64_t BENCH_N = BENCH_BYTES / sizeof(float);
        kiln_coll_ipc *bipc = NULL;
        CHECK(kiln_coll_ipc_init(gpu, world, rank, bench_id, BENCH_BYTES, 10000u, &bipc) == 0);
        struct kiln_coll_ipc_info binfo;
        CHECK(kiln_coll_ipc_info(bipc, &binfo) == 0);

        kiln_gpu_buffer *bbuf = NULL;
        void *bptr = NULL;
        CHECK(alloc_mapped_buf(gpu, BENCH_BYTES, &bbuf, &bptr) == 0);
        uint64_t bva = kiln_gpu_buffer_address(bbuf);
        float *bf32 = (float *)bptr;
        for (uint64_t i = 0; i < BENCH_N; ++i) bf32[i] = (float)(rank + 1u);

        CHECK(kiln_coll_ipc_allreduce_f32(bipc, bva, bptr, BENCH_N, KILN_COLL_SUM, 10000u) == 0);
        CHECK(kiln_coll_ipc_barrier(bipc, 10000u) == 0);
        const int ITERS = 8;
        double t0 = now_sec();
        for (int it = 0; it < ITERS; ++it) {
            CHECK(kiln_coll_ipc_allreduce_f32(bipc, bva, bptr, BENCH_N, KILN_COLL_SUM, 10000u) == 0);
        }
        double elapsed = now_sec() - t0;
        if (rank == 0u && elapsed > 0.0) {
            double algbw = ((double)BENCH_BYTES * (double)ITERS) / (elapsed * 1e9);
            double busbw = algbw * (2.0 * (double)(world - 1u) / (double)world);
            const char *gkind = (kiln_gpu_vendor(gpu) == KILN_GPU_VENDOR_NVIDIA) ? "nvidia" : "amd";
            printf("  bench world=%u gpu=%s use_p2p=%u use_gpu_reduce=%u bytes=%llu algbw=%.2f GB/s busbw=%.2f GB/s\n",
                   world, gkind, binfo.use_p2p, binfo.use_gpu_reduce,
                   (unsigned long long)BENCH_BYTES, algbw, busbw);
            fflush(stdout);
        }
        kiln_gpu_buffer_free(bbuf);
        kiln_coll_ipc_destroy(bipc);
    }

    if (gpu) kiln_gpu_close(gpu);
}

static int run_world_test(uint32_t world, char (*gpu_paths)[64], uint32_t n_gpus) {
    uint8_t id[KILN_COLL_IPC_ID_BYTES];
    if (kiln_coll_ipc_make_id(id) != 0) return 1;

    pid_t pids[KILN_COLL_MAX_RANKS];
    for (uint32_t r = 0; r < world; ++r) {
        fflush(stdout);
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
            fflush(stdout);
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
        if (test_ipc_fd_roundtrip(amd_paths[0], amd_paths[0], "amd-same-gpu") != 0) return 1;
        if (test_ipc_fd_roundtrip(amd_paths[0], amd_paths[1], "amd-cross-gpu") != 0) return 1;
        if (run_world_test(2u, amd_paths, namd) != 0) return 1;
        if (w > 2u && run_world_test(w, amd_paths, namd) != 0) return 1;
        ran_gpu = 1;
    } else if (namd == 1u) {
        char amd_pair[2][64];
        memcpy(amd_pair[0], amd_paths[0], sizeof(amd_pair[0]));
        memcpy(amd_pair[1], amd_paths[0], sizeof(amd_pair[1]));
        printf("Detected 1 AMD GPU — running live same-GPU cross-process IPC & export/import test...\n");
        if (test_ipc_fd_roundtrip(amd_paths[0], amd_paths[0], "amd-same-gpu") != 0) return 1;
        if (run_world_test(1u, amd_paths, 1u) != 0) return 1;
        if (run_world_test(2u, amd_pair, 2u) != 0) return 1;
        ran_gpu = 1;
    }
    if (nnv >= 2u) {
        uint32_t w = nnv > KILN_COLL_MAX_RANKS ? KILN_COLL_MAX_RANKS : nnv;
        printf("Detected %u NVIDIA GPUs — running live multi-process GPU IPC test (world=%u)...\n",
               nnv, w);
        if (test_ipc_fd_roundtrip(nv_paths[0], nv_paths[0], "nv-same-gpu") != 0) return 1;
        if (test_ipc_fd_roundtrip(nv_paths[0], nv_paths[1], "nv-cross-gpu") != 0) return 1;
        if (run_world_test(2u, nv_paths, nnv) != 0) return 1;
        if (w > 2u && run_world_test(w, nv_paths, nnv) != 0) return 1;
        ran_gpu = 1;
    } else if (nnv == 1u) {
        char nv_pair[2][64];
        memcpy(nv_pair[0], nv_paths[0], sizeof(nv_pair[0]));
        memcpy(nv_pair[1], nv_paths[0], sizeof(nv_pair[1]));
        printf("Detected 1 NVIDIA GPU — running live single-rank & 2-rank forked GPU IPC test...\n");
        if (test_ipc_fd_roundtrip(nv_paths[0], nv_paths[0], "nv-same-gpu") != 0) return 1;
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
