/* SPDX-License-Identifier: MIT */
/* Cross-process multi-GPU XGMI P2P collective engine (one rank per process or
 * thread). Exchanges KFD VRAM dma-buf fds and a lock-free shared-memory
 * barrier over an abstract AF_UNIX socket (SCM_RIGHTS), then runs direct XGMI
 * peer-load CDNA3 reduction/copy kernels with zero host-RAM bounce. Falls back
 * cleanly to shared-memory staging when P2P/GPU is unavailable. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <kiln/coll.h>

#include <kiln/asm.h>
#include <kiln/codeobj.h>
#include <kiln/ir.h>
#include <kiln/uapi/kfd_ioctl.h>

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
#define COLL_IPC_DEFAULT_STAGING  (128ULL << 20)
#define COLL_IPC_MAX_STAGING      (256ULL << 20)
#define COLL_IPC_FALLBACK_MAX     (4ULL << 20)
#define COLL_IPC_SHM_HEADER_BYTES 65536ULL

struct coll_ipc_reduce_ka {
    uint64_t src_vas[KILN_COLL_MAX_RANKS];   /* 0x00..0x3F */
    uint64_t dst_va;                         /* 0x40..0x47 */
    uint32_t count;                          /* 0x48..0x4B */
    uint32_t world_size;                     /* 0x4C..0x4F */
    float    scale;                          /* 0x50..0x53 */
    uint32_t n_bcast;                        /* 0x54..0x57: 0=dst_va(+dst2_va), 7=fused 7-peer XGMI push! */
    uint64_t dst2_va;                        /* 0x58..0x5F */
    uint64_t bcast_vas[KILN_COLL_MAX_RANKS]; /* 0x60..0x9F (up to 8 peer push targets) */
    uint64_t pad1[2];                        /* 0xA0..0xAF (176 bytes) */
};

struct coll_ipc_copy_u8_ka {
    uint64_t src_va;
    uint64_t dst_va;
    uint32_t bytes;
    uint32_t pad[3];
};

/* Simultaneous multi-peer 128-bit XGMI gather/scatter kernel:
 * grid = { n_peers, ceil(max_vec4 / 1024), 1 }, wg = { 256, 1, 1 }.
 * wgid_x = peer index (0..n_peers-1) -> ALL 7 peers execute CONCURRENTLY across
 * different CUs from cycle 0, saturating all 7 XGMI links at once!
 * Each thread transfers 4x dwordx4 (64 bytes) with non-temporal nt loads/stores. */
struct coll_ipc_gather_ka {
    uint64_t src_vas[KILN_COLL_MAX_RANKS]; /* 0x00..0x3F */
    uint64_t dst_vas[KILN_COLL_MAX_RANKS]; /* 0x40..0x7F */
    uint32_t vec4_cnt[KILN_COLL_MAX_RANKS];/* 0x80..0x9F */
    uint32_t n_peers;                      /* 0xA0 */
    uint32_t pad[3];                       /* 0xA4..0xAF */
};

_Static_assert(sizeof(struct coll_ipc_reduce_ka) == 176u, "coll_ipc_reduce_ka size");
_Static_assert(offsetof(struct coll_ipc_reduce_ka, dst_va) == 64u, "dst_va offset");
_Static_assert(offsetof(struct coll_ipc_reduce_ka, count) == 72u, "count offset");
_Static_assert(offsetof(struct coll_ipc_reduce_ka, world_size) == 76u, "world_size offset");
_Static_assert(offsetof(struct coll_ipc_reduce_ka, scale) == 80u, "scale offset");
_Static_assert(offsetof(struct coll_ipc_reduce_ka, n_bcast) == 84u, "n_bcast offset");
_Static_assert(offsetof(struct coll_ipc_reduce_ka, dst2_va) == 88u, "dst2_va offset");
_Static_assert(offsetof(struct coll_ipc_reduce_ka, bcast_vas) == 96u, "bcast_vas offset");
_Static_assert(sizeof(struct coll_ipc_copy_u8_ka) == 32u, "coll_ipc_copy_u8_ka size");
_Static_assert(offsetof(struct coll_ipc_copy_u8_ka, bytes) == 16u, "bytes offset");
_Static_assert(sizeof(struct coll_ipc_gather_ka) == 176u, "coll_ipc_gather_ka size");
_Static_assert(offsetof(struct coll_ipc_gather_ka, dst_vas) == 64u, "dst_vas offset");
_Static_assert(offsetof(struct coll_ipc_gather_ka, vec4_cnt) == 128u, "vec4_cnt offset");
_Static_assert(offsetof(struct coll_ipc_gather_ka, n_peers) == 160u, "n_peers offset");

static const char k_ipc_gather_multi_vec4_src[] =
    ".target gfx942\n"
    ".kernel coll_ipc_gather_multi_vec4\n"
    "  .wave64\n"
    "  .workgroup_id x y\n"
    "  .vgprs 24\n"
    "  .sgprs 28\n"
    "  .kernarg_size 176\n"
    "  .max_workgroup_size 256\n"
    "  ; s2 = peer_idx (0..n_peers-1), s3 = chunk_idx (each chunk = 1024 vec4s = 16 KiB)\n"
    "  s_lshl_b32 s4, s2, 3\n"
    "  s_load_dwordx2 s[8:9], s[0:1], s4\n"       /* src_va */
    "  s_add_u32 s5, s4, 64\n"
    "  s_load_dwordx2 s[10:11], s[0:1], s5\n"     /* dst_va */
    "  s_lshl_b32 s6, s2, 2\n"
    "  s_add_u32 s6, s6, 128\n"
    "  s_load_dword s12, s[0:1], s6\n"            /* vec4_cnt */
    "  s_waitcnt lgkmcnt(0)\n"
    "  ; Base vec4 index = s3 * 1024 + v0 (4x strided by 256)\n"
    "  s_lshl_b32 s13, s3, 10\n"
    "  v_add_u32_e32 v1, s13, v0\n"
    "  ; Fast path if (s3*1024 + 1024) <= vec4_cnt -> all 4 loads unmasked!\n"
    "  s_add_u32 s14, s13, 1024\n"
    "  s_cmp_le_u32 s14, s12\n"
    "  s_cbranch_scc0 .Ltail\n"
    "  v_lshlrev_b32_e32 v2, 4, v1\n"
    "  v_add_u32_e32 v3,  4096,  v2\n"
    "  v_add_u32_e32 v20, 8192,  v2\n"
    "  v_add_u32_e32 v21, 12288, v2\n"
    "  global_load_dwordx4 v[4:7],   v2,  s[8:9] nt\n"
    "  global_load_dwordx4 v[8:11],  v3,  s[8:9] nt\n"
    "  global_load_dwordx4 v[12:15], v20, s[8:9] nt\n"
    "  global_load_dwordx4 v[16:19], v21, s[8:9] nt\n"
    "  s_waitcnt vmcnt(0)\n"
    "  global_store_dwordx4 v2,  v[4:7],   s[10:11] nt\n"
    "  global_store_dwordx4 v3,  v[8:11],  s[10:11] nt\n"
    "  global_store_dwordx4 v20, v[12:15], s[10:11] nt\n"
    "  global_store_dwordx4 v21, v[16:19], s[10:11] nt\n"
    "  s_waitcnt vmcnt(0)\n"
    "  s_endpgm\n"
    ".Ltail:\n"
    "  s_mov_b32 s15, 0\n"
    ".Ltlp:\n"
    "  v_cmp_gt_u32_e32 vcc, s12, v1\n"
    "  s_and_saveexec_b64 s[16:17], vcc\n"
    "  s_cbranch_execz .Ltnxt\n"
    "  v_lshlrev_b32_e32 v2, 4, v1\n"
    "  global_load_dwordx4 v[4:7], v2, s[8:9] nt\n"
    "  s_waitcnt vmcnt(0)\n"
    "  global_store_dwordx4 v2, v[4:7], s[10:11] nt\n"
    "  s_waitcnt vmcnt(0)\n"
    ".Ltnxt:\n"
    "  s_mov_b64 exec, s[16:17]\n"
    "  v_add_u32_e32 v1, 256, v1\n"
    "  s_add_u32 s15, s15, 1\n"
    "  s_cmp_lt_u32 s15, 4\n"
    "  s_cbranch_scc1 .Ltlp\n"
    "  s_endpgm\n"
    ".end_kernel\n";

static const char k_ipc_reduce_f32_src[] =
    ".target gfx942\n"
    ".kernel coll_ipc_reduce_f32\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 12\n"
    "  .sgprs 40\n"
    "  .kernarg_size 176\n"
    "  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x40\n"
    "  s_load_dword s8, s[0:1], 0x50\n"
    "  s_load_dwordx2 s[16:17], s[0:1], 0x58\n"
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
    "  global_load_dword v4, v2, s[14:15] nt\n"
    "  s_waitcnt vmcnt(0)\n"
    "  v_add_f32_e32 v3, v3, v4\n"
    "  s_add_u32 s12, s12, 1\n"
    "  s_branch .Lrank_loop\n"
    ".Lrank_done:\n"
    "  v_mul_f32_e32 v3, s8, v3\n"
    "  global_store_dword v2, v3, s[4:5] nt\n"
    "  s_or_b32 s18, s16, s17\n"
    "  s_cmp_eq_u32 s18, 0\n"
    "  s_cbranch_scc1 .Lwait\n"
    "  global_store_dword v2, v3, s[16:17] nt\n"
    ".Lwait:\n"
    "  s_waitcnt vmcnt(0)\n"
    ".Ldone:\n"
    "  s_endpgm\n"
    ".end_kernel\n";

/* Full-mesh parallel multi-peer 128-bit F32 reduction (4 floats/lane) with
 * simultaneous 8/4/2-peer XGMI loads and optional dual output / 7-peer push. */
static const char *const k_ipc_reduce_f32_vec4_parts[] = {
    ".target gfx942\n"
    ".kernel coll_ipc_reduce_f32_vec4\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 40\n"
    "  .sgprs 52\n"
    "  .kernarg_size 176\n"
    "  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x40\n"
    "  s_load_dwordx2 s[8:9], s[0:1], 0x50\n"   /* s8=scale, s9=n_bcast (saved to s39!) */
    "  s_load_dwordx2 s[36:37], s[0:1], 0x58\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_mov_b32 s39, s9\n"
    "  s_lshl_b32 s9, s2, 8\n"
    "  v_add_u32_e32 v1, s9, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s6, v1\n"
    "  s_and_saveexec_b64 s[10:11], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_lshlrev_b32_e32 v2, 4, v1\n"
    "  s_cmp_eq_u32 s7, 1\n"
    "  s_cbranch_scc1 .Lw1\n"
    "  s_cmp_eq_u32 s7, 8\n"
    "  s_cbranch_scc1 .Lw8\n"
    "  s_cmp_eq_u32 s7, 4\n"
    "  s_cbranch_scc1 .Lw4\n"
    "  s_cmp_eq_u32 s7, 2\n"
    "  s_cbranch_scc1 .Lw2\n"
    "  v_mov_b32_e32 v4, 0\n"
    "  v_mov_b32_e32 v5, 0\n"
    "  v_mov_b32_e32 v6, 0\n"
    "  v_mov_b32_e32 v7, 0\n"
    "  s_mov_b32 s12, 0\n"
    ".Lrank_loop:\n"
    "  s_cmp_lt_u32 s12, s7\n"
    "  s_cbranch_scc0 .Lscale\n"
    "  s_lshl_b32 s13, s12, 3\n"
    "  s_load_dwordx2 s[14:15], s[0:1], s13\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_load_dwordx4 v[8:11], v2, s[14:15] nt\n"
    "  s_waitcnt vmcnt(0)\n"
    "  v_add_f32_e32 v4, v4, v8\n"
    "  v_add_f32_e32 v5, v5, v9\n"
    "  v_add_f32_e32 v6, v6, v10\n"
    "  v_add_f32_e32 v7, v7, v11\n"
    "  s_add_u32 s12, s12, 1\n"
    "  s_branch .Lrank_loop\n"
    ".Lw1:\n"
    "  s_load_dwordx2 s[16:17], s[0:1], 0x0\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_load_dwordx4 v[4:7], v2, s[16:17] nt\n"
    "  s_waitcnt vmcnt(0)\n"
    "  s_branch .Lstore\n"
    ".Lw2:\n"
    "  s_load_dwordx4 s[16:19], s[0:1], 0x0\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_load_dwordx4 v[4:7],  v2, s[16:17] nt\n"
    "  global_load_dwordx4 v[8:11], v2, s[18:19] nt\n"
    "  s_waitcnt vmcnt(0)\n"
    "  v_add_f32_e32 v4, v4, v8\n"
    "  v_add_f32_e32 v5, v5, v9\n"
    "  v_add_f32_e32 v6, v6, v10\n"
    "  v_add_f32_e32 v7, v7, v11\n"
    "  s_branch .Lscale\n"
    ".Lw4:\n"
    "  s_load_dwordx4 s[16:19], s[0:1], 0x0\n"
    "  s_load_dwordx4 s[20:23], s[0:1], 0x10\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_load_dwordx4 v[4:7],   v2, s[16:17] nt\n"
    "  global_load_dwordx4 v[8:11],  v2, s[18:19] nt\n"
    "  global_load_dwordx4 v[12:15], v2, s[20:21] nt\n"
    "  global_load_dwordx4 v[16:19], v2, s[22:23] nt\n"
    "  s_waitcnt vmcnt(0)\n"
    "  v_add_f32_e32 v4, v4, v8\n   v_add_f32_e32 v5, v5, v9\n"
    "  v_add_f32_e32 v6, v6, v10\n  v_add_f32_e32 v7, v7, v11\n"
    "  v_add_f32_e32 v4, v4, v12\n  v_add_f32_e32 v5, v5, v13\n"
    "  v_add_f32_e32 v6, v6, v14\n  v_add_f32_e32 v7, v7, v15\n"
    "  v_add_f32_e32 v4, v4, v16\n  v_add_f32_e32 v5, v5, v17\n"
    "  v_add_f32_e32 v6, v6, v18\n  v_add_f32_e32 v7, v7, v19\n"
    "  s_branch .Lscale\n",
    ".Lw8:\n"
    "  s_load_dwordx4 s[16:19], s[0:1], 0x0\n"
    "  s_load_dwordx4 s[20:23], s[0:1], 0x10\n"
    "  s_load_dwordx4 s[24:27], s[0:1], 0x20\n"
    "  s_load_dwordx4 s[28:31], s[0:1], 0x30\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_load_dwordx4 v[4:7],   v2, s[16:17] nt\n"
    "  global_load_dwordx4 v[8:11],  v2, s[18:19] nt\n"
    "  global_load_dwordx4 v[12:15], v2, s[20:21] nt\n"
    "  global_load_dwordx4 v[16:19], v2, s[22:23] nt\n"
    "  global_load_dwordx4 v[20:23], v2, s[24:25] nt\n"
    "  global_load_dwordx4 v[24:27], v2, s[26:27] nt\n"
    "  global_load_dwordx4 v[28:31], v2, s[28:29] nt\n"
    "  global_load_dwordx4 v[32:35], v2, s[30:31] nt\n"
    "  s_waitcnt vmcnt(0)\n"
    "  v_add_f32_e32 v4, v4, v8\n   v_add_f32_e32 v5, v5, v9\n"
    "  v_add_f32_e32 v6, v6, v10\n  v_add_f32_e32 v7, v7, v11\n"
    "  v_add_f32_e32 v4, v4, v12\n  v_add_f32_e32 v5, v5, v13\n"
    "  v_add_f32_e32 v6, v6, v14\n  v_add_f32_e32 v7, v7, v15\n"
    "  v_add_f32_e32 v4, v4, v16\n  v_add_f32_e32 v5, v5, v17\n"
    "  v_add_f32_e32 v6, v6, v18\n  v_add_f32_e32 v7, v7, v19\n"
    "  v_add_f32_e32 v4, v4, v20\n  v_add_f32_e32 v5, v5, v21\n"
    "  v_add_f32_e32 v6, v6, v22\n  v_add_f32_e32 v7, v7, v23\n"
    "  v_add_f32_e32 v4, v4, v24\n  v_add_f32_e32 v5, v5, v25\n"
    "  v_add_f32_e32 v6, v6, v26\n  v_add_f32_e32 v7, v7, v27\n"
    "  v_add_f32_e32 v4, v4, v28\n  v_add_f32_e32 v5, v5, v29\n"
    "  v_add_f32_e32 v6, v6, v30\n  v_add_f32_e32 v7, v7, v31\n"
    "  v_add_f32_e32 v4, v4, v32\n  v_add_f32_e32 v5, v5, v33\n"
    "  v_add_f32_e32 v6, v6, v34\n  v_add_f32_e32 v7, v7, v35\n"
    ".Lscale:\n"
    "  v_mul_f32_e32 v4, s8, v4\n"
    "  v_mul_f32_e32 v5, s8, v5\n"
    "  v_mul_f32_e32 v6, s8, v6\n"
    "  v_mul_f32_e32 v7, s8, v7\n"
    ".Lstore:\n"
    "  global_store_dwordx4 v2, v[4:7], s[4:5] nt\n"
    "  s_cmp_eq_u32 s39, 7\n"
    "  s_cbranch_scc1 .Lbcast7\n"
    "  s_cmp_gt_u32 s39, 0\n"
    "  s_cbranch_scc1 .Lbcast_lp\n"
    "  s_or_b32 s38, s36, s37\n"
    "  s_cmp_eq_u32 s38, 0\n"
    "  s_cbranch_scc1 .Lwait\n"
    "  global_store_dwordx4 v2, v[4:7], s[36:37] nt\n"
    "  s_branch .Lwait\n"
    ".Lbcast7:\n"
    "  s_load_dwordx4 s[16:19], s[0:1], 0x60\n"
    "  s_load_dwordx4 s[20:23], s[0:1], 0x70\n"
    "  s_load_dwordx4 s[24:27], s[0:1], 0x80\n"
    "  s_load_dwordx2 s[28:29], s[0:1], 0x90\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_store_dwordx4 v2, v[4:7], s[16:17] nt\n"
    "  global_store_dwordx4 v2, v[4:7], s[18:19] nt\n"
    "  global_store_dwordx4 v2, v[4:7], s[20:21] nt\n"
    "  global_store_dwordx4 v2, v[4:7], s[22:23] nt\n"
    "  global_store_dwordx4 v2, v[4:7], s[24:25] nt\n"
    "  global_store_dwordx4 v2, v[4:7], s[26:27] nt\n"
    "  global_store_dwordx4 v2, v[4:7], s[28:29] nt\n"
    "  s_branch .Lwait\n"
    ".Lbcast_lp:\n"
    "  s_mov_b32 s12, 0\n"
    ".Lbcast_it:\n"
    "  s_cmp_lt_u32 s12, s39\n"
    "  s_cbranch_scc0 .Lwait\n"
    "  s_lshl_b32 s13, s12, 3\n"
    "  s_add_u32 s13, s13, 96\n"
    "  s_load_dwordx2 s[14:15], s[0:1], s13\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_store_dwordx4 v2, v[4:7], s[14:15] nt\n"
    "  s_add_u32 s12, s12, 1\n"
    "  s_branch .Lbcast_it\n"
    ".Lwait:\n"
    "  s_waitcnt vmcnt(0)\n"
    ".Ldone:\n"
    "  s_endpgm\n"
    ".end_kernel\n",
    NULL
};

/* Full-mesh parallel multi-peer 128-bit BF16 reduction (8 BF16s / lane) with
 * simultaneous 8/4/2-peer XGMI loads, F32 accumulation, RNE pack, optional fused 7-peer push. */
static const char *const k_ipc_reduce_bf16_vec8_parts[] = {
    ".target gfx942\n"
    ".kernel coll_ipc_reduce_bf16_vec8\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 48\n"
    "  .sgprs 52\n"
    "  .kernarg_size 176\n"
    "  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x40\n"
    "  s_load_dwordx2 s[8:9], s[0:1], 0x50\n"
    "  s_load_dwordx2 s[36:37], s[0:1], 0x58\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_mov_b32 s39, s9\n"
    "  s_lshl_b32 s9, s2, 8\n"
    "  v_add_u32_e32 v1, s9, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s6, v1\n"
    "  s_and_saveexec_b64 s[10:11], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_lshlrev_b32_e32 v2, 4, v1\n"
    "  s_mov_b32 s40, 0xffff0000\n"
    "  s_mov_b32 s41, 0x7fff\n"
    "  s_mov_b32 s42, 0x07060302\n"
    "  v_mov_b32_e32 v4, 0\n   v_mov_b32_e32 v5, 0\n"
    "  v_mov_b32_e32 v6, 0\n   v_mov_b32_e32 v7, 0\n"
    "  v_mov_b32_e32 v8, 0\n   v_mov_b32_e32 v9, 0\n"
    "  v_mov_b32_e32 v10, 0\n  v_mov_b32_e32 v11, 0\n"
    "  s_cmp_eq_u32 s7, 8\n"
    "  s_cbranch_scc1 .Lw8\n"
    "  s_mov_b32 s12, 0\n"
    ".Lrank_loop:\n"
    "  s_cmp_lt_u32 s12, s7\n"
    "  s_cbranch_scc0 .Lpack\n"
    "  s_lshl_b32 s13, s12, 3\n"
    "  s_load_dwordx2 s[14:15], s[0:1], s13\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_load_dwordx4 v[12:15], v2, s[14:15] nt\n"
    "  s_waitcnt vmcnt(0)\n"
    "  v_lshlrev_b32_e32 v44, 16, v12\n  v_and_b32_e32 v45, s40, v12\n"
    "  v_add_f32_e32 v4, v4, v44\n       v_add_f32_e32 v5, v5, v45\n"
    "  v_lshlrev_b32_e32 v44, 16, v13\n  v_and_b32_e32 v45, s40, v13\n"
    "  v_add_f32_e32 v6, v6, v44\n       v_add_f32_e32 v7, v7, v45\n"
    "  v_lshlrev_b32_e32 v44, 16, v14\n  v_and_b32_e32 v45, s40, v14\n"
    "  v_add_f32_e32 v8, v8, v44\n       v_add_f32_e32 v9, v9, v45\n"
    "  v_lshlrev_b32_e32 v44, 16, v15\n  v_and_b32_e32 v45, s40, v15\n"
    "  v_add_f32_e32 v10, v10, v44\n     v_add_f32_e32 v11, v11, v45\n"
    "  s_add_u32 s12, s12, 1\n"
    "  s_branch .Lrank_loop\n"
    ".Lw8:\n"
    "  s_load_dwordx4 s[16:19], s[0:1], 0x0\n"
    "  s_load_dwordx4 s[20:23], s[0:1], 0x10\n"
    "  s_load_dwordx4 s[24:27], s[0:1], 0x20\n"
    "  s_load_dwordx4 s[28:31], s[0:1], 0x30\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_load_dwordx4 v[12:15], v2, s[16:17] nt\n"
    "  global_load_dwordx4 v[16:19], v2, s[18:19] nt\n"
    "  global_load_dwordx4 v[20:23], v2, s[20:21] nt\n"
    "  global_load_dwordx4 v[24:27], v2, s[22:23] nt\n"
    "  global_load_dwordx4 v[28:31], v2, s[24:25] nt\n"
    "  global_load_dwordx4 v[32:35], v2, s[26:27] nt\n"
    "  global_load_dwordx4 v[36:39], v2, s[28:29] nt\n"
    "  global_load_dwordx4 v[40:43], v2, s[30:31] nt\n"
    "  s_waitcnt vmcnt(0)\n",
    /* Unpack + accumulate ranks 0..7 in deterministic rank order */
#define BF16_ACC_RANK(r0, r1, r2, r3) \
    "  v_lshlrev_b32_e32 v44, 16, v" #r0 "\n  v_and_b32_e32 v45, s40, v" #r0 "\n" \
    "  v_add_f32_e32 v4, v4, v44\n            v_add_f32_e32 v5, v5, v45\n" \
    "  v_lshlrev_b32_e32 v44, 16, v" #r1 "\n  v_and_b32_e32 v45, s40, v" #r1 "\n" \
    "  v_add_f32_e32 v6, v6, v44\n            v_add_f32_e32 v7, v7, v45\n" \
    "  v_lshlrev_b32_e32 v44, 16, v" #r2 "\n  v_and_b32_e32 v45, s40, v" #r2 "\n" \
    "  v_add_f32_e32 v8, v8, v44\n            v_add_f32_e32 v9, v9, v45\n" \
    "  v_lshlrev_b32_e32 v44, 16, v" #r3 "\n  v_and_b32_e32 v45, s40, v" #r3 "\n" \
    "  v_add_f32_e32 v10, v10, v44\n          v_add_f32_e32 v11, v11, v45\n"
    BF16_ACC_RANK(12, 13, 14, 15)
    BF16_ACC_RANK(16, 17, 18, 19)
    BF16_ACC_RANK(20, 21, 22, 23)
    BF16_ACC_RANK(24, 25, 26, 27),
    BF16_ACC_RANK(28, 29, 30, 31)
    BF16_ACC_RANK(32, 33, 34, 35)
    BF16_ACC_RANK(36, 37, 38, 39)
    BF16_ACC_RANK(40, 41, 42, 43),
#undef BF16_ACC_RANK
    ".Lpack:\n"
    "  v_mul_f32_e32 v4, s8, v4\n   v_mul_f32_e32 v5, s8, v5\n"
    "  v_mul_f32_e32 v6, s8, v6\n   v_mul_f32_e32 v7, s8, v7\n"
    "  v_mul_f32_e32 v8, s8, v8\n   v_mul_f32_e32 v9, s8, v9\n"
    "  v_mul_f32_e32 v10, s8, v10\n v_mul_f32_e32 v11, s8, v11\n"
#define BF16_PACK_PAIR(dst, lo, hi) \
    "  v_lshrrev_b32_e32 v44, 16, v" #lo "\n  v_and_b32_e32 v44, 1, v44\n" \
    "  v_add_u32_e32 v44, s41, v44\n          v_add_u32_e32 v44, v" #lo ", v44\n" \
    "  v_lshrrev_b32_e32 v45, 16, v" #hi "\n  v_and_b32_e32 v45, 1, v45\n" \
    "  v_add_u32_e32 v45, s41, v45\n          v_add_u32_e32 v45, v" #hi ", v45\n" \
    "  v_perm_b32 v" #dst ", v45, v44, s42\n"
    BF16_PACK_PAIR(12, 4, 5)
    BF16_PACK_PAIR(13, 6, 7)
    BF16_PACK_PAIR(14, 8, 9)
    BF16_PACK_PAIR(15, 10, 11)
#undef BF16_PACK_PAIR
    "  global_store_dwordx4 v2, v[12:15], s[4:5] nt\n"
    "  s_cmp_eq_u32 s39, 7\n"
    "  s_cbranch_scc1 .Lbcast7\n"
    "  s_cmp_gt_u32 s39, 0\n"
    "  s_cbranch_scc1 .Lbcast_lp\n"
    "  s_or_b32 s38, s36, s37\n"
    "  s_cmp_eq_u32 s38, 0\n"
    "  s_cbranch_scc1 .Lwait\n"
    "  global_store_dwordx4 v2, v[12:15], s[36:37] nt\n"
    "  s_branch .Lwait\n"
    ".Lbcast7:\n"
    "  s_load_dwordx4 s[16:19], s[0:1], 0x60\n"
    "  s_load_dwordx4 s[20:23], s[0:1], 0x70\n"
    "  s_load_dwordx4 s[24:27], s[0:1], 0x80\n"
    "  s_load_dwordx2 s[28:29], s[0:1], 0x90\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_store_dwordx4 v2, v[12:15], s[16:17] nt\n"
    "  global_store_dwordx4 v2, v[12:15], s[18:19] nt\n"
    "  global_store_dwordx4 v2, v[12:15], s[20:21] nt\n"
    "  global_store_dwordx4 v2, v[12:15], s[22:23] nt\n"
    "  global_store_dwordx4 v2, v[12:15], s[24:25] nt\n"
    "  global_store_dwordx4 v2, v[12:15], s[26:27] nt\n"
    "  global_store_dwordx4 v2, v[12:15], s[28:29] nt\n"
    "  s_branch .Lwait\n"
    ".Lbcast_lp:\n"
    "  s_mov_b32 s12, 0\n"
    ".Lbcast_it:\n"
    "  s_cmp_lt_u32 s12, s39\n"
    "  s_cbranch_scc0 .Lwait\n"
    "  s_lshl_b32 s13, s12, 3\n"
    "  s_add_u32 s13, s13, 96\n"
    "  s_load_dwordx2 s[14:15], s[0:1], s13\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  global_store_dwordx4 v2, v[12:15], s[14:15] nt\n"
    "  s_add_u32 s12, s12, 1\n"
    "  s_branch .Lbcast_it\n"
    ".Lwait:\n"
    "  s_waitcnt vmcnt(0)\n"
    ".Ldone:\n"
    "  s_endpgm\n"
    ".end_kernel\n",
    NULL
};

static char *ipc_join_parts(const char *const *parts) {
    size_t len = 0;
    for (size_t i = 0; parts[i]; ++i) len += strlen(parts[i]);
    char *buf = malloc(len + 1u);
    if (!buf) return NULL;
    char *p = buf;
    for (size_t i = 0; parts[i]; ++i) {
        size_t n = strlen(parts[i]);
        memcpy(p, parts[i], n);
        p += n;
    }
    *p = '\0';
    return buf;
}

static const char k_ipc_reduce_bf16_src[] =
    ".target gfx942\n"
    ".kernel coll_ipc_reduce_bf16\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 12\n"
    "  .sgprs 40\n"
    "  .kernarg_size 176\n"
    "  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x40\n"
    "  s_load_dword s8, s[0:1], 0x50\n"
    "  s_load_dwordx2 s[16:17], s[0:1], 0x58\n"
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
    "  global_load_ushort v4, v2, s[14:15] nt\n"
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
    "  global_store_short v2, v3, s[4:5] nt\n"
    "  s_or_b32 s18, s16, s17\n"
    "  s_cmp_eq_u32 s18, 0\n"
    "  s_cbranch_scc1 .Lwait\n"
    "  global_store_short v2, v3, s[16:17] nt\n"
    ".Lwait:\n"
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

/* ---- NVIDIA PTX 8.8 cross-process P2P IPC kernels (all 6 coll_ipc ABIs) - */
/* Uses ld.global.cv (bypass L1/L2) + st.global.wt (write-through) so peer GPUs
 * across PCIe/NVLink P2P never observe stale L2 cache lines across IPC barriers.
 * Split into <= 4095 B string literals for strict ISO C11 -Wpedantic -Werror. */

static const char *const k_nv_ipc_reduce_f32_parts[] = {
    ".visible .entry coll_ipc_reduce_f32(.param .align 8 .b8 ka[176])\n"
    ".maxntid 256, 1, 1\n"
    "{\n"
    "    .reg .pred %p<5>;\n"
    "    .reg .u32 %r<8>;\n"
    "    .reg .u64 %rd<10>;\n"
    "    .reg .f32 %f<4>;\n"
    "    ld.param.u64 %rd0, [ka+64];\n"
    "    ld.param.u32 %r0,  [ka+72];\n"
    "    ld.param.u32 %r1,  [ka+76];\n"
    "    ld.param.f32 %f0,  [ka+80];\n"
    "    ld.param.u32 %r4,  [ka+84];\n"
    "    ld.param.u64 %rd1, [ka+88];\n"
    "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 8;\n"
    "    mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
    "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
    "    mul.wide.u32 %rd2, %r2, 4;\n"
    "    mov.b32 %r6, %f0;\n"
    "    setp.eq.u32 %p1, %r1, 1;\n"
    "    setp.eq.u32 %p2, %r6, 0x3f800000;\n"
    "    and.pred %p1, %p1, %p2;\n"
    "    @!%p1 bra $Lred;\n"
    "    ld.param.u64 %rd3, [ka+0]; add.u64 %rd4, %rd3, %rd2;\n"
    "    ld.global.cv.u32 %r5, [%rd4]; bra $Lstore;\n"
    "$Lred:\n"
    "    mov.f32 %f1, 0F00000000;\n"
    "    setp.gt.u32 %p1, %r1, 0; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+0];  add.u64 %rd4, %rd3, %rd2; ld.global.cv.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 1; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+8];  add.u64 %rd4, %rd3, %rd2; ld.global.cv.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 2; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+16]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 3; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+24]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 4; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+32]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 5; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+40]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 6; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+48]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 7; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+56]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n",
    "$Lscale:\n"
    "    mul.f32 %f1, %f1, %f0;\n"
    "    mov.b32 %r5, %f1;\n"
    "$Lstore:\n"
    "    add.u64 %rd5, %rd0, %rd2; st.global.wt.u32 [%rd5], %r5;\n"
    "    setp.gt.u32 %p3, %r4, 0; @%p3 bra $Lbcast;\n"
    "    setp.eq.u64 %p2, %rd1, 0; @%p2 bra $Ldone;\n"
    "    add.u64 %rd6, %rd1, %rd2; st.global.wt.u32 [%rd6], %r5;\n"
    "    bra $Ldone;\n"
    "$Lbcast:\n"
    "    ld.param.u64 %rd7, [ka+96];  add.u64 %rd8, %rd7, %rd2; st.global.wt.u32 [%rd8], %r5;\n"
    "    setp.gt.u32 %p3, %r4, 1; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+104]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u32 [%rd8], %r5;\n"
    "    setp.gt.u32 %p3, %r4, 2; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+112]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u32 [%rd8], %r5;\n"
    "    setp.gt.u32 %p3, %r4, 3; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+120]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u32 [%rd8], %r5;\n"
    "    setp.gt.u32 %p3, %r4, 4; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+128]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u32 [%rd8], %r5;\n"
    "    setp.gt.u32 %p3, %r4, 5; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+136]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u32 [%rd8], %r5;\n"
    "    setp.gt.u32 %p3, %r4, 6; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+144]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u32 [%rd8], %r5;\n"
    "    setp.gt.u32 %p3, %r4, 7; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+152]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u32 [%rd8], %r5;\n"
    "$Ldone:\n"
    "    ret;\n"
    "}\n",
    NULL
};

static const char *const k_nv_ipc_reduce_f32_vec4_parts[] = {
    ".visible .entry coll_ipc_reduce_f32_vec4(.param .align 8 .b8 ka[176])\n"
    ".maxntid 256, 1, 1\n"
    "{\n"
    "    .reg .pred %p<5>;\n"
    "    .reg .u32 %r<10>;\n"
    "    .reg .u64 %rd<10>;\n"
    "    .reg .f32 %f<10>;\n"
    "    ld.param.u64 %rd0, [ka+64];\n"
    "    ld.param.u32 %r0,  [ka+72];\n"
    "    ld.param.u32 %r1,  [ka+76];\n"
    "    ld.param.f32 %f0,  [ka+80];\n"
    "    ld.param.u32 %r4,  [ka+84];\n"
    "    ld.param.u64 %rd1, [ka+88];\n"
    "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 8;\n"
    "    mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
    "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
    "    mul.wide.u32 %rd2, %r2, 16;\n"
    "    mov.b32 %r9, %f0;\n"
    "    setp.eq.u32 %p1, %r1, 1;\n"
    "    setp.eq.u32 %p2, %r9, 0x3f800000;\n"
    "    and.pred %p1, %p1, %p2;\n"
    "    @!%p1 bra $Lred;\n"
    "    ld.param.u64 %rd3, [ka+0]; add.u64 %rd4, %rd3, %rd2;\n"
    "    ld.global.cv.v4.u32 {%r5,%r6,%r7,%r8}, [%rd4]; bra $Lstore;\n"
    "$Lred:\n"
    "    mov.f32 %f1, 0F00000000; mov.f32 %f2, 0F00000000;\n"
    "    mov.f32 %f3, 0F00000000; mov.f32 %f4, 0F00000000;\n"
    "    setp.gt.u32 %p1, %r1, 0; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+0];  add.u64 %rd4, %rd3, %rd2; ld.global.cv.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "    setp.gt.u32 %p1, %r1, 1; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+8];  add.u64 %rd4, %rd3, %rd2; ld.global.cv.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "    setp.gt.u32 %p1, %r1, 2; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+16]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "    setp.gt.u32 %p1, %r1, 3; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+24]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n",
    "    setp.gt.u32 %p1, %r1, 4; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+32]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "    setp.gt.u32 %p1, %r1, 5; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+40]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "    setp.gt.u32 %p1, %r1, 6; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+48]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "    setp.gt.u32 %p1, %r1, 7; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+56]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "$Lscale:\n"
    "    mul.f32 %f1, %f1, %f0; mul.f32 %f2, %f2, %f0;\n"
    "    mul.f32 %f3, %f3, %f0; mul.f32 %f4, %f4, %f0;\n"
    "    mov.b32 %r5, %f1; mov.b32 %r6, %f2; mov.b32 %r7, %f3; mov.b32 %r8, %f4;\n"
    "$Lstore:\n"
    "    add.u64 %rd5, %rd0, %rd2; st.global.wt.v4.u32 [%rd5], {%r5,%r6,%r7,%r8};\n"
    "    setp.gt.u32 %p3, %r4, 0; @%p3 bra $Lbcast;\n"
    "    setp.eq.u64 %p2, %rd1, 0; @%p2 bra $Ldone;\n"
    "    add.u64 %rd6, %rd1, %rd2; st.global.wt.v4.u32 [%rd6], {%r5,%r6,%r7,%r8};\n"
    "    bra $Ldone;\n"
    "$Lbcast:\n"
    "    ld.param.u64 %rd7, [ka+96];  add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.u32 [%rd8], {%r5,%r6,%r7,%r8};\n"
    "    setp.gt.u32 %p3, %r4, 1; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+104]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.u32 [%rd8], {%r5,%r6,%r7,%r8};\n"
    "    setp.gt.u32 %p3, %r4, 2; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+112]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.u32 [%rd8], {%r5,%r6,%r7,%r8};\n"
    "    setp.gt.u32 %p3, %r4, 3; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+120]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.u32 [%rd8], {%r5,%r6,%r7,%r8};\n"
    "    setp.gt.u32 %p3, %r4, 4; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+128]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.u32 [%rd8], {%r5,%r6,%r7,%r8};\n"
    "    setp.gt.u32 %p3, %r4, 5; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+136]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.u32 [%rd8], {%r5,%r6,%r7,%r8};\n"
    "    setp.gt.u32 %p3, %r4, 6; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+144]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.u32 [%rd8], {%r5,%r6,%r7,%r8};\n"
    "    setp.gt.u32 %p3, %r4, 7; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+152]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.u32 [%rd8], {%r5,%r6,%r7,%r8};\n"
    "$Ldone:\n"
    "    ret;\n"
    "}\n",
    NULL
};

static const char *const k_nv_ipc_reduce_bf16_parts[] = {
    ".visible .entry coll_ipc_reduce_bf16(.param .align 8 .b8 ka[176])\n"
    ".maxntid 256, 1, 1\n"
    "{\n"
    "    .reg .pred %p<5>;\n"
    "    .reg .b16 %h<2>;\n"
    "    .reg .u32 %r<8>;\n"
    "    .reg .u64 %rd<10>;\n"
    "    .reg .f32 %f<4>;\n"
    "    ld.param.u64 %rd0, [ka+64];\n"
    "    ld.param.u32 %r0,  [ka+72];\n"
    "    ld.param.u32 %r1,  [ka+76];\n"
    "    ld.param.f32 %f0,  [ka+80];\n"
    "    ld.param.u32 %r4,  [ka+84];\n"
    "    ld.param.u64 %rd1, [ka+88];\n"
    "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 8;\n"
    "    mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
    "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
    "    mul.wide.u32 %rd2, %r2, 2;\n"
    "    mov.f32 %f1, 0F00000000;\n"
    "    setp.gt.u32 %p1, %r1, 0; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+0];  add.u64 %rd4, %rd3, %rd2; ld.global.cv.u16 %h0, [%rd4]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f2, %r5; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 1; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+8];  add.u64 %rd4, %rd3, %rd2; ld.global.cv.u16 %h0, [%rd4]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f2, %r5; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 2; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+16]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.u16 %h0, [%rd4]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f2, %r5; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 3; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+24]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.u16 %h0, [%rd4]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f2, %r5; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 4; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+32]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.u16 %h0, [%rd4]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f2, %r5; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 5; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+40]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.u16 %h0, [%rd4]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f2, %r5; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 6; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+48]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.u16 %h0, [%rd4]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f2, %r5; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 7; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+56]; add.u64 %rd4, %rd3, %rd2; ld.global.cv.u16 %h0, [%rd4]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f2, %r5; add.f32 %f1, %f1, %f2;\n",
    "$Lscale:\n"
    "    mul.f32 %f1, %f1, %f0;\n"
    "    cvt.rn.bf16.f32 %h1, %f1;\n"
    "    add.u64 %rd5, %rd0, %rd2; st.global.wt.u16 [%rd5], %h1;\n"
    "    setp.gt.u32 %p3, %r4, 0; @%p3 bra $Lbcast;\n"
    "    setp.eq.u64 %p2, %rd1, 0; @%p2 bra $Ldone;\n"
    "    add.u64 %rd6, %rd1, %rd2; st.global.wt.u16 [%rd6], %h1;\n"
    "    bra $Ldone;\n"
    "$Lbcast:\n"
    "    ld.param.u64 %rd7, [ka+96];  add.u64 %rd8, %rd7, %rd2; st.global.wt.u16 [%rd8], %h1;\n"
    "    setp.gt.u32 %p3, %r4, 1; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+104]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u16 [%rd8], %h1;\n"
    "    setp.gt.u32 %p3, %r4, 2; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+112]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u16 [%rd8], %h1;\n"
    "    setp.gt.u32 %p3, %r4, 3; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+120]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u16 [%rd8], %h1;\n"
    "    setp.gt.u32 %p3, %r4, 4; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+128]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u16 [%rd8], %h1;\n"
    "    setp.gt.u32 %p3, %r4, 5; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+136]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u16 [%rd8], %h1;\n"
    "    setp.gt.u32 %p3, %r4, 6; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+144]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u16 [%rd8], %h1;\n"
    "    setp.gt.u32 %p3, %r4, 7; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+152]; add.u64 %rd8, %rd7, %rd2; st.global.wt.u16 [%rd8], %h1;\n"
    "$Ldone:\n"
    "    ret;\n"
    "}\n",
    NULL
};

#define NV_BF16_V8_RANK(rk, off) \
    "    setp.gt.u32 %p1, %r1, " #rk "; @!%p1 bra $Lpack;\n" \
    "    ld.param.u64 %rd3, [ka+" #off "]; add.u64 %rd4, %rd3, %rd2;\n" \
    "    ld.global.cv.v4.b32 {%b0,%b1,%b2,%b3}, [%rd4];\n" \
    "    shl.b32 %r5, %b0, 16; mov.b32 %f9, %r5; add.f32 %f1, %f1, %f9;\n" \
    "    and.b32 %r6, %b0, 0xffff0000; mov.b32 %f10, %r6; add.f32 %f2, %f2, %f10;\n" \
    "    shl.b32 %r5, %b1, 16; mov.b32 %f9, %r5; add.f32 %f3, %f3, %f9;\n" \
    "    and.b32 %r6, %b1, 0xffff0000; mov.b32 %f10, %r6; add.f32 %f4, %f4, %f10;\n" \
    "    shl.b32 %r5, %b2, 16; mov.b32 %f9, %r5; add.f32 %f5, %f5, %f9;\n" \
    "    and.b32 %r6, %b2, 0xffff0000; mov.b32 %f10, %r6; add.f32 %f6, %f6, %f10;\n" \
    "    shl.b32 %r5, %b3, 16; mov.b32 %f9, %r5; add.f32 %f7, %f7, %f9;\n" \
    "    and.b32 %r6, %b3, 0xffff0000; mov.b32 %f10, %r6; add.f32 %f8, %f8, %f10;\n"

static const char *const k_nv_ipc_reduce_bf16_vec8_parts[] = {
    ".visible .entry coll_ipc_reduce_bf16_vec8(.param .align 8 .b8 ka[176])\n"
    ".maxntid 256, 1, 1\n"
    "{\n"
    "    .reg .pred %p<5>;\n"
    "    .reg .b32 %b<4>;\n"
    "    .reg .u32 %r<8>;\n"
    "    .reg .u64 %rd<10>;\n"
    "    .reg .f32 %f<12>;\n"
    "    ld.param.u64 %rd0, [ka+64];\n"
    "    ld.param.u32 %r0,  [ka+72];\n"
    "    ld.param.u32 %r1,  [ka+76];\n"
    "    ld.param.f32 %f0,  [ka+80];\n"
    "    ld.param.u32 %r4,  [ka+84];\n"
    "    ld.param.u64 %rd1, [ka+88];\n"
    "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 8;\n"
    "    mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
    "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
    "    mul.wide.u32 %rd2, %r2, 16;\n"
    "    mov.f32 %f1, 0F00000000; mov.f32 %f2, 0F00000000;\n"
    "    mov.f32 %f3, 0F00000000; mov.f32 %f4, 0F00000000;\n"
    "    mov.f32 %f5, 0F00000000; mov.f32 %f6, 0F00000000;\n"
    "    mov.f32 %f7, 0F00000000; mov.f32 %f8, 0F00000000;\n"
    NV_BF16_V8_RANK(0, 0)
    NV_BF16_V8_RANK(1, 8),
    NV_BF16_V8_RANK(2, 16)
    NV_BF16_V8_RANK(3, 24)
    NV_BF16_V8_RANK(4, 32),
    NV_BF16_V8_RANK(5, 40)
    NV_BF16_V8_RANK(6, 48)
    NV_BF16_V8_RANK(7, 56),
    "$Lpack:\n"
    "    mul.f32 %f1, %f1, %f0; mul.f32 %f2, %f2, %f0;\n"
    "    mul.f32 %f3, %f3, %f0; mul.f32 %f4, %f4, %f0;\n"
    "    mul.f32 %f5, %f5, %f0; mul.f32 %f6, %f6, %f0;\n"
    "    mul.f32 %f7, %f7, %f0; mul.f32 %f8, %f8, %f0;\n"
    "    cvt.rn.bf16x2.f32 %b0, %f2, %f1;\n"
    "    cvt.rn.bf16x2.f32 %b1, %f4, %f3;\n"
    "    cvt.rn.bf16x2.f32 %b2, %f6, %f5;\n"
    "    cvt.rn.bf16x2.f32 %b3, %f8, %f7;\n"
    "    add.u64 %rd5, %rd0, %rd2; st.global.wt.v4.b32 [%rd5], {%b0,%b1,%b2,%b3};\n"
    "    setp.gt.u32 %p3, %r4, 0; @%p3 bra $Lbcast;\n"
    "    setp.eq.u64 %p2, %rd1, 0; @%p2 bra $Ldone;\n"
    "    add.u64 %rd6, %rd1, %rd2; st.global.wt.v4.b32 [%rd6], {%b0,%b1,%b2,%b3};\n"
    "    bra $Ldone;\n"
    "$Lbcast:\n"
    "    ld.param.u64 %rd7, [ka+96];  add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.b32 [%rd8], {%b0,%b1,%b2,%b3};\n"
    "    setp.gt.u32 %p3, %r4, 1; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+104]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.b32 [%rd8], {%b0,%b1,%b2,%b3};\n"
    "    setp.gt.u32 %p3, %r4, 2; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+112]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.b32 [%rd8], {%b0,%b1,%b2,%b3};\n"
    "    setp.gt.u32 %p3, %r4, 3; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+120]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.b32 [%rd8], {%b0,%b1,%b2,%b3};\n"
    "    setp.gt.u32 %p3, %r4, 4; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+128]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.b32 [%rd8], {%b0,%b1,%b2,%b3};\n"
    "    setp.gt.u32 %p3, %r4, 5; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+136]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.b32 [%rd8], {%b0,%b1,%b2,%b3};\n"
    "    setp.gt.u32 %p3, %r4, 6; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+144]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.b32 [%rd8], {%b0,%b1,%b2,%b3};\n"
    "    setp.gt.u32 %p3, %r4, 7; @!%p3 bra $Ldone;\n"
    "    ld.param.u64 %rd7, [ka+152]; add.u64 %rd8, %rd7, %rd2; st.global.wt.v4.b32 [%rd8], {%b0,%b1,%b2,%b3};\n"
    "$Ldone:\n"
    "    ret;\n"
    "}\n",
    NULL
};
#undef NV_BF16_V8_RANK

static const char *const k_nv_ipc_copy_u8_parts[] = {
    ".visible .entry coll_ipc_copy_u8(.param .align 8 .b8 ka[32])\n"
    ".maxntid 256, 1, 1\n"
    "{\n"
    "    .reg .pred %p<2>;\n"
    "    .reg .u32 %r<4>;\n"
    "    .reg .u64 %rd<6>;\n"
    "    ld.param.u64 %rd0, [ka+0];\n"
    "    ld.param.u64 %rd1, [ka+8];\n"
    "    ld.param.u32 %r0,  [ka+16];\n"
    "    mov.u32 %r1, %ctaid.x; shl.b32 %r1, %r1, 8;\n"
    "    mov.u32 %r2, %tid.x; add.u32 %r1, %r1, %r2;\n"
    "    setp.ge.u32 %p0, %r1, %r0; @%p0 bra $Ldone;\n"
    "    cvt.u64.u32 %rd2, %r1;\n"
    "    add.u64 %rd3, %rd0, %rd2;\n"
    "    add.u64 %rd4, %rd1, %rd2;\n"
    "    ld.global.cv.u8 %r3, [%rd3];\n"
    "    st.global.wt.u8 [%rd4], %r3;\n"
    "$Ldone:\n"
    "    ret;\n"
    "}\n",
    NULL
};

static const char *const k_nv_ipc_gather_multi_vec4_parts[] = {
    ".visible .entry coll_ipc_gather_multi_vec4(.param .align 8 .b8 ka[176])\n"
    ".maxntid 256, 1, 1\n"
    "{\n"
    "    .reg .pred %p<2>;\n"
    "    .reg .u32 %r<24>;\n"
    "    .reg .u64 %rd<12>;\n"
    "    mov.u32 %r0, %ctaid.x;\n"
    "    ld.param.u32 %r1, [ka+160];\n"
    "    setp.ge.u32 %p0, %r0, %r1; @%p0 bra $Ldone;\n"
    "    setp.eq.u32 %p0, %r0, 0; @%p0 bra $Lp0;\n"
    "    setp.eq.u32 %p0, %r0, 1; @%p0 bra $Lp1;\n"
    "    setp.eq.u32 %p0, %r0, 2; @%p0 bra $Lp2;\n"
    "    setp.eq.u32 %p0, %r0, 3; @%p0 bra $Lp3;\n"
    "    setp.eq.u32 %p0, %r0, 4; @%p0 bra $Lp4;\n"
    "    setp.eq.u32 %p0, %r0, 5; @%p0 bra $Lp5;\n"
    "    setp.eq.u32 %p0, %r0, 6; @%p0 bra $Lp6;\n"
    "    ld.param.u64 %rd0, [ka+56]; ld.param.u64 %rd1, [ka+120]; ld.param.u32 %r2, [ka+156]; bra $Lgo;\n"
    "$Lp0:\n"
    "    ld.param.u64 %rd0, [ka+0];  ld.param.u64 %rd1, [ka+64];  ld.param.u32 %r2, [ka+128]; bra $Lgo;\n"
    "$Lp1:\n"
    "    ld.param.u64 %rd0, [ka+8];  ld.param.u64 %rd1, [ka+72];  ld.param.u32 %r2, [ka+132]; bra $Lgo;\n"
    "$Lp2:\n"
    "    ld.param.u64 %rd0, [ka+16]; ld.param.u64 %rd1, [ka+80];  ld.param.u32 %r2, [ka+136]; bra $Lgo;\n"
    "$Lp3:\n"
    "    ld.param.u64 %rd0, [ka+24]; ld.param.u64 %rd1, [ka+88];  ld.param.u32 %r2, [ka+140]; bra $Lgo;\n"
    "$Lp4:\n"
    "    ld.param.u64 %rd0, [ka+32]; ld.param.u64 %rd1, [ka+96];  ld.param.u32 %r2, [ka+144]; bra $Lgo;\n"
    "$Lp5:\n"
    "    ld.param.u64 %rd0, [ka+40]; ld.param.u64 %rd1, [ka+104]; ld.param.u32 %r2, [ka+148]; bra $Lgo;\n"
    "$Lp6:\n"
    "    ld.param.u64 %rd0, [ka+48]; ld.param.u64 %rd1, [ka+112]; ld.param.u32 %r2, [ka+152];\n",
    "$Lgo:\n"
    "    mov.u32 %r3, %ctaid.y; shl.b32 %r3, %r3, 10;\n"
    "    mov.u32 %r4, %tid.x; add.u32 %r4, %r3, %r4;\n"
    "    add.u32 %r5, %r3, 1024;\n"
    "    setp.gt.u32 %p0, %r5, %r2; @%p0 bra $Ltail;\n"
    "    mul.wide.u32 %rd2, %r4, 16;\n"
    "    add.u64 %rd3, %rd0, %rd2; add.u64 %rd4, %rd3, 4096; add.u64 %rd5, %rd3, 8192; add.u64 %rd6, %rd3, 12288;\n"
    "    ld.global.cv.v4.u32 {%r8,%r9,%r10,%r11},   [%rd3];\n"
    "    ld.global.cv.v4.u32 {%r12,%r13,%r14,%r15}, [%rd4];\n"
    "    ld.global.cv.v4.u32 {%r16,%r17,%r18,%r19}, [%rd5];\n"
    "    ld.global.cv.v4.u32 {%r20,%r21,%r22,%r23}, [%rd6];\n"
    "    add.u64 %rd7, %rd1, %rd2; add.u64 %rd8, %rd7, 4096; add.u64 %rd9, %rd7, 8192; add.u64 %rd10, %rd7, 12288;\n"
    "    st.global.wt.v4.u32 [%rd7],  {%r8,%r9,%r10,%r11};\n"
    "    st.global.wt.v4.u32 [%rd8],  {%r12,%r13,%r14,%r15};\n"
    "    st.global.wt.v4.u32 [%rd9],  {%r16,%r17,%r18,%r19};\n"
    "    st.global.wt.v4.u32 [%rd10], {%r20,%r21,%r22,%r23};\n"
    "    ret;\n"
    "$Ltail:\n"
    "    setp.ge.u32 %p0, %r4, %r2; @%p0 bra $Ldone;\n"
    "    mul.wide.u32 %rd2, %r4, 16; add.u64 %rd3, %rd0, %rd2; add.u64 %rd7, %rd1, %rd2;\n"
    "    ld.global.cv.v4.u32 {%r8,%r9,%r10,%r11}, [%rd3]; st.global.wt.v4.u32 [%rd7], {%r8,%r9,%r10,%r11};\n"
    "    add.u32 %r4, %r4, 256; setp.ge.u32 %p0, %r4, %r2; @%p0 bra $Ldone;\n"
    "    mul.wide.u32 %rd2, %r4, 16; add.u64 %rd3, %rd0, %rd2; add.u64 %rd7, %rd1, %rd2;\n"
    "    ld.global.cv.v4.u32 {%r8,%r9,%r10,%r11}, [%rd3]; st.global.wt.v4.u32 [%rd7], {%r8,%r9,%r10,%r11};\n"
    "    add.u32 %r4, %r4, 256; setp.ge.u32 %p0, %r4, %r2; @%p0 bra $Ldone;\n"
    "    mul.wide.u32 %rd2, %r4, 16; add.u64 %rd3, %rd0, %rd2; add.u64 %rd7, %rd1, %rd2;\n"
    "    ld.global.cv.v4.u32 {%r8,%r9,%r10,%r11}, [%rd3]; st.global.wt.v4.u32 [%rd7], {%r8,%r9,%r10,%r11};\n"
    "    add.u32 %r4, %r4, 256; setp.ge.u32 %p0, %r4, %r2; @%p0 bra $Ldone;\n"
    "    mul.wide.u32 %rd2, %r4, 16; add.u64 %rd3, %rd0, %rd2; add.u64 %rd7, %rd1, %rd2;\n"
    "    ld.global.cv.v4.u32 {%r8,%r9,%r10,%r11}, [%rd3]; st.global.wt.v4.u32 [%rd7], {%r8,%r9,%r10,%r11};\n"
    "$Ldone:\n"
    "    ret;\n"
    "}\n",
    NULL
};

static char *ipc_nv_format_ptx(uint32_t sm_ver, const char *const *parts) {
    char hdr[96];
    uint32_t sm = sm_ver ? sm_ver : 120u;
    int hlen = snprintf(hdr, sizeof(hdr),
                        ".version 8.8\n.target sm_%u\n.address_size 64\n\n", sm);
    if (hlen <= 0 || (size_t)hlen >= sizeof(hdr)) return NULL;
    size_t body_len = 0;
    for (size_t i = 0; parts[i]; ++i) body_len += strlen(parts[i]);
    char *buf = malloc((size_t)hlen + body_len + 1u);
    if (!buf) return NULL;
    memcpy(buf, hdr, (size_t)hlen);
    char *p = buf + hlen;
    for (size_t i = 0; parts[i]; ++i) {
        size_t n = strlen(parts[i]);
        memcpy(p, parts[i], n);
        p += n;
    }
    *p = '\0';
    return buf;
}

static int ipc_nv_verify_one(const char *const *parts, uint32_t *hazards_out) {
    char *src = ipc_nv_format_ptx(120u, parts);
    if (!src) return -ENOMEM;
    struct kiln_ptx_finding findings[16];
    size_t nf = 0;
    int vr = kiln_ptx_validate(src, "sm_120", findings, 16, &nf);
    free(src);
    if (vr != 0) return vr;
    if (hazards_out) *hazards_out += (uint32_t)nf;
    return nf == 0 ? 0 : -EINVAL;
}

static int ipc_nv_load_ptx(kiln_gpu *gpu, const char *const *parts,
                           kiln_gpu_code_object **out_co) {
    uint32_t sm = kiln_gpu_sm_version(gpu);
    char *src = ipc_nv_format_ptx(sm, parts);
    if (!src) return -ENOMEM;
    int r = kiln_gpu_code_object_load(gpu, src, (uint64_t)strlen(src), out_co);
    free(src);
    return r;
}

static int ipc_verify_one(const char *src, uint32_t *hazards_out) {
    struct kiln_gfx9_hazard hz[16];
    size_t nhz = 0;
    int hr = kiln_gfx9_check_hazards(src, hz, 16, &nhz);
    if (hr != 0) return hr;
    if (hazards_out) *hazards_out += (uint32_t)nhz;
    if (nhz > 0) return -EINVAL;
    unsigned char *img = NULL;
    size_t img_sz = 0;
    struct kiln_co_diag diag;
    memset(&diag, 0, sizeof(diag));
    int r = kiln_co_assemble_source(src, &img, &img_sz, &diag);
    free(img);
    return r;
}

int kiln_coll_ipc_verify_kernels_internal(uint32_t *out_count, uint32_t *out_hazards);
int kiln_coll_ipc_verify_kernels_internal(uint32_t *out_count, uint32_t *out_hazards) {
    uint32_t hz = 0;
    if (out_count) *out_count = 12u;
    char *f32_v4_src = ipc_join_parts(k_ipc_reduce_f32_vec4_parts);
    char *bf16_v8_src = ipc_join_parts(k_ipc_reduce_bf16_vec8_parts);
    int r0 = ipc_verify_one(k_ipc_reduce_f32_src, &hz);
    int r1 = f32_v4_src ? ipc_verify_one(f32_v4_src, &hz) : -ENOMEM;
    int r2 = ipc_verify_one(k_ipc_reduce_bf16_src, &hz);
    int r3 = bf16_v8_src ? ipc_verify_one(bf16_v8_src, &hz) : -ENOMEM;
    int r4 = ipc_verify_one(k_ipc_copy_u8_src, &hz);
    int r5 = ipc_verify_one(k_ipc_gather_multi_vec4_src, &hz);
    int r6 = ipc_nv_verify_one(k_nv_ipc_reduce_f32_parts, &hz);
    int r7 = ipc_nv_verify_one(k_nv_ipc_reduce_f32_vec4_parts, &hz);
    int r8 = ipc_nv_verify_one(k_nv_ipc_reduce_bf16_parts, &hz);
    int r9 = ipc_nv_verify_one(k_nv_ipc_reduce_bf16_vec8_parts, &hz);
    int r10 = ipc_nv_verify_one(k_nv_ipc_copy_u8_parts, &hz);
    int r11 = ipc_nv_verify_one(k_nv_ipc_gather_multi_vec4_parts, &hz);
    free(f32_v4_src);
    free(bf16_v8_src);
    if (out_hazards) *out_hazards = hz;
    if (r0 != 0) return r0;
    if (r1 != 0) return r1;
    if (r2 != 0) return r2;
    if (r3 != 0) return r3;
    if (r4 != 0) return r4;
    if (r5 != 0) return r5;
    if (r6 != 0) return r6;
    if (r7 != 0) return r7;
    if (r8 != 0) return r8;
    if (r9 != 0) return r9;
    if (r10 != 0) return r10;
    if (r11 != 0) return r11;
    return hz == 0 ? 0 : -EINVAL;
}

struct coll_ipc_shm {
    uint32_t magic;
    uint32_t version;
    uint32_t world_size;
    uint32_t aborted;
    uint32_t epoch;
    uint32_t arrived;
    uint32_t p2p_ok[KILN_COLL_MAX_RANKS];
    uint32_t gpu_reduce_ok[KILN_COLL_MAX_RANKS];
    uint32_t use_p2p;
    uint32_t use_gpu_reduce;
    uint64_t staging_bytes;
    uint64_t fallback_chunk_bytes;
    uint64_t send_bytes[KILN_COLL_MAX_RANKS][KILN_COLL_MAX_RANKS];
    uint64_t recv_bytes[KILN_COLL_MAX_RANKS][KILN_COLL_MAX_RANKS];
};

_Static_assert(sizeof(struct coll_ipc_shm) <= COLL_IPC_SHM_HEADER_BYTES,
               "coll_ipc_shm exceeds reserved header size");

struct kiln_coll_ipc {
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

    kiln_gpu *gpu;
    int is_nvidia;
    kiln_gpu_buffer *nv_bounce;
    uint64_t nv_bounce_va;
    void *nv_bounce_cpu;
    kiln_gpu_buffer *nv_peer_staging[KILN_COLL_MAX_RANKS]; /* [rank] is owned */
    kiln_kfd *kfd;
    kiln_kfd_queue *sdma_q;
    kiln_kfd_buffer *peer_staging[KILN_COLL_MAX_RANKS]; /* [rank] is owned */
    uint64_t peer_vas[KILN_COLL_MAX_RANKS];
    kiln_gpu_code_object *co_f32;
    kiln_gpu_code_object *co_f32_vec4;
    kiln_gpu_code_object *co_bf16;
    kiln_gpu_code_object *co_bf16_vec8;
    kiln_gpu_code_object *co_copy_u8;
    kiln_gpu_code_object *co_gather_multi;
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

static int ipc_compile_and_load(kiln_gpu *gpu, const char *src,
                                kiln_gpu_code_object **out_co) {
    unsigned char *img = NULL;
    size_t img_sz = 0;
    struct kiln_co_diag diag;
    memset(&diag, 0, sizeof(diag));
    int r = kiln_co_assemble_source(src, &img, &img_sz, &diag);
    if (r != 0) return r;
    r = kiln_gpu_code_object_load(gpu, img, (uint64_t)img_sz, out_co);
    free(img);
    return r;
}

static void ipc_make_sockaddr(const uint8_t id[KILN_COLL_IPC_ID_BYTES],
                              struct sockaddr_un *addr, socklen_t *out_len) {
    static const char hex[] = "0123456789abcdef";
    memset(addr, 0, sizeof(*addr));
    addr->sun_family = AF_UNIX;
    addr->sun_path[0] = '\0';
    const char *prefix = "kiln-coll-";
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
        char buf[CMSG_SPACE(sizeof(int) * (KILN_COLL_MAX_RANKS + 2u))];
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
        char buf[CMSG_SPACE(sizeof(int) * (KILN_COLL_MAX_RANKS + 2u))];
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

int kiln_coll_ipc_make_id(uint8_t out_id[KILN_COLL_IPC_ID_BYTES]) {
    if (!out_id) return -EINVAL;
    memset(out_id, 0, KILN_COLL_IPC_ID_BYTES);
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        size_t got = 0;
        while (got < KILN_COLL_IPC_ID_BYTES) {
            ssize_t n = read(fd, out_id + got, KILN_COLL_IPC_ID_BYTES - got);
            if (n <= 0) break;
            got += (size_t)n;
        }
        close(fd);
        if (got == KILN_COLL_IPC_ID_BYTES) return 0;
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

static void *ipc_fallback_slot(kiln_coll_ipc *ipc, uint32_t r) {
    return (unsigned char *)ipc->shm + COLL_IPC_SHM_HEADER_BYTES +
           (uint64_t)r * ipc->fallback_chunk_bytes;
}

static int ipc_nv_init_bounce(kiln_coll_ipc *c) {
    if (!c || !c->is_nvidia || !c->gpu || c->fallback_chunk_bytes == 0ULL) return 0;
    kiln_gpu_buffer *buf = NULL;
    int r = kiln_gpu_buffer_alloc(c->gpu, c->fallback_chunk_bytes, KILN_GPU_HEAP_GTT, &buf);
    if (r != 0) return r;
    void *cpu = NULL;
    r = kiln_gpu_buffer_map(buf, &cpu);
    if (r != 0 || !cpu) {
        kiln_gpu_buffer_free(buf);
        return r ? r : -EIO;
    }
    c->nv_bounce = buf;
    c->nv_bounce_va = kiln_gpu_buffer_address(buf);
    c->nv_bounce_cpu = cpu;
    return 0;
}

static int ipc_nv_use_dma(const kiln_coll_ipc *c, uint64_t va, const void *host_ptr) {
    if (!c || !c->is_nvidia || !c->nv_bounce || va == 0ULL) return 0;
    if (!host_ptr) return 1;
    return !kiln_gpu_is_unified_memory(c->gpu);
}

static int ipc_stage_read(kiln_coll_ipc *c, uint64_t src_va, const void *src_host,
                          uint64_t byte_off, void *dst_buf, uint64_t bytes,
                          uint32_t timeout_ms) {
    if (bytes == 0ULL) return 0;
    if (ipc_nv_use_dma(c, src_va, src_host)) {
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        int r = kiln_gpu_copy_va_async(c->gpu, c->nv_bounce_va, src_va + byte_off, bytes);
        if (r != 0) return r;
        r = kiln_gpu_wait_idle(c->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
        if (dst_buf != c->nv_bounce_cpu) memcpy(dst_buf, c->nv_bounce_cpu, (size_t)bytes);
        return 0;
    }
    if (!src_host) return -EINVAL;
    memcpy(dst_buf, (const unsigned char *)src_host + byte_off, (size_t)bytes);
    return 0;
}

static int ipc_stage_write(kiln_coll_ipc *c, uint64_t dst_va, void *dst_host,
                           uint64_t byte_off, const void *src_buf, uint64_t bytes,
                           uint32_t timeout_ms) {
    if (bytes == 0ULL) return 0;
    if (ipc_nv_use_dma(c, dst_va, dst_host)) {
        if (src_buf != c->nv_bounce_cpu) memcpy(c->nv_bounce_cpu, src_buf, (size_t)bytes);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        int r = kiln_gpu_copy_va_async(c->gpu, dst_va + byte_off, c->nv_bounce_va, bytes);
        if (r != 0) return r;
        return kiln_gpu_wait_idle(c->gpu, timeout_ms ? timeout_ms : 10000u);
    }
    if (!dst_host) return -EINVAL;
    memcpy((unsigned char *)dst_host + byte_off, src_buf, (size_t)bytes);
    return 0;
}

int kiln_coll_ipc_barrier(kiln_coll_ipc *ipc, uint32_t timeout_ms) {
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
#elif defined(__aarch64__)
            __asm__ __volatile__("yield");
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

void kiln_coll_ipc_abort(kiln_coll_ipc *ipc) {
    if (!ipc) return;
    __atomic_store_n(&ipc->local_aborted, 1u, __ATOMIC_RELEASE);
    if (ipc->shm) __atomic_store_n(&ipc->shm->aborted, 1u, __ATOMIC_RELEASE);
}

void kiln_coll_ipc_destroy(kiln_coll_ipc *ipc) {
    if (!ipc) return;
    if (ipc->co_f32) kiln_gpu_code_object_free(ipc->co_f32);
    if (ipc->co_f32_vec4) kiln_gpu_code_object_free(ipc->co_f32_vec4);
    if (ipc->co_bf16) kiln_gpu_code_object_free(ipc->co_bf16);
    if (ipc->co_bf16_vec8) kiln_gpu_code_object_free(ipc->co_bf16_vec8);
    if (ipc->co_copy_u8) kiln_gpu_code_object_free(ipc->co_copy_u8);
    if (ipc->co_gather_multi) kiln_gpu_code_object_free(ipc->co_gather_multi);
    if (ipc->nv_bounce) kiln_gpu_buffer_free(ipc->nv_bounce);
    if (ipc->sdma_q) kiln_kfd_queue_destroy(ipc->sdma_q);
    for (uint32_t i = 0; i < KILN_COLL_MAX_RANKS; ++i) {
        if (ipc->nv_peer_staging[i]) kiln_gpu_buffer_free(ipc->nv_peer_staging[i]);
        if (ipc->peer_staging[i]) kiln_kfd_buffer_free(ipc->peer_staging[i]);
    }
    if (ipc->kfd) kiln_kfd_close(ipc->kfd);
    if (ipc->shm) {
        if (ipc->shm_owned_heap) free(ipc->shm);
        else munmap(ipc->shm, (size_t)ipc->shm_size);
    }
    free(ipc);
}

int kiln_coll_ipc_init(kiln_gpu *gpu, uint32_t world_size, uint32_t rank,
                         const uint8_t id[KILN_COLL_IPC_ID_BYTES],
                         uint64_t staging_bytes, uint32_t timeout_ms,
                         kiln_coll_ipc **out) {
    if (!out || !id || world_size == 0u || world_size > KILN_COLL_MAX_RANKS ||
        rank >= world_size) {
        return -EINVAL;
    }
    *out = NULL;
    if (staging_bytes == 0ULL) staging_bytes = COLL_IPC_DEFAULT_STAGING;
    staging_bytes = (staging_bytes + 4095ULL) & ~4095ULL;
    if (staging_bytes > COLL_IPC_MAX_STAGING) staging_bytes = COLL_IPC_MAX_STAGING;
    uint64_t fb_chunk = (staging_bytes < COLL_IPC_FALLBACK_MAX) ? staging_bytes : COLL_IPC_FALLBACK_MAX;

    kiln_coll_ipc *c = calloc(1, sizeof(*c));
    if (!c) return -ENOMEM;
    c->world_size = world_size;
    c->rank = rank;
    c->staging_bytes = staging_bytes;
    c->fallback_chunk_bytes = fb_chunk;
    c->gpu = gpu;
    c->is_nvidia = (gpu && kiln_gpu_vendor(gpu) == KILN_GPU_VENDOR_NVIDIA) ? 1 : 0;

    int local_dmabuf_fd = -1;
    if (gpu && c->is_nvidia) {
        enum kiln_gpu_heap stg_heap = kiln_gpu_is_unified_memory(gpu)
                                          ? KILN_GPU_HEAP_GTT
                                          : KILN_GPU_HEAP_VRAM;
        int ar = kiln_gpu_buffer_alloc(gpu, staging_bytes, stg_heap,
                                       &c->nv_peer_staging[rank]);
        if (ar != 0 && stg_heap == KILN_GPU_HEAP_VRAM) {
            stg_heap = KILN_GPU_HEAP_GTT;
            ar = kiln_gpu_buffer_alloc(gpu, staging_bytes, stg_heap,
                                       &c->nv_peer_staging[rank]);
        }
        if (ar == 0) {
            c->peer_vas[rank] = kiln_gpu_buffer_address(c->nv_peer_staging[rank]);
            if (world_size > 1u) {
                if (kiln_gpu_buffer_export_ipc_fd(c->nv_peer_staging[rank],
                                                  &local_dmabuf_fd) != 0) {
                    local_dmabuf_fd = -1;
                    if (stg_heap == KILN_GPU_HEAP_VRAM) {
                        kiln_gpu_buffer_free(c->nv_peer_staging[rank]);
                        c->nv_peer_staging[rank] = NULL;
                        c->peer_vas[rank] = 0ULL;
                        if (kiln_gpu_buffer_alloc(gpu, staging_bytes, KILN_GPU_HEAP_GTT,
                                                  &c->nv_peer_staging[rank]) == 0) {
                            c->peer_vas[rank] = kiln_gpu_buffer_address(c->nv_peer_staging[rank]);
                            if (kiln_gpu_buffer_export_ipc_fd(c->nv_peer_staging[rank],
                                                              &local_dmabuf_fd) != 0) {
                                local_dmabuf_fd = -1;
                            }
                        }
                    }
                }
            }
        }
    } else if (gpu && !c->is_nvidia) {
        if (kiln_kfd_open(NULL, kiln_gpu_fd(gpu), &c->kfd) == 0) {
            if (kiln_kfd_buffer_alloc_vram(c->kfd, staging_bytes, &c->peer_staging[rank]) == 0) {
                c->peer_vas[rank] = kiln_kfd_buffer_address(c->peer_staging[rank]);
                if (world_size > 1u) {
                    if (kiln_kfd_buffer_export_dmabuf(c->peer_staging[rank], &local_dmabuf_fd) != 0) {
                        local_dmabuf_fd = -1;
                    }
                }
            }
            if (kiln_kfd_queue_create_type(c->kfd, KFD_IOC_QUEUE_TYPE_SDMA_XGMI,
                                             1024u, &c->sdma_q) == 0) {
                c->using_xgmi_queues = 1u;
            } else {
                (void)kiln_kfd_queue_create_type(c->kfd, KFD_IOC_QUEUE_TYPE_SDMA,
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
            kiln_coll_ipc_destroy(c);
            return -ENOMEM;
        }
        c->shm_owned_heap = 1;
        c->shm->magic = COLL_IPC_MAGIC;
        c->shm->version = COLL_IPC_VERSION;
        c->shm->world_size = 1u;
        c->use_p2p = (c->peer_staging[0] != NULL || c->nv_peer_staging[0] != NULL) ? 1u : 0u;
        if (c->is_nvidia) (void)ipc_nv_init_bounce(c);
        *out = c;
        return 0;
    }

    uint64_t deadline = ipc_monotonic_ms() + (uint64_t)(timeout_ms ? timeout_ms : 15000u);
    struct sockaddr_un addr;
    socklen_t addrlen = 0;
    ipc_make_sockaddr(id, &addr, &addrlen);

    int shm_fd = -1;
    int peer_dmabuf_fds[KILN_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < KILN_COLL_MAX_RANKS; ++i) peer_dmabuf_fds[i] = -1;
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

        int peer_socks[KILN_COLL_MAX_RANKS];
        for (uint32_t i = 0; i < KILN_COLL_MAX_RANKS; ++i) peer_socks[i] = -1;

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
            snprintf(shm_name, sizeof(shm_name), "/kiln_%02x%02x%02x%02x%02x%02x%02x%02x",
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
                int sfds[KILN_COLL_MAX_RANKS + 1u];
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
        int rfds[KILN_COLL_MAX_RANKS + 1u];
        size_t nfds = 0;
        rc = ipc_recv_fds(sfd, &rm, sizeof(rm), rfds, KILN_COLL_MAX_RANKS + 1u, &nfds, deadline);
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

    /* Allocate NVIDIA pinned GTT bounce staging buffer matching shm fallback chunk. */
    if (c->is_nvidia) {
        (void)ipc_nv_init_bounce(c);
    }

    /* Import all peers' staging buffers via NVRM/DMABUF (NVIDIA) or KFD DMABUF (AMD). */
    uint32_t my_p2p = 0u;
    if (c->is_nvidia) {
        my_p2p = (c->gpu != NULL && c->nv_peer_staging[rank] != NULL) ? 1u : 0u;
        if (my_p2p) {
            for (uint32_t p = 0u; p < world_size; ++p) {
                if (p == rank) continue;
                if (peer_dmabuf_fds[p] < 0) { my_p2p = 0u; break; }
                if (kiln_gpu_buffer_import_dmabuf(c->gpu, peer_dmabuf_fds[p],
                                                  &c->nv_peer_staging[p]) != 0) {
                    my_p2p = 0u;
                    break;
                }
                c->peer_vas[p] = kiln_gpu_buffer_address(c->nv_peer_staging[p]);
            }
            if (!my_p2p) {
                for (uint32_t p = 0u; p < world_size; ++p) {
                    if (p != rank && c->nv_peer_staging[p]) {
                        kiln_gpu_buffer_free(c->nv_peer_staging[p]);
                        c->nv_peer_staging[p] = NULL;
                        c->peer_vas[p] = 0ULL;
                    }
                }
            }
        }
    } else {
        my_p2p = (c->kfd != NULL && c->peer_staging[rank] != NULL) ? 1u : 0u;
        if (my_p2p) {
            for (uint32_t p = 0u; p < world_size; ++p) {
                if (p == rank) continue;
                if (peer_dmabuf_fds[p] < 0) { my_p2p = 0u; break; }
                if (kiln_kfd_buffer_import_dmabuf(c->kfd, peer_dmabuf_fds[p], &c->peer_staging[p]) != 0) {
                    my_p2p = 0u;
                    break;
                }
                c->peer_vas[p] = kiln_kfd_buffer_address(c->peer_staging[p]);
            }
        }
    }
    for (uint32_t p = 0u; p < world_size; ++p) {
        if (peer_dmabuf_fds[p] >= 0) { close(peer_dmabuf_fds[p]); peer_dmabuf_fds[p] = -1; }
    }

    uint32_t my_gpu_reduce = 0u;
    if (my_p2p && c->is_nvidia && c->gpu) {
        if (ipc_nv_load_ptx(c->gpu, k_nv_ipc_reduce_f32_parts, &c->co_f32) == 0 &&
            ipc_nv_load_ptx(c->gpu, k_nv_ipc_reduce_f32_vec4_parts, &c->co_f32_vec4) == 0 &&
            ipc_nv_load_ptx(c->gpu, k_nv_ipc_reduce_bf16_parts, &c->co_bf16) == 0 &&
            ipc_nv_load_ptx(c->gpu, k_nv_ipc_reduce_bf16_vec8_parts, &c->co_bf16_vec8) == 0 &&
            ipc_nv_load_ptx(c->gpu, k_nv_ipc_copy_u8_parts, &c->co_copy_u8) == 0 &&
            ipc_nv_load_ptx(c->gpu, k_nv_ipc_gather_multi_vec4_parts, &c->co_gather_multi) == 0) {
            my_gpu_reduce = 1u;
        }
    } else if (my_p2p && !c->is_nvidia && c->gpu && kiln_kfd_gfx_version(c->kfd) == 90402u) {
        char *f32_v4_src = ipc_join_parts(k_ipc_reduce_f32_vec4_parts);
        char *bf16_v8_src = ipc_join_parts(k_ipc_reduce_bf16_vec8_parts);
        if (f32_v4_src && bf16_v8_src &&
            ipc_compile_and_load(c->gpu, k_ipc_reduce_f32_src, &c->co_f32) == 0 &&
            ipc_compile_and_load(c->gpu, f32_v4_src, &c->co_f32_vec4) == 0 &&
            ipc_compile_and_load(c->gpu, k_ipc_reduce_bf16_src, &c->co_bf16) == 0 &&
            ipc_compile_and_load(c->gpu, bf16_v8_src, &c->co_bf16_vec8) == 0 &&
            ipc_compile_and_load(c->gpu, k_ipc_copy_u8_src, &c->co_copy_u8) == 0 &&
            ipc_compile_and_load(c->gpu, k_ipc_gather_multi_vec4_src, &c->co_gather_multi) == 0) {
            my_gpu_reduce = 1u;
        }
        free(f32_v4_src);
        free(bf16_v8_src);
    }

    c->shm->p2p_ok[rank] = my_p2p;
    c->shm->gpu_reduce_ok[rank] = my_gpu_reduce;
    rc = kiln_coll_ipc_barrier(c, timeout_ms ? timeout_ms : 15000u);
    if (rc != 0) { kiln_coll_ipc_destroy(c); return rc; }

    if (rank == 0u) {
        uint32_t all_p2p = 1u, all_red = 1u;
        for (uint32_t r = 0u; r < world_size; ++r) {
            if (!c->shm->p2p_ok[r]) all_p2p = 0u;
            if (!c->shm->gpu_reduce_ok[r]) all_red = 0u;
        }
        c->shm->use_p2p = all_p2p;
        c->shm->use_gpu_reduce = (all_p2p && all_red) ? 1u : 0u;
    }
    rc = kiln_coll_ipc_barrier(c, timeout_ms ? timeout_ms : 15000u);
    if (rc != 0) { kiln_coll_ipc_destroy(c); return rc; }

    c->use_p2p = c->shm->use_p2p;
    c->use_gpu_reduce = c->shm->use_gpu_reduce;
    *out = c;
    return 0;

fail_setup:
    if (shm_fd >= 0) close(shm_fd);
    for (uint32_t p = 0u; p < KILN_COLL_MAX_RANKS; ++p) {
        if (peer_dmabuf_fds[p] >= 0) close(peer_dmabuf_fds[p]);
    }
    kiln_coll_ipc_destroy(c);
    return rc ? rc : -EIO;
}

int kiln_coll_ipc_info(const kiln_coll_ipc *ipc,
                         struct kiln_coll_ipc_info *out) {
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

static int ipc_launch_reduce_bcast(kiln_coll_ipc *c, int is_bf16,
                                   const uint64_t *src_vas, uint32_t src_count,
                                   uint64_t dst_va,
                                   const uint64_t *bcast_vas, uint32_t n_bcast,
                                   uint32_t count, float scale, int barrier) {
    struct coll_ipc_reduce_ka ka;
    memset(&ka, 0, sizeof(ka));
    for (uint32_t i = 0; i < src_count; ++i) ka.src_vas[i] = src_vas[i];
    ka.dst_va = dst_va;
    ka.world_size = src_count;
    ka.scale = scale;
    ka.n_bcast = n_bcast;
    for (uint32_t i = 0; i < n_bcast; ++i) ka.bcast_vas[i] = bcast_vas[i];

    int aligned16 = ((dst_va & 15ULL) == 0ULL);
    if (aligned16) {
        for (uint32_t i = 0; i < src_count; ++i) if ((src_vas[i] & 15ULL) != 0ULL) { aligned16 = 0; break; }
        for (uint32_t i = 0; i < n_bcast; ++i)   if ((bcast_vas[i] & 15ULL) != 0ULL) { aligned16 = 0; break; }
    }
    int use_vec4 = (!is_bf16 && aligned16 && ((count & 3u) == 0u));
    int use_vec8 = ( is_bf16 && aligned16 && ((count & 7u) == 0u) && c->co_bf16_vec8 != NULL);
    if (!use_vec4 && !use_vec8) return -EINVAL;
    uint32_t items = use_vec4 ? (count >> 2) : (count >> 3);
    ka.count = items;
    uint32_t wg = (items + 255u) / 256u;
    struct kiln_gpu_kernel k = {
        .kernel_index = 0,
        .workgroup_size = { 256u, 1u, 1u },
        .grid_workgroups = { wg, 1u, 1u },
        .kernarg = &ka,
        .buffers = NULL,
        .buffer_count = 0,
    };
    kiln_gpu_code_object *co = is_bf16 ? c->co_bf16_vec8 : c->co_f32_vec4;
    return kiln_gpu_launch_kernel_async(c->gpu, co, &k, barrier);
}

static int ipc_launch_reduce_ex(kiln_coll_ipc *c, int is_bf16,
                                const uint64_t *src_vas, uint32_t src_count,
                                uint64_t dst_va, uint64_t dst2_va,
                                uint32_t count, float scale, int barrier) {
    struct coll_ipc_reduce_ka ka;
    memset(&ka, 0, sizeof(ka));
    for (uint32_t i = 0; i < src_count; ++i) ka.src_vas[i] = src_vas[i];
    ka.dst_va = dst_va;
    ka.dst2_va = dst2_va;
    ka.world_size = src_count;
    ka.scale = scale;

    int aligned16 = ((dst_va & 15ULL) == 0ULL) && ((dst2_va & 15ULL) == 0ULL);
    if (aligned16) {
        for (uint32_t i = 0; i < src_count; ++i) {
            if ((src_vas[i] & 15ULL) != 0ULL) { aligned16 = 0; break; }
        }
    }
    int use_vec4 = (!is_bf16 && aligned16 && ((count & 3u) == 0u));
    int use_vec8 = ( is_bf16 && aligned16 && ((count & 7u) == 0u) && c->co_bf16_vec8 != NULL);
    uint32_t items = use_vec4 ? (count >> 2) : (use_vec8 ? (count >> 3) : count);
    ka.count = items;
    uint32_t wg = (items + 255u) / 256u;
    struct kiln_gpu_kernel k = {
        .kernel_index = 0,
        .workgroup_size = { 256u, 1u, 1u },
        .grid_workgroups = { wg, 1u, 1u },
        .kernarg = &ka,
        .buffers = NULL,
        .buffer_count = 0,
    };
    kiln_gpu_code_object *co = is_bf16 ? (use_vec8 ? c->co_bf16_vec8 : c->co_bf16)
                                       : (use_vec4 ? c->co_f32_vec4 : c->co_f32);
    return kiln_gpu_launch_kernel_async(c->gpu, co, &k, barrier);
}

static int ipc_launch_reduce_n(kiln_coll_ipc *c, int is_bf16,
                               const uint64_t *src_vas, uint32_t src_count,
                               uint64_t dst_va, uint32_t count, float scale) {
    return ipc_launch_reduce_ex(c, is_bf16, src_vas, src_count, dst_va, 0ULL, count, scale, 1);
}

static int ipc_gpu_copy_bytes_ex(kiln_coll_ipc *c, uint64_t src_va,
                                 uint64_t dst_va, uint64_t bytes, int barrier) {
    if (bytes == 0ULL) return 0;
    const uint64_t max_chunk = 1ULL << 30;
    while (bytes > 0ULL) {
        uint64_t step = bytes < max_chunk ? bytes : max_chunk;
        int rc;
        if (c->use_gpu_reduce) {
            if ((step & 3ULL) == 0ULL && (src_va & 3ULL) == 0ULL && (dst_va & 3ULL) == 0ULL) {
                rc = ipc_launch_reduce_ex(c, 0, &src_va, 1u, dst_va, 0ULL, (uint32_t)(step >> 2), 1.0f, barrier);
            } else {
                struct coll_ipc_copy_u8_ka ka;
                memset(&ka, 0, sizeof(ka));
                ka.src_va = src_va;
                ka.dst_va = dst_va;
                ka.bytes = (uint32_t)step;
                uint32_t wg = ((uint32_t)step + 255u) / 256u;
                struct kiln_gpu_kernel k = {
                    .kernel_index = 0,
                    .workgroup_size = { 256u, 1u, 1u },
                    .grid_workgroups = { wg, 1u, 1u },
                    .kernarg = &ka,
                    .buffers = NULL,
                    .buffer_count = 0,
                };
                rc = kiln_gpu_launch_kernel_async(c->gpu, c->co_copy_u8, &k, barrier);
            }
        } else if (c->is_nvidia && c->gpu) {
            rc = kiln_gpu_copy_va_async(c->gpu, dst_va, src_va, step);
        } else if (c->sdma_q && (step & 3ULL) == 0ULL && (src_va & 3ULL) == 0ULL && (dst_va & 3ULL) == 0ULL) {
            rc = kiln_kfd_sdma_copy_async(c->sdma_q, src_va, dst_va, (uint32_t)step);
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

static int ipc_gpu_copy_bytes_async(kiln_coll_ipc *c, uint64_t src_va,
                                    uint64_t dst_va, uint64_t bytes) {
    return ipc_gpu_copy_bytes_ex(c, src_va, dst_va, bytes, 1);
}

/* Simultaneous multi-peer XGMI gather/scatter: launches 1 single kernel with
 * grid={n_peers, ceil(max_vec4/1024), 1} so ALL peers saturate all 7 XGMI links concurrently! */
static int ipc_gpu_gather_multi_async(kiln_coll_ipc *c, uint32_t n_peers,
                                      const uint64_t *src_vas, const uint64_t *dst_vas,
                                      const uint64_t *bytes_arr) {
    if (n_peers == 0u) return 0;
    int can_vec4 = (c->use_gpu_reduce && c->co_gather_multi != NULL && n_peers <= KILN_COLL_MAX_RANKS);
    uint32_t max_v4 = 0u;
    struct coll_ipc_gather_ka ka;
    memset(&ka, 0, sizeof(ka));
    ka.n_peers = n_peers;
    for (uint32_t i = 0; i < n_peers; ++i) {
        if ((src_vas[i] & 15ULL) || (dst_vas[i] & 15ULL) || (bytes_arr[i] & 15ULL) ||
            bytes_arr[i] > (1ULL << 31)) {
            can_vec4 = 0;
            break;
        }
        uint32_t v4 = (uint32_t)(bytes_arr[i] >> 4);
        ka.src_vas[i]  = src_vas[i];
        ka.dst_vas[i]  = dst_vas[i];
        ka.vec4_cnt[i] = v4;
        if (v4 > max_v4) max_v4 = v4;
    }
    if (can_vec4 && max_v4 > 0u) {
        uint32_t gy = (max_v4 + 1023u) >> 10;
        struct kiln_gpu_kernel k = {
            .kernel_index = 0,
            .workgroup_size = { 256u, 1u, 1u },
            .grid_workgroups = { n_peers, gy, 1u },
            .kernarg = &ka,
            .buffers = NULL,
            .buffer_count = 0,
        };
        return kiln_gpu_launch_kernel_async(c->gpu, c->co_gather_multi, &k, 1);
    }
    for (uint32_t i = 0; i < n_peers; ++i) {
        if (bytes_arr[i] == 0ULL) continue;
        int rc = ipc_gpu_copy_bytes_ex(c, src_vas[i], dst_vas[i], bytes_arr[i], i == 0u ? 1 : 0);
        if (rc != 0) return rc;
    }
    return 0;
}

static int ipc_gpu_sync(kiln_coll_ipc *c, uint32_t timeout_ms) {
    uint32_t tmo = timeout_ms ? timeout_ms : 10000u;
    if (c->use_gpu_reduce || c->is_nvidia) {
        int r = kiln_gpu_flush(c->gpu);
        if (r != 0) return r;
        r = kiln_gpu_wait_idle(c->gpu, tmo);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        return r;
    }
    if (c->sdma_q) return kiln_kfd_sdma_wait_idle(c->sdma_q, tmo);
    return 0;
}

/* ---- Collective Operations --------------------------------------------- */

int kiln_coll_ipc_allreduce_f32(kiln_coll_ipc *ipc,
                                  uint64_t gpu_va, void *host_ptr,
                                  uint64_t count, enum kiln_coll_op op,
                                  uint32_t timeout_ms) {
    if (!ipc) return -EINVAL;
    if (count == 0ULL || ipc->world_size <= 1u) return 0;
    float scale = (op == KILN_COLL_MEAN) ? (1.0f / (float)ipc->world_size) : 1.0f;

    if (ipc->use_p2p && ipc->use_gpu_reduce && gpu_va != 0ULL) {
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        int r = kiln_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
        const uint32_t W = ipc->world_size;
        /* Fused 3-Step 100% POSTED-WRITE (PUSH) Full-Mesh XGMI AllReduce (W >= 4, >= 256 KiB):
         *   Staging split into Half A (RS incoming) + Half B (AG incoming):
         *   Step 1: POSTED XGMI PUSH of W-1 shards into peers' Half A -> Barrier #1
         *   Step 2: FUSED Local 5 TB/s Reduce + POSTED XGMI PUSH to all W-1 peers' Half B! -> Barrier #2
         *   Step 3: Local 5 TB/s HBM3E unpack of Half B -> Barrier #3 (only 3 kernels & 3 barriers!) */
        if (W >= 4u && count * sizeof(float) >= (256ULL << 10) && ((gpu_va & 15ULL) == 0ULL) && ((count & 3ULL) == 0ULL)) {
            uint64_t half_bytes = (ipc->staging_bytes >> 1) & ~((uint64_t)W * 16ULL - 1ULL);
            uint64_t slot_bytes = (half_bytes / W) & ~15ULL;
            uint64_t chunk_elems = (slot_bytes / sizeof(float)) * W;
            for (uint64_t off = 0; off < count; off += chunk_elems) {
                uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
                uint64_t boff = off * sizeof(float);
                uint64_t sb[KILN_COLL_MAX_RANKS + 1u];
                uint64_t n_v4 = n >> 2;
                for (uint32_t k = 0; k <= W; ++k) sb[k] = ((n_v4 * k) / W) << 2;
                sb[W] = n;
                uint64_t max_sh_bytes = 0ULL;
                for (uint32_t k = 0; k < W; ++k) {
                    uint64_t b = (sb[k + 1u] - sb[k]) * sizeof(float);
                    if (b > max_sh_bytes) max_sh_bytes = b;
                }
                max_sh_bytes = (max_sh_bytes + 15ULL) & ~15ULL;

                /* Step 1: POSTED XGMI PUSH of W-1 shards into peers' Half A */
                uint64_t p_src[KILN_COLL_MAX_RANKS], p_dst[KILN_COLL_MAX_RANKS], p_len[KILN_COLL_MAX_RANKS];
                uint32_t np = 0u;
                for (uint32_t step = 1u; step < W; ++step) {
                    uint32_t p = (ipc->rank + step) % W;
                    uint64_t pcnt = sb[p + 1u] - sb[p];
                    if (pcnt == 0ULL) continue;
                    p_src[np] = gpu_va + boff + sb[p] * sizeof(float);
                    p_dst[np] = ipc->peer_vas[p] + (uint64_t)ipc->rank * max_sh_bytes;
                    p_len[np] = pcnt * sizeof(float);
                    ++np;
                }
                if (np > 0u) {
                    r = ipc_gpu_gather_multi_async(ipc, np, p_src, p_dst, p_len);
                    if (r != 0) return r;
                    r = ipc_gpu_sync(ipc, timeout_ms);
                    if (r != 0) return r;
                }
                r = kiln_coll_ipc_barrier(ipc, timeout_ms);
                if (r != 0) return r;

                /* Step 2: FUSED Local 5 TB/s Reduce (from Half A) + POSTED XGMI PUSH to all W-1 peers' Half B! */
                uint64_t my_lo = sb[ipc->rank];
                uint64_t my_cnt = sb[ipc->rank + 1u] - my_lo;
                if (my_cnt > 0ULL) {
                    uint64_t src_vas[KILN_COLL_MAX_RANKS] = {0};
                    uint64_t bcast_vas[KILN_COLL_MAX_RANKS] = {0};
                    uint32_t nb = 0u;
                    for (uint32_t k = 0; k < W; ++k) {
                        src_vas[k] = (k == ipc->rank)
                            ? (gpu_va + boff + my_lo * sizeof(float))
                            : (ipc->peer_vas[ipc->rank] + (uint64_t)k * max_sh_bytes);
                    }
                    for (uint32_t step = 1u; step < W; ++step) {
                        uint32_t p = (ipc->rank + step) % W;
                        bcast_vas[nb++] = ipc->peer_vas[p] + half_bytes + (uint64_t)ipc->rank * max_sh_bytes;
                    }
                    r = ipc_launch_reduce_bcast(ipc, 0, src_vas, W,
                                                gpu_va + boff + my_lo * sizeof(float),
                                                bcast_vas, nb, (uint32_t)my_cnt, scale, 1);
                    if (r != 0) return r;
                    r = ipc_gpu_sync(ipc, timeout_ms);
                    if (r != 0) return r;
                }
                r = kiln_coll_ipc_barrier(ipc, timeout_ms);
                if (r != 0) return r;

                /* Step 3: 100% LOCAL 5 TB/s HBM3E unpack of all W-1 peers' reduced shards from Half B! */
                np = 0u;
                for (uint32_t step = 1u; step < W; ++step) {
                    uint32_t p = (ipc->rank + step) % W;
                    uint64_t pcnt = sb[p + 1u] - sb[p];
                    if (pcnt == 0ULL) continue;
                    p_src[np] = ipc->peer_vas[ipc->rank] + half_bytes + (uint64_t)p * max_sh_bytes;
                    p_dst[np] = gpu_va + boff + sb[p] * sizeof(float);
                    p_len[np] = pcnt * sizeof(float);
                    ++np;
                }
                if (np > 0u) {
                    r = ipc_gpu_gather_multi_async(ipc, np, p_src, p_dst, p_len);
                    if (r != 0) return r;
                    r = ipc_gpu_sync(ipc, timeout_ms);
                    if (r != 0) return r;
                }
                r = kiln_coll_ipc_barrier(ipc, timeout_ms);
                if (r != 0) return r;
            }
            return 0;
        }

        uint64_t chunk_elems = ipc->staging_bytes / sizeof(float);
        for (uint64_t off = 0; off < count; off += chunk_elems) {
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * sizeof(float);
            r = ipc_gpu_copy_bytes_async(ipc, gpu_va + boff, ipc->peer_vas[ipc->rank], n * sizeof(float));
            if (r != 0) return r;
            r = ipc_gpu_sync(ipc, timeout_ms);
            if (r != 0) return r;
            r = kiln_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;

            r = ipc_launch_reduce_n(ipc, 0, ipc->peer_vas, ipc->world_size,
                                    gpu_va + boff, (uint32_t)n, scale);
            if (r != 0) return r;
            r = ipc_gpu_sync(ipc, timeout_ms);
            if (r != 0) return r;
            r = kiln_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;
        }
        return 0;
    }

    int use_dma = ipc_nv_use_dma(ipc, gpu_va, host_ptr);
    if (!use_dma && !host_ptr) return -EINVAL;
    if (ipc->gpu) {
        int r = kiln_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
    }
    float *buf = (float *)host_ptr;
    uint64_t chunk_elems = ipc->fallback_chunk_bytes / sizeof(float);
    for (uint64_t off = 0; off < count; off += chunk_elems) {
        uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
        uint64_t boff = off * sizeof(float);
        uint64_t nbytes = n * sizeof(float);
        int r = ipc_stage_read(ipc, gpu_va, host_ptr, boff,
                               ipc_fallback_slot(ipc, ipc->rank), nbytes, timeout_ms);
        if (r != 0) return r;
        r = kiln_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
        const float *slots[KILN_COLL_MAX_RANKS] = {0};
        for (uint32_t k = 0; k < ipc->world_size; ++k)
            slots[k] = (const float *)ipc_fallback_slot(ipc, k);
        float *dst = use_dma ? (float *)ipc->nv_bounce_cpu : (buf + off);
        for (uint64_t i = 0; i < n; ++i) {
            float acc = 0.0f;
            for (uint32_t k = 0; k < ipc->world_size; ++k) acc += slots[k][i];
            dst[i] = acc * scale;
        }
        if (use_dma) {
            r = ipc_stage_write(ipc, gpu_va, host_ptr, boff,
                                ipc->nv_bounce_cpu, nbytes, timeout_ms);
            if (r != 0) return r;
        }
        r = kiln_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
    }
    return 0;
}

int kiln_coll_ipc_allreduce_bf16(kiln_coll_ipc *ipc,
                                   uint64_t gpu_va, void *host_ptr,
                                   uint64_t count, enum kiln_coll_op op,
                                   uint32_t timeout_ms) {
    if (!ipc) return -EINVAL;
    if (count == 0ULL || ipc->world_size <= 1u) return 0;
    float scale = (op == KILN_COLL_MEAN) ? (1.0f / (float)ipc->world_size) : 1.0f;

    if (ipc->use_p2p && ipc->use_gpu_reduce && gpu_va != 0ULL) {
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        int r = kiln_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
        const uint32_t W = ipc->world_size;
        if (W >= 4u && count * sizeof(uint16_t) >= (256ULL << 10) && ((gpu_va & 15ULL) == 0ULL) && ((count & 7ULL) == 0ULL)) {
            uint64_t half_bytes = (ipc->staging_bytes >> 1) & ~((uint64_t)W * 16ULL - 1ULL);
            uint64_t slot_bytes = (half_bytes / W) & ~15ULL;
            uint64_t chunk_elems = (slot_bytes / sizeof(uint16_t)) * W;
            for (uint64_t off = 0; off < count; off += chunk_elems) {
                uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
                uint64_t boff = off * sizeof(uint16_t);
                uint64_t sb[KILN_COLL_MAX_RANKS + 1u];
                uint64_t n_v8 = n >> 3;
                for (uint32_t k = 0; k <= W; ++k) sb[k] = ((n_v8 * k) / W) << 3;
                sb[W] = n;
                uint64_t max_sh_bytes = 0ULL;
                for (uint32_t k = 0; k < W; ++k) {
                    uint64_t b = (sb[k + 1u] - sb[k]) * sizeof(uint16_t);
                    if (b > max_sh_bytes) max_sh_bytes = b;
                }
                max_sh_bytes = (max_sh_bytes + 15ULL) & ~15ULL;

                uint64_t p_src[KILN_COLL_MAX_RANKS], p_dst[KILN_COLL_MAX_RANKS], p_len[KILN_COLL_MAX_RANKS];
                uint32_t np = 0u;
                for (uint32_t step = 1u; step < W; ++step) {
                    uint32_t p = (ipc->rank + step) % W;
                    uint64_t pcnt = sb[p + 1u] - sb[p];
                    if (pcnt == 0ULL) continue;
                    p_src[np] = gpu_va + boff + sb[p] * sizeof(uint16_t);
                    p_dst[np] = ipc->peer_vas[p] + (uint64_t)ipc->rank * max_sh_bytes;
                    p_len[np] = pcnt * sizeof(uint16_t);
                    ++np;
                }
                if (np > 0u) {
                    r = ipc_gpu_gather_multi_async(ipc, np, p_src, p_dst, p_len);
                    if (r != 0) return r;
                    r = ipc_gpu_sync(ipc, timeout_ms);
                    if (r != 0) return r;
                }
                r = kiln_coll_ipc_barrier(ipc, timeout_ms);
                if (r != 0) return r;

                uint64_t my_lo = sb[ipc->rank];
                uint64_t my_cnt = sb[ipc->rank + 1u] - my_lo;
                if (my_cnt > 0ULL) {
                    uint64_t src_vas[KILN_COLL_MAX_RANKS] = {0};
                    uint64_t bcast_vas[KILN_COLL_MAX_RANKS] = {0};
                    uint32_t nb = 0u;
                    for (uint32_t k = 0; k < W; ++k) {
                        src_vas[k] = (k == ipc->rank)
                            ? (gpu_va + boff + my_lo * sizeof(uint16_t))
                            : (ipc->peer_vas[ipc->rank] + (uint64_t)k * max_sh_bytes);
                    }
                    for (uint32_t step = 1u; step < W; ++step) {
                        uint32_t p = (ipc->rank + step) % W;
                        bcast_vas[nb++] = ipc->peer_vas[p] + half_bytes + (uint64_t)ipc->rank * max_sh_bytes;
                    }
                    r = ipc_launch_reduce_bcast(ipc, 1, src_vas, W,
                                                gpu_va + boff + my_lo * sizeof(uint16_t),
                                                bcast_vas, nb, (uint32_t)my_cnt, scale, 1);
                    if (r != 0) return r;
                    r = ipc_gpu_sync(ipc, timeout_ms);
                    if (r != 0) return r;
                }
                r = kiln_coll_ipc_barrier(ipc, timeout_ms);
                if (r != 0) return r;

                np = 0u;
                for (uint32_t step = 1u; step < W; ++step) {
                    uint32_t p = (ipc->rank + step) % W;
                    uint64_t pcnt = sb[p + 1u] - sb[p];
                    if (pcnt == 0ULL) continue;
                    p_src[np] = ipc->peer_vas[ipc->rank] + half_bytes + (uint64_t)p * max_sh_bytes;
                    p_dst[np] = gpu_va + boff + sb[p] * sizeof(uint16_t);
                    p_len[np] = pcnt * sizeof(uint16_t);
                    ++np;
                }
                if (np > 0u) {
                    r = ipc_gpu_gather_multi_async(ipc, np, p_src, p_dst, p_len);
                    if (r != 0) return r;
                    r = ipc_gpu_sync(ipc, timeout_ms);
                    if (r != 0) return r;
                }
                r = kiln_coll_ipc_barrier(ipc, timeout_ms);
                if (r != 0) return r;
            }
            return 0;
        }

        uint64_t chunk_elems = ipc->staging_bytes / sizeof(uint16_t);
        for (uint64_t off = 0; off < count; off += chunk_elems) {
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * sizeof(uint16_t);
            r = ipc_gpu_copy_bytes_async(ipc, gpu_va + boff, ipc->peer_vas[ipc->rank], n * sizeof(uint16_t));
            if (r != 0) return r;
            r = ipc_gpu_sync(ipc, timeout_ms);
            if (r != 0) return r;
            r = kiln_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;

            r = ipc_launch_reduce_n(ipc, 1, ipc->peer_vas, ipc->world_size,
                                    gpu_va + boff, (uint32_t)n, scale);
            if (r != 0) return r;
            r = ipc_gpu_sync(ipc, timeout_ms);
            if (r != 0) return r;
            r = kiln_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;
        }
        return 0;
    }

    int use_dma = ipc_nv_use_dma(ipc, gpu_va, host_ptr);
    if (!use_dma && !host_ptr) return -EINVAL;
    if (ipc->gpu) {
        int r = kiln_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
    }
    uint16_t *buf = (uint16_t *)host_ptr;
    uint64_t chunk_elems = ipc->fallback_chunk_bytes / sizeof(uint16_t);
    for (uint64_t off = 0; off < count; off += chunk_elems) {
        uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
        uint64_t boff = off * sizeof(uint16_t);
        uint64_t nbytes = n * sizeof(uint16_t);
        int r = ipc_stage_read(ipc, gpu_va, host_ptr, boff,
                               ipc_fallback_slot(ipc, ipc->rank), nbytes, timeout_ms);
        if (r != 0) return r;
        r = kiln_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
        const uint16_t *slots[KILN_COLL_MAX_RANKS] = {0};
        for (uint32_t k = 0; k < ipc->world_size; ++k)
            slots[k] = (const uint16_t *)ipc_fallback_slot(ipc, k);
        uint16_t *dst = use_dma ? (uint16_t *)ipc->nv_bounce_cpu : (buf + off);
        for (uint64_t i = 0; i < n; ++i) {
            float acc = 0.0f;
            for (uint32_t k = 0; k < ipc->world_size; ++k) acc += ipc_bf16_to_f32(slots[k][i]);
            dst[i] = ipc_f32_to_bf16_rn(acc * scale);
        }
        if (use_dma) {
            r = ipc_stage_write(ipc, gpu_va, host_ptr, boff,
                                ipc->nv_bounce_cpu, nbytes, timeout_ms);
            if (r != 0) return r;
        }
        r = kiln_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
    }
    return 0;
}

int kiln_coll_ipc_reduce_scatter_f32(kiln_coll_ipc *ipc,
                                       uint64_t in_va, const void *in_host,
                                       uint64_t out_va, void *out_host,
                                       uint64_t total_count,
                                       const uint64_t *bounds,
                                       enum kiln_coll_op op,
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
    float scale = (op == KILN_COLL_MEAN) ? (1.0f / (float)ipc->world_size) : 1.0f;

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
        if (ipc->is_nvidia && in_va != 0ULL && out_va != 0ULL &&
            (!in_host || !out_host || !kiln_gpu_is_unified_memory(ipc->gpu))) {
            if (in_va != out_va) {
                __atomic_thread_fence(__ATOMIC_SEQ_CST);
                int r = kiln_gpu_copy_va_async(ipc->gpu, out_va, in_va, my_cnt * sizeof(float));
                if (r != 0) return r;
                return kiln_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
            }
            return 0;
        }
        if (!in_host || !out_host) return -EINVAL;
        if (in_host != out_host) memcpy(out_host, in_host, (size_t)(my_cnt * sizeof(float)));
        return 0;
    }

    if (ipc->use_p2p && ipc->use_gpu_reduce && in_va != 0ULL && (my_cnt == 0ULL || out_va != 0ULL)) {
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        int r = kiln_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
        uint64_t chunk_elems = ipc->staging_bytes / sizeof(float);
        for (uint64_t off = 0; off < total_count; off += chunk_elems) {
            uint64_t n = (total_count - off < chunk_elems) ? (total_count - off) : chunk_elems;
            r = ipc_gpu_copy_bytes_async(ipc, in_va + off * sizeof(float),
                                         ipc->peer_vas[ipc->rank], n * sizeof(float));
            if (r != 0) return r;
            r = ipc_gpu_sync(ipc, timeout_ms);
            if (r != 0) return r;
            r = kiln_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;

            uint64_t lo = (my_lo > off) ? my_lo : off;
            uint64_t hi = (my_hi < off + n) ? my_hi : (off + n);
            if (lo < hi) {
                uint64_t src_vas[KILN_COLL_MAX_RANKS] = {0};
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
            r = kiln_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;
        }
        return 0;
    }

    int in_dma = ipc_nv_use_dma(ipc, in_va, in_host);
    int out_dma = (my_cnt > 0ULL) && ipc_nv_use_dma(ipc, out_va, out_host);
    if ((!in_dma && !in_host) || (my_cnt > 0ULL && !out_dma && !out_host)) return -EINVAL;
    if (ipc->gpu) {
        int r = kiln_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
    }
    float *out_f = (float *)out_host;
    uint64_t chunk_elems = ipc->fallback_chunk_bytes / sizeof(float);
    for (uint64_t off = 0; off < total_count; off += chunk_elems) {
        uint64_t n = (total_count - off < chunk_elems) ? (total_count - off) : chunk_elems;
        int r = ipc_stage_read(ipc, in_va, in_host, off * sizeof(float),
                               ipc_fallback_slot(ipc, ipc->rank), n * sizeof(float), timeout_ms);
        if (r != 0) return r;
        r = kiln_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
        uint64_t lo = (my_lo > off) ? my_lo : off;
        uint64_t hi = (my_hi < off + n) ? my_hi : (off + n);
        if (lo < hi) {
            uint64_t rcnt = hi - lo;
            const float *slots[KILN_COLL_MAX_RANKS] = {0};
            for (uint32_t k = 0; k < ipc->world_size; ++k)
                slots[k] = (const float *)ipc_fallback_slot(ipc, k) + (lo - off);
            float *dst = out_dma ? (float *)ipc->nv_bounce_cpu : (out_f + (lo - my_lo));
            for (uint64_t i = 0; i < rcnt; ++i) {
                float acc = 0.0f;
                for (uint32_t k = 0; k < ipc->world_size; ++k) acc += slots[k][i];
                dst[i] = acc * scale;
            }
            if (out_dma) {
                r = ipc_stage_write(ipc, out_va, out_host, (lo - my_lo) * sizeof(float),
                                    ipc->nv_bounce_cpu, rcnt * sizeof(float), timeout_ms);
                if (r != 0) return r;
            }
        }
        r = kiln_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
    }
    return 0;
}

int kiln_coll_ipc_reduce_f32(kiln_coll_ipc *ipc,
                               uint64_t in_va, const void *in_host,
                               uint64_t out_va, void *out_host,
                               uint64_t count, uint32_t root,
                               enum kiln_coll_op op, uint32_t timeout_ms) {
    if (!ipc || root >= ipc->world_size) return -EINVAL;
    uint64_t bounds[KILN_COLL_MAX_RANKS + 1u];
    for (uint32_t r = 0; r <= ipc->world_size; ++r) {
        bounds[r] = (r <= root) ? 0ULL : count;
    }
    return kiln_coll_ipc_reduce_scatter_f32(ipc, in_va, in_host, out_va, out_host,
                                              count, bounds, op, timeout_ms);
}

int kiln_coll_ipc_allgather(kiln_coll_ipc *ipc,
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
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        int r = kiln_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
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
            r = kiln_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;

            uint64_t g_src[KILN_COLL_MAX_RANKS], g_dst[KILN_COLL_MAX_RANKS], g_len[KILN_COLL_MAX_RANKS];
            uint32_t np = 0u;
            for (uint32_t step = 1u; step < ipc->world_size; ++step) {
                uint32_t p = (ipc->rank + step) % ipc->world_size;
                uint64_t plen = byte_bounds[p + 1u] - byte_bounds[p];
                if (off >= plen) continue;
                uint64_t n = (plen - off < chunk) ? (plen - off) : chunk;
                g_src[np] = ipc->peer_vas[p];
                g_dst[np] = buf_va + byte_bounds[p] + off;
                g_len[np] = n;
                ++np;
            }
            if (np > 0u) {
                r = ipc_gpu_gather_multi_async(ipc, np, g_src, g_dst, g_len);
                if (r != 0) return r;
                r = ipc_gpu_sync(ipc, timeout_ms);
                if (r != 0) return r;
            }
            r = kiln_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;
        }
        return 0;
    }

    int use_dma = ipc_nv_use_dma(ipc, buf_va, buf_host);
    if (!use_dma && !buf_host) return -EINVAL;
    if (ipc->gpu) {
        int r = kiln_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
    }
    uint64_t chunk = ipc->fallback_chunk_bytes;
    for (uint64_t off = 0; off < max_slice; off += chunk) {
        if (off < my_len) {
            uint64_t n = (my_len - off < chunk) ? (my_len - off) : chunk;
            int r = ipc_stage_read(ipc, buf_va, buf_host, my_off + off,
                                   ipc_fallback_slot(ipc, ipc->rank), n, timeout_ms);
            if (r != 0) return r;
        }
        int r = kiln_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
        for (uint32_t p = 0; p < ipc->world_size; ++p) {
            if (p == ipc->rank) continue;
            uint64_t plen = byte_bounds[p + 1u] - byte_bounds[p];
            if (off >= plen) continue;
            uint64_t n = (plen - off < chunk) ? (plen - off) : chunk;
            r = ipc_stage_write(ipc, buf_va, buf_host, byte_bounds[p] + off,
                                ipc_fallback_slot(ipc, p), n, timeout_ms);
            if (r != 0) return r;
        }
        r = kiln_coll_ipc_barrier(ipc, timeout_ms);
        if (r != 0) return r;
    }
    return 0;
}

int kiln_coll_ipc_broadcast(kiln_coll_ipc *ipc,
                              uint64_t buf_va, void *buf_host,
                              uint64_t bytes, uint32_t root,
                              uint32_t timeout_ms) {
    if (!ipc || root >= ipc->world_size) return -EINVAL;
    uint64_t bounds[KILN_COLL_MAX_RANKS + 1u];
    for (uint32_t r = 0; r <= ipc->world_size; ++r) {
        bounds[r] = (r <= root) ? 0ULL : bytes;
    }
    return kiln_coll_ipc_allgather(ipc, buf_va, buf_host, bytes, bounds, timeout_ms);
}

int kiln_coll_ipc_alltoall_v(kiln_coll_ipc *ipc,
                               uint64_t send_va, const void *send_host,
                               const uint64_t *send_bytes,
                               uint64_t recv_va, void *recv_host,
                               const uint64_t *recv_bytes,
                               uint32_t timeout_ms) {
    if (!ipc || !send_bytes || !recv_bytes) return -EINVAL;
    uint32_t W = ipc->world_size;
    uint32_t me = ipc->rank;
    if (W == 0u || W > KILN_COLL_MAX_RANKS || me >= W) return -EINVAL;
    if (send_bytes[me] != recv_bytes[me]) return -EINVAL;

    uint64_t so[KILN_COLL_MAX_RANKS + 1u];
    uint64_t ro[KILN_COLL_MAX_RANKS + 1u];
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
        if (ipc->is_nvidia && send_va != 0ULL && recv_va != 0ULL &&
            (!send_host || !recv_host || !kiln_gpu_is_unified_memory(ipc->gpu))) {
            if (send_va != recv_va) {
                __atomic_thread_fence(__ATOMIC_SEQ_CST);
                int r = kiln_gpu_copy_va_async(ipc->gpu, recv_va, send_va, send_bytes[0]);
                if (r != 0) return r;
                return kiln_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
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
    int r = kiln_coll_ipc_barrier(ipc, timeout_ms);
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
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        r = kiln_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;

        /* Single-Stage 100% POSTED-WRITE (PUSH) Full-Mesh XGMI Fast Path:
         * Each rank pushes all W-1 outgoing peer slices directly into receivers' staging buffers
         * across all 7 XGMI links at ~350 GB/s wire speed -> 1 barrier -> local 5 TB/s HBM3E unpack! */
        uint64_t max_rcv_stg = 0ULL;
        uint64_t rcv_off[KILN_COLL_MAX_RANKS][KILN_COLL_MAX_RANKS];
        memset(rcv_off, 0, sizeof(rcv_off));
        for (uint32_t d = 0; d < W; ++d) {
            uint64_t cur = 0ULL;
            for (uint32_t s = 0; s < W; ++s) {
                if (s == d) continue;
                rcv_off[d][s] = cur;
                cur += (ipc->shm->send_bytes[s][d] + 15ULL) & ~15ULL;
            }
            if (cur > max_rcv_stg) max_rcv_stg = cur;
        }
        if (max_rcv_stg <= ipc->staging_bytes) {
            uint64_t g_src[KILN_COLL_MAX_RANKS], g_dst[KILN_COLL_MAX_RANKS], g_len[KILN_COLL_MAX_RANKS];
            uint32_t np = 0u;
            if (send_bytes[me] > 0ULL) {
                g_src[np] = send_va + so[me];
                g_dst[np] = recv_va + ro[me];
                g_len[np] = send_bytes[me];
                ++np;
            }
            for (uint32_t step = 1u; step < W; ++step) {
                uint32_t d = (me + step) % W;
                if (send_bytes[d] == 0ULL) continue;
                g_src[np] = send_va + so[d];
                g_dst[np] = ipc->peer_vas[d] + rcv_off[d][me];
                g_len[np] = send_bytes[d];
                ++np;
            }
            if (np > 0u) {
                r = ipc_gpu_gather_multi_async(ipc, np, g_src, g_dst, g_len);
                if (r != 0) return r;
                r = ipc_gpu_sync(ipc, timeout_ms);
                if (r != 0) return r;
            }
            r = kiln_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;

            np = 0u;
            for (uint32_t step = 1u; step < W; ++step) {
                uint32_t src = (me + W - step) % W;
                if (recv_bytes[src] == 0ULL) continue;
                g_src[np] = ipc->peer_vas[me] + rcv_off[me][src];
                g_dst[np] = recv_va + ro[src];
                g_len[np] = recv_bytes[src];
                ++np;
            }
            if (np > 0u) {
                r = ipc_gpu_gather_multi_async(ipc, np, g_src, g_dst, g_len);
                if (r != 0) return r;
                r = ipc_gpu_sync(ipc, timeout_ms);
                if (r != 0) return r;
            }
            r = kiln_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;
            return 0;
        }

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
                r = kiln_coll_ipc_barrier(ipc, timeout_ms);
                if (r != 0) return r;
                if (off < rlen) {
                    uint64_t n = (rlen - off < chunk) ? (rlen - off) : chunk;
                    r = ipc_gpu_copy_bytes_async(ipc, ipc->peer_vas[src],
                                                 recv_va + ro[src] + off, n);
                    if (r != 0) return r;
                    r = ipc_gpu_sync(ipc, timeout_ms);
                    if (r != 0) return r;
                }
                r = kiln_coll_ipc_barrier(ipc, timeout_ms);
                if (r != 0) return r;
            }
        }
        return 0;
    }

    int send_dma = (so[W] > 0ULL) && ipc_nv_use_dma(ipc, send_va, send_host);
    int recv_dma = (ro[W] > 0ULL) && ipc_nv_use_dma(ipc, recv_va, recv_host);
    if ((so[W] > 0ULL && !send_dma && !send_host) || (ro[W] > 0ULL && !recv_dma && !recv_host))
        return -EINVAL;
    if (ipc->gpu) {
        r = kiln_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
        if (r != 0) return r;
    }
    uint64_t chunk = ipc->fallback_chunk_bytes;
    if (send_bytes[me] > 0ULL) {
        if (send_dma && recv_dma) {
            uint64_t s0 = send_va + so[me];
            uint64_t r0 = recv_va + ro[me];
            if (s0 != r0) {
                if (s0 + send_bytes[me] <= r0 || r0 + send_bytes[me] <= s0) {
                    __atomic_thread_fence(__ATOMIC_SEQ_CST);
                    r = kiln_gpu_copy_va_async(ipc->gpu, r0, s0, send_bytes[me]);
                    if (r != 0) return r;
                    r = kiln_gpu_wait_idle(ipc->gpu, timeout_ms ? timeout_ms : 10000u);
                    if (r != 0) return r;
                } else {
                    for (uint64_t off = 0; off < send_bytes[me]; off += chunk) {
                        uint64_t n = (send_bytes[me] - off < chunk) ? (send_bytes[me] - off) : chunk;
                        r = ipc_stage_read(ipc, send_va, send_host, so[me] + off,
                                           ipc->nv_bounce_cpu, n, timeout_ms);
                        if (r != 0) return r;
                        r = ipc_stage_write(ipc, recv_va, recv_host, ro[me] + off,
                                            ipc->nv_bounce_cpu, n, timeout_ms);
                        if (r != 0) return r;
                    }
                }
            }
        } else if (send_dma || recv_dma) {
            for (uint64_t off = 0; off < send_bytes[me]; off += chunk) {
                uint64_t n = (send_bytes[me] - off < chunk) ? (send_bytes[me] - off) : chunk;
                r = ipc_stage_read(ipc, send_va, send_host, so[me] + off,
                                   ipc->nv_bounce_cpu, n, timeout_ms);
                if (r != 0) return r;
                r = ipc_stage_write(ipc, recv_va, recv_host, ro[me] + off,
                                    ipc->nv_bounce_cpu, n, timeout_ms);
                if (r != 0) return r;
            }
        } else {
            const unsigned char *sp = (const unsigned char *)send_host;
            unsigned char *rp = (unsigned char *)recv_host;
            memmove(rp + ro[me], sp + so[me], (size_t)send_bytes[me]);
        }
    }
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
                r = ipc_stage_read(ipc, send_va, send_host, so[dst] + off,
                                   ipc_fallback_slot(ipc, me), n, timeout_ms);
                if (r != 0) return r;
            }
            r = kiln_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;
            if (off < rlen) {
                uint64_t n = (rlen - off < chunk) ? (rlen - off) : chunk;
                r = ipc_stage_write(ipc, recv_va, recv_host, ro[src] + off,
                                    ipc_fallback_slot(ipc, src), n, timeout_ms);
                if (r != 0) return r;
            }
            r = kiln_coll_ipc_barrier(ipc, timeout_ms);
            if (r != 0) return r;
        }
    }
    return 0;
}
