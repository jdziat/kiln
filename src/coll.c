/* SPDX-License-Identifier: MIT */
/* libamdoss_coll: Direct GPU-to-GPU XGMI P2P collective primitives. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <amdoss/coll.h>

#include <amdoss/asm.h>
#include <amdoss/codeobj.h>
#include <amdoss/ir.h>
#include <amdoss/uapi/kfd_ioctl.h>

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AMDOSS_COLL_DEFAULT_STAGING (16ULL << 20) /* 16 MiB per rank */
#define AMDOSS_COLL_TIMEOUT_MS      10000u

/* Kernarg layout for coll_reduce_f32 and coll_reduce_bf16 (96 bytes):
 *   offset  0..63 : uint64_t src_vas[8]
 *   offset 64..71 : uint64_t dst_va
 *   offset 72..75 : uint32_t count (elements)
 *   offset 76..79 : uint32_t world_size (1..8)
 *   offset 80..83 : float    scale (1.0f for SUM, 1.0f/world_size for MEAN)
 *   offset 84..95 : reserved
 */
struct coll_reduce_ka {
    uint64_t src_vas[AMDOSS_COLL_MAX_RANKS];
    uint64_t dst_va;
    uint32_t count;
    uint32_t world_size;
    float scale;
    uint32_t pad[3];
};

static const char k_coll_reduce_f32_src[] =
    ".target gfx942\n"
    ".kernel coll_reduce_f32\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 12\n"
    "  .sgprs 36\n"
    "  .kernarg_size 96\n"
    "  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x40\n"
    "  s_load_dword s8, s[0:1], 0x50\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  ; s[4:5] = dst_va, s6 = count, s7 = world_size, s8 = scale\n"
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

/* 128-bit vectorized deterministic rank-order F32 reduction (4 floats / thread). */
static const char k_coll_reduce_f32_vec4_src[] =
    ".target gfx942\n"
    ".kernel coll_reduce_f32_vec4\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 16\n"
    "  .sgprs 36\n"
    "  .kernarg_size 96\n"
    "  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x40\n"
    "  s_load_dword s8, s[0:1], 0x50\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  ; s[4:5]=dst_va, s6=vec4_count (count/4), s7=world_size, s8=scale\n"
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

static const char k_coll_reduce_bf16_src[] =
    ".target gfx942\n"
    ".kernel coll_reduce_bf16\n"
    "  .wave64\n"
    "  .workgroup_id x\n"
    "  .vgprs 12\n"
    "  .sgprs 36\n"
    "  .kernarg_size 96\n"
    "  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x40\n"
    "  s_load_dword s8, s[0:1], 0x50\n"
    "  s_waitcnt lgkmcnt(0)\n"
    "  ; s[4:5] = dst_va, s6 = count, s7 = world_size, s8 = scale\n"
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
    "  ; Round-to-nearest-even F32 -> BF16\n"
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

struct amdoss_coll_group {
    uint32_t world_size;
    amdoss_gpu *gpus[AMDOSS_COLL_MAX_RANKS];
    amdoss_kfd *kfds[AMDOSS_COLL_MAX_RANKS];
    amdoss_kfd_queue *sdma_q[AMDOSS_COLL_MAX_RANKS];
    amdoss_kfd_buffer *staging[AMDOSS_COLL_MAX_RANKS];
    amdoss_gpu_code_object *co_f32[AMDOSS_COLL_MAX_RANKS];
    amdoss_gpu_code_object *co_f32_vec4[AMDOSS_COLL_MAX_RANKS];
    amdoss_gpu_code_object *co_bf16[AMDOSS_COLL_MAX_RANKS];
    uint64_t staging_bytes;
    uint64_t hive_id;
    uint32_t min_link_bw_mb_s;
    int p2p_mapped;
    int xgmi_full_mesh;
    int using_xgmi_queues;
    int using_gpu_reduce;
};

struct amdoss_coll_buffer {
    amdoss_coll_group *group;
    uint32_t owner_rank;
    amdoss_kfd_buffer *bo;
};

static int verify_one_kernel(const char *src, uint32_t *hazards_out) {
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

int amdoss_coll_verify_kernels(uint32_t *out_kernel_count, uint32_t *out_hazard_count) {
    uint32_t hz = 0;
    uint32_t ipc_k = 0, ipc_hz = 0;
    int r0 = verify_one_kernel(k_coll_reduce_f32_src, &hz);
    int r1 = verify_one_kernel(k_coll_reduce_f32_vec4_src, &hz);
    int r2 = verify_one_kernel(k_coll_reduce_bf16_src, &hz);
    int r3 = amdoss_coll_ipc_verify_kernels_internal(&ipc_k, &ipc_hz);
    hz += ipc_hz;
    if (out_kernel_count) *out_kernel_count = 3u + ipc_k;
    if (out_hazard_count) *out_hazard_count = hz;
    if (r0 != 0) return r0;
    if (r1 != 0) return r1;
    if (r2 != 0) return r2;
    if (r3 != 0) return r3;
    return hz == 0 ? 0 : -EINVAL;
}

static int compile_and_load(amdoss_gpu *gpu, const char *src,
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

int amdoss_coll_group_create(amdoss_gpu *const *gpus, uint32_t world_size,
                             uint64_t staging_bytes, amdoss_coll_group **out) {
    if (!gpus || !out || world_size == 0 || world_size > AMDOSS_COLL_MAX_RANKS)
        return -EINVAL;
    *out = NULL;
    for (uint32_t i = 0; i < world_size; ++i) {
        if (!gpus[i]) return -EINVAL;
    }

    if (staging_bytes == 0) staging_bytes = AMDOSS_COLL_DEFAULT_STAGING;
    staging_bytes = (staging_bytes + 4095ULL) & ~4095ULL;
    if (staging_bytes > (256ULL << 20)) staging_bytes = 256ULL << 20;

    amdoss_coll_group *g = calloc(1, sizeof(*g));
    if (!g) return -ENOMEM;
    g->world_size = world_size;
    g->staging_bytes = staging_bytes;

    for (uint32_t i = 0; i < world_size; ++i) {
        g->gpus[i] = gpus[i];
        int r = amdoss_kfd_open(NULL, amdoss_gpu_fd(gpus[i]), &g->kfds[i]);
        if (r != 0) {
            amdoss_coll_group_destroy(g);
            return r;
        }
    }

    /* Check XGMI topology across all distinct rank pairs. */
    g->hive_id = amdoss_kfd_hive_id(g->kfds[0]);
    g->xgmi_full_mesh = (world_size > 1) ? 1 : 0;
    g->min_link_bw_mb_s = 0;
    for (uint32_t i = 0; i < world_size; ++i) {
        for (uint32_t j = 0; j < world_size; ++j) {
            if (i == j) continue;
            uint32_t bw = 0;
            int has = amdoss_kfd_has_xgmi_peer(g->kfds[i], g->kfds[j], &bw);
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
        int r = amdoss_kfd_buffer_alloc_vram(g->kfds[i], staging_bytes, &g->staging[i]);
        if (r != 0) {
            all_vram = 0;
            r = amdoss_kfd_buffer_alloc(g->kfds[i], staging_bytes, &g->staging[i]);
            if (r != 0) {
                amdoss_coll_group_destroy(g);
                return r;
            }
        }
    }

    g->p2p_mapped = (world_size == 1) ? 1 : all_vram;
    if (world_size > 1 && all_vram) {
        for (uint32_t i = 0; i < world_size && g->p2p_mapped; ++i) {
            for (uint32_t j = 0; j < world_size; ++j) {
                if (i == j) continue;
                if (amdoss_kfd_buffer_map_peer(g->staging[i], g->kfds[j]) != 0) {
                    g->p2p_mapped = 0;
                    break;
                }
            }
        }
    }

    /* Create SDMA_XGMI (preferred) or SDMA queue per rank. */
    g->using_xgmi_queues = 1;
    for (uint32_t i = 0; i < world_size; ++i) {
        int r = amdoss_kfd_queue_create_type(g->kfds[i], KFD_IOC_QUEUE_TYPE_SDMA_XGMI,
                                             1024u, &g->sdma_q[i]);
        if (r != 0) {
            g->using_xgmi_queues = 0;
            r = amdoss_kfd_queue_create_type(g->kfds[i], KFD_IOC_QUEUE_TYPE_SDMA,
                                             1024u, &g->sdma_q[i]);
            if (r != 0) {
                amdoss_coll_group_destroy(g);
                return r;
            }
        }
    }

    /* Load CDNA3 (gfx942) peer-load reduction kernels when all GPUs are gfx942. */
    int all_gfx942 = 1;
    for (uint32_t i = 0; i < world_size; ++i) {
        if (amdoss_kfd_gfx_version(g->kfds[i]) != 90402u) {
            all_gfx942 = 0;
            break;
        }
    }
    if (all_gfx942 && g->p2p_mapped) {
        g->using_gpu_reduce = 1;
        for (uint32_t i = 0; i < world_size; ++i) {
            if (compile_and_load(g->gpus[i], k_coll_reduce_f32_src, &g->co_f32[i]) != 0 ||
                compile_and_load(g->gpus[i], k_coll_reduce_f32_vec4_src, &g->co_f32_vec4[i]) != 0 ||
                compile_and_load(g->gpus[i], k_coll_reduce_bf16_src, &g->co_bf16[i]) != 0) {
                g->using_gpu_reduce = 0;
                break;
            }
        }
    }

    *out = g;
    return 0;
}

void amdoss_coll_group_destroy(amdoss_coll_group *g) {
    if (!g) return;
    for (uint32_t i = 0; i < g->world_size; ++i) {
        if (g->co_f32[i]) amdoss_gpu_code_object_free(g->co_f32[i]);
        if (g->co_f32_vec4[i]) amdoss_gpu_code_object_free(g->co_f32_vec4[i]);
        if (g->co_bf16[i]) amdoss_gpu_code_object_free(g->co_bf16[i]);
        if (g->sdma_q[i]) amdoss_kfd_queue_destroy(g->sdma_q[i]);
        if (g->staging[i]) amdoss_kfd_buffer_free(g->staging[i]);
        if (g->kfds[i]) amdoss_kfd_close(g->kfds[i]);
    }
    free(g);
}

int amdoss_coll_group_info(const amdoss_coll_group *g, struct amdoss_coll_info *out) {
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

int amdoss_coll_buffer_alloc(amdoss_coll_group *g, uint32_t rank,
                             uint64_t bytes, amdoss_coll_buffer **out) {
    if (!g || !out || rank >= g->world_size || bytes == 0) return -EINVAL;
    *out = NULL;
    amdoss_coll_buffer *b = calloc(1, sizeof(*b));
    if (!b) return -ENOMEM;
    int r = amdoss_kfd_buffer_alloc_vram(g->kfds[rank], bytes, &b->bo);
    if (r != 0) r = amdoss_kfd_buffer_alloc(g->kfds[rank], bytes, &b->bo);
    if (r != 0) {
        free(b);
        return r;
    }
    for (uint32_t peer = 0; peer < g->world_size; ++peer) {
        if (peer == rank) continue;
        r = amdoss_kfd_buffer_map_peer(b->bo, g->kfds[peer]);
        if (r != 0) {
            amdoss_kfd_buffer_free(b->bo);
            free(b);
            return r;
        }
    }
    b->group = g;
    b->owner_rank = rank;
    *out = b;
    return 0;
}

void amdoss_coll_buffer_free(amdoss_coll_buffer *b) {
    if (!b) return;
    if (b->bo) amdoss_kfd_buffer_free(b->bo);
    free(b);
}

uint64_t amdoss_coll_buffer_address(const amdoss_coll_buffer *b) {
    return (b && b->bo) ? amdoss_kfd_buffer_address(b->bo) : 0ULL;
}

void *amdoss_coll_buffer_map(amdoss_coll_buffer *b) {
    return (b && b->bo) ? amdoss_kfd_buffer_map(b->bo) : NULL;
}

uint64_t amdoss_coll_buffer_size(const amdoss_coll_buffer *b) {
    return (b && b->bo) ? amdoss_kfd_buffer_size(b->bo) : 0ULL;
}

static int wait_all_sdma(amdoss_coll_group *g) {
    for (uint32_t i = 0; i < g->world_size; ++i) {
        int r = amdoss_kfd_sdma_wait_idle(g->sdma_q[i], AMDOSS_COLL_TIMEOUT_MS);
        if (r != 0) return r;
    }
    return 0;
}

static int wait_all_gpu(amdoss_coll_group *g) {
    for (uint32_t i = 0; i < g->world_size; ++i) {
        int r = amdoss_gpu_wait_idle(g->gpus[i], AMDOSS_COLL_TIMEOUT_MS);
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

static int launch_gpu_reduce_n(amdoss_coll_group *g, uint32_t rank, int is_bf16,
                               const uint64_t *src_vas, uint32_t src_count,
                               uint64_t dst_va, uint32_t count, float scale) {
    struct coll_reduce_ka ka;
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
    amdoss_gpu_code_object *co = is_bf16 ? g->co_bf16[rank]
                                         : (use_vec4 ? g->co_f32_vec4[rank] : g->co_f32[rank]);
    return amdoss_gpu_launch_kernel_async(g->gpus[rank], co, &k, 1);
}

static int launch_gpu_reduce(amdoss_coll_group *g, uint32_t rank, int is_bf16,
                             const uint64_t *src_vas, uint64_t dst_va,
                             uint32_t count, float scale) {
    return launch_gpu_reduce_n(g, rank, is_bf16, src_vas, g->world_size, dst_va, count, scale);
}

static int launch_gpu_copy_dwords(amdoss_coll_group *g, uint32_t rank,
                                  uint64_t src_va, uint64_t dst_va, uint32_t dwords) {
    return launch_gpu_reduce_n(g, rank, 0, &src_va, 1u, dst_va, dwords, 1.0f);
}

int amdoss_coll_allreduce_f32(amdoss_coll_group *g,
                              amdoss_gpu_buffer *const *bufs,
                              uint64_t count,
                              enum amdoss_coll_op op) {
    if (!g || !bufs) return -EINVAL;
    if (count == 0 || g->world_size == 1) return 0;
    if (count > UINT64_MAX / sizeof(float)) return -EOVERFLOW;
    uint64_t total_bytes = count * sizeof(float);
    for (uint32_t i = 0; i < g->world_size; ++i) {
        if (!bufs[i] || amdoss_gpu_buffer_size(bufs[i]) < total_bytes) return -EINVAL;
    }
    float scale = (op == AMDOSS_COLL_MEAN) ? (1.0f / (float)g->world_size) : 1.0f;

    if (g->using_gpu_reduce && g->p2p_mapped) {
        int r = wait_all_gpu(g);
        if (r != 0) return r;

        uint64_t chunk_elems = g->staging_bytes / sizeof(float);
        uint64_t src_vas[AMDOSS_COLL_MAX_RANKS] = {0};
        for (uint32_t i = 0; i < g->world_size; ++i)
            src_vas[i] = amdoss_kfd_buffer_address(g->staging[i]);

        for (uint64_t off = 0; off < count; off += chunk_elems) {
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * sizeof(float);

            /* Phase A: 5 TB/s local HBM3E -> peer-mapped staging copy on all GPUs. */
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = launch_gpu_copy_dwords(g, i,
                                           amdoss_gpu_buffer_address(bufs[i]) + boff,
                                           src_vas[i], (uint32_t)n);
                if (r != 0) return r;
            }
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = amdoss_gpu_flush(g->gpus[i]);
                if (r != 0) return r;
            }
            r = wait_all_gpu(g);
            if (r != 0) return r;

            /* Phase B: parallel CDNA3 deterministic XGMI peer-load reduction. */
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = launch_gpu_reduce(g, i, 0, src_vas,
                                      amdoss_gpu_buffer_address(bufs[i]) + boff,
                                      (uint32_t)n, scale);
                if (r != 0) return r;
            }
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = amdoss_gpu_flush(g->gpus[i]);
                if (r != 0) return r;
            }
            r = wait_all_gpu(g);
            if (r != 0) return r;
        }
        return 0;
    }

    /* Host-staged fallback for non-XGMI / non-gfx942 GPUs. */
    float *ptrs[AMDOSS_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < g->world_size; ++i) {
        void *p = NULL;
        int r = amdoss_gpu_buffer_map(bufs[i], &p);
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

int amdoss_coll_allreduce_bf16(amdoss_coll_group *g,
                               amdoss_gpu_buffer *const *bufs,
                               uint64_t count,
                               enum amdoss_coll_op op) {
    if (!g || !bufs) return -EINVAL;
    if (count == 0 || g->world_size == 1) return 0;
    if (count > UINT64_MAX / sizeof(uint16_t)) return -EOVERFLOW;
    uint64_t total_bytes = count * sizeof(uint16_t);
    if ((total_bytes & 3ULL) != 0 && g->using_gpu_reduce && g->p2p_mapped) {
        /* Pad SDMA copy length to 4-byte multiple when buffer permits. */
        total_bytes = (total_bytes + 3ULL) & ~3ULL;
    }
    for (uint32_t i = 0; i < g->world_size; ++i) {
        if (!bufs[i] || amdoss_gpu_buffer_size(bufs[i]) < count * sizeof(uint16_t))
            return -EINVAL;
    }
    float scale = (op == AMDOSS_COLL_MEAN) ? (1.0f / (float)g->world_size) : 1.0f;

    if (g->using_gpu_reduce && g->p2p_mapped && ((count & 1ULL) == 0)) {
        int r = wait_all_gpu(g);
        if (r != 0) return r;

        uint64_t chunk_elems = (g->staging_bytes / sizeof(uint16_t)) & ~1ULL;
        uint64_t src_vas[AMDOSS_COLL_MAX_RANKS] = {0};
        for (uint32_t i = 0; i < g->world_size; ++i)
            src_vas[i] = amdoss_kfd_buffer_address(g->staging[i]);

        for (uint64_t off = 0; off < count; off += chunk_elems) {
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint32_t nb = (uint32_t)(n * sizeof(uint16_t));
            uint64_t boff = off * sizeof(uint16_t);

            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = amdoss_kfd_sdma_copy_async(
                    g->sdma_q[i],
                    amdoss_gpu_buffer_address(bufs[i]) + boff,
                    src_vas[i], nb);
                if (r != 0) return r;
            }
            r = wait_all_sdma(g);
            if (r != 0) return r;

            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = launch_gpu_reduce(g, i, 1, src_vas,
                                      amdoss_gpu_buffer_address(bufs[i]) + boff,
                                      (uint32_t)n, scale);
                if (r != 0) return r;
            }
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = amdoss_gpu_flush(g->gpus[i]);
                if (r != 0) return r;
            }
            r = wait_all_gpu(g);
            if (r != 0) return r;
        }
        return 0;
    }

    uint16_t *ptrs[AMDOSS_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < g->world_size; ++i) {
        void *p = NULL;
        int r = amdoss_gpu_buffer_map(bufs[i], &p);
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

int amdoss_coll_allreduce_f32_p2p(amdoss_coll_group *g,
                                  amdoss_coll_buffer *const *bufs,
                                  uint64_t count,
                                  enum amdoss_coll_op op) {
    if (!g || !bufs) return -EINVAL;
    if (count == 0 || g->world_size == 1) return 0;
    if (count > UINT64_MAX / sizeof(float)) return -EOVERFLOW;
    uint64_t total_bytes = count * sizeof(float);
    for (uint32_t i = 0; i < g->world_size; ++i) {
        if (!bufs[i] || bufs[i]->group != g || amdoss_coll_buffer_size(bufs[i]) < total_bytes)
            return -EINVAL;
    }
    float scale = (op == AMDOSS_COLL_MEAN) ? (1.0f / (float)g->world_size) : 1.0f;

    if (g->using_gpu_reduce && g->p2p_mapped) {
        int r = wait_all_gpu(g);
        if (r != 0) return r;

        uint64_t chunk_elems = g->staging_bytes / sizeof(float);
        for (uint64_t off = 0; off < count; off += chunk_elems) {
            uint64_t n = (count - off < chunk_elems) ? (count - off) : chunk_elems;
            uint64_t boff = off * sizeof(float);
            uint64_t src_vas[AMDOSS_COLL_MAX_RANKS] = {0};
            for (uint32_t i = 0; i < g->world_size; ++i)
                src_vas[i] = amdoss_coll_buffer_address(bufs[i]) + boff;

            /* Read directly from peer HBM buffers into local staging (zero input copy!). */
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = launch_gpu_reduce(g, i, 0, src_vas,
                                      amdoss_kfd_buffer_address(g->staging[i]),
                                      (uint32_t)n, scale);
                if (r != 0) return r;
            }
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = amdoss_gpu_flush(g->gpus[i]);
                if (r != 0) return r;
            }
            r = wait_all_gpu(g);
            if (r != 0) return r;

            /* Local 5 TB/s HBM3E writeback on all ranks in parallel. */
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = launch_gpu_copy_dwords(g, i,
                                           amdoss_kfd_buffer_address(g->staging[i]),
                                           src_vas[i], (uint32_t)n);
                if (r != 0) return r;
            }
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = amdoss_gpu_flush(g->gpus[i]);
                if (r != 0) return r;
            }
            r = wait_all_gpu(g);
            if (r != 0) return r;
        }
        return 0;
    }

    float *ptrs[AMDOSS_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < g->world_size; ++i) {
        ptrs[i] = (float *)amdoss_coll_buffer_map(bufs[i]);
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

int amdoss_coll_reduce_scatter_f32(amdoss_coll_group *g,
                                   amdoss_gpu_buffer *const *send_bufs,
                                   amdoss_gpu_buffer *const *recv_bufs,
                                   uint64_t recv_count,
                                   enum amdoss_coll_op op) {
    if (!g || !send_bufs || !recv_bufs) return -EINVAL;
    if (recv_count == 0) return 0;
    if (recv_count > UINT64_MAX / ((uint64_t)g->world_size * sizeof(float))) return -EOVERFLOW;
    uint64_t recv_bytes = recv_count * sizeof(float);
    uint64_t send_bytes = recv_bytes * g->world_size;
    for (uint32_t i = 0; i < g->world_size; ++i) {
        if (!send_bufs[i] || !recv_bufs[i] ||
            amdoss_gpu_buffer_size(send_bufs[i]) < send_bytes ||
            amdoss_gpu_buffer_size(recv_bufs[i]) < recv_bytes)
            return -EINVAL;
    }
    if (g->world_size == 1) {
        return amdoss_gpu_copy(g->gpus[0], recv_bufs[0], 0, send_bufs[0], 0, recv_bytes);
    }

    float scale = (op == AMDOSS_COLL_MEAN) ? (1.0f / (float)g->world_size) : 1.0f;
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
                    r = amdoss_kfd_sdma_copy_async(
                        g->sdma_q[i],
                        amdoss_gpu_buffer_address(send_bufs[i]) + src_off,
                        amdoss_kfd_buffer_address(g->staging[i]) + stg_off, nb);
                    if (r != 0) return r;
                }
                r = wait_all_sdma(g);
                if (r != 0) return r;
            }

            /* Each rank d reduces shard d directly from staging[0..W-1] + d*nb -> recv_bufs[d]. */
            for (uint32_t d = 0; d < g->world_size; ++d) {
                uint64_t src_vas[AMDOSS_COLL_MAX_RANKS] = {0};
                uint64_t stg_off = (uint64_t)d * nb;
                for (uint32_t i = 0; i < g->world_size; ++i)
                    src_vas[i] = amdoss_kfd_buffer_address(g->staging[i]) + stg_off;
                r = launch_gpu_reduce(g, d, 0, src_vas,
                                      amdoss_gpu_buffer_address(recv_bufs[d]) + off * sizeof(float),
                                      (uint32_t)n, scale);
                if (r != 0) return r;
            }
            for (uint32_t d = 0; d < g->world_size; ++d) {
                r = amdoss_gpu_flush(g->gpus[d]);
                if (r != 0) return r;
            }
            r = wait_all_gpu(g);
            if (r != 0) return r;
        }
        return 0;
    }

    float *sptr[AMDOSS_COLL_MAX_RANKS], *rptr[AMDOSS_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < g->world_size; ++i) {
        void *sp = NULL, *rp = NULL;
        int r = amdoss_gpu_buffer_map(send_bufs[i], &sp);
        if (r != 0) return r;
        r = amdoss_gpu_buffer_map(recv_bufs[i], &rp);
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

int amdoss_coll_allgather(amdoss_coll_group *g,
                          amdoss_gpu_buffer *const *send_bufs,
                          amdoss_gpu_buffer *const *recv_bufs,
                          uint64_t send_bytes) {
    if (!g || !send_bufs || !recv_bufs) return -EINVAL;
    if (send_bytes == 0) return 0;
    if ((send_bytes & 3ULL) != 0) return -EINVAL;
    uint64_t total_recv = send_bytes * g->world_size;
    for (uint32_t i = 0; i < g->world_size; ++i) {
        if (!send_bufs[i] || !recv_bufs[i] ||
            amdoss_gpu_buffer_size(send_bufs[i]) < send_bytes ||
            amdoss_gpu_buffer_size(recv_bufs[i]) < total_recv)
            return -EINVAL;
    }
    if (g->world_size == 1) {
        return amdoss_gpu_copy(g->gpus[0], recv_bufs[0], 0, send_bufs[0], 0, send_bytes);
    }

    if (g->p2p_mapped) {
        int r = wait_all_gpu(g);
        if (r != 0) return r;
        uint64_t chunk = g->staging_bytes & ~3ULL;
        for (uint64_t off = 0; off < send_bytes; off += chunk) {
            uint32_t nb = (uint32_t)((send_bytes - off < chunk) ? (send_bytes - off) : chunk);
            /* Stage each rank's send slice into its peer-mapped HBM staging buffer. */
            for (uint32_t i = 0; i < g->world_size; ++i) {
                r = amdoss_kfd_sdma_copy_async(g->sdma_q[i],
                                               amdoss_gpu_buffer_address(send_bufs[i]) + off,
                                               amdoss_kfd_buffer_address(g->staging[i]), nb);
                if (r != 0) return r;
            }
            r = wait_all_sdma(g);
            if (r != 0) return r;

            /* Parallel full-duplex pull over XGMI: step k has rank dst pull from
             * src = (dst + k) % W so every GPU reads from a distinct peer simultaneously. */
            for (uint32_t step = 0; step < g->world_size; ++step) {
                for (uint32_t dst = 0; dst < g->world_size; ++dst) {
                    uint32_t src = (dst + step) % g->world_size;
                    uint64_t dst_va = amdoss_gpu_buffer_address(recv_bufs[dst]) +
                                      (uint64_t)src * send_bytes + off;
                    r = amdoss_kfd_sdma_copy_async(g->sdma_q[dst],
                                                   amdoss_kfd_buffer_address(g->staging[src]),
                                                   dst_va, nb);
                    if (r != 0) return r;
                }
                r = wait_all_sdma(g);
                if (r != 0) return r;
            }
        }
        return 0;
    }

    unsigned char *sptr[AMDOSS_COLL_MAX_RANKS], *rptr[AMDOSS_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < g->world_size; ++i) {
        void *sp = NULL, *rp = NULL;
        int r = amdoss_gpu_buffer_map(send_bufs[i], &sp);
        if (r != 0) return r;
        r = amdoss_gpu_buffer_map(recv_bufs[i], &rp);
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

int amdoss_coll_ep_alltoall_v(amdoss_coll_group *g,
                              amdoss_gpu_buffer *const *send_bufs,
                              amdoss_gpu_buffer *const *recv_bufs,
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
        uint64_t ssz = amdoss_gpu_buffer_size(send_bufs[src]);
        uint64_t rsz = amdoss_gpu_buffer_size(recv_bufs[src]);
        for (uint32_t dst = 0; dst < W; ++dst) {
            uint64_t sc = send_counts_bytes[src * W + dst];
            uint64_t sd = send_displs_bytes[src * W + dst];
            uint64_t rc = recv_counts_bytes[dst * W + src];
            uint64_t rd = recv_displs_bytes[dst * W + src];
            if (sc != rc) return -EINVAL;
            if ((sc & 3ULL) || (sd & 3ULL) || (rd & 3ULL)) return -EINVAL;
            if (sd + sc > ssz) return -EINVAL;
            if (rd + rc > amdoss_gpu_buffer_size(recv_bufs[dst])) return -EINVAL;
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
                    uint64_t sva = amdoss_gpu_buffer_address(send_bufs[src]) +
                                   send_displs_bytes[src * W + dst] + off;
                    if (src == dst) {
                        uint64_t dva = amdoss_gpu_buffer_address(recv_bufs[dst]) +
                                       recv_displs_bytes[dst * W + src] + off;
                        r = amdoss_kfd_sdma_copy_async(g->sdma_q[src], sva, dva, nb);
                    } else {
                        r = amdoss_kfd_sdma_copy_async(g->sdma_q[src], sva,
                                                       amdoss_kfd_buffer_address(g->staging[src]), nb);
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
                    uint64_t dva = amdoss_gpu_buffer_address(recv_bufs[dst]) +
                                   recv_displs_bytes[dst * W + src] + off;
                    r = amdoss_kfd_sdma_copy_async(g->sdma_q[dst],
                                                   amdoss_kfd_buffer_address(g->staging[src]),
                                                   dva, nb);
                    if (r != 0) return r;
                }
                r = wait_all_sdma(g);
                if (r != 0) return r;
            }
        }
        return 0;
    }

    unsigned char *sptr[AMDOSS_COLL_MAX_RANKS], *rptr[AMDOSS_COLL_MAX_RANKS];
    for (uint32_t i = 0; i < W; ++i) {
        void *sp = NULL, *rp = NULL;
        int r = amdoss_gpu_buffer_map(send_bufs[i], &sp);
        if (r != 0) return r;
        r = amdoss_gpu_buffer_map(recv_bufs[i], &rp);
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
