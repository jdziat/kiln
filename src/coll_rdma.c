/* SPDX-License-Identifier: MIT */
/* libkiln_coll: Multi-node ConnectX-7 RDMA (RoCEv2 / InfiniBand) + TCP fallback
 * collective engine targeting dual-200 Gb/s NVIDIA DGX Spark clusters.
 *
 * Zero build-time or link-time dependencies: discovers local RDMA HCAs via
 * /sys/class/infiniband and dynamically loads libibverbs.so.1 via dlopen()
 * using pinned rdma-core IBVERBS_1.1 ABI structs. Falls back cleanly to a
 * full-mesh TCP_NODELAY socket transport whenever RDMA hardware or libibverbs
 * is absent (or force_tcp != 0).
 *
 * Pure ISO C11 + POSIX sockets. Deterministic rank-order reductions (0 + 1 +
 * ... + W-1) guarantee bit-identical F32 and BF16 results across all nodes. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <kiln/coll.h>

#include <arpa/inet.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define COLL_NET_DEFAULT_STAGING  (16ULL << 20) /* 16 MiB */
#define COLL_NET_DEFAULT_TIMEOUT  30000u
#define COLL_NET_MAGIC            0x4B4E4554u   /* "KNET" */

/* ---- Pinned rdma-core IBVERBS_1.1 ABI (zero <infiniband/verbs.h> dep) ---- */

#define KILN_IBV_PORT_ACTIVE        4
#define KILN_IBV_LINK_LAYER_IB      1
#define KILN_IBV_LINK_LAYER_ETH     2
#define KILN_IBV_QPT_RC             2
#define KILN_IBV_MTU_4096           5
#define KILN_IBV_MTU_1024           3

#define KILN_IBV_ACCESS_LOCAL_WRITE  (1 << 0)
#define KILN_IBV_ACCESS_REMOTE_WRITE (1 << 1)
#define KILN_IBV_ACCESS_REMOTE_READ  (1 << 2)

#define KILN_IBV_QPS_INIT           1
#define KILN_IBV_QPS_RTR            2
#define KILN_IBV_QPS_RTS            3

#define KILN_IBV_QP_STATE               (1 << 0)
#define KILN_IBV_QP_AV                  (1 << 7)
#define KILN_IBV_QP_PATH_MTU            (1 << 8)
#define KILN_IBV_QP_TIMEOUT             (1 << 9)
#define KILN_IBV_QP_RETRY_CNT           (1 << 10)
#define KILN_IBV_QP_RNR_RETRY           (1 << 11)
#define KILN_IBV_QP_RQ_PSN              (1 << 12)
#define KILN_IBV_QP_MAX_QP_RD_ATOMIC    (1 << 13)
#define KILN_IBV_QP_MIN_RNR_TIMER       (1 << 15)
#define KILN_IBV_QP_SQ_PSN              (1 << 16)
#define KILN_IBV_QP_MAX_DEST_RD_ATOMIC  (1 << 17)
#define KILN_IBV_QP_ACCESS_FLAGS        (1 << 19)
#define KILN_IBV_QP_PKEY_INDEX          (1 << 20)
#define KILN_IBV_QP_PORT                (1 << 21)
#define KILN_IBV_QP_DEST_QPN            (1 << 22)

#define KILN_IBV_WR_RDMA_WRITE          0
#define KILN_IBV_WR_RDMA_WRITE_WITH_IMM 1
#define KILN_IBV_WR_SEND                2
#define KILN_IBV_SEND_SIGNALED          (1 << 1)
#define KILN_IBV_WC_SUCCESS             0

struct kiln_ibv_device;
struct kiln_ibv_pd;

struct kiln_ibv_sge {
    uint64_t addr;
    uint32_t length;
    uint32_t lkey;
};

struct kiln_ibv_send_wr {
    uint64_t wr_id;
    struct kiln_ibv_send_wr *next;
    struct kiln_ibv_sge *sg_list;
    int num_sge;
    int opcode;
    unsigned int send_flags;
    uint32_t imm_data;
    union {
        struct {
            uint64_t remote_addr;
            uint32_t rkey;
        } rdma;
        uint8_t raw[88];
    } wr;
};

struct kiln_ibv_recv_wr {
    uint64_t wr_id;
    struct kiln_ibv_recv_wr *next;
    struct kiln_ibv_sge *sg_list;
    int num_sge;
};

struct kiln_ibv_wc {
    uint64_t wr_id;
    int status;
    int opcode;
    uint32_t vendor_err;
    uint32_t byte_len;
    uint32_t imm_data;
    uint32_t qp_num;
    uint32_t src_qp;
    unsigned int wc_flags;
    uint16_t pkey_index;
    uint16_t slid;
    uint8_t sl;
    uint8_t dlid_path_bits;
    uint8_t pad[2];
};

struct kiln_ibv_mr {
    void *context;
    void *pd;
    void *addr;
    size_t length;
    uint32_t handle;
    uint32_t lkey;
    uint32_t rkey;
    uint32_t pad;
};

struct kiln_ibv_qp_cap {
    uint32_t max_send_wr;
    uint32_t max_recv_wr;
    uint32_t max_send_sge;
    uint32_t max_recv_sge;
    uint32_t max_inline_data;
};

struct kiln_ibv_qp_init_attr {
    void *qp_context;
    void *send_cq;
    void *recv_cq;
    void *srq;
    struct kiln_ibv_qp_cap cap;
    int qp_type;
    int sq_sig_all;
    uint32_t pad;
};

struct kiln_ibv_global_route {
    uint8_t dgid[16];
    uint32_t flow_label;
    uint8_t sgid_index;
    uint8_t hop_limit;
    uint8_t traffic_class;
    uint8_t pad;
};

struct kiln_ibv_ah_attr {
    struct kiln_ibv_global_route grh;
    uint16_t dlid;
    uint8_t sl;
    uint8_t src_path_bits;
    uint8_t static_rate;
    uint8_t is_global;
    uint8_t port_num;
    uint8_t pad;
};

struct kiln_ibv_qp_attr {
    int qp_state;
    int cur_qp_state;
    int path_mtu;
    int path_mig_state;
    uint32_t qkey;
    uint32_t rq_psn;
    uint32_t sq_psn;
    uint32_t dest_qp_num;
    unsigned int qp_access_flags;
    struct kiln_ibv_qp_cap cap;
    struct kiln_ibv_ah_attr ah_attr;
    struct kiln_ibv_ah_attr alt_ah_attr;
    uint16_t pkey_index;
    uint16_t alt_pkey_index;
    uint8_t en_sqd_async_notify;
    uint8_t sq_draining;
    uint8_t max_rd_atomic;
    uint8_t max_dest_rd_atomic;
    uint8_t min_rnr_timer;
    uint8_t port_num;
    uint8_t timeout;
    uint8_t retry_cnt;
    uint8_t rnr_retry;
    uint8_t alt_port_num;
    uint8_t alt_timeout;
    uint8_t pad0;
    uint32_t rate_limit;
    uint32_t pad1;
};

struct kiln_ibv_port_attr {
    uint8_t raw[56];
};

struct kiln_ibv_context;
struct kiln_ibv_cq {
    struct kiln_ibv_context *context;
    uint8_t opaque[120];
};
struct kiln_ibv_qp {
    struct kiln_ibv_context *context;
    uint8_t opaque_pre[44];
    uint32_t qp_num;
    uint8_t opaque_post[104];
};

typedef int (*kiln_ibv_poll_cq_fn)(struct kiln_ibv_cq *cq, int num_entries,
                                   struct kiln_ibv_wc *wc);
typedef int (*kiln_ibv_post_send_fn)(struct kiln_ibv_qp *qp,
                                     struct kiln_ibv_send_wr *wr,
                                     struct kiln_ibv_send_wr **bad_wr);
typedef int (*kiln_ibv_post_recv_fn)(struct kiln_ibv_qp *qp,
                                     struct kiln_ibv_recv_wr *wr,
                                     struct kiln_ibv_recv_wr **bad_wr);

struct kiln_ibv_context_ops {
    void *fn[32]; /* poll_cq at byte 88 (idx 11), post_send at 200 (idx 25), post_recv at 208 (idx 26) */
};

struct kiln_ibv_context {
    struct kiln_ibv_device *device;
    struct kiln_ibv_context_ops ops;
    uint8_t opaque[64];
};

_Static_assert(sizeof(struct kiln_ibv_sge) == 16, "ibv_sge ABI");
_Static_assert(sizeof(struct kiln_ibv_send_wr) == 128, "ibv_send_wr ABI");
_Static_assert(sizeof(struct kiln_ibv_recv_wr) == 32, "ibv_recv_wr ABI");
_Static_assert(sizeof(struct kiln_ibv_wc) == 48, "ibv_wc ABI");
_Static_assert(sizeof(struct kiln_ibv_mr) == 48, "ibv_mr ABI");
_Static_assert(offsetof(struct kiln_ibv_qp, qp_num) == 52, "ibv_qp.qp_num ABI");
_Static_assert(offsetof(struct kiln_ibv_context, ops) == 8, "ibv_context.ops ABI");
_Static_assert(offsetof(struct kiln_ibv_qp_attr, port_num) == 129, "ibv_qp_attr.port_num ABI");
_Static_assert(offsetof(struct kiln_ibv_qp_attr, ah_attr) == 56, "ibv_qp_attr.ah_attr ABI");
_Static_assert(sizeof(struct kiln_ibv_qp_attr) == 144, "ibv_qp_attr ABI");
_Static_assert(sizeof(struct kiln_ibv_qp_init_attr) == 64, "ibv_qp_init_attr ABI");

static inline int kiln_ibv_poll_cq(struct kiln_ibv_cq *cq, int n, struct kiln_ibv_wc *wc) {
    kiln_ibv_poll_cq_fn fn = NULL;
    memcpy(&fn, &cq->context->ops.fn[11], sizeof(fn));
    return fn(cq, n, wc);
}

static inline int kiln_ibv_post_send(struct kiln_ibv_qp *qp, struct kiln_ibv_send_wr *wr,
                                     struct kiln_ibv_send_wr **bad) {
    kiln_ibv_post_send_fn fn = NULL;
    memcpy(&fn, &qp->context->ops.fn[25], sizeof(fn));
    return fn(qp, wr, bad);
}

static inline int kiln_ibv_post_recv(struct kiln_ibv_qp *qp, struct kiln_ibv_recv_wr *wr,
                                     struct kiln_ibv_recv_wr **bad) {
    kiln_ibv_post_recv_fn fn = NULL;
    memcpy(&fn, &qp->context->ops.fn[26], sizeof(fn));
    return fn(qp, wr, bad);
}

struct ibv_api {
    void *dl;
    struct kiln_ibv_device **(*get_device_list)(int *num_devices);
    void (*free_device_list)(struct kiln_ibv_device **list);
    const char *(*get_device_name)(struct kiln_ibv_device *dev);
    struct kiln_ibv_context *(*open_device)(struct kiln_ibv_device *dev);
    int (*close_device)(struct kiln_ibv_context *ctx);
    struct kiln_ibv_pd *(*alloc_pd)(struct kiln_ibv_context *ctx);
    int (*dealloc_pd)(struct kiln_ibv_pd *pd);
    struct kiln_ibv_cq *(*create_cq)(struct kiln_ibv_context *ctx, int cqe,
                                     void *cq_ctx, void *channel, int comp_vec);
    int (*destroy_cq)(struct kiln_ibv_cq *cq);
    struct kiln_ibv_qp *(*create_qp)(struct kiln_ibv_pd *pd,
                                     struct kiln_ibv_qp_init_attr *attr);
    int (*destroy_qp)(struct kiln_ibv_qp *qp);
    int (*modify_qp)(struct kiln_ibv_qp *qp, struct kiln_ibv_qp_attr *attr, int mask);
    struct kiln_ibv_mr *(*reg_mr)(struct kiln_ibv_pd *pd, void *addr,
                                  size_t length, int access);
    struct kiln_ibv_mr *(*reg_dmabuf_mr)(struct kiln_ibv_pd *pd, uint64_t offset,
                                         size_t length, uint64_t iova, int fd,
                                         int access);
    int (*dereg_mr)(struct kiln_ibv_mr *mr);
    int (*query_port)(struct kiln_ibv_context *ctx, uint8_t port_num,
                      struct kiln_ibv_port_attr *attr);
    int (*query_gid)(struct kiln_ibv_context *ctx, uint8_t port_num,
                     int index, uint8_t gid[16]);
};

static int ibv_load_api(struct ibv_api *api) {
    memset(api, 0, sizeof(*api));
    api->dl = dlopen("libibverbs.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!api->dl) return -ENOENT;
#define LOAD_SYM(field, name) do { \
    void *p = dlsym(api->dl, name); \
    if (!p) { dlclose(api->dl); memset(api, 0, sizeof(*api)); return -ENOENT; } \
    memcpy(&api->field, &p, sizeof(p)); \
} while (0)
    LOAD_SYM(get_device_list, "ibv_get_device_list");
    LOAD_SYM(free_device_list, "ibv_free_device_list");
    LOAD_SYM(get_device_name, "ibv_get_device_name");
    LOAD_SYM(open_device, "ibv_open_device");
    LOAD_SYM(close_device, "ibv_close_device");
    LOAD_SYM(alloc_pd, "ibv_alloc_pd");
    LOAD_SYM(dealloc_pd, "ibv_dealloc_pd");
    LOAD_SYM(create_cq, "ibv_create_cq");
    LOAD_SYM(destroy_cq, "ibv_destroy_cq");
    LOAD_SYM(create_qp, "ibv_create_qp");
    LOAD_SYM(destroy_qp, "ibv_destroy_qp");
    LOAD_SYM(modify_qp, "ibv_modify_qp");
    LOAD_SYM(reg_mr, "ibv_reg_mr");
    LOAD_SYM(dereg_mr, "ibv_dereg_mr");
    LOAD_SYM(query_port, "ibv_query_port");
    LOAD_SYM(query_gid, "ibv_query_gid");
#undef LOAD_SYM
    /* Optional GPUDirect RDMA dma-buf MR registration (rdma-core >= v34). */
    {
        void *p = dlsym(api->dl, "ibv_reg_dmabuf_mr");
        if (p) memcpy(&api->reg_dmabuf_mr, &p, sizeof(p));
    }
    return 0;
}

static void ibv_unload_api(struct ibv_api *api) {
    if (api && api->dl) dlclose(api->dl);
    if (api) memset(api, 0, sizeof(*api));
}

/* ---- Sysfs RDMA HCA Discovery (ConnectX-7 mlx5_0 / mlx5_1) -------------- */

static int read_sysfs_str(const char *path, char *buf, size_t cap) {
    FILE *f = fopen(path, "r");
    if (!f) return -ENOENT;
    if (!fgets(buf, (int)cap, f)) { fclose(f); return -EIO; }
    fclose(f);
    size_t n = strlen(buf);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
    return 0;
}

static uint8_t find_rocev2_gid_index(const char *hca, uint8_t port) {
    char path[512], val[64];
    for (int idx = 0; idx < 16; ++idx) {
        snprintf(path, sizeof(path),
                 "/sys/class/infiniband/%.63s/ports/%u/gid_attrs/types/%d",
                 hca, (unsigned)port, idx);
        if (read_sysfs_str(path, val, sizeof(val)) == 0 &&
            strstr(val, "RoCE v2") != NULL) {
            snprintf(path, sizeof(path),
                     "/sys/class/infiniband/%.63s/ports/%u/gids/%d",
                     hca, (unsigned)port, idx);
            char gid[64];
            if (read_sysfs_str(path, gid, sizeof(gid)) == 0 &&
                strstr(gid, "0000:0000:0000:0000:0000:ffff:") != NULL) {
                return (uint8_t)idx;
            }
        }
    }
    return 0u;
}

int kiln_coll_net_probe(struct kiln_coll_net_hca *out, uint32_t max_hcas,
                        uint32_t *out_count) {
    if (!out_count) return -EINVAL;
    *out_count = 0u;

    DIR *dir = opendir("/sys/class/infiniband");
    if (!dir) return 0;

    uint32_t found = 0u;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char path[512], buf[128];
        for (uint8_t p = 1u; p <= 2u; ++p) {
            snprintf(path, sizeof(path), "/sys/class/infiniband/%.63s/ports/%u/state",
                     ent->d_name, (unsigned)p);
            if (read_sysfs_str(path, buf, sizeof(buf)) != 0) continue;
            unsigned st = 0;
            (void)sscanf(buf, "%u", &st);
            if (st != KILN_IBV_PORT_ACTIVE) continue;

            uint8_t ll = KILN_IBV_LINK_LAYER_ETH;
            snprintf(path, sizeof(path), "/sys/class/infiniband/%.63s/ports/%u/link_layer",
                     ent->d_name, (unsigned)p);
            if (read_sysfs_str(path, buf, sizeof(buf)) == 0 &&
                strstr(buf, "InfiniBand") != NULL) {
                ll = KILN_IBV_LINK_LAYER_IB;
            }

            uint32_t gbps = 0;
            snprintf(path, sizeof(path), "/sys/class/infiniband/%.63s/ports/%u/rate",
                     ent->d_name, (unsigned)p);
            if (read_sysfs_str(path, buf, sizeof(buf)) == 0) {
                unsigned rate_val = 0;
                if (sscanf(buf, "%u", &rate_val) == 1) gbps = rate_val;
            }

            if (out && found < max_hcas) {
                struct kiln_coll_net_hca *h = &out[found];
                memset(h, 0, sizeof(*h));
                snprintf(h->name, sizeof(h->name), "%.63s", ent->d_name);
                h->port_num = p;
                h->link_layer = ll;
                h->state = (uint8_t)st;
                h->rate_gbps = gbps;
                h->gid_index = (ll == KILN_IBV_LINK_LAYER_ETH)
                                   ? find_rocev2_gid_index(ent->d_name, p) : 0u;
            }
            ++found;
            break;
        }
    }
    closedir(dir);
    *out_count = found;
    return 0;
}

/* ---- Socket & Timing Helpers -------------------------------------------- */

static uint64_t net_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static int sock_wait(int fd, short events, uint64_t deadline_ms) {
    for (;;) {
        uint64_t now = net_now_ms();
        if (now >= deadline_ms) return -ETIMEDOUT;
        int rem = (int)((deadline_ms - now > 1000ULL) ? 1000ULL : (deadline_ms - now));
        struct pollfd pfd = { .fd = fd, .events = events, .revents = 0 };
        int rc = poll(&pfd, 1, rem);
        if (rc > 0) {
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
                if (!(pfd.revents & events)) return -ECONNRESET;
            }
            return 0;
        }
        if (rc < 0 && errno != EINTR) return -errno;
    }
}

static int sock_send_all(int fd, const void *buf, size_t len, uint64_t deadline_ms) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t off = 0;
    while (off < len) {
        int r = sock_wait(fd, POLLOUT, deadline_ms);
        if (r != 0) return r;
        ssize_t n = send(fd, p + off, len - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -errno;
        }
        if (n == 0) return -ECONNRESET;
        off += (size_t)n;
    }
    return 0;
}

static int sock_recv_all(int fd, void *buf, size_t len, uint64_t deadline_ms) {
    uint8_t *p = (uint8_t *)buf;
    size_t off = 0;
    while (off < len) {
        int r = sock_wait(fd, POLLIN, deadline_ms);
        if (r != 0) return r;
        ssize_t n = recv(fd, p + off, len - off, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -errno;
        }
        if (n == 0) return -ECONNRESET;
        off += (size_t)n;
    }
    return 0;
}

static void sock_tune(int fd) {
    int one = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    int bufsz = 4 << 20;
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bufsz, sizeof(bufsz));
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bufsz, sizeof(bufsz));
}

static int tcp_listen_ephemeral(uint32_t bind_ip_be, uint16_t port_host,
                                int *out_fd, uint16_t *out_port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -errno;
    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = bind_ip_be;
    sin.sin_port = htons(port_host);
    if (bind(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
        int err = -errno;
        close(fd);
        return err;
    }
    if (listen(fd, 64) != 0) {
        int err = -errno;
        close(fd);
        return err;
    }
    socklen_t slen = sizeof(sin);
    if (getsockname(fd, (struct sockaddr *)&sin, &slen) != 0) {
        int err = -errno;
        close(fd);
        return err;
    }
    *out_fd = fd;
    if (out_port) *out_port = ntohs(sin.sin_port);
    return 0;
}

static int tcp_connect_addr(const char *host, uint16_t port, uint64_t deadline_ms,
                            int *out_fd) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char port_s[16];
    snprintf(port_s, sizeof(port_s), "%u", (unsigned)port);
    if (getaddrinfo(host, port_s, &hints, &res) != 0 || !res) return -EHOSTUNREACH;

    int last_err = -ECONNREFUSED;
    while (net_now_ms() < deadline_ms) {
        int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (fd < 0) { last_err = -errno; break; }
        if (connect(fd, res->ai_addr, res->ai_addrlen) == 0) {
            sock_tune(fd);
            freeaddrinfo(res);
            *out_fd = fd;
            return 0;
        }
        last_err = -errno;
        close(fd);
        struct timespec sl = { .tv_sec = 0, .tv_nsec = 5000000L }; /* 5 ms */
        nanosleep(&sl, NULL);
    }
    freeaddrinfo(res);
    return last_err;
}

/* ---- Multi-node Context ------------------------------------------------- */

struct rdma_peer_info {
    uint32_t qp_num;
    uint32_t psn;
    uint32_t rkey;
    uint16_t lid;
    uint8_t gid_index;
    uint8_t link_layer;
    uint64_t remote_addr;
    uint8_t gid[16];
};

struct net_bootstrap_entry {
    uint32_t magic;
    uint32_t rank;
    uint32_t ip_be;
    uint16_t p2p_port;
    uint16_t has_rdma;
};

struct kiln_coll_net {
    uint32_t world_size;
    uint32_t rank;
    uint32_t timeout_ms;
    uint64_t staging_bytes;
    kiln_gpu *gpu;

    /* Full-mesh TCP sockets to every peer (peer_fd[rank] == -1) */
    int peer_fd[KILN_COLL_NET_MAX_RANKS];

    /* Optional ConnectX-7 / libibverbs RDMA state */
    int using_rdma;
    uint32_t rate_gbps;
    char hca_name[64];
    uint8_t port_num;
    uint8_t link_layer;
    uint8_t gid_index;
    uint16_t lid;
    uint8_t local_gid[16];

    struct ibv_api ibv;
    struct kiln_ibv_context *ib_ctx;
    struct kiln_ibv_pd *pd;
    struct kiln_ibv_cq *cq;
    struct kiln_ibv_qp *qps[KILN_COLL_NET_MAX_RANKS];
    struct rdma_peer_info remote_info[KILN_COLL_NET_MAX_RANKS];

    /* Per-rank staging buffers (send + recv) registered as RDMA MRs when RDMA active */
    uint8_t *send_stg;
    uint8_t *recv_stg;
    struct kiln_ibv_mr *send_mr;
    struct kiln_ibv_mr *recv_mr;
};

static int rdma_init_local(kiln_coll_net *net, const char *req_hca) {
    struct kiln_coll_net_hca hcas[16];
    uint32_t n = 0;
    if (kiln_coll_net_probe(hcas, 16, &n) != 0 || n == 0u) return -ENOENT;

    int chosen = -1;
    for (uint32_t i = 0; i < n; ++i) {
        if (req_hca && req_hca[0]) {
            if (strcmp(hcas[i].name, req_hca) == 0) { chosen = (int)i; break; }
        } else if (strncmp(hcas[i].name, "mlx5_", 5) == 0) {
            chosen = (int)i;
            break;
        }
    }
    if (chosen < 0 && (!req_hca || !req_hca[0])) chosen = 0;
    if (chosen < 0) return -ENOENT;

    if (ibv_load_api(&net->ibv) != 0) return -ENOENT;

    int ndev = 0;
    struct kiln_ibv_device **list = net->ibv.get_device_list(&ndev);
    if (!list || ndev <= 0) return -ENOENT;

    struct kiln_ibv_device *dev = NULL;
    for (int i = 0; i < ndev; ++i) {
        const char *dn = net->ibv.get_device_name(list[i]);
        if (dn && strcmp(dn, hcas[chosen].name) == 0) { dev = list[i]; break; }
    }
    if (!dev) { net->ibv.free_device_list(list); return -ENOENT; }

    net->ib_ctx = net->ibv.open_device(dev);
    net->ibv.free_device_list(list);
    if (!net->ib_ctx) return -EIO;

    struct kiln_ibv_port_attr pattr;
    memset(&pattr, 0, sizeof(pattr));
    if (net->ibv.query_port(net->ib_ctx, hcas[chosen].port_num, &pattr) != 0)
        return -EIO;
    uint16_t lid = 0;
    memcpy(&lid, pattr.raw + 34, sizeof(lid));

    uint8_t gid[16];
    memset(gid, 0, sizeof(gid));
    if (net->ibv.query_gid(net->ib_ctx, hcas[chosen].port_num,
                           (int)hcas[chosen].gid_index, gid) != 0) {
        return -EIO;
    }

    net->pd = net->ibv.alloc_pd(net->ib_ctx);
    if (!net->pd) return -ENOMEM;
    net->cq = net->ibv.create_cq(net->ib_ctx, 256, NULL, NULL, 0);
    if (!net->cq) return -ENOMEM;

    int access = KILN_IBV_ACCESS_LOCAL_WRITE | KILN_IBV_ACCESS_REMOTE_WRITE |
                 KILN_IBV_ACCESS_REMOTE_READ;
    net->send_mr = net->ibv.reg_mr(net->pd, net->send_stg, (size_t)net->staging_bytes, access);
    net->recv_mr = net->ibv.reg_mr(net->pd, net->recv_stg, (size_t)net->staging_bytes, access);
    if (!net->send_mr || !net->recv_mr) return -ENOMEM;

    snprintf(net->hca_name, sizeof(net->hca_name), "%s", hcas[chosen].name);
    net->port_num = hcas[chosen].port_num;
    net->link_layer = hcas[chosen].link_layer;
    net->gid_index = hcas[chosen].gid_index;
    net->rate_gbps = hcas[chosen].rate_gbps;
    net->lid = lid;
    memcpy(net->local_gid, gid, 16);
    return 0;
}

static int rdma_connect_peer(kiln_coll_net *net, uint32_t peer, uint64_t deadline_ms) {
    struct kiln_ibv_qp_init_attr init;
    memset(&init, 0, sizeof(init));
    init.send_cq = net->cq;
    init.recv_cq = net->cq;
    init.cap.max_send_wr = 64;
    init.cap.max_recv_wr = 64;
    init.cap.max_send_sge = 1;
    init.cap.max_recv_sge = 1;
    init.qp_type = KILN_IBV_QPT_RC;

    struct kiln_ibv_qp *qp = net->ibv.create_qp(net->pd, &init);
    if (!qp) return -EIO;
    net->qps[peer] = qp;

    struct kiln_ibv_qp_attr attr;
    memset(&attr, 0, sizeof(attr));
    attr.qp_state = KILN_IBV_QPS_INIT;
    attr.pkey_index = 0;
    attr.port_num = net->port_num;
    attr.qp_access_flags = KILN_IBV_ACCESS_LOCAL_WRITE |
                           KILN_IBV_ACCESS_REMOTE_WRITE |
                           KILN_IBV_ACCESS_REMOTE_READ;
    if (net->ibv.modify_qp(qp, &attr,
            KILN_IBV_QP_STATE | KILN_IBV_QP_PKEY_INDEX |
            KILN_IBV_QP_PORT | KILN_IBV_QP_ACCESS_FLAGS) != 0) {
        return -EIO;
    }

    struct rdma_peer_info local;
    memset(&local, 0, sizeof(local));
    local.qp_num = qp->qp_num;
    local.psn = (net->rank * 131u + peer * 17u) & 0x00ffffffu;
    local.rkey = net->recv_mr->rkey;
    local.lid = net->lid;
    local.gid_index = net->gid_index;
    local.link_layer = net->link_layer;
    local.remote_addr = (uint64_t)(uintptr_t)net->recv_stg;
    memcpy(local.gid, net->local_gid, 16);

    struct rdma_peer_info rem;
    memset(&rem, 0, sizeof(rem));
    int fd = net->peer_fd[peer];
    int r;
    if (net->rank < peer) {
        r = sock_send_all(fd, &local, sizeof(local), deadline_ms);
        if (r == 0) r = sock_recv_all(fd, &rem, sizeof(rem), deadline_ms);
    } else {
        r = sock_recv_all(fd, &rem, sizeof(rem), deadline_ms);
        if (r == 0) r = sock_send_all(fd, &local, sizeof(local), deadline_ms);
    }
    if (r != 0) return r;
    net->remote_info[peer] = rem;

    memset(&attr, 0, sizeof(attr));
    attr.qp_state = KILN_IBV_QPS_RTR;
    attr.path_mtu = KILN_IBV_MTU_4096;
    attr.dest_qp_num = rem.qp_num;
    attr.rq_psn = rem.psn;
    attr.max_dest_rd_atomic = 1;
    attr.min_rnr_timer = 12;
    attr.ah_attr.dlid = rem.lid;
    attr.ah_attr.port_num = net->port_num;
    if (net->link_layer == KILN_IBV_LINK_LAYER_ETH) {
        attr.ah_attr.is_global = 1;
        memcpy(attr.ah_attr.grh.dgid, rem.gid, 16);
        attr.ah_attr.grh.sgid_index = net->gid_index;
        attr.ah_attr.grh.hop_limit = 64;
    }
    int rtr_mask = KILN_IBV_QP_STATE | KILN_IBV_QP_AV | KILN_IBV_QP_PATH_MTU |
                   KILN_IBV_QP_DEST_QPN | KILN_IBV_QP_RQ_PSN |
                   KILN_IBV_QP_MAX_DEST_RD_ATOMIC | KILN_IBV_QP_MIN_RNR_TIMER;
    if (net->ibv.modify_qp(qp, &attr, rtr_mask) != 0) {
        attr.path_mtu = KILN_IBV_MTU_1024;
        if (net->ibv.modify_qp(qp, &attr, rtr_mask) != 0) return -EIO;
    }

    memset(&attr, 0, sizeof(attr));
    attr.qp_state = KILN_IBV_QPS_RTS;
    attr.timeout = 14;
    attr.retry_cnt = 7;
    attr.rnr_retry = 7;
    attr.sq_psn = local.psn;
    attr.max_rd_atomic = 1;
    if (net->ibv.modify_qp(qp, &attr,
            KILN_IBV_QP_STATE | KILN_IBV_QP_TIMEOUT | KILN_IBV_QP_RETRY_CNT |
            KILN_IBV_QP_RNR_RETRY | KILN_IBV_QP_SQ_PSN |
            KILN_IBV_QP_MAX_QP_RD_ATOMIC) != 0) {
        return -EIO;
    }
    return 0;
}

static void rdma_teardown(kiln_coll_net *net) {
    if (!net->ibv.dl) return;
    for (uint32_t i = 0; i < KILN_COLL_NET_MAX_RANKS; ++i) {
        if (net->qps[i]) { net->ibv.destroy_qp(net->qps[i]); net->qps[i] = NULL; }
    }
    if (net->send_mr) { net->ibv.dereg_mr(net->send_mr); net->send_mr = NULL; }
    if (net->recv_mr) { net->ibv.dereg_mr(net->recv_mr); net->recv_mr = NULL; }
    if (net->cq) { net->ibv.destroy_cq(net->cq); net->cq = NULL; }
    if (net->pd) { net->ibv.dealloc_pd(net->pd); net->pd = NULL; }
    if (net->ib_ctx) { net->ibv.close_device(net->ib_ctx); net->ib_ctx = NULL; }
    ibv_unload_api(&net->ibv);
    net->using_rdma = 0;
}

/* Simultaneous pairwise exchange between rank and peer over RDMA RC QP
 * (RDMA_WRITE_WITH_IMM) or full-duplex TCP sockets. */
static int net_exchange(kiln_coll_net *net, uint32_t peer,
                        const void *send_buf, size_t send_len,
                        void *recv_buf, size_t recv_len) {
    if (peer == net->rank) {
        if (send_len != recv_len) return -EINVAL;
        if (send_len > 0 && send_buf != recv_buf) memmove(recv_buf, send_buf, send_len);
        return 0;
    }

    uint64_t deadline = net_now_ms() + net->timeout_ms;

    if (net->using_rdma && net->qps[peer]) {
        /* Chunk over RDMA staging MRs with RDMA_WRITE_WITH_IMM synchronization. */
        size_t s_off = 0, r_off = 0;
        size_t chunk = (size_t)net->staging_bytes;
        while (s_off < send_len || r_off < recv_len) {
            size_t sn = (send_len - s_off < chunk) ? (send_len - s_off) : chunk;
            size_t rn = (recv_len - r_off < chunk) ? (recv_len - r_off) : chunk;

            /* Post a zero-byte recv WR to catch peer's RDMA_WRITE_WITH_IMM completion. */
            struct kiln_ibv_recv_wr rwr, *bad_rwr = NULL;
            memset(&rwr, 0, sizeof(rwr));
            rwr.wr_id = 0x2000ULL | (uint64_t)peer;
            if (kiln_ibv_post_recv(net->qps[peer], &rwr, &bad_rwr) != 0) return -EIO;

            /* Handshake token over control TCP to ensure peer posted recv before RDMA write. */
            uint8_t ready = 1;
            int tr;
            if (net->rank < peer) {
                tr = sock_send_all(net->peer_fd[peer], &ready, 1, deadline);
                if (tr == 0) tr = sock_recv_all(net->peer_fd[peer], &ready, 1, deadline);
            } else {
                tr = sock_recv_all(net->peer_fd[peer], &ready, 1, deadline);
                if (tr == 0) tr = sock_send_all(net->peer_fd[peer], &ready, 1, deadline);
            }
            if (tr != 0) return tr;

            if (sn > 0) memcpy(net->send_stg, (const uint8_t *)send_buf + s_off, sn);

            struct kiln_ibv_sge sge;
            sge.addr = (uint64_t)(uintptr_t)net->send_stg;
            sge.length = (uint32_t)sn;
            sge.lkey = net->send_mr->lkey;

            struct kiln_ibv_send_wr swr, *bad_swr = NULL;
            memset(&swr, 0, sizeof(swr));
            swr.wr_id = 0x1000ULL | (uint64_t)peer;
            swr.sg_list = sn ? &sge : NULL;
            swr.num_sge = sn ? 1 : 0;
            swr.opcode = KILN_IBV_WR_RDMA_WRITE_WITH_IMM;
            swr.send_flags = KILN_IBV_SEND_SIGNALED;
            swr.imm_data = htonl((uint32_t)sn);
            swr.wr.rdma.remote_addr = net->remote_info[peer].remote_addr;
            swr.wr.rdma.rkey = net->remote_info[peer].rkey;

            if (kiln_ibv_post_send(net->qps[peer], &swr, &bad_swr) != 0) return -EIO;

            int got_send = 0, got_recv = 0;
            size_t peer_rn = 0;
            while (!got_send || !got_recv) {
                struct kiln_ibv_wc wc[4];
                int nc = kiln_ibv_poll_cq(net->cq, 4, wc);
                if (nc < 0) return -EIO;
                for (int i = 0; i < nc; ++i) {
                    if (wc[i].status != KILN_IBV_WC_SUCCESS) return -EIO;
                    if (wc[i].wr_id == (0x1000ULL | (uint64_t)peer)) {
                        got_send = 1;
                    } else if (wc[i].wr_id == (0x2000ULL | (uint64_t)peer)) {
                        peer_rn = (size_t)ntohl(wc[i].imm_data);
                        got_recv = 1;
                    }
                }
                if (net_now_ms() >= deadline) return -ETIMEDOUT;
            }
            if (peer_rn > rn || peer_rn > chunk) return -EMSGSIZE;
            if (peer_rn > 0) memcpy((uint8_t *)recv_buf + r_off, net->recv_stg, peer_rn);
            s_off += sn;
            r_off += peer_rn;
        }
        return 0;
    }

    /* TCP fallback: lower rank sends first, higher rank receives first (deadlock-free). */
    int fd = net->peer_fd[peer];
    int r = 0;
    if (net->rank < peer) {
        if (send_len > 0) r = sock_send_all(fd, send_buf, send_len, deadline);
        if (r == 0 && recv_len > 0) r = sock_recv_all(fd, recv_buf, recv_len, deadline);
    } else {
        if (recv_len > 0) r = sock_recv_all(fd, recv_buf, recv_len, deadline);
        if (r == 0 && send_len > 0) r = sock_send_all(fd, send_buf, send_len, deadline);
    }
    return r;
}

int kiln_coll_net_init(const struct kiln_coll_net_config *cfg,
                       kiln_coll_net **out) {
    if (!cfg || !out || cfg->world_size == 0u ||
        cfg->world_size > KILN_COLL_NET_MAX_RANKS ||
        cfg->rank >= cfg->world_size) {
        return -EINVAL;
    }
    if (cfg->world_size > 1u && (!cfg->master_addr || !cfg->master_addr[0] || !cfg->master_port))
        return -EINVAL;

    *out = NULL;
    kiln_coll_net *net = calloc(1, sizeof(*net));
    if (!net) return -ENOMEM;

    net->world_size = cfg->world_size;
    net->rank = cfg->rank;
    net->timeout_ms = cfg->timeout_ms ? cfg->timeout_ms : COLL_NET_DEFAULT_TIMEOUT;
    net->staging_bytes = cfg->staging_bytes ? cfg->staging_bytes : COLL_NET_DEFAULT_STAGING;
    net->staging_bytes = (net->staging_bytes + 4095ULL) & ~4095ULL;
    net->gpu = cfg->gpu;
    for (uint32_t i = 0; i < KILN_COLL_NET_MAX_RANKS; ++i) net->peer_fd[i] = -1;

    if (posix_memalign((void **)&net->send_stg, 4096, (size_t)net->staging_bytes) != 0 ||
        posix_memalign((void **)&net->recv_stg, 4096, (size_t)net->staging_bytes) != 0) {
        kiln_coll_net_destroy(net);
        return -ENOMEM;
    }

    if (net->world_size == 1u) {
        *out = net;
        return 0;
    }

    int want_rdma = !cfg->force_tcp;
    const char *env_tcp = getenv("KILN_COLL_NET_TCP");
    if (env_tcp && env_tcp[0] == '1') want_rdma = 0;

    int local_rdma_ok = 0;
    if (want_rdma && rdma_init_local(net, cfg->hca_name) == 0) {
        local_rdma_ok = 1;
    }

    uint64_t deadline = net_now_ms() + net->timeout_ms;

    /* Each rank opens an ephemeral P2P listener for direct peer mesh connections. */
    int p2p_listen = -1;
    uint16_t p2p_port = 0;
    int r = tcp_listen_ephemeral(INADDR_ANY, 0, &p2p_listen, &p2p_port);
    if (r != 0) { kiln_coll_net_destroy(net); return r; }

    struct net_bootstrap_entry table[KILN_COLL_NET_MAX_RANKS];
    memset(table, 0, sizeof(table));

    if (net->rank == 0u) {
        int boot_fd = -1;
        r = tcp_listen_ephemeral(INADDR_ANY, cfg->master_port, &boot_fd, NULL);
        if (r != 0) { close(p2p_listen); kiln_coll_net_destroy(net); return r; }

        table[0].magic = COLL_NET_MAGIC;
        table[0].rank = 0u;
        struct in_addr m_in;
        if (inet_pton(AF_INET, cfg->master_addr, &m_in) == 1) {
            table[0].ip_be = m_in.s_addr;
        } else {
            struct addrinfo hints;
            struct addrinfo *res = NULL;
            memset(&hints, 0, sizeof(hints));
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_STREAM;
            int gai_rc = getaddrinfo(cfg->master_addr, NULL, &hints, &res);
            if (gai_rc != 0 || !res || !res->ai_addr ||
                res->ai_addrlen < sizeof(struct sockaddr_in)) {
                if (res) freeaddrinfo(res);
                close(boot_fd);
                close(p2p_listen);
                kiln_coll_net_destroy(net);
                return -EHOSTUNREACH;
            }
            struct sockaddr_in sin_m;
            memcpy(&sin_m, res->ai_addr, sizeof(sin_m));
            table[0].ip_be = sin_m.sin_addr.s_addr;
            freeaddrinfo(res);
        }
        table[0].p2p_port = p2p_port;
        table[0].has_rdma = (uint16_t)local_rdma_ok;

        int client_fds[KILN_COLL_NET_MAX_RANKS];
        for (uint32_t i = 0; i < KILN_COLL_NET_MAX_RANKS; ++i) client_fds[i] = -1;

        uint32_t joined = 1u;
        while (joined < net->world_size) {
            r = sock_wait(boot_fd, POLLIN, deadline);
            if (r != 0) break;
            struct sockaddr_in peer_sa;
            socklen_t slen = sizeof(peer_sa);
            int cfd = accept(boot_fd, (struct sockaddr *)&peer_sa, &slen);
            if (cfd < 0) { if (errno == EINTR) continue; r = -errno; break; }
            sock_tune(cfd);

            struct net_bootstrap_entry e;
            r = sock_recv_all(cfd, &e, sizeof(e), deadline);
            if (r != 0 || e.magic != COLL_NET_MAGIC || e.rank == 0u ||
                e.rank >= net->world_size || client_fds[e.rank] >= 0) {
                close(cfd);
                r = r ? r : -EPROTO;
                break;
            }
            e.ip_be = peer_sa.sin_addr.s_addr;
            table[e.rank] = e;
            client_fds[e.rank] = cfd;
            ++joined;
        }
        close(boot_fd);

        if (r == 0) {
            for (uint32_t rk = 1u; rk < net->world_size; ++rk) {
                r = sock_send_all(client_fds[rk], table,
                                  sizeof(table[0]) * net->world_size, deadline);
                if (r != 0) break;
            }
        }
        for (uint32_t rk = 1u; rk < net->world_size; ++rk) {
            if (client_fds[rk] >= 0) close(client_fds[rk]);
        }
        if (r != 0) { close(p2p_listen); kiln_coll_net_destroy(net); return r; }
    } else {
        int cfd = -1;
        r = tcp_connect_addr(cfg->master_addr, cfg->master_port, deadline, &cfd);
        if (r != 0) { close(p2p_listen); kiln_coll_net_destroy(net); return r; }

        struct net_bootstrap_entry self;
        memset(&self, 0, sizeof(self));
        self.magic = COLL_NET_MAGIC;
        self.rank = net->rank;
        self.p2p_port = p2p_port;
        self.has_rdma = (uint16_t)local_rdma_ok;

        r = sock_send_all(cfd, &self, sizeof(self), deadline);
        if (r == 0) {
            r = sock_recv_all(cfd, table, sizeof(table[0]) * net->world_size, deadline);
        }
        close(cfd);
        if (r != 0) { close(p2p_listen); kiln_coll_net_destroy(net); return r; }
    }

    /* Establish full-mesh P2P TCP connections: higher rank connects to lower rank. */
    for (uint32_t peer = 0; peer < net->rank; ++peer) {
        char ip_s[INET_ADDRSTRLEN];
        struct in_addr ia;
        ia.s_addr = table[peer].ip_be;
        if (!inet_ntop(AF_INET, &ia, ip_s, sizeof(ip_s))) {
            close(p2p_listen); kiln_coll_net_destroy(net); return -EINVAL;
        }
        int fd = -1;
        r = tcp_connect_addr(ip_s, table[peer].p2p_port, deadline, &fd);
        if (r != 0) { close(p2p_listen); kiln_coll_net_destroy(net); return r; }
        uint32_t my_rk = net->rank;
        r = sock_send_all(fd, &my_rk, sizeof(my_rk), deadline);
        if (r != 0) { close(fd); close(p2p_listen); kiln_coll_net_destroy(net); return r; }
        net->peer_fd[peer] = fd;
    }

    uint32_t expect_accept = net->world_size - 1u - net->rank;
    for (uint32_t k = 0; k < expect_accept; ++k) {
        r = sock_wait(p2p_listen, POLLIN, deadline);
        if (r != 0) { close(p2p_listen); kiln_coll_net_destroy(net); return r; }
        int fd = accept(p2p_listen, NULL, NULL);
        if (fd < 0) { close(p2p_listen); kiln_coll_net_destroy(net); return -errno; }
        sock_tune(fd);
        uint32_t peer_rk = 0;
        r = sock_recv_all(fd, &peer_rk, sizeof(peer_rk), deadline);
        if (r != 0 || peer_rk <= net->rank || peer_rk >= net->world_size ||
            net->peer_fd[peer_rk] >= 0) {
            close(fd); close(p2p_listen); kiln_coll_net_destroy(net);
            return r ? r : -EPROTO;
        }
        net->peer_fd[peer_rk] = fd;
    }
    close(p2p_listen);

    /* Upgrade to ConnectX-7 RDMA RC QPs iff every rank has an active RDMA HCA. */
    int all_rdma = 1;
    for (uint32_t i = 0; i < net->world_size; ++i) {
        if (!table[i].has_rdma) { all_rdma = 0; break; }
    }
    if (all_rdma && local_rdma_ok) {
        int ok = 1;
        for (uint32_t peer = 0; peer < net->world_size; ++peer) {
            if (peer == net->rank) continue;
            if (rdma_connect_peer(net, peer, deadline) != 0) { ok = 0; break; }
        }
        if (ok) {
            net->using_rdma = 1;
        } else {
            rdma_teardown(net);
        }
    } else if (local_rdma_ok) {
        rdma_teardown(net);
    }

    r = kiln_coll_net_barrier(net);
    if (r != 0) { kiln_coll_net_destroy(net); return r; }

    *out = net;
    return 0;
}

void kiln_coll_net_destroy(kiln_coll_net *net) {
    if (!net) return;
    rdma_teardown(net);
    for (uint32_t i = 0; i < KILN_COLL_NET_MAX_RANKS; ++i) {
        if (net->peer_fd[i] >= 0) close(net->peer_fd[i]);
    }
    free(net->send_stg);
    free(net->recv_stg);
    free(net);
}

int kiln_coll_net_info(const kiln_coll_net *net, struct kiln_coll_net_info *out) {
    if (!net || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->world_size = net->world_size;
    out->rank = net->rank;
    out->using_rdma = (uint32_t)net->using_rdma;
    out->rate_gbps = net->using_rdma ? net->rate_gbps : 0u;
    out->staging_bytes = net->staging_bytes;
    snprintf(out->transport, sizeof(out->transport), "%s",
             net->using_rdma ? "rdma-rc" : "tcp");
    if (net->using_rdma) {
        snprintf(out->hca_name, sizeof(out->hca_name), "%s", net->hca_name);
    }
    return 0;
}

int kiln_coll_net_has_dmabuf_rdma(const kiln_coll_net *net) {
    if (!net) return 0;
    return (net->using_rdma && net->ib_ctx != NULL && net->pd != NULL &&
            net->ibv.reg_dmabuf_mr != NULL) ? 1 : 0;
}

int kiln_coll_net_barrier(kiln_coll_net *net) {
    if (!net) return -EINVAL;
    if (net->world_size <= 1u) return 0;
    uint64_t deadline = net_now_ms() + net->timeout_ms;
    uint32_t tok = 0xB4A1E201u;
    if (net->rank == 0u) {
        for (uint32_t rk = 1u; rk < net->world_size; ++rk) {
            uint32_t got = 0;
            int r = sock_recv_all(net->peer_fd[rk], &got, sizeof(got), deadline);
            if (r != 0) return r;
        }
        for (uint32_t rk = 1u; rk < net->world_size; ++rk) {
            int r = sock_send_all(net->peer_fd[rk], &tok, sizeof(tok), deadline);
            if (r != 0) return r;
        }
    } else {
        int r = sock_send_all(net->peer_fd[0], &tok, sizeof(tok), deadline);
        if (r != 0) return r;
        uint32_t got = 0;
        r = sock_recv_all(net->peer_fd[0], &got, sizeof(got), deadline);
        if (r != 0) return r;
    }
    return 0;
}

/* ---- Deterministic Multi-Node Collectives ------------------------------- */

static uint16_t net_f32_to_bf16_rn(float f) {
    union { float f; uint32_t u; } c;
    c.f = f;
    if ((c.u & 0x7fffffffu) > 0x7f800000u) return (uint16_t)((c.u >> 16) | 64u);
    c.u += 0x7fffu + ((c.u >> 16) & 1u);
    return (uint16_t)(c.u >> 16);
}

static float net_bf16_to_f32(uint16_t h) {
    union { float f; uint32_t u; } c;
    c.u = (uint32_t)h << 16;
    return c.f;
}

int kiln_coll_net_allgather(kiln_coll_net *net,
                            const void *sendbuf, void *recvbuf,
                            uint64_t send_bytes) {
    if (!net || (!sendbuf && send_bytes > 0) || (!recvbuf && send_bytes > 0))
        return -EINVAL;
    if (send_bytes == 0) return 0;

    uint8_t *dst = (uint8_t *)recvbuf;
    if (dst + (size_t)net->rank * (size_t)send_bytes != (const uint8_t *)sendbuf) {
        memcpy(dst + (size_t)net->rank * (size_t)send_bytes, sendbuf, (size_t)send_bytes);
    }
    if (net->world_size == 1u) return 0;

    for (uint32_t step = 1u; step < net->world_size; ++step) {
        uint32_t peer = (net->rank ^ step);
        if (peer < net->world_size && peer != net->rank) {
            /* Use general pairwise schedule when world_size is not a power of 2. */
            break;
        }
    }
    /* Pairwise exchange for arbitrary world_size: for each round, pair (r, peer).
     * Simple, deadlock-free schedule: iterate all peers in canonical order using
     * net_exchange (which orders lower-rank-send / higher-rank-recv). */
    for (uint32_t peer = 0; peer < net->world_size; ++peer) {
        if (peer == net->rank) continue;
        int r = net_exchange(net, peer,
                             sendbuf, (size_t)send_bytes,
                             dst + (size_t)peer * (size_t)send_bytes, (size_t)send_bytes);
        if (r != 0) return r;
    }
    return 0;
}

int kiln_coll_net_reduce_scatter_f32(kiln_coll_net *net,
                                     const void *sendbuf, void *recvbuf,
                                     uint64_t recv_count, enum kiln_coll_op op) {
    if (!net || (!sendbuf && recv_count > 0) || (!recvbuf && recv_count > 0))
        return -EINVAL;
    if (recv_count == 0) return 0;
    const uint32_t W = net->world_size;
    if (recv_count > UINT64_MAX / ((uint64_t)W * sizeof(float))) return -EOVERFLOW;

    const float *src = (const float *)sendbuf;
    float *dst = (float *)recvbuf;
    if (W == 1u) {
        if (dst != src) memcpy(dst, src, (size_t)recv_count * sizeof(float));
        return 0;
    }

    size_t shard_bytes = (size_t)recv_count * sizeof(float);
    float *gathered = malloc(shard_bytes * (size_t)W);
    if (!gathered) return -ENOMEM;

    /* Copy own contribution for rank's own shard */
    memcpy(gathered + (size_t)net->rank * (size_t)recv_count,
           src + (size_t)net->rank * (size_t)recv_count, shard_bytes);

    /* Exchange shard[peer] -> peer, receive peer's shard[rank] -> gathered[peer]. */
    for (uint32_t peer = 0; peer < W; ++peer) {
        if (peer == net->rank) continue;
        int r = net_exchange(net, peer,
                             src + (size_t)peer * (size_t)recv_count, shard_bytes,
                             gathered + (size_t)peer * (size_t)recv_count, shard_bytes);
        if (r != 0) { free(gathered); return r; }
    }

    /* Deterministic rank order: 0 + 1 + ... + (W - 1). */
    float scale = (op == KILN_COLL_MEAN) ? (1.0f / (float)W) : 1.0f;
    for (uint64_t i = 0; i < recv_count; ++i) {
        float acc = 0.0f;
        for (uint32_t rk = 0; rk < W; ++rk) acc += gathered[(size_t)rk * (size_t)recv_count + (size_t)i];
        dst[i] = acc * scale;
    }
    free(gathered);
    return 0;
}

int kiln_coll_net_allreduce_f32(kiln_coll_net *net, void *buf,
                                uint64_t count, enum kiln_coll_op op) {
    if (!net || (!buf && count > 0)) return -EINVAL;
    if (count == 0 || net->world_size == 1u) return 0;

    const uint32_t W = net->world_size;
    float *data = (float *)buf;

    /* Partition into W equal shards (+ tail if not divisible by W) for
     * ReduceScatter + AllGather bandwidth optimality with exact rank-order sum. */
    uint64_t shard = count / W;
    uint64_t main_cnt = shard * W;
    if (shard > 0) {
        float *local_shard = malloc((size_t)shard * sizeof(float));
        if (!local_shard) return -ENOMEM;
        int r = kiln_coll_net_reduce_scatter_f32(net, data, local_shard, shard, op);
        if (r == 0) {
            r = kiln_coll_net_allgather(net, local_shard, data, shard * sizeof(float));
        }
        free(local_shard);
        if (r != 0) return r;
    }

    uint64_t tail = count - main_cnt;
    if (tail > 0) {
        size_t tb = (size_t)tail * sizeof(float);
        float *gathered = malloc(tb * (size_t)W);
        if (!gathered) return -ENOMEM;
        int r = kiln_coll_net_allgather(net, data + main_cnt, gathered, tb);
        if (r == 0) {
            float scale = (op == KILN_COLL_MEAN) ? (1.0f / (float)W) : 1.0f;
            for (uint64_t i = 0; i < tail; ++i) {
                float acc = 0.0f;
                for (uint32_t rk = 0; rk < W; ++rk) acc += gathered[(size_t)rk * (size_t)tail + (size_t)i];
                data[main_cnt + i] = acc * scale;
            }
        }
        free(gathered);
        if (r != 0) return r;
    }
    return 0;
}

int kiln_coll_net_allreduce_bf16(kiln_coll_net *net, void *buf,
                                 uint64_t count, enum kiln_coll_op op) {
    if (!net || (!buf && count > 0)) return -EINVAL;
    if (count == 0 || net->world_size == 1u) return 0;

    const uint32_t W = net->world_size;
    uint16_t *data = (uint16_t *)buf;
    float scale = (op == KILN_COLL_MEAN) ? (1.0f / (float)W) : 1.0f;

    /* Chunked ReduceScatter + AllGather over BF16 with deterministic F32 sum. */
    uint64_t shard = count / W;
    uint64_t main_cnt = shard * W;
    if (shard > 0) {
        size_t sb = (size_t)shard * sizeof(uint16_t);
        uint16_t *gathered = malloc(sb * (size_t)W);
        uint16_t *reduced = malloc(sb);
        if (!gathered || !reduced) { free(gathered); free(reduced); return -ENOMEM; }

        memcpy(gathered + (size_t)net->rank * (size_t)shard,
               data + (size_t)net->rank * (size_t)shard, sb);
        for (uint32_t peer = 0; peer < W; ++peer) {
            if (peer == net->rank) continue;
            int r = net_exchange(net, peer,
                                 data + (size_t)peer * (size_t)shard, sb,
                                 gathered + (size_t)peer * (size_t)shard, sb);
            if (r != 0) { free(gathered); free(reduced); return r; }
        }
        for (uint64_t i = 0; i < shard; ++i) {
            float acc = 0.0f;
            for (uint32_t rk = 0; rk < W; ++rk) {
                acc += net_bf16_to_f32(gathered[(size_t)rk * (size_t)shard + (size_t)i]);
            }
            reduced[i] = net_f32_to_bf16_rn(acc * scale);
        }
        free(gathered);
        int r = kiln_coll_net_allgather(net, reduced, data, sb);
        free(reduced);
        if (r != 0) return r;
    }

    uint64_t tail = count - main_cnt;
    if (tail > 0) {
        size_t tb = (size_t)tail * sizeof(uint16_t);
        uint16_t *gathered = malloc(tb * (size_t)W);
        if (!gathered) return -ENOMEM;
        int r = kiln_coll_net_allgather(net, data + main_cnt, gathered, tb);
        if (r == 0) {
            for (uint64_t i = 0; i < tail; ++i) {
                float acc = 0.0f;
                for (uint32_t rk = 0; rk < W; ++rk) {
                    acc += net_bf16_to_f32(gathered[(size_t)rk * (size_t)tail + (size_t)i]);
                }
                data[main_cnt + i] = net_f32_to_bf16_rn(acc * scale);
            }
        }
        free(gathered);
        if (r != 0) return r;
    }
    return 0;
}

int kiln_coll_net_ep_alltoall_v(kiln_coll_net *net,
                                const void *sendbuf, const uint64_t *send_bytes,
                                void *recvbuf, const uint64_t *recv_bytes) {
    if (!net || !send_bytes || !recv_bytes) return -EINVAL;
    const uint32_t W = net->world_size;

    uint64_t s_off[KILN_COLL_NET_MAX_RANKS];
    uint64_t r_off[KILN_COLL_NET_MAX_RANKS];
    uint64_t s_tot = 0, r_tot = 0;
    for (uint32_t i = 0; i < W; ++i) {
        s_off[i] = s_tot;
        s_tot += send_bytes[i];
        r_off[i] = r_tot;
        r_tot += recv_bytes[i];
    }
    if ((s_tot > 0 && !sendbuf) || (r_tot > 0 && !recvbuf)) return -EINVAL;

    const uint8_t *src = (const uint8_t *)sendbuf;
    uint8_t *dst = (uint8_t *)recvbuf;

    if (send_bytes[net->rank] != recv_bytes[net->rank]) return -EINVAL;
    if (send_bytes[net->rank] > 0) {
        memmove(dst + r_off[net->rank], src + s_off[net->rank],
                (size_t)send_bytes[net->rank]);
    }

    for (uint32_t peer = 0; peer < W; ++peer) {
        if (peer == net->rank) continue;
        int r = net_exchange(net, peer,
                             src ? (src + s_off[peer]) : NULL, (size_t)send_bytes[peer],
                             dst ? (dst + r_off[peer]) : NULL, (size_t)recv_bytes[peer]);
        if (r != 0) return r;
    }
    return 0;
}

/* ---- GPUDirect RDMA (dma-buf MR) & VRAM_DEVICE Staging Helpers ---------- */

struct rdma_gpu_mr_desc {
    uint32_t valid;
    uint32_t rkey;
    uint64_t iova;
};

static int net_ctrl_allgather_descs(kiln_coll_net *net,
                                    const struct rdma_gpu_mr_desc *local,
                                    struct rdma_gpu_mr_desc *table) {
    uint64_t deadline = net_now_ms() + net->timeout_ms;
    table[net->rank] = *local;
    for (uint32_t peer = 0; peer < net->world_size; ++peer) {
        if (peer == net->rank) continue;
        int fd = net->peer_fd[peer];
        int r;
        if (net->rank < peer) {
            r = sock_send_all(fd, local, sizeof(*local), deadline);
            if (r == 0) r = sock_recv_all(fd, &table[peer], sizeof(*local), deadline);
        } else {
            r = sock_recv_all(fd, &table[peer], sizeof(*local), deadline);
            if (r == 0) r = sock_send_all(fd, local, sizeof(*local), deadline);
        }
        if (r != 0) return r;
    }
    return 0;
}

static int net_gpu_read_to_host(kiln_coll_net *net, kiln_gpu_buffer *buf,
                                uint64_t byte_off, void *host_dst, size_t bytes) {
    if (bytes == 0u) return 0;
    void *ptr = NULL;
    int r = kiln_gpu_buffer_map(buf, &ptr);
    if (r == 0 && ptr != NULL) {
        memcpy(host_dst, (const uint8_t *)ptr + byte_off, bytes);
        return 0;
    }
    /* Fallback for unmappable VRAM_DEVICE buffers (e.g., discrete NVIDIA VRAM). */
    if (!net->gpu) return r ? r : -ENOTSUP;
    size_t chunk = (size_t)net->staging_bytes;
    if (chunk == 0u || chunk > bytes) chunk = bytes;
    chunk = (chunk + 4095u) & ~4095u;
    kiln_gpu_buffer *stg = NULL;
    r = kiln_gpu_buffer_alloc(net->gpu, (uint64_t)chunk, KILN_GPU_HEAP_GTT, &stg);
    if (r != 0) return r;
    void *stg_ptr = NULL;
    r = kiln_gpu_buffer_map(stg, &stg_ptr);
    if (r != 0 || !stg_ptr) {
        kiln_gpu_buffer_free(stg);
        return r ? r : -EIO;
    }
    for (size_t off = 0; off < bytes; off += chunk) {
        size_t n = (bytes - off < chunk) ? (bytes - off) : chunk;
        r = kiln_gpu_copy(net->gpu, stg, 0ULL, buf, byte_off + (uint64_t)off, (uint64_t)n);
        if (r != 0) break;
        r = kiln_gpu_wait_idle(net->gpu, net->timeout_ms);
        if (r != 0) break;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        memcpy((uint8_t *)host_dst + off, stg_ptr, n);
    }
    kiln_gpu_buffer_free(stg);
    return r;
}

static int net_gpu_write_from_host(kiln_coll_net *net, kiln_gpu_buffer *buf,
                                   uint64_t byte_off, const void *host_src, size_t bytes) {
    if (bytes == 0u) return 0;
    void *ptr = NULL;
    int r = kiln_gpu_buffer_map(buf, &ptr);
    if (r == 0 && ptr != NULL) {
        memcpy((uint8_t *)ptr + byte_off, host_src, bytes);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        return 0;
    }
    /* Fallback for unmappable VRAM_DEVICE buffers (e.g., discrete NVIDIA VRAM). */
    if (!net->gpu) return r ? r : -ENOTSUP;
    size_t chunk = (size_t)net->staging_bytes;
    if (chunk == 0u || chunk > bytes) chunk = bytes;
    chunk = (chunk + 4095u) & ~4095u;
    kiln_gpu_buffer *stg = NULL;
    r = kiln_gpu_buffer_alloc(net->gpu, (uint64_t)chunk, KILN_GPU_HEAP_GTT, &stg);
    if (r != 0) return r;
    void *stg_ptr = NULL;
    r = kiln_gpu_buffer_map(stg, &stg_ptr);
    if (r != 0 || !stg_ptr) {
        kiln_gpu_buffer_free(stg);
        return r ? r : -EIO;
    }
    for (size_t off = 0; off < bytes; off += chunk) {
        size_t n = (bytes - off < chunk) ? (bytes - off) : chunk;
        memcpy(stg_ptr, (const uint8_t *)host_src + off, n);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        r = kiln_gpu_copy(net->gpu, buf, byte_off + (uint64_t)off, stg, 0ULL, (uint64_t)n);
        if (r != 0) break;
        r = kiln_gpu_wait_idle(net->gpu, net->timeout_ms);
        if (r != 0) break;
    }
    kiln_gpu_buffer_free(stg);
    return r;
}

/* Direct GPU-VRAM send (via dmabuf MR) to peer's RDMA recv staging buffer. */
static int net_rdma_exchange_send_mr(kiln_coll_net *net, uint32_t peer,
                                     const struct kiln_ibv_mr *send_mr,
                                     uint64_t send_iova, size_t send_len,
                                     void *recv_buf, size_t recv_len) {
    uint64_t deadline = net_now_ms() + net->timeout_ms;
    size_t s_off = 0, r_off = 0;
    size_t chunk = (size_t)net->staging_bytes;
    while (s_off < send_len || r_off < recv_len) {
        size_t sn = (send_len - s_off < chunk) ? (send_len - s_off) : chunk;
        size_t rn = (recv_len - r_off < chunk) ? (recv_len - r_off) : chunk;

        struct kiln_ibv_recv_wr rwr, *bad_rwr = NULL;
        memset(&rwr, 0, sizeof(rwr));
        rwr.wr_id = 0x2000ULL | (uint64_t)peer;
        if (kiln_ibv_post_recv(net->qps[peer], &rwr, &bad_rwr) != 0) return -EIO;

        uint8_t ready = 1;
        int tr;
        if (net->rank < peer) {
            tr = sock_send_all(net->peer_fd[peer], &ready, 1, deadline);
            if (tr == 0) tr = sock_recv_all(net->peer_fd[peer], &ready, 1, deadline);
        } else {
            tr = sock_recv_all(net->peer_fd[peer], &ready, 1, deadline);
            if (tr == 0) tr = sock_send_all(net->peer_fd[peer], &ready, 1, deadline);
        }
        if (tr != 0) return tr;

        struct kiln_ibv_sge sge;
        sge.addr = send_iova + (uint64_t)s_off;
        sge.length = (uint32_t)sn;
        sge.lkey = send_mr->lkey;

        struct kiln_ibv_send_wr swr, *bad_swr = NULL;
        memset(&swr, 0, sizeof(swr));
        swr.wr_id = 0x1000ULL | (uint64_t)peer;
        swr.sg_list = sn ? &sge : NULL;
        swr.num_sge = sn ? 1 : 0;
        swr.opcode = KILN_IBV_WR_RDMA_WRITE_WITH_IMM;
        swr.send_flags = KILN_IBV_SEND_SIGNALED;
        swr.imm_data = htonl((uint32_t)sn);
        swr.wr.rdma.remote_addr = net->remote_info[peer].remote_addr;
        swr.wr.rdma.rkey = net->remote_info[peer].rkey;

        if (kiln_ibv_post_send(net->qps[peer], &swr, &bad_swr) != 0) return -EIO;

        int got_send = 0, got_recv = 0;
        size_t peer_rn = 0;
        while (!got_send || !got_recv) {
            struct kiln_ibv_wc wc[4];
            int nc = kiln_ibv_poll_cq(net->cq, 4, wc);
            if (nc < 0) return -EIO;
            for (int i = 0; i < nc; ++i) {
                if (wc[i].status != KILN_IBV_WC_SUCCESS) return -EIO;
                if (wc[i].wr_id == (0x1000ULL | (uint64_t)peer)) {
                    got_send = 1;
                } else if (wc[i].wr_id == (0x2000ULL | (uint64_t)peer)) {
                    peer_rn = (size_t)ntohl(wc[i].imm_data);
                    got_recv = 1;
                }
            }
            if (net_now_ms() >= deadline) return -ETIMEDOUT;
        }
        if (peer_rn > rn || peer_rn > chunk) return -EMSGSIZE;
        if (peer_rn > 0) memcpy((uint8_t *)recv_buf + r_off, net->recv_stg, peer_rn);
        s_off += sn;
        r_off += peer_rn;
    }
    return 0;
}

/* Direct GPU-VRAM to peer GPU-VRAM zero-copy RDMA exchange (AllGather phase). */
static int net_rdma_exchange_gpu_to_gpu(kiln_coll_net *net, uint32_t peer,
                                        const struct kiln_ibv_mr *local_mr,
                                        uint64_t local_iova,
                                        uint64_t remote_iova,
                                        uint32_t remote_rkey,
                                        size_t len) {
    uint64_t deadline = net_now_ms() + net->timeout_ms;
    size_t off = 0;
    size_t chunk = (size_t)net->staging_bytes;
    while (off < len) {
        size_t sn = (len - off < chunk) ? (len - off) : chunk;

        struct kiln_ibv_recv_wr rwr, *bad_rwr = NULL;
        memset(&rwr, 0, sizeof(rwr));
        rwr.wr_id = 0x2000ULL | (uint64_t)peer;
        if (kiln_ibv_post_recv(net->qps[peer], &rwr, &bad_rwr) != 0) return -EIO;

        uint8_t ready = 1;
        int tr;
        if (net->rank < peer) {
            tr = sock_send_all(net->peer_fd[peer], &ready, 1, deadline);
            if (tr == 0) tr = sock_recv_all(net->peer_fd[peer], &ready, 1, deadline);
        } else {
            tr = sock_recv_all(net->peer_fd[peer], &ready, 1, deadline);
            if (tr == 0) tr = sock_send_all(net->peer_fd[peer], &ready, 1, deadline);
        }
        if (tr != 0) return tr;

        struct kiln_ibv_sge sge;
        sge.addr = local_iova + (uint64_t)off;
        sge.length = (uint32_t)sn;
        sge.lkey = local_mr->lkey;

        struct kiln_ibv_send_wr swr, *bad_swr = NULL;
        memset(&swr, 0, sizeof(swr));
        swr.wr_id = 0x1000ULL | (uint64_t)peer;
        swr.sg_list = &sge;
        swr.num_sge = 1;
        swr.opcode = KILN_IBV_WR_RDMA_WRITE_WITH_IMM;
        swr.send_flags = KILN_IBV_SEND_SIGNALED;
        swr.imm_data = htonl((uint32_t)sn);
        swr.wr.rdma.remote_addr = remote_iova + (uint64_t)off;
        swr.wr.rdma.rkey = remote_rkey;

        if (kiln_ibv_post_send(net->qps[peer], &swr, &bad_swr) != 0) return -EIO;

        int got_send = 0, got_recv = 0;
        size_t peer_rn = 0;
        while (!got_send || !got_recv) {
            struct kiln_ibv_wc wc[4];
            int nc = kiln_ibv_poll_cq(net->cq, 4, wc);
            if (nc < 0) return -EIO;
            for (int i = 0; i < nc; ++i) {
                if (wc[i].status != KILN_IBV_WC_SUCCESS) return -EIO;
                if (wc[i].wr_id == (0x1000ULL | (uint64_t)peer)) {
                    got_send = 1;
                } else if (wc[i].wr_id == (0x2000ULL | (uint64_t)peer)) {
                    peer_rn = (size_t)ntohl(wc[i].imm_data);
                    got_recv = 1;
                }
            }
            if (net_now_ms() >= deadline) return -ETIMEDOUT;
        }
        if (peer_rn != sn) return -EMSGSIZE;
        off += sn;
    }
    return 0;
}

static int net_allreduce_gpudirect(kiln_coll_net *net, kiln_gpu_buffer *buf,
                                   const struct kiln_ibv_mr *gpu_mr,
                                   const struct rdma_gpu_mr_desc *peer_descs,
                                   uint64_t count, enum kiln_coll_op op,
                                   int is_bf16) {
    const uint32_t W = net->world_size;
    const size_t elem_sz = is_bf16 ? sizeof(uint16_t) : sizeof(float);
    const float scale = (op == KILN_COLL_MEAN) ? (1.0f / (float)W) : 1.0f;
    const uint64_t local_base_iova = peer_descs[net->rank].iova;

    uint64_t shard = count / W;
    uint64_t main_cnt = shard * W;
    if (shard > 0ULL) {
        size_t shard_bytes = (size_t)shard * elem_sz;
        void *gathered = malloc(shard_bytes * (size_t)W);
        void *reduced = malloc(shard_bytes);
        if (!gathered || !reduced) {
            free(gathered);
            free(reduced);
            return -ENOMEM;
        }

        int r = net_gpu_read_to_host(net, buf, (uint64_t)net->rank * shard_bytes,
                                     (uint8_t *)gathered + (size_t)net->rank * shard_bytes,
                                     shard_bytes);
        for (uint32_t peer = 0; r == 0 && peer < W; ++peer) {
            if (peer == net->rank) continue;
            r = net_rdma_exchange_send_mr(net, peer, gpu_mr,
                                          local_base_iova + (uint64_t)peer * shard_bytes,
                                          shard_bytes,
                                          (uint8_t *)gathered + (size_t)peer * shard_bytes,
                                          shard_bytes);
        }
        if (r == 0) {
            if (!is_bf16) {
                const float *gf = (const float *)gathered;
                float *rf = (float *)reduced;
                for (uint64_t i = 0; i < shard; ++i) {
                    float acc = 0.0f;
                    for (uint32_t rk = 0; rk < W; ++rk) {
                        acc += gf[(size_t)rk * (size_t)shard + (size_t)i];
                    }
                    rf[i] = acc * scale;
                }
            } else {
                const uint16_t *gb = (const uint16_t *)gathered;
                uint16_t *rb = (uint16_t *)reduced;
                for (uint64_t i = 0; i < shard; ++i) {
                    float acc = 0.0f;
                    for (uint32_t rk = 0; rk < W; ++rk) {
                        acc += net_bf16_to_f32(gb[(size_t)rk * (size_t)shard + (size_t)i]);
                    }
                    rb[i] = net_f32_to_bf16_rn(acc * scale);
                }
            }
            r = net_gpu_write_from_host(net, buf, (uint64_t)net->rank * shard_bytes,
                                        reduced, shard_bytes);
        }
        free(gathered);
        free(reduced);
        if (r != 0) return r;

        /* AllGather: zero-copy GPUDirect RDMA from local GPU VRAM to peer GPU VRAM. */
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        for (uint32_t peer = 0; peer < W; ++peer) {
            if (peer == net->rank) continue;
            r = net_rdma_exchange_gpu_to_gpu(
                net, peer, gpu_mr,
                local_base_iova + (uint64_t)net->rank * shard_bytes,
                peer_descs[peer].iova + (uint64_t)net->rank * shard_bytes,
                peer_descs[peer].rkey,
                shard_bytes);
            if (r != 0) return r;
        }
    }

    uint64_t tail = count - main_cnt;
    if (tail > 0ULL) {
        size_t tail_bytes = (size_t)tail * elem_sz;
        uint64_t tail_off = main_cnt * (uint64_t)elem_sz;
        void *gathered = malloc(tail_bytes * (size_t)W);
        void *reduced = malloc(tail_bytes);
        if (!gathered || !reduced) {
            free(gathered);
            free(reduced);
            return -ENOMEM;
        }
        int r = net_gpu_read_to_host(net, buf, tail_off,
                                     (uint8_t *)gathered + (size_t)net->rank * tail_bytes,
                                     tail_bytes);
        for (uint32_t peer = 0; r == 0 && peer < W; ++peer) {
            if (peer == net->rank) continue;
            r = net_rdma_exchange_send_mr(net, peer, gpu_mr,
                                          local_base_iova + tail_off, tail_bytes,
                                          (uint8_t *)gathered + (size_t)peer * tail_bytes,
                                          tail_bytes);
        }
        if (r == 0) {
            if (!is_bf16) {
                const float *gf = (const float *)gathered;
                float *rf = (float *)reduced;
                for (uint64_t i = 0; i < tail; ++i) {
                    float acc = 0.0f;
                    for (uint32_t rk = 0; rk < W; ++rk) {
                        acc += gf[(size_t)rk * (size_t)tail + (size_t)i];
                    }
                    rf[i] = acc * scale;
                }
            } else {
                const uint16_t *gb = (const uint16_t *)gathered;
                uint16_t *rb = (uint16_t *)reduced;
                for (uint64_t i = 0; i < tail; ++i) {
                    float acc = 0.0f;
                    for (uint32_t rk = 0; rk < W; ++rk) {
                        acc += net_bf16_to_f32(gb[(size_t)rk * (size_t)tail + (size_t)i]);
                    }
                    rb[i] = net_f32_to_bf16_rn(acc * scale);
                }
            }
            r = net_gpu_write_from_host(net, buf, tail_off, reduced, tail_bytes);
        }
        free(gathered);
        free(reduced);
        if (r != 0) return r;
    }
    return 0;
}

static int net_allreduce_gpu_common(kiln_coll_net *net, kiln_gpu_buffer *buf,
                                    uint64_t count, enum kiln_coll_op op,
                                    int is_bf16) {
    if (!net || !buf) return -EINVAL;
    if (count == 0ULL || net->world_size == 1u) return 0;
    size_t elem_sz = is_bf16 ? sizeof(uint16_t) : sizeof(float);
    if (count > UINT64_MAX / (uint64_t)elem_sz) return -EOVERFLOW;
    uint64_t nbytes = count * (uint64_t)elem_sz;
    if (kiln_gpu_buffer_size(buf) < nbytes) return -EINVAL;

    if (net->gpu) {
        int r = kiln_gpu_flush(net->gpu);
        if (r == 0) r = kiln_gpu_wait_idle(net->gpu, net->timeout_ms);
        if (r != 0) return r;
    }

    /* GPUDirect RDMA fast path: export genuine dma-buf fd and register via
     * ibv_reg_dmabuf_mr() when RDMA + dmabuf support are active on all ranks. */
    if (kiln_coll_net_has_dmabuf_rdma(net)) {
        struct kiln_ibv_mr *gpu_mr = NULL;
        uint64_t req_iova = kiln_gpu_buffer_address(buf);
        int dmabuf_fd = -1;
        if (kiln_gpu_buffer_export_dmabuf(buf, &dmabuf_fd) == 0 && dmabuf_fd >= 0) {
            int access = KILN_IBV_ACCESS_LOCAL_WRITE |
                         KILN_IBV_ACCESS_REMOTE_WRITE |
                         KILN_IBV_ACCESS_REMOTE_READ;
            gpu_mr = net->ibv.reg_dmabuf_mr(net->pd, 0ULL, (size_t)nbytes, req_iova,
                                            dmabuf_fd, access);
            close(dmabuf_fd);
            dmabuf_fd = -1;
        }

        struct rdma_gpu_mr_desc my_desc;
        memset(&my_desc, 0, sizeof(my_desc));
        if (gpu_mr) {
            my_desc.valid = 1u;
            my_desc.rkey = gpu_mr->rkey;
            my_desc.iova = gpu_mr->addr ? (uint64_t)(uintptr_t)gpu_mr->addr : req_iova;
        }
        struct rdma_gpu_mr_desc peer_descs[KILN_COLL_NET_MAX_RANKS];
        memset(peer_descs, 0, sizeof(peer_descs));
        int ex_rc = net_ctrl_allgather_descs(net, &my_desc, peer_descs);
        int all_gpu_mr = (ex_rc == 0 && gpu_mr != NULL);
        if (all_gpu_mr) {
            for (uint32_t rk = 0; rk < net->world_size; ++rk) {
                if (!peer_descs[rk].valid) { all_gpu_mr = 0; break; }
            }
        }
        if (all_gpu_mr) {
            int grc = net_allreduce_gpudirect(net, buf, gpu_mr, peer_descs,
                                              count, op, is_bf16);
            net->ibv.dereg_mr(gpu_mr);
            return grc;
        }
        if (gpu_mr) {
            net->ibv.dereg_mr(gpu_mr);
        }
        if (ex_rc != 0) return ex_rc;
    }

    /* Host-mapped staging fallback (direct map on unified memory/GTT/BAR1, or
     * kiln_gpu_copy via GTT staging for unmappable VRAM_DEVICE buffers). */
    void *ptr = NULL;
    int r = kiln_gpu_buffer_map(buf, &ptr);
    if (r == 0 && ptr != NULL) {
        return is_bf16 ? kiln_coll_net_allreduce_bf16(net, ptr, count, op)
                       : kiln_coll_net_allreduce_f32(net, ptr, count, op);
    }
    if (!net->gpu) return r ? r : -ENOTSUP;

    void *host_tmp = malloc((size_t)nbytes);
    if (!host_tmp) return -ENOMEM;
    r = net_gpu_read_to_host(net, buf, 0ULL, host_tmp, (size_t)nbytes);
    if (r == 0) {
        r = is_bf16 ? kiln_coll_net_allreduce_bf16(net, host_tmp, count, op)
                    : kiln_coll_net_allreduce_f32(net, host_tmp, count, op);
    }
    if (r == 0) {
        r = net_gpu_write_from_host(net, buf, 0ULL, host_tmp, (size_t)nbytes);
    }
    free(host_tmp);
    return r;
}

int kiln_coll_net_allreduce_f32_gpu(kiln_coll_net *net, kiln_gpu_buffer *buf,
                                    uint64_t count, enum kiln_coll_op op) {
    return net_allreduce_gpu_common(net, buf, count, op, 0);
}

int kiln_coll_net_allreduce_bf16_gpu(kiln_coll_net *net, kiln_gpu_buffer *buf,
                                     uint64_t count, enum kiln_coll_op op) {
    return net_allreduce_gpu_common(net, buf, count, op, 1);
}
