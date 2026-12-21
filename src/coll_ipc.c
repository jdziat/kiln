/* SPDX-License-Identifier: MIT */
/* Cross-process multi-GPU XGMI P2P collective engine (one rank per process or
 * thread). Exchanges KFD VRAM dma-buf fds and a lock-free shared-memory
 * barrier over an abstract AF_UNIX socket (SCM_RIGHTS), then runs direct XGMI
 * peer-load CDNA3 reduction/copy kernels with zero host-RAM bounce. Falls back
 * cleanly to shared-memory staging when P2P/GPU is unavailable. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <amdoss/coll.h>

#include <amdoss/asm.h>
#include <amdoss/codeobj.h>
#include <amdoss/ir.h>
#include <amdoss/uapi/kfd_ioctl.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define COLL_IPC_MAGIC            0x414D4349u /* "AMCI" */
#define COLL_IPC_VERSION          1u
#define COLL_IPC_DEFAULT_STAGING  (16ULL << 20)
#define COLL_IPC_MAX_STAGING      (64ULL << 20)
#define COLL_IPC_FALLBACK_MAX     (4ULL << 20)
#define COLL_IPC_SHM_HEADER_BYTES 65536ULL

struct coll_ipc_reduce_ka {
    uint64_t src_vas[AMDOSS_COLL_MAX_RANKS];
    uint64_t dst_va;
    uint32_t count;
    uint32_t world_size;
    float scale;
    uint32_t pad[3];
};

struct coll_ipc_copy_u8_ka {
    uint64_t src_va;
    uint64_t dst_va;
    uint32_t bytes;
    uint32_t pad[3];
};

static const char k_ipc_reduce_f32_src[] =
    ".target gfx942\n"
    ".kernel coll_ipc_reduce_f32\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 12\n"
    "  .sgprs 36\n"
    "  .kernarg_size 96\n"
    "  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x40\n"
    "  s_load_dword s8, s[0:1], 0x50\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s9, s2, 8\n"
    "  v_add_u32_e32 v1, s9, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s6, v1\n"
    "  s_and_saveexec_b64 s[10:11], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  v_mov_b32_e32 v3, 0\n"
    "  s_mov_b32 s12, 0\n"
    ".Lrank_loop:\n"
    "  s_cmp_lt_u32 s12, s7\n"
    "  s_cbranch_scc0 .Lrank_done\n"
    "  s_lshl_b32 s13, s12, 3\n"
    "  s_load_dwordx2 s[14:15], s[0:1], s13\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_load_dword v4, v2, s[14:15]\n"
    "  s_waitcnt vmcnt(0)\n"
    "  v_add_f32_e32 v3, v3, v4\n"
    "  s_add_u32 s12, s12, 1\n"
    "  s_branch .Lrank_loop\n"
    ".Lrank_done:\n"
    "  v_mul_f32_e32 v3, s8, v3\n"
    "  global_store_dword v2, v3, s[4:5]\n"
    "  s_waitcnt vmcnt(0)\n"
    ".Ldone:\n"
    "  s_endpgm\n"
    ".end_kernel\n";

static const char k_ipc_reduce_f32_vec4_src[] =
    ".target gfx942\n"
    ".kernel coll_ipc_reduce_f32_vec4\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 16\n"
    "  .sgprs 36\n"
    "  .kernarg_size 96\n"
    "  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x40\n"
    "  s_load_dword s8, s[0:1], 0x50\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s9, s2, 8\n"
    "  v_add_u32_e32 v1, s9, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s6, v1\n"
    "  s_and_saveexec_b64 s[10:11], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_lshlrev_b32_e32 v2, 4, v1\n"
    "  v_mov_b32_e32 v4, 0\n"
    "  v_mov_b32_e32 v5, 0\n"
    "  v_mov_b32_e32 v6, 0\n"
    "  v_mov_b32_e32 v7, 0\n"
    "  s_mov_b32 s12, 0\n"
    ".Lrank_loop:\n"
    "  s_cmp_lt_u32 s12, s7\n"
    "  s_cbranch_scc0 .Lrank_done\n"
    "  s_lshl_b32 s13, s12, 3\n"
    "  s_load_dwordx2 s[14:15], s[0:1], s13\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_load_dwordx4 v[8:11], v2, s[14:15]\n"
    "  s_waitcnt vmcnt(0)\n"
    "  v_add_f32_e32 v4, v4, v8\n"
    "  v_add_f32_e32 v5, v5, v9\n"
    "  v_add_f32_e32 v6, v6, v10\n"
    "  v_add_f32_e32 v7, v7, v11\n"
    "  s_add_u32 s12, s12, 1\n"
    "  s_branch .Lrank_loop\n"
    ".Lrank_done:\n"
    "  v_mul_f32_e32 v4, s8, v4\n"
    "  v_mul_f32_e32 v5, s8, v5\n"
    "  v_mul_f32_e32 v6, s8, v6\n"
    "  v_mul_f32_e32 v7, s8, v7\n"
    "  global_store_dwordx4 v2, v[4:7], s[4:5] nt\n"
    "  s_waitcnt vmcnt(0)\n"
    ".Ldone:\n"
    "  s_endpgm\n"
    ".end_kernel\n";

static const char k_ipc_reduce_bf16_src[] =
    ".target gfx942\n"
    ".kernel coll_ipc_reduce_bf16\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 12\n"
    "  .sgprs 36\n"
    "  .kernarg_size 96\n"
    "  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x40\n"
    "  s_load_dword s8, s[0:1], 0x50\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s9, s2, 8\n"
    "  v_add_u32_e32 v1, s9, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s6, v1\n"
    "  s_and_saveexec_b64 s[10:11], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n"
    "  v_mov_b32_e32 v3, 0\n"
    "  s_mov_b32 s12, 0\n"
    ".Lrank_loop:\n"
    "  s_cmp_lt_u32 s12, s7\n"
    "  s_cbranch_scc0 .Lrank_done\n"
    "  s_lshl_b32 s13, s12, 3\n"
    "  s_load_dwordx2 s[14:15], s[0:1], s13\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_load_ushort v4, v2, s[14:15]\n"
    "  s_waitcnt vmcnt(0)\n"
    "  v_lshlrev_b32_e32 v4, 16, v4\n"
    "  v_add_f32_e32 v3, v3, v4\n"
    "  s_add_u32 s12, s12, 1\n"
    "  s_branch .Lrank_loop\n"
    ".Lrank_done:\n"
    "  v_mul_f32_e32 v3, s8, v3\n"
    "  v_lshrrev_b32_e32 v5, 16, v3\n"
    "  v_and_b32_e32 v5, 1, v5\n"
    "  v_add_u32_e32 v6, 0x7fff, v5\n"
    "  v_add_u32_e32 v3, v3, v6\n"
    "  v_lshrrev_b32_e32 v3, 16, v3\n"
    "  global_store_short v2, v3, s[4:5]\n"
    "  s_waitcnt vmcnt(0)\n"
    ".Ldone:\n"
    "  s_endpgm\n"
    ".end_kernel\n";

static const char k_ipc_copy_u8_src[] =
    ".target gfx942\n"
    ".kernel coll_ipc_copy_u8\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 8\n"
    "  .sgprs 24\n"
    "  .kernarg_size 32\n"
    "  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"
    "  s_load_dword s8, s[0:1], 0x10\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s9, s2, 8\n"
    "  v_add_u32_e32 v1, s9, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s8, v1\n"
    "  s_and_saveexec_b64 s[10:11], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  global_load_ubyte v2, v1, s[4:5]\n"
    "  s_waitcnt vmcnt(0)\n"
    "  global_store_byte v1, v2, s[6:7]\n"
    "  s_waitcnt vmcnt(0)\n"
    ".Ldone:\n"
    "  s_endpgm\n"
    ".end_kernel\n";

static int ipc_verify_one(const char *src, uint32_t *hazards_out) {
    struct amdoss_gfx9_hazard hz[16];
    size_t nhz = 0;
    int hr = amdoss_gfx9_check_hazards(src, hz, 16, &nhz);
    if (hr != 0) return hr;
    if (hazards_out) *hazards_out += (uint32_t)nhz;
    if (nhz > 0) return -EINVAL;
    unsigned char *img = NULL;
    size_t img_sz = 0;
    struct amdoss_co_diag diag;
    memset(&diag, 0, sizeof(diag));
    int r = amdoss_co_assemble_source(src, &img, &img_sz, &diag);
    free(img);
    return r;
}

int amdoss_coll_ipc_verify_kernels_internal(uint32_t *out_count, uint32_t *out_hazards);
int amdoss_coll_ipc_verify_kernels_internal(uint32_t *out_count, uint32_t *out_hazards) {
    uint32_t hz = 0;
    if (out_count) *out_count = 4u;
    int r0 = ipc_verify_one(k_ipc_reduce_f32_src, &hz);
    int r1 = ipc_verify_one(k_ipc_reduce_f32_vec4_src, &hz);
    int r2 = ipc_verify_one(k_ipc_reduce_bf16_src, &hz);
    int r3 = ipc_verify_one(k_ipc_copy_u8_src, &hz);
    if (out_hazards) *out_hazards = hz;
    if (r0 != 0) return r0;
    if (r1 != 0) return r1;
    if (r2 != 0) return r2;
    if (r3 != 0) return r3;
    return hz == 0 ? 0 : -EINVAL;
}

struct coll_ipc_shm {
    uint32_t magic;
    uint32_t version;
    uint32_t world_size;
    uint32_t aborted;
    uint32_t epoch;
    uint32_t arrived;
    uint32_t p2p_ok[AMDOSS_COLL_MAX_RANKS];
    uint32_t gpu_reduce_ok[AMDOSS_COLL_MAX_RANKS];
    uint32_t use_p2p;
    uint32_t use_gpu_reduce;
    uint64_t staging_bytes;
    uint64_t fallback_chunk_bytes;
    uint64_t send_bytes[AMDOSS_COLL_MAX_RANKS][AMDOSS_COLL_MAX_RANKS];
    uint64_t recv_bytes[AMDOSS_COLL_MAX_RANKS][AMDOSS_COLL_MAX_RANKS];
};

_Static_assert(sizeof(struct coll_ipc_shm) <= COLL_IPC_SHM_HEADER_BYTES,
               "coll_ipc_shm exceeds reserved header size");

struct amdoss_coll_ipc {
    uint32_t world_size;
    uint32_t rank;
    uint32_t local_epoch;
    uint32_t local_aborted;
    uint32_t use_p2p;
    uint32_t use_gpu_reduce;
    uint32_t using_xgmi_queues;
    uint64_t staging_bytes;
    uint64_t fallback_chunk_bytes;
    uint64_t shm_size;
    struct coll_ipc_shm *shm;
    int shm_owned_heap; /* 1 when world_size == 1 */

    amdoss_gpu *gpu;
    amdoss_kfd *kfd;
    amdoss_kfd_queue *sdma_q;
    amdoss_kfd_buffer *peer_staging[AMDOSS_COLL_MAX_RANKS]; /* [rank] is owned */
    uint64_t peer_vas[AMDOSS_COLL_MAX_RANKS];
    amdoss_gpu_code_object *co_f32;
    amdoss_gpu_code_object *co_f32_vec4;
    amdoss_gpu_code_object *co_bf16;
    amdoss_gpu_code_object *co_copy_u8;
};

static uint64_t ipc_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static uint16_t ipc_f32_to_bf16_rn(float f) {
    union { float f; uint32_t u; } c;
    c.f = f;
    if ((c.u & 0x7fffffffu) > 0x7f800000u) return (uint16_t)((c.u >> 16) | 64u);
    c.u += 0x7fffu + ((c.u >> 16) & 1u);
    return (uint16_t)(c.u >> 16);
}

static float ipc_bf16_to_f32(uint16_t h) {
    union { float f; uint32_t u; } c;
    c.u = (uint32_t)h << 16;
    return c.f;
}

static int ipc_compile_and_load(amdoss_gpu *gpu, const char *src,
                                amdoss_gpu_code_object **out_co) {
    unsigned char *img = NULL;
    size_t img_sz = 0;
    struct amdoss_co_diag diag;
    memset(&diag, 0, sizeof(diag));
    int r = amdoss_co_assemble_source(src, &img, &img_sz, &diag);
    if (r != 0) return r;
    r = amdoss_gpu_code_object_load(gpu, img, (uint64_t)img_sz, out_co);
    free(img);
    return r;
}

static void ipc_make_sockaddr(const uint8_t id[AMDOSS_COLL_IPC_ID_BYTES],
                              struct sockaddr_un *addr, socklen_t *out_len) {
    static const char hex[] = "0123456789abcdef";
    memset(addr, 0, sizeof(*addr));
    addr->sun_family = AF_UNIX;
    addr->sun_path[0] = '\0';
    const char *prefix = "amdoss-coll-";
    size_t plen = strlen(prefix);
    memcpy(addr->sun_path + 1, prefix, plen);
    for (uint32_t i = 0; i < 16u; ++i) {
        addr->sun_path[1 + plen + 2 * i]     = hex[(id[i] >> 4) & 0xfu];
        addr->sun_path[1 + plen + 2 * i + 1] = hex[id[i] & 0xfu];
    }
    *out_len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1u + plen + 32u);
}

static int ipc_wait_fd(int fd, short events, uint64_t deadline_ms) {
    for (;;) {
        uint64_t now = ipc_monotonic_ms();
        if (now >= deadline_ms) return -ETIMEDOUT;
        int rem = (int)((deadline_ms - now > 1000ULL) ? 1000ULL : (deadline_ms - now));
        struct pollfd pfd = { .fd = fd, .events = events, .revents = 0 };
        int rc = poll(&pfd, 1, rem);
        if (rc > 0) return 0;
        if (rc < 0 && errno != EINTR) return -errno;
    }
}

static int ipc_send_fds(int sock, const void *payload, size_t payload_len,
                        const int *fds, size_t n_fds, uint64_t deadline_ms) {
    int r = ipc_wait_fd(sock, POLLOUT, deadline_ms);
    if (r != 0) return r;
    struct iovec iov = { .iov_base = (void *)(uintptr_t)payload, .iov_len = payload_len };
    union {
        char buf[CMSG_SPACE(sizeof(int) * (AMDOSS_COLL_MAX_RANKS + 2u))];
        struct cmsghdr align;
    } cmsg_u;
    memset(&cmsg_u, 0, sizeof(cmsg_u));

    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    if (n_fds > 0) {
        msg.msg_control = cmsg_u.buf;
        msg.msg_controllen = CMSG_SPACE(sizeof(int) * n_fds);
        struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
        cm->cmsg_level = SOL_SOCKET;
        cm->cmsg_type = SCM_RIGHTS;
        cm->cmsg_len = CMSG_LEN(sizeof(int) * n_fds);
        memcpy(CMSG_DATA(cm), fds, sizeof(int) * n_fds);
    }
    ssize_t sent;
    do {
        sent = sendmsg(sock, &msg, MSG_NOSIGNAL);
    } while (sent < 0 && errno == EINTR);
    if (sent != (ssize_t)payload_len) return (sent < 0) ? -errno : -EIO;
    return 0;
}

static int ipc_recv_fds(int sock, void *payload, size_t payload_len,
                        int *out_fds, size_t max_fds, size_t *out_n_fds,
                        uint64_t deadline_ms) {
    int r = ipc_wait_fd(sock, POLLIN, deadline_ms);
    if (r != 0) return r;
    struct iovec iov = { .iov_base = payload, .iov_len = payload_len };
    union {
        char buf[CMSG_SPACE(sizeof(int) * (AMDOSS_COLL_MAX_RANKS + 2u))];
        struct cmsghdr align;
    } cmsg_u;
    memset(&cmsg_u, 0, sizeof(cmsg_u));

    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cmsg_u.buf;
    msg.msg_controllen = sizeof(cmsg_u.buf);

    ssize_t got;
    do {
        got = recvmsg(sock, &msg, MSG_CMSG_CLOEXEC);
    } while (got < 0 && errno == EINTR);
    if (got != (ssize_t)payload_len) return (got < 0) ? -errno : -EIO;

    size_t n = 0;
    for (struct cmsghdr *cm = CMSG_FIRSTHDR(&msg); cm != NULL; cm = CMSG_NXTHDR(&msg, cm)) {
        if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) {
            size_t cnt = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            const int *src = (const int *)CMSG_DATA(cm);
            for (size_t i = 0; i < cnt; ++i) {
                if (n < max_fds) out_fds[n++] = src[i];
                else close(src[i]);
            }
        }
    }
    if (out_n_fds) *out_n_fds = n;
    return 0;
}

struct ipc_hello_msg {
    uint32_t rank;
    uint32_t has_dmabuf;
    uint64_t staging_bytes;
};

struct ipc_reply_msg {
    uint32_t fd_mask; /* bit r set iff peer r's dmabuf fd is included */
    uint32_t world_size;
    uint64_t shm_size;
    uint64_t staging_bytes;
};

int amdoss_coll_ipc_make_id(uint8_t out_id[AMDOSS_COLL_IPC_ID_BYTES]) {
    if (!out_id) return -EINVAL;
    memset(out_id, 0, AMDOSS_COLL_IPC_ID_BYTES);
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        size_t got = 0;
        while (got < AMDOSS_COLL_IPC_ID_BYTES) {
            ssize_t n = read(fd, out_id + got, AMDOSS_COLL_IPC_ID_BYTES - got);
            if (n <= 0) break;
            got += (size_t)n;
        }
        close(fd);
        if (got == AMDOSS_COLL_IPC_ID_BYTES) return 0;
    }
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t s0 = ((uint64_t)getpid() << 32) ^ (uint64_t)ts.tv_nsec ^ ((uint64_t)ts.tv_sec * 0x9E3779B97F4A7C15ULL);
    uint64_t s1 = s0 ^ 0xBF58476D1CE4E5B9ULL;
    for (uint32_t i = 0; i < 4u; ++i) {
        s0 = (s0 ^ (s0 >> 30)) * 0xBF58476D1CE4E5B9ULL;
        s1 = (s1 ^ (s1 >> 27)) * 0x94D049BB133111EBULL;
        uint64_t v = s0 ^ s1;
        memcpy(out_id + i * 8u, &v, 8u);
    }
    return 0;
}

static void *ipc_fallback_slot(amdoss_coll_ipc *ipc, uint32_t r) {
    return (unsigned char *)ipc->shm + COLL_IPC_SHM_HEADER_BYTES +
           (uint64_t)r * ipc->fallback_chunk_bytes;
}

int amdoss_coll_ipc_barrier(amdoss_coll_ipc *ipc, uint32_t timeout_ms) {
    if (!ipc || !ipc->shm) return -EINVAL;
    if (ipc->world_size <= 1u) return 0;
    if (__atomic_load_n(&ipc->local_aborted, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&ipc->shm->aborted, __ATOMIC_ACQUIRE)) {
        return -ECANCELED;
    }
    uint32_t target = ipc->local_epoch + 1u;
    if (__atomic_add_fetch(&ipc->shm->arrived, 1u, __ATOMIC_ACQ_REL) == ipc->world_size) {
        __atomic_store_n(&ipc->shm->arrived, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&ipc->shm->epoch, target, __ATOMIC_RELEASE);
        ipc->local_epoch = target;
        return 0;
    }
    uint64_t start_ms = ipc_monotonic_ms();
    uint64_t deadline = (timeout_ms == UINT32_MAX) ? UINT64_MAX : (start_ms + (uint64_t)timeout_ms);
    uint32_t spins = 0;
    for (;;) {
        uint32_t cur = __atomic_load_n(&ipc->shm->epoch, __ATOMIC_ACQUIRE);
        if ((int32_t)(cur - target) >= 0) {
            ipc->local_epoch = target;
            return 0;
        }
        if (__atomic_load_n(&ipc->local_aborted, __ATOMIC_ACQUIRE) ||
            __atomic_load_n(&ipc->shm->aborted, __ATOMIC_ACQUIRE)) {
            return -ECANCELED;
        }
        ++spins;
        if (spins < 4096u) {
#if defined(__x86_64__) || defined(__i386__)
            __asm__ __volatile__("pause");
#endif
            continue;
        }
        if (deadline != UINT64_MAX && ipc_monotonic_ms() >= deadline) {
            __atomic_store_n(&ipc->shm->aborted, 1u, __ATOMIC_RELEASE);
            return -ETIMEDOUT;
        }
        struct timespec ts = { .tv_sec = 0, .tv_nsec = 50000L };
        nanosleep(&ts, NULL);
    }
}

void amdoss_coll_ipc_abort(amdoss_coll_ipc *ipc) {
    if (!ipc) return;
    __atomic_store_n(&ipc->local_aborted, 1u, __ATOMIC_RELEASE);
    if (ipc->shm) __atomic_store_n(&ipc->shm->aborted, 1u, __ATOMIC_RELEASE);
}

void amdoss_coll_ipc_destroy(amdoss_coll_ipc *ipc) {
    if (!ipc) return;
    if (ipc->co_f32) amdoss_gpu_code_object_free(ipc->co_f32);
    if (ipc->co_f32_vec4) amdoss_gpu_code_object_free(ipc->co_f32_vec4);
    if (ipc->co_bf16) amdoss_gpu_code_object_free(ipc->co_bf16);
    if (ipc->co_copy_u8) amdoss_gpu_code_object_free(ipc->co_copy_u8);
    if (ipc->sdma_q) amdoss_kfd_queue_destroy(ipc->sdma_q);
    for (uint32_t i = 0; i < AMDOSS_COLL_MAX_RANKS; ++i) {
        if (ipc->peer_staging[i]) amdoss_kfd_buffer_free(ipc->peer_staging[i]);
    }
    if (ipc->kfd) amdoss_kfd_close(ipc->kfd);
    if (ipc->shm) {
        if (ipc->shm_owned_heap) free(ipc->shm);
        else munmap(ipc->shm, (size_t)ipc->shm_size);
    }
    free(ipc);
}

int amdoss_coll_ipc_init(amdoss_gpu *gpu, uint32_t world_size, uint32_t rank,
                         const uint8_t id[AMDOSS_COLL_IPC_ID_BYTES],
                         uint64_t staging_bytes, uint32_t timeout_ms,
                         amdoss_coll_ipc **out) {
    if (!out || !id || world_size == 0u || world_size > AMDOSS_COLL_MAX_RANKS ||
        rank >= world_size) {
        return -EINVAL;
    }
    *out = NULL;
    if (staging_bytes == 0ULL) staging_bytes = COLL_IPC_DEFAULT_STAGING;
    staging_bytes = (staging_bytes + 4095ULL) & ~4095ULL;
    if (staging_bytes > COLL_IPC_MAX_STAGING) staging_bytes = COLL_IPC_MAX_STAGING;
    uint64_t fb_chunk = (staging_bytes < COLL_IPC_FALLBACK_MAX) ? staging_bytes : COLL_IPC_FALLBACK_MAX;

    amdoss_coll_ipc *c = calloc(1, sizeof(*c));
    if (!c) return -ENOMEM;
    c->world_size = world_size;
    c->rank = rank;
    c->staging_bytes = staging_bytes;
    c->fallback_chunk_bytes = fb_chunk;
    c->gpu = gpu;

    int local_dmabuf_fd = -1;
    if (gpu) {
        if (amdoss_kfd_open(NULL, amdoss_gpu_fd(gpu), &c->kfd) == 0) {
            if (amdoss_kfd_buffer_alloc_vram(c->kfd, staging_bytes, &c->peer_staging[rank]) == 0) {
                c->peer_vas[rank] = amdoss_kfd_buffer_address(c->peer_staging[rank]);
                if (world_size > 1u) {
                    if (amdoss_kfd_buffer_export_dmabuf(c->peer_staging[rank], &local_dmabuf_fd) != 0) {
                        local_dmabuf_fd = -1;
                    }
                }
            }
            if (amdoss_kfd_queue_create_type(c->kfd, KFD_IOC_QUEUE_TYPE_SDMA_XGMI,
                                             1024u, &c->sdma_q) == 0) {
                c->using_xgmi_queues = 1u;
            } else {
                (void)amdoss_kfd_queue_create_type(c->kfd, KFD_IOC_QUEUE_TYPE_SDMA,
                                                   1024u, &c->sdma_q);
            }
        }
    }

    /* World size 1: no sockets or shared memory needed. */
    if (world_size == 1u) {
        c->shm_size = COLL_IPC_SHM_HEADER_BYTES;
        c->shm = calloc(1, (size_t)c->shm_size);
        if (!c->shm) {
            if (local_dmabuf_fd >= 0) close(local_dmabuf_fd);
            amdoss_coll_ipc_destroy(c);
            return -ENOMEM;
        }
        c->shm_owned_heap = 1;
        c->shm->magic = COLL_IPC_MAGIC;
        c->shm->version = COLL_IPC_VERSION;
        c->shm->world_size = 1u;
        c->use_p2p = (c->peer_staging[0] != NULL) ? 1u : 0u;
        *out = c;
        return 0;
    }

    uint64_t deadline = ipc_monotonic_ms() + (uint64_t)(timeout_ms ? timeout_ms : 15000u);
    struct sockaddr_un addr;
    socklen_t addrlen = 0;
    ipc_make_sockaddr(id, &addr, &addrlen);

    int shm_fd = -1;
    int peer_dmabuf_fds[AMDOSS_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < AMDOSS_COLL_MAX_RANKS; ++i) peer_dmabuf_fds[i] = -1;
    peer_dmabuf_fds[rank] = local_dmabuf_fd;

    int rc = 0;
    if (rank == 0u) {
        int lfd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (lfd < 0) { rc = -errno; goto fail_setup; }
        if (bind(lfd, (struct sockaddr *)&addr, addrlen) < 0 ||
            listen(lfd, (int)world_size) < 0) {
            rc = -errno;
            close(lfd);
            goto fail_setup;
        }

        int peer_socks[AMDOSS_COLL_MAX_RANKS];
        for (uint32_t i = 0; i < AMDOSS_COLL_MAX_RANKS; ++i) peer_socks[i] = -1;

        uint32_t connected = 1u;
        while (connected < world_size) {
            rc = ipc_wait_fd(lfd, POLLIN, deadline);
            if (rc != 0) break;
            int cfd = accept(lfd, NULL, NULL);
            if (cfd < 0) {
                if (errno == EINTR) continue;
                rc = -errno;
                break;
            }
            struct ipc_hello_msg hm;
            int rfds[2] = { -1, -1 };
            size_t nfds = 0;
            rc = ipc_recv_fds(cfd, &hm, sizeof(hm), rfds, 2u, &nfds, deadline);
            if (rc != 0 || hm.rank == 0u || hm.rank >= world_size || peer_socks[hm.rank] >= 0) {
                for (size_t i = 0; i < nfds; ++i) {
                    if (rfds[i] >= 0) close(rfds[i]);
                }
                close(cfd);
                if (rc == 0) rc = -EINVAL;
                break;
            }
            peer_socks[hm.rank] = cfd;
            size_t close_from = 0u;
            if (hm.has_dmabuf && nfds > 0u) {
                peer_dmabuf_fds[hm.rank] = rfds[0];
                close_from = 1u;
            }
            for (size_t i = close_from; i < nfds; ++i) {
                if (rfds[i] >= 0) close(rfds[i]);
            }
            if (hm.staging_bytes < staging_bytes && hm.staging_bytes >= 4096ULL) {
                staging_bytes = hm.staging_bytes;
                c->staging_bytes = staging_bytes;
            }
            ++connected;
        }
        close(lfd);

        if (rc == 0) {
            char shm_name[64];
            snprintf(shm_name, sizeof(shm_name), "/amci_%02x%02x%02x%02x%02x%02x%02x%02x",
                     id[0], id[1], id[2], id[3], id[4], id[5], id[6], id[7]);
            shm_fd = shm_open(shm_name, O_CREAT | O_EXCL | O_RDWR, 0600);
            if (shm_fd >= 0) {
                (void)shm_unlink(shm_name);
            } else {
                rc = -errno;
            }
        }
        if (rc == 0) {
            c->shm_size = COLL_IPC_SHM_HEADER_BYTES + (uint64_t)world_size * fb_chunk;
            if (ftruncate(shm_fd, (off_t)c->shm_size) != 0) rc = -errno;
        }
        if (rc == 0) {
            void *mp = mmap(NULL, (size_t)c->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
            if (mp == MAP_FAILED) rc = -errno;
            else {
                c->shm = (struct coll_ipc_shm *)mp;
                memset(c->shm, 0, COLL_IPC_SHM_HEADER_BYTES);
                c->shm->magic = COLL_IPC_MAGIC;
                c->shm->version = COLL_IPC_VERSION;
                c->shm->world_size = world_size;
                c->shm->staging_bytes = staging_bytes;
                c->shm->fallback_chunk_bytes = fb_chunk;
            }
        }
        if (rc == 0) {
            for (uint32_t r = 1u; r < world_size; ++r) {
                struct ipc_reply_msg rm;
                memset(&rm, 0, sizeof(rm));
                rm.world_size = world_size;
                rm.shm_size = c->shm_size;
                rm.staging_bytes = staging_bytes;
                int sfds[AMDOSS_COLL_MAX_RANKS + 1u];
                size_t nsfds = 0;
                sfds[nsfds++] = shm_fd;
                for (uint32_t p = 0u; p < world_size; ++p) {
                    if (p == r) continue;
                    if (peer_dmabuf_fds[p] >= 0) {
                        rm.fd_mask |= (1u << p);
                        sfds[nsfds++] = peer_dmabuf_fds[p];
                    }
                }
                rc = ipc_send_fds(peer_socks[r], &rm, sizeof(rm), sfds, nsfds, deadline);
                if (rc != 0) break;
            }
        }
        for (uint32_t r = 1u; r < world_size; ++r) {
            if (peer_socks[r] >= 0) close(peer_socks[r]);
        }
        if (rc != 0) goto fail_setup;
    } else {
        int sfd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (sfd < 0) { rc = -errno; goto fail_setup; }
        for (;;) {
            if (connect(sfd, (struct sockaddr *)&addr, addrlen) == 0) break;
            int e = errno;
            if (e != ECONNREFUSED && e != ENOENT && e != EAGAIN && e != EINTR) {
                rc = -e;
                close(sfd);
                goto fail_setup;
            }
            if (ipc_monotonic_ms() >= deadline) {
                rc = -ETIMEDOUT;
                close(sfd);
                goto fail_setup;
            }
            struct timespec ts = { .tv_sec = 0, .tv_nsec = 1000000L };
            nanosleep(&ts, NULL);
        }
        struct ipc_hello_msg hm;
        memset(&hm, 0, sizeof(hm));
        hm.rank = rank;
        hm.has_dmabuf = (local_dmabuf_fd >= 0) ? 1u : 0u;
        hm.staging_bytes = staging_bytes;
        rc = ipc_send_fds(sfd, &hm, sizeof(hm),
                          local_dmabuf_fd >= 0 ? &local_dmabuf_fd : NULL,
                          local_dmabuf_fd >= 0 ? 1u : 0u, deadline);
        if (rc != 0) { close(sfd); goto fail_setup; }

        struct ipc_reply_msg rm;
        int rfds[AMDOSS_COLL_MAX_RANKS + 1u];
        size_t nfds = 0;
        rc = ipc_recv_fds(sfd, &rm, sizeof(rm), rfds, AMDOSS_COLL_MAX_RANKS + 1u, &nfds, deadline);
        close(sfd);
        if (rc != 0 || nfds < 1u || rm.world_size != world_size) {
            for (size_t i = 0; i < nfds; ++i) close(rfds[i]);
            rc = (rc != 0) ? rc : -EIO;
            goto fail_setup;
        }
        shm_fd = rfds[0];
        size_t fi = 1u;
        for (uint32_t p = 0u; p < world_size; ++p) {
            if (p == rank) continue;
            if (rm.fd_mask & (1u << p)) {
                if (fi < nfds) peer_dmabuf_fds[p] = rfds[fi++];
            }
        }
        for (; fi < nfds; ++fi) close(rfds[fi]);
        c->shm_size = rm.shm_size;
        c->staging_bytes = rm.staging_bytes;
        void *mp = mmap(NULL, (size_t)c->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
        if (mp == MAP_FAILED) { rc = -errno; goto fail_setup; }
        c->shm = (struct coll_ipc_shm *)mp;
        c->fallback_chunk_bytes = c->shm->fallback_chunk_bytes;
    }

    if (shm_fd >= 0) { close(shm_fd); shm_fd = -1; }

    /* Import all peers' HBM staging buffers via KFD DMABUF when available. */
    uint32_t my_p2p = (c->kfd != NULL && c->peer_staging[rank] != NULL) ? 1u : 0u;
    if (my_p2p) {
        for (uint32_t p = 0u; p < world_size; ++p) {
            if (p == rank) continue;
            if (peer_dmabuf_fds[p] < 0) { my_p2p = 0u; break; }
            if (amdoss_kfd_buffer_import_dmabuf(c->kfd, peer_dmabuf_fds[p], &c->peer_staging[p]) != 0) {
                my_p2p = 0u;
                break;
            }
            c->peer_vas[p] = amdoss_kfd_buffer_address(c->peer_staging[p]);
        }
    }
    for (uint32_t p = 0u; p < world_size; ++p) {
        if (peer_dmabuf_fds[p] >= 0) { close(peer_dmabuf_fds[p]); peer_dmabuf_fds[p] = -1; }
    }

    uint32_t my_gpu_reduce = 0u;
    if (my_p2p && c->gpu && amdoss_kfd_gfx_version(c->kfd) == 90402u) {
        if (ipc_compile_and_load(c->gpu, k_ipc_reduce_f32_src, &c->co_f32) == 0 &&
            ipc_compile_and_load(c->gpu, k_ipc_reduce_f32_vec4_src, &c->co_f32_vec4) == 0 &&
            ipc_compile_and_load(c->gpu, k_ipc_reduce_bf16_src, &c->co_bf16) == 0 &&
            ipc_compile_and_load(c->gpu, k_ipc_copy_u8_src, &c->co_copy_u8) == 0) {
            my_gpu_reduce = 1u;
        }
    }

    c->shm->p2p_ok[rank] = my_p2p;
    c->shm->gpu_reduce_ok[rank] = my_gpu_reduce;
    rc = amdoss_coll_ipc_barrier(c, timeout_ms ? timeout_ms : 15000u);
    if (rc != 0) { amdoss_coll_ipc_destroy(c); return rc; }

    if (rank == 0u) {
        uint32_t all_p2p = 1u, all_red = 1u;
        for (uint32_t r = 0u; r < world_size; ++r) {
            if (!c->shm->p2p_ok[r]) all_p2p = 0u;
            if (!c->shm->gpu_reduce_ok[r]) all_red = 0u;
        }
        c->shm->use_p2p = all_p2p;
        c->shm->use_gpu_reduce = (all_p2p && all_red) ? 1u : 0u;
    }
    rc = amdoss_coll_ipc_barrier(c, timeout_ms ? timeout_ms : 15000u);
    if (rc != 0) { amdoss_coll_ipc_destroy(c); return rc; }

    c->use_p2p = c->shm->use_p2p;
    c->use_gpu_reduce = c->shm->use_gpu_reduce;
    *out = c;
    return 0;

fail_setup:
    if (shm_fd >= 0) close(shm_fd);
    for (uint32_t p = 0u; p < AMDOSS_COLL_MAX_RANKS; ++p) {
        if (peer_dmabuf_fds[p] >= 0) close(peer_dmabuf_fds[p]);
    }
    amdoss_coll_ipc_destroy(c);
    return rc ? rc : -EIO;
}

int amdoss_coll_ipc_info(const amdoss_coll_ipc *ipc,
                         struct amdoss_coll_ipc_info *out) {
    if (!ipc || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->world_size = ipc->world_size;
    out->rank = ipc->rank;
    out->use_p2p = ipc->use_p2p;
    out->use_gpu_reduce = ipc->use_gpu_reduce;
    out->using_xgmi_queues = ipc->using_xgmi_queues;
    out->staging_bytes = ipc->staging_bytes;
    return 0;
}

/* ---- GPU kernel helpers for direct XGMI P2P path ----------------------- */

static int ipc_launch_reduce_n(amdoss_coll_ipc *c, int is_bf16,
                               const uint64_t *src_vas, uint32_t src_count,
                               uint64_t dst_va, uint32_t count, float scale) {
    struct coll_ipc_reduce_ka ka;
    memset(&ka, 0, sizeof(ka));
    for (uint32_t i = 0; i < src_count; ++i) ka.src_vas[i] = src_vas[i];
    ka.dst_va = dst_va;
    ka.world_size = src_count;
    ka.scale = scale;

    int use_vec4 = (!is_bf16 && ((count & 3u) == 0u) && ((dst_va & 15ULL) == 0ULL));
    if (use_vec4) {
        for (uint32_t i = 0; i < src_count; ++i) {
            if ((src_vas[i] & 15ULL) != 0ULL) { use_vec4 = 0; break; }
        }
    }
    uint32_t items = use_vec4 ? (count >> 2) : count;
    ka.count = items;
    uint32_t wg = (items + 255u) / 256u;
    struct amdoss_gpu_kernel k = {
        .kernel_index = 0,
        .workgroup_size = { 256u, 1u, 1u },
        .grid_workgroups = { wg, 1u, 1u },
        .kernarg = &ka,
        .buffers = NULL,
        .buffer_count = 0,
    };
    amdoss_gpu_code_object *co = is_bf16 ? c->co_bf16
                                         : (use_vec4 ? c->co_f32_vec4 : c->co_f32);
    return amdoss_gpu_launch_kernel_async(c->gpu, co, &k, 1);
}

static int ipc_gpu_copy_bytes_async(amdoss_coll_ipc *c, uint64_t src_va,
                                    uint64_t dst_va, uint64_t bytes) {
    if (bytes == 0ULL) return 0;
    const uint64_t max_chunk = 1ULL << 30;
    while (bytes > 0ULL) {
        uint64_t step = bytes < max_chunk ? bytes : max_chunk;
        int rc;
        if (c->use_gpu_reduce) {
            if ((step & 3ULL) == 0ULL && (src_va & 3ULL) == 0ULL && (dst_va & 3ULL) == 0ULL) {
                rc = ipc_launch_reduce_n(c, 0, &src_va, 1u, dst_va, (uint32_t)(step >> 2), 1.0f);
            } else {
                struct coll_ipc_copy_u8_ka ka;
                memset(&ka, 0, sizeof(ka));
                ka.src_va = src_va;
                ka.dst_va = dst_va;
                ka.bytes = (uint32_t)step;
                uint32_t wg = ((uint32_t)step + 255u) / 256u;
                struct amdoss_gpu_kernel k = {
                    .kernel_index = 0,
                    .workgroup_size = { 256u, 1u, 1u },
                    .grid_workgroups = { wg, 1u, 1u },
                    .kernarg = &ka,
                    .buffers = NULL,
                    .buffer_count = 0,
                };
                rc = amdoss_gpu_launch_kernel_async(c->gpu, c->co_copy_u8, &k, 1);
            }
        } else if (c->sdma_q && (step & 3ULL) == 0ULL && (src_va & 3ULL) == 0ULL && (dst_va & 3ULL) == 0ULL) {
            rc = amdoss_kfd_sdma_copy_async(c->sdma_q, src_va, dst_va, (uint32_t)step);
        } else {
            return -ENOTSUP;
        }
        if (rc != 0) return rc;
        src_va += step;
        dst_va += step;
        bytes -= step;
    }
    return 0;
}

static int ipc_gpu_sync(amdoss_coll_ipc *c, uint32_t timeout_ms) {
    uint32_t tmo = timeout_ms ? timeout_ms : 10000u;
    if (c->use_gpu_reduce) {
        int r = amdoss_gpu_flush(c->gpu);
        if (r != 0) return r;
        return amdoss_gpu_wait_idle(c->gpu, tmo);
    }
    if (c->sdma_q) return amdoss_kfd_sdma_wait_idle(c->sdma_q, tmo);
    return 0;
}

/* ---- Collective Operations --------------------------------------------- */

int amdoss_coll_ipc_allreduce_f32(amdoss_coll_ipc *ipc,
                                  uint64_t gpu_va, void *host_ptr,
                                  uint64_t count, enum amdoss_coll_op op,
                                  uint32_t timeout_ms) {
    if (!ipc) return -EINVAL;
    if (count == 0ULL || ipc->world_size <= 1u) return 0;
    float scale = (op == AMDOSS_COLL_MEAN) ? (1.0f / (float)ipc->world_size) : 1.0f;

    if (ipc->use_p2p && ipc->use_gpu_reduce && gpu_va != 0ULL) {
        int r = amdoss_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
        uint64_t chunk_elems = ipc->staging_bytes / sizeof(float);
        for (uint64_t off = 0; off < count; off += chunk_elems) {
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * sizeof(float);
            r = ipc_gpu_copy_bytes_async(ipc, gpu_va + boff, ipc->peer_vas[ipc->rank], n * sizeof(float));
            if (r != 0) return r;
            r = ipc_gpu_sync(ipc, timeout_ms);
            if (r != 0) return r;
            r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;

            r = ipc_launch_reduce_n(ipc, 0, ipc->peer_vas, ipc->world_size,
                                    gpu_va + boff, (uint32_t)n, scale);
            if (r != 0) return r;
            r = ipc_gpu_sync(ipc, timeout_ms);
            if (r != 0) return r;
            r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;
        }
        return 0;
    }

    if (!host_ptr) return -EINVAL;
    if (ipc->gpu) {
        int r = amdoss_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
    }
    float *buf = (float *)host_ptr;
    uint64_t chunk_elems = ipc->fallback_chunk_bytes / sizeof(float);
    for (uint64_t off = 0; off < count; off += chunk_elems) {
        uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
        memcpy(ipc_fallback_slot(ipc, ipc->rank), buf + off, (size_t)(n * sizeof(float)));
        int r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
        const float *slots[AMDOSS_COLL_MAX_RANKS] = {0};
        for (uint32_t k = 0; k < ipc->world_size; ++k)
            slots[k] = (const float *)ipc_fallback_slot(ipc, k);
        for (uint64_t i = 0; i < n; ++i) {
            float acc = 0.0f;
            for (uint32_t k = 0; k < ipc->world_size; ++k) acc += slots[k][i];
            buf[off + i] = acc * scale;
        }
        r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
    }
    return 0;
}

int amdoss_coll_ipc_allreduce_bf16(amdoss_coll_ipc *ipc,
                                   uint64_t gpu_va, void *host_ptr,
                                   uint64_t count, enum amdoss_coll_op op,
                                   uint32_t timeout_ms) {
    if (!ipc) return -EINVAL;
    if (count == 0ULL || ipc->world_size <= 1u) return 0;
    float scale = (op == AMDOSS_COLL_MEAN) ? (1.0f / (float)ipc->world_size) : 1.0f;

    if (ipc->use_p2p && ipc->use_gpu_reduce && gpu_va != 0ULL) {
        int r = amdoss_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
        uint64_t chunk_elems = ipc->staging_bytes / sizeof(uint16_t);
        for (uint64_t off = 0; off < count; off += chunk_elems) {
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * sizeof(uint16_t);
            r = ipc_gpu_copy_bytes_async(ipc, gpu_va + boff, ipc->peer_vas[ipc->rank], n * sizeof(uint16_t));
            if (r != 0) return r;
            r = ipc_gpu_sync(ipc, timeout_ms);
            if (r != 0) return r;
            r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;

            r = ipc_launch_reduce_n(ipc, 1, ipc->peer_vas, ipc->world_size,
                                    gpu_va + boff, (uint32_t)n, scale);
            if (r != 0) return r;
            r = ipc_gpu_sync(ipc, timeout_ms);
            if (r != 0) return r;
            r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;
        }
        return 0;
    }

    if (!host_ptr) return -EINVAL;
    if (ipc->gpu) {
        int r = amdoss_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
    }
    uint16_t *buf = (uint16_t *)host_ptr;
    uint64_t chunk_elems = ipc->fallback_chunk_bytes / sizeof(uint16_t);
    for (uint64_t off = 0; off < count; off += chunk_elems) {
        uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
        memcpy(ipc_fallback_slot(ipc, ipc->rank), buf + off, (size_t)(n * sizeof(uint16_t)));
        int r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
        const uint16_t *slots[AMDOSS_COLL_MAX_RANKS] = {0};
        for (uint32_t k = 0; k < ipc->world_size; ++k)
            slots[k] = (const uint16_t *)ipc_fallback_slot(ipc, k);
        for (uint64_t i = 0; i < n; ++i) {
            float acc = 0.0f;
            for (uint32_t k = 0; k < ipc->world_size; ++k) acc += ipc_bf16_to_f32(slots[k][i]);
            buf[off + i] = ipc_f32_to_bf16_rn(acc * scale);
        }
        r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
    }
    return 0;
}

int amdoss_coll_ipc_reduce_scatter_f32(amdoss_coll_ipc *ipc,
                                       uint64_t in_va, const void *in_host,
                                       uint64_t out_va, void *out_host,
                                       uint64_t total_count,
                                       const uint64_t *bounds,
                                       enum amdoss_coll_op op,
                                       uint32_t timeout_ms) {
    if (!ipc || !bounds) return -EINVAL;
    if (bounds[0] != 0ULL || bounds[ipc->world_size] != total_count) return -EINVAL;
    for (uint32_t r = 0; r < ipc->world_size; ++r) {
        if (bounds[r + 1u] < bounds[r]) return -EINVAL;
    }
    if (total_count == 0ULL) return 0;

    uint64_t my_lo = bounds[ipc->rank];
    uint64_t my_hi = bounds[ipc->rank + 1u];
    uint64_t my_cnt = my_hi - my_lo;
    float scale = (op == AMDOSS_COLL_MEAN) ? (1.0f / (float)ipc->world_size) : 1.0f;

    if (ipc->world_size == 1u) {
        if (my_cnt == 0ULL) return 0;
        if (ipc->use_p2p && ipc->use_gpu_reduce && in_va != 0ULL && out_va != 0ULL) {
            if (in_va != out_va) {
                int r = ipc_gpu_copy_bytes_async(ipc, in_va, out_va, my_cnt * sizeof(float));
                if (r != 0) return r;
                return ipc_gpu_sync(ipc, timeout_ms);
            }
            return 0;
        }
        if (!in_host || !out_host) return -EINVAL;
        if (in_host != out_host) memcpy(out_host, in_host, (size_t)(my_cnt * sizeof(float)));
        return 0;
    }

    if (ipc->use_p2p && ipc->use_gpu_reduce && in_va != 0ULL && (my_cnt == 0ULL || out_va != 0ULL)) {
        int r = amdoss_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
        uint64_t chunk_elems = ipc->staging_bytes / sizeof(float);
        for (uint64_t off = 0; off < total_count; off += chunk_elems) {
            uint64_t n = (total_count - off < chunk_elems) ? (total_count - off) : chunk_elems;
            r = ipc_gpu_copy_bytes_async(ipc, in_va + off * sizeof(float),
                                         ipc->peer_vas[ipc->rank], n * sizeof(float));
            if (r != 0) return r;
            r = ipc_gpu_sync(ipc, timeout_ms);
            if (r != 0) return r;
            r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;

            uint64_t lo = (my_lo > off) ? my_lo : off;
            uint64_t hi = (my_hi < off + n) ? my_hi : (off + n);
            if (lo < hi) {
                uint64_t src_vas[AMDOSS_COLL_MAX_RANKS] = {0};
                uint64_t rel_boff = (lo - off) * sizeof(float);
                for (uint32_t k = 0; k < ipc->world_size; ++k)
                    src_vas[k] = ipc->peer_vas[k] + rel_boff;
                r = ipc_launch_reduce_n(ipc, 0, src_vas, ipc->world_size,
                                        out_va + (lo - my_lo) * sizeof(float),
                                        (uint32_t)(hi - lo), scale);
                if (r != 0) return r;
                r = ipc_gpu_sync(ipc, timeout_ms);
                if (r != 0) return r;
            }
            r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;
        }
        return 0;
    }

    if (!in_host || (my_cnt > 0ULL && !out_host)) return -EINVAL;
    if (ipc->gpu) {
        int r = amdoss_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
    }
    const float *in_f = (const float *)in_host;
    float *out_f = (float *)out_host;
    uint64_t chunk_elems = ipc->fallback_chunk_bytes / sizeof(float);
    for (uint64_t off = 0; off < total_count; off += chunk_elems) {
        uint64_t n = (total_count - off < chunk_elems) ? (total_count - off) : chunk_elems;
        memcpy(ipc_fallback_slot(ipc, ipc->rank), in_f + off, (size_t)(n * sizeof(float)));
        int r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
        uint64_t lo = (my_lo > off) ? my_lo : off;
        uint64_t hi = (my_hi < off + n) ? my_hi : (off + n);
        if (lo < hi) {
            const float *slots[AMDOSS_COLL_MAX_RANKS] = {0};
            for (uint32_t k = 0; k < ipc->world_size; ++k)
                slots[k] = (const float *)ipc_fallback_slot(ipc, k) + (lo - off);
            for (uint64_t i = 0; i < hi - lo; ++i) {
                float acc = 0.0f;
                for (uint32_t k = 0; k < ipc->world_size; ++k) acc += slots[k][i];
                out_f[(lo - my_lo) + i] = acc * scale;
            }
        }
        r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
    }
    return 0;
}

int amdoss_coll_ipc_reduce_f32(amdoss_coll_ipc *ipc,
                               uint64_t in_va, const void *in_host,
                               uint64_t out_va, void *out_host,
                               uint64_t count, uint32_t root,
                               enum amdoss_coll_op op, uint32_t timeout_ms) {
    if (!ipc || root >= ipc->world_size) return -EINVAL;
    uint64_t bounds[AMDOSS_COLL_MAX_RANKS + 1u];
    for (uint32_t r = 0; r <= ipc->world_size; ++r) {
        bounds[r] = (r <= root) ? 0ULL : count;
    }
    return amdoss_coll_ipc_reduce_scatter_f32(ipc, in_va, in_host, out_va, out_host,
                                              count, bounds, op, timeout_ms);
}

int amdoss_coll_ipc_allgather(amdoss_coll_ipc *ipc,
                              uint64_t buf_va, void *buf_host,
                              uint64_t total_bytes,
                              const uint64_t *byte_bounds,
                              uint32_t timeout_ms) {
    if (!ipc || !byte_bounds) return -EINVAL;
    if (byte_bounds[0] != 0ULL || byte_bounds[ipc->world_size] != total_bytes) return -EINVAL;
    uint64_t max_slice = 0ULL;
    for (uint32_t r = 0; r < ipc->world_size; ++r) {
        if (byte_bounds[r + 1u] < byte_bounds[r]) return -EINVAL;
        uint64_t len = byte_bounds[r + 1u] - byte_bounds[r];
        if (len > max_slice) max_slice = len;
    }
    if (total_bytes == 0ULL || max_slice == 0ULL || ipc->world_size <= 1u) return 0;

    uint64_t my_off = byte_bounds[ipc->rank];
    uint64_t my_len = byte_bounds[ipc->rank + 1u] - my_off;

    if (ipc->use_p2p && ipc->use_gpu_reduce && buf_va != 0ULL) {
        int r = amdoss_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
        uint64_t chunk = ipc->staging_bytes;
        for (uint64_t off = 0; off < max_slice; off += chunk) {
            if (off < my_len) {
                uint64_t n = (my_len - off < chunk) ? (my_len - off) : chunk;
                r = ipc_gpu_copy_bytes_async(ipc, buf_va + my_off + off,
                                             ipc->peer_vas[ipc->rank], n);
                if (r != 0) return r;
                r = ipc_gpu_sync(ipc, timeout_ms);
                if (r != 0) return r;
            }
            r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;

            int launched = 0;
            for (uint32_t p = 0; p < ipc->world_size; ++p) {
                if (p == ipc->rank) continue;
                uint64_t plen = byte_bounds[p + 1u] - byte_bounds[p];
                if (off >= plen) continue;
                uint64_t n = (plen - off < chunk) ? (plen - off) : chunk;
                r = ipc_gpu_copy_bytes_async(ipc, ipc->peer_vas[p],
                                             buf_va + byte_bounds[p] + off, n);
                if (r != 0) return r;
                launched = 1;
            }
            if (launched) {
                r = ipc_gpu_sync(ipc, timeout_ms);
                if (r != 0) return r;
            }
            r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;
        }
        return 0;
    }

    if (!buf_host) return -EINVAL;
    if (ipc->gpu) {
        int r = amdoss_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
    }
    unsigned char *buf = (unsigned char *)buf_host;
    uint64_t chunk = ipc->fallback_chunk_bytes;
    for (uint64_t off = 0; off < max_slice; off += chunk) {
        if (off < my_len) {
            uint64_t n = (my_len - off < chunk) ? (my_len - off) : chunk;
            memcpy(ipc_fallback_slot(ipc, ipc->rank), buf + my_off + off, (size_t)n);
        }
        int r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
        for (uint32_t p = 0; p < ipc->world_size; ++p) {
            if (p == ipc->rank) continue;
            uint64_t plen = byte_bounds[p + 1u] - byte_bounds[p];
            if (off >= plen) continue;
            uint64_t n = (plen - off < chunk) ? (plen - off) : chunk;
            memcpy(buf + byte_bounds[p] + off, ipc_fallback_slot(ipc, p), (size_t)n);
        }
        r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
    }
    return 0;
}

int amdoss_coll_ipc_broadcast(amdoss_coll_ipc *ipc,
                              uint64_t buf_va, void *buf_host,
                              uint64_t bytes, uint32_t root,
                              uint32_t timeout_ms) {
    if (!ipc || root >= ipc->world_size) return -EINVAL;
    uint64_t bounds[AMDOSS_COLL_MAX_RANKS + 1u];
    for (uint32_t r = 0; r <= ipc->world_size; ++r) {
        bounds[r] = (r <= root) ? 0ULL : bytes;
    }
    return amdoss_coll_ipc_allgather(ipc, buf_va, buf_host, bytes, bounds, timeout_ms);
}

int amdoss_coll_ipc_alltoall_v(amdoss_coll_ipc *ipc,
                               uint64_t send_va, const void *send_host,
                               const uint64_t *send_bytes,
                               uint64_t recv_va, void *recv_host,
                               const uint64_t *recv_bytes,
                               uint32_t timeout_ms) {
    if (!ipc || !send_bytes || !recv_bytes) return -EINVAL;
    uint32_t W = ipc->world_size;
    uint32_t me = ipc->rank;
    if (W == 0u || W > AMDOSS_COLL_MAX_RANKS || me >= W) return -EINVAL;
    if (send_bytes[me] != recv_bytes[me]) return -EINVAL;

    uint64_t so[AMDOSS_COLL_MAX_RANKS + 1u];
    uint64_t ro[AMDOSS_COLL_MAX_RANKS + 1u];
    so[0] = 0ULL;
    ro[0] = 0ULL;
    for (uint32_t k = 0; k < W; ++k) {
        if (send_bytes[k] > UINT64_MAX - so[k]) return -EINVAL;
        if (recv_bytes[k] > UINT64_MAX - ro[k]) return -EINVAL;
        so[k + 1u] = so[k] + send_bytes[k];
        ro[k + 1u] = ro[k] + recv_bytes[k];
    }
    if (send_va != 0ULL && so[W] > UINT64_MAX - send_va) return -EINVAL;
    if (recv_va != 0ULL && ro[W] > UINT64_MAX - recv_va) return -EINVAL;

    if (W == 1u) {
        if (send_bytes[0] == 0ULL) return 0;
        if (ipc->use_p2p && ipc->use_gpu_reduce && send_va != 0ULL && recv_va != 0ULL) {
            if (send_va != recv_va) {
                int r = ipc_gpu_copy_bytes_async(ipc, send_va, recv_va, send_bytes[0]);
                if (r != 0) return r;
                return ipc_gpu_sync(ipc, timeout_ms);
            }
            return 0;
        }
        if (!send_host || !recv_host) return -EINVAL;
        if (send_host != recv_host) memcpy(recv_host, send_host, (size_t)send_bytes[0]);
        return 0;
    }

    for (uint32_t k = 0; k < W; ++k) {
        ipc->shm->send_bytes[me][k] = send_bytes[k];
        ipc->shm->recv_bytes[me][k] = recv_bytes[k];
    }
    int r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
    if (r != 0) return r;

    for (uint32_t s = 0; s < W; ++s) {
        for (uint32_t d = 0; d < W; ++d) {
            if (ipc->shm->send_bytes[s][d] != ipc->shm->recv_bytes[d][s]) return -EINVAL;
        }
    }

    int use_gpu = (ipc->use_p2p && ipc->use_gpu_reduce &&
                   (so[W] == 0ULL || send_va != 0ULL) &&
                   (ro[W] == 0ULL || recv_va != 0ULL));
    if (use_gpu) {
        r = amdoss_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
        if (send_bytes[me] > 0ULL) {
            r = ipc_gpu_copy_bytes_async(ipc, send_va + so[me], recv_va + ro[me], send_bytes[me]);
            if (r != 0) return r;
            r = ipc_gpu_sync(ipc, timeout_ms);
            if (r != 0) return r;
        }
        uint64_t chunk = ipc->staging_bytes;
        for (uint32_t step = 1u; step < W; ++step) {
            uint64_t max_len = 0ULL;
            for (uint32_t s = 0; s < W; ++s) {
                uint64_t l = ipc->shm->send_bytes[s][(s + step) % W];
                if (l > max_len) max_len = l;
            }
            if (max_len == 0ULL) continue;
            uint32_t dst = (me + step) % W;
            uint32_t src = (me + W - step) % W;
            uint64_t slen = send_bytes[dst];
            uint64_t rlen = recv_bytes[src];
            for (uint64_t off = 0; off < max_len; off += chunk) {
                if (off < slen) {
                    uint64_t n = (slen - off < chunk) ? (slen - off) : chunk;
                    r = ipc_gpu_copy_bytes_async(ipc, send_va + so[dst] + off,
                                                 ipc->peer_vas[me], n);
                    if (r != 0) return r;
                    r = ipc_gpu_sync(ipc, timeout_ms);
                    if (r != 0) return r;
                }
                r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
                if (r != 0) return r;
                if (off < rlen) {
                    uint64_t n = (rlen - off < chunk) ? (rlen - off) : chunk;
                    r = ipc_gpu_copy_bytes_async(ipc, ipc->peer_vas[src],
                                                 recv_va + ro[src] + off, n);
                    if (r != 0) return r;
                    r = ipc_gpu_sync(ipc, timeout_ms);
                    if (r != 0) return r;
                }
                r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
                if (r != 0) return r;
            }
        }
        return 0;
    }

    if ((so[W] > 0ULL && !send_host) || (ro[W] > 0ULL && !recv_host)) return -EINVAL;
    if (ipc->gpu) {
        r = amdoss_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
    }
    const unsigned char *sp = (const unsigned char *)send_host;
    unsigned char *rp = (unsigned char *)recv_host;
    if (send_bytes[me] > 0ULL) memcpy(rp + ro[me], sp + so[me], (size_t)send_bytes[me]);
    uint64_t chunk = ipc->fallback_chunk_bytes;
    for (uint32_t step = 1u; step < W; ++step) {
        uint64_t max_len = 0ULL;
        for (uint32_t s = 0; s < W; ++s) {
            uint64_t l = ipc->shm->send_bytes[s][(s + step) % W];
            if (l > max_len) max_len = l;
        }
        if (max_len == 0ULL) continue;
        uint32_t dst = (me + step) % W;
        uint32_t src = (me + W - step) % W;
        uint64_t slen = send_bytes[dst];
        uint64_t rlen = recv_bytes[src];
        for (uint64_t off = 0; off < max_len; off += chunk) {
            if (off < slen) {
                uint64_t n = (slen - off < chunk) ? (slen - off) : chunk;
                memcpy(ipc_fallback_slot(ipc, me), sp + so[dst] + off, (size_t)n);
            }
            r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;
            if (off < rlen) {
                uint64_t n = (rlen - off < chunk) ? (rlen - off) : chunk;
                memcpy(rp + ro[src] + off, ipc_fallback_slot(ipc, src), (size_t)n);
            }
            r = amdoss_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;
        }
    }
    return 0;
}
