/* SPDX-License-Identifier: MIT */
/* SIP-safe Apple Silicon (M1..M5 Pro / Metal 4) backend, MTLB .metallib
 * container parser/packer, LLVM-AIR bridge, unified-memory buffer pool,
 * and native Metal 4 TensorOps / simdgroup_matrix quant & KV-cache ops.
 *
 * 100% SIP-safe: uses only public macOS Metal.framework / Foundation APIs. */
#ifndef KILN_GPU_APPLE_H
#define KILN_GPU_APPLE_H

#include <kiln/gpu.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Self-Contained SHA-256 & MTLB (.metallib) Binary Container -------- */

#define KILN_APPLE_MAX_KERNELS 1024u

enum kiln_apple_func_type {
    KILN_APPLE_FUNC_VERTEX   = 0,
    KILN_APPLE_FUNC_FRAGMENT = 1,
    KILN_APPLE_FUNC_KERNEL   = 2
};

struct kiln_apple_metallib_func {
    char     name[128];
    uint8_t  type;            /* enum kiln_apple_func_type (2 = compute kernel) */
    uint8_t  hash[32];        /* SHA-256 of bitcode slice */
    uint16_t air_major;       /* e.g. 2 */
    uint16_t air_minor;       /* e.g. 8 */
    uint16_t lang_major;      /* e.g. 4 */
    uint16_t lang_minor;      /* e.g. 0 */
    uint64_t bitcode_offset;  /* offset from start of bitcode section */
    uint64_t bitcode_size;    /* byte size of LLVM bitcode slice */
};

struct kiln_apple_metallib {
    uint16_t platform;        /* 0x8001 = macOS */
    uint16_t format_major;    /* 1 */
    uint16_t format_minor;    /* 2 */
    uint16_t format_patch;    /* 9 */
    uint8_t  file_type;       /* 0 = executable metallib */
    uint8_t  os_kind;         /* 0x81 = macOS */
    uint16_t os_major;        /* e.g. 26 */
    uint16_t os_minor;        /* e.g. 0 */
    uint64_t file_size;
    uint64_t func_list_off;
    uint64_t func_list_size;
    uint64_t bitcode_off;
    uint64_t bitcode_size;
    struct kiln_apple_metallib_func *funcs;
    uint32_t func_count;
};

struct kiln_apple_metallib_entry {
    const char    *name;
    const uint8_t *bitcode;       /* raw LLVM BC (0xDE,0xC0,0x17,0x0B or 'B','C',0xC0,0xDE) */
    size_t         bitcode_size;
    uint8_t        type;          /* 2 = compute kernel */
    uint16_t       air_major;     /* 0 -> default 2 */
    uint16_t       air_minor;     /* 0 -> default 8 */
    uint16_t       lang_major;    /* 0 -> default 4 */
    uint16_t       lang_minor;    /* 0 -> default 0 */
};

void kiln_apple_sha256(const void *data, size_t len, uint8_t out_hash[32]);

/* Return 1 if [data, size) begins with "MTLB" and has valid 88-byte header. */
int kiln_apple_is_metallib(const void *data, size_t size);

/* Return 1 if [data, size) looks like Metal Shading Language source. */
int kiln_apple_is_msl(const void *data, size_t size);

/* Return 1 if [data, size) looks like textual LLVM-AIR IR ("; ModuleID..." / "target triple = \"air64..."). */
int kiln_apple_is_air_ll(const void *data, size_t size);

/* Parse a .metallib (MTLB) container cleanly in pure ISO C11. */
int kiln_apple_metallib_parse(const void *data, size_t size,
                              struct kiln_apple_metallib *out);
void kiln_apple_metallib_free(struct kiln_apple_metallib *lib);

/* Pack one or more LLVM-AIR bitcode modules into a valid macOS 26 / Metal 4
 * MTLB .metallib binary accepted directly by Metal.framework newLibraryWithData:.
 * Caller frees *out_data via free(). */
int kiln_apple_metallib_pack(const struct kiln_apple_metallib_entry *entries,
                             uint32_t entry_count,
                             uint8_t **out_data, size_t *out_size);

/* Assemble textual LLVM-AIR IR (.ll) via xcrun air-as / metal-as and pack into
 * a runnable .metallib container. Caller frees *out_metallib via free(). */
int kiln_apple_air_ll_to_metallib(const char *air_ll, size_t air_ll_len,
                                  const char *const *kernel_names,
                                  uint32_t kernel_count,
                                  uint8_t **out_metallib, size_t *out_size,
                                  char *err_log, size_t err_log_size);

/* ---- SIP-Safe Metal 4 / Metal 3 Runtime Backend ------------------------ */

typedef struct kiln_apple_gpu kiln_apple_gpu;
typedef struct kiln_apple_buffer kiln_apple_buffer;
typedef struct kiln_apple_code_object kiln_apple_code_object;
typedef struct kiln_apple_graph kiln_apple_graph;

struct kiln_apple_pool_stats {
    uint64_t live_buffers;
    uint64_t live_bytes;
    uint64_t cached_buffers;
    uint64_t cached_bytes;
    uint64_t pool_hits;
    uint64_t pool_misses;
};

/* Explicit argument binding descriptor for typed Metal compute kernels. */
enum kiln_apple_arg_kind {
    KILN_APPLE_ARG_BUFFER      = 1,
    KILN_APPLE_ARG_BYTES       = 2,
    KILN_APPLE_ARG_THREADGROUP = 3
};

struct kiln_apple_arg {
    uint32_t kind;            /* enum kiln_apple_arg_kind */
    uint32_t index;           /* [[buffer(index)]] or [[threadgroup(index)]] */
    const kiln_apple_buffer *buffer;
    uint64_t offset;          /* byte offset into buffer */
    const void *bytes;        /* inline constant bytes */
    uint32_t size;            /* byte length for BYTES or THREADGROUP */
};

int kiln_apple_enumerate(char (*paths)[64], uint32_t max_count, uint32_t *out_count);
int kiln_apple_open(const char *path, kiln_apple_gpu **out_gpu);
/* Adopt caller-owned id<MTLDevice> and id<MTLCommandQueue> (zero duplicate device/queue). */
int kiln_apple_gpu_adopt_mtl(void *mtl_device, void *mtl_queue, kiln_apple_gpu **out_gpu);
/* Optionally direct dispatches onto a caller-owned active id<MTLComputeCommandEncoder>
 * (pass NULL to restore KILN's internal Metal 4 / Metal 3 command buffer). */
void kiln_apple_gpu_set_external_encoder(kiln_apple_gpu *gpu, void *mtl_compute_encoder);
void kiln_apple_close(kiln_apple_gpu *gpu);

int kiln_apple_get_identity(const kiln_apple_gpu *gpu, struct kiln_gpu_identity *out);
int kiln_apple_get_memory(const kiln_apple_gpu *gpu, struct kiln_gpu_memory *out);
int kiln_apple_get_name(const kiln_apple_gpu *gpu, char *buf, size_t buf_size);
int kiln_apple_get_driver_version(const kiln_apple_gpu *gpu, char *buf, size_t buf_size);
int kiln_apple_is_unified_memory(const kiln_apple_gpu *gpu);
int kiln_apple_supports_metal4(const kiln_apple_gpu *gpu);
int kiln_apple_supports_tensor_ops(const kiln_apple_gpu *gpu);
uint32_t kiln_apple_gpu_family(const kiln_apple_gpu *gpu);

/* Unified-memory zero-copy MTLResourceStorageModeShared buffer pool. */
int kiln_apple_buffer_alloc(kiln_apple_gpu *gpu, uint64_t size,
                            enum kiln_gpu_heap heap,
                            kiln_apple_buffer **out_buf,
                            uint64_t *out_gpu_addr, void **out_cpu);
int kiln_apple_buffer_map(kiln_apple_buffer *buf, void **out_addr);
int kiln_apple_buffer_unmap(kiln_apple_buffer *buf);
void kiln_apple_buffer_free(kiln_apple_buffer *buf);
uint64_t kiln_apple_buffer_size(const kiln_apple_buffer *buf);
uint64_t kiln_apple_buffer_address(const kiln_apple_buffer *buf);
void kiln_apple_pool_get_stats(const kiln_apple_gpu *gpu,
                               struct kiln_apple_pool_stats *out);
void kiln_apple_pool_trim(kiln_apple_gpu *gpu);

/* Zero-copy, zero-malloc stack view over an external id<MTLBuffer> + byte offset. */
struct kiln_apple_mtl_view {
    uint64_t opaque[10];
};
const kiln_apple_buffer *kiln_apple_buffer_wrap_mtl(struct kiln_apple_mtl_view *view,
                                                    void *mtl_buffer,
                                                    uint64_t size,
                                                    uint64_t base_offset);

int kiln_apple_copy(kiln_apple_gpu *gpu, kiln_apple_buffer *dst, uint64_t dst_off,
                    kiln_apple_buffer *src, uint64_t src_off, uint64_t bytes);
int kiln_apple_fill(kiln_apple_gpu *gpu, kiln_apple_buffer *dst, uint64_t dst_off,
                    uint64_t bytes, uint32_t pattern);

/* Code objects: loads precompiled .metallib (zero Xcode runtime dependency),
 * textual LLVM-AIR IR (.ll), or MSL source. Supports MTLBinaryArchive cache. */
int kiln_apple_code_object_load(kiln_apple_gpu *gpu, const void *image, uint64_t size,
                                kiln_apple_code_object **out_co);
int kiln_apple_code_object_load_file(kiln_apple_gpu *gpu, const char *path,
                                     kiln_apple_code_object **out_co);
int kiln_apple_code_object_save_binary_archive(kiln_apple_gpu *gpu,
                                               const kiln_apple_code_object *co,
                                               const char *archive_path);
void kiln_apple_code_object_free(kiln_apple_code_object *co);

int kiln_apple_code_object_kernel_count(const kiln_apple_code_object *co);
int kiln_apple_code_object_kernel_info(const kiln_apple_code_object *co, int index,
                                       struct kiln_gpu_kernel_info *out_info);
int kiln_apple_code_object_find_kernel(const kiln_apple_code_object *co, const char *name);
int kiln_apple_code_object_kernel_arg_count(const kiln_apple_code_object *co, int index);
int kiln_apple_code_object_kernel_arg_info(const kiln_apple_code_object *co, int index,
                                           int arg_index, struct kiln_gpu_kernel_arg *out_info);
int kiln_apple_kernel_pack_kernarg(const kiln_apple_code_object *co, int index,
                                   const struct kiln_gpu_kernel_arg_value *values,
                                   uint32_t value_count, void *out, uint64_t out_size);

/* Generic kiln_gpu_kernel launch (for KILN IR -> AIR kernels) */
int kiln_apple_launch_kernel(kiln_apple_gpu *gpu, const kiln_apple_code_object *co,
                             const struct kiln_gpu_kernel *kernel);
int kiln_apple_launch_kernel_async(kiln_apple_gpu *gpu, const kiln_apple_code_object *co,
                                   const struct kiln_gpu_kernel *kernel, int barrier);

/* Typed Metal dispatch with explicit buffer/bytes/threadgroup bindings */
int kiln_apple_dispatch_args(kiln_apple_gpu *gpu, const kiln_apple_code_object *co,
                             int kernel_index,
                             const uint32_t grid_wg[3], const uint32_t wg_size[3],
                             const struct kiln_apple_arg *args, uint32_t arg_count,
                             int async_mode, int barrier);

int kiln_apple_flush(kiln_apple_gpu *gpu);
int kiln_apple_wait_idle(kiln_apple_gpu *gpu, uint32_t timeout_ms);

/* Replayable Metal 4 compute graph */
int kiln_apple_graph_begin(kiln_apple_gpu *gpu, kiln_apple_graph **out_graph);
int kiln_apple_graph_end(kiln_apple_gpu *gpu, kiln_apple_graph *graph);
int kiln_apple_graph_replay(kiln_apple_gpu *gpu, const kiln_apple_graph *graph);
uint32_t kiln_apple_graph_count(const kiln_apple_graph *graph);
void kiln_apple_graph_destroy(kiln_apple_graph *graph);

/* ---- Native Apple Silicon Metal 4 Quant & KV-Cache Ops API ------------- */

/* Exact block layouts matching Salamander / KILN */
#define KILN_PQ4_1_QK 128u
#define KILN_PQ4_2_QK 256u

typedef struct {
    uint16_t dr;          /* IEEE-754 FP16 combined scale d*r */
    uint8_t  qs[64];      /* qs[j] = elem[j] | (elem[j+64] << 4), biased by +8 */
} kiln_block_pq4_1;

typedef struct {
    uint16_t dr;          /* IEEE-754 FP16 combined scale d*r */
    uint8_t  qs[128];     /* qs[j] = elem[j] | (elem[j+128] << 4), biased by +8 */
} kiln_block_pq4_2;

/* Salamander canonical PQ4_2 (Octo-16 INT8 Gaussian Lloyd-Max in H_128*D domain, 144 B / 256 elems) */
typedef struct {
    float    d[2];        /* FP32 super-scales for halves 0..127 and 128..255 */
    uint32_t sc[2];       /* 8 x 4-bit micro-block scale indices per half */
    uint8_t  qs[128];     /* 16 x 8-byte contiguous micro-blocks */
} kiln_block_pq4_2_octo16;

typedef struct kiln_apple_ops kiln_apple_ops;

/* Load precompiled kiln_apple_kernels.metallib from file or embedded memory (zero Xcode runtime dependency). */
int kiln_apple_ops_create(kiln_apple_gpu *gpu, const char *metallib_path,
                          kiln_apple_ops **out_ops);
int kiln_apple_ops_create_from_data(kiln_apple_gpu *gpu,
                                    const void *metallib_bytes, size_t size,
                                    kiln_apple_ops **out_ops);
void kiln_apple_ops_destroy(kiln_apple_ops *ops);

/* Batched FWHT-128 / FWHT-256 activation rotation: Y[M, K] = FWHT(X[M, K]) / sqrt(QK) */
int kiln_apple_ops_fwht_f32(kiln_apple_ops *ops,
                            const kiln_apple_buffer *x_f32,
                            kiln_apple_buffer *y_f32,
                            uint32_t M, uint32_t K, uint32_t qk, int async_mode);

/* Batched Rademacher-Hadamard (H_128 * D) activation rotation for PQ4_2 Octo-16 */
int kiln_apple_ops_fwht_rademacher_128_f32(kiln_apple_ops *ops,
                                           const kiln_apple_buffer *x_f32,
                                           kiln_apple_buffer *y_f32,
                                           uint32_t M, uint32_t K, int async_mode);

/* PQ4_1 (QK=128) GEMV (M=1) & Metal 4 TensorOps GEMM (M>=8): Y[M, N] = X_rot[M, K] @ W_pq4_1[N, K]^T */
int kiln_apple_ops_pq4_1_matmul(kiln_apple_ops *ops,
                                const kiln_apple_buffer *w_pq4_1,
                                const kiln_apple_buffer *x_f32,
                                kiln_apple_buffer *x_rot_scratch,
                                kiln_apple_buffer *y_f32,
                                uint32_t M, uint32_t N, uint32_t K,
                                int use_mpp_tensor_ops, int async_mode);

/* PQ4_2 (QK=256) GEMV (M=1) & Metal 4 TensorOps GEMM (M>=8): Y[M, N] = X_rot[M, K] @ W_pq4_2[N, K]^T */
int kiln_apple_ops_pq4_2_matmul(kiln_apple_ops *ops,
                                const kiln_apple_buffer *w_pq4_2,
                                const kiln_apple_buffer *x_f32,
                                kiln_apple_buffer *x_rot_scratch,
                                kiln_apple_buffer *y_f32,
                                uint32_t M, uint32_t N, uint32_t K,
                                int use_mpp_tensor_ops, int async_mode);

/* Salamander PQ4_2 Octo-16 (144B/256 elems, H_128*D) GEMV (M=1) & Metal 4 TensorOps GEMM (M>=2).
 * If x_rot_scratch is NULL, an internal persistent scratch buffer is used automatically. */
int kiln_apple_ops_pq4_2_octo16_matmul(kiln_apple_ops *ops,
                                       const kiln_apple_buffer *w_pq4_2,
                                       const kiln_apple_buffer *x_f32,
                                       kiln_apple_buffer *x_rot_scratch,
                                       kiln_apple_buffer *y_f32,
                                       uint32_t M, uint32_t N, uint32_t K,
                                       int use_mpp_tensor_ops, int async_mode);

/* FLUTE-4b GEMV (M=1) & Metal 4 TensorOps GEMM (M>=8): Y[M, N] = X[M, K] @ W_flute4[N, K]^T
 * packed_u32: [N, K/8] uint32 (each byte indexes vec_lut2[256] float2 pair)
 * scales_f16: [N, K/group_size] uint16 (FP16)
 * vec_lut2:   [256 * 2] float */
int kiln_apple_ops_flute4_matmul(kiln_apple_ops *ops,
                                 const kiln_apple_buffer *packed_u32,
                                 const kiln_apple_buffer *scales_f16,
                                 const kiln_apple_buffer *vec_lut2,
                                 const kiln_apple_buffer *x_f32,
                                 kiln_apple_buffer *y_f32,
                                 uint32_t M, uint32_t N, uint32_t K,
                                 uint32_t group_size,
                                 int use_mpp_tensor_ops, int async_mode);

/* QTIP (R=2 2-bit or R=4 4-bit, L<=12) GEMV (M=1) & Metal 4 TensorOps GEMM (M>=8):
 * packed_u32:  [N, K/(32/R)] uint32
 * scales_f16:  [N, K/group_size] uint16 (FP16)
 * init_states: [N, K/group_size] uint16
 * codebook:    [1<<L] float */
int kiln_apple_ops_qtip_matmul(kiln_apple_ops *ops,
                               const kiln_apple_buffer *packed_u32,
                               const kiln_apple_buffer *scales_f16,
                               const kiln_apple_buffer *init_states_u16,
                               const kiln_apple_buffer *codebook_f32,
                               const kiln_apple_buffer *x_f32,
                               kiln_apple_buffer *y_f32,
                               uint32_t M, uint32_t N, uint32_t K,
                               uint32_t R, uint32_t L, uint32_t group_size,
                               int use_mpp_tensor_ops, int async_mode);

/* OSCAR2 (INT2 rotated KV-cache, 36 B/vec @ d=128) pack & Flash-Attention GQA decode */
int kiln_apple_ops_oscar2_pack(kiln_apple_ops *ops,
                               const kiln_apple_buffer *src_f32,
                               const kiln_apple_buffer *rot_f32,
                               kiln_apple_buffer *dst_packed,
                               uint32_t n_tokens, uint32_t n_head_kv,
                               uint32_t d, float clip_sigma, int async_mode);

int kiln_apple_ops_oscar2_decode(kiln_apple_ops *ops,
                                 const kiln_apple_buffer *q_f32,
                                 const kiln_apple_buffer *k_packed,
                                 const kiln_apple_buffer *v_packed,
                                 const kiln_apple_buffer *rot_k_f32,
                                 const kiln_apple_buffer *rot_v_f32,
                                 const kiln_apple_buffer *k_exact_f16,
                                 const kiln_apple_buffer *v_exact_f16,
                                 kiln_apple_buffer *out_f32,
                                 uint32_t n_head_q, uint32_t n_head_kv,
                                 uint32_t n_kv, uint32_t d, float scale,
                                 uint32_t n_sink, uint32_t n_recent,
                                 int async_mode);

/* TQ2_QJL / TQ3_QJL (TurboQuant 2/3-bit + 1-bit QJL) pack & Flash-Attention GQA decode */
int kiln_apple_ops_tq_qjl_pack(kiln_apple_ops *ops,
                               const kiln_apple_buffer *src_f32,
                               kiln_apple_buffer *dst_packed,
                               uint32_t n_tokens, uint32_t n_head_kv,
                               uint32_t d, uint32_t bits, int with_qjl,
                               uint64_t rot_seed, uint64_t jl_seed,
                               int async_mode);

int kiln_apple_ops_tq_qjl_decode(kiln_apple_ops *ops,
                                 const kiln_apple_buffer *q_f32,
                                 const kiln_apple_buffer *k_packed,
                                 const kiln_apple_buffer *v_fp16,
                                 kiln_apple_buffer *out_f32,
                                 uint32_t n_head_q, uint32_t n_head_kv,
                                 uint32_t n_kv, uint32_t d,
                                 uint32_t k_bits, int k_with_qjl,
                                 float scale, uint64_t rot_seed, uint64_t jl_seed,
                                 int async_mode);

/* Peak M5 Pro Neural Accelerator FP16 GEMM via Metal 4 mpp::tensor_ops::matmul2d */
int kiln_apple_ops_fp16_gemm_mpp(kiln_apple_ops *ops,
                                 const kiln_apple_buffer *a_f16,
                                 const kiln_apple_buffer *b_f16,
                                 kiln_apple_buffer *c_f32,
                                 uint32_t M, uint32_t N, uint32_t K,
                                 int async_mode);

#ifdef __cplusplus
}
#endif
#endif /* KILN_GPU_APPLE_H */
