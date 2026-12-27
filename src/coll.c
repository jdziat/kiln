/* SPDX-License-Identifier: MIT */
/* libkiln_coll: Direct GPU-to-GPU XGMI P2P collective primitives. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <kiln/coll.h>

#include <kiln/asm.h>
#include <kiln/codeobj.h>
#include <kiln/ir.h>
#include <kiln/uapi/kfd_ioctl.h>

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KILN_COLL_DEFAULT_STAGING (64ULL << 20) /* 64 MiB per rank */
#define KILN_COLL_TIMEOUT_MS      10000u

/* Kernarg layout for coll_reduce_f32 and coll_reduce_bf16 (112 bytes):
 *   offset  0..63 : uint64_t src_vas[8]
 *   offset 64..71 : uint64_t dst_va
 *   offset 72..75 : uint32_t count (elements or vec4/vec8 items)
 *   offset 76..79 : uint32_t world_size (1..8)
 *   offset 80..83 : float    scale (1.0f for SUM, 1.0f/world_size for MEAN)
 *   offset 84..87 : pad0
 *   offset 88..95 : uint64_t dst2_va (optional second output for RS+AG)
 *   offset 96..111: reserved
 */
struct coll_reduce_ka {
    uint64_t src_vas[KILN_COLL_MAX_RANKS];
    uint64_t dst_va;
    uint32_t count;
    uint32_t world_size;
    float    scale;
    uint32_t pad0;
    uint64_t dst2_va;
    uint64_t pad1[2];
};

static const char k_coll_reduce_f32_src[] =
    ".target gfx942\n"
    ".kernel coll_reduce_f32\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 12\n"
    "  .sgprs 40\n"
    "  .kernarg_size 112\n"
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

/* Full-mesh parallel multi-peer 128-bit F32 reduction (4 floats/lane). */
static const char k_coll_reduce_f32_vec4_src[] =
    ".target gfx942\n"
    ".kernel coll_reduce_f32_vec4\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 40\n"
    "  .sgprs 48\n"
    "  .kernarg_size 112\n"
    "  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x40\n"
    "  s_load_dword s8, s[0:1], 0x50\n"
    "  s_load_dwordx2 s[36:37], s[0:1], 0x58\n"
    "  s_waitcnt lgkmcnt(0)\n"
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
    "  s_branch .Lscale\n"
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
    "  s_or_b32 s38, s36, s37\n"
    "  s_cmp_eq_u32 s38, 0\n"
    "  s_cbranch_scc1 .Lwait\n"
    "  global_store_dwordx4 v2, v[4:7], s[36:37] nt\n"
    ".Lwait:\n"
    "  s_waitcnt vmcnt(0)\n"
    ".Ldone:\n"
    "  s_endpgm\n"
    ".end_kernel\n";

/* Full-mesh parallel multi-peer 128-bit BF16 reduction (8 BF16s/lane),
 * split into <= 4095 B chunks for strict ISO C11 -Woverlength-strings. */
static const char *const k_coll_reduce_bf16_vec8_parts[] = {
    ".target gfx942\n"
    ".kernel coll_reduce_bf16_vec8\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 48\n"
    "  .sgprs 48\n"
    "  .kernarg_size 112\n"
    "  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x40\n"
    "  s_load_dword s8, s[0:1], 0x50\n"
    "  s_load_dwordx2 s[36:37], s[0:1], 0x58\n"
    "  s_waitcnt lgkmcnt(0)\n"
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
#define C_BF16_ACC(r0, r1, r2, r3) \
    "  v_lshlrev_b32_e32 v44, 16, v" #r0 "\n  v_and_b32_e32 v45, s40, v" #r0 "\n" \
    "  v_add_f32_e32 v4, v4, v44\n            v_add_f32_e32 v5, v5, v45\n" \
    "  v_lshlrev_b32_e32 v44, 16, v" #r1 "\n  v_and_b32_e32 v45, s40, v" #r1 "\n" \
    "  v_add_f32_e32 v6, v6, v44\n            v_add_f32_e32 v7, v7, v45\n" \
    "  v_lshlrev_b32_e32 v44, 16, v" #r2 "\n  v_and_b32_e32 v45, s40, v" #r2 "\n" \
    "  v_add_f32_e32 v8, v8, v44\n            v_add_f32_e32 v9, v9, v45\n" \
    "  v_lshlrev_b32_e32 v44, 16, v" #r3 "\n  v_and_b32_e32 v45, s40, v" #r3 "\n" \
    "  v_add_f32_e32 v10, v10, v44\n          v_add_f32_e32 v11, v11, v45\n"
    C_BF16_ACC(12, 13, 14, 15)
    C_BF16_ACC(16, 17, 18, 19)
    C_BF16_ACC(20, 21, 22, 23)
    C_BF16_ACC(24, 25, 26, 27),
    C_BF16_ACC(28, 29, 30, 31)
    C_BF16_ACC(32, 33, 34, 35)
    C_BF16_ACC(36, 37, 38, 39)
    C_BF16_ACC(40, 41, 42, 43),
#undef C_BF16_ACC
    ".Lpack:\n"
    "  v_mul_f32_e32 v4, s8, v4\n   v_mul_f32_e32 v5, s8, v5\n"
    "  v_mul_f32_e32 v6, s8, v6\n   v_mul_f32_e32 v7, s8, v7\n"
    "  v_mul_f32_e32 v8, s8, v8\n   v_mul_f32_e32 v9, s8, v9\n"
    "  v_mul_f32_e32 v10, s8, v10\n v_mul_f32_e32 v11, s8, v11\n"
#define C_BF16_PACK(dst, lo, hi) \
    "  v_lshrrev_b32_e32 v44, 16, v" #lo "\n  v_and_b32_e32 v44, 1, v44\n" \
    "  v_add_u32_e32 v44, s41, v44\n          v_add_u32_e32 v44, v" #lo ", v44\n" \
    "  v_lshrrev_b32_e32 v45, 16, v" #hi "\n  v_and_b32_e32 v45, 1, v45\n" \
    "  v_add_u32_e32 v45, s41, v45\n          v_add_u32_e32 v45, v" #hi ", v45\n" \
    "  v_perm_b32 v" #dst ", v45, v44, s42\n"
    C_BF16_PACK(12, 4, 5)
    C_BF16_PACK(13, 6, 7)
    C_BF16_PACK(14, 8, 9)
    C_BF16_PACK(15, 10, 11)
#undef C_BF16_PACK
    "  global_store_dwordx4 v2, v[12:15], s[4:5] nt\n"
    "  s_or_b32 s38, s36, s37\n"
    "  s_cmp_eq_u32 s38, 0\n"
    "  s_cbranch_scc1 .Lwait\n"
    "  global_store_dwordx4 v2, v[12:15], s[36:37] nt\n"
    ".Lwait:\n"
    "  s_waitcnt vmcnt(0)\n"
    ".Ldone:\n"
    "  s_endpgm\n"
    ".end_kernel\n",
    NULL
};

static char *coll_join_parts(const char *const *parts) {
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

static const char k_coll_reduce_bf16_src[] =
    ".target gfx942\n"
    ".kernel coll_reduce_bf16\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 12\n"
    "  .sgprs 40\n"
    "  .kernarg_size 112\n"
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

/* NVIDIA Blackwell (sm_121a) PTX 8.8 deterministic rank-order F32 reduction.
 * Uses the exact same 112-byte struct coll_reduce_ka layout as CDNA3. */
static const char k_coll_nv_reduce_f32_ptx[] =
    ".version 8.8\n"
    ".target sm_121a\n"
    ".address_size 64\n\n"
    ".visible .entry coll_reduce_f32(.param .align 8 .b8 ka[112])\n"
    ".maxntid 256, 1, 1\n"
    "{\n"
    "    .reg .pred %p<4>;\n"
    "    .reg .u32 %r<8>;\n"
    "    .reg .u64 %rd<10>;\n"
    "    .reg .f32 %f<4>;\n"
    "    ld.param.u64 %rd0, [ka+64];\n"   /* dst_va */
    "    ld.param.u32 %r0,  [ka+72];\n"   /* count */
    "    ld.param.u32 %r1,  [ka+76];\n"   /* world_size */
    "    ld.param.f32 %f0,  [ka+80];\n"   /* scale */
    "    ld.param.u64 %rd1, [ka+88];\n"   /* dst2_va */
    "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 8;\n"
    "    mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
    "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
    "    mul.wide.u32 %rd2, %r2, 4;\n"
    "    mov.f32 %f1, 0F00000000;\n"
    "    ld.param.u64 %rd3, [ka+0];\n"
    "    setp.gt.u32 %p1, %r1, 0; @!%p1 bra $Lscale;\n"
    "    add.u64 %rd4, %rd3, %rd2; ld.global.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 1; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+8];  add.u64 %rd4, %rd3, %rd2; ld.global.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 2; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+16]; add.u64 %rd4, %rd3, %rd2; ld.global.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 3; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+24]; add.u64 %rd4, %rd3, %rd2; ld.global.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 4; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+32]; add.u64 %rd4, %rd3, %rd2; ld.global.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 5; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+40]; add.u64 %rd4, %rd3, %rd2; ld.global.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 6; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+48]; add.u64 %rd4, %rd3, %rd2; ld.global.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 7; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+56]; add.u64 %rd4, %rd3, %rd2; ld.global.f32 %f2, [%rd4]; add.f32 %f1, %f1, %f2;\n"
    "$Lscale:\n"
    "    mul.f32 %f1, %f1, %f0;\n"
    "    add.u64 %rd5, %rd0, %rd2; st.global.f32 [%rd5], %f1;\n"
    "    setp.eq.u64 %p2, %rd1, 0; @%p2 bra $Ldone;\n"
    "    add.u64 %rd6, %rd1, %rd2; st.global.f32 [%rd6], %f1;\n"
    "$Ldone:\n"
    "    ret;\n"
    "}\n";

/* NVIDIA Blackwell (sm_121a) PTX 8.8 128-bit vectorized (4x f32/lane) reduction
 * for full PCIe Gen5 / NVLink P2P burst efficiency across multi-GPU Blackwell. */
static const char k_coll_nv_reduce_f32_vec4_ptx[] =
    ".version 8.8\n"
    ".target sm_121a\n"
    ".address_size 64\n\n"
    ".visible .entry coll_reduce_f32_vec4(.param .align 8 .b8 ka[112])\n"
    ".maxntid 256, 1, 1\n"
    "{\n"
    "    .reg .pred %p<4>;\n"
    "    .reg .u32 %r<8>;\n"
    "    .reg .u64 %rd<10>;\n"
    "    .reg .f32 %f<10>;\n"
    "    ld.param.u64 %rd0, [ka+64];\n"   /* dst_va */
    "    ld.param.u32 %r0,  [ka+72];\n"   /* count (in vec4 items) */
    "    ld.param.u32 %r1,  [ka+76];\n"   /* world_size */
    "    ld.param.f32 %f0,  [ka+80];\n"   /* scale */
    "    ld.param.u64 %rd1, [ka+88];\n"   /* dst2_va */
    "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 8;\n"
    "    mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
    "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
    "    mul.wide.u32 %rd2, %r2, 16;\n"
    "    mov.f32 %f1, 0F00000000; mov.f32 %f2, 0F00000000;\n"
    "    mov.f32 %f3, 0F00000000; mov.f32 %f4, 0F00000000;\n"
    "    setp.gt.u32 %p1, %r1, 0; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+0];  add.u64 %rd4, %rd3, %rd2; ld.global.cs.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "    setp.gt.u32 %p1, %r1, 1; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+8];  add.u64 %rd4, %rd3, %rd2; ld.global.cs.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "    setp.gt.u32 %p1, %r1, 2; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+16]; add.u64 %rd4, %rd3, %rd2; ld.global.cs.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "    setp.gt.u32 %p1, %r1, 3; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+24]; add.u64 %rd4, %rd3, %rd2; ld.global.cs.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "    setp.gt.u32 %p1, %r1, 4; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+32]; add.u64 %rd4, %rd3, %rd2; ld.global.cs.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "    setp.gt.u32 %p1, %r1, 5; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+40]; add.u64 %rd4, %rd3, %rd2; ld.global.cs.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "    setp.gt.u32 %p1, %r1, 6; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+48]; add.u64 %rd4, %rd3, %rd2; ld.global.cs.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "    setp.gt.u32 %p1, %r1, 7; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+56]; add.u64 %rd4, %rd3, %rd2; ld.global.cs.v4.f32 {%f5,%f6,%f7,%f8}, [%rd4]; add.f32 %f1,%f1,%f5; add.f32 %f2,%f2,%f6; add.f32 %f3,%f3,%f7; add.f32 %f4,%f4,%f8;\n"
    "$Lscale:\n"
    "    mul.f32 %f1, %f1, %f0; mul.f32 %f2, %f2, %f0;\n"
    "    mul.f32 %f3, %f3, %f0; mul.f32 %f4, %f4, %f0;\n"
    "    add.u64 %rd5, %rd0, %rd2; st.global.cs.v4.f32 [%rd5], {%f1,%f2,%f3,%f4};\n"
    "    setp.eq.u64 %p2, %rd1, 0; @%p2 bra $Ldone;\n"
    "    add.u64 %rd6, %rd1, %rd2; st.global.cs.v4.f32 [%rd6], {%f1,%f2,%f3,%f4};\n"
    "$Ldone:\n"
    "    ret;\n"
    "}\n";

/* NVIDIA Blackwell (sm_121a) PTX 8.8 deterministic rank-order BF16 reduction. */
static const char k_coll_nv_reduce_bf16_ptx[] =
    ".version 8.8\n"
    ".target sm_121a\n"
    ".address_size 64\n\n"
    ".visible .entry coll_reduce_bf16(.param .align 8 .b8 ka[112])\n"
    ".maxntid 256, 1, 1\n"
    "{\n"
    "    .reg .pred %p<4>;\n"
    "    .reg .b16 %h<2>;\n"
    "    .reg .u32 %r<8>;\n"
    "    .reg .u64 %rd<10>;\n"
    "    .reg .f32 %f<4>;\n"
    "    ld.param.u64 %rd0, [ka+64];\n"
    "    ld.param.u32 %r0,  [ka+72];\n"
    "    ld.param.u32 %r1,  [ka+76];\n"
    "    ld.param.f32 %f0,  [ka+80];\n"
    "    ld.param.u64 %rd1, [ka+88];\n"
    "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 8;\n"
    "    mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
    "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
    "    mul.wide.u32 %rd2, %r2, 2;\n"
    "    mov.f32 %f1, 0F00000000;\n"
    "    setp.gt.u32 %p1, %r1, 0; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+0];  add.u64 %rd4, %rd3, %rd2; ld.global.u16 %h0, [%rd4]; cvt.u32.u16 %r4, %h0; shl.b32 %r4, %r4, 16; mov.b32 %f2, %r4; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 1; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+8];  add.u64 %rd4, %rd3, %rd2; ld.global.u16 %h0, [%rd4]; cvt.u32.u16 %r4, %h0; shl.b32 %r4, %r4, 16; mov.b32 %f2, %r4; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 2; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+16]; add.u64 %rd4, %rd3, %rd2; ld.global.u16 %h0, [%rd4]; cvt.u32.u16 %r4, %h0; shl.b32 %r4, %r4, 16; mov.b32 %f2, %r4; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 3; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+24]; add.u64 %rd4, %rd3, %rd2; ld.global.u16 %h0, [%rd4]; cvt.u32.u16 %r4, %h0; shl.b32 %r4, %r4, 16; mov.b32 %f2, %r4; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 4; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+32]; add.u64 %rd4, %rd3, %rd2; ld.global.u16 %h0, [%rd4]; cvt.u32.u16 %r4, %h0; shl.b32 %r4, %r4, 16; mov.b32 %f2, %r4; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 5; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+40]; add.u64 %rd4, %rd3, %rd2; ld.global.u16 %h0, [%rd4]; cvt.u32.u16 %r4, %h0; shl.b32 %r4, %r4, 16; mov.b32 %f2, %r4; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 6; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+48]; add.u64 %rd4, %rd3, %rd2; ld.global.u16 %h0, [%rd4]; cvt.u32.u16 %r4, %h0; shl.b32 %r4, %r4, 16; mov.b32 %f2, %r4; add.f32 %f1, %f1, %f2;\n"
    "    setp.gt.u32 %p1, %r1, 7; @!%p1 bra $Lscale;\n"
    "    ld.param.u64 %rd3, [ka+56]; add.u64 %rd4, %rd3, %rd2; ld.global.u16 %h0, [%rd4]; cvt.u32.u16 %r4, %h0; shl.b32 %r4, %r4, 16; mov.b32 %f2, %r4; add.f32 %f1, %f1, %f2;\n"
    "$Lscale:\n"
    "    mul.f32 %f1, %f1, %f0;\n"
    "    cvt.rn.bf16.f32 %h1, %f1;\n"
    "    add.u64 %rd5, %rd0, %rd2; st.global.u16 [%rd5], %h1;\n"
    "    setp.eq.u64 %p2, %rd1, 0; @%p2 bra $Ldone;\n"
    "    add.u64 %rd6, %rd1, %rd2; st.global.u16 [%rd6], %h1;\n"
    "$Ldone:\n"
    "    ret;\n"
    "}\n";

struct kiln_coll_group {
    uint32_t world_size;
    int is_nvidia;
    kiln_gpu *gpus[KILN_COLL_MAX_RANKS];
    kiln_kfd *kfds[KILN_COLL_MAX_RANKS];
    kiln_kfd_queue *sdma_q[KILN_COLL_MAX_RANKS];
    kiln_kfd_buffer *staging[KILN_COLL_MAX_RANKS];
    kiln_gpu_buffer *nv_staging[KILN_COLL_MAX_RANKS];
    kiln_gpu_code_object *co_f32[KILN_COLL_MAX_RANKS];
    kiln_gpu_code_object *co_f32_vec4[KILN_COLL_MAX_RANKS];
    kiln_gpu_code_object *co_bf16[KILN_COLL_MAX_RANKS];
    kiln_gpu_code_object *co_bf16_vec8[KILN_COLL_MAX_RANKS];
    uint64_t staging_bytes;
    uint64_t hive_id;
    uint32_t min_link_bw_mb_s;
    int p2p_mapped;
    int xgmi_full_mesh;
    int using_xgmi_queues;
    int using_gpu_reduce;
};

struct kiln_coll_buffer {
    kiln_coll_group *group;
    uint32_t owner_rank;
    kiln_kfd_buffer *bo;
    kiln_gpu_buffer *nv_bo;
};

static int verify_one_ptx_kernel(const char *src, uint32_t *hazards_out) {
    struct kiln_ptx_finding findings[16];
    size_t nf = 0;
    int vr = kiln_ptx_validate(src, "sm_121a", findings, 16, &nf);
    if (vr != 0) return vr;
    if (hazards_out) *hazards_out += (uint32_t)nf;
    return nf == 0 ? 0 : -EINVAL;
}

static int verify_one_kernel(const char *src, uint32_t *hazards_out) {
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

int kiln_coll_verify_kernels(uint32_t *out_kernel_count, uint32_t *out_hazard_count) {
    uint32_t hz = 0;
    uint32_t ipc_k = 0, ipc_hz = 0;
    int r0 = verify_one_kernel(k_coll_reduce_f32_src, &hz);
    int r1 = verify_one_kernel(k_coll_reduce_f32_vec4_src, &hz);
    int r2 = verify_one_kernel(k_coll_reduce_bf16_src, &hz);
    char *bf16_v8_src = coll_join_parts(k_coll_reduce_bf16_vec8_parts);
    int r3 = bf16_v8_src ? verify_one_kernel(bf16_v8_src, &hz) : -ENOMEM;
    free(bf16_v8_src);
    int r4 = kiln_coll_ipc_verify_kernels_internal(&ipc_k, &ipc_hz);
    int r5 = verify_one_ptx_kernel(k_coll_nv_reduce_f32_ptx, &hz);
    int r6 = verify_one_ptx_kernel(k_coll_nv_reduce_f32_vec4_ptx, &hz);
    int r7 = verify_one_ptx_kernel(k_coll_nv_reduce_bf16_ptx, &hz);
    hz += ipc_hz;
    if (out_kernel_count) *out_kernel_count = 7u + ipc_k;
    if (out_hazard_count) *out_hazard_count = hz;
    if (r0 != 0) return r0;
    if (r1 != 0) return r1;
    if (r2 != 0) return r2;
    if (r3 != 0) return r3;
    if (r4 != 0) return r4;
    if (r5 != 0) return r5;
    if (r6 != 0) return r6;
    if (r7 != 0) return r7;
    return hz == 0 ? 0 : -EINVAL;
}

static int compile_and_load(kiln_gpu *gpu, const char *src,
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

int kiln_coll_group_create(kiln_gpu *const *gpus, uint32_t world_size,
                             uint64_t staging_bytes, kiln_coll_group **out) {
    if (!gpus || !out || world_size == 0 || world_size > KILN_COLL_MAX_RANKS)
        return -EINVAL;
    *out = NULL;
    for (uint32_t i = 0; i < world_size; ++i) {
        if (!gpus[i]) return -EINVAL;
    }

    if (staging_bytes == 0) staging_bytes = KILN_COLL_DEFAULT_STAGING;
    staging_bytes = (staging_bytes + 4095ULL) & ~4095ULL;
    if (staging_bytes > (256ULL << 20)) staging_bytes = 256ULL << 20;

    kiln_coll_group *g = calloc(1, sizeof(*g));
    if (!g) return -ENOMEM;
    g->world_size = world_size;
    g->staging_bytes = staging_bytes;

    int all_nvidia = 1;
    for (uint32_t i = 0; i < world_size; ++i) {
        g->gpus[i] = gpus[i];
        if (kiln_gpu_vendor(gpus[i]) != KILN_GPU_VENDOR_NVIDIA) all_nvidia = 0;
    }

    if (all_nvidia) {
        g->is_nvidia = 1;

        /* Enable pairwise UVM PCIe/NVLink P2P access across all NVIDIA GPUs. */
        int p2p_mesh = (world_size > 1u) ? 1 : 0;
        for (uint32_t i = 0; i < world_size; ++i) {
            for (uint32_t j = i + 1u; j < world_size; ++j) {
                if (kiln_gpu_enable_peer_access(gpus[i], gpus[j]) != 0) {
                    p2p_mesh = 0;
                }
            }
        }
        g->xgmi_full_mesh = p2p_mesh;

        /* Allocate per-rank staging buffers in VRAM (if P2P mesh active) and
         * peer-map across all peer GPUs at the same unified 64-bit VA. If VRAM
         * P2P is blocked by PCIe ACS/IOMMU, fall back transparently to pinned
         * coherent system-memory staging mapped into ALL GPUs' VASpaces! */
        int mapped_all = 1;
        enum kiln_gpu_heap stg_heap = (world_size == 1u || p2p_mesh)
                                          ? KILN_GPU_HEAP_VRAM
                                          : KILN_GPU_HEAP_GTT;
        for (uint32_t i = 0; i < world_size; ++i) {
            int r = kiln_gpu_buffer_alloc(gpus[i], staging_bytes, stg_heap, &g->nv_staging[i]);
            if (r != 0 && stg_heap == KILN_GPU_HEAP_VRAM) {
                stg_heap = KILN_GPU_HEAP_GTT;
                r = kiln_gpu_buffer_alloc(gpus[i], staging_bytes, stg_heap, &g->nv_staging[i]);
            }
            if (r != 0) {
                kiln_coll_group_destroy(g);
                return r;
            }
        }
        for (uint32_t i = 0; i < world_size && mapped_all; ++i) {
            for (uint32_t j = 0; j < world_size; ++j) {
                if (i == j) continue;
                if (kiln_gpu_buffer_map_peer(g->nv_staging[i], gpus[j]) != 0) {
                    mapped_all = 0;
                    break;
                }
            }
        }
        if (!mapped_all && stg_heap == KILN_GPU_HEAP_VRAM) {
            /* Retry with coherent GTT staging mapped across all peer GPUs */
            g->xgmi_full_mesh = 0;
            for (uint32_t i = 0; i < world_size; ++i) {
                if (g->nv_staging[i]) { kiln_gpu_buffer_free(g->nv_staging[i]); g->nv_staging[i] = NULL; }
                int r = kiln_gpu_buffer_alloc(gpus[i], staging_bytes, KILN_GPU_HEAP_GTT, &g->nv_staging[i]);
                if (r != 0) { kiln_coll_group_destroy(g); return r; }
            }
            mapped_all = 1;
            for (uint32_t i = 0; i < world_size && mapped_all; ++i) {
                for (uint32_t j = 0; j < world_size; ++j) {
                    if (i == j) continue;
                    if (kiln_gpu_buffer_map_peer(g->nv_staging[i], gpus[j]) != 0) {
                        mapped_all = 0;
                        break;
                    }
                }
            }
        }

        /* Load Blackwell PTX reduction kernels onto every GPU in the group. */
        int loaded = 1;
        for (uint32_t i = 0; i < world_size; ++i) {
            if (kiln_gpu_code_object_load(gpus[i], k_coll_nv_reduce_f32_ptx,
                                          (uint64_t)strlen(k_coll_nv_reduce_f32_ptx),
                                          &g->co_f32[i]) != 0 ||
                kiln_gpu_code_object_load(gpus[i], k_coll_nv_reduce_f32_vec4_ptx,
                                          (uint64_t)strlen(k_coll_nv_reduce_f32_vec4_ptx),
                                          &g->co_f32_vec4[i]) != 0 ||
                kiln_gpu_code_object_load(gpus[i], k_coll_nv_reduce_bf16_ptx,
                                          (uint64_t)strlen(k_coll_nv_reduce_bf16_ptx),
                                          &g->co_bf16[i]) != 0) {
                loaded = 0;
                break;
            }
        }
        g->p2p_mapped = mapped_all;
        g->using_gpu_reduce = (loaded && mapped_all) ? 1 : 0;
        *out = g;
        return 0;
    }

    for (uint32_t i = 0; i < world_size; ++i) {
        int r = kiln_kfd_open(NULL, kiln_gpu_fd(gpus[i]), &g->kfds[i]);
        if (r != 0) {
            kiln_coll_group_destroy(g);
            return r;
        }
    }

    /* Check XGMI topology across all distinct rank pairs. */
    g->hive_id = kiln_kfd_hive_id(g->kfds[0]);
    g->xgmi_full_mesh = (world_size > 1) ? 1 : 0;
    g->min_link_bw_mb_s = 0;
    for (uint32_t i = 0; i < world_size; ++i) {
        for (uint32_t j = 0; j < world_size; ++j) {
            if (i == j) continue;
            uint32_t bw = 0;
            int has = kiln_kfd_has_xgmi_peer(g->kfds[i], g->kfds[j], &bw);
            if (has <= 0) {
                g->xgmi_full_mesh = 0;
            } else if (bw > 0 && (g->min_link_bw_mb_s == 0 || bw < g->min_link_bw_mb_s)) {
                g->min_link_bw_mb_s = bw;
            }
        }
    }

    /* Allocate per-rank HBM staging buffers and peer-map across all ranks. */
    int all_vram = 1;
    for (uint32_t i = 0; i < world_size; ++i) {
        int r = kiln_kfd_buffer_alloc_vram(g->kfds[i], staging_bytes, &g->staging[i]);
        if (r != 0) {
            all_vram = 0;
            r = kiln_kfd_buffer_alloc(g->kfds[i], staging_bytes, &g->staging[i]);
            if (r != 0) {
                kiln_coll_group_destroy(g);
                return r;
            }
        }
    }

    g->p2p_mapped = (world_size == 1) ? 1 : all_vram;
    if (world_size > 1 && all_vram) {
        for (uint32_t i = 0; i < world_size && g->p2p_mapped; ++i) {
            for (uint32_t j = 0; j < world_size; ++j) {
                if (i == j) continue;
                if (kiln_kfd_buffer_map_peer(g->staging[i], g->kfds[j]) != 0) {
                    g->p2p_mapped = 0;
                    break;
                }
            }
        }
    }

    /* Create SDMA_XGMI (preferred) or SDMA queue per rank. */
    g->using_xgmi_queues = 1;
    for (uint32_t i = 0; i < world_size; ++i) {
        int r = kiln_kfd_queue_create_type(g->kfds[i], KFD_IOC_QUEUE_TYPE_SDMA_XGMI,
                                             1024u, &g->sdma_q[i]);
        if (r != 0) {
            g->using_xgmi_queues = 0;
            r = kiln_kfd_queue_create_type(g->kfds[i], KFD_IOC_QUEUE_TYPE_SDMA,
                                             1024u, &g->sdma_q[i]);
            if (r != 0) {
                kiln_coll_group_destroy(g);
                return r;
            }
        }
    }

    /* Load CDNA3 (gfx942) peer-load reduction kernels when all GPUs are gfx942. */
    int all_gfx942 = 1;
    for (uint32_t i = 0; i < world_size; ++i) {
        if (kiln_kfd_gfx_version(g->kfds[i]) != 90402u) {
            all_gfx942 = 0;
            break;
        }
    }
    if (all_gfx942 && g->p2p_mapped) {
        char *bf16_v8_src = coll_join_parts(k_coll_reduce_bf16_vec8_parts);
        g->using_gpu_reduce = (bf16_v8_src != NULL) ? 1 : 0;
        for (uint32_t i = 0; i < world_size && g->using_gpu_reduce; ++i) {
            if (compile_and_load(g->gpus[i], k_coll_reduce_f32_src, &g->co_f32[i]) != 0 ||
                compile_and_load(g->gpus[i], k_coll_reduce_f32_vec4_src, &g->co_f32_vec4[i]) != 0 ||
                compile_and_load(g->gpus[i], k_coll_reduce_bf16_src, &g->co_bf16[i]) != 0 ||
                compile_and_load(g->gpus[i], bf16_v8_src, &g->co_bf16_vec8[i]) != 0) {
                g->using_gpu_reduce = 0;
                break;
            }
        }
        free(bf16_v8_src);
    }

    *out = g;
    return 0;
}

void kiln_coll_group_destroy(kiln_coll_group *g) {
    if (!g) return;
    for (uint32_t i = 0; i < g->world_size; ++i) {
        if (g->co_f32[i]) kiln_gpu_code_object_free(g->co_f32[i]);
        if (g->co_f32_vec4[i]) kiln_gpu_code_object_free(g->co_f32_vec4[i]);
        if (g->co_bf16[i]) kiln_gpu_code_object_free(g->co_bf16[i]);
        if (g->co_bf16_vec8[i]) kiln_gpu_code_object_free(g->co_bf16_vec8[i]);
        if (g->sdma_q[i]) kiln_kfd_queue_destroy(g->sdma_q[i]);
        if (g->staging[i]) kiln_kfd_buffer_free(g->staging[i]);
        if (g->nv_staging[i]) kiln_gpu_buffer_free(g->nv_staging[i]);
        if (g->kfds[i]) kiln_kfd_close(g->kfds[i]);
    }
    free(g);
}

int kiln_coll_group_info(const kiln_coll_group *g, struct kiln_coll_info *out) {
    if (!g || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->world_size = g->world_size;
    out->xgmi_full_mesh = (uint32_t)g->xgmi_full_mesh;
    out->min_link_bw_mb_s = g->min_link_bw_mb_s;
    out->using_xgmi_queues = (uint32_t)g->using_xgmi_queues;
    out->using_gpu_reduce = (uint32_t)g->using_gpu_reduce;
    out->staging_bytes = g->staging_bytes;
    out->hive_id = g->hive_id;
    return 0;
}

int kiln_coll_buffer_alloc(kiln_coll_group *g, uint32_t rank,
                             uint64_t bytes, kiln_coll_buffer **out) {
    if (!g || !out || rank >= g->world_size || bytes == 0) return -EINVAL;
    *out = NULL;
    kiln_coll_buffer *b = calloc(1, sizeof(*b));
    if (!b) return -ENOMEM;
    if (g->is_nvidia) {
        enum kiln_gpu_heap h = g->xgmi_full_mesh ? KILN_GPU_HEAP_VRAM : KILN_GPU_HEAP_GTT;
        int r = kiln_gpu_buffer_alloc(g->gpus[rank], bytes, h, &b->nv_bo);
        if (r != 0 && h == KILN_GPU_HEAP_VRAM) {
            h = KILN_GPU_HEAP_GTT;
            r = kiln_gpu_buffer_alloc(g->gpus[rank], bytes, h, &b->nv_bo);
        }
        if (r != 0) { free(b); return r; }
        for (uint32_t peer = 0; peer < g->world_size; ++peer) {
            if (peer == rank) continue;
            r = kiln_gpu_buffer_map_peer(b->nv_bo, g->gpus[peer]);
            if (r != 0 && h == KILN_GPU_HEAP_VRAM) {
                /* Retry in coherent GTT so peer mapping succeeds even under PCIe ACS */
                kiln_gpu_buffer_free(b->nv_bo);
                h = KILN_GPU_HEAP_GTT;
                r = kiln_gpu_buffer_alloc(g->gpus[rank], bytes, h, &b->nv_bo);
                if (r != 0) { free(b); return r; }
                peer = UINT32_MAX; /* restart loop from 0 */
                continue;
            }
            if (r != 0) {
                kiln_gpu_buffer_free(b->nv_bo);
                free(b);
                return r;
            }
        }
        b->group = g;
        b->owner_rank = rank;
        *out = b;
        return 0;
    }
    int r = kiln_kfd_buffer_alloc_vram(g->kfds[rank], bytes, &b->bo);
    if (r != 0) r = kiln_kfd_buffer_alloc(g->kfds[rank], bytes, &b->bo);
    if (r != 0) {
        free(b);
        return r;
    }
    for (uint32_t peer = 0; peer < g->world_size; ++peer) {
        if (peer == rank) continue;
        r = kiln_kfd_buffer_map_peer(b->bo, g->kfds[peer]);
        if (r != 0) {
            kiln_kfd_buffer_free(b->bo);
            free(b);
            return r;
        }
    }
    b->group = g;
    b->owner_rank = rank;
    *out = b;
    return 0;
}

void kiln_coll_buffer_free(kiln_coll_buffer *b) {
    if (!b) return;
    if (b->bo) kiln_kfd_buffer_free(b->bo);
    if (b->nv_bo) kiln_gpu_buffer_free(b->nv_bo);
    free(b);
}

uint64_t kiln_coll_buffer_address(const kiln_coll_buffer *b) {
    if (!b) return 0ULL;
    if (b->bo) return kiln_kfd_buffer_address(b->bo);
    return b->nv_bo ? kiln_gpu_buffer_address(b->nv_bo) : 0ULL;
}

void *kiln_coll_buffer_map(kiln_coll_buffer *b) {
    if (!b) return NULL;
    if (b->bo) return kiln_kfd_buffer_map(b->bo);
    if (b->nv_bo) {
        void *p = NULL;
        return (kiln_gpu_buffer_map(b->nv_bo, &p) == 0) ? p : NULL;
    }
    return NULL;
}

uint64_t kiln_coll_buffer_size(const kiln_coll_buffer *b) {
    if (!b) return 0ULL;
    if (b->bo) return kiln_kfd_buffer_size(b->bo);
    return b->nv_bo ? kiln_gpu_buffer_size(b->nv_bo) : 0ULL;
}

static uint64_t coll_staging_va(const kiln_coll_group *g, uint32_t rank) {
    if (g->is_nvidia) return kiln_gpu_buffer_address(g->nv_staging[rank]);
    return kiln_kfd_buffer_address(g->staging[rank]);
}

static int coll_dma_copy_async(kiln_coll_group *g, uint32_t rank,
                               uint64_t src_va, uint64_t dst_va, uint32_t bytes) {
    if (g->is_nvidia) return kiln_gpu_copy_va_async(g->gpus[rank], dst_va, src_va, bytes);
    return kiln_kfd_sdma_copy_async(g->sdma_q[rank], src_va, dst_va, bytes);
}

static int wait_all_sdma(kiln_coll_group *g) {
    if (g->is_nvidia) {
        for (uint32_t i = 0; i < g->world_size; ++i) {
            int r = kiln_gpu_wait_idle(g->gpus[i], KILN_COLL_TIMEOUT_MS);
            if (r != 0) return r;
        }
        return 0;
    }
    for (uint32_t i = 0; i < g->world_size; ++i) {
        int r = kiln_kfd_sdma_wait_idle(g->sdma_q[i], KILN_COLL_TIMEOUT_MS);
        if (r != 0) return r;
    }
    return 0;
}

static int wait_all_gpu(kiln_coll_group *g) {
    for (uint32_t i = 0; i < g->world_size; ++i) {
        int r = kiln_gpu_wait_idle(g->gpus[i], KILN_COLL_TIMEOUT_MS);
        if (r != 0) return r;
    }
    return 0;
}

static uint16_t f32_to_bf16_rn_local(float f) {
    union { float f; uint32_t u; } c;
    c.f = f;
    if ((c.u & 0x7fffffffu) > 0x7f800000u) return (uint16_t)((c.u >> 16) | 64u);
    c.u += 0x7fffu + ((c.u >> 16) & 1u);
    return (uint16_t)(c.u >> 16);
}

static float bf16_to_f32_local(uint16_t h) {
    union { float f; uint32_t u; } c;
    c.u = (uint32_t)h << 16;
    return c.f;
}

static int launch_gpu_reduce_ex(kiln_coll_group *g, uint32_t rank, int is_bf16,
                                const uint64_t *src_vas, uint32_t src_count,
                                uint64_t dst_va, uint64_t dst2_va,
                                uint32_t count, float scale, int barrier) {
    struct coll_reduce_ka ka;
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
    int use_vec4 = (!is_bf16 && aligned16 && ((count & 3u) == 0u) && g->co_f32_vec4[rank] != NULL);
    int use_vec8 = ( is_bf16 && aligned16 && ((count & 7u) == 0u) && g->co_bf16_vec8[rank] != NULL);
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
    kiln_gpu_code_object *co = is_bf16 ? (use_vec8 ? g->co_bf16_vec8[rank] : g->co_bf16[rank])
                                       : (use_vec4 ? g->co_f32_vec4[rank] : g->co_f32[rank]);
    return kiln_gpu_launch_kernel_async(g->gpus[rank], co, &k, barrier);
}

static int launch_gpu_reduce(kiln_coll_group *g, uint32_t rank, int is_bf16,
                             const uint64_t *src_vas, uint64_t dst_va,
                             uint32_t count, float scale) {
    return launch_gpu_reduce_ex(g, rank, is_bf16, src_vas, g->world_size, dst_va, 0ULL, count, scale, 1);
}

static int launch_gpu_copy_dwords_ex(kiln_coll_group *g, uint32_t rank,
                                     uint64_t src_va, uint64_t dst_va, uint32_t dwords, int barrier) {
    return launch_gpu_reduce_ex(g, rank, 0, &src_va, 1u, dst_va, 0ULL, dwords, 1.0f, barrier);
}

static int launch_gpu_copy_dwords(kiln_coll_group *g, uint32_t rank,
                                  uint64_t src_va, uint64_t dst_va, uint32_t dwords) {
    return launch_gpu_copy_dwords_ex(g, rank, src_va, dst_va, dwords, 1);
}

static void coll_partition_shards(uint64_t n, uint32_t W, uint64_t vec_elems,
                                  uint64_t sb[KILN_COLL_MAX_RANKS + 1u]) {
    uint64_t n_vec = n / vec_elems;
    for (uint32_t k = 0; k <= W; ++k) {
        sb[k] = ((n_vec * (uint64_t)k) / (uint64_t)W) * vec_elems;
    }
    sb[W] = n;
}

/* Chunked double-buffered pipelined Ring Reduce-Scatter + AllGather for
 * multi-GPU NVIDIA UVM P2P (world_size >= 2, payloads >= 1 MiB).
 *
 * Stage 1 pushes local shards into peer staging via posted Copy Engine P2P
 * writes (src=local buf -> dst=peer staging), Stage 2 executes 100% local
 * GDDR7 VRAM reductions on compute_ch, and Stage 3 pulls reduced peer shards
 * from peer staging into local buffers on copy_ch. */
static int coll_nv_allreduce_pipelined(kiln_coll_group *g,
                                       kiln_gpu_buffer *const *bufs,
                                       uint64_t count, int is_bf16,
                                       float scale) {
    const uint32_t W = g->world_size;
    const uint64_t elem_bytes = is_bf16 ? sizeof(uint16_t) : sizeof(float);
    const uint64_t vec_elems = is_bf16 ? 8ULL : 4ULL;
    const uint64_t total_bytes = count * elem_bytes;
    const uint64_t align = (uint64_t)W * 16ULL;

    /* Each rank's staging buffer holds 2 slots (double-buffered). Each slot has
     * W shards: (W - 1) incoming peer shards for Reduce-Scatter + 1 outgoing
     * reduced shard for AllGather (or W-1 incoming AllGather shards -> 2*W-2,
     * simpler: W incoming RS + 1 TX + (W-1) AG = 2*W shards per slot, or
     * reuse rx slots since Stage 3 reads chunk t-2 after Stage 2 wrote t-1). */
    const uint64_t slot_bytes = (g->staging_bytes / 2ULL) & ~15ULL;
    const uint64_t shards_per_slot = (uint64_t)W; /* [0..W-2]=RS rx from peers, [W-1]=reduced tx */
    if (slot_bytes <= shards_per_slot * 64ULL) return -EAGAIN;
    uint64_t max_shard_bytes = ((slot_bytes / shards_per_slot) - 64ULL) & ~15ULL;
    uint64_t max_chunk_bytes = (max_shard_bytes * (uint64_t)W) & ~(align - 1ULL);
    if (max_chunk_bytes < align) return -EAGAIN;

    uint64_t target_bytes = 4ULL << 20;
    if (total_bytes / 4ULL < target_bytes) target_bytes = total_bytes / 4ULL;
    if (target_bytes < (512ULL << 10)) target_bytes = 512ULL << 10;

    uint64_t chunk_bytes = target_bytes & ~(align - 1ULL);
    if (chunk_bytes < align) chunk_bytes = align;
    if (chunk_bytes > max_chunk_bytes) chunk_bytes = max_chunk_bytes;
    uint64_t shard_stride = ((chunk_bytes / (uint64_t)W) + 64ULL + 15ULL) & ~15ULL;
    if (2ULL * shards_per_slot * shard_stride > g->staging_bytes) return -EAGAIN;

    uint64_t chunk_elems = chunk_bytes / elem_bytes;
    uint64_t num_chunks = (count + chunk_elems - 1ULL) / chunk_elems;

    uint64_t buf_vas[KILN_COLL_MAX_RANKS] = {0};
    uint64_t stg_vas[KILN_COLL_MAX_RANKS] = {0};
    for (uint32_t i = 0; i < W; ++i) {
        buf_vas[i] = kiln_gpu_buffer_address(bufs[i]);
        stg_vas[i] = coll_staging_va(g, i);
    }

    int r = wait_all_gpu(g);
    if (r != 0) return r;

    for (uint64_t t = 0; t < num_chunks + 2ULL; ++t) {
        /* Stage 2: 100% LOCAL VRAM Reduce-Scatter for chunk (t - 1) on compute_ch. */
        if (t >= 1ULL && t <= num_chunks) {
            uint64_t c = t - 1ULL;
            uint64_t slot = c & 1ULL;
            uint64_t off = c * chunk_elems;
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * elem_bytes;
            uint64_t sb[KILN_COLL_MAX_RANKS + 1u];
            coll_partition_shards(n, W, vec_elems, sb);

            for (uint32_t i = 0; i < W; ++i) {
                uint64_t ilo = sb[i];
                uint64_t icnt = sb[i + 1u] - ilo;
                if (icnt == 0ULL) continue;
                uint64_t src_vas[KILN_COLL_MAX_RANKS] = {0};
                uint64_t base_slot = stg_vas[i] + slot * slot_bytes;
                for (uint32_t k = 0; k < W; ++k) {
                    if (k == i) {
                        src_vas[k] = buf_vas[i] + boff + ilo * elem_bytes;
                    } else {
                        uint32_t rx_idx = (k < i) ? k : (k - 1u);
                        src_vas[k] = base_slot + (uint64_t)rx_idx * shard_stride;
                    }
                }
                uint64_t dst_va = buf_vas[i] + boff + ilo * elem_bytes;
                uint64_t tx_va = base_slot + (uint64_t)(W - 1u) * shard_stride;
                r = launch_gpu_reduce_ex(g, i, is_bf16, src_vas, W,
                                         dst_va, tx_va, (uint32_t)icnt, scale, 1);
                if (r != 0) return r;
            }
            for (uint32_t i = 0; i < W; ++i) {
                r = kiln_gpu_flush(g->gpus[i]);
                if (r != 0) return r;
            }
        }

        /* Stage 3: AllGather chunk (t - 2) on copy_ch in staggered ring order. */
        if (t >= 2ULL) {
            uint64_t c = t - 2ULL;
            uint64_t slot = c & 1ULL;
            uint64_t off = c * chunk_elems;
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * elem_bytes;
            uint64_t sb[KILN_COLL_MAX_RANKS + 1u];
            coll_partition_shards(n, W, vec_elems, sb);

            for (uint32_t step = 1u; step < W; ++step) {
                for (uint32_t i = 0; i < W; ++i) {
                    uint32_t p = (i + step) % W;
                    uint64_t plo = sb[p];
                    uint64_t pcnt = sb[p + 1u] - plo;
                    if (pcnt == 0ULL) continue;
                    uint64_t src_va = stg_vas[p] + slot * slot_bytes +
                                      (uint64_t)(W - 1u) * shard_stride;
                    uint64_t dst_va = buf_vas[i] + boff + plo * elem_bytes;
                    r = kiln_gpu_copy_va_async(g->gpus[i], dst_va, src_va, pcnt * elem_bytes);
                    if (r != 0) return r;
                }
            }
        }

        /* Stage 1: Posted Copy Engine P2P PUSH for chunk t (local buf -> peer rx slot). */
        if (t < num_chunks) {
            uint64_t slot = t & 1ULL;
            uint64_t off = t * chunk_elems;
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * elem_bytes;
            uint64_t sb[KILN_COLL_MAX_RANKS + 1u];
            coll_partition_shards(n, W, vec_elems, sb);

            for (uint32_t step = 1u; step < W; ++step) {
                for (uint32_t p = 0; p < W; ++p) {
                    uint32_t i = (p + step) % W;
                    uint64_t ilo = sb[i];
                    uint64_t icnt = sb[i + 1u] - ilo;
                    if (icnt == 0ULL) continue;
                    uint32_t rx_idx = (p < i) ? p : (p - 1u);
                    uint64_t src_va = buf_vas[p] + boff + ilo * elem_bytes;
                    uint64_t dst_va = stg_vas[i] + slot * slot_bytes +
                                      (uint64_t)rx_idx * shard_stride;
                    r = kiln_gpu_copy_va_async(g->gpus[p], dst_va, src_va, icnt * elem_bytes);
                    if (r != 0) return r;
                }
            }
        }

        r = wait_all_gpu(g);
        if (r != 0) return r;
    }
    return 0;
}

/* Zero-input-copy double-buffered CE-Push + Local-VRAM-Reduce + CE-Push
 * pipeline for peer-mapped NVIDIA kiln_coll_buffer objects (world_size >= 2).
 * Uses posted PCIe/NVLink P2P writes on copy_ch and 100% local GDDR7 compute
 * reduction on compute_ch. */
static int coll_nv_allreduce_f32_p2p_pipelined(kiln_coll_group *g,
                                               kiln_coll_buffer *const *bufs,
                                               uint64_t count, float scale) {
    const uint32_t W = g->world_size;
    const uint64_t elem_bytes = sizeof(float);
    const uint64_t vec_elems = 4ULL;
    const uint64_t total_bytes = count * elem_bytes;
    const uint64_t align = (uint64_t)W * 16ULL;

    const uint64_t slot_bytes = (g->staging_bytes / 2ULL) & ~15ULL;
    const uint64_t peers_per_rank = (uint64_t)(W - 1u);
    if (slot_bytes <= peers_per_rank * 64ULL) return -EAGAIN;
    uint64_t max_shard_bytes = ((slot_bytes / peers_per_rank) - 64ULL) & ~15ULL;
    uint64_t max_chunk_bytes = (max_shard_bytes * (uint64_t)W) & ~(align - 1ULL);
    if (max_chunk_bytes < align) return -EAGAIN;

    uint64_t target_bytes = 4ULL << 20;
    if (total_bytes / 4ULL < target_bytes) target_bytes = total_bytes / 4ULL;
    if (target_bytes < (512ULL << 10)) target_bytes = 512ULL << 10;

    uint64_t chunk_bytes = target_bytes & ~(align - 1ULL);
    if (chunk_bytes < align) chunk_bytes = align;
    if (chunk_bytes > max_chunk_bytes) chunk_bytes = max_chunk_bytes;
    uint64_t shard_stride = ((chunk_bytes / (uint64_t)W) + 64ULL + 15ULL) & ~15ULL;
    if (2ULL * peers_per_rank * shard_stride > g->staging_bytes) return -EAGAIN;

    uint64_t chunk_elems = chunk_bytes / elem_bytes;
    uint64_t num_chunks = (count + chunk_elems - 1ULL) / chunk_elems;

    uint64_t buf_vas[KILN_COLL_MAX_RANKS] = {0};
    uint64_t stg_vas[KILN_COLL_MAX_RANKS] = {0};
    for (uint32_t i = 0; i < W; ++i) {
        buf_vas[i] = kiln_coll_buffer_address(bufs[i]);
        stg_vas[i] = coll_staging_va(g, i);
    }

    int r = wait_all_gpu(g);
    if (r != 0) return r;

    for (uint64_t t = 0; t < num_chunks + 2ULL; ++t) {
        /* Stage 2: 100% LOCAL VRAM Reduce-Scatter for chunk (t - 1) on compute_ch. */
        if (t >= 1ULL && t <= num_chunks) {
            uint64_t c = t - 1ULL;
            uint64_t slot = c & 1ULL;
            uint64_t off = c * chunk_elems;
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * elem_bytes;
            uint64_t sb[KILN_COLL_MAX_RANKS + 1u];
            coll_partition_shards(n, W, vec_elems, sb);

            for (uint32_t i = 0; i < W; ++i) {
                uint64_t ilo = sb[i];
                uint64_t icnt = sb[i + 1u] - ilo;
                if (icnt == 0ULL) continue;
                uint64_t src_vas[KILN_COLL_MAX_RANKS] = {0};
                uint64_t base_slot = stg_vas[i] + slot * slot_bytes;
                for (uint32_t k = 0; k < W; ++k) {
                    if (k == i) {
                        src_vas[k] = buf_vas[i] + boff + ilo * elem_bytes;
                    } else {
                        uint32_t rx_idx = (k < i) ? k : (k - 1u);
                        src_vas[k] = base_slot + (uint64_t)rx_idx * shard_stride;
                    }
                }
                uint64_t dst_va = buf_vas[i] + boff + ilo * elem_bytes;
                r = launch_gpu_reduce_ex(g, i, 0, src_vas, W,
                                         dst_va, 0ULL, (uint32_t)icnt, scale, 1);
                if (r != 0) return r;
            }
            for (uint32_t i = 0; i < W; ++i) {
                r = kiln_gpu_flush(g->gpus[i]);
                if (r != 0) return r;
            }
        }

        /* Stage 3: Posted Copy Engine P2P PUSH AllGather for chunk (t - 2). */
        if (t >= 2ULL) {
            uint64_t c = t - 2ULL;
            uint64_t off = c * chunk_elems;
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * elem_bytes;
            uint64_t sb[KILN_COLL_MAX_RANKS + 1u];
            coll_partition_shards(n, W, vec_elems, sb);

            for (uint32_t step = 1u; step < W; ++step) {
                for (uint32_t i = 0; i < W; ++i) {
                    uint32_t p = (i + step) % W;
                    uint64_t ilo = sb[i];
                    uint64_t icnt = sb[i + 1u] - ilo;
                    if (icnt == 0ULL) continue;
                    uint64_t src_va = buf_vas[i] + boff + ilo * elem_bytes;
                    uint64_t dst_va = buf_vas[p] + boff + ilo * elem_bytes;
                    r = kiln_gpu_copy_va_async(g->gpus[i], dst_va, src_va, icnt * elem_bytes);
                    if (r != 0) return r;
                }
            }
        }

        /* Stage 1: Posted Copy Engine P2P PUSH for chunk t (local buf -> peer rx slot). */
        if (t < num_chunks) {
            uint64_t slot = t & 1ULL;
            uint64_t off = t * chunk_elems;
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * elem_bytes;
            uint64_t sb[KILN_COLL_MAX_RANKS + 1u];
            coll_partition_shards(n, W, vec_elems, sb);

            for (uint32_t step = 1u; step < W; ++step) {
                for (uint32_t p = 0; p < W; ++p) {
                    uint32_t i = (p + step) % W;
                    uint64_t ilo = sb[i];
                    uint64_t icnt = sb[i + 1u] - ilo;
                    if (icnt == 0ULL) continue;
                    uint32_t rx_idx = (p < i) ? p : (p - 1u);
                    uint64_t src_va = buf_vas[p] + boff + ilo * elem_bytes;
                    uint64_t dst_va = stg_vas[i] + slot * slot_bytes +
                                      (uint64_t)rx_idx * shard_stride;
                    r = kiln_gpu_copy_va_async(g->gpus[p], dst_va, src_va, icnt * elem_bytes);
                    if (r != 0) return r;
                }
            }
        }

        r = wait_all_gpu(g);
        if (r != 0) return r;
    }
    return 0;
}

int kiln_coll_allreduce_f32(kiln_coll_group *g,
                              kiln_gpu_buffer *const *bufs,
                              uint64_t count,
                              enum kiln_coll_op op) {
    if (!g || !bufs) return -EINVAL;
    if (count == 0 || g->world_size == 1) return 0;
    if (count > UINT64_MAX / sizeof(float)) return -EOVERFLOW;
    uint64_t total_bytes = count * sizeof(float);
    for (uint32_t i = 0; i < g->world_size; ++i) {
        if (!bufs[i] || kiln_gpu_buffer_size(bufs[i]) < total_bytes) return -EINVAL;
    }
    float scale = (op == KILN_COLL_MEAN) ? (1.0f / (float)g->world_size) : 1.0f;

    if (g->using_gpu_reduce && g->p2p_mapped) {
        if (g->is_nvidia && g->world_size >= 2u && total_bytes >= (1ULL << 20)) {
            int pr = coll_nv_allreduce_pipelined(g, bufs, count, 0, scale);
            if (pr != -EAGAIN) return pr;
        }
        int r = wait_all_gpu(g);
        if (r != 0) return r;
        const uint32_t W = g->world_size;

        /* 2-Phase Full-Mesh XGMI Reduce-Scatter + AllGather for W >= 4 & >= 256 KiB (4x less XGMI traffic on 8x MI325X!). */
        if (W >= 4u && total_bytes >= (256ULL << 10)) {
            uint64_t in_bytes = ((g->staging_bytes * W) / (W + 1u)) & ~((uint64_t)W * 16ULL - 1ULL);
            uint64_t chunk_elems = in_bytes / sizeof(float);
            uint64_t red_off = in_bytes;
            uint64_t stg_vas[KILN_COLL_MAX_RANKS] = {0};
            for (uint32_t i = 0; i < W; ++i) stg_vas[i] = coll_staging_va(g, i);

            for (uint64_t off = 0; off < count; off += chunk_elems) {
                uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
                uint64_t boff = off * sizeof(float);
                uint64_t sb[KILN_COLL_MAX_RANKS + 1u];
                uint64_t n_v4 = n >> 2;
                for (uint32_t k = 0; k <= W; ++k) sb[k] = ((n_v4 * k) / W) << 2;
                sb[W] = n;

                /* Local 5 TB/s HBM3E -> staging */
                for (uint32_t i = 0; i < W; ++i) {
                    r = launch_gpu_copy_dwords(g, i, kiln_gpu_buffer_address(bufs[i]) + boff, stg_vas[i], (uint32_t)n);
                    if (r != 0) return r;
                }
                for (uint32_t i = 0; i < W; ++i) { r = kiln_gpu_flush(g->gpus[i]); if (r != 0) return r; }
                r = wait_all_gpu(g); if (r != 0) return r;

                /* Phase 1: Reduce-Scatter (each GPU reduces 1/W shard -> writes local dst + staging red_off) */
                for (uint32_t i = 0; i < W; ++i) {
                    uint64_t ilo = sb[i], icnt = sb[i + 1u] - ilo;
                    if (!icnt) continue;
                    uint64_t src_vas[KILN_COLL_MAX_RANKS] = {0};
                    for (uint32_t k = 0; k < W; ++k) src_vas[k] = stg_vas[k] + ilo * sizeof(float);
                    r = launch_gpu_reduce_ex(g, i, 0, src_vas, W,
                                             kiln_gpu_buffer_address(bufs[i]) + boff + ilo * sizeof(float),
                                             stg_vas[i] + red_off, (uint32_t)icnt, scale, 1);
                    if (r != 0) return r;
                }
                for (uint32_t i = 0; i < W; ++i) { r = kiln_gpu_flush(g->gpus[i]); if (r != 0) return r; }
                r = wait_all_gpu(g); if (r != 0) return r;

                /* Phase 2: AllGather (all W-1 peer pulls launched concurrently with barrier=0!) */
                for (uint32_t i = 0; i < W; ++i) {
                    for (uint32_t step = 1u; step < W; ++step) {
                        uint32_t p = (i + step) % W;
                        uint64_t plo = sb[p], pcnt = sb[p + 1u] - plo;
                        if (!pcnt) continue;
                        r = launch_gpu_copy_dwords_ex(g, i, stg_vas[p] + red_off,
                                                      kiln_gpu_buffer_address(bufs[i]) + boff + plo * sizeof(float),
                                                      (uint32_t)pcnt, 0);
                        if (r != 0) return r;
                    }
                }
                for (uint32_t i = 0; i < W; ++i) { r = kiln_gpu_flush(g->gpus[i]); if (r != 0) return r; }
                r = wait_all_gpu(g); if (r != 0) return r;
            }
            return 0;
        }

        uint64_t chunk_elems = g->staging_bytes / sizeof(float);
        uint64_t src_vas[KILN_COLL_MAX_RANKS] = {0};
        for (uint32_t i = 0; i < g->world_size; ++i)
            src_vas[i] = coll_staging_va(g, i);

        for (uint64_t off = 0; off < count; off += chunk_elems) {
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * sizeof(float);

            /* Phase A: 5 TB/s local HBM3E -> peer-mapped staging copy on all GPUs. */
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = launch_gpu_copy_dwords(g, i,
                                           kiln_gpu_buffer_address(bufs[i]) + boff,
                                           src_vas[i], (uint32_t)n);
                if (r != 0) return r;
            }
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = kiln_gpu_flush(g->gpus[i]);
                if (r != 0) return r;
            }
            r = wait_all_gpu(g);
            if (r != 0) return r;

            /* Phase B: parallel CDNA3 deterministic XGMI peer-load reduction. */
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = launch_gpu_reduce(g, i, 0, src_vas,
                                      kiln_gpu_buffer_address(bufs[i]) + boff,
                                      (uint32_t)n, scale);
                if (r != 0) return r;
            }
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = kiln_gpu_flush(g->gpus[i]);
                if (r != 0) return r;
            }
            r = wait_all_gpu(g);
            if (r != 0) return r;
        }
        return 0;
    }

    /* Host-staged fallback for non-XGMI / non-gfx942 GPUs. */
    float *ptrs[KILN_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < g->world_size; ++i) {
        void *p = NULL;
        int r = kiln_gpu_buffer_map(bufs[i], &p);
        if (r != 0) return r;
        ptrs[i] = (float *)p;
    }
    for (uint64_t idx = 0; idx < count; ++idx) {
        float acc = 0.0f;
        for (uint32_t r = 0; r < g->world_size; ++r) acc += ptrs[r][idx];
        acc *= scale;
        for (uint32_t r = 0; r < g->world_size; ++r) ptrs[r][idx] = acc;
    }
    return 0;
}

int kiln_coll_allreduce_bf16(kiln_coll_group *g,
                               kiln_gpu_buffer *const *bufs,
                               uint64_t count,
                               enum kiln_coll_op op) {
    if (!g || !bufs) return -EINVAL;
    if (count == 0 || g->world_size == 1) return 0;
    if (count > UINT64_MAX / sizeof(uint16_t)) return -EOVERFLOW;
    uint64_t total_bytes = count * sizeof(uint16_t);
    if ((total_bytes & 3ULL) != 0 && g->using_gpu_reduce && g->p2p_mapped) {
        /* Pad SDMA copy length to 4-byte multiple when buffer permits. */
        total_bytes = (total_bytes + 3ULL) & ~3ULL;
    }
    for (uint32_t i = 0; i < g->world_size; ++i) {
        if (!bufs[i] || kiln_gpu_buffer_size(bufs[i]) < count * sizeof(uint16_t))
            return -EINVAL;
    }
    float scale = (op == KILN_COLL_MEAN) ? (1.0f / (float)g->world_size) : 1.0f;

    if (g->is_nvidia && g->using_gpu_reduce && g->p2p_mapped &&
        g->world_size >= 2u && count * sizeof(uint16_t) >= (1ULL << 20)) {
        int pr = coll_nv_allreduce_pipelined(g, bufs, count, 1, scale);
        if (pr != -EAGAIN) return pr;
    }

    if (g->using_gpu_reduce && g->p2p_mapped && ((count & 1ULL) == 0)) {
        int r = wait_all_gpu(g);
        if (r != 0) return r;
        const uint32_t W = g->world_size;

        if (W >= 4u && count * sizeof(uint16_t) >= (256ULL << 10)) {
            uint64_t in_bytes = ((g->staging_bytes * W) / (W + 1u)) & ~((uint64_t)W * 16ULL - 1ULL);
            uint64_t chunk_elems = in_bytes / sizeof(uint16_t);
            uint64_t red_off = in_bytes;
            uint64_t stg_vas[KILN_COLL_MAX_RANKS] = {0};
            for (uint32_t i = 0; i < W; ++i) stg_vas[i] = coll_staging_va(g, i);

            for (uint64_t off = 0; off < count; off += chunk_elems) {
                uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
                uint64_t boff = off * sizeof(uint16_t);
                uint64_t sb[KILN_COLL_MAX_RANKS + 1u];
                uint64_t n_v8 = n >> 3;
                for (uint32_t k = 0; k <= W; ++k) sb[k] = ((n_v8 * k) / W) << 3;
                sb[W] = n;

                /* Local 5 TB/s HBM3E -> staging using compute copy (faster than SDMA!) */
                for (uint32_t i = 0; i < W; ++i) {
                    r = launch_gpu_copy_dwords(g, i, kiln_gpu_buffer_address(bufs[i]) + boff,
                                               stg_vas[i], (uint32_t)(n >> 1));
                    if (r != 0) return r;
                }
                for (uint32_t i = 0; i < W; ++i) { r = kiln_gpu_flush(g->gpus[i]); if (r != 0) return r; }
                r = wait_all_gpu(g); if (r != 0) return r;

                for (uint32_t i = 0; i < W; ++i) {
                    uint64_t ilo = sb[i], icnt = sb[i + 1u] - ilo;
                    if (!icnt) continue;
                    uint64_t src_vas[KILN_COLL_MAX_RANKS] = {0};
                    for (uint32_t k = 0; k < W; ++k) src_vas[k] = stg_vas[k] + ilo * sizeof(uint16_t);
                    r = launch_gpu_reduce_ex(g, i, 1, src_vas, W,
                                             kiln_gpu_buffer_address(bufs[i]) + boff + ilo * sizeof(uint16_t),
                                             stg_vas[i] + red_off, (uint32_t)icnt, scale, 1);
                    if (r != 0) return r;
                }
                for (uint32_t i = 0; i < W; ++i) { r = kiln_gpu_flush(g->gpus[i]); if (r != 0) return r; }
                r = wait_all_gpu(g); if (r != 0) return r;

                for (uint32_t i = 0; i < W; ++i) {
                    for (uint32_t step = 1u; step < W; ++step) {
                        uint32_t p = (i + step) % W;
                        uint64_t plo = sb[p], pcnt = sb[p + 1u] - plo;
                        if (!pcnt) continue;
                        r = launch_gpu_copy_dwords_ex(g, i, stg_vas[p] + red_off,
                                                      kiln_gpu_buffer_address(bufs[i]) + boff + plo * sizeof(uint16_t),
                                                      (uint32_t)(pcnt >> 1), 0);
                        if (r != 0) return r;
                    }
                }
                for (uint32_t i = 0; i < W; ++i) { r = kiln_gpu_flush(g->gpus[i]); if (r != 0) return r; }
                r = wait_all_gpu(g); if (r != 0) return r;
            }
            return 0;
        }

        uint64_t chunk_elems = (g->staging_bytes / sizeof(uint16_t)) & ~1ULL;
        uint64_t src_vas[KILN_COLL_MAX_RANKS] = {0};
        for (uint32_t i = 0; i < g->world_size; ++i)
            src_vas[i] = coll_staging_va(g, i);

        for (uint64_t off = 0; off < count; off += chunk_elems) {
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * sizeof(uint16_t);

            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = launch_gpu_copy_dwords(g, i,
                                           kiln_gpu_buffer_address(bufs[i]) + boff,
                                           src_vas[i], (uint32_t)(n >> 1));
                if (r != 0) return r;
            }
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = kiln_gpu_flush(g->gpus[i]);
                if (r != 0) return r;
            }
            r = wait_all_gpu(g);
            if (r != 0) return r;

            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = launch_gpu_reduce(g, i, 1, src_vas,
                                      kiln_gpu_buffer_address(bufs[i]) + boff,
                                      (uint32_t)n, scale);
                if (r != 0) return r;
            }
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = kiln_gpu_flush(g->gpus[i]);
                if (r != 0) return r;
            }
            r = wait_all_gpu(g);
            if (r != 0) return r;
        }
        return 0;
    }

    uint16_t *ptrs[KILN_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < g->world_size; ++i) {
        void *p = NULL;
        int r = kiln_gpu_buffer_map(bufs[i], &p);
        if (r != 0) return r;
        ptrs[i] = (uint16_t *)p;
    }
    for (uint64_t idx = 0; idx < count; ++idx) {
        float acc = 0.0f;
        for (uint32_t r = 0; r < g->world_size; ++r) acc += bf16_to_f32_local(ptrs[r][idx]);
        uint16_t out_h = f32_to_bf16_rn_local(acc * scale);
        for (uint32_t r = 0; r < g->world_size; ++r) ptrs[r][idx] = out_h;
    }
    return 0;
}

int kiln_coll_allreduce_f32_p2p(kiln_coll_group *g,
                                  kiln_coll_buffer *const *bufs,
                                  uint64_t count,
                                  enum kiln_coll_op op) {
    if (!g || !bufs) return -EINVAL;
    if (count == 0 || g->world_size == 1) return 0;
    if (count > UINT64_MAX / sizeof(float)) return -EOVERFLOW;
    uint64_t total_bytes = count * sizeof(float);
    for (uint32_t i = 0; i < g->world_size; ++i) {
        if (!bufs[i] || bufs[i]->group != g || kiln_coll_buffer_size(bufs[i]) < total_bytes)
            return -EINVAL;
    }
    float scale = (op == KILN_COLL_MEAN) ? (1.0f / (float)g->world_size) : 1.0f;

    if (g->using_gpu_reduce && g->p2p_mapped) {
        if (g->is_nvidia && g->world_size >= 2u && total_bytes >= (1ULL << 20)) {
            int pr = coll_nv_allreduce_f32_p2p_pipelined(g, bufs, count, scale);
            if (pr != -EAGAIN) return pr;
        }
        int r = wait_all_gpu(g);
        if (r != 0) return r;

        uint64_t chunk_elems = g->staging_bytes / sizeof(float);
        for (uint64_t off = 0; off < count; off += chunk_elems) {
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * sizeof(float);
            uint64_t src_vas[KILN_COLL_MAX_RANKS] = {0};
            for (uint32_t i = 0; i < g->world_size; ++i)
                src_vas[i] = kiln_coll_buffer_address(bufs[i]) + boff;

            /* Read directly from peer HBM buffers into local staging (zero input copy!). */
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = launch_gpu_reduce(g, i, 0, src_vas,
                                      coll_staging_va(g, i),
                                      (uint32_t)n, scale);
                if (r != 0) return r;
            }
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = kiln_gpu_flush(g->gpus[i]);
                if (r != 0) return r;
            }
            r = wait_all_gpu(g);
            if (r != 0) return r;

            /* Local 5 TB/s HBM3E writeback on all ranks in parallel. */
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = launch_gpu_copy_dwords(g, i,
                                           coll_staging_va(g, i),
                                           src_vas[i], (uint32_t)n);
                if (r != 0) return r;
            }
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = kiln_gpu_flush(g->gpus[i]);
                if (r != 0) return r;
            }
            r = wait_all_gpu(g);
            if (r != 0) return r;
        }
        return 0;
    }

    float *ptrs[KILN_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < g->world_size; ++i) {
        ptrs[i] = (float *)kiln_coll_buffer_map(bufs[i]);
        if (!ptrs[i]) return -ENOTSUP;
    }
    for (uint64_t idx = 0; idx < count; ++idx) {
        float acc = 0.0f;
        for (uint32_t r = 0; r < g->world_size; ++r) acc += ptrs[r][idx];
        acc *= scale;
        for (uint32_t r = 0; r < g->world_size; ++r) ptrs[r][idx] = acc;
    }
    return 0;
}

int kiln_coll_reduce_scatter_f32(kiln_coll_group *g,
                                   kiln_gpu_buffer *const *send_bufs,
                                   kiln_gpu_buffer *const *recv_bufs,
                                   uint64_t recv_count,
                                   enum kiln_coll_op op) {
    if (!g || !send_bufs || !recv_bufs) return -EINVAL;
    if (recv_count == 0) return 0;
    if (recv_count > UINT64_MAX / ((uint64_t)g->world_size * sizeof(float))) return -EOVERFLOW;
    uint64_t recv_bytes = recv_count * sizeof(float);
    uint64_t send_bytes = recv_bytes * g->world_size;
    for (uint32_t i = 0; i < g->world_size; ++i) {
        if (!send_bufs[i] || !recv_bufs[i] ||
            kiln_gpu_buffer_size(send_bufs[i]) < send_bytes ||
            kiln_gpu_buffer_size(recv_bufs[i]) < recv_bytes)
            return -EINVAL;
    }
    if (g->world_size == 1) {
        return kiln_gpu_copy(g->gpus[0], recv_bufs[0], 0, send_bufs[0], 0, recv_bytes);
    }

    float scale = (op == KILN_COLL_MEAN) ? (1.0f / (float)g->world_size) : 1.0f;
    if (g->using_gpu_reduce && g->p2p_mapped) {
        int r = wait_all_gpu(g);
        if (r != 0) return r;

        /* Stage each rank's full shard slices (world_size shards per staging pass). */
        uint64_t chunk_elems = (g->staging_bytes / g->world_size) / sizeof(float);
        if (chunk_elems == 0) return -ENOMEM;

        for (uint64_t off = 0; off < recv_count; off += chunk_elems) {
            uint64_t n = (recv_count - off < chunk_elems) ? (recv_count - off) : chunk_elems;
            uint32_t nb = (uint32_t)(n * sizeof(float));

            /* Each rank i stages its contribution for every target shard s into
             * staging[i] + s * nb. */
            for (uint32_t s = 0; s < g->world_size; ++s) {
                uint64_t src_off = ((uint64_t)s * recv_count + off) * sizeof(float);
                uint64_t stg_off = (uint64_t)s * nb;
                for (uint32_t i = 0; i < g->world_size; ++i) {
                    r = coll_dma_copy_async(
                        g, i,
                        kiln_gpu_buffer_address(send_bufs[i]) + src_off,
                        coll_staging_va(g, i) + stg_off, nb);
                    if (r != 0) return r;
                }
                r = wait_all_sdma(g);
                if (r != 0) return r;
            }

            /* Each rank d reduces shard d directly from staging[0..W-1] + d*nb -> recv_bufs[d]. */
            for (uint32_t d = 0; d < g->world_size; ++d) {
                uint64_t src_vas[KILN_COLL_MAX_RANKS] = {0};
                uint64_t stg_off = (uint64_t)d * nb;
                for (uint32_t i = 0; i < g->world_size; ++i)
                    src_vas[i] = coll_staging_va(g, i) + stg_off;
                r = launch_gpu_reduce(g, d, 0, src_vas,
                                      kiln_gpu_buffer_address(recv_bufs[d]) + off * sizeof(float),
                                      (uint32_t)n, scale);
                if (r != 0) return r;
            }
            for (uint32_t d = 0; d < g->world_size; ++d) {
                r = kiln_gpu_flush(g->gpus[d]);
                if (r != 0) return r;
            }
            r = wait_all_gpu(g);
            if (r != 0) return r;
        }
        return 0;
    }

    float *sptr[KILN_COLL_MAX_RANKS], *rptr[KILN_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < g->world_size; ++i) {
        void *sp = NULL, *rp = NULL;
        int r = kiln_gpu_buffer_map(send_bufs[i], &sp);
        if (r != 0) return r;
        r = kiln_gpu_buffer_map(recv_bufs[i], &rp);
        if (r != 0) return r;
        sptr[i] = (float *)sp;
        rptr[i] = (float *)rp;
    }
    for (uint32_t d = 0; d < g->world_size; ++d) {
        uint64_t base = (uint64_t)d * recv_count;
        for (uint64_t idx = 0; idx < recv_count; ++idx) {
            float acc = 0.0f;
            for (uint32_t s = 0; s < g->world_size; ++s) acc += sptr[s][base + idx];
            rptr[d][idx] = acc * scale;
        }
    }
    return 0;
}

int kiln_coll_allgather(kiln_coll_group *g,
                          kiln_gpu_buffer *const *send_bufs,
                          kiln_gpu_buffer *const *recv_bufs,
                          uint64_t send_bytes) {
    if (!g || !send_bufs || !recv_bufs) return -EINVAL;
    if (send_bytes == 0) return 0;
    if ((send_bytes & 3ULL) != 0) return -EINVAL;
    uint64_t total_recv = send_bytes * g->world_size;
    for (uint32_t i = 0; i < g->world_size; ++i) {
        if (!send_bufs[i] || !recv_bufs[i] ||
            kiln_gpu_buffer_size(send_bufs[i]) < send_bytes ||
            kiln_gpu_buffer_size(recv_bufs[i]) < total_recv)
            return -EINVAL;
    }
    if (g->world_size == 1) {
        return kiln_gpu_copy(g->gpus[0], recv_bufs[0], 0, send_bufs[0], 0, send_bytes);
    }

    if (g->p2p_mapped) {
        int r = wait_all_gpu(g);
        if (r != 0) return r;
        uint64_t chunk = g->staging_bytes & ~3ULL;
        for (uint64_t off = 0; off < send_bytes; off += chunk) {
            uint32_t nb = (uint32_t)((send_bytes - off < chunk) ? (send_bytes - off) : chunk);
            /* Stage each rank's send slice into its peer-mapped HBM staging buffer. */
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = coll_dma_copy_async(g, i,
                                        kiln_gpu_buffer_address(send_bufs[i]) + off,
                                        coll_staging_va(g, i), nb);
                if (r != 0) return r;
            }
            r = wait_all_sdma(g);
            if (r != 0) return r;

            /* Parallel full-duplex pull over XGMI: step k has rank dst pull from
             * src = (dst + k) % W so every GPU reads from a distinct peer simultaneously. */
            for (uint32_t step = 0; step < g->world_size; ++step) {
                for (uint32_t dst = 0; dst < g->world_size; ++dst) {
                    uint32_t src = (dst + step) % g->world_size;
                    uint64_t dst_va = kiln_gpu_buffer_address(recv_bufs[dst]) +
                                      (uint64_t)src * send_bytes + off;
                    r = coll_dma_copy_async(g, dst,
                                            coll_staging_va(g, src),
                                            dst_va, nb);
                    if (r != 0) return r;
                }
                r = wait_all_sdma(g);
                if (r != 0) return r;
            }
        }
        return 0;
    }

    unsigned char *sptr[KILN_COLL_MAX_RANKS], *rptr[KILN_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < g->world_size; ++i) {
        void *sp = NULL, *rp = NULL;
        int r = kiln_gpu_buffer_map(send_bufs[i], &sp);
        if (r != 0) return r;
        r = kiln_gpu_buffer_map(recv_bufs[i], &rp);
        if (r != 0) return r;
        sptr[i] = (unsigned char *)sp;
        rptr[i] = (unsigned char *)rp;
    }
    for (uint32_t dst = 0; dst < g->world_size; ++dst) {
        for (uint32_t src = 0; src < g->world_size; ++src) {
            memcpy(rptr[dst] + (uint64_t)src * send_bytes, sptr[src], (size_t)send_bytes);
        }
    }
    return 0;
}

int kiln_coll_ep_alltoall_v(kiln_coll_group *g,
                              kiln_gpu_buffer *const *send_bufs,
                              kiln_gpu_buffer *const *recv_bufs,
                              const uint64_t *send_counts_bytes,
                              const uint64_t *send_displs_bytes,
                              const uint64_t *recv_counts_bytes,
                              const uint64_t *recv_displs_bytes) {
    if (!g || !send_bufs || !recv_bufs || !send_counts_bytes || !send_displs_bytes ||
        !recv_counts_bytes || !recv_displs_bytes)
        return -EINVAL;
    uint32_t W = g->world_size;
    for (uint32_t src = 0; src < W; ++src) {
        if (!send_bufs[src] || !recv_bufs[src]) return -EINVAL;
        uint64_t ssz = kiln_gpu_buffer_size(send_bufs[src]);
        uint64_t rsz = kiln_gpu_buffer_size(recv_bufs[src]);
        for (uint32_t dst = 0; dst < W; ++dst) {
            uint64_t sc = send_counts_bytes[src * W + dst];
            uint64_t sd = send_displs_bytes[src * W + dst];
            uint64_t rc = recv_counts_bytes[dst * W + src];
            uint64_t rd = recv_displs_bytes[dst * W + src];
            if (sc != rc) return -EINVAL;
            if ((sc & 3ULL) || (sd & 3ULL) || (rd & 3ULL)) return -EINVAL;
            if (sd + sc > ssz) return -EINVAL;
            if (rd + rc > kiln_gpu_buffer_size(recv_bufs[dst])) return -EINVAL;
        }
        (void)rsz;
    }

    if (g->p2p_mapped) {
        int r = wait_all_gpu(g);
        if (r != 0) return r;

        /* Permutation schedule: step k pairs each dst with src = (dst + k) % W
         * so all W GPUs transfer in full-duplex parallel over XGMI with zero
         * host bounce and arbitrary variable sizes (chunked across staging_bytes). */
        uint64_t chunk = g->staging_bytes & ~3ULL;
        for (uint32_t step = 0; step < W; ++step) {
            uint64_t max_len = 0;
            for (uint32_t dst = 0; dst < W; ++dst) {
                uint32_t src = (dst + step) % W;
                uint64_t len = send_counts_bytes[src * W + dst];
                if (len > max_len) max_len = len;
            }
            if (max_len == 0) continue;

            for (uint64_t off = 0; off < max_len; off += chunk) {
                /* Stage src -> staging[src] for all ranks that still have bytes. */
                for (uint32_t dst = 0; dst < W; ++dst) {
                    uint32_t src = (dst + step) % W;
                    uint64_t len = send_counts_bytes[src * W + dst];
                    if (off >= len) continue;
                    uint32_t nb = (uint32_t)((len - off < chunk) ? (len - off) : chunk);
                    uint64_t sva = kiln_gpu_buffer_address(send_bufs[src]) +
                                   send_displs_bytes[src * W + dst] + off;
                    if (src == dst) {
                        uint64_t dva = kiln_gpu_buffer_address(recv_bufs[dst]) +
                                       recv_displs_bytes[dst * W + src] + off;
                        r = coll_dma_copy_async(g, src, sva, dva, nb);
                    } else {
                        r = coll_dma_copy_async(g, src, sva,
                                                coll_staging_va(g, src), nb);
                    }
                    if (r != 0) return r;
                }
                r = wait_all_sdma(g);
                if (r != 0) return r;

                if (step == 0) continue; /* local self-copies already landed in recv_bufs */

                /* Peer pull: staging[src] -> recv_bufs[dst] over XGMI in parallel. */
                for (uint32_t dst = 0; dst < W; ++dst) {
                    uint32_t src = (dst + step) % W;
                    uint64_t len = send_counts_bytes[src * W + dst];
                    if (off >= len) continue;
                    uint32_t nb = (uint32_t)((len - off < chunk) ? (len - off) : chunk);
                    uint64_t dva = kiln_gpu_buffer_address(recv_bufs[dst]) +
                                   recv_displs_bytes[dst * W + src] + off;
                    r = coll_dma_copy_async(g, dst,
                                            coll_staging_va(g, src),
                                            dva, nb);
                    if (r != 0) return r;
                }
                r = wait_all_sdma(g);
                if (r != 0) return r;
            }
        }
        return 0;
    }

    unsigned char *sptr[KILN_COLL_MAX_RANKS], *rptr[KILN_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < W; ++i) {
        void *sp = NULL, *rp = NULL;
        int r = kiln_gpu_buffer_map(send_bufs[i], &sp);
        if (r != 0) return r;
        r = kiln_gpu_buffer_map(recv_bufs[i], &rp);
        if (r != 0) return r;
        sptr[i] = (unsigned char *)sp;
        rptr[i] = (unsigned char *)rp;
    }
    for (uint32_t src = 0; src < W; ++src) {
        for (uint32_t dst = 0; dst < W; ++dst) {
            uint64_t len = send_counts_bytes[src * W + dst];
            if (!len) continue;
            memcpy(rptr[dst] + recv_displs_bytes[dst * W + src],
                   sptr[src] + send_displs_bytes[src * W + dst], (size_t)len);
        }
    }
    return 0;
}
