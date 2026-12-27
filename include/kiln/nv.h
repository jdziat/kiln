/* SPDX-License-Identifier: MIT */
/* Direct NVIDIA Blackwell / DGX Spark (GB10, sm_121) cleanroom runtime,
 * QMDv5/v3 command encoder, CUBIN ELF64 parser, and PTX JIT bridge.
 *
 * Pure ISO C11, zero libcuda.so / CUDA Toolkit build or runtime dependencies. */
#ifndef KILN_NV_H
#define KILN_NV_H

#include <kiln/gpu.h>
#include <kiln/uapi/nv/nv_uapi.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- QMD Builder & Hardware Pushbuffer Encoder (offline-testable) ------ */

struct kiln_nv_qmd_desc {
    uint32_t qmd_version;          /* 5 (Blackwell) or 3 (Ampere/Ada) */
    uint32_t sm_version;           /* e.g. 0xC01 (sm_121), 0xA04 (sm_120), 0x809 (sm_89) */
    uint64_t program_addr;         /* GPU VA of .text.<kernel> SASS */
    uint32_t program_size;         /* bytes of .text.<kernel> */
    uint32_t register_count;       /* GPRs per thread */
    uint32_t shared_mem_bytes;     /* dynamic + static shared memory bytes */
    uint32_t local_mem_bytes;      /* per-thread local/stack memory bytes */
    uint32_t barrier_count;        /* 1..16 */
    uint32_t grid[3];              /* grid dimensions in blocks */
    uint32_t block[3];             /* thread block dimensions */
    uint64_t cbuf_addr[8];         /* GPU VA of constant buffers 0..7 (0 = unused) */
    uint32_t cbuf_size[8];         /* byte size of constant buffers 0..7 */
    uint64_t release_sem_addr;     /* optional 64-bit release semaphore GPU VA (0 = none) */
    uint64_t release_sem_payload;  /* 64-bit value written upon CTA grid completion */
    uint64_t dependent_qmd_addr;   /* optional next QMD GPU VA (256B aligned) for HW chaining */
};

/* Write a bitfield [hi:lo] (inclusive, LSB=0) into a QMD buffer in little-endian
 * 32-bit word layout (matching NVIDIA's MW(hi:lo) convention). */
void kiln_nv_qmd_set_bits(uint32_t *words, uint32_t num_words,
                          uint32_t hi, uint32_t lo, uint32_t value);
uint32_t kiln_nv_qmd_get_bits(const uint32_t *words, uint32_t num_words,
                              uint32_t hi, uint32_t lo);

/* Build a complete QMDv5 (384 bytes) or QMDv3 (256 bytes) into out_qmd.
 * out_size must be >= 384 for v5 or >= 256 for v3. Returns byte length (>0)
 * or negative errno. */
int kiln_nv_qmd_build(const struct kiln_nv_qmd_desc *desc,
                      void *out_qmd, size_t out_size);

/* Link an already-built QMD to a dependent next QMD (256-byte aligned GPU VA)
 * for single-doorbell hardware QMD graph chaining. */
int kiln_nv_qmd_set_dependent(void *qmd, uint32_t qmd_version,
                              uint64_t next_qmd_addr);

/* Attach a 64-bit completion release semaphore to an already-built QMD. */
int kiln_nv_qmd_set_release_sem(void *qmd, uint32_t qmd_version,
                                uint64_t sem_addr, uint64_t payload);

/* Populate constant buffer 0 driver parameter header (shared/local window
 * addresses + Blackwell parameter table) before kernel arguments. Returns the
 * byte offset where kernel arguments begin (typically 0x160 or param_cbank_off). */
uint32_t kiln_nv_cbuf0_init(uint32_t *cbuf0_dwords, uint32_t max_dwords,
                            uint32_t qmd_version, uint32_t param_cbank_offset);

/* Compute maximum resident threads per block for a given register count
 * (65536 regs/SM, 256-reg warp granularity, 4-warp allocation granularity). */
uint32_t kiln_nv_max_threads_for_regs(uint32_t regs);

/* Pushbuffer encoders (return dword count written, or negative errno). */
int kiln_nv_pb_compute_launch(uint32_t *out, size_t max_dwords,
                              uint64_t qmd_addr, int invalidate_caches);
int kiln_nv_pb_host_sem_release(uint32_t *out, size_t max_dwords,
                                uint64_t sem_addr, uint64_t value);
int kiln_nv_pb_dma_copy(uint32_t *out, size_t max_dwords,
                        uint64_t dst_addr, uint64_t src_addr, uint64_t bytes);
int kiln_nv_pb_dma_fill32(uint32_t *out, size_t max_dwords,
                          uint64_t dst_addr, uint64_t bytes, uint32_t pattern);
int kiln_nv_pb_dma_sem_release(uint32_t *out, size_t max_dwords,
                               uint64_t sem_addr, uint32_t value);

/* Encode a 64-bit GPFIFO ring entry pointing to a command pushbuffer. */
uint64_t kiln_nv_gpfifo_entry(uint64_t cmdbuf_addr, uint32_t cmdbuf_dwords);

/* ---- Cleanroom CUBIN ELF64 Parser & PTX JIT Bridge --------------------- */

#define KILN_NV_MAX_KERNELS      1024u
#define KILN_NV_MAX_ARGS         64u
#define KILN_NV_MAX_CONSTBUFS    8u

struct kiln_nv_cubin_arg {
    uint32_t ordinal;
    uint32_t offset;      /* offset within parameter area of cbuf0 */
    uint32_t size;        /* byte size of argument */
};

struct kiln_nv_cubin_reloc {
    uint64_t apply_offset; /* byte offset inside flat loaded image */
    uint64_t sym_offset;   /* byte offset of target symbol inside flat image */
    uint32_t type;         /* R_CUDA_64 (2), R_CUDA_ABS32_LO_20 (0x38), HI_20 (0x39) */
};

struct kiln_nv_cubin_kernel {
    char     name[64];
    uint64_t text_offset;          /* byte offset in flat image */
    uint32_t text_size;
    uint32_t reg_count;
    uint32_t shared_mem_bytes;     /* static .nv.shared.<name> size */
    uint32_t local_mem_bytes;      /* EIATTR_MIN_STACK_SIZE + 0x240 */
    uint32_t max_threads;
    uint32_t cbuf0_param_offset;   /* byte offset of args in cbuf0 (from EIATTR_PARAM_CBANK) */
    uint32_t cbuf0_param_size;     /* total arg bytes in cbuf0 */
    uint32_t cbuf_count;
    uint64_t cbuf_offset[KILN_NV_MAX_CONSTBUFS];
    uint32_t cbuf_size[KILN_NV_MAX_CONSTBUFS];
    uint32_t arg_count;
    struct kiln_nv_cubin_arg args[KILN_NV_MAX_ARGS];
};

struct kiln_nv_cubin {
    uint32_t sm_arch;              /* e.g. 121 for sm_121, 120 for sm_120 */
    uint8_t *image;                /* flat 128B-aligned image + 4 KiB prefetch tail */
    size_t   image_size;
    struct kiln_nv_cubin_kernel *kernels;
    uint32_t kernel_count;
    struct kiln_nv_cubin_reloc *relocs;
    uint32_t reloc_count;
};

/* Return 1 if [data, size) is an NVIDIA CUBIN ELF64 (EM_CUDA = 0xBE). */
int kiln_nv_is_cubin(const void *data, size_t size);

/* Return 1 if [data, size) looks like textual PTX source (".version ..."). */
int kiln_nv_is_ptx(const void *data, size_t size);

/* Parse an NVIDIA CUBIN ELF64 binary into a flat loadable image + per-kernel
 * metadata. Pure C11, zero external libraries. */
int kiln_nv_cubin_parse(const void *cubin, size_t size,
                        struct kiln_nv_cubin *out);
void kiln_nv_cubin_free(struct kiln_nv_cubin *c);

/* Apply R_CUDA_* relocations in-place once the flat image is mapped at gpu_va. */
int kiln_nv_cubin_apply_relocs(const struct kiln_nv_cubin *c,
                               uint8_t *mapped_image, uint64_t gpu_va);

/* Compile textual PTX to CUBIN ELF64 using libnvidia-ptxjitcompiler.so.1
 * (via dlopen, zero libcuda.so) or optional ptxas CLI fallback.
 * arch is e.g. "sm_121", "sm_121a", "sm_120". Caller frees *out_cubin via free(). */
int kiln_nv_ptx_to_cubin(const char *ptx, size_t ptx_len, const char *arch,
                         uint8_t **out_cubin, size_t *out_size,
                         char *err_log, size_t err_log_size);

/* ---- Direct NVRM/UVM GPU Backend (wired into libkiln_gpu) -------------- */

typedef struct kiln_nv_gpu kiln_nv_gpu;
typedef struct kiln_nv_buffer kiln_nv_buffer;
typedef struct kiln_nv_code_object kiln_nv_code_object;
typedef struct kiln_nv_graph kiln_nv_graph;

int kiln_nv_enumerate(char (*paths)[64], uint32_t max_count, uint32_t *out_count);
int kiln_nv_open(const char *path, kiln_nv_gpu **out_gpu);
void kiln_nv_close(kiln_nv_gpu *nv);
int kiln_nv_fd(const kiln_nv_gpu *nv);
int kiln_nv_get_identity(const kiln_nv_gpu *nv, struct kiln_gpu_identity *out);
int kiln_nv_get_memory(kiln_nv_gpu *nv, struct kiln_gpu_memory *out);
int kiln_nv_get_name(const kiln_nv_gpu *nv, char *buf, size_t buf_size);
int kiln_nv_get_driver_version(const kiln_nv_gpu *nv, char *buf, size_t buf_size);
int kiln_nv_get_uuid(const kiln_nv_gpu *nv, uint8_t out_uuid[16]);
uint32_t kiln_nv_sm_version(const kiln_nv_gpu *nv);
int kiln_nv_is_unified_memory(const kiln_nv_gpu *nv);

/* Allocate a GPU buffer; out_cpu may be NULL for discrete VRAM until
 * kiln_nv_buffer_map() lazily establishes a BAR1 CPU mapping on demand. */
int kiln_nv_buffer_alloc(kiln_nv_gpu *nv, uint64_t size, enum kiln_gpu_heap heap,
                         kiln_nv_buffer **out_buf, uint64_t *out_va, void **out_cpu);
int kiln_nv_buffer_map(kiln_nv_buffer *buf, void **out_addr);
int kiln_nv_buffer_unmap(kiln_nv_buffer *buf);
void kiln_nv_buffer_free(kiln_nv_buffer *buf);
int kiln_nv_buffer_export_dmabuf(kiln_nv_buffer *buf, int *out_fd);
int kiln_nv_buffer_export_ipc_fd(kiln_nv_buffer *buf, int *out_fd);
int kiln_nv_buffer_import_dmabuf(kiln_nv_gpu *nv, int fd, kiln_nv_buffer **out_buf,
                                 uint64_t *out_va, uint64_t *out_size, void **out_cpu);
int kiln_nv_sensor(kiln_nv_gpu *nv, uint32_t sensor, struct kiln_gpu_sensor *out);
int kiln_nv_enable_peer_access(kiln_nv_gpu *gpu_a, kiln_nv_gpu *gpu_b);
int kiln_nv_buffer_map_peer(kiln_nv_buffer *buf, kiln_nv_gpu *peer);

int kiln_nv_copy(kiln_nv_gpu *nv, uint64_t dst_va, uint64_t src_va, uint64_t bytes);
int kiln_nv_copy_async(kiln_nv_gpu *nv, uint64_t dst_va, uint64_t src_va, uint64_t bytes);
int kiln_nv_fill(kiln_nv_gpu *nv, uint64_t dst_va, uint64_t bytes, uint32_t pattern);

int kiln_nv_code_object_load(kiln_nv_gpu *nv, const void *image, uint64_t size,
                             kiln_nv_code_object **out_co);
void kiln_nv_code_object_free(kiln_nv_code_object *co);
int kiln_nv_code_object_kernel_count(const kiln_nv_code_object *co);
int kiln_nv_code_object_kernel_info(const kiln_nv_code_object *co, int index,
                                    struct kiln_gpu_kernel_info *out_info);
int kiln_nv_code_object_find_kernel(const kiln_nv_code_object *co, const char *name);
int kiln_nv_code_object_kernel_arg_count(const kiln_nv_code_object *co, int index);
int kiln_nv_code_object_kernel_arg_info(const kiln_nv_code_object *co, int index,
                                        int arg_index, struct kiln_gpu_kernel_arg *out_info);
int kiln_nv_kernel_pack_kernarg(const kiln_nv_code_object *co, int index,
                                const struct kiln_gpu_kernel_arg_value *values,
                                uint32_t value_count, void *out, uint64_t out_size);

int kiln_nv_launch_kernel(kiln_nv_gpu *nv, const kiln_nv_code_object *co,
                          const struct kiln_gpu_kernel *kernel);
int kiln_nv_launch_kernel_async(kiln_nv_gpu *nv, const kiln_nv_code_object *co,
                                const struct kiln_gpu_kernel *kernel, int barrier);
int kiln_nv_flush(kiln_nv_gpu *nv);
int kiln_nv_wait_idle(kiln_nv_gpu *nv, uint32_t timeout_ms);

int kiln_nv_graph_begin(kiln_nv_gpu *nv, kiln_nv_graph **out_graph);
int kiln_nv_graph_end(kiln_nv_gpu *nv, kiln_nv_graph *graph);
int kiln_nv_graph_replay(kiln_nv_gpu *nv, const kiln_nv_graph *graph);
uint32_t kiln_nv_graph_count(const kiln_nv_graph *graph);
void kiln_nv_graph_destroy(kiln_nv_graph *graph);

#ifdef __cplusplus
}
#endif
#endif /* KILN_NV_H */
